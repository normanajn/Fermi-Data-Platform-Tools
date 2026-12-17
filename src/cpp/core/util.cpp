// util.cpp - small internal helpers.
#include "util.hpp"

#include <fdp/error.hpp>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <random>
#include <sstream>

#if defined(_WIN32)
#  include <io.h>
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif
#if defined(__APPLE__)
#  include <mach-o/dyld.h>
#endif

namespace fs = std::filesystem;

namespace fdp::util {

std::string trim(const std::string &s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

std::vector<std::string> split(const std::string &s, char sep, bool skip_empty) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) {
            if (!cur.empty() || !skip_empty) out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty() || !skip_empty) out.push_back(cur);
    return out;
}

bool starts_with(const std::string &s, const std::string &prefix) { return s.rfind(prefix, 0) == 0; }

bool ends_with(const std::string &s, const std::string &suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::optional<bool> parse_bool(const std::string &s) {
    std::string l = lower(trim(s));
    if (l == "1" || l == "true" || l == "yes" || l == "on") return true;
    if (l == "0" || l == "false" || l == "no" || l == "off" || l.empty()) return false;
    return std::nullopt;
}

std::string getenv_str(const char *name) {
#if defined(_WIN32)
    // The environment of the process, not the C runtime's copy: a statically
    // linked runtime (Python wheel) does not see later changes by others, such
    // as os.environ[...] = ... in Python.
    std::wstring wname(name, name + std::char_traits<char>::length(name));
    DWORD n = GetEnvironmentVariableW(wname.c_str(), nullptr, 0);
    if (n == 0) return "";
    std::wstring w(n, L'\0');
    w.resize(GetEnvironmentVariableW(wname.c_str(), w.data(), n));
    int len = WideCharToMultiByte(CP_ACP, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_ACP, 0, w.data(), static_cast<int>(w.size()), s.data(), len, nullptr, nullptr);
    return s;
#else
    const char *v = std::getenv(name);
    return v ? std::string(v) : std::string();
#endif
}

bool is_file(const std::string &path) {
    std::error_code ec;
    return fs::is_regular_file(path, ec);
}

bool is_dir(const std::string &path) {
    std::error_code ec;
    return fs::is_directory(path, ec);
}

std::int64_t file_size(const std::string &path) {
    std::error_code ec;
    auto n = fs::file_size(path, ec);
    return ec ? -1 : static_cast<std::int64_t>(n);
}

void make_dirs(const std::string &path) {
    std::error_code ec;
    fs::create_directories(path, ec);
    if (ec && !is_dir(path)) throw Error(ErrorCode::Generic, "cannot create directory " + path + ": " + ec.message());
}

std::string temp_dir() {
    std::error_code ec;
    auto p = fs::temp_directory_path(ec);
    std::string s = ec ? std::string("/tmp") : p.string();
    while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) s.pop_back();
    return s;
}

std::string join_path(const std::string &a, const std::string &b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    return (fs::path(a) / fs::path(b)).string();
}

std::string base_name(const std::string &path) {
    std::string p = path;
    while (p.size() > 1 && (p.back() == '/' || p.back() == '\\')) p.pop_back();
    auto pos = p.find_last_of("/\\");
    return pos == std::string::npos ? p : p.substr(pos + 1);
}

std::string read_file(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw Error(ErrorCode::Generic, "cannot read " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string random_suffix() {
    static const char *tbl = "abcdefghijklmnopqrstuvwxyz0123456789";
    std::random_device rd;
    std::string s;
    for (int i = 0; i < 12; ++i) s += tbl[rd() % 36];
    return s;
}

void write_file_private(const std::string &path, const std::string &data) {
    fs::path p(path);
    if (p.has_parent_path()) make_dirs(p.parent_path().string());
    // The temporary file is always created here (O_EXCL) under an
    // unpredictable name: an existing file or a symbolic link planted in a
    // shared directory is never opened.  Mode 0600 from the start, without
    // umask(): the umask is process-wide and would also apply to files other
    // threads create meanwhile.
    std::string tmp;
    FILE *f = nullptr;
    for (int attempt = 0; attempt < 8 && !f; ++attempt) {
        tmp = path + ".tmp-" + random_suffix();
#if defined(_WIN32)
        f = std::fopen(tmp.c_str(), "wbx");
#else
        int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0 && !(f = fdopen(fd, "wb"))) {
            ::close(fd);
            ::unlink(tmp.c_str());
        }
#endif
        if (!f && errno != EEXIST) break;
    }
    if (!f) throw Error(ErrorCode::Generic, "cannot write " + tmp);
    bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) {
        std::remove(tmp.c_str());
        throw Error(ErrorCode::Generic, "write failed for " + tmp);
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);   // replaces a symbolic link at path, not its target
    if (ec) {
        fs::remove(tmp, ec);
        throw Error(ErrorCode::Generic, "cannot replace " + path);
    }
}

long current_uid() {
#if defined(_WIN32)
    return -1;
#else
    return static_cast<long>(getuid());
#endif
}

static int b64val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

std::string base64_decode(const std::string &in) {
    std::string out;
    std::uint32_t val = 0;   // unsigned: the high bits are shifted out
    int bits = -8;
    for (unsigned char c : in) {
        if (c == '=') break;
        int d = b64val(c);
        if (d < 0) {
            if (std::isspace(c)) continue;
            throw Error(ErrorCode::Generic, "invalid base64 data");
        }
        val = (val << 6) | static_cast<std::uint32_t>(d);
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<char>((val >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

std::string base64url_decode(const std::string &in) { return base64_decode(in); }

std::string base64_encode(const std::string &in) {
    static const char *tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::uint32_t val = 0;
    int bits = -6;
    for (unsigned char c : in) {
        val = (val << 8) | c;
        bits += 8;
        while (bits >= 0) {
            out.push_back(tbl[(val >> bits) & 0x3F]);
            bits -= 6;
        }
    }
    if (bits > -6) out.push_back(tbl[((val << 8) >> (bits + 8)) & 0x3F]);
    while (out.size() % 4) out.push_back('=');
    return out;
}

std::string hex(const unsigned char *data, size_t n) {
    static const char *digits = "0123456789abcdef";
    std::string out;
    out.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        out.push_back(digits[data[i] >> 4]);
        out.push_back(digits[data[i] & 0xF]);
    }
    return out;
}

std::int64_t now_epoch() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

static std::tm to_tm(std::int64_t epoch, bool utc) {
    std::time_t t = static_cast<std::time_t>(epoch);
    std::tm tm{};
#if defined(_WIN32)
    if (utc) gmtime_s(&tm, &t); else localtime_s(&tm, &t);
#else
    if (utc) gmtime_r(&t, &tm); else localtime_r(&t, &tm);
#endif
    return tm;
}

std::string format_time_utc(std::int64_t epoch) {
    std::tm tm = to_tm(epoch, true);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

std::string format_time_local(std::int64_t epoch) {
    std::tm tm = to_tm(epoch, false);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &tm);
    return buf;
}

std::int64_t parse_http_date(const std::string &s) {
    // "Wed, 18 Mar 2026 23:33:25 GMT"
    std::tm tm{};
    std::istringstream in(s);
    in.imbue(std::locale::classic());
    in >> std::get_time(&tm, "%a, %d %b %Y %H:%M:%S");
    if (in.fail()) return 0;
#if defined(_WIN32)
    return static_cast<std::int64_t>(_mkgmtime(&tm));
#else
    return static_cast<std::int64_t>(timegm(&tm));
#endif
}

std::string human_size(std::int64_t bytes) {
    if (bytes < 0) return "-";
    const char *units = "BKMGTPE";
    double v = static_cast<double>(bytes);
    int u = 0;
    while (v >= 1024.0 && u < 6) {
        v /= 1024.0;
        ++u;
    }
    char buf[32];
    if (u == 0)
        std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(bytes));
    else
        std::snprintf(buf, sizeof buf, v < 10 ? "%.1f%c" : "%.0f%c", v, units[u]);
    return buf;
}

std::string human_duration(std::int64_t s) {
    if (s < 0) return "expired";
    char buf[32];
    if (s >= 86400)
        std::snprintf(buf, sizeof buf, "%lldd%02lldh", static_cast<long long>(s / 86400), static_cast<long long>((s % 86400) / 3600));
    else if (s >= 3600)
        std::snprintf(buf, sizeof buf, "%lldh%02lldm", static_cast<long long>(s / 3600), static_cast<long long>((s % 3600) / 60));
    else
        std::snprintf(buf, sizeof buf, "%lldm%02llds", static_cast<long long>(s / 60), static_cast<long long>(s % 60));
    return buf;
}

std::string which(const std::string &name) {
    if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos)
        return is_file(name) ? name : "";
    std::string path = getenv_str("PATH");
#if defined(_WIN32)
    const char sep = ';';
    const std::vector<std::string> exts = {"", ".exe", ".cmd", ".bat", ".py"};
#else
    const char sep = ':';
    const std::vector<std::string> exts = {""};
#endif
    for (const auto &dir : split(path, sep)) {
        for (const auto &ext : exts) {
            std::string cand = join_path(dir, name + ext);
#if defined(_WIN32)
            if (is_file(cand)) return cand;
#else
            if (is_file(cand) && access(cand.c_str(), X_OK) == 0) return cand;
#endif
        }
    }
    return "";
}

std::string executable_dir() {
    std::string exe;
#if defined(_WIN32)
    std::wstring buf(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0) return "";
    buf.resize(n);
    return fs::path(buf).parent_path().string();
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return "";
    exe = buf.c_str();
#else
    exe = "/proc/self/exe";
#endif
#if !defined(_WIN32)
    // Resolve symlinks (/usr/local/bin/fdp-ls -> FDP Browser.app/Contents/Helpers/fdp-ls).
    std::error_code ec;
    fs::path real = fs::canonical(exe, ec);
    if (ec) return "";
    return real.parent_path().string();
#endif
}

}  // namespace fdp::util
