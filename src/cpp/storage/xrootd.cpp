// xrootd.cpp - XRootD backend (XrdCl).  Built when FDP_HAVE_XROOTD is defined.
#include "backends.hpp"

#include <fdp/checksum.hpp>
#include <fdp/error.hpp>

#include "../core/http.hpp"
#include "../core/util.hpp"

#if defined(FDP_HAVE_XROOTD)
#  include <XrdCl/XrdClCopyProcess.hh>
#  include <XrdCl/XrdClFileSystem.hh>
#  include <XrdCl/XrdClPropertyList.hh>
#  include <XProtocol/XProtocol.hh>
#  include <XrdVersion.hh>
#endif

#include <cstdio>

namespace fdp {

#if defined(FDP_HAVE_XROOTD)

bool xrootd_available() noexcept { return true; }

namespace {

[[noreturn]] void raise_xrd(const XrdCl::XRootDStatus &st, const std::string &what) {
    ErrorCode code = ErrorCode::Server;
    switch (st.errNo) {
    case kXR_NotFound: code = ErrorCode::NotFound; break;
    case kXR_NotAuthorized: code = ErrorCode::Auth; break;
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
    XRootDBackend(const Config &config, TokenManager &tokens) : config_(config), tokens_(tokens) {}

    Protocol protocol() const override { return Protocol::XRootD; }

    Entry stat(const Location &loc, bool with_checksum) override {
        XrdCl::FileSystem fs{XrdCl::URL(loc.server)};
        XrdCl::StatInfo *info = nullptr;
        auto st = fs.Stat(path_cgi(loc, Access::Read), info, timeout());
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
        XrdCl::FileSystem fs{XrdCl::URL(dir.server)};
        XrdCl::DirectoryList *dl = nullptr;
        auto st = fs.DirList(path_cgi(dir, Access::Read), XrdCl::DirListFlags::Stat, dl, timeout());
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
            out.push_back(to_entry(normalize_path(dir.path + "/" + name), (*it)->GetStatInfo()));
        }
        delete dl;
        std::sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) { return a.name < b.name; });
        return out;
    }

    void mkdir(const Location &dir) override {
        XrdCl::FileSystem fs{XrdCl::URL(dir.server)};
        auto st = fs.MkDir(path_cgi(dir, Access::Write), XrdCl::MkDirFlags::None,
                           XrdCl::Access::UR | XrdCl::Access::UW | XrdCl::Access::UX | XrdCl::Access::GR |
                               XrdCl::Access::GX | XrdCl::Access::OR | XrdCl::Access::OX,
                           timeout());
        if (!st.IsOK()) raise_xrd(st, "mkdir " + dir.path);
    }

    void remove(const Location &loc) override {
        XrdCl::FileSystem fs{XrdCl::URL(loc.server)};
        Entry e = stat(loc, false);
        auto st = e.is_dir() ? fs.RmDir(path_cgi(loc, Access::Write), timeout())
                             : fs.Rm(path_cgi(loc, Access::Write), timeout());
        if (!st.IsOK()) raise_xrd(st, "rm " + loc.path);
    }

    std::string download(const Location &src, const std::string &local_path, const TransferOptions &opts,
                         const Progress &base) override {
        std::string part = local_path + ".fdp-part";
        std::remove(part.c_str());
        copy(full_url(src, Access::Read), part, opts, base, "get " + src.path);
        std::string verified;
        if (opts.verify_checksum) {
            std::string remote = checksum(src);
            if (!remote.empty()) {
                std::string local = file_checksum(part, "adler32");
                if (local != remote) {
                    std::remove(part.c_str());
                    throw Error(ErrorCode::Checksum, src.path + ": adler32 mismatch (remote " + remote +
                                                         ", received " + local + ")");
                }
                verified = "adler32:" + local;
            }
        }
        std::remove(local_path.c_str());
        if (std::rename(part.c_str(), local_path.c_str()) != 0)
            throw Error(ErrorCode::Generic, "cannot rename " + part + " to " + local_path);
        return verified;
    }

    std::string upload(const std::string &local_path, const Location &dst, const TransferOptions &opts,
                       const Progress &base) override {
        copy(local_path, full_url(dst, Access::Write), opts, base, "put " + dst.path);
        if (!opts.verify_checksum) return "";
        std::string remote = checksum(dst);
        if (remote.empty()) return "";
        std::string local = file_checksum(local_path, "adler32");
        if (local != remote)
            throw Error(ErrorCode::Checksum, dst.path + ": adler32 mismatch after upload (local " + local +
                                                 ", remote " + remote + ")");
        return "adler32:" + local;
    }

private:
    time_t timeout() const { return static_cast<time_t>(config_.timeout); }

    // Path with the bearer token as an authz CGI element, which both the
    // dCache xrootd door and the XRootD SciTokens plugin accept.  The FDP
    // xrootd door rejects anonymous requests ([3010] Authentication
    // required), so public paths also get a token.
    std::string path_cgi(const Location &loc, Access access) {
        std::string p = loc.path;
        if (auto tok = tokens_.for_path(loc.path, access, false)) p += "?authz=Bearer%20" + http::url_encode(tok->raw);
        return p;
    }

    std::string full_url(const Location &loc, Access access) { return loc.server + "/" + path_cgi(loc, access); }

    std::string checksum(const Location &loc) {
        XrdCl::FileSystem fs{XrdCl::URL(loc.server)};
        XrdCl::Buffer arg;
        arg.FromString(path_cgi(loc, Access::Read));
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
