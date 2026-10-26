// location.cpp - remote locations, entries and transfer results.
#include <fdp/error.hpp>
#include <fdp/storage.hpp>

#include "../core/json.hpp"
#include "../core/util.hpp"

#include <cctype>

namespace fdp {

const char *protocol_name(Protocol p) noexcept {
    switch (p) {
    case Protocol::WebDAV: return "webdav";
    case Protocol::XRootD: return "xrootd";
    }
    return "?";
}

std::string normalize_path(const std::string &path) {
    std::vector<std::string> out;
    for (const auto &part : util::split(path, '/')) {
        if (part == ".") continue;
        if (part == "..") {
            if (!out.empty()) out.pop_back();
            continue;
        }
        out.push_back(part);
    }
    std::string s;
    for (const auto &p : out) s += "/" + p;
    return s.empty() ? "/" : s;
}

std::string percent_encode_path(const std::string &path) {
    static const char *digits = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : path) {
        if (std::isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(digits[c >> 4]);
            out.push_back(digits[c & 0xF]);
        }
    }
    return out;
}

std::string percent_decode(const std::string &text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && std::isxdigit(static_cast<unsigned char>(text[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(text[i + 2]))) {
            out.push_back(static_cast<char>(std::stoi(text.substr(i + 1, 2), nullptr, 16)));
            i += 2;
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

static std::string strip_slash(std::string s) {
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

std::string Location::url() const {
    if (protocol == Protocol::XRootD) return server + "/" + path;   // root://host//amsc/x
    return server + percent_encode_path(path);
}

std::string Location::name() const { return path == "/" ? "/" : util::base_name(path); }

Location Location::parent() const {
    Location l = *this;
    auto pos = path.find_last_of('/');
    l.path = (pos == 0 || pos == std::string::npos) ? "/" : path.substr(0, pos);
    return l;
}

Location Location::child(const std::string &name) const {
    Location l = *this;
    l.path = normalize_path(path + "/" + name);
    return l;
}

bool Location::looks_remote(const std::string &text) {
    static const char *schemes[] = {"https://", "http://", "davs://", "dav://", "root://", "roots://"};
    for (const char *s : schemes)
        if (util::starts_with(text, s)) return true;
    return false;
}

Location Location::parse(const std::string &text, const Config &config) {
    if (text.empty()) throw Error(ErrorCode::Usage, "empty remote path");
    Location loc;
    auto split_url = [&](const std::string &url, const std::string &scheme_out, size_t scheme_len) {
        auto slash = url.find('/', scheme_len);
        std::string hostport = url.substr(scheme_len, slash == std::string::npos ? std::string::npos : slash - scheme_len);
        if (hostport.empty()) throw Error(ErrorCode::Usage, "missing host in " + url);
        loc.server = scheme_out + hostport;
        std::string p = slash == std::string::npos ? "/" : url.substr(slash);
        auto q = p.find_first_of("?#");
        if (q != std::string::npos) p = p.substr(0, q);
        loc.path = normalize_path(percent_decode(p));
    };
    if (util::starts_with(text, "https://")) {
        loc.protocol = Protocol::WebDAV;
        split_url(text, "https://", 8);
    } else if (util::starts_with(text, "http://")) {
        loc.protocol = Protocol::WebDAV;
        split_url(text, "http://", 7);
    } else if (util::starts_with(text, "davs://")) {
        loc.protocol = Protocol::WebDAV;
        split_url(text, "https://", 7);
    } else if (util::starts_with(text, "dav://")) {
        loc.protocol = Protocol::WebDAV;
        split_url(text, "http://", 6);
    } else if (util::starts_with(text, "root://")) {
        loc.protocol = Protocol::XRootD;
        split_url(text, "root://", 7);
    } else if (util::starts_with(text, "roots://")) {
        loc.protocol = Protocol::XRootD;
        split_url(text, "roots://", 8);
    } else {
        loc.protocol = config.default_protocol == "xrootd" ? Protocol::XRootD : Protocol::WebDAV;
        loc.server = strip_slash(loc.protocol == Protocol::XRootD ? config.xrootd_url : config.webdav_url);
        std::string p = text;
        // Relative paths are taken relative to storage.cwd (fdp-cd), which
        // defaults to the namespace root: "dune/x" -> /amsc/dune/x.
        if (p[0] != '/') {
            std::string cwd = config.cwd.empty() ? config.base_path : config.cwd;
            if (cwd[0] != '/') cwd = config.base_path + "/" + cwd;
            p = cwd + "/" + p;
        }
        loc.path = normalize_path(p);
    }
    return loc;
}

std::string Entry::to_json() const {
    json::bj::object o;
    o["path"] = path;
    o["name"] = name;
    o["type"] = type == EntryType::Directory ? "dir" : (type == EntryType::File ? "file" : "other");
    o["size"] = size;
    o["mtime"] = mtime;
    o["mtime_utc"] = mtime ? util::format_time_utc(mtime) : "";
    json::bj::object cs;
    for (const auto &[k, v] : checksums) cs[k] = v;
    o["checksums"] = cs;
    if (!locality.empty()) o["locality"] = locality;
    return json::serialize(o);
}

std::string entries_to_json(const std::vector<Entry> &entries) {
    std::string s = "[";
    for (size_t i = 0; i < entries.size(); ++i) {
        if (i) s += ",";
        s += entries[i].to_json();
    }
    return s + "]";
}

int TransferResult::done() const {
    int n = 0;
    for (const auto &i : items) n += i.status == ItemStatus::Done;
    return n;
}

int TransferResult::skipped() const {
    int n = 0;
    for (const auto &i : items) n += i.status == ItemStatus::Skipped;
    return n;
}

int TransferResult::failed() const {
    int n = 0;
    for (const auto &i : items) n += i.status == ItemStatus::Failed;
    return n;
}

std::int64_t TransferResult::bytes() const {
    std::int64_t n = 0;
    for (const auto &i : items)
        if (i.status == ItemStatus::Done) n += i.bytes;
    return n;
}

std::string TransferResult::to_json() const {
    json::bj::object o;
    json::bj::array arr;
    for (const auto &i : items) {
        json::bj::object e;
        e["source"] = i.source;
        e["destination"] = i.destination;
        e["bytes"] = i.bytes;
        const char *st = "planned";
        switch (i.status) {
        case ItemStatus::Done: st = "done"; break;
        case ItemStatus::Skipped: st = "skipped"; break;
        case ItemStatus::Failed: st = "failed"; break;
        case ItemStatus::Planned: st = "planned"; break;
        }
        e["status"] = st;
        if (!i.checksum.empty()) e["checksum"] = i.checksum;
        if (!i.error.empty()) e["error"] = i.error;
        if (i.code) e["code"] = i.code;
        e["seconds"] = i.seconds;
        arr.push_back(std::move(e));
    }
    o["items"] = arr;
    o["done"] = done();
    o["skipped"] = skipped();
    o["failed"] = failed();
    o["bytes"] = bytes();
    return json::serialize(o);
}

void StorageBackend::read(const Location &src, const std::function<bool(const char *, size_t)> &,
                          const TransferOptions &, const Progress &) {
    throw Error(ErrorCode::Unsupported, std::string("streaming reads are not supported over ") +
                                            protocol_name(protocol()) + " (" + src.path + ")");
}

bool StorageBackend::exists(const Location &loc) {
    try {
        stat(loc);
        return true;
    } catch (const Error &e) {
        if (e.code() == ErrorCode::NotFound) return false;
        throw;
    }
}

}  // namespace fdp
