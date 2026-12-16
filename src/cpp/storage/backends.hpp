// backends.hpp - backend factories and WebDAV parsing (internal, used by tests).
#pragma once

#include <fdp/storage.hpp>

#include <memory>
#include <string>
#include <vector>

namespace fdp {

std::unique_ptr<StorageBackend> make_webdav_backend(const Config &config, TokenManager &tokens);
std::unique_ptr<StorageBackend> make_xrootd_backend(const Config &config, TokenManager &tokens);

// Parse a WebDAV 207 multistatus body into entries.  Paths are taken from
// d:href (percent-decoded, normalised).
FDP_API std::vector<Entry> parse_multistatus(const std::string &xml);

// True if path is an entry of the directory dir itself, not deeper (both normalised).
FDP_API bool is_direct_child(const std::string &path, const std::string &dir);

// The PROPFIND request body libfdp sends (asks for the dCache checksum list).
extern const char *const kPropfindBody;

}  // namespace fdp
