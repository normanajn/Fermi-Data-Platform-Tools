// error.cpp - version and error names.
#include <fdp/error.hpp>

#ifndef FDP_VERSION_STRING
#  define FDP_VERSION_STRING "0.0.0"
#endif

namespace fdp {

const char *version() noexcept { return FDP_VERSION_STRING; }

const char *error_name(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::Ok: return "ok";
    case ErrorCode::Generic: return "error";
    case ErrorCode::Usage: return "usage";
    case ErrorCode::Config: return "config";
    case ErrorCode::Auth: return "auth";
    case ErrorCode::NotFound: return "not-found";
    case ErrorCode::Exists: return "exists";
    case ErrorCode::Network: return "network";
    case ErrorCode::Server: return "server";
    case ErrorCode::Checksum: return "checksum";
    case ErrorCode::Cancelled: return "cancelled";
    case ErrorCode::Unsupported: return "unsupported";
    case ErrorCode::Partial: return "partial";
    }
    return "error";
}

}  // namespace fdp
