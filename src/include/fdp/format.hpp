// format.hpp - formatting helpers shared by the CLIs and GUIs.
#pragma once

#include <fdp/export.hpp>

#include <cstdint>
#include <string>

namespace fdp {

FDP_API std::string human_size(std::int64_t bytes);         // "2.2G"; "-" for negative
FDP_API std::string human_duration(std::int64_t seconds);   // "1h02m"; "expired" for negative
FDP_API std::string format_time_utc(std::int64_t epoch);    // 2026-10-13T15:04:05Z
FDP_API std::string format_time_local(std::int64_t epoch);  // 2026-10-13 10:04

}  // namespace fdp
