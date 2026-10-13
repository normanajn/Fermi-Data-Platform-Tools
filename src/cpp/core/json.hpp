// json.hpp - Boost.JSON helpers (internal).
#pragma once

#include <boost/json.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace fdp::json {

namespace bj = boost::json;

// Parse text; throws fdp::Error(Server) with context on malformed input.
bj::value parse(const std::string &text, const std::string &what);

std::string get_string(const bj::object &o, const char *key, const std::string &dflt = "");
std::int64_t get_int(const bj::object &o, const char *key, std::int64_t dflt = 0);
bool get_bool(const bj::object &o, const char *key, bool dflt = false);
std::vector<std::string> get_string_list(const bj::object &o, const char *key);

std::string serialize(const bj::value &v);
// Indented output for humans (2 spaces).
std::string pretty(const bj::value &v);

}  // namespace fdp::json
