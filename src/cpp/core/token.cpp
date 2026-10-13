// token.cpp - bearer tokens via htgettoken.
#include <fdp/error.hpp>
#include <fdp/token.hpp>

#include "json.hpp"
#include "process.hpp"
#include "util.hpp"

#include <cstdio>
#include <filesystem>
#include <set>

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
    o["sub"] = subject;
    o["iss"] = issuer;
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
    : config_(config), env_token_(util::trim(util::getenv_str("BEARER_TOKEN"))),
      env_token_file_(util::getenv_str("BEARER_TOKEN_FILE")) {}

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

std::string TokenManager::role_for(const std::string &path, Access access, bool anonymous_ok) const {
    const std::string &pub = config_.public_path;
    bool is_public = !pub.empty() && (path == pub || util::starts_with(path, pub + "/"));
    if (access == Access::Read && is_public && anonymous_ok) return "";
    if (!config_.role.empty()) return config_.role;
    std::string project = project_of(path);
    if (project.empty()) {
        // Listing the namespace root (/amsc) is allowed anonymously over WebDAV.
        if (access == Access::Read) return anonymous_ok ? "" : config_.roles_for("amsc").read;
        throw Error(ErrorCode::Usage, "cannot determine the project for " + path + "; specify a role with -r ROLE");
    }
    RoleSet rs = config_.roles_for(project);
    return access == Access::Read ? rs.read : rs.write;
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

std::optional<TokenInfo> TokenManager::cached(const TokenSpec &spec) const {
    std::string f = token_file(spec);
    if (!util::is_file(f)) return std::nullopt;
    try {
        TokenInfo info = decode_token(read_token_text(f));
        info.source = f;
        return info;
    } catch (const Error &) {
        return std::nullopt;
    }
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
    return p;
}

TokenInfo TokenManager::get(const TokenSpec &spec_in, bool interactive, bool force, bool headless) {
    std::lock_guard<std::mutex> lock(mutex_);
    TokenSpec spec = spec_in;
    if (spec.issuer.empty()) spec.issuer = config_.issuer;
    if (!force) {
        if (auto c = cached(spec); c && c->seconds_left() > config_.min_lifetime) return *c;
    }
    std::string exe = htgettoken_path();
    if (exe.empty())
        throw Error(ErrorCode::Auth, "htgettoken not found (token.htgettoken = '" + config_.htgettoken +
                                         "'); install it or set FDP_TOKEN_HTGETTOKEN");
    std::string out = token_file(spec);
    util::make_dirs(std::filesystem::path(out).parent_path().string());
    if (force) std::remove(out.c_str());

    std::vector<std::string> argv = {exe, "-a", config_.vault, "-i", spec.issuer};
    if (!spec.role.empty()) {
        argv.push_back("-r");
        argv.push_back(spec.role);
    }
    argv.push_back("-o");
    argv.push_back(out);
    argv.push_back("--minsecs=" + std::to_string(config_.min_lifetime + 60));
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
        if (!interactive) msg += "; an interactive login may be required (fdp-token get -r " + spec.role + ")";
        throw Error(ErrorCode::Auth, msg);
    }
    auto c = cached(spec);
    if (!c) throw Error(ErrorCode::Auth, "htgettoken succeeded but no token was written to " + out);
    return *c;
}

std::optional<TokenInfo> TokenManager::for_path(const std::string &path, Access access, bool anonymous_ok) {
    // Public reads go out without a token: a token whose scopes do not cover
    // the public area can make dCache refuse an otherwise anonymous read.
    std::string role = role_for(path, access, anonymous_ok);
    if (role.empty()) return std::nullopt;
    // A forced token file wins; the environment token is used unless a role
    // was forced explicitly (-r), in which case the managed token is used.
    if (!config_.token_file.empty() || config_.role.empty()) {
        if (auto o = override_token()) return o;
    }
    if (config_.role.empty()) {
        // The roles map is a guess; a cached token whose storage scopes cover
        // the path is authoritative (e.g. duneread also covers
        // /amsc/neutrino/dune).  Never starts a login.
        auto usable = [&](const std::optional<TokenInfo> &t) {
            return t && t->seconds_left() > config_.min_lifetime && t->has_storage_scopes() &&
                   t->allows(access, path, config_.base_path);
        };
        auto mapped = cached(spec(role));
        if (usable(mapped)) return mapped;
        std::set<std::string> roles;
        for (const auto &[project, rs0] : config_.roles) {
            RoleSet rs = config_.roles_for(project);
            roles.insert(rs.read);
            roles.insert(rs.write);
        }
        roles.erase(role);
        for (const auto &r : roles)
            if (auto t = cached(spec(r)); usable(t)) return t;
        // No fallback to "any token": dCache confines a token to its scopes,
        // so a token for /amsc/dune cannot read /amsc/public over XRootD.
    }
    if (!allow_fetch_.load()) {
        auto c = cached(spec(role));
        if (!c || c->expired())
            throw Error(ErrorCode::Auth, "no valid cached token for role " + role + " (fdp-token get -r " + role + ")");
        return c;
    }
    return get(spec(role), interactive_.load(), false, headless_.load());
}

bool TokenManager::destroy(const TokenSpec &spec) {
    std::string f = token_file(spec);
    if (!util::is_file(f)) return false;
    return std::remove(f.c_str()) == 0;
}

}  // namespace fdp
