// http.hpp - thin libcurl wrapper (internal).
#pragma once

#include <fdp/config.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace fdp::http {

struct Request {
    std::string method = "GET";
    std::string url;
    std::vector<std::string> headers;        // "Name: value"
    std::string body;                         // request body (if upload_path is empty)
    bool has_body = false;
    std::string upload_path;                  // stream this file as the body
    std::int64_t upload_offset = 0;
    bool follow_redirects = true;
    bool head = false;                        // no response body expected
    // Response body sink.  If unset, the body is collected in Response::body.
    // Return false to abort.
    std::function<bool(const char *, size_t)> sink;
    // Transfer progress (download or upload bytes).  Return false to abort.
    std::function<bool(std::int64_t now, std::int64_t total)> progress;
    long timeout = 0;                         // seconds for the whole request, 0 = none
    long stall_timeout = 0;                   // abort when no bytes move for this long, 0 = none
    long connect_timeout = 30;
    std::string ca_path;
    std::string ca_file;
    bool verbose = false;
};

struct Response {
    long status = 0;
    std::multimap<std::string, std::string> headers;   // lower-cased names
    std::string body;
    std::string effective_url;
    std::string error;            // transport error text, empty on success
    int curl_code = 0;
    bool aborted = false;         // sink/progress returned false

    std::string header(const std::string &name) const;   // last value, "" if absent
    bool ok() const { return error.empty() && status >= 200 && status < 300; }
};

Request make_request(const Config &config, const std::string &method, const std::string &url);
// For data transfers (GET/PUT of file content): no overall timeout, which
// would cap the file size, but stall detection instead.
Request make_transfer_request(const Config &config, const std::string &method, const std::string &url);

Response perform(const Request &req);

// Retry transient failures (transport errors, 5xx, 429) with exponential
// backoff.  Only use for idempotent requests.
Response perform_retry(const Request &req, int retries);

// "Bearer <token>" header line.
std::string bearer(const std::string &token);

// Map a failed response to an fdp::Error and throw it.  what: short
// description of the operation ("PROPFIND /amsc/x").
[[noreturn]] void raise(const Response &r, const std::string &what);

std::string url_encode(const std::string &s);   // query-string component encoding

}  // namespace fdp::http
