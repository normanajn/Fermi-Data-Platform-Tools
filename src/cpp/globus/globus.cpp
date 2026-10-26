// globus.cpp - Globus Auth PKCE login and the AmSC data movement API client.
#include <fdp/error.hpp>
#include <fdp/globus.hpp>

#include "../core/http.hpp"
#include "../core/json.hpp"
#include "../core/util.hpp"

#include <openssl/evp.h>
#include <openssl/rand.h>

namespace fdp {

namespace {

const char *kAuthorize = "https://auth.globus.org/v2/oauth2/authorize";
const char *kToken = "https://auth.globus.org/v2/oauth2/token";
const char *kRedirect = "https://auth.globus.org/v2/web/auth-code";
const char *kTransferAll = "urn:globus:auth:scope:transfer.api.globus.org:all";

std::string b64url_nopad(const unsigned char *d, size_t n) {
    std::string s = util::base64_encode(std::string(reinterpret_cast<const char *>(d), n));
    for (char &c : s) {
        if (c == '+') c = '-';
        else if (c == '/') c = '_';
    }
    while (!s.empty() && s.back() == '=') s.pop_back();
    return s;
}

std::string random_verifier() {
    unsigned char buf[48];
    if (RAND_bytes(buf, sizeof buf) != 1) throw Error(ErrorCode::Generic, "RAND_bytes failed");
    return b64url_nopad(buf, sizeof buf);   // 64 chars
}

std::string s256(const std::string &verifier) {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    EVP_Digest(verifier.data(), verifier.size(), md, &len, EVP_sha256(), nullptr);
    return b64url_nopad(md, len);
}

bool looks_uuid(const std::string &s) { return s.size() == 36 && s[8] == '-' && s[13] == '-'; }

std::string collection_id(const Config &c, const std::string &name) {
    if (looks_uuid(name)) return name;
    auto it = c.globus_collections.find(name);
    if (it == c.globus_collections.end())
        throw Error(ErrorCode::Usage, "unknown Globus collection '" + name + "' (configure globus.collections." + name + ")");
    return it->second;
}

std::string strip_slash(std::string s) {
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

}  // namespace

std::int64_t GlobusToken::seconds_left() const { return expires_at - util::now_epoch(); }

GlobusAuth::GlobusAuth(const Config &config) : config_(config) {
    token_file_ = config_.globus_token_file.empty() ? util::join_path(user_config_dir(), "globus_tokens.json")
                                                    : config_.globus_token_file;
}

std::string GlobusAuth::scope_for(const std::vector<std::string> &collections) const {
    std::string transfer = kTransferAll;
    if (!collections.empty()) {
        transfer += "[";
        for (size_t i = 0; i < collections.size(); ++i)
            transfer += (i ? " " : "") + std::string("https://auth.globus.org/scopes/") +
                        collection_id(config_, collections[i]) + "/data_access";
        transfer += "]";
    }
    return "https://auth.globus.org/scopes/" + config_.globus_resource_server + "/transfer[" + transfer + "]";
}

GlobusLoginRequest GlobusAuth::start_login(const std::vector<std::string> &collections, const std::string &domain) const {
    if (config_.globus_client_id.empty()) throw Error(ErrorCode::Config, "globus.client_id is not set");
    GlobusLoginRequest r;
    r.verifier = random_verifier();
    r.scope = scope_for(collections);
    std::string d = domain.empty() ? config_.globus_domain : domain;
    r.url = std::string(kAuthorize) + "?client_id=" + http::url_encode(config_.globus_client_id) +
            "&redirect_uri=" + http::url_encode(kRedirect) + "&scope=" + http::url_encode(r.scope) +
            "&state=_default&response_type=code&access_type=offline&prompt=login" +
            "&code_challenge=" + s256(r.verifier) + "&code_challenge_method=S256";
    if (!d.empty()) r.url += "&session_required_single_domain=" + http::url_encode(d);
    return r;
}

GlobusToken GlobusAuth::token_request(const std::string &form) {
    auto req = http::make_request(config_, "POST", kToken);
    req.headers.push_back("Content-Type: application/x-www-form-urlencoded");
    req.headers.push_back("Accept: application/json");
    req.body = form;
    req.has_body = true;
    auto r = http::perform(req);
    if (!r.ok()) http::raise(r, "Globus token request");
    auto v = json::parse(r.body, "Globus token response");
    // The AmSC API token is either the top-level token or in other_tokens.
    std::vector<json::bj::object> candidates;
    if (v.is_object()) {
        candidates.push_back(v.as_object());
        auto it = v.as_object().find("other_tokens");
        if (it != v.as_object().end() && it->value().is_array())
            for (const auto &o : it->value().as_array())
                if (o.is_object()) candidates.push_back(o.as_object());
    }
    for (const auto &o : candidates) {
        if (json::get_string(o, "resource_server") != config_.globus_resource_server) continue;
        GlobusToken t;
        t.resource_server = config_.globus_resource_server;
        t.access_token = json::get_string(o, "access_token");
        t.refresh_token = json::get_string(o, "refresh_token");
        t.scope = json::get_string(o, "scope");
        t.expires_at = util::now_epoch() + json::get_int(o, "expires_in", 0);
        return t;
    }
    throw Error(ErrorCode::Auth, "Globus returned no token for resource server " + config_.globus_resource_server);
}

void GlobusAuth::save(const GlobusToken &t) const {
    json::bj::object o;
    o["resource_server"] = t.resource_server;
    o["access_token"] = t.access_token;
    o["refresh_token"] = t.refresh_token;
    o["scope"] = t.scope;
    o["expires_at"] = t.expires_at;
    util::write_file_private(token_file_, json::serialize(o) + "\n");
}

GlobusToken GlobusAuth::finish_login(const GlobusLoginRequest &req, const std::string &auth_code) {
    std::string code = util::trim(auth_code);
    if (code.empty()) throw Error(ErrorCode::Usage, "empty authorization code");
    std::string form = "grant_type=authorization_code&code=" + http::url_encode(code) +
                       "&redirect_uri=" + http::url_encode(kRedirect) + "&client_id=" +
                       http::url_encode(config_.globus_client_id) + "&code_verifier=" + http::url_encode(req.verifier);
    GlobusToken t = token_request(form);
    save(t);
    return t;
}

std::optional<GlobusToken> GlobusAuth::stored() const {
    if (!util::is_file(token_file_)) return std::nullopt;
    auto v = json::parse(util::read_file(token_file_), token_file_);
    if (!v.is_object()) return std::nullopt;
    const auto &o = v.as_object();
    GlobusToken t;
    t.resource_server = json::get_string(o, "resource_server");
    t.access_token = json::get_string(o, "access_token");
    t.refresh_token = json::get_string(o, "refresh_token");
    t.scope = json::get_string(o, "scope");
    t.expires_at = json::get_int(o, "expires_at");
    return t;
}

std::string GlobusAuth::access_token() {
    std::string env = util::trim(util::getenv_str("GLOBUS_ACCESS_TOKEN"));
    if (!env.empty()) return env;
    auto t = stored();
    if (!t) throw Error(ErrorCode::Auth, "no Globus login (fdp-globus login)");
    if (t->seconds_left() > 300) return t->access_token;
    if (t->refresh_token.empty()) throw Error(ErrorCode::Auth, "Globus token expired and no refresh token (fdp-globus login)");
    std::string form = "grant_type=refresh_token&refresh_token=" + http::url_encode(t->refresh_token) +
                       "&client_id=" + http::url_encode(config_.globus_client_id);
    GlobusToken fresh = token_request(form);
    if (fresh.refresh_token.empty()) fresh.refresh_token = t->refresh_token;
    if (fresh.scope.empty()) fresh.scope = t->scope;
    save(fresh);
    return fresh.access_token;
}

bool GlobusAuth::logout() {
    if (!util::is_file(token_file_)) return false;
    return std::remove(token_file_.c_str()) == 0;
}

std::string globus_url(const Config &config, const std::string &spec) {
    if (util::starts_with(spec, "globus://")) return spec;
    auto colon = spec.find(':');
    if (colon == std::string::npos || colon == 0)
        throw Error(ErrorCode::Usage, "expected COLLECTION:/path or globus://UUID/path, got '" + spec + "'");
    std::string path = spec.substr(colon + 1);
    if (path.empty() || path[0] != '/') path = "/" + path;
    return "globus://" + collection_id(config, spec.substr(0, colon)) + path;
}

AmscDataApi::AmscDataApi(const Config &config) : config_(config) {}

std::string AmscDataApi::health() {
    auto req = http::make_request(config_, "GET", strip_slash(config_.amsc_data_api_url) + "/health");
    auto r = http::perform_retry(req, config_.retries);
    if (!r.ok()) http::raise(r, "GET /health");
    return util::trim(r.body);
}

std::string AmscDataApi::submit(const std::string &token, const std::string &src, const std::string &dst,
                                const std::string &label) {
    json::bj::object o;
    o["source_url"] = src;
    o["destination_url"] = dst;
    o["label"] = label.empty() ? "fdp-globus transfer" : label;
    auto req = http::make_request(config_, "POST", strip_slash(config_.amsc_data_api_url) + "/transfer/globus");
    req.headers = {"Accept: application/json", "Content-Type: application/json"};
    req.origin_headers = {"Authorization: " + token};
    req.body = json::serialize(o);
    req.has_body = true;
    auto r = http::perform(req);
    if (!r.ok()) http::raise(r, "POST /transfer/globus");
    return util::trim(r.body);
}

std::string AmscDataApi::status(const std::string &token, const std::string &id) {
    auto req = http::make_request(config_, "GET",
                                  strip_slash(config_.amsc_data_api_url) + "/transfer/globus/" + http::url_encode(id));
    req.headers = {"Accept: application/json"};
    req.origin_headers = {"Authorization: " + token};
    auto r = http::perform_retry(req, config_.retries);
    if (!r.ok()) http::raise(r, "GET /transfer/globus/" + id);
    return util::trim(r.body);
}

std::string AmscDataApi::cancel(const std::string &token, const std::string &id) {
    auto req = http::make_request(config_, "DELETE",
                                  strip_slash(config_.amsc_data_api_url) + "/transfer/globus/" + http::url_encode(id));
    req.headers = {"Accept: application/json"};
    req.origin_headers = {"Authorization: " + token};
    auto r = http::perform(req);
    if (!r.ok()) http::raise(r, "DELETE /transfer/globus/" + id);
    return util::trim(r.body);
}

}  // namespace fdp
