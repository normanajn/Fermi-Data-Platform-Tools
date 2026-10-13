// process.cpp - run a child process.
#include "process.hpp"

#include <cstdio>
#include <cstring>
#include <string>

#if defined(_WIN32)
#  include <stdio.h>
#else
#  include <cerrno>
#  include <fcntl.h>
#  include <signal.h>
#  include <spawn.h>
#  include <sys/wait.h>
#  include <unistd.h>
extern char **environ;
#endif

namespace fdp::process {

#if defined(_WIN32)

// MSVC runtime argument quoting: backslashes are literal except before a
// quote, where they must be doubled.
static std::string quote(const std::string &a) {
    if (!a.empty() && a.find_first_of(" \t\"") == std::string::npos) return a;
    std::string q = "\"";
    size_t backslashes = 0;
    for (char c : a) {
        if (c == '\\') {
            ++backslashes;
        } else if (c == '"') {
            q.append(backslashes * 2 + 1, '\\');
            backslashes = 0;
        } else {
            q.append(backslashes, '\\');
            backslashes = 0;
        }
        if (c != '\\') q += c;
    }
    q.append(backslashes * 2, '\\');
    return q + "\"";
}

int run(const std::vector<std::string> &argv, const std::function<void(const std::string &)> &on_line) {
    std::string cmd;
    for (const auto &a : argv) cmd += (cmd.empty() ? "" : " ") + quote(a);
    if (!on_line) return std::system(("\"" + cmd + "\"").c_str());
    // cmd.exe /c strips the outermost quotes when the line has more than two,
    // so wrap the whole command in one more pair (as for std::system above).
    FILE *p = _popen(("\"" + cmd + " 2>&1\"").c_str(), "r");
    if (!p) return -1;
    char buf[4096];
    while (std::fgets(buf, sizeof buf, p)) {
        std::string line(buf);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        on_line(line);
    }
    return _pclose(p);
}

#else

int run(const std::vector<std::string> &argv, const std::function<void(const std::string &)> &on_line) {
    std::vector<char *> args;
    for (const auto &a : argv) args.push_back(const_cast<char *>(a.c_str()));
    args.push_back(nullptr);

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    int fds[2] = {-1, -1};
    if (on_line) {
        if (pipe(fds) != 0) return -1;
        // Close-on-exec so that processes spawned concurrently elsewhere do not
        // inherit the write end (dup2 in the child clears the flag on 1 and 2).
        fcntl(fds[0], F_SETFD, FD_CLOEXEC);
        fcntl(fds[1], F_SETFD, FD_CLOEXEC);
        posix_spawn_file_actions_adddup2(&fa, fds[1], STDOUT_FILENO);
        posix_spawn_file_actions_adddup2(&fa, fds[1], STDERR_FILENO);
        posix_spawn_file_actions_addclose(&fa, fds[0]);
        posix_spawn_file_actions_addclose(&fa, fds[1]);
        // No terminal for the child: stdin from /dev/null.
        posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    }
    pid_t pid = 0;
    int rc = posix_spawnp(&pid, args[0], &fa, nullptr, args.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    if (on_line) close(fds[1]);
    if (rc != 0) {
        if (on_line) close(fds[0]);
        return -1;
    }
    if (on_line) {
        std::string pending;
        char buf[4096];
        ssize_t n;
        try {
            while ((n = read(fds[0], buf, sizeof buf)) > 0) {
                pending.append(buf, static_cast<size_t>(n));
                size_t nl;
                while ((nl = pending.find('\n')) != std::string::npos) {
                    std::string line = pending.substr(0, nl);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    on_line(line);
                    pending.erase(0, nl + 1);
                }
            }
            if (!pending.empty()) on_line(pending);
        } catch (...) {
            // The callback failed: stop the child and reap it before rethrowing,
            // so neither the pipe nor a zombie is left behind.
            close(fds[0]);
            kill(pid, SIGTERM);
            int st = 0;
            while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
            }
            throw;
        }
        close(fds[0]);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

#endif

}  // namespace fdp::process
