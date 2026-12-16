// storage.hpp - storage locations, directory entries and protocol backends.
#pragma once

#include <fdp/config.hpp>
#include <fdp/export.hpp>
#include <fdp/token.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace fdp {

enum class Protocol { WebDAV, XRootD };

FDP_API const char *protocol_name(Protocol p) noexcept;

// A remote location: protocol, server base URL and absolute namespace path.
//   /amsc/dune/x                              -> default protocol, configured server
//   https://amsc.fnal.gov:2880/amsc/dune/x    -> WebDAV
//   davs://amsc.fnal.gov:2880/amsc/dune/x     -> WebDAV (https)
//   root://amsc.fnal.gov//amsc/dune/x         -> XRootD
struct FDP_API Location {
    Protocol protocol = Protocol::WebDAV;
    std::string server;   // scheme://host[:port], no trailing slash
    std::string path;     // absolute, normalised, no trailing slash (except "/")

    std::string url() const;                  // full URL with percent-encoded path
    std::string name() const;                 // last path component
    Location parent() const;
    Location child(const std::string &name) const;

    static Location parse(const std::string &text, const Config &config);
    static bool looks_remote(const std::string &text);   // URL or absolute /amsc path
};

FDP_API std::string normalize_path(const std::string &path);
FDP_API std::string percent_encode_path(const std::string &path);
FDP_API std::string percent_decode(const std::string &text);

enum class EntryType { File, Directory, Other };

struct FDP_API Entry {
    std::string path;                 // absolute namespace path
    std::string name;
    EntryType type = EntryType::Other;
    std::int64_t size = -1;
    std::int64_t mtime = 0;           // seconds since the epoch, UTC
    std::map<std::string, std::string> checksums;   // "adler32" -> hex, "sha256" -> hex
    std::string locality;             // dCache ONLINE / NEARLINE / ..., if reported

    bool is_dir() const { return type == EntryType::Directory; }
    std::string to_json() const;
};

FDP_API std::string entries_to_json(const std::vector<Entry> &entries);

struct Progress {
    std::string source;
    std::string destination;
    std::int64_t bytes_done = 0;
    std::int64_t bytes_total = -1;    // -1 when unknown
    int file_index = 0;               // 1-based index in a multi-file transfer
    int file_count = 0;
};

// Return false to cancel the transfer.
using ProgressCallback = std::function<bool(const Progress &)>;

struct TransferOptions {
    bool recursive = false;
    bool skip_existing = false;       // put/get: leave existing destinations alone
    bool replace = false;             // put: delete then upload; get: overwrite local
    bool resume = false;              // get: continue a partial download (.fdp-part)
    bool make_parents = true;         // put: create missing remote directories
    bool verify_checksum = true;
    bool dry_run = false;
    int parallel = 1;
    ProgressCallback progress;
    std::atomic<bool> *cancel = nullptr;
    // Set by Client::get for the backends.  No symbolic link is followed below
    // local_root ("": the destination's parent directory).
    std::string local_root;
    std::string part_suffix = ".fdp-part";
};

enum class ItemStatus { Done, Skipped, Failed, Planned };

struct FDP_API TransferItem {
    std::string source;
    std::string destination;
    std::int64_t bytes = 0;
    ItemStatus status = ItemStatus::Planned;
    std::string checksum;             // "adler32:xxxxxxxx" verified, if any
    std::string error;
    int code = 0;                     // fdp::ErrorCode of a failed/skipped item
    double seconds = 0;
};

struct FDP_API TransferResult {
    std::vector<TransferItem> items;
    int done() const;
    int skipped() const;
    int failed() const;
    std::int64_t bytes() const;
    std::string to_json() const;
};

// Protocol backend.  One instance per (protocol, server); thread-safe for
// concurrent calls on different paths.
class FDP_API StorageBackend {
public:
    virtual ~StorageBackend() = default;
    virtual Protocol protocol() const = 0;

    virtual Entry stat(const Location &loc, bool with_checksum = false) = 0;
    virtual bool exists(const Location &loc);
    virtual std::vector<Entry> list(const Location &dir) = 0;
    virtual void mkdir(const Location &dir) = 0;               // single level
    virtual void remove(const Location &loc) = 0;              // file or empty directory

    // Single-file transfers.  verify: compare checksums.  Return the
    // verified checksum ("adler32:...") or an empty string.
    virtual std::string download(const Location &src, const std::string &local_path,
                                 const TransferOptions &opts, const Progress &base) = 0;
    virtual std::string upload(const std::string &local_path, const Location &dst,
                               const TransferOptions &opts, const Progress &base) = 0;

    // Stream a file's content to sink (return false from sink to stop).
    // Default: Error(Unsupported).
    virtual void read(const Location &src, const std::function<bool(const char *, size_t)> &sink,
                      const TransferOptions &opts, const Progress &base);
};

FDP_API std::unique_ptr<StorageBackend> make_backend(Protocol protocol, const Config &config,
                                                     TokenManager &tokens);
FDP_API bool xrootd_available() noexcept;

}  // namespace fdp
