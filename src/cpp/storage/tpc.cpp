// tpc.cpp - WebDAV third-party copy.
#include <fdp/error.hpp>
#include <fdp/tpc.hpp>

#include "../core/http.hpp"
#include "../core/util.hpp"

#include <chrono>

namespace fdp {

std::int64_t parse_perf_markers(const std::string &text, std::string &status) {
    std::int64_t bytes = -1;
    for (const auto &raw : util::split(text, '\n')) {
        std::string line = util::trim(raw);
        if (util::starts_with(line, "Stripe Bytes Transferred:")) {
            try {
                bytes = std::stoll(util::trim(line.substr(25)));
            } catch (...) {
            }
        } else if (util::starts_with(line, "success:") || util::starts_with(line, "failure:") ||
                   util::starts_with(line, "aborted:")) {
            status = line;
        }
    }
    return bytes;
}

TransferItem third_party_copy(Client &client, const std::string &source, const std::string &destination,
                              const TpcOptions &opts) {
    const Config &cfg = client.config();
    Location src = client.location(source);
    Location dst = client.location(destination);
    if (src.protocol != Protocol::WebDAV || dst.protocol != Protocol::WebDAV)
        throw Error(ErrorCode::Unsupported, "third-party copy needs WebDAV (https/davs) URLs on both sides");
    auto on_fdp = [&](const Location &l) {
        std::string fdp = cfg.webdav_url;
        while (!fdp.empty() && fdp.back() == '/') fdp.pop_back();
        return l.server == fdp;
    };
    bool dst_fdp = on_fdp(dst), src_fdp = on_fdp(src);
    if (!dst_fdp && !src_fdp) throw Error(ErrorCode::Usage, "one side of a third-party copy must be on FDP (" + cfg.webdav_url + ")");

    auto &tm = client.tokens();
    // FDP-side token from the role map; other side from the given issuer.
    auto fdp_token = [&](const Location &l, Access a) -> std::string {
        auto t = tm.for_path(l.path, a);
        return t ? t->raw : "";
    };
    auto other_token = [&](const Location &fdp_side) -> std::string {
        if (!opts.other_token_file.empty()) return decode_token(util::read_file(opts.other_token_file)).raw;
        std::string issuer = opts.other_issuer.empty() ? tm.project_of(fdp_side.path) : opts.other_issuer;
        if (issuer.empty()) throw Error(ErrorCode::Usage, "cannot tell the source issuer; use --other-issuer");
        return tm.get({issuer, opts.other_role}).raw;
    };
    std::string src_tok = src_fdp ? fdp_token(src, Access::Read) : other_token(dst);
    std::string dst_tok = dst_fdp ? fdp_token(dst, Access::Write) : other_token(src);

    bool pull = opts.mode == TpcOptions::Mode::Pull;
    auto req = http::make_request(cfg, "COPY", pull ? dst.url() : src.url());
    req.headers = {"Secure-Redirection: 1", "X-No-Delegate: 1", "Credential: none"};
    if (pull) {
        req.headers.push_back("Source: " + src.url());
        if (!dst_tok.empty()) req.origin_headers.push_back(http::bearer(dst_tok));
        if (!src_tok.empty()) req.origin_headers.push_back("TransferHeaderAuthorization: Bearer " + src_tok);
    } else {
        req.headers.push_back("Destination: " + dst.url());
        if (!src_tok.empty()) req.origin_headers.push_back(http::bearer(src_tok));
        if (!dst_tok.empty()) req.origin_headers.push_back("TransferHeaderAuthorization: Bearer " + dst_tok);
    }
    // Long transfers: no overall limit, the marker stream keeps the connection
    // alive; a silent one ends after transfer.stall_timeout.
    req.timeout = 0;
    req.stall_timeout = cfg.stall_timeout;
    // Called about once per second also when no markers arrive.
    req.progress = [&](std::int64_t, std::int64_t) { return !(opts.cancel && opts.cancel->load()); };

    TransferItem item;
    item.source = src.url();
    item.destination = dst.url();
    std::string stream, status;
    req.sink = [&](const char *d, size_t n) {
        stream.append(d, n);
        std::int64_t b = parse_perf_markers(stream, status);
        if (b >= 0) item.bytes = b;
        if (stream.size() > 65536) stream.erase(0, stream.size() - 4096);
        if (opts.cancel && opts.cancel->load()) return false;
        if (opts.progress && b >= 0) {
            Progress p;
            p.source = item.source;
            p.destination = item.destination;
            p.bytes_done = b;
            p.file_index = p.file_count = 1;
            if (!opts.progress(p)) return false;
        }
        return true;
    };
    auto t0 = std::chrono::steady_clock::now();
    auto r = http::perform(req);
    item.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!r.error.empty() || r.status < 200 || r.status >= 300) {
        item.status = ItemStatus::Failed;
        try {
            http::raise(r, "COPY");
        } catch (const Error &e) {
            item.error = e.what();
            item.code = static_cast<int>(e.code());
        }
        return item;
    }
    parse_perf_markers(stream, status);
    if (util::starts_with(status, "success")) {
        item.status = ItemStatus::Done;
    } else {
        item.status = ItemStatus::Failed;
        item.error = status.empty() ? "no success marker in COPY response" : status;
        item.code = static_cast<int>(status.find("exists") != std::string::npos ? ErrorCode::Exists : ErrorCode::Server);
    }
    return item;
}

}  // namespace fdp
