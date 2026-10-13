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

    // Configuration and token manager of the current state.  reconfigure()
    // installs a new state; operations already running keep using the state
    // they started with, and references returned here stay valid (retired
    // states are kept for the lifetime of the Client).
    const Config &config() const;
    TokenManager &tokens();

    // Install a new configuration (new token manager and backends).  Safe
    // to call while other threads run operations.
    void reconfigure(const Config &config);

    Location location(const std::string &text) const { return Location::parse(text, config()); }
    StorageBackend &backend(Protocol p);

    Entry stat(const std::string &remote, bool with_checksum = false);
    bool exists(const std::string &remote);
    std::vector<Entry> list(const std::string &remote, bool recursive = false);
    void mkdir(const std::string &remote, bool parents = false);
    void mkdir(const Location &loc, bool parents = false);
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
    struct State;
    State &state() const;
    std::vector<std::unique_ptr<State>> states_;   // back() is current
    mutable std::mutex mutex_;
};

}  // namespace fdp
