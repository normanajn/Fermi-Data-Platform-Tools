// client.cpp - high-level list/get/put/rm/mkdir with planning and parallelism.
#include <fdp/client.hpp>
#include <fdp/error.hpp>

#include "../storage/backends.hpp"
#include "util.hpp"

#include <chrono>
#include <filesystem>
#include <set>

#if defined(_OPENMP)
#  include <omp.h>
#endif

namespace fs = std::filesystem;

namespace fdp {

std::unique_ptr<StorageBackend> make_backend(Protocol protocol, const Config &config, TokenManager &tokens) {
    switch (protocol) {
    case Protocol::WebDAV: return make_webdav_backend(config, tokens);
    case Protocol::XRootD: return make_xrootd_backend(config, tokens);
    }
    throw Error(ErrorCode::Unsupported, "unknown protocol");
}

Client::Client(Config config) : config_(std::move(config)), tokens_(std::make_unique<TokenManager>(config_)) {}

Client::~Client() = default;

void Client::reconfigure(const Config &config) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = config;
    tokens_ = std::make_unique<TokenManager>(config_);
    backends_.clear();
}

StorageBackend &Client::backend(Protocol p) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = backends_.find(p);
    if (it == backends_.end()) it = backends_.emplace(p, make_backend(p, config_, *tokens_)).first;
    return *it->second;
}

Entry Client::stat(const std::string &remote, bool with_checksum) {
    Location loc = location(remote);
    return backend(loc.protocol).stat(loc, with_checksum);
}

bool Client::exists(const std::string &remote) {
    Location loc = location(remote);
    return backend(loc.protocol).exists(loc);
}

std::vector<Entry> Client::list(const std::string &remote, bool recursive) {
    Location loc = location(remote);
    auto &be = backend(loc.protocol);
    auto entries = be.list(loc);
    if (!recursive) return entries;
    std::vector<Entry> out;
    std::vector<Entry> stack(entries.rbegin(), entries.rend());
    while (!stack.empty()) {
        Entry e = std::move(stack.back());
        stack.pop_back();
        bool dir = e.is_dir();
        std::string path = e.path;
        out.push_back(std::move(e));
        if (dir) {
            Location child = loc;
            child.path = path;
            auto kids = be.list(child);
            for (auto it = kids.rbegin(); it != kids.rend(); ++it) stack.push_back(std::move(*it));
        }
    }
    return out;
}

void Client::read(const std::string &remote, const std::function<bool(const char *, size_t)> &sink,
                  const TransferOptions &opts) {
    Location loc = location(remote);
    Progress base;
    base.source = loc.path;
    base.file_index = base.file_count = 1;
    backend(loc.protocol).read(loc, sink, opts, base);
}

void Client::mkdir(const std::string &remote, bool parents) {
    Location loc = location(remote);
    auto &be = backend(loc.protocol);
    if (!parents) {
        be.mkdir(loc);
        return;
    }
    // Walk down from the namespace root, creating what is missing.
    std::vector<std::string> parts = util::split(loc.path, '/');
    Location cur = loc;
    cur.path = "";
    for (const auto &p : parts) {
        cur.path += "/" + p;
        if (cur.path.size() <= config_.base_path.size() && util::starts_with(config_.base_path, cur.path)) continue;
        try {
            Entry e = be.stat(cur);
            if (!e.is_dir()) throw Error(ErrorCode::Exists, cur.path + " exists and is not a directory");
        } catch (const Error &e) {
            if (e.code() != ErrorCode::NotFound) throw;
            try {
                be.mkdir(cur);
            } catch (const Error &m) {
                if (m.code() != ErrorCode::Exists) throw;   // created concurrently
            }
        }
    }
}

TransferResult Client::remove(const std::string &remote, bool recursive, bool dry_run) {
    Location loc = location(remote);
    auto &be = backend(loc.protocol);
    Entry top = be.stat(loc);
    TransferResult result;
    std::vector<Entry> order;   // post-order: children before their directory
    if (top.is_dir()) {
        if (!recursive) throw Error(ErrorCode::Usage, loc.path + " is a directory (use -r)");
        auto all = list(remote, true);
        // list() is pre-order; deleting in reverse gives children first.
        order.assign(all.rbegin(), all.rend());
    }
    top.path = loc.path;
    order.push_back(top);
    for (const auto &e : order) {
        TransferItem item;
        item.source = e.path;
        item.bytes = e.size > 0 ? e.size : 0;
        if (dry_run) {
            item.status = ItemStatus::Planned;
        } else {
            Location l = loc;
            l.path = e.path;
            try {
                be.remove(l);
                item.status = ItemStatus::Done;
            } catch (const Error &err) {
                item.status = ItemStatus::Failed;
                item.error = err.what();
            }
        }
        result.items.push_back(std::move(item));
    }
    return result;
}

namespace {

struct Job {
    Location remote;
    std::string local;
    std::int64_t size = -1;
};

using Clock = std::chrono::steady_clock;

template <typename Fn>
void run_jobs(std::vector<TransferItem> &items, const std::vector<int> &todo, int parallel, Fn &&fn) {
    int n = static_cast<int>(todo.size());
    if (n == 0) return;
    int threads = std::max(1, std::min(parallel, n));
#if defined(_OPENMP)
#  pragma omp parallel for schedule(dynamic, 1) num_threads(threads)
    for (int k = 0; k < n; ++k) fn(items[static_cast<size_t>(todo[static_cast<size_t>(k)])], todo[static_cast<size_t>(k)]);
#else
    (void)threads;
    for (int k = 0; k < n; ++k) fn(items[static_cast<size_t>(todo[static_cast<size_t>(k)])], todo[static_cast<size_t>(k)]);
#endif
}

bool transient(const Error &e) { return e.code() == ErrorCode::Network || e.code() == ErrorCode::Server; }

}  // namespace

TransferResult Client::get(const std::vector<std::string> &remotes, const std::string &local_dest,
                           const TransferOptions &opts) {
    if (remotes.empty()) throw Error(ErrorCode::Usage, "no source given");
    bool dest_is_dir = remotes.size() > 1 || util::is_dir(local_dest) ||
                       (!local_dest.empty() && (local_dest.back() == '/' || local_dest.back() == '\\'));

    std::vector<Job> jobs;
    TransferResult result;
    for (const auto &r : remotes) {
        Location loc = location(r);
        auto &be = backend(loc.protocol);
        Entry e = be.stat(loc);
        if (e.is_dir()) {
            if (!opts.recursive) {
                TransferItem item;
                item.source = loc.path;
                item.status = ItemStatus::Failed;
                item.error = "is a directory (use -r)";
                result.items.push_back(item);
                continue;
            }
            // cp -r semantics: into an existing dir -> dest/<name>, else dest itself.
            std::string root = (dest_is_dir || util::is_dir(local_dest)) ? util::join_path(local_dest, loc.name())
                                                                         : local_dest;
            for (const auto &f : list(r, true)) {
                std::string rel = f.path.substr(loc.path.size());
                while (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
                std::string target = util::join_path(root, rel);
                if (f.is_dir()) {
                    if (!opts.dry_run) util::make_dirs(target);
                    continue;
                }
                Location fl = loc;
                fl.path = f.path;
                jobs.push_back({fl, target, f.size});
            }
            if (!opts.dry_run) util::make_dirs(root);
        } else {
            std::string target = dest_is_dir ? util::join_path(local_dest, loc.name()) : local_dest;
            jobs.push_back({loc, target, e.size});
        }
    }
    if (dest_is_dir && !opts.dry_run) util::make_dirs(local_dest);

    size_t base_index = result.items.size();
    std::vector<int> todo;
    std::vector<Job> by_item(base_index + jobs.size());
    for (size_t k = 0; k < jobs.size(); ++k) {
        const Job &j = jobs[k];
        by_item[base_index + k] = j;
        TransferItem item;
        item.source = j.remote.path;
        item.destination = j.local;
        item.bytes = j.size > 0 ? j.size : 0;
        if (util::is_file(j.local) && !opts.replace) {
            if (opts.skip_existing) {
                item.status = ItemStatus::Skipped;
                item.error = "local file exists";
            } else {
                item.status = ItemStatus::Failed;
                item.error = "local file exists (use --force to overwrite or --skip-existing)";
            }
        } else if (!opts.dry_run) {
            todo.push_back(static_cast<int>(base_index + k));
        }
        result.items.push_back(std::move(item));
    }

    int total = static_cast<int>(jobs.size());
    run_jobs(result.items, todo, opts.parallel > 0 ? opts.parallel : config_.parallel, [&](TransferItem &item, int idx) {
        const Job &j = by_item[static_cast<size_t>(idx)];
        Progress base;
        base.source = j.remote.path;
        base.destination = j.local;
        base.bytes_total = j.size;
        base.file_index = idx - static_cast<int>(base_index) + 1;
        base.file_count = total;
        auto t0 = Clock::now();
        for (int attempt = 0;; ++attempt) {
            try {
                if (!fs::path(j.local).parent_path().empty()) util::make_dirs(fs::path(j.local).parent_path().string());
                item.checksum = backend(j.remote.protocol).download(j.remote, j.local, opts, base);
                item.status = ItemStatus::Done;
                item.bytes = util::file_size(j.local);
                item.error.clear();
                break;
            } catch (const Error &e) {
                item.status = ItemStatus::Failed;
                item.error = e.what();
                if (!transient(e) || attempt >= config_.retries || (opts.cancel && opts.cancel->load())) break;
            } catch (const std::exception &e) {
                item.status = ItemStatus::Failed;
                item.error = e.what();
                break;
            }
        }
        item.seconds = std::chrono::duration<double>(Clock::now() - t0).count();
    });
    return result;
}

TransferResult Client::put(const std::vector<std::string> &locals, const std::string &remote_dest,
                           const TransferOptions &opts) {
    if (locals.empty()) throw Error(ErrorCode::Usage, "no source given");
    Location dest = location(remote_dest);
    auto &be = backend(dest.protocol);

    bool dest_exists_dir = false;
    try {
        dest_exists_dir = be.stat(dest).is_dir();
    } catch (const Error &e) {
        if (e.code() != ErrorCode::NotFound) throw;
    }
    bool dest_is_dir = dest_exists_dir || locals.size() > 1 || (!remote_dest.empty() && remote_dest.back() == '/');

    std::vector<Job> jobs;
    std::set<std::string> dirs;   // remote directories that must exist
    TransferResult result;
    for (const auto &l : locals) {
        std::string src = l;
        while (src.size() > 1 && (src.back() == '/' || src.back() == '\\')) src.pop_back();
        if (util::is_dir(src)) {
            if (!opts.recursive) {
                TransferItem item;
                item.source = src;
                item.status = ItemStatus::Failed;
                item.error = "is a directory (use -r)";
                result.items.push_back(item);
                continue;
            }
            Location root = dest_is_dir ? dest.child(util::base_name(src)) : dest;
            dirs.insert(root.path);
            std::vector<fs::path> files;
            for (auto it = fs::recursive_directory_iterator(src, fs::directory_options::skip_permission_denied);
                 it != fs::recursive_directory_iterator(); ++it) {
                std::string rel = fs::relative(it->path(), src).generic_string();
                if (it->is_directory()) {
                    dirs.insert(root.child(rel).path);
                } else if (it->is_regular_file()) {
                    jobs.push_back({root.child(rel), it->path().string(), static_cast<std::int64_t>(it->file_size())});
                }
            }
        } else if (util::is_file(src)) {
            Location target = dest_is_dir ? dest.child(util::base_name(src)) : dest;
            if (dest_is_dir) dirs.insert(dest.path);
            else dirs.insert(dest.parent().path);
            jobs.push_back({target, src, util::file_size(src)});
        } else {
            TransferItem item;
            item.source = src;
            item.status = ItemStatus::Failed;
            item.error = "no such local file or directory";
            result.items.push_back(item);
        }
    }

    // Create remote directories (sorted, so parents come first).
    if (!opts.dry_run && opts.make_parents) {
        for (const auto &d : dirs) {
            Location dl = dest;
            dl.path = d;
            mkdir(dl.url(), true);
        }
    }

    size_t base_index = result.items.size();
    std::vector<int> todo;
    std::vector<Job> by_item(base_index + jobs.size());
    for (size_t k = 0; k < jobs.size(); ++k) {
        const Job &j = jobs[k];
        by_item[base_index + k] = j;
        TransferItem item;
        item.source = j.local;
        item.destination = j.remote.path;
        item.bytes = j.size;
        item.status = ItemStatus::Planned;
        result.items.push_back(std::move(item));
        if (!opts.dry_run) todo.push_back(static_cast<int>(base_index + k));
    }

    int total = static_cast<int>(jobs.size());
    run_jobs(result.items, todo, opts.parallel > 0 ? opts.parallel : config_.parallel, [&](TransferItem &item, int idx) {
        const Job &j = by_item[static_cast<size_t>(idx)];
        auto &b = backend(j.remote.protocol);
        auto t0 = Clock::now();
        try {
            // dCache refuses to overwrite: handle existing files explicitly.
            if (b.exists(j.remote)) {
                if (opts.skip_existing) {
                    item.status = ItemStatus::Skipped;
                    item.error = "remote file exists";
                    return;
                }
                if (!opts.replace) {
                    item.status = ItemStatus::Failed;
                    item.error = "remote file exists (dCache does not overwrite; use --replace or --skip-existing)";
                    return;
                }
                b.remove(j.remote);
            }
        } catch (const Error &e) {
            item.status = ItemStatus::Failed;
            item.error = e.what();
            return;
        }
        Progress base;
        base.source = j.local;
        base.destination = j.remote.path;
        base.bytes_total = j.size;
        base.file_index = idx - static_cast<int>(base_index) + 1;
        base.file_count = total;
        for (int attempt = 0;; ++attempt) {
            try {
                item.checksum = b.upload(j.local, j.remote, opts, base);
                item.status = ItemStatus::Done;
                item.error.clear();
                break;
            } catch (const Error &e) {
                item.status = ItemStatus::Failed;
                item.error = e.what();
                if (!transient(e) || attempt >= config_.retries || (opts.cancel && opts.cancel->load())) break;
                // A failed PUT may leave a partial file behind; clear it before retrying.
                try {
                    if (b.exists(j.remote)) b.remove(j.remote);
                } catch (const Error &) {
                }
            } catch (const std::exception &e) {
                item.status = ItemStatus::Failed;
                item.error = e.what();
                break;
            }
        }
        item.seconds = std::chrono::duration<double>(Clock::now() - t0).count();
    });
    return result;
}

}  // namespace fdp
