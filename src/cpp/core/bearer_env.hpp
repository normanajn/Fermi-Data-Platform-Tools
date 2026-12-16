// bearer_env.hpp - $BEARER_TOKEN / $BEARER_TOKEN_FILE as process-wide input of
// XRootD's ztn security plugin (internal, exported for the unit tests).
//
// ztn takes the first of $BEARER_TOKEN, $BEARER_TOKEN_FILE,
// $XDG_RUNTIME_DIR/bt_u<uid> and /tmp/bt_u<uid>, for any server.  select_file()
// makes a given token file the one it finds; the user's own values are kept
// and user_value() still returns them, so a TokenManager created later does
// not take the selected role token for a token the user put in the environment.
#pragma once

#include <fdp/export.hpp>

#include <string>

namespace fdp::bearer_env {

FDP_API std::string user_value(const char *name);       // "" if unset by the user
FDP_API void select_file(const std::string &token_file);
FDP_API void select_user();                             // back to the user's own values

}  // namespace fdp::bearer_env
