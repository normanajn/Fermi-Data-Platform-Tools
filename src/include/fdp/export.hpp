// export.hpp - symbol visibility for libfdp.
#pragma once

#if defined(_WIN32)
#  if defined(FDP_BUILDING_LIBRARY)
#    define FDP_API __declspec(dllexport)
#  elif defined(FDP_STATIC)
#    define FDP_API
#  else
#    define FDP_API __declspec(dllimport)
#  endif
#else
#  define FDP_API __attribute__((visibility("default")))
#endif
