// local_dest.cpp - see local_dest.hpp.
#include "local_dest.hpp"

#include <fdp/checksum.hpp>
#include <fdp/error.hpp>

#include "util.hpp"

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <vector>

#if defined(_WIN32)
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace fdp {

namespace {

// Components of dir below root; Error if dir is not at or below it.
std::vector<std::string> components_below(const std::string &root, const std::string &dir) {
    fs::path rel = fs::path(dir).lexically_normal().lexically_relative(fs::path(root).lexically_normal());
    std::vector<std::string> out;
    if (rel.empty() || rel.is_absolute()) throw Error(ErrorCode::Usage, dir + " is not below " + root);
    for (const auto &c : rel) {
        std::string s = c.string();
        if (s.empty() || s == ".") continue;
        if (s == "..") throw Error(ErrorCode::Usage, dir + " is not below " + root);
        out.push_back(s);
    }
    return out;
}

std::string clean_dir(std::string d) {
    while (d.size() > 1 && (d.back() == '/' || d.back() == '\\') && d[d.size() - 2] != ':') d.pop_back();
    return d.empty() ? "." : d;
}

[[noreturn]] void raise_link(const std::string &p) {
    throw Error(ErrorCode::Usage, p + " is a symbolic link or not a directory; not writing through it");
}

#if defined(_WIN32)

bool reparse_point(const std::string &p) {
    DWORD a = GetFileAttributesW(fs::path(p).wstring().c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
}

int open_dir_below(const std::string &root, const std::string &dir) {
    util::make_dirs(root);
    std::string cur = root;
    for (const auto &c : components_below(root, dir)) {
        cur = util::join_path(cur, c);
        if (reparse_point(cur)) raise_link(cur);
        util::make_dirs(cur);
    }
    return -1;
}

#else

int open_dir_below(const std::string &root, const std::string &dir) {
    auto parts = components_below(root, dir);
    util::make_dirs(root);
    int fd = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) throw Error(ErrorCode::Generic, "cannot open directory " + root + ": " + std::strerror(errno));
    std::string cur = root;
    for (const auto &c : parts) {
        cur = util::join_path(cur, c);
        if (::mkdirat(fd, c.c_str(), 0777) != 0 && errno != EEXIST) {
            int err = errno;
            ::close(fd);
            throw Error(ErrorCode::Generic, "cannot create directory " + cur + ": " + std::strerror(err));
        }
        int next = ::openat(fd, c.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        int err = errno;
        ::close(fd);
        if (next < 0) {
            if (err == ELOOP || err == ENOTDIR) raise_link(cur);
            throw Error(ErrorCode::Generic, "cannot open directory " + cur + ": " + std::strerror(err));
        }
        fd = next;
    }
    return fd;
}

#endif

}  // namespace

void make_dirs_below(const std::string &root, const std::string &dir) {
    int fd = open_dir_below(clean_dir(root), clean_dir(dir));
#if !defined(_WIN32)
    ::close(fd);
#else
    (void)fd;
#endif
}

LocalDest::LocalDest(const std::string &path, const std::string &root, const std::string &part_suffix)
    : path_(path), part_(path + part_suffix) {
    name_ = fs::path(path).filename().string();
    if (name_.empty() || name_ == "." || name_ == "..") throw Error(ErrorCode::Usage, "not a file name: " + path);
    part_name_ = name_ + part_suffix;
    std::string parent = clean_dir(fs::path(path).parent_path().string());
    dir_ = open_dir_below(root.empty() ? parent : clean_dir(root), parent);
}

#if defined(_WIN32)

LocalDest::~LocalDest() = default;

std::FILE *LocalDest::open_part(bool resume, std::int64_t &offset) {
    offset = 0;
    std::error_code ec;
    bool link = reparse_point(part_);
    if (resume && (link || fs::exists(part_, ec))) {
        if (link || !fs::is_regular_file(part_, ec) || fs::hard_link_count(part_, ec) != 1)
            throw Error(ErrorCode::Usage, part_ + " is not a plain file; remove it or download without --resume");
        std::FILE *f = std::fopen(part_.c_str(), "ab");
        if (!f) throw Error(ErrorCode::Generic, "cannot write " + part_ + ": " + std::strerror(errno));
        offset = util::file_size(part_);
        return f;
    }
    remove_part();
    std::FILE *f = std::fopen(part_.c_str(), "wbx");   // x: never an existing file
    if (!f) throw Error(ErrorCode::Generic, "cannot write " + part_ + ": " + std::strerror(errno));
    return f;
}

std::int64_t LocalDest::part_size() const { return reparse_point(part_) ? -1 : util::file_size(part_); }

std::string LocalDest::part_adler32() const { return file_checksum(part_, "adler32"); }

void LocalDest::remove_part() noexcept { std::remove(part_.c_str()); }

void LocalDest::commit() {
    std::error_code ec;
    fs::rename(part_, path_, ec);
    if (ec) {
        fs::remove(path_, ec);
        fs::rename(part_, path_, ec);
        if (ec) throw Error(ErrorCode::Generic, "cannot rename " + part_ + " to " + path_ + ": " + ec.message());
    }
}

#else

LocalDest::~LocalDest() {
    if (dir_ >= 0) ::close(dir_);
}

std::FILE *LocalDest::open_part(bool resume, std::int64_t &offset) {
    offset = 0;
    int fd = -1;
    if (resume) {
        // O_NONBLOCK: do not hang on a planted FIFO.
        fd = ::openat(dir_, part_name_.c_str(), O_WRONLY | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0 && errno != ENOENT)
            throw Error(ErrorCode::Usage, part_ + ": " + std::strerror(errno) +
                                              "; remove it or download without --resume");
        if (fd >= 0) {
            // A second link could be another file of the user's, put here by
            // someone else, so it is not appended to.
            struct stat st;
            if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid() || st.st_nlink != 1) {
                ::close(fd);
                throw Error(ErrorCode::Usage, part_ + " is not a plain file of this user; remove it or download "
                                                      "without --resume");
            }
            offset = static_cast<std::int64_t>(st.st_size);
        }
    }
    if (fd < 0) {
        remove_part();
        fd = ::openat(dir_, part_name_.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666);
        if (fd < 0) throw Error(ErrorCode::Generic, "cannot write " + part_ + ": " + std::strerror(errno));
    }
    std::FILE *f = ::fdopen(fd, offset > 0 ? "ab" : "wb");
    if (!f) {
        ::close(fd);
        throw Error(ErrorCode::Generic, "cannot write " + part_);
    }
    return f;
}

std::int64_t LocalDest::part_size() const {
    struct stat st;
    if (::fstatat(dir_, part_name_.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode)) return -1;
    return static_cast<std::int64_t>(st.st_size);
}

std::string LocalDest::part_adler32() const {
    int fd = ::openat(dir_, part_name_.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) throw Error(ErrorCode::Generic, "cannot read " + part_ + ": " + std::strerror(errno));
    Adler32 sum;
    std::vector<char> buf(1 << 20);
    ssize_t n;
    while ((n = ::read(fd, buf.data(), buf.size())) != 0) {
        if (n < 0) {
            if (errno == EINTR) continue;
            int err = errno;
            ::close(fd);
            throw Error(ErrorCode::Generic, "cannot read " + part_ + ": " + std::strerror(err));
        }
        sum.update(buf.data(), static_cast<size_t>(n));
    }
    ::close(fd);
    return sum.hex();
}

void LocalDest::remove_part() noexcept { ::unlinkat(dir_, part_name_.c_str(), 0); }

void LocalDest::commit() {
    // rename() replaces a symbolic link at path_ itself, not its target.
    if (::renameat(dir_, part_name_.c_str(), dir_, name_.c_str()) != 0)
        throw Error(ErrorCode::Generic, "cannot rename " + part_ + " to " + path_ + ": " + std::strerror(errno));
}

#endif

}  // namespace fdp
