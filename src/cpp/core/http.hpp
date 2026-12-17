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
    // Credential headers ("X-Authentication-Token: ...") that may only reach
    // the request's own origin (scheme, host, port).  libcurl forwards custom
    // headers on every redirect, so when these are set perform() follows
    // redirects itself and drops them as soon as a hop leaves the origin.
    std::vector<std::string> origin_headers;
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
    bool fdp_root = false;                    // also accept the FDP storage root CA (fdp_root.hpp)
    bool verbose = false;
};

struct Response {
    long status = 0;
    std::multimap<std::string, std::string> headers;   // lower-cased names
    std::string body;
    std::string effective_url;
    std::string redirect_url;     // Location of a 3xx not followed, resolved to an absolute URL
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

// libcurl trace text with the values of credential headers removed, whatever
// the line format (exported for the unit tests).
FDP_API std::string redact_trace(const std::string &text, const std::vector<std::string> &request_headers);

// True when both URLs have the same scheme, host and port (default ports
// filled in, host compared case-insensitively).
FDP_API bool same_origin(const std::string &a, const std::string &b);   // exported for the unit tests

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
