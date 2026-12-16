// util.hpp - small internal helpers (not installed).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace fdp::util {

std::string trim(const std::string &s);
std::string lower(std::string s);
std::vector<std::string> split(const std::string &s, char sep, bool skip_empty = true);
bool starts_with(const std::string &s, const std::string &prefix);
bool ends_with(const std::string &s, const std::string &suffix);
std::optional<bool> parse_bool(const std::string &s);

std::string getenv_str(const char *name);
bool is_file(const std::string &path);
bool is_dir(const std::string &path);
std::int64_t file_size(const std::string &path);   // -1 if missing
void make_dirs(const std::string &path);            // mkdir -p, throws on failure
std::string temp_dir();
std::string join_path(const std::string &a, const std::string &b);
std::string base_name(const std::string &path);
std::string read_file(const std::string &path);     // throws Error(Generic)
void write_file_private(const std::string &path, const std::string &data);  // mode 0600, O_EXCL temp file, atomic rename
std::string random_suffix();                        // 12 unpredictable [a-z0-9] characters
long current_uid();                                 // -1 on Windows

std::string base64url_decode(const std::string &in);
std::string base64_decode(const std::string &in);
std::string base64_encode(const std::string &in);
std::string hex(const unsigned char *data, size_t n);

std::int64_t now_epoch();
std::string format_time_utc(std::int64_t epoch);    // 2026-10-13T15:04:05Z
std::string format_time_local(std::int64_t epoch);  // 2026-10-13 10:04
std::int64_t parse_http_date(const std::string &s); // RFC 1123, 0 on failure
std::string human_size(std::int64_t bytes);         // 1.2G
std::string human_duration(std::int64_t seconds);   // 1h02m

// Look an executable up on PATH; returns the full path or empty.
std::string which(const std::string &name);

// Directory of the running executable with symlinks resolved; empty if unknown.
std::string executable_dir();

}  // namespace fdp::util
