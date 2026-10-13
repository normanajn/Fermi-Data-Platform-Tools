// error.hpp - error type, error codes and version for libfdp.
#pragma once

#include <fdp/export.hpp>

#include <stdexcept>
#include <string>

namespace fdp {

// Error categories.  The numeric values are also the C ABI return codes and
// the CLI exit statuses, so keep them stable.
enum class ErrorCode : int {
    Ok = 0,
    Generic = 1,
    Usage = 2,
    Config = 3,
    Auth = 4,        // no token, token rejected (401/403 on auth)
    NotFound = 5,    // 404
    Exists = 6,      // destination exists and overwrite was not requested
    Network = 7,     // curl transport failure, timeout
    Server = 8,      // unexpected HTTP status
    Checksum = 9,    // checksum mismatch after a transfer
    Cancelled = 10,
    Unsupported = 11,
    Partial = 12,    // some items of a multi-file operation failed
};

class FDP_API Error : public std::runtime_error {
public:
    Error(ErrorCode code, const std::string &message, long http_status = 0)
        : std::runtime_error(message), code_(code), http_status_(http_status) {}
    ErrorCode code() const noexcept { return code_; }
    long http_status() const noexcept { return http_status_; }

private:
    ErrorCode code_;
    long http_status_;
};

FDP_API const char *version() noexcept;
FDP_API const char *error_name(ErrorCode code) noexcept;

}  // namespace fdp
