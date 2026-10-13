// process.hpp - run a child process (internal).
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace fdp::process {

// Run argv[0] with arguments.  If on_line is set, stdout and stderr are
// merged and delivered line by line; otherwise the child inherits the
// caller's stdio (needed for htgettoken's interactive prompts).
// Returns the exit status (or -1 if the program could not be started).
int run(const std::vector<std::string> &argv, const std::function<void(const std::string &)> &on_line);

}  // namespace fdp::process
