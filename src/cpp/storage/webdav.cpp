// webdav.cpp - HTTPS/WebDAV backend for dCache.
#include "backends.hpp"

#include <fdp/checksum.hpp>
#include <fdp/error.hpp>

#include "../core/http.hpp"
#include "../core/util.hpp"

#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/xml_parser.hpp>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;
namespace pt = boost::property_tree;

namespace fdp {

const char *const kPropfindBody =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
    "<d:propfind xmlns:d=\"DAV:\" xmlns:dc=\"http://www.dcache.org/2013/webdav\">"
    "<d:prop><d:resourcetype/><d:getcontentlength/><d:getlastmodified/><d:displayname/>"
    "<dc:Checksums/></d:prop></d:propfind>";

namespace {

std::string local_name(const std::string &key) {
    auto c = key.find(':');
    return c == std::string::npos ? key : key.substr(c + 1);
}

const pt::ptree *child_local(const pt::ptree &node, const std::string &name) {
    for (const auto &kv : node)
        if (local_name(kv.first) == name) return &kv.second;
    return nullptr;
}

// dCache Checksums property: "adler32=be111976" or "adler32=..,md5_type=.."
void parse_checksums(const std::string &text, Entry &e) {
    for (const auto &part : util::split(text, ',')) {
        auto eq = part.find('=');
        if (eq == std::string::npos) continue;
        std::string algo = util::lower(util::trim(part.substr(0, eq)));
        std::string value = util::lower(util::trim(part.substr(eq + 1)));
        if (algo == "sha-256" || algo == "sha256") algo = "sha256";
        if (algo == "md5_type") algo = "md5";
        e.checksums[algo] = value;
    }
}

}  // namespace

bool is_direct_child(const std::string &path, const std::string &dir) {
    std::string prefix = dir == "/" ? "/" : dir + "/";
    return path.size() > prefix.size() && util::starts_with(path, prefix) &&
           path.find('/', prefix.size()) == std::string::npos;
}

std::vector<Entry> parse_multistatus(const std::string &xml) {
    pt::ptree tree;
    std::istringstream in(xml);
    try {
        pt::read_xml(in, tree, pt::xml_parser::no_comments);
    } catch (const pt::xml_parser_error &e) {
        throw Error(ErrorCode::Server, std::string("malformed PROPFIND response: ") + e.what());
    }
    const pt::ptree *ms = child_local(tree, "multistatus");
    if (!ms) throw Error(ErrorCode::Server, "PROPFIND response has no multistatus element");
    std::vector<Entry> out;
    for (const auto &resp : *ms) {
        if (local_name(resp.first) != "response") continue;
        Entry e;
        const pt::ptree *href = child_local(resp.second, "href");
        if (!href) continue;
        std::string h = util::trim(href->data());
        // Some servers return absolute URLs in href.
        auto scheme = h.find("://");
        if (scheme != std::string::npos) {
            auto slash = h.find('/', scheme + 3);
            h = slash == std::string::npos ? "/" : h.substr(slash);
        }
        bool trailing_slash = !h.empty() && h.back() == '/';
        e.path = normalize_path(percent_decode(h));
        e.name = e.path == "/" ? "/" : util::base_name(e.path);
        bool is_collection = false;
        for (const auto &ps : resp.second) {
            if (local_name(ps.first) != "propstat") continue;
            const pt::ptree *status = child_local(ps.second, "status");
            if (status && status->data().find(" 200") == std::string::npos) continue;
            const pt::ptree *prop = child_local(ps.second, "prop");
            if (!prop) continue;
            for (const auto &p : *prop) {
                std::string n = local_name(p.first);
                if (n == "resourcetype") {
                    if (child_local(p.second, "collection")) is_collection = true;
                } else if (n == "getcontentlength") {
                    try {
                        e.size = std::stoll(util::trim(p.second.data()));
                    } catch (...) {
                    }
                } else if (n == "getlastmodified") {
                    e.mtime = util::parse_http_date(util::trim(p.second.data()));
                } else if (n == "Checksums") {
                    parse_checksums(p.second.data(), e);
                }
            }
        }
        e.type = (is_collection || (trailing_slash && e.size < 0)) ? EntryType::Directory : EntryType::File;
        if (e.type == EntryType::Directory) e.size = -1;
        out.push_back(std::move(e));
    }
    return out;
}

namespace {

class WebDavBackend : public StorageBackend {
public:
    WebDavBackend(const Config &config, TokenManager &tokens) : config_(config), tokens_(tokens) {}

    Protocol protocol() const override { return Protocol::WebDAV; }

    Entry stat(const Location &loc, bool /*with_checksum*/) override {
        auto entries = propfind(loc, 0);
        if (entries.empty()) throw Error(ErrorCode::NotFound, loc.path + ": not found");
        Entry e = entries.front();
        e.path = loc.path;
        e.name = loc.name();
        return e;
    }

    std::vector<Entry> list(const Location &dir) override {
        auto entries = propfind(dir, 1);
        std::vector<Entry> out;
        Entry self;
        bool have_self = false;
        for (auto &e : entries) {
            if (e.path == dir.path) {
                self = e;
                have_self = true;
                continue;
            }
            // Depth 1: anything but a direct child is a broken or hostile
            // listing.  Refuse all of it: recursive rm and get act on these paths.
            if (!is_direct_child(e.path, dir.path))
                throw Error(ErrorCode::Server, "listing of " + dir.path + " contains " + e.path +
                                                   ", which is not in that directory; refused");
            out.push_back(std::move(e));
        }
        if (out.empty() && have_self && !self.is_dir()) out.push_back(self);
        std::sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) { return a.name < b.name; });
        return out;
    }

    void mkdir(const Location &dir) override {
        auto req = request("MKCOL", dir, Access::Write);
        // Not idempotent: if a retry finds the directory, an earlier attempt
        // whose response was lost created it.
        auto r = retry_nonidempotent(req, 405);
        if (r.status == 201 || r.status == 200 || r.aborted_retry_ok) return;
        if (r.status == 405) throw Error(ErrorCode::Exists, dir.path + ": already exists", 405);
        http::raise(r, "MKCOL " + dir.path);
    }

    void remove(const Location &loc) override {
        auto req = request("DELETE", loc, Access::Write);
        auto r = retry_nonidempotent(req, 404);
        if (r.status == 200 || r.status == 202 || r.status == 204 || r.aborted_retry_ok) return;
        http::raise(r, "DELETE " + loc.path);
    }

    std::string download(const Location &src, const std::string &local_path, const TransferOptions &opts,
                         const Progress &base) override {
        std::string part = local_path + ".fdp-part";
        std::int64_t offset = 0;
        if (opts.resume && util::is_file(part)) offset = util::file_size(part);
        else std::remove(part.c_str());

        FILE *f = std::fopen(part.c_str(), offset > 0 ? "ab" : "wb");
        if (!f) throw Error(ErrorCode::Generic, "cannot write " + part);
        Adler32 adler;
        bool stream_sum = offset == 0;

        auto req = request("GET", src, Access::Read, true);
        req.headers.push_back("Want-Digest: adler32");
        if (offset > 0) req.headers.push_back("Range: bytes=" + std::to_string(offset) + "-");
        bool write_failed = false;
        std::int64_t written = 0;
        req.sink = [&](const char *data, size_t n) {
            if (std::fwrite(data, 1, n, f) != n) {
                write_failed = true;
                return false;
            }
            written += static_cast<std::int64_t>(n);
            if (stream_sum) adler.update(data, n);
            return true;
        };
        req.progress = progress_fn(opts, base, offset);
        auto r = http::perform(req);
        // fwrite only fills the stdio buffer: the last block reaches the file
        // in fflush/fclose, which fail on ENOSPC, EDQUOT or RLIMIT_FSIZE.  The
        // streamed adler32 covers the received bytes, not the stored ones, so
        // a failed flush must fail the transfer before verification or rename.
        int flush_errno = 0;
        errno = 0;
        if (std::fflush(f) != 0 || std::ferror(f)) flush_errno = errno ? errno : EIO;
        if (std::fclose(f) != 0 && !flush_errno) flush_errno = errno ? errno : EIO;
        if (write_failed || flush_errno) {
            std::remove(part.c_str());
            throw Error(ErrorCode::Generic, "write error on " + part +
                                                (flush_errno ? std::string(": ") + std::strerror(flush_errno) : ""));
        }
        // Second guard: the file on disk must hold everything received.
        if (util::file_size(part) != offset + written) {
            std::int64_t have = util::file_size(part);
            std::remove(part.c_str());
            throw Error(ErrorCode::Generic, "write error on " + part + ": " + std::to_string(have) +
                                                " bytes on disk, " + std::to_string(offset + written) + " expected");
        }
        if (!(r.status == 200 || (offset > 0 && r.status == 206)) || !r.error.empty()) {
            if (!opts.resume) std::remove(part.c_str());
            if (r.status == 416 && offset > 0) {
                // Range not satisfiable: the partial file may already be complete,
                // but only if its size matches the remote file.
                Entry e = stat(src, false);
                if (e.size != util::file_size(part)) {
                    std::remove(part.c_str());
                    throw Error(ErrorCode::Server, src.path + ": partial download does not match the remote size (" +
                                                       std::to_string(util::file_size(part)) + " vs " +
                                                       std::to_string(e.size) + "); restart without --resume");
                }
            } else {
                http::raise(r, "GET " + src.path);
            }
        }
        if (offset > 0 && r.status == 200) {
            // Server ignored the Range header and sent the whole file; the
            // part file now holds old+new data.  Start over without resume.
            std::remove(part.c_str());
            TransferOptions o = opts;
            o.resume = false;
            return download(src, local_path, o, base);
        }

        std::string verified;
        if (opts.verify_checksum) {
            std::string expected = digest_header_value(r.header("digest"), "adler32");
            if (expected.empty()) {
                Entry e = stat(src, true);
                auto it = e.checksums.find("adler32");
                if (it != e.checksums.end()) expected = it->second;
            }
            if (!expected.empty()) {
                std::string actual = stream_sum ? adler.hex() : file_checksum(part, "adler32");
                if (actual != expected) {
                    std::remove(part.c_str());
                    throw Error(ErrorCode::Checksum, src.path + ": adler32 mismatch (remote " + expected +
                                                         ", received " + actual + ")");
                }
                verified = "adler32:" + actual;
            }
        }
        std::error_code ec;
        fs::rename(part, local_path, ec);
        if (ec) {
            fs::remove(local_path, ec);
            fs::rename(part, local_path, ec);
            if (ec) throw Error(ErrorCode::Generic, "cannot rename " + part + " to " + local_path + ": " + ec.message());
        }
        return verified;
    }

    std::string upload(const std::string &local_path, const Location &dst, const TransferOptions &opts,
                       const Progress &base) override {
        std::string local_sum;
        if (opts.verify_checksum) local_sum = file_checksum(local_path, "adler32");
        auto req = request("PUT", dst, Access::Write, true);
        req.upload_path = local_path;
        // dCache verifies an RFC 3230 Digest on upload and rejects mismatches.
        if (!local_sum.empty()) req.headers.push_back("Digest: adler32=" + local_sum);
        req.progress = progress_fn(opts, base, 0);
        auto r = http::perform(req);
        if (!(r.status == 201 || r.status == 204 || r.status == 200) || !r.error.empty())
            http::raise(r, "PUT " + dst.path);
        if (!opts.verify_checksum) return "";
        Entry e = stat(dst, true);
        std::int64_t local_size = util::file_size(local_path);
        // A replica that fails verification is deleted, so that a later
        // --skip-existing cannot mistake it for a good copy.
        auto reject = [&](const std::string &why) {
            try {
                remove(dst);
            } catch (const Error &) {
            }
            throw Error(ErrorCode::Checksum, dst.path + ": " + why + " (the remote copy was removed)");
        };
        if (e.size >= 0 && e.size != local_size)
            reject("size mismatch after upload (local " + std::to_string(local_size) + ", remote " +
                   std::to_string(e.size) + ")");
        auto it = e.checksums.find("adler32");
        if (it == e.checksums.end()) return "";
        if (it->second != local_sum)
            reject("adler32 mismatch after upload (local " + local_sum + ", remote " + it->second + ")");
        return "adler32:" + local_sum;
    }

    void read(const Location &src, const std::function<bool(const char *, size_t)> &sink,
              const TransferOptions &opts, const Progress &base) override {
        auto req = request("GET", src, Access::Read, true);
        req.sink = sink;
        req.progress = progress_fn(opts, base, 0);
        auto r = http::perform(req);
        if (r.status != 200 || !r.error.empty()) http::raise(r, "GET " + src.path);
    }

private:
    struct RetryResult : http::Response {
        bool aborted_retry_ok = false;
    };

    // Retry transient failures of a non-idempotent request (DELETE, MKCOL);
    // on attempts after the first, ok_status (404 / 405) means an earlier
    // attempt succeeded but its response was lost.
    RetryResult retry_nonidempotent(const http::Request &req, long ok_status) {
        RetryResult out;
        for (int attempt = 0;; ++attempt) {
            static_cast<http::Response &>(out) = http::perform(req);
            if (attempt > 0 && out.error.empty() && out.status == ok_status) {
                out.aborted_retry_ok = true;
                return out;
            }
            bool transient = (!out.error.empty() && !out.aborted) || out.status == 502 || out.status == 503 ||
                             out.status == 504 || out.status == 429;
            if (!transient || attempt >= config_.retries) return out;
            std::this_thread::sleep_for(std::chrono::milliseconds(500 << std::min(attempt, 5)));
        }
    }

    http::Request request(const std::string &method, const Location &loc, Access access, bool transfer = false) {
        auto req = transfer ? http::make_transfer_request(config_, method, loc.url())
                            : http::make_request(config_, method, loc.url());
        // FDP tokens go only to the configured WebDAV endpoint (scheme, host,
        // port): a URL naming another server, or http:// instead of https://,
        // is accessed anonymously.  Use --server for another FDP door.
        if (http::same_origin(loc.url(), config_.webdav_url))
            if (auto tok = tokens_.for_path(loc.path, access)) req.headers.push_back(http::bearer(tok->raw));
        return req;
    }

    std::vector<Entry> propfind(const Location &loc, int depth) {
        auto req = request("PROPFIND", loc, Access::Read);
        req.headers.push_back("Depth: " + std::to_string(depth));
        req.headers.push_back("Content-Type: application/xml; charset=utf-8");
        req.body = kPropfindBody;
        req.has_body = true;
        auto r = http::perform_retry(req, config_.retries);
        if (r.status != 207 || !r.error.empty()) http::raise(r, "PROPFIND " + loc.path);
        return parse_multistatus(r.body);
    }

    static std::function<bool(std::int64_t, std::int64_t)> progress_fn(const TransferOptions &opts,
                                                                       const Progress &base, std::int64_t offset) {
        if (!opts.progress && !opts.cancel) return {};
        return [&opts, base, offset](std::int64_t now, std::int64_t total) {
            if (opts.cancel && opts.cancel->load()) return false;
            if (!opts.progress) return true;
            Progress p = base;
            p.bytes_done = offset + now;
            if (total > 0) p.bytes_total = offset + total;
            return opts.progress(p);
        };
    }

    Config config_;
    TokenManager &tokens_;
};

}  // namespace

std::unique_ptr<StorageBackend> make_webdav_backend(const Config &config, TokenManager &tokens) {
    return std::make_unique<WebDavBackend>(config, tokens);
}

}  // namespace fdp
