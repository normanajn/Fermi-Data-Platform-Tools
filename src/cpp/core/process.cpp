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
#  include <spawn.h>
#  include <sys/wait.h>
#  include <unistd.h>
extern char **environ;
#endif

namespace fdp::process {

#if defined(_WIN32)

static std::string quote(const std::string &a) {
    if (a.find_first_of(" \t\"") == std::string::npos) return a;
    std::string q = "\"";
    for (char c : a) {
        if (c == '"') q += '\\';
        q += c;
    }
    return q + "\"";
}

int run(const std::vector<std::string> &argv, const std::function<void(const std::string &)> &on_line) {
    std::string cmd;
    for (const auto &a : argv) cmd += (cmd.empty() ? "" : " ") + quote(a);
    if (!on_line) return std::system(("\"" + cmd + "\"").c_str());
    FILE *p = _popen((cmd + " 2>&1").c_str(), "r");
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
