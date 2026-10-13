// http.cpp - libcurl wrapper.
#include "http.hpp"

#include <fdp/error.hpp>

#include "util.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>

namespace fdp::http {

namespace {

std::once_flag g_curl_init;

void ensure_init() {
    std::call_once(g_curl_init, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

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

Response perform(const Request &req) {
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
    if (req.verbose) curl_easy_setopt(c, CURLOPT_VERBOSE, 1L);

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
