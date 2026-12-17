// http.cpp - libcurl wrapper.
#include "http.hpp"

#include <fdp/error.hpp>

#include "fdp_root.hpp"
#include "util.hpp"

#include <curl/curl.h>

#if defined(FDP_HAVE_SSL_CTX)
#  include <openssl/err.h>
#  include <openssl/pem.h>
#  include <openssl/ssl.h>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

namespace fdp::http {

namespace {

std::once_flag g_curl_init;

void ensure_init() {
    std::call_once(g_curl_init, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

#if !defined(_WIN32) && !defined(__APPLE__)
// CA bundle of this system when libcurl's built-in one does not exist: the
// libcurl in a wheel was built on another distribution.  "" = leave it alone.
const std::string &system_ca_file() {
    static const std::string file = [] {
        const auto *v = curl_version_info(CURLVERSION_NOW);
#  if LIBCURL_VERSION_NUM >= 0x074600
        if (v && v->cainfo && util::is_file(v->cainfo)) return std::string();
        if (v && v->capath && util::is_dir(v->capath)) return std::string();
#  else
        if (v) return std::string();
#  endif
        for (const char *name : {"SSL_CERT_FILE", "CURL_CA_BUNDLE"}) {
            std::string f = util::getenv_str(name);
            if (util::is_file(f)) return f;
        }
        for (const char *f : {"/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/certs/ca-certificates.crt",
                              "/etc/ssl/ca-bundle.pem", "/etc/ssl/cert.pem",
                              "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem"})
            if (util::is_file(f)) return std::string(f);
        return std::string();
    }();
    return file;
}
#endif

#if defined(FDP_HAVE_SSL_CTX)
// The SSL_CTX handed to the callback is only ours to use if libcurl runs on
// OpenSSL (not GnuTLS, as in some Debian packages).
bool curl_uses_openssl() {
    static const bool yes = [] {
        const auto *v = curl_version_info(CURLVERSION_NOW);
        return v && v->ssl_version && util::starts_with(v->ssl_version, "OpenSSL/");
    }();
    return yes;
}

// Add the FDP root to the CAs libcurl has loaded.  A failure is not fatal here:
// verification then decides with the system's CAs alone.
CURLcode ssl_ctx_cb(CURL *, void *ssl_ctx, void *) {
    BIO *bio = BIO_new_mem_buf(kFdpRootPem, -1);
    X509 *cert = bio ? PEM_read_bio_X509(bio, nullptr, nullptr, nullptr) : nullptr;
    if (cert) {
        X509_STORE_add_cert(SSL_CTX_get_cert_store(static_cast<SSL_CTX *>(ssl_ctx)), cert);
        X509_free(cert);
    }
    BIO_free(bio);
    ERR_clear_error();   // "already in hash table" where the system has it
    return CURLE_OK;
}
#endif

struct Ctx {
    const Request *req;
    Response *resp;
    FILE *upload = nullptr;
};

size_t write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
    auto *ctx = static_cast<Ctx *>(ud);
    size_t n = size * nmemb;
    if (ctx->req->sink) {
        // Do not stream redirect or error bodies into the caller's sink.
        if (ctx->resp->status >= 300 || ctx->resp->status == 0) {
            if (ctx->resp->body.size() < 65536) ctx->resp->body.append(ptr, n);
            return n;
        }
        if (!ctx->req->sink(ptr, n)) {
            ctx->resp->aborted = true;
            return 0;
        }
        return n;
    }
    ctx->resp->body.append(ptr, n);
    return n;
}

size_t header_cb(char *buffer, size_t size, size_t nitems, void *ud) {
    auto *ctx = static_cast<Ctx *>(ud);
    size_t n = size * nitems;
    std::string line(buffer, n);
    if (util::starts_with(line, "HTTP/")) {
        // New response (redirects / 100-continue): reset headers.
        ctx->resp->headers.clear();
        auto sp = line.find(' ');
        if (sp != std::string::npos) ctx->resp->status = std::atol(line.c_str() + sp + 1);
        return n;
    }
    auto colon = line.find(':');
    if (colon != std::string::npos) {
        std::string name = util::lower(util::trim(line.substr(0, colon)));
        std::string value = util::trim(line.substr(colon + 1));
        ctx->resp->headers.emplace(name, value);
    }
    return n;
}

size_t read_cb(char *buffer, size_t size, size_t nitems, void *ud) {
    auto *ctx = static_cast<Ctx *>(ud);
    return std::fread(buffer, 1, size * nitems, ctx->upload);
}

int seek_cb(void *ud, curl_off_t offset, int origin) {
    auto *ctx = static_cast<Ctx *>(ud);
    if (origin == SEEK_SET) offset += ctx->req->upload_offset;
#if defined(_WIN32)
    return _fseeki64(ctx->upload, offset, origin) == 0 ? CURL_SEEKFUNC_OK : CURL_SEEKFUNC_FAIL;
#else
    return fseeko(ctx->upload, static_cast<off_t>(offset), origin) == 0 ? CURL_SEEKFUNC_OK : CURL_SEEKFUNC_FAIL;
#endif
}

// transfer.verbose trace in curl -v style without credentials (redact_trace):
// CURLOPT_VERBOSE alone prints bearer and session tokens.
int debug_cb(CURL *, curl_infotype type, char *data, size_t size, void *ud) {
    const char *mark = type == CURLINFO_TEXT ? "* " : type == CURLINFO_HEADER_IN ? "< " : type == CURLINFO_HEADER_OUT ? "> " : nullptr;
    if (!mark) return 0;   // no bodies
    std::string text = redact_trace(std::string(data, size), static_cast<Ctx *>(ud)->req->headers), out;
    for (auto &line : util::split(text, '\n')) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() && type != CURLINFO_TEXT) continue;
        out += mark + line + "\n";
    }
    std::fputs(out.c_str(), stderr);
    return 0;
}

int xferinfo_cb(void *ud, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow) {
    auto *ctx = static_cast<Ctx *>(ud);
    if (!ctx->req->progress) return 0;
    bool keep = ultotal > 0 || ulnow > 0 ? ctx->req->progress(ulnow, ultotal)
                                         : ctx->req->progress(dlnow, dltotal > 0 ? dltotal : -1);
    if (!keep) {
        ctx->resp->aborted = true;
        return 1;
    }
    return 0;
}

}  // namespace

std::string redact_trace(const std::string &text, const std::vector<std::string> &request_headers) {
    // Header names whose values are secret.  Matched anywhere in a line, not
    // only at its start: for HTTP/2 libcurl also prints the headers in its
    // informational text ("[HTTP/2] [1] [authorization: Bearer ...]"), in a
    // format that differs between versions.
    static const char *secret[] = {"authorization", "x-authentication-token", "cookie"};
    std::string out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        std::string line = text.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
        pos = eol == std::string::npos ? text.size() : eol + 1;
        std::string low = util::lower(line);
        size_t cut = std::string::npos;
        for (const char *s : secret) {
            size_t at = low.find(s);
            if (at != std::string::npos) cut = std::min(cut, at + std::strlen(s));
        }
        if (cut != std::string::npos) line = line.substr(0, cut) + ": <redacted>";
        out += line;
        if (eol != std::string::npos) out += '\n';
    }
    // Second guard: the secret values of this request, wherever they appear.
    for (const auto &h : request_headers) {
        auto colon = h.find(':');
        if (colon == std::string::npos) continue;
        std::string name = util::lower(h.substr(0, colon));
        if (std::none_of(std::begin(secret), std::end(secret),
                         [&](const char *s) { return name.find(s) != std::string::npos; }))
            continue;
        std::string value = util::trim(h.substr(colon + 1));
        auto sp = value.rfind(' ');   // "Bearer TOKEN"
        if (sp != std::string::npos) value = value.substr(sp + 1);
        if (value.size() < 6) continue;
        static const std::string mask = "<redacted>";
        for (size_t at = 0; (at = out.find(value, at)) != std::string::npos; at += mask.size())
            out.replace(at, value.size(), mask);
    }
    return out;
}

std::string Response::header(const std::string &name) const {
    std::string key = util::lower(name);
    auto range = headers.equal_range(key);
    std::string v;
    for (auto it = range.first; it != range.second; ++it) v = it->second;
    return v;
}

Request make_request(const Config &config, const std::string &method, const std::string &url) {
    Request r;
    r.method = method;
    r.url = url;
    r.timeout = config.timeout;
    r.connect_timeout = config.connect_timeout;
    r.ca_path = config.ca_path;
    r.ca_file = config.ca_file;
    r.fdp_root = fdp_root_applies(config, url);
    r.verbose = config.verbose;
    return r;
}

Request make_transfer_request(const Config &config, const std::string &method, const std::string &url) {
    Request r = make_request(config, method, url);
    r.timeout = 0;
    r.stall_timeout = config.stall_timeout;
    return r;
}

std::string bearer(const std::string &token) { return "Authorization: Bearer " + token; }

namespace {

Response perform_once(const Request &req);

}  // namespace

bool same_origin(const std::string &a, const std::string &b) {
    auto origin = [](const std::string &url) -> std::string {
        CURLU *u = curl_url();
        if (!u) return "";
        std::string out;
        // root:// and roots:// are not libcurl schemes: allow them and fill
        // in the XRootD default port.
        if (curl_url_set(u, CURLUPART_URL, url.c_str(), CURLU_NON_SUPPORT_SCHEME) == CURLUE_OK) {
            char *scheme = nullptr, *host = nullptr, *port = nullptr;
            curl_url_get(u, CURLUPART_SCHEME, &scheme, 0);
            curl_url_get(u, CURLUPART_HOST, &host, 0);
            curl_url_get(u, CURLUPART_PORT, &port, CURLU_DEFAULT_PORT);
            std::string p = port ? port : "";
            std::string sch = scheme ? util::lower(scheme) : "";
            if (p.empty() && (sch == "root" || sch == "roots")) p = "1094";
            if (scheme && host && !p.empty()) out = sch + "://" + util::lower(host) + ":" + p;
            curl_free(scheme);
            curl_free(host);
            curl_free(port);
        }
        curl_url_cleanup(u);
        return out;
    };
    std::string oa = origin(a);
    return !oa.empty() && oa == origin(b);
}

Response perform(const Request &req) {
    if (req.origin_headers.empty()) return perform_once(req);
    // Follow redirects here so that the origin-bound headers are only sent
    // while every hop stays on the first URL's origin.
    Request r = req;
    r.follow_redirects = false;
    const std::string origin_url = req.url;
    bool with_creds = true;
    for (int hop = 0;; ++hop) {
        Request one = r;
        if (with_creds) one.headers.insert(one.headers.end(), req.origin_headers.begin(), req.origin_headers.end());
        Response resp = perform_once(one);
        bool redirect = resp.status == 301 || resp.status == 302 || resp.status == 303 || resp.status == 307 ||
                        resp.status == 308;
        if (!req.follow_redirects || !redirect || resp.redirect_url.empty() || !resp.error.empty()) return resp;
        if (hop >= 10) {
            resp.error = "too many redirects";
            return resp;
        }
        // Once dropped, credentials are not restored by a redirect back.
        if (!same_origin(origin_url, resp.redirect_url)) with_creds = false;
        r.url = resp.redirect_url;
        if (resp.status == 303 && r.method != "HEAD") {
            r.method = "GET";
            r.body.clear();
            r.has_body = false;
        }
    }
}

namespace {

Response perform_once(const Request &req) {
    ensure_init();
    Response resp;
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl) {
        resp.error = "curl_easy_init failed";
        return resp;
    }
    Ctx ctx{&req, &resp};
    CURL *c = curl.get();
    curl_easy_setopt(c, CURLOPT_URL, req.url.c_str());
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, (std::string("fdp-tools/") + fdp::version()).c_str());
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, req.follow_redirects ? 1L : 0L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 10L);
    // Keep the method (PUT/COPY/PROPFIND) across 301/302/303 like curl -L does.
    curl_easy_setopt(c, CURLOPT_POSTREDIR, static_cast<long>(CURL_REDIR_POST_ALL));
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, header_cb);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &ctx);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, xferinfo_cb);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &ctx);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    if (req.timeout > 0) curl_easy_setopt(c, CURLOPT_TIMEOUT, req.timeout);
    if (req.stall_timeout > 0) {
        curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, req.stall_timeout);
    }
    if (req.connect_timeout > 0) curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, req.connect_timeout);
    if (!req.ca_path.empty()) curl_easy_setopt(c, CURLOPT_CAPATH, req.ca_path.c_str());
    if (!req.ca_file.empty()) curl_easy_setopt(c, CURLOPT_CAINFO, req.ca_file.c_str());
#if !defined(_WIN32) && !defined(__APPLE__)
    else if (req.ca_path.empty() && !system_ca_file().empty())
        curl_easy_setopt(c, CURLOPT_CAINFO, system_ca_file().c_str());
#endif
#if defined(FDP_HAVE_SSL_CTX)
    if (req.fdp_root && curl_uses_openssl()) curl_easy_setopt(c, CURLOPT_SSL_CTX_FUNCTION, ssl_ctx_cb);
#endif
    if (req.verbose) {
        curl_easy_setopt(c, CURLOPT_DEBUGFUNCTION, debug_cb);
        curl_easy_setopt(c, CURLOPT_DEBUGDATA, &ctx);
        curl_easy_setopt(c, CURLOPT_VERBOSE, 1L);
    }

    FILE *upload = nullptr;
    if (req.head) {
        curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
    } else if (!req.upload_path.empty()) {
        upload = std::fopen(req.upload_path.c_str(), "rb");
        if (!upload) {
            resp.error = "cannot open " + req.upload_path;
            return resp;
        }
        std::int64_t size = util::file_size(req.upload_path) - req.upload_offset;
        if (req.upload_offset > 0) {
#if defined(_WIN32)
            _fseeki64(upload, req.upload_offset, SEEK_SET);
#else
            fseeko(upload, static_cast<off_t>(req.upload_offset), SEEK_SET);
#endif
        }
        ctx.upload = upload;
        curl_easy_setopt(c, CURLOPT_UPLOAD, 1L);
        curl_easy_setopt(c, CURLOPT_READFUNCTION, read_cb);
        curl_easy_setopt(c, CURLOPT_READDATA, &ctx);
        curl_easy_setopt(c, CURLOPT_SEEKFUNCTION, seek_cb);
        curl_easy_setopt(c, CURLOPT_SEEKDATA, &ctx);
        curl_easy_setopt(c, CURLOPT_INFILESIZE_LARGE, static_cast<curl_off_t>(size));
    } else if (req.has_body) {
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, req.body.data());
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(req.body.size()));
    }
    if (!req.head && req.method != "GET" && !(req.method == "PUT" && !req.upload_path.empty()))
        curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, req.method.c_str());
    if (req.method == "GET" && !req.has_body) curl_easy_setopt(c, CURLOPT_HTTPGET, 1L);

    curl_slist *hdrs = nullptr;
    for (const auto &h : req.headers) hdrs = curl_slist_append(hdrs, h.c_str());
    if (hdrs) curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdrs);

    CURLcode rc = curl_easy_perform(c);
    resp.curl_code = static_cast<int>(rc);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &resp.status);
    char *eff = nullptr;
    curl_easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &eff);
    if (eff) resp.effective_url = eff;
    char *loc = nullptr;
    if (!req.follow_redirects && curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &loc) == CURLE_OK && loc)
        resp.redirect_url = loc;
    if (rc != CURLE_OK) {
        if (resp.aborted && (rc == CURLE_ABORTED_BY_CALLBACK || rc == CURLE_WRITE_ERROR))
            resp.error = "cancelled";
        else
            resp.error = curl_easy_strerror(rc);
    }
    if (hdrs) curl_slist_free_all(hdrs);
    if (upload) std::fclose(upload);
    return resp;
}

}  // namespace

Response perform_retry(const Request &req, int retries) {
    Response r;
    for (int attempt = 0;; ++attempt) {
        r = perform(req);
        bool transient = (!r.error.empty() && !r.aborted) || r.status == 429 || r.status == 502 ||
                         r.status == 503 || r.status == 504;
        if (!transient || attempt >= retries) return r;
        std::this_thread::sleep_for(std::chrono::milliseconds(500 << std::min(attempt, 5)));
    }
}

std::string url_encode(const std::string &s) {
    static const char *digits = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(digits[c >> 4]);
            out.push_back(digits[c & 0xF]);
        }
    }
    return out;
}

void raise(const Response &r, const std::string &what) {
    if (r.aborted) throw Error(ErrorCode::Cancelled, what + ": cancelled");
    if (!r.error.empty()) throw Error(ErrorCode::Network, what + ": " + r.error);
    std::string detail = util::trim(r.body);
    if (detail.size() > 300) detail = detail.substr(0, 300) + "...";
    // dCache error pages are HTML; keep only the text of the title/h1 if present.
    auto t = detail.find("<title>");
    if (t != std::string::npos) {
        auto e = detail.find("</title>", t);
        detail = detail.substr(t + 7, e == std::string::npos ? std::string::npos : e - t - 7);
    }
    std::string msg = what + ": HTTP " + std::to_string(r.status);
    if (!detail.empty()) msg += " (" + detail + ")";
    ErrorCode code = ErrorCode::Server;
    if (r.status == 401 || r.status == 403) code = ErrorCode::Auth;
    else if (r.status == 404) code = ErrorCode::NotFound;
    else if (r.status == 405 || r.status == 412) code = ErrorCode::Exists;
    else if (r.status == 409) {
        // RFC 4918: MKCOL/PUT 409 means the parent collection does not exist.
        code = ErrorCode::NotFound;
        msg += " - parent directory missing";
    }
    throw Error(code, msg, r.status);
}

}  // namespace fdp::http
