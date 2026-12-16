// metacat.cpp - MetaCat REST client (protocol as in fermitools/metacat webapi.py).
#include <fdp/error.hpp>
#include <fdp/metacat.hpp>

#include "../core/http.hpp"
#include "../core/json.hpp"
#include "../core/util.hpp"

#include <cstdio>

namespace fdp {

namespace {

constexpr long kInvalidMetadata = 488;   // MetaCat INVALID_METADATA_ERROR_CODE

// MetaCat answers either application/json (possibly {"results": ...} or
// {"error": {...}}) or application/json-seq (RS-prefixed lines).  Normalise
// to one JSON value: an array for json-seq, the payload otherwise.
json::bj::value unpack(const http::Response &r, const std::string &what) {
    std::string ctype = util::lower(r.header("content-type"));
    auto unwrap = [&](json::bj::value v) -> json::bj::value {
        if (v.is_object()) {
            auto &o = v.as_object();
            if (o.contains("results")) return o["results"];
            if (o.contains("error")) {
                const auto &e = o["error"];
                std::string msg = e.is_object() ? json::get_string(e.as_object(), "type") + ": " +
                                                      json::get_string(e.as_object(), "value")
                                                : json::serialize(e);
                throw Error(ErrorCode::Server, what + ": " + msg);
            }
        }
        return v;
    };
    if (ctype.find("json-seq") != std::string::npos) {
        json::bj::array arr;
        for (auto line : util::split(r.body, '\n')) {
            while (!line.empty() && (line[0] == '\x1e' || std::isspace(static_cast<unsigned char>(line[0]))))
                line.erase(0, 1);
            line = util::trim(line);
            if (line.empty()) continue;
            arr.push_back(unwrap(json::parse(line, what)));
        }
        return arr;
    }
    std::string body = r.body;
    while (!body.empty() && body[0] == '\x1e') body.erase(0, 1);
    if (util::trim(body).empty()) return json::bj::array();
    return unwrap(json::parse(body, what));
}

[[noreturn]] void raise_metacat(const http::Response &r, const std::string &what) {
    if (!r.error.empty() || r.aborted) http::raise(r, what);
    std::string detail = util::trim(r.body);
    if (detail.size() > 500) detail = detail.substr(0, 500) + "...";
    std::string msg = what + ": HTTP " + std::to_string(r.status) + (detail.empty() ? "" : " (" + detail + ")");
    switch (r.status) {
    case kInvalidMetadata: throw Error(ErrorCode::Usage, what + ": invalid metadata: " + detail, r.status);
    case 400: throw Error(ErrorCode::Usage, msg, r.status);
    case 401:
    case 403: throw Error(ErrorCode::Auth, msg, r.status);
    case 404: throw Error(ErrorCode::NotFound, msg, r.status);
    case 409: throw Error(ErrorCode::Exists, msg, r.status);
    default: throw Error(ErrorCode::Server, msg, r.status);
    }
}

std::string strip_slash(std::string s) {
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

std::string mql_quote(const std::string &s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'' || c == '\\') out += '\\';
        out += c;
    }
    return out + "'";
}

}  // namespace

std::int64_t MetaCatSession::seconds_left() const {
    return expires ? expires - util::now_epoch() : (1LL << 30);
}

MetaCat::MetaCat(const Config &config, TokenManager &tokens) : config_(config), tokens_(tokens) {
    default_token_file_ = config_.metacat_token_file.empty();
    if (default_token_file_) config_.metacat_token_file = util::join_path(user_config_dir(), "metacat_token");
}

namespace {

// Session file: {"token": ..., "service": <endpoints.metacat>, "auth": ...}
// since 0.20.0.  Before, and in files written by hand, the bare token.
struct StoredSession {
    std::string token, service;
};

StoredSession load_session(const std::string &file) {
    StoredSession s;
    std::string text = util::trim(util::read_file(file));
    if (text.empty() || text[0] != '{') {
        s.token = text;
        return s;
    }
    try {
        auto v = json::parse(text, "MetaCat session file " + file);
        if (v.is_object()) {
            s.token = json::get_string(v.as_object(), "token");
            s.service = json::get_string(v.as_object(), "service");
        }
    } catch (const Error &) {
        // damaged: as if not logged in
    }
    return s;
}

}  // namespace

// A session is only used with the catalog it was issued for: endpoints.metacat
// can change through a config file, .env or the environment.  A bare token has
// no such record; it is accepted only from a file named by metacat.token_file
// (the user put it there), not from the default location.
std::string MetaCat::usable_token(std::string *why) const {
    const std::string &file = config_.metacat_token_file;
    if (!util::is_file(file)) {
        if (why) *why = "not logged in to MetaCat (fdp-meta login)";
        return "";
    }
    StoredSession s = load_session(file);
    if (s.service.empty() ? !default_token_file_ : s.service == strip_slash(config_.metacat_url)) return s.token;
    if (why)
        *why = s.service.empty() ? "the MetaCat session was saved by an older version; log in again (fdp-meta login)"
                                 : "the MetaCat session belongs to " + s.service + ", not to " +
                                       strip_slash(config_.metacat_url) + " (fdp-meta login)";
    return "";
}

std::optional<MetaCatSession> MetaCat::session() const {
    std::string raw = usable_token(nullptr);
    if (raw.empty()) return std::nullopt;
    MetaCatSession s;
    s.token_file = config_.metacat_token_file;
    s.service = load_session(config_.metacat_token_file).service;
    try {
        TokenInfo t = decode_token(raw);
        s.user = t.subject;
        s.expires = t.expires;
    } catch (const Error &) {
        // Not a JWT: keep it, expiry unknown.
    }
    return s;
}

std::string MetaCat::session_token() const {
    std::string why, raw = usable_token(&why);
    if (raw.empty()) throw Error(ErrorCode::Auth, why.empty() ? "empty MetaCat session (fdp-meta login)" : why);
    auto s = session();
    if (s && s->seconds_left() <= 0) throw Error(ErrorCode::Auth, "MetaCat session expired (fdp-meta login)");
    return raw;
}

MetaCatSession MetaCat::login(const std::string &username, const std::string &role) {
    std::string user = username.empty() ? config_.metacat_username : username;
    if (user.empty()) user = user_name();
    TokenInfo bearer;
    if (auto o = tokens_.override_token(); o && role.empty() && config_.role.empty()) {
        bearer = *o;
    } else {
        bearer = tokens_.get(tokens_.spec(role.empty() ? config_.role : role));
    }
    auto req = http::make_request(config_, "GET",
                                  strip_slash(config_.metacat_auth_url) + "/auth?method=token&username=" +
                                      http::url_encode(user));
    req.origin_headers.push_back("Authorization: bearer " + bearer.raw);
    auto r = http::perform_retry(req, config_.retries);
    if (!r.ok()) raise_metacat(r, "MetaCat login as " + user);
    std::string tok = r.header("x-authentication-token");
    if (tok.empty()) throw Error(ErrorCode::Auth, "MetaCat login: server returned no X-Authentication-Token");
    json::bj::object o;
    o["token"] = tok;
    o["service"] = strip_slash(config_.metacat_url);
    o["auth"] = strip_slash(config_.metacat_auth_url);
    util::write_file_private(config_.metacat_token_file, json::serialize(o) + "\n");
    auto s = session();
    if (!s) throw Error(ErrorCode::Generic, "cannot read back the MetaCat session from " + config_.metacat_token_file);
    if (s->user.empty()) s->user = user;
    return *s;
}

bool MetaCat::logout() {
    if (!util::is_file(config_.metacat_token_file)) return false;
    return std::remove(config_.metacat_token_file.c_str()) == 0;
}

std::string MetaCat::get(const std::string &uri, bool auth) {
    auto req = http::make_request(config_, "GET", strip_slash(config_.metacat_url) + "/" + uri);
    req.headers.push_back("Accept: application/json-seq, application/json, text/json");
    if (auth) req.origin_headers.push_back("X-Authentication-Token: " + session_token());
    else if (auto s = session(); s && s->seconds_left() > 0)
        req.origin_headers.push_back("X-Authentication-Token: " + usable_token(nullptr));
    auto r = http::perform_retry(req, config_.retries);
    if (!r.ok()) raise_metacat(r, "GET " + uri);
    return json::serialize(unpack(r, "GET " + uri));
}

std::string MetaCat::post(const std::string &uri, const std::string &body, bool auth) {
    auto req = http::make_request(config_, "POST", strip_slash(config_.metacat_url) + "/" + uri);
    req.headers.push_back("Accept: application/json-seq, application/json, text/json");
    req.headers.push_back("Content-Type: text/json");
    if (auth) req.origin_headers.push_back("X-Authentication-Token: " + session_token());
    else if (auto s = session(); s && s->seconds_left() > 0)
        req.origin_headers.push_back("X-Authentication-Token: " + usable_token(nullptr));
    req.body = body;
    req.has_body = true;
    // Writes are not idempotent: only reads are retried.
    auto r = auth ? http::perform(req) : http::perform_retry(req, config_.retries);
    if (!r.ok()) raise_metacat(r, "POST " + uri);
    return json::serialize(unpack(r, "POST " + uri));
}

std::string MetaCat::server_version() {
    auto req = http::make_request(config_, "GET", strip_slash(config_.metacat_url) + "/data/version");
    auto r = http::perform_retry(req, config_.retries);
    if (!r.ok()) raise_metacat(r, "GET data/version");
    return util::trim(r.body);
}

std::string MetaCat::namespaces() { return get("data/namespaces", false); }

std::string MetaCat::get_namespace(const std::string &name) {
    return get("data/namespace?name=" + http::url_encode(name), false);
}

std::string MetaCat::datasets(const std::string &namespace_pattern) {
    std::string all = get("data/datasets?with_counts=no", false);
    if (namespace_pattern.empty() || namespace_pattern == "*") return all;
    // Simple glob on the namespace: '*' and '?'.
    auto match = [](const std::string &pat, const std::string &s) {
        size_t p = 0, i = 0, star = std::string::npos, mark = 0;
        while (i < s.size()) {
            if (p < pat.size() && (pat[p] == '?' || pat[p] == s[i])) {
                ++p;
                ++i;
            } else if (p < pat.size() && pat[p] == '*') {
                star = p++;
                mark = i;
            } else if (star != std::string::npos) {
                p = star + 1;
                i = ++mark;
            } else {
                return false;
            }
        }
        while (p < pat.size() && pat[p] == '*') ++p;
        return p == pat.size();
    };
    json::bj::array out;
    auto v = json::parse(all, "datasets");
    if (v.is_array())
        for (auto &d : v.as_array())
            if (d.is_object() && match(namespace_pattern, json::get_string(d.as_object(), "namespace")))
                out.push_back(d);
    return json::serialize(out);
}

std::string MetaCat::dataset(const std::string &did) {
    return get("data/dataset?dataset=" + http::url_encode(did), false);
}

std::string MetaCat::dataset_files(const std::string &did, bool with_metadata) {
    return get("data/dataset_files?dataset=" + http::url_encode(did) + "&with_metadata=" +
                   (with_metadata ? "yes" : "no") + "&include_retired_files=no",
               false);
}

std::string MetaCat::file(const std::string &did, bool with_metadata, bool with_provenance, bool with_datasets) {
    std::string uri = std::string("data/file?with_metadata=") + (with_metadata ? "yes" : "no") +
                      "&with_provenance=" + (with_provenance ? "yes" : "no") +
                      "&with_datasets=" + (with_datasets ? "yes" : "no");
    if (util::starts_with(did, "fid:")) {
        uri += "&fid=" + http::url_encode(did.substr(4));
    } else {
        auto colon = did.find(':');
        if (colon == std::string::npos) throw Error(ErrorCode::Usage, "file DID must be namespace:name, got '" + did + "'");
        uri += "&name=" + http::url_encode(did.substr(colon + 1)) + "&namespace=" + http::url_encode(did.substr(0, colon));
    }
    return get(uri, false);
}

std::string MetaCat::query(const std::string &mql, bool with_metadata, const std::string &default_namespace) {
    std::string uri = std::string("data/query?with_meta=") + (with_metadata ? "yes" : "no") + "&with_provenance=no";
    if (!default_namespace.empty()) uri += "&namespace=" + http::url_encode(default_namespace);
    uri += "&trimquery=" + http::url_encode(mql.substr(0, 255));
    return post(uri, mql, false);
}

std::string MetaCat::find_by_path(const std::string &storage_path) {
    std::string name = util::base_name(storage_path);
    auto matches = [&](const json::bj::value &f) {
        if (!f.is_object()) return false;
        auto it = f.as_object().find("metadata");
        if (it == f.as_object().end() || !it->value().is_object()) return false;
        const auto &m = it->value().as_object();
        if (json::get_string(m, "fn.path") == storage_path) return true;
        std::string loc = json::get_string(m, "AmSC.common.location");
        return !loc.empty() && util::ends_with(percent_decode(loc), storage_path);
    };
    json::bj::array out;
    // Name lookups are indexed and fast; fall back to an fn.path query when
    // the MetaCat name carries directories (--nsubdirs) or differs.
    auto v = json::parse(query("files where name = " + mql_quote(name), true), "query");
    if (v.is_array())
        for (auto &f : v.as_array())
            if (matches(f)) out.push_back(f);
    if (out.empty()) {
        v = json::parse(query("files where fn.path = " + mql_quote(storage_path), true), "query");
        if (v.is_array())
            for (auto &f : v.as_array()) out.push_back(f);
    }
    return json::serialize(out);
}

std::string MetaCat::create_namespace(const std::string &name, const std::string &owner_role,
                                      const std::string &description) {
    std::string uri = "data/create_namespace?name=" + http::url_encode(name);
    if (!owner_role.empty()) uri += "&owner_role=" + http::url_encode(owner_role);
    if (!description.empty()) uri += "&description=" + http::url_encode(description);
    return get(uri, true);
}

std::string MetaCat::create_dataset(const std::string &did, const std::string &metadata_json,
                                    const std::string &description) {
    auto colon = did.find(':');
    if (colon == std::string::npos) throw Error(ErrorCode::Usage, "dataset must be namespace:name, got '" + did + "'");
    json::bj::object p;
    p["namespace"] = did.substr(0, colon);
    p["name"] = did.substr(colon + 1);
    p["frozen"] = false;
    p["monotonic"] = false;
    p["metadata"] = json::parse(metadata_json.empty() ? "{}" : metadata_json, "dataset metadata");
    p["metadata_requirements"] = nullptr;
    p["description"] = description;
    p["files_query"] = nullptr;
    p["subsets_query"] = nullptr;
    return post("data/create_dataset", json::serialize(p), true);
}

std::string MetaCat::update_dataset(const std::string &did, const std::string &metadata_json, const std::string &mode,
                                    const std::string &description) {
    json::bj::object p;
    if (!metadata_json.empty()) {
        p["mode"] = mode;
        p["metadata"] = json::parse(metadata_json, "dataset metadata");
    }
    if (!description.empty()) p["description"] = description;
    return post("data/update_dataset?dataset=" + http::url_encode(did), json::serialize(p), true);
}

std::string MetaCat::declare_files(const std::string &dataset_did, const std::string &files_json, bool dry_run) {
    auto v = json::parse(files_json, "files");
    if (!v.is_array()) throw Error(ErrorCode::Usage, "declare_files: expected a JSON array of files");
    auto colon = dataset_did.find(':');
    std::string default_ns = colon == std::string::npos ? "" : dataset_did.substr(0, colon);
    json::bj::array all = v.as_array();
    for (auto &f : all) {
        if (!f.is_object()) throw Error(ErrorCode::Usage, "declare_files: every file must be an object");
        auto &o = f.as_object();
        if (!o.contains("namespace") && !default_ns.empty()) o["namespace"] = default_ns;
        if (!o.contains("metadata")) o["metadata"] = json::bj::object();
    }
    json::bj::array out;
    const size_t chunk = 500;
    for (size_t i = 0; i < all.size(); i += chunk) {
        json::bj::array part;
        for (size_t k = i; k < std::min(all.size(), i + chunk); ++k) part.push_back(all[k]);
        std::string uri = "data/declare_files?dataset=" + http::url_encode(dataset_did) + (dry_run ? "&dry_run=yes" : "");
        json::bj::value r;
        try {
            r = json::parse(post(uri, json::serialize(part), true), "declare_files");
        } catch (const Error &e) {
            // Earlier chunks are committed: say so, otherwise a re-run fails on
            // names that are already declared without explanation.
            if (out.empty()) throw;
            throw Error(e.code(), std::string(e.what()) + " [" + std::to_string(out.size()) + " of " +
                                      std::to_string(all.size()) + " file(s) were already declared by earlier chunks; " +
                                      "remove them from the input before retrying]",
                        e.http_status());
        }
        if (r.is_array())
            for (auto &x : r.as_array()) out.push_back(x);
        else
            out.push_back(r);
    }
    return json::serialize(out);
}

std::string MetaCat::update_file_meta(const std::string &files_json, const std::string &metadata_json,
                                      const std::string &mode) {
    auto files = json::parse(files_json, "files");
    if (!files.is_array()) throw Error(ErrorCode::Usage, "update_file_meta: expected a JSON array of files");
    json::bj::array out;
    const auto &all = files.as_array();
    for (size_t i = 0; i < all.size() || i == 0; i += 1000) {
        json::bj::array part;
        for (size_t k = i; k < std::min(all.size(), i + 1000); ++k) part.push_back(all[k]);
        if (part.empty()) break;
        json::bj::object p;
        p["metadata"] = json::parse(metadata_json, "metadata");
        p["files"] = part;
        p["mode"] = mode;
        auto r = json::parse(post("data/update_file_meta", json::serialize(p), true), "update_file_meta");
        if (r.is_array())
            for (auto &x : r.as_array()) out.push_back(x);
    }
    return json::serialize(out);
}

}  // namespace fdp
