// local_dest.hpp - destination of a download (internal).
//
// A download is written to a scratch file next to its destination and renamed
// when complete.  The directory the user named (root) is trusted and may be
// a symbolic link; nothing below it may be one, so that neither a link in the
// output tree nor one planted as the scratch file redirects the data.  On
// POSIX the directory is opened once, component by component without
// following links, and every later step is relative to that descriptor: a
// directory swapped for a link meanwhile has no effect.  Windows checks the
// components for reparse points and then works with paths.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

namespace fdp {

// Create dir (root itself or below it) and everything missing up to it.
// Throws Error(Usage) if a component below root is a symbolic link.
void make_dirs_below(const std::string &root, const std::string &dir);

class LocalDest {
public:
    // root "": the parent directory of path.  Creates missing directories.
    LocalDest(const std::string &path, const std::string &root, const std::string &part_suffix);
    ~LocalDest();
    LocalDest(const LocalDest &) = delete;
    LocalDest &operator=(const LocalDest &) = delete;

    const std::string &part() const { return part_; }   // scratch file, for messages and XrdCl

    // Open the scratch file for writing.  resume: append to an existing one,
    // which must be a regular file of this user with a single link (Error
    // otherwise); offset is set to its size.  Else a leftover is removed and
    // the file is created anew.
    std::FILE *open_part(bool resume, std::int64_t &offset);
    std::int64_t part_size() const;        // -1 if missing or not a regular file
    std::string part_adler32() const;
    void remove_part() noexcept;
    void commit();                         // rename to path, replacing what is there

private:
    std::string path_, part_;
    std::string name_, part_name_;         // last components
    int dir_ = -1;                         // POSIX: the directory both are in
};

}  // namespace fdp
