// format.cpp - public wrappers around the internal formatting helpers.
#include <fdp/format.hpp>

#include "util.hpp"

namespace fdp {

std::string human_size(std::int64_t bytes) { return util::human_size(bytes); }
std::string human_duration(std::int64_t seconds) { return util::human_duration(seconds); }
std::string format_time_utc(std::int64_t epoch) { return util::format_time_utc(epoch); }
std::string format_time_local(std::int64_t epoch) { return util::format_time_local(epoch); }

}  // namespace fdp
