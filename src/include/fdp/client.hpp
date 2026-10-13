// client.hpp - high-level operations used by the CLIs, GUIs and bindings.
#pragma once

#include <fdp/config.hpp>
#include <fdp/error.hpp>
#include <fdp/export.hpp>
#include <fdp/storage.hpp>
#include <fdp/token.hpp>

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace fdp {

class FDP_API Client {
public:
    explicit Client(Config config);
    ~Client();
    Client(const Client &) = delete;
    Client &operator=(const Client &) = delete;

    Config &config() { return config_; }
    TokenManager &tokens() { return *tokens_; }

    // Re-create the token manager and backends after config changes.
    void reconfigure(const Config &config);

    Location location(const std::string &text) const { return Location::parse(text, config_); }
    StorageBackend &backend(Protocol p);

    Entry stat(const std::string &remote, bool with_checksum = false);
    bool exists(const std::string &remote);
    std::vector<Entry> list(const std::string &remote, bool recursive = false);
    void mkdir(const std::string &remote, bool parents = false);
    // Recursive removal requires recursive=true for directories.
    TransferResult remove(const std::string &remote, bool recursive = false, bool dry_run = false);

    // Download remote files to local_dest.  With several sources, or a
    // directory source with opts.recursive, local_dest must be a directory
    // (created if missing).
    TransferResult get(const std::vector<std::string> &remotes, const std::string &local_dest,
                       const TransferOptions &opts);
    // Stream a remote file through sink without storing it.
    void read(const std::string &remote, const std::function<bool(const char *, size_t)> &sink,
              const TransferOptions &opts = {});

    // Upload local files to remote_dest (a directory if several sources or
    // a trailing '/' or an existing remote directory).
    TransferResult put(const std::vector<std::string> &locals, const std::string &remote_dest,
                       const TransferOptions &opts);

private:
    Config config_;
    std::unique_ptr<TokenManager> tokens_;
    std::map<Protocol, std::unique_ptr<StorageBackend>> backends_;
    std::mutex mutex_;
};

}  // namespace fdp
