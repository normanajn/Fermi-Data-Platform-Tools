// xrootd.cpp - XRootD backend (XrdCl).  Built when FDP_HAVE_XROOTD is defined.
#include "backends.hpp"

#include <fdp/checksum.hpp>
#include <fdp/error.hpp>

#include "../core/bearer_env.hpp"
#include "../core/cadir.hpp"
#include "../core/http.hpp"
#include "../core/local_dest.hpp"
#include "../core/util.hpp"

#if defined(FDP_HAVE_XROOTD)
#  include <XrdCl/XrdClCopyProcess.hh>
#  include <XrdCl/XrdClFileSystem.hh>
#  include <XrdCl/XrdClPropertyList.hh>
#  include <XProtocol/XProtocol.hh>
#  include <XrdVersion.hh>
#endif

#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace fdp {

#if defined(FDP_HAVE_XROOTD)

bool xrootd_available() noexcept { return true; }

namespace {

[[noreturn]] void raise_xrd(const XrdCl::XRootDStatus &st, const std::string &what) {
    ErrorCode code = ErrorCode::Server;
    switch (st.errNo) {
    case kXR_NotFound: code = ErrorCode::NotFound; break;
    case kXR_NotAuthorized:
        throw Error(ErrorCode::Auth, what + ": " + st.ToStr() +
                                         " (over XRootD the token's storage scopes must cover the path; "
                                         "public data is readable without a token over WebDAV)");
    case kXR_ItExists: code = ErrorCode::Exists; break;
    default:
        if (!st.IsOK() && st.code != XrdCl::errErrorResponse) code = ErrorCode::Network;
    }
    throw Error(code, what + ": " + st.ToStr());
}

// CopyProgressHandler job numbers are uint16_t in XRootD 5 and uint32_t in 6.
#if XrdVNUMBER >= 60000
using JobNum = uint32_t;
#else
using JobNum = uint16_t;
#endif

class Progress_ : public XrdCl::CopyProgressHandler {
public:
    Progress_(const TransferOptions &opts, const Progress &base) : opts_(opts), base_(base) {}
    void JobProgress(JobNum, uint64_t done, uint64_t total) override {
        if (!opts_.progress) return;
        Progress p = base_;
        p.bytes_done = static_cast<std::int64_t>(done);
        p.bytes_total = static_cast<std::int64_t>(total);
        if (!opts_.progress(p)) cancelled_ = true;
    }
    bool ShouldCancel(JobNum) override { return cancelled_ || (opts_.cancel && opts_.cancel->load()); }
    bool cancelled() const { return cancelled_ || (opts_.cancel && opts_.cancel->load()); }

private:
    const TransferOptions &opts_;
    Progress base_;
    bool cancelled_ = false;
};

class XRootDBackend : public StorageBackend {
public:
    XRootDBackend(const Config &config, TokenManager &tokens) : config_(config), tokens_(tokens) {
        ensure_x509_cert_dir(config_);   // ztn needs TLS, TLS needs a CA directory
    }

    Protocol protocol() const override { return Protocol::XRootD; }

    Entry stat(const Location &loc, bool with_checksum) override {
        XrdCl::FileSystem fs{XrdCl::URL(channel(loc, Access::Read))};
        XrdCl::StatInfo *info = nullptr;
        auto st = fs.Stat(loc.path, info, timeout());
        if (!st.IsOK()) raise_xrd(st, "stat " + loc.path);
        Entry e = to_entry(loc.path, info);
        delete info;
        if (with_checksum && !e.is_dir()) {
            std::string cs = checksum(loc);
            if (!cs.empty()) e.checksums["adler32"] = cs;
        }
        return e;
    }

    std::vector<Entry> list(const Location &dir) override {
        XrdCl::FileSystem fs{XrdCl::URL(channel(dir, Access::Read))};
        XrdCl::DirectoryList *dl = nullptr;
        auto st = fs.DirList(dir.path, XrdCl::DirListFlags::Stat, dl, timeout());
        if (!st.IsOK()) {
            // DirList on a file: return the file itself, as WebDAV does.
            Entry e = stat(dir, false);
            if (!e.is_dir()) return {e};
            raise_xrd(st, "list " + dir.path);
        }
        std::vector<Entry> out;
        for (auto it = dl->Begin(); it != dl->End(); ++it) {
            const std::string &name = (*it)->GetName();
            if (name == "." || name == "..") continue;
            if (name.empty() || name.find('/') != std::string::npos) {
                std::string bad = name;
                delete dl;
                throw Error(ErrorCode::Server, "listing of " + dir.path + " contains the invalid name '" + bad + "'; refused");
            }
            out.push_back(to_entry(normalize_path(dir.path + "/" + name), (*it)->GetStatInfo()));
        }
        delete dl;
        std::sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) { return a.name < b.name; });
        return out;
    }

    void mkdir(const Location &dir) override {
        XrdCl::FileSystem fs{XrdCl::URL(channel(dir, Access::Write))};
        auto st = fs.MkDir(dir.path, XrdCl::MkDirFlags::None,
                           XrdCl::Access::UR | XrdCl::Access::UW | XrdCl::Access::UX | XrdCl::Access::GR |
                               XrdCl::Access::GX | XrdCl::Access::OR | XrdCl::Access::OX,
                           timeout());
        if (!st.IsOK()) raise_xrd(st, "mkdir " + dir.path);
    }

    void remove(const Location &loc) override {
        Entry e = stat(loc, false);
        XrdCl::FileSystem fs{XrdCl::URL(channel(loc, Access::Write))};
        auto st = e.is_dir() ? fs.RmDir(loc.path, timeout()) : fs.Rm(loc.path, timeout());
        if (!st.IsOK()) raise_xrd(st, "rm " + loc.path);
    }

    std::string download(const Location &src, const std::string &local_path, const TransferOptions &opts,
                         const Progress &base) override {
        // XrdCl opens the file itself, by path, so the scratch name is an
        // unpredictable one that nobody can have planted (no resume over
        // XRootD).  force stays off: the file must not exist.
        LocalDest dest(local_path, opts.local_root, "." + util::random_suffix() + ".fdp-part");
        TransferOptions o = opts;
        o.replace = false;
        std::string verified;
        try {
            copy(full_url(src, Access::Read), local_url(dest.part()), o, base, "get " + src.path);
            if (dest.part_size() < 0) throw Error(ErrorCode::Generic, dest.part() + ": not a plain file after the download");
            if (opts.verify_checksum) {
                std::string remote = checksum(src);
                if (!remote.empty()) {
                    std::string local = dest.part_adler32();
                    if (local != remote)
                        throw Error(ErrorCode::Checksum, src.path + ": adler32 mismatch (remote " + remote +
                                                             ", received " + local + ")");
                    verified = "adler32:" + local;
                }
            }
            dest.commit();
        } catch (...) {
            dest.remove_part();
            throw;
        }
        return verified;
    }

    std::string upload(const std::string &local_path, const Location &dst, const TransferOptions &opts,
                       const Progress &base) override {
        copy(local_url(local_path), full_url(dst, Access::Write), opts, base, "put " + dst.path);
        if (!opts.verify_checksum) return "";
        std::string remote = checksum(dst);
        if (remote.empty()) return "";
        std::string local = file_checksum(local_path, "adler32");
        if (local != remote) {
            // Remove the bad copy, as WebDAV does: left in place it would be
            // taken for a good one by a later --skip-existing.
            XrdCl::FileSystem fs{XrdCl::URL(channel(dst, Access::Write))};
            auto rm = fs.Rm(dst.path, timeout());
            throw Error(ErrorCode::Checksum, dst.path + ": adler32 mismatch after upload (local " + local +
                                                 ", remote " + remote + "); " +
                                                 (rm.IsOK() ? "the remote copy was removed"
                                                            : "removing the remote copy failed: " + rm.ToString()));
        }
        return "adler32:" + local;
    }

private:
    time_t timeout() const { return static_cast<time_t>(config_.timeout); }

    // Token authentication uses the ztn security protocol, which reads the
    // token from the environment when a channel authenticates (the FDP door
    // ignores tokens passed as an authz CGI and rejects anonymous requests).
    // Each role gets its own channel (root://<role>@host), so connections
    // authenticated with different tokens are not shared.
    // Limitation: the environment is process-wide; a channel that must
    // re-authenticate while another role's token is selected uses that one.
    std::string channel(const Location &loc, Access access) {
        // ztn offers whatever bearer token it finds ($BEARER_TOKEN, ...,
        // /tmp/bt_u<uid>) to every server that asks, and no setting restricts
        // it to one server.  So other servers are refused, not accessed
        // "anonymously" as over WebDAV.
        if (!configured_server(loc.server))
            throw Error(ErrorCode::Unsupported,
                        loc.server + " is not the configured XRootD endpoint (" + config_.xrootd_url +
                            "); refused, because XRootD would offer it your bearer token. "
                            "Set endpoints.xrootd to use this server, or use WebDAV");
        auto tok = tokens_.for_path(loc.path, access, false);
        if (!tok) throw Error(ErrorCode::Auth, loc.path + ": XRootD access needs a token with a role");
        std::string user;
        if (tok->source == "$BEARER_TOKEN") {
            user = "env";
            bearer_env::select_user();
        } else {
            user = tok->source.substr(tok->source.find_last_of("/\\") + 1);
            auto us = user.rfind('_');
            if (us != std::string::npos) user = user.substr(us + 1);   // role name
            bearer_env::select_file(tok->source);
        }
        std::string server = loc.server;
        auto scheme = server.find("://");
        return server.substr(0, scheme + 3) + user + "@" + server.substr(scheme + 3);
    }

    // Same host and port; root:// and roots:// are the same service.
    bool configured_server(const std::string &server) const {
        auto plain = [](const std::string &u) { return util::starts_with(u, "roots://") ? "root://" + u.substr(8) : u; };
        return http::same_origin(plain(server) + "/", plain(config_.xrootd_url));
    }

    // XrdCl::CopyProcess parses both ends as URLs: a relative local path
    // ("f.dat", "./f.dat") fails with "Invalid arguments" / "Invalid
    // address", so hand it an absolute one (xrdcp does the same).
    static std::string local_url(const std::string &path) {
        std::error_code ec;
        auto abs = std::filesystem::absolute(path, ec);
        return ec ? path : abs.lexically_normal().string();
    }

    std::string full_url(const Location &loc, Access access) { return channel(loc, access) + "/" + loc.path; }

    std::string checksum(const Location &loc) {
        XrdCl::FileSystem fs{XrdCl::URL(channel(loc, Access::Read))};
        XrdCl::Buffer arg;
        arg.FromString(loc.path);
        XrdCl::Buffer *resp = nullptr;
        auto st = fs.Query(XrdCl::QueryCode::Checksum, arg, resp, timeout());
        if (!st.IsOK() || !resp) return "";
        std::string s = util::trim(resp->ToString());
        delete resp;
        // "adler32 be111976"
        auto sp = s.find(' ');
        if (sp == std::string::npos || util::lower(s.substr(0, sp)) != "adler32") return "";
        std::string v = util::lower(util::trim(s.substr(sp + 1)));
        while (v.size() < 8) v = "0" + v;
        return v;
    }

    void copy(const std::string &source, const std::string &target, const TransferOptions &opts,
              const Progress &base, const std::string &what) {
        XrdCl::PropertyList props, result;
        props.Set("source", source);
        props.Set("target", target);
        props.Set("force", opts.replace);
        props.Set("posc", true);
        XrdCl::CopyProcess proc;
        auto st = proc.AddJob(props, &result);
        if (!st.IsOK()) raise_xrd(st, what);
        st = proc.Prepare();
        if (!st.IsOK()) raise_xrd(st, what);
        Progress_ handler(opts, base);
        st = proc.Run(&handler);
        if (handler.cancelled()) throw Error(ErrorCode::Cancelled, what + ": cancelled");
        if (!st.IsOK()) raise_xrd(st, what);
        XrdCl::XRootDStatus job;
        if (result.Get("status", job) && !job.IsOK()) raise_xrd(job, what);
    }

    static Entry to_entry(const std::string &path, const XrdCl::StatInfo *info) {
        Entry e;
        e.path = path;
        e.name = path == "/" ? "/" : util::base_name(path);
        if (info) {
            bool dir = info->TestFlags(XrdCl::StatInfo::IsDir);
            e.type = dir ? EntryType::Directory : EntryType::File;
            e.size = dir ? -1 : static_cast<std::int64_t>(info->GetSize());
            e.mtime = static_cast<std::int64_t>(info->GetModTime());
        }
        return e;
    }

    Config config_;
    TokenManager &tokens_;
};

}  // namespace

std::unique_ptr<StorageBackend> make_xrootd_backend(const Config &config, TokenManager &tokens) {
    return std::make_unique<XRootDBackend>(config, tokens);
}

#else

bool xrootd_available() noexcept { return false; }

std::unique_ptr<StorageBackend> make_xrootd_backend(const Config &, TokenManager &) {
    throw Error(ErrorCode::Unsupported, "this build of libfdp has no XRootD support (rebuild with -DFDP_WITH_XROOTD=ON)");
}

#endif

}  // namespace fdp
