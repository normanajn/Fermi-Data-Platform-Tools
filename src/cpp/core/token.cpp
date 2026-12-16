// token.cpp - bearer tokens via htgettoken.
#include <fdp/error.hpp>
#include <fdp/format.hpp>
#include <fdp/token.hpp>

#include "json.hpp"
#include "process.hpp"
#include "bearer_env.hpp"
#include "util.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <set>

#if !defined(_WIN32)
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace fdp {

namespace {

// Path relative check: does scope path sp cover p?
bool covers(const std::string &sp, const std::string &p) {
    if (sp.empty() || sp == "/") return true;
    std::string s = sp;
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return p == s || util::starts_with(p, s + "/");
}

std::string read_token_text(const std::string &path) {
    std::string t = util::trim(util::read_file(path));
    return t;
}

}  // namespace

std::int64_t TokenInfo::seconds_left() const {
    if (expires == 0) return 1L << 30;   // no exp claim: treat as non-expiring
    return expires - util::now_epoch();
}

bool TokenInfo::has_storage_scopes() const {
    for (const auto &s : scopes)
        if (util::starts_with(s, "storage.")) return true;
    return false;
}

bool TokenInfo::allows(Access access, const std::string &path, const std::string &base_path) const {
    if (!has_storage_scopes()) return true;
    std::string rel;
    if (!base_path.empty() && base_path != "/" && (path == base_path || util::starts_with(path, base_path + "/")))
        rel = path.substr(base_path.size());
    if (rel.empty()) rel = "/";
    for (const auto &s : scopes) {
        auto colon = s.find(':');
        std::string verb = s.substr(0, colon);
        std::string sp = colon == std::string::npos ? "/" : s.substr(colon + 1);
        bool verb_ok = access == Access::Read ? (verb == "storage.read" || verb == "storage.stage")
                                              : (verb == "storage.create" || verb == "storage.modify");
        if (!verb_ok) continue;
        if (covers(sp, path) || covers(sp, rel)) return true;
    }
    return false;
}

std::string TokenInfo::to_json() const {
    json::bj::object o;
    o["source"] = source;
    o["role"] = role;
    o["sub"] = subject;
    o["iss"] = issuer;
    if (!issuer_alias.empty()) o["issuer_alias"] = issuer_alias;
    o["ref"] = ref();
    if (!username.empty()) o["username"] = username;
    json::bj::array aud, sc, gr;
    for (const auto &a : audience) aud.emplace_back(a);
    for (const auto &a : scopes) sc.emplace_back(a);
    for (const auto &a : groups) gr.emplace_back(a);
    o["aud"] = aud;
    o["scopes"] = sc;
    o["groups"] = gr;
    o["iat"] = issued_at;
    o["nbf"] = not_before;
    o["exp"] = expires;
    o["expires_utc"] = expires ? util::format_time_utc(expires) : "";
    o["seconds_left"] = seconds_left();
    return json::serialize(o);
}

TokenInfo decode_token(const std::string &jwt) {
    std::string t = util::trim(jwt);
    auto p1 = t.find('.');
    auto p2 = p1 == std::string::npos ? p1 : t.find('.', p1 + 1);
    if (p1 == std::string::npos || p2 == std::string::npos)
        throw Error(ErrorCode::Auth, "not a JWT bearer token");
    std::string payload;
    try {
        payload = util::base64url_decode(t.substr(p1 + 1, p2 - p1 - 1));
    } catch (const Error &) {
        throw Error(ErrorCode::Auth, "malformed JWT payload");
    }
    json::bj::value v;
    try {
        v = json::parse(payload, "JWT payload");
    } catch (const Error &) {
        throw Error(ErrorCode::Auth, "malformed JWT payload");
    }
    if (!v.is_object()) throw Error(ErrorCode::Auth, "malformed JWT payload");
    const auto &o = v.as_object();
    TokenInfo info;
    info.raw = t;
    info.subject = json::get_string(o, "sub");
    info.issuer = json::get_string(o, "iss");
    info.username = json::get_string(o, "preferred_username");
    info.audience = json::get_string_list(o, "aud");
    info.scopes = util::split(json::get_string(o, "scope"), ' ');
    info.groups = json::get_string_list(o, "wlcg.groups");
    info.issued_at = json::get_int(o, "iat");
    info.not_before = json::get_int(o, "nbf");
    info.expires = json::get_int(o, "exp");
    return info;
}

TokenManager::TokenManager(const Config &config)
    : config_(config), env_token_(util::trim(bearer_env::user_value("BEARER_TOKEN"))),
      env_token_file_(bearer_env::user_value("BEARER_TOKEN_FILE")) {}

std::string TokenManager::project_of(const std::string &path) const {
    std::string base = config_.base_path;
    std::string rel;
    if (base.empty() || base == "/")
        rel = path;
    else if (path == base || util::starts_with(path, base + "/"))
        rel = path.substr(base.size());
    else
        return "";
    auto parts = util::split(rel, '/');
    if (parts.empty()) return "";
    // A file directly under the namespace root (/amsc/amsc.txt) is not a project.
    if (parts.size() == 1 && parts[0].find('.') != std::string::npos) return "";
    // /amsc/public/<project>/...
    std::string pub = config_.public_path;
    if (!pub.empty() && (path == pub || util::starts_with(path, pub + "/"))) {
        auto pparts = util::split(path.substr(pub.size()), '/');
        return pparts.empty() ? "" : pparts[0];
    }
    return parts[0];
}

TokenSpec TokenManager::spec(const std::string &ref) const {
    auto colon = ref.find(':');
    if (colon != std::string::npos) {
        TokenSpec s{ref.substr(0, colon), ref.substr(colon + 1)};
        if (s.issuer.empty()) s.issuer = config_.issuer;
        return s;
    }
    if (ref.empty()) return {config_.issuer, ""};
    std::set<std::string> found;
    for (const auto &[project, rs0] : config_.roles) {
        RoleSet rs = config_.roles_for(project);
        if (rs.read == ref || rs.write == ref) found.insert(rs.issuer);
    }
    if (found.size() > 1) {
        std::string list;
        for (const auto &i : found) list += (list.empty() ? "" : ", ") + i + ":" + ref;
        throw Error(ErrorCode::Usage, "role " + ref + " is configured under several issuers (" + list +
                                          "); name one as ISSUER:ROLE");
    }
    return {found.empty() ? config_.issuer : *found.begin(), ref};
}

std::vector<std::string> TokenManager::issuers() const {
    std::set<std::string> s{config_.issuer};
    for (const auto &[project, rs] : config_.roles)
        if (!rs.issuer.empty()) s.insert(rs.issuer);
    return {s.begin(), s.end()};
}

TokenSpec TokenManager::spec_for(const std::string &path, Access access, bool anonymous_ok) const {
    const std::string &pub = config_.public_path;
    bool is_public = !pub.empty() && (path == pub || util::starts_with(path, pub + "/"));
    if (access == Access::Read && is_public && anonymous_ok) return {"", ""};
    if (!config_.role.empty()) return spec(config_.role);
    std::string project = project_of(path);
    if (project.empty()) {
        // Listing the namespace root (/amsc) is allowed anonymously over WebDAV.
        if (access == Access::Read) {
            if (anonymous_ok) return {"", ""};
            RoleSet rs = config_.roles_for("amsc");
            return {rs.issuer, rs.read};
        }
        throw Error(ErrorCode::Usage, "cannot determine the project for " + path + "; specify a role with --role ROLE");
    }
    RoleSet rs = config_.roles_for(project);
    return {rs.issuer, access == Access::Read ? rs.read : rs.write};
}

std::string TokenManager::role_for(const std::string &path, Access access, bool anonymous_ok) const {
    return spec_for(path, access, anonymous_ok).role;
}

std::string TokenManager::token_file(const TokenSpec &spec) const {
    std::string dir = config_.token_dir;
    if (dir.empty()) dir = util::getenv_str("XDG_RUNTIME_DIR");
    if (dir.empty()) dir = util::temp_dir();
    long uid = util::current_uid();
    std::string who = uid >= 0 ? std::to_string(uid) : user_name();
    std::string name = "fdp_bt_u" + who + "_" + (spec.issuer.empty() ? config_.issuer : spec.issuer) + "_" +
                       (spec.role.empty() ? "default" : spec.role);
    return util::join_path(dir, name);
}

std::string infer_role(const TokenInfo &info, const std::string &issuer) {
    std::string prefix = "/" + issuer + "/";
    for (const auto &g : info.groups) {
        if (!issuer.empty() && util::starts_with(g, prefix)) {
            std::string r = g.substr(prefix.size());
            if (!r.empty() && r.find('/') == std::string::npos) return r;
        }
    }
    for (const auto &g : info.groups) {
        auto parts = util::split(g, '/');
        if (parts.size() == 2) return parts[1];
    }
    return "";
}

std::string infer_issuer_alias(const TokenInfo &info, const std::string &issuer) {
    std::string prefix = "/" + issuer + "/";
    for (const auto &g : info.groups)
        if (!issuer.empty() && (g == "/" + issuer || util::starts_with(g, prefix))) return issuer;
    for (size_t depth : {2, 1})   // "/vo/role", then an issuer-default token's "/vo"
        for (const auto &g : info.groups) {
            auto parts = util::split(g, '/');
            if (parts.size() == depth) return parts[0];
        }
    return "";
}

namespace {

// Regular file owned by the current user (anyone can create files in /tmp).
bool own_regular_file(const std::string &path) {
#if defined(_WIN32)
    return util::is_file(path);
#else
    struct stat st;   // lstat: a symlink is not the user's file, whatever it points to
    if (lstat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    return st.st_uid == getuid() && st.st_size > 0 && st.st_size < 65536;
#endif
}

}  // namespace

std::vector<TokenInfo> TokenManager::discover() const {
    long uid = util::current_uid();
    std::string who = uid >= 0 ? std::to_string(uid) : user_name();
    std::string fdp_prefix = "fdp_bt_u" + who + "_";
    std::string ht_name = "bt_u" + who;

    // An explicit token.dir confines the scan (and keeps tests isolated).
    std::vector<std::string> dirs;
    if (!config_.token_dir.empty()) {
        dirs = {config_.token_dir};
    } else {
        dirs = {util::getenv_str("XDG_RUNTIME_DIR"), util::temp_dir()};
#if !defined(_WIN32)
        dirs.push_back("/tmp");
#endif
    }
    struct Found {
        std::string path, role, alias;   // role/alias from the file name; "\x01" = infer from the token
    };
    std::vector<Found> files;
    const std::string infer = "\x01";
    std::vector<std::string> known = issuers();
    std::sort(known.begin(), known.end(), [](const std::string &a, const std::string &b) { return a.size() > b.size(); });
    std::set<std::string> seen_dirs, seen_files;
    auto add_file = [&](const std::string &path, const std::string &role, const std::string &alias) {
        std::error_code ec;
        std::string canon = std::filesystem::weakly_canonical(path, ec).string();
        if (ec) canon = path;
        if (seen_files.insert(canon).second) files.push_back({path, role, alias});
    };
    for (const auto &d : dirs) {
        if (d.empty() || !util::is_dir(d)) continue;
        std::error_code ec;
        std::string canon = std::filesystem::canonical(d, ec).string();
        if (!seen_dirs.insert(ec ? d : canon).second) continue;
        for (auto it = std::filesystem::directory_iterator(d, std::filesystem::directory_options::skip_permission_denied, ec);
             !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
            std::string name = it->path().filename().string();
            if (util::starts_with(name, fdp_prefix)) {
                std::string rest = name.substr(fdp_prefix.size());   // <issuer>_<role>
                std::string role, alias;
                // Known issuers first, longest first: an issuer name may contain '_'.
                for (const auto &iss : known)
                    if (util::starts_with(rest, iss + "_")) {
                        alias = iss;
                        role = rest.substr(iss.size() + 1);
                        break;
                    }
                if (alias.empty()) {
                    if (auto p = rest.find('_'); p != std::string::npos) {
                        alias = rest.substr(0, p);
                        role = rest.substr(p + 1);
                    }
                }
                if (role == "default") role.clear();
                add_file(it->path().string(), role, alias);
            } else if (name == ht_name ||
                       (util::starts_with(name, ht_name) && std::string("-_.").find(name[ht_name.size()]) != std::string::npos)) {
                add_file(it->path().string(), infer, infer);
            }
        }
    }
    // token.honor_env=false: the environment's token is not a candidate at all.
    if (!env_token_file_.empty() && config_.honor_env_token) add_file(env_token_file_, infer, infer);
    if (!config_.token_file.empty()) add_file(config_.token_file, infer, infer);

    std::vector<TokenInfo> out;
    for (const auto &[path, role, alias] : files) {
        if (!own_regular_file(path)) continue;
        try {
            TokenInfo info = decode_token(read_token_text(path));
            info.source = path;
            info.role = role == infer ? infer_role(info, config_.issuer) : role;
            info.issuer_alias = alias == infer ? infer_issuer_alias(info, config_.issuer) : alias;
            out.push_back(std::move(info));
        } catch (const Error &) {
            // not a JWT (e.g. a vault token or an unrelated file)
        }
    }
    std::sort(out.begin(), out.end(), [](const TokenInfo &a, const TokenInfo &b) {
        if (a.role != b.role) return a.role < b.role;
        if (a.issuer_alias != b.issuer_alias) return a.issuer_alias < b.issuer_alias;
        return a.expires > b.expires;
    });
    return out;
}

std::optional<TokenInfo> TokenManager::cached(const TokenSpec &spec_in) const {
    TokenSpec spec = spec_in;
    if (spec.issuer.empty()) spec.issuer = config_.issuer;
    std::optional<TokenInfo> own;
    std::string f = token_file(spec);
    // As in discover(): a regular file owned by the user, not a symlink or a
    // file planted by someone else (the cache may live in /tmp).
    if (own_regular_file(f)) {
        try {
            TokenInfo info = decode_token(read_token_text(f));
            info.source = f;
            info.role = spec.role;
            info.issuer_alias = spec.issuer;
            own = info;
        } catch (const Error &) {
        }
    }
    if (own && own->seconds_left() > config_.min_lifetime) return own;
    if (spec.role.empty()) return own;
    // A token for the same (issuer, role) written elsewhere (plain
    // htgettoken -i ISSUER -r ROLE).  The role alone is not enough: other
    // issuers use the same role names (amsc:novaread vs nova:novaread).
    for (auto &t : discover()) {
        if (t.role == spec.role && t.issuer_alias == spec.issuer && t.source != f &&
            (!own || t.expires > own->expires))
            return t;
    }
    return own;
}

std::optional<TokenInfo> TokenManager::override_token() const {
    if (!config_.token_file.empty()) {
        if (!util::is_file(config_.token_file))
            throw Error(ErrorCode::Auth, "token file " + config_.token_file + " does not exist");
        TokenInfo info = decode_token(read_token_text(config_.token_file));
        info.source = config_.token_file;
        return info;
    }
    if (!config_.honor_env_token) return std::nullopt;
    if (!env_token_.empty()) {
        TokenInfo info = decode_token(env_token_);
        info.source = "$BEARER_TOKEN";
        return info;
    }
    const std::string &envf = env_token_file_;
    if (!envf.empty() && util::is_file(envf)) {
        TokenInfo info = decode_token(read_token_text(envf));
        info.source = envf;
        return info;
    }
    return std::nullopt;
}

std::string TokenManager::htgettoken_path() const {
    std::string p = util::which(config_.htgettoken);
    if (p.empty() && config_.htgettoken == "htgettoken") {
        // Fall back to an active virtual environment (bootstrap installs it there).
        std::string venv = util::getenv_str("VIRTUAL_ENV");
        if (!venv.empty()) {
#if defined(_WIN32)
            p = util::which(util::join_path(venv, "Scripts\\htgettoken.exe"));
#else
            p = util::which(util::join_path(venv, "bin/htgettoken"));
#endif
        }
    }
    if (p.empty() && config_.htgettoken == "htgettoken") {
        // A helper shipped with the executable: next to it (CLIs in
        // FDP Browser.app/Contents/Helpers, libexec installs) or in
        // ../Helpers (the app's own Contents/MacOS executable).
        std::string dir = util::executable_dir();
        if (!dir.empty()) {
#if defined(_WIN32)
            p = util::which(util::join_path(dir, "htgettoken.exe"));
#else
            for (const char *rel : {"htgettoken", "../Helpers/htgettoken"}) {
                p = util::which(util::join_path(dir, rel));
                if (!p.empty()) break;
            }
#endif
        }
    }
    return p;
}

// Issuer and role become htgettoken arguments and part of a file name, and a
// role may be derived from a remote directory name (/amsc/<project>).
static void check_name(const std::string &what, const std::string &name) {
    bool ok = name.empty() || name[0] != '-';
    for (unsigned char c : name) ok = ok && (std::isalnum(c) || c == '_' || c == '-' || c == '.' || c == '+' || c == '@');
    if (!ok) throw Error(ErrorCode::Usage, "invalid " + what + " name '" + name + "' (letters, digits and _ - . + @)");
}

TokenInfo TokenManager::get(const TokenSpec &spec_in, bool interactive, bool force, bool headless) {
    std::lock_guard<std::mutex> lock(mutex_);
    TokenSpec spec = spec_in;
    if (spec.issuer.empty()) spec.issuer = config_.issuer;
    check_name("issuer", spec.issuer);
    check_name("role", spec.role);
    if (!force) {
        if (auto c = cached(spec); c && c->seconds_left() > config_.min_lifetime) return *c;
    }
    std::string exe = htgettoken_path();
    if (exe.empty())
        throw Error(ErrorCode::Auth, "htgettoken not found (token.htgettoken = '" + config_.htgettoken +
                                         "'); install it or set FDP_TOKEN_HTGETTOKEN");
    const std::string target = token_file(spec);
    util::make_dirs(std::filesystem::path(target).parent_path().string());

    // One htgettoken run.  force: write to a new file and replace the cached
    // token only when htgettoken succeeded, so a failed renewal leaves the
    // old one usable.  A new -o file also makes htgettoken fetch instead of
    // reusing it.
    auto run_htgettoken = [&](std::int64_t minsecs) {
        std::string out = force ? target + ".new" : target;
        if (force) std::remove(out.c_str());
        std::vector<std::string> argv = {exe, "-a", config_.vault, "-i", spec.issuer};
        if (!spec.role.empty()) {
            argv.push_back("-r");
            argv.push_back(spec.role);
        }
        argv.push_back("-o");
        argv.push_back(out);
        argv.push_back("--minsecs=" + std::to_string(minsecs));
        if (!interactive) argv.push_back("--nooidc");
        if (headless) argv.push_back("--headless");
        if (!config_.ca_file.empty()) argv.push_back("--cafile=" + config_.ca_file);
        if (!config_.ca_path.empty()) argv.push_back("--capath=" + config_.ca_path);

        std::vector<std::string> tail;
        std::function<void(const std::string &)> on_line;
        OutputCallback output;
        {
            std::lock_guard<std::mutex> olock(output_mutex_);
            output = output_;
        }
        if (output) {
            on_line = [&](const std::string &line) {
                tail.push_back(line);
                if (tail.size() > 8) tail.erase(tail.begin());
                output(line);
            };
        }
        int rc = process::run(argv, on_line);
        if (rc != 0) {
            std::string msg = "htgettoken failed for issuer " + spec.issuer +
                              (spec.role.empty() ? "" : " role " + spec.role) + " (exit " + std::to_string(rc) + ")";
            if (!tail.empty()) msg += ": " + tail.back();
            if (!interactive) msg += "; an interactive login may be required (fdp-token get --role " + spec.str() + ")";
            if (force) std::remove(out.c_str());
            throw Error(ErrorCode::Auth, msg);
        }
        if (force) {
            std::error_code ec;
            std::filesystem::rename(out, target, ec);
            if (ec) {   // Windows: rename does not replace an existing file
                std::filesystem::remove(target, ec);
                std::filesystem::rename(out, target, ec);
            }
            if (ec) throw Error(ErrorCode::Generic, "cannot replace " + target + ": " + ec.message());
        }
    };

    // Vault keeps the last access token per role and returns it while it
    // has more than --minsecs left, so a plain rerun of htgettoken only
    // hands back the same (aged) token.  force asks for a newly issued one:
    // --minsecs = full lifetime - 60 s, the lifetime (exp - iat) taken from
    // the cached token, else learnt from the first answer (one retry).
    const std::int64_t normal_minsecs = config_.min_lifetime + 60;
    auto fresh_minsecs = [&](const std::optional<TokenInfo> &t) -> std::int64_t {
        if (!t || t->issued_at <= 0 || t->expires <= t->issued_at) return 0;
        std::int64_t m = t->expires - t->issued_at - 60;
        return m > normal_minsecs ? m : 0;
    };
    std::int64_t minsecs = force ? fresh_minsecs(cached(spec)) : 0;
    run_htgettoken(minsecs > 0 ? minsecs : normal_minsecs);
    if (force && minsecs == 0) {
        auto t = cached(spec);
        std::int64_t m = fresh_minsecs(t);
        std::int64_t age = t ? std::int64_t(std::time(nullptr)) - t->issued_at : 0;
        if (m > 0 && age > 120) run_htgettoken(m);
    }
    const std::string &out = target;
    auto c = cached(spec);
    if (!c) throw Error(ErrorCode::Auth, "htgettoken succeeded but no token was written to " + out);
    return *c;
}

std::string TokenChoice::summary() const {
    if (reason == "anonymous") return "no token (public read)";
    if (reason == "fetch") return "role " + ref() + ": no valid token, htgettoken would run";
    if (reason == "missing") return "role " + ref() + ": no valid token (fdp-token get --role " + ref() + ")";
    if (!token) return reason;
    std::string who = token->role.empty() ? "(default role)" : token->role;
    if (!token->issuer_alias.empty()) who = token->issuer_alias + ":" + who;
    std::string why = reason == "override" ? "override"
                      : reason == "forced" ? "forced role"
                      : reason == "mapped" ? "roles map"
                      : reason == "scope"  ? "storage scope covers the path; map wants " + ref()
                                           : "cached, below min_lifetime";
    std::string left = token->expired() ? "expired" : human_duration(token->seconds_left()) + " left";
    std::string out = who + ", " + left + ", " + token->source + " (" + why + ")";
    if (!covers) out += "; warning: its storage scopes do not cover this path";
    return out;
}

std::string TokenChoice::to_json() const {
    json::bj::object o;
    o["role"] = role;
    o["issuer"] = issuer;
    o["ref"] = ref();
    o["reason"] = reason;
    o["covers"] = covers;
    o["summary"] = summary();
    o["token"] = token ? json::parse(token->to_json(), "token") : json::bj::value(nullptr);
    return json::serialize(o);
}

TokenChoice TokenManager::choose(const std::string &path, Access access, bool anonymous_ok) const {
    TokenChoice ch;
    // Public reads go out without a token: a token whose scopes do not cover
    // the public area can make dCache refuse an otherwise anonymous read.
    TokenSpec want = spec_for(path, access, anonymous_ok);
    ch.role = want.role;
    ch.issuer = want.role.empty() ? std::string() : want.issuer;
    if (ch.role.empty()) {
        ch.reason = "anonymous";
        return ch;
    }
    auto pick = [&](std::optional<TokenInfo> t, const char *why) {
        ch.covers = t->allows(access, path, config_.base_path);
        ch.token = std::move(t);
        ch.reason = why;
        return ch;
    };
    // A forced token file wins; the environment token is used unless a role
    // was forced explicitly (-r), in which case the managed token is used.
    if (!config_.token_file.empty() || config_.role.empty()) {
        if (auto o = override_token()) return pick(o, "override");
    }
    auto alive = [&](const std::optional<TokenInfo> &t) { return t && t->seconds_left() > config_.min_lifetime; };
    auto mapped = cached(want);
    if (config_.role.empty()) {
        // The roles map is a guess; a cached token whose storage scopes cover
        // the path is authoritative (e.g. duneread also covers
        // /amsc/neutrino/dune).
        auto usable = [&](const std::optional<TokenInfo> &t) {
            return alive(t) && t->has_storage_scopes() && t->allows(access, path, config_.base_path);
        };
        if (usable(mapped)) return pick(mapped, "mapped");
        // Any token on disk, whatever its role (e.g. novaendwrite also
        // grants storage.read:/amsc/novaend, where the map guesses novaendread).
        // Only tokens of the issuer the role belongs to: scopes are relative
        // to an issuer's storage, so another issuer's storage.read:/ means
        // nothing here.
        for (auto &t : discover())
            if (t.issuer_alias == want.issuer && usable(std::optional<TokenInfo>(t))) return pick(t, "scope");
        // No fallback to "any token": dCache confines a token to its scopes,
        // so a token for /amsc/dune cannot read /amsc/public over XRootD.
    }
    if (!allow_fetch_.load()) {
        if (mapped && !mapped->expired()) return pick(mapped, config_.role.empty() ? "cached" : "forced");
        ch.reason = "missing";
        return ch;
    }
    // get() returns the cached token while it has min_lifetime left.
    if (alive(mapped)) return pick(mapped, config_.role.empty() ? "mapped" : "forced");
    ch.reason = "fetch";
    return ch;
}

std::optional<TokenInfo> TokenManager::for_path(const std::string &path, Access access, bool anonymous_ok) {
    TokenChoice ch = choose(path, access, anonymous_ok);
    if (ch.reason == "anonymous") return std::nullopt;
    if (ch.token) return ch.token;
    if (ch.reason == "missing")
        throw Error(ErrorCode::Auth, "no valid cached token for role " + ch.ref() + " (fdp-token get --role " + ch.ref() + ")");
    return get({ch.issuer, ch.role}, interactive_.load(), false, headless_.load());
}

bool TokenManager::destroy(const TokenSpec &spec) {
    std::string f = token_file(spec);
    if (!util::is_file(f)) return false;
    return std::remove(f.c_str()) == 0;
}

}  // namespace fdp
