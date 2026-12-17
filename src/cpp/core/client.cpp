// client.cpp - high-level list/get/put/rm/mkdir with planning and parallelism.
#include <fdp/client.hpp>
#include <fdp/error.hpp>

#include "../storage/backends.hpp"
#include "local_dest.hpp"
#include "util.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <filesystem>
#include <set>
#include <system_error>
#include <thread>

#if defined(_OPENMP)
#  include <omp.h>
#endif

namespace fs = std::filesystem;

namespace fdp {

namespace {

// fn(0) ... fn(n-1) on up to `threads` threads, next free index first.  fn must
// not throw.  Without OpenMP (the Python wheels: a second OpenMP runtime in a
// process that also loads e.g. PyTorch can abort it) plain threads do the same.
template <typename Fn>
void parallel_for(int n, int threads, Fn &&fn) {
    threads = std::max(1, std::min(threads, n));
#if defined(_OPENMP)
#  pragma omp parallel for schedule(dynamic, 1) num_threads(threads)
    for (int k = 0; k < n; ++k) fn(k);
#else
    std::atomic<int> next{0};
    auto work = [&] {
        for (int k; (k = next.fetch_add(1)) < n;) fn(k);
    };
    std::vector<std::thread> pool;
    try {
        for (int t = 1; t < threads; ++t) pool.emplace_back(work);
    } catch (const std::system_error &) {
        // no more threads available: go on with those that started
    }
    work();
    for (auto &t : pool) t.join();
#endif
}

}  // namespace

std::unique_ptr<StorageBackend> make_backend(Protocol protocol, const Config &config, TokenManager &tokens) {
    switch (protocol) {
    case Protocol::WebDAV: return make_webdav_backend(config, tokens);
    case Protocol::XRootD: return make_xrootd_backend(config, tokens);
    }
    throw Error(ErrorCode::Unsupported, "unknown protocol");
}

// An immutable configuration with its token manager and lazily created
// backends.  Never destroyed before the Client, so references handed out to
// running operations cannot dangle after reconfigure().
struct Client::State {
    explicit State(Config c) : config(std::move(c)), tokens(std::make_unique<TokenManager>(config)) {}
    const Config config;
    std::unique_ptr<TokenManager> tokens;
    std::mutex mutex;
    std::map<Protocol, std::unique_ptr<StorageBackend>> backends;

    StorageBackend &backend(Protocol p) {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = backends.find(p);
        if (it == backends.end()) it = backends.emplace(p, make_backend(p, config, *tokens)).first;
        return *it->second;
    }
};

Client::Client(Config config) { states_.push_back(std::make_unique<State>(std::move(config))); }

Client::~Client() = default;

Client::State &Client::state() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return *states_.back();
}

const Config &Client::config() const { return state().config; }

TokenManager &Client::tokens() { return *state().tokens; }

void Client::reconfigure(const Config &config) {
    auto fresh = std::make_unique<State>(config);
    std::lock_guard<std::mutex> lock(mutex_);
    // Keep the login mode (interactive, headless, fetching) and htgettoken
    // output callback: e.g. FDP(interactive=False) must not start browser
    // logins after a reconfigure.
    if (!states_.empty()) fresh->tokens->adopt_settings(*states_.back()->tokens);
    states_.push_back(std::move(fresh));
}

StorageBackend &Client::backend(Protocol p) { return state().backend(p); }

Entry Client::stat(const std::string &remote, bool with_checksum) {
    State &s = state();
    Location loc = Location::parse(remote, s.config);
    return s.backend(loc.protocol).stat(loc, with_checksum);
}

bool Client::exists(const std::string &remote) {
    State &s = state();
    Location loc = Location::parse(remote, s.config);
    return s.backend(loc.protocol).exists(loc);
}

std::vector<Entry> Client::list(const std::string &remote, bool recursive) {
    State &s = state();
    Location loc = Location::parse(remote, s.config);
    auto &be = s.backend(loc.protocol);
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

std::vector<Entry> Client::walk(const std::string &remote, int max_depth, std::map<std::string, std::string> *errors) {
    State &s = state();
    Location loc = Location::parse(remote, s.config);
    auto &be = s.backend(loc.protocol);
    std::map<std::string, std::vector<Entry>> children;   // directory path -> its entries
    children[loc.path] = be.list(loc);
    std::vector<std::string> level{loc.path};
    std::map<std::string, std::string> failed;
    for (int depth = 1; max_depth < 0 || depth < max_depth; ++depth) {
        std::vector<std::string> next;
        for (const auto &dir : level)
            for (const auto &e : children[dir])
                if (e.is_dir() && e.path != dir) next.push_back(e.path);
        if (next.empty()) break;
        int n = static_cast<int>(next.size());
        std::vector<std::vector<Entry>> lists(next.size());
        std::vector<std::string> errs(next.size());
        std::vector<std::exception_ptr> bad(next.size());
        auto one = [&](int k) {
            Location child = loc;
            child.path = next[static_cast<size_t>(k)];
            try {
                lists[static_cast<size_t>(k)] = be.list(child);
            } catch (const std::exception &e) {
                errs[static_cast<size_t>(k)] = e.what();
                bad[static_cast<size_t>(k)] = std::current_exception();
            }
        };
        parallel_for(n, s.config.parallel, one);
        for (size_t k = 0; k < next.size(); ++k) {
            if (bad[k]) {
                if (!errors) std::rethrow_exception(bad[k]);
                failed[next[k]] = errs[k];
            }
            children[next[k]] = std::move(lists[k]);
        }
        level = std::move(next);
    }
    // Assemble pre-order from the per-directory listings.
    std::vector<Entry> out;
    std::vector<const Entry *> stack;
    auto push_kids = [&](const std::string &dir) {
        auto it = children.find(dir);
        if (it == children.end()) return;
        for (auto e = it->second.rbegin(); e != it->second.rend(); ++e)
            if (e->path != dir) stack.push_back(&*e);
    };
    push_kids(loc.path);
    while (!stack.empty()) {
        const Entry *e = stack.back();
        stack.pop_back();
        out.push_back(*e);
        if (e->is_dir()) push_kids(e->path);
    }
    if (errors) errors->insert(failed.begin(), failed.end());
    return out;
}

void Client::read(const std::string &remote, const std::function<bool(const char *, size_t)> &sink,
                  const TransferOptions &opts) {
    State &s = state();
    Location loc = Location::parse(remote, s.config);
    Progress base;
    base.source = loc.path;
    base.file_index = base.file_count = 1;
    s.backend(loc.protocol).read(loc, sink, opts, base);
}

void Client::mkdir(const std::string &remote, bool parents) { mkdir(location(remote), parents); }

void Client::mkdir(const Location &loc, bool parents) {
    State &s = state();
    auto &be = s.backend(loc.protocol);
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
        if (cur.path.size() <= s.config.base_path.size() && util::starts_with(s.config.base_path, cur.path)) continue;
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
    State &s = state();
    Location loc = Location::parse(remote, s.config);
    auto &be = s.backend(loc.protocol);
    Entry top = be.stat(loc);
    TransferResult result;
    std::vector<Entry> order;   // post-order: children before their directory
    if (top.is_dir()) {
        if (!recursive) throw Error(ErrorCode::Usage, loc.path + " is a directory (use -R)");
        auto all = list(remote, true);
        // list() is pre-order; deleting in reverse gives children first.
        order.assign(all.rbegin(), all.rend());
    }
    // The backends only return entries of the listed directory; check the
    // whole plan again before anything is deleted.
    for (const auto &e : order)
        if (!util::starts_with(e.path, loc.path == "/" ? "/" : loc.path + "/"))
            throw Error(ErrorCode::Server, e.path + " is not below " + loc.path + "; nothing was removed");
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
                item.code = static_cast<int>(err.code());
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
    std::string root;          // get: directory the user named, see LocalDest
    std::string part_suffix;   // get: scratch file name
};

using Clock = std::chrono::steady_clock;

template <typename Fn>
void run_jobs(std::vector<TransferItem> &items, const std::vector<int> &todo, int parallel, Fn &&fn) {
    int n = static_cast<int>(todo.size());
    if (n == 0) return;
    int threads = std::max(1, std::min(parallel, n));
    parallel_for(n, threads, [&](int k) {
        int i = todo[static_cast<size_t>(k)];
        fn(items[static_cast<size_t>(i)], i);
    });
}

bool cancelled(const TransferOptions &opts) { return opts.cancel && opts.cancel->load(); }

void mark_cancelled(TransferItem &item) {
    item.status = ItemStatus::Failed;
    item.error = "cancelled";
    item.code = static_cast<int>(ErrorCode::Cancelled);
}

bool transient(const Error &e) { return e.code() == ErrorCode::Network || e.code() == ErrorCode::Server; }

// A relative remote name that can be stored below a local directory: no
// empty, "." or ".." components, and on Windows no '\\' or ':' (path
// separators and drive/stream syntax there, legal characters in dCache).
bool local_name_ok(const std::string &rel) {
    if (rel.empty() || rel[0] == '/') return false;
    for (const auto &c : util::split(rel, '/', false)) {
        if (c.empty() || c == "." || c == "..") return false;
#if defined(_WIN32)
        if (c.find_first_of("\\:") != std::string::npos) return false;
#endif
    }
    return true;
}

// Destination identity for the duplicate check: macOS and Windows file
// systems are case-insensitive by default, so A.dat and a.dat would share
// one .fdp-part file.
std::string target_key(const std::string &local) {
#if defined(_WIN32) || defined(__APPLE__)
    return util::lower(local);
#else
    return local;
#endif
}

// Remote name of a file found below a local upload root: the path as listed,
// relative to the root without resolving symlinks (fs::relative canonicalises,
// so a link to ../x became "../x" and escaped the destination).  Empty if it
// is not strictly below the root.
std::string upload_rel(const fs::path &p, const fs::path &root) {
    fs::path r = p.lexically_relative(root);
    if (r.empty() || r.is_absolute() || r == ".") return "";
    for (const auto &c : r)
        if (c == "..") return "";
    return r.generic_string();
}

// child() normalises; anything not below root is refused.
bool below(const Location &l, const Location &root) {
    return l.path.size() > root.path.size() + 1 && util::starts_with(l.path, root.path == "/" ? "/" : root.path + "/");
}

}  // namespace

TransferResult Client::get(const std::vector<std::string> &remotes, const std::string &local_dest,
                           const TransferOptions &opts) {
    if (remotes.empty()) throw Error(ErrorCode::Usage, "no source given");
    bool dest_is_dir = remotes.size() > 1 || util::is_dir(local_dest) ||
                       (!local_dest.empty() && (local_dest.back() == '/' || local_dest.back() == '\\'));

    State &s = state();
    std::vector<Job> jobs;
    std::set<std::string> dirs;   // local directories of this transfer (target_key)
    TransferResult result;
    for (const auto &r : remotes) {
        Location loc = Location::parse(r, s.config);
        auto &be = s.backend(loc.protocol);
        Entry e;
        try {
            e = be.stat(loc);
        } catch (const Error &err) {
            // One missing or forbidden source fails its item, as in put(),
            // instead of aborting the whole transfer.
            TransferItem item;
            item.source = loc.path;
            item.status = ItemStatus::Failed;
            item.error = err.what();
            item.code = static_cast<int>(err.code());
            result.items.push_back(item);
            continue;
        }
        if (e.is_dir()) {
            if (!opts.recursive) {
                TransferItem item;
                item.source = loc.path;
                item.status = ItemStatus::Failed;
                item.error = "is a directory (use -R)";
                item.code = static_cast<int>(ErrorCode::Usage);
                result.items.push_back(item);
                continue;
            }
            // cp -r semantics: into an existing dir -> dest/<name>, else dest itself.
            // The namespace root has no name of its own: use dest itself.
            std::string root = ((dest_is_dir || util::is_dir(local_dest)) && loc.path != "/")
                                   ? util::join_path(local_dest, loc.name())
                                   : local_dest;
            // Links are refused below the directory the user named (local_dest),
            // which may itself be one.
            const std::string &anchor = local_dest;
            for (const auto &f : list(r, true)) {
                std::string rel = f.path.substr(loc.path.size());
                while (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
                if (!local_name_ok(rel)) {
                    // A remote name that is not a plain relative path here
                    // (e.g. "..\\x" on Windows) must not leave the destination.
                    TransferItem item;
                    item.source = f.path;
                    item.status = ItemStatus::Failed;
                    item.error = "remote name cannot be stored safely below " + root;
                    item.code = static_cast<int>(ErrorCode::Usage);
                    result.items.push_back(item);
                    continue;
                }
                std::string target = util::join_path(root, rel);
                if (f.is_dir()) {
                    dirs.insert(target_key(target));
                    if (opts.dry_run) continue;
                    try {
                        make_dirs_below(anchor, target);
                    } catch (const Error &err) {   // e.g. a symbolic link in the output tree
                        TransferItem item;
                        item.source = f.path;
                        item.destination = target;
                        item.status = ItemStatus::Failed;
                        item.error = err.what();
                        item.code = static_cast<int>(err.code());
                        result.items.push_back(item);
                    }
                    continue;
                }
                Location fl = loc;
                fl.path = f.path;
                jobs.push_back({fl, target, f.size, anchor, ""});
            }
            if (!opts.dry_run) make_dirs_below(anchor, root);
        } else {
            std::string target = dest_is_dir ? util::join_path(local_dest, loc.name()) : local_dest;
            jobs.push_back({loc, target, e.size, dest_is_dir ? local_dest : "", ""});
        }
    }
    if (dest_is_dir && !opts.dry_run) util::make_dirs(local_dest);

    size_t base_index = result.items.size();
    std::vector<int> todo;
    std::vector<Job> by_item(base_index + jobs.size());
    // Scratch files must not collide with any destination of this transfer
    // (a remote file may well be called x.fdp-part) or with each other.  The
    // choice is the same when the same command is repeated with --resume.
    std::set<std::string> reserved = dirs;
    for (const auto &j : jobs) reserved.insert(target_key(j.local));
    std::set<std::string> targets;
    for (size_t k = 0; k < jobs.size(); ++k) {
        Job &j = jobs[k];
        j.part_suffix = ".fdp-part";
        for (int n = 2; !reserved.insert(target_key(j.local + j.part_suffix)).second; ++n)
            j.part_suffix = ".fdp-part" + std::to_string(n);
        by_item[base_index + k] = j;
        TransferItem item;
        item.source = j.remote.path;
        item.destination = j.local;
        item.bytes = j.size > 0 ? j.size : 0;
        if (!targets.insert(target_key(j.local)).second) {
            // Two sources with the same name would write the same .fdp-part concurrently.
            item.status = ItemStatus::Failed;
            item.error = "another source in this transfer has the same destination " + j.local;
            item.code = static_cast<int>(ErrorCode::Usage);
        } else if (util::is_file(j.local) && !opts.replace) {
            if (opts.skip_existing) {
                item.status = ItemStatus::Skipped;
                item.error = "local file exists";
                item.code = static_cast<int>(ErrorCode::Exists);
            } else {
                item.status = ItemStatus::Failed;
                item.error = "local file exists (use --force to overwrite or --skip-existing)";
                item.code = static_cast<int>(ErrorCode::Exists);
            }
        } else if (!opts.dry_run) {
            todo.push_back(static_cast<int>(base_index + k));
        }
        result.items.push_back(std::move(item));
    }

    int total = static_cast<int>(jobs.size());
    run_jobs(result.items, todo, opts.parallel > 0 ? opts.parallel : s.config.parallel, [&](TransferItem &item, int idx) {
        if (cancelled(opts)) return mark_cancelled(item);
        const Job &j = by_item[static_cast<size_t>(idx)];
        TransferOptions o = opts;
        o.local_root = j.root;
        o.part_suffix = j.part_suffix;
        Progress base;
        base.source = j.remote.path;
        base.destination = j.local;
        base.bytes_total = j.size;
        base.file_index = idx - static_cast<int>(base_index) + 1;
        base.file_count = total;
        auto t0 = Clock::now();
        for (int attempt = 0;; ++attempt) {
            try {
                item.checksum = s.backend(j.remote.protocol).download(j.remote, j.local, o, base);
                item.status = ItemStatus::Done;
                item.bytes = util::file_size(j.local);
                item.error.clear();
                item.code = 0;
                break;
            } catch (const Error &e) {
                item.status = ItemStatus::Failed;
                item.error = e.what();
                item.code = static_cast<int>(e.code());
                if (!transient(e) || attempt >= s.config.retries || cancelled(opts)) break;
                o.resume = true;   // keep what already arrived in the .fdp-part file
            } catch (const std::exception &e) {
                item.status = ItemStatus::Failed;
                item.error = e.what();
                item.code = static_cast<int>(ErrorCode::Generic);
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
    State &s = state();
    Location dest = Location::parse(remote_dest, s.config);
    auto &be = s.backend(dest.protocol);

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
                item.error = "is a directory (use -R)";
                item.code = static_cast<int>(ErrorCode::Usage);
                result.items.push_back(item);
                continue;
            }
            Location root = dest_is_dir ? dest.child(util::base_name(src)) : dest;
            dirs.insert(root.path);
            std::vector<fs::path> files;
            // Symlink policy: a link to a file is uploaded with the target's
            // content under the link's own name (dCache has no symlinks); a
            // link to a directory is not followed (the iterator does not
            // descend into it either) and is reported as skipped.
            auto skip = [&](const std::string &path, const std::string &why, ItemStatus st, ErrorCode code) {
                TransferItem item;
                item.source = path;
                item.status = st;
                item.error = why;
                if (st == ItemStatus::Failed) item.code = static_cast<int>(code);
                result.items.push_back(item);
            };
            for (auto it = fs::recursive_directory_iterator(src, fs::directory_options::skip_permission_denied);
                 it != fs::recursive_directory_iterator(); ++it) {
                std::string rel = upload_rel(it->path(), src);
                Location target = rel.empty() ? root : root.child(rel);
                if (rel.empty() || !below(target, root)) {
                    skip(it->path().string(), "remote name would leave " + root.path, ItemStatus::Failed,
                         ErrorCode::Usage);
                    continue;
                }
                if (it->is_symlink() && it->is_directory()) {
                    skip(it->path().string(), "symbolic link to a directory, not followed", ItemStatus::Skipped,
                         ErrorCode::Ok);
                } else if (it->is_directory()) {
                    dirs.insert(target.path);
                } else if (it->is_symlink() && !fs::exists(it->path())) {
                    skip(it->path().string(), "dangling symbolic link", ItemStatus::Skipped, ErrorCode::Ok);
                } else if (it->is_regular_file()) {
                    jobs.push_back({target, it->path().string(), static_cast<std::int64_t>(it->file_size()), "", ""});
                }
            }
        } else if (util::is_file(src)) {
            Location target = dest_is_dir ? dest.child(util::base_name(src)) : dest;
            if (dest_is_dir) dirs.insert(dest.path);
            else dirs.insert(dest.parent().path);
            jobs.push_back({target, src, util::file_size(src), "", ""});
        } else {
            TransferItem item;
            item.source = src;
            item.status = ItemStatus::Failed;
            item.error = "no such local file or directory";
            item.code = static_cast<int>(ErrorCode::NotFound);
            result.items.push_back(item);
        }
    }

    // Create remote directories (sorted, so parents come first).
    if (!opts.dry_run && opts.make_parents) {
        for (const auto &d : dirs) {
            if (cancelled(opts)) break;   // the jobs report it
            Location dl = dest;
            dl.path = d;
            mkdir(dl, true);
        }
    }

    size_t base_index = result.items.size();
    std::vector<int> todo;
    std::vector<Job> by_item(base_index + jobs.size());
    std::set<std::string> targets;
    for (size_t k = 0; k < jobs.size(); ++k) {
        const Job &j = jobs[k];
        by_item[base_index + k] = j;
        TransferItem item;
        item.source = j.local;
        item.destination = j.remote.path;
        item.bytes = j.size;
        item.status = ItemStatus::Planned;
        if (!targets.insert(j.remote.path).second) {
            // As for downloads.  With --replace the jobs would delete each
            // other's upload.
            item.status = ItemStatus::Failed;
            item.error = "another source in this transfer has the same destination " + j.remote.path;
            item.code = static_cast<int>(ErrorCode::Usage);
        } else if (!opts.dry_run) {
            todo.push_back(static_cast<int>(base_index + k));
        }
        result.items.push_back(std::move(item));
    }

    int total = static_cast<int>(jobs.size());
    run_jobs(result.items, todo, opts.parallel > 0 ? opts.parallel : s.config.parallel, [&](TransferItem &item, int idx) {
        if (cancelled(opts)) return mark_cancelled(item);
        const Job &j = by_item[static_cast<size_t>(idx)];
        auto &b = s.backend(j.remote.protocol);
        auto t0 = Clock::now();
        try {
            // dCache refuses to overwrite: handle existing files explicitly.
            if (b.exists(j.remote)) {
                if (opts.skip_existing) {
                    item.status = ItemStatus::Skipped;
                    item.error = "remote file exists";
                    item.code = static_cast<int>(ErrorCode::Exists);
                    return;
                }
                if (!opts.replace) {
                    item.status = ItemStatus::Failed;
                    item.error = "remote file exists (dCache does not overwrite; use --replace or --skip-existing)";
                    item.code = static_cast<int>(ErrorCode::Exists);
                    return;
                }
                // Last chance to keep the existing file: from here on it is gone.
                if (cancelled(opts)) return mark_cancelled(item);
                b.remove(j.remote);
            }
        } catch (const std::exception &e) {   // never let an exception leave the OpenMP region
            item.status = ItemStatus::Failed;
            item.error = e.what();
            item.code = static_cast<int>(ErrorCode::Generic);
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
                item.code = 0;
                break;
            } catch (const Error &e) {
                item.status = ItemStatus::Failed;
                item.error = e.what();
                item.code = static_cast<int>(e.code());
                if (!transient(e) || attempt >= s.config.retries || cancelled(opts)) break;
                // A failed PUT may leave a partial file behind; clear it before retrying.
                try {
                    if (b.exists(j.remote)) b.remove(j.remote);
                } catch (const Error &) {
                }
            } catch (const std::exception &e) {
                item.status = ItemStatus::Failed;
                item.error = e.what();
                item.code = static_cast<int>(ErrorCode::Generic);
                break;
            }
        }
        item.seconds = std::chrono::duration<double>(Clock::now() - t0).count();
    });
    return result;
}

}  // namespace fdp
