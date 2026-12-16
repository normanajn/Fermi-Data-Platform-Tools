// process.cpp - run a child process.
#include "process.hpp"

#include <cstdio>
#include <cstring>
#include <string>

#if defined(_WIN32)
#  include <cctype>
#  include <filesystem>
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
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

static std::wstring widen(const std::string &s) { return std::filesystem::path(s).wstring(); }

// CreateProcess starts the program directly: no cmd.exe, which would
// interpret & | < > ^ % in the arguments (a role or path may contain them).
// Batch files are the exception, Windows runs them through cmd.exe: their
// arguments are refused when they contain anything cmd would interpret.
int run(const std::vector<std::string> &argv_in, const std::function<void(const std::string &)> &on_line) {
    if (argv_in.empty()) return -1;
    std::vector<std::string> argv = argv_in;
    std::string ext = std::filesystem::path(argv[0]).extension().string();
    for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".bat" || ext == ".cmd") {
        for (const auto &a : argv)
            if (a.find_first_of("&|<>^%!\"\r\n") != std::string::npos) return -1;
    } else if (ext == ".py") {
        argv.insert(argv.begin(), {std::string("py.exe"), std::string("-3")});   // the Python launcher
    }
    std::string cmd;
    for (const auto &a : argv) cmd += (cmd.empty() ? "" : " ") + quote(a);
    std::wstring wcmd = widen(cmd);
    bool has_dir = argv[0].find_first_of("/\\") != std::string::npos;
    std::wstring app = has_dir ? widen(argv[0]) : std::wstring();   // else searched on PATH

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    HANDLE rd = nullptr, wr = nullptr, nul = INVALID_HANDLE_VALUE;
    std::vector<unsigned char> attrs;
    DWORD flags = 0;
    auto close_all = [&] {
        if (rd) CloseHandle(rd);
        if (wr) CloseHandle(wr);
        if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
        if (si.lpAttributeList) DeleteProcThreadAttributeList(si.lpAttributeList);
    };
    HANDLE inherit[2];
    if (on_line) {
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
        SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
        nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        if (nul == INVALID_HANDLE_VALUE) {
            close_all();
            return -1;
        }
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = nul;
        si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = wr;
        // Only these handles, not every inheritable one of a parallel transfer.
        inherit[0] = nul;
        inherit[1] = wr;
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        attrs.resize(size);
        auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrs.data());
        if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) {
            close_all();
            return -1;
        }
        si.lpAttributeList = list;
        if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof inherit, nullptr, nullptr)) {
            close_all();
            return -1;
        }
        flags = EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW;
    } else {
        si.StartupInfo.cb = sizeof si.StartupInfo;
    }
    BOOL ok = CreateProcessW(app.empty() ? nullptr : app.c_str(), wcmd.data(), nullptr, nullptr, TRUE, flags, nullptr,
                             nullptr, &si.StartupInfo, &pi);
    if (wr) {
        CloseHandle(wr);
        wr = nullptr;
    }
    if (!ok) {
        close_all();
        return -1;
    }
    if (on_line) {
        std::string pending;
        auto emit = [&](std::string line) {
            while (!line.empty() && line.back() == '\r') line.pop_back();
            on_line(line);
        };
        char buf[4096];
        DWORD n = 0;
        try {
            while (ReadFile(rd, buf, sizeof buf, &n, nullptr) && n > 0) {
                pending.append(buf, n);
                size_t nl;
                while ((nl = pending.find('\n')) != std::string::npos) {
                    emit(pending.substr(0, nl));
                    pending.erase(0, nl + 1);
                }
            }
            if (!pending.empty()) emit(pending);
        } catch (...) {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, INFINITE);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            close_all();
            throw;
        }
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    close_all();
    return static_cast<int>(code);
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
