// amsc_metadata.cpp - metadata generation and validation for MetaCat / the AmSC catalog.
//
// Mirrors the FDP example scripts generate_metadata.py and
// generate_metadata_remote.py: per-file name, size, checksum and the
// AmSC.common.{type,description,location} fields plus fn.path/fn.locations.
#include <fdp/checksum.hpp>
#include <fdp/error.hpp>
#include <fdp/metacat.hpp>

#include "../core/json.hpp"
#include "../core/util.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <map>
#include <set>
#include <vector>

namespace fs = std::filesystem;

namespace fdp::amsc {

namespace {

bool allowed(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '.' || c == '_' || c == '/';
}

std::string strip_slash(std::string s) {
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return s;
}

// MetaCat name: the last nsubdirs directories of rel plus the file name.
std::string metacat_name(const std::string &rel, int nsubdirs) {
    auto parts = util::split(rel, '/');
    if (parts.empty()) return rel;
    size_t keep = std::min(parts.size(), static_cast<size_t>(std::max(0, nsubdirs)) + 1);
    std::string out;
    for (size_t i = parts.size() - keep; i < parts.size(); ++i) out += (out.empty() ? "" : "/") + parts[i];
    return out;
}

json::bj::object file_record(const Config &config, const GenerateOptions &opts, const std::string &name,
                             const std::string &storage_path, std::int64_t size,
                             const std::map<std::string, std::string> &checksums) {
    std::string https = strip_slash(config.webdav_url) + percent_encode_path(storage_path);
    std::string root = strip_slash(config.xrootd_url) + storage_path;
    json::bj::object meta;
    meta["AmSC.common.type"] = "artifact";
    meta["AmSC.common.description"] =
        opts.description.empty() ? "This is a file from the " + opts.dataset + " dataset" : opts.description;
    meta["AmSC.common.location"] = https;
    meta["fn.path"] = storage_path;
    json::bj::array locs;
    locs.emplace_back(https);
    locs.emplace_back(root);
    meta["fn.locations"] = locs;

    json::bj::object cs;
    for (const auto &[k, v] : checksums) cs[k] = v;
    json::bj::object rec;
    rec["namespace"] = opts.namespace_name;
    rec["name"] = name;
    rec["size"] = size;
    rec["checksums"] = cs;
    rec["metadata"] = meta;
    return rec;
}

// Apply the bad-name policy; returns false when the file must be skipped.
bool handle_name(std::string &name, const GenerateOptions &opts, GenerateResult &res) {
    if (name_ok(name)) return true;
    switch (opts.bad_names) {
    case BadNames::Abort: res.bad.push_back(name); return false;
    case BadNames::Ignore: res.skipped.push_back(name); return false;
    case BadNames::Fix: {
        std::string fixed = fix_name(name);
        res.renamed.push_back(name + " -> " + fixed);
        name = fixed;
        return true;
    }
    }
    return false;
}

void finish(GenerateResult &res, json::bj::array &files) {
    if (!res.bad.empty()) {
        // Like the example scripts: report and generate nothing.
        files.clear();
        res.count = 0;
    }
    // Duplicate names within a namespace are rejected by MetaCat.
    std::vector<std::string> names;
    for (const auto &f : files) names.push_back(json::get_string(f.as_object(), "name"));
    std::sort(names.begin(), names.end());
    auto dup = std::adjacent_find(names.begin(), names.end());
    if (dup != names.end())
        throw Error(ErrorCode::Usage, "duplicate MetaCat name '" + *dup + "' - use --nsubdirs N to include directories");
    res.count = static_cast<int>(files.size());
    res.files_json = json::serialize(files);
}

}  // namespace

bool name_ok(const std::string &name) {
    if (name.empty()) return false;
    return std::all_of(name.begin(), name.end(), allowed);
}

std::string fix_name(const std::string &name) {
    std::string out = name;
    for (char &c : out)
        if (!allowed(c)) c = '_';
    return out;
}

GenerateResult generate_local(const Config &config, const std::string &dir, const GenerateOptions &opts) {
    if (!util::is_dir(dir)) throw Error(ErrorCode::NotFound, dir + ": not a directory");
    std::string abs = fs::absolute(dir).lexically_normal().generic_string();
    abs = strip_slash(abs);
    std::string remote = opts.remote_path;
    if (remote.empty()) {
        if (abs == config.base_path || util::starts_with(abs, config.base_path + "/"))
            remote = abs;
        else
            throw Error(ErrorCode::Usage, dir + " is not under " + config.base_path +
                                              "; give the matching storage path with --remote-path");
    }
    remote = strip_slash(normalize_path(remote));

    std::vector<fs::path> files;
    if (opts.recursive) {
        for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied);
             it != fs::recursive_directory_iterator(); ++it)
            if (it->is_regular_file()) files.push_back(it->path());
    } else {
        for (const auto &e : fs::directory_iterator(dir))
            if (e.is_regular_file()) files.push_back(e.path());
    }
    std::sort(files.begin(), files.end());

    GenerateResult res;
    json::bj::array out;
    int total = static_cast<int>(files.size()), index = 0;
    for (const auto &p : files) {
        ++index;
        // Lexical: fs::relative resolves symlinks and could yield "../x".
        std::string rel = p.lexically_relative(dir).generic_string();
        if (rel.empty() || util::starts_with(rel, "../") || rel == "..") continue;
        if (!opts.extension.empty() && !util::ends_with(rel, opts.extension)) continue;
        if (util::starts_with(util::base_name(rel), ".")) continue;   // hidden files
        if (rel.find("/metadata/") != std::string::npos || util::starts_with(rel, "metadata/")) continue;
        std::string name = metacat_name(rel, opts.nsubdirs);
        if (!handle_name(name, opts, res)) continue;
        if (opts.progress && !opts.progress(p.string(), index, total)) throw Error(ErrorCode::Cancelled, "cancelled");
        if (!res.bad.empty()) continue;   // keep scanning to report all bad names, skip the work
        // One pass for both checksums.
        FILE *f = std::fopen(p.string().c_str(), "rb");
        if (!f) throw Error(ErrorCode::Generic, "cannot read " + p.string());
        std::vector<char> buf(1 << 20);
        Adler32 a;
        Sha256 s;
        size_t n;
        std::int64_t size = 0;
        while ((n = std::fread(buf.data(), 1, buf.size(), f)) > 0) {
            a.update(buf.data(), n);
            s.update(buf.data(), n);
            size += static_cast<std::int64_t>(n);
        }
        std::fclose(f);
        out.push_back(file_record(config, opts, name, remote + "/" + rel, size,
                                  {{"sha256", s.hex()}, {"adler32", a.hex()}}));
    }
    finish(res, out);
    return res;
}

namespace {

// One batch of remote files to describe: entries named relative to base.
struct RemoteBatch {
    Location base;
    std::vector<Entry> entries;
    bool listed = true;   // from a directory listing (else: files selected one by one)
};

// Records for the files of every batch.  Names are validated and files read
// for sha256 only here, so only the batches' own files are touched.
GenerateResult remote_records(Client &client, const std::vector<RemoteBatch> &batches, const GenerateOptions &opts) {
    GenerateResult res;
    json::bj::array out;
    std::set<std::string> done;   // a file reached twice is described once
    int total = 0, index = 0;
    for (const auto &b : batches) total += static_cast<int>(b.entries.size());
    for (const auto &b : batches) {
        for (const auto &e : b.entries) {
            ++index;
            if (e.is_dir() || !done.insert(e.path).second) continue;
            std::string rel = e.path.substr(std::min(e.path.size(), b.base.path.size()));
            while (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
            if (!opts.extension.empty() && !util::ends_with(rel, opts.extension)) continue;
            // Same filters as generate_local for files found by listing:
            // hidden files and metadata/ directories are not data.
            if (b.listed && (util::starts_with(util::base_name(rel), ".") || rel.find("/metadata/") != std::string::npos ||
                             util::starts_with(rel, "metadata/")))
                continue;
            std::string name = metacat_name(rel, opts.nsubdirs);
            if (!handle_name(name, opts, res)) continue;
            if (opts.progress && !opts.progress(e.path, index, total)) throw Error(ErrorCode::Cancelled, "cancelled");
            if (!res.bad.empty()) continue;
            std::map<std::string, std::string> cs;
            auto ad = e.checksums.find("adler32");
            if (ad != e.checksums.end() && !ad->second.empty()) {
                cs["adler32"] = ad->second;
            } else {
                // XRootD listings carry no checksums: ask for it per file.
                Location fl = b.base;
                fl.path = e.path;
                Entry full = client.stat(fl.url(), true);
                auto fa = full.checksums.find("adler32");
                if (fa != full.checksums.end() && !fa->second.empty()) cs["adler32"] = fa->second;
            }
            if (opts.sha256) {
                Sha256 s;
                Location fl = b.base;
                fl.path = e.path;
                client.read(fl.url(), [&](const char *d, size_t n) {
                    s.update(d, n);
                    return true;
                });
                cs["sha256"] = s.hex();
            }
            out.push_back(file_record(client.config(), opts, name, e.path, e.size, cs));
        }
    }
    finish(res, out);
    return res;
}

bool under(const std::string &path, const std::string &dir) {
    return dir == "/" ? path.size() > 1 : util::starts_with(path, dir + "/");
}

}  // namespace

GenerateResult generate_remote(Client &client, const std::string &remote_dir, const GenerateOptions &opts) {
    Location dir = client.location(remote_dir);
    return remote_records(client, {{dir, client.list(remote_dir, opts.recursive)}}, opts);
}

GenerateResult generate_remote_selection(Client &client, const std::vector<std::string> &paths,
                                         const GenerateOptions &opts) {
    // Classify the selection; directories are listed (recursively if
    // opts.recursive), files are described on their own, without listing or
    // reading their siblings.
    std::map<std::string, Entry> dirs, files;   // by absolute path: sorted, deduplicated
    std::map<std::string, Location> where;
    for (const auto &p : paths) {
        Location loc = client.location(p);
        Entry e = client.stat(p);
        if (!e.is_dir() && e.checksums.find("adler32") == e.checksums.end()) e = client.stat(p, true);
        e.path = loc.path;
        where[loc.path] = loc;
        (e.is_dir() ? dirs : files)[loc.path] = e;
    }
    // A directory or file already covered by a selected directory is dropped.
    auto covered = [&](const std::string &path) {
        for (const auto &[d, de] : dirs) {
            if (d == path) continue;
            if (opts.recursive ? under(path, d) : (under(path, d) && path.find('/', d.size() + 1) == std::string::npos))
                return true;
        }
        return false;
    };
    std::vector<RemoteBatch> batches;
    for (const auto &[d, de] : dirs) {
        if (opts.recursive && covered(d)) continue;
        batches.push_back({where[d], client.list(where[d].url(), opts.recursive)});
    }
    // Selected files are named from their full namespace path, so nsubdirs
    // takes the directories above them (r1/x.root, r2/x.root) as it does for
    // files found in a listed directory; with nsubdirs 0 the name is the file
    // name.  Naming them relative to their own directory left nothing for
    // nsubdirs to keep, and same-named files could not be told apart.
    // One batch per endpoint: sha256 is read from the batch base's server.
    std::map<std::string, RemoteBatch> singles;
    for (const auto &[f, fe] : files) {
        if (covered(f)) continue;
        Location root = where[f];
        root.path = "/";
        auto &b = singles[root.url()];
        b.base = root;
        b.listed = false;
        b.entries.push_back(fe);
    }
    for (auto &[_, b] : singles) batches.push_back(std::move(b));
    return remote_records(client, batches, opts);
}

std::string dataset_metadata(const Config &config, const std::string &dataset, const std::string &description,
                             const std::string &remote_dir) {
    json::bj::object m;
    m["AmSC.common.type"] = "scientificWork";
    m["AmSC.common.description"] = description.empty() ? "The " + dataset + " dataset" : description;
    m["AmSC.common.location"] = strip_slash(config.webdav_url) + percent_encode_path(normalize_path(remote_dir));
    m["AmSC.common.display_name"] = dataset;
    return json::serialize(m);
}

std::vector<Problem> validate(const std::string &namespace_name, const std::string &files_json,
                              const std::string &dataset_metadata_json) {
    std::vector<Problem> out;
    if (util::lower(namespace_name).find("test") != std::string::npos)
        out.push_back({"namespace", "namespace '" + namespace_name +
                                        "' contains \"test\": its metadata will not be migrated to the AmSC catalog",
                       false});
    auto check_meta = [&](const std::string &item, const json::bj::object &m, const char *type) {
        for (const auto &kv : m) {
            std::string k(kv.key().data(), kv.key().size());
            if (k.find('.') == std::string::npos)
                out.push_back({item, "metadata key '" + k + "' must have the form category.name"});
        }
        for (const char *req : {"AmSC.common.type", "AmSC.common.description", "AmSC.common.location"}) {
            if (json::get_string(m, req).empty()) out.push_back({item, std::string("missing required field ") + req});
        }
        std::string t = json::get_string(m, "AmSC.common.type");
        if (!t.empty() && t != type)
            out.push_back({item, "AmSC.common.type is '" + t + "', expected '" + type + "'"});
    };
    if (!files_json.empty()) {
        json::bj::value v = json::parse(files_json, "files");
        if (!v.is_array()) {
            out.push_back({"files", "expected a JSON array"});
            return out;
        }
        int i = 0;
        for (const auto &f : v.as_array()) {
            ++i;
            if (!f.is_object()) {
                out.push_back({"file #" + std::to_string(i), "not a JSON object"});
                continue;
            }
            const auto &o = f.as_object();
            std::string name = json::get_string(o, "name");
            std::string item = name.empty() ? "file #" + std::to_string(i) : name;
            if (name.empty()) out.push_back({item, "missing name"});
            else if (!name_ok(name)) out.push_back({item, "name has characters outside a-z A-Z 0-9 - . _ /"});
            auto sz = o.find("size");
            if (sz == o.end() || !(sz->value().is_int64() || sz->value().is_uint64()) ||
                (sz->value().is_int64() && sz->value().as_int64() < 0))
                out.push_back({item, "size missing or not a non-negative integer"});
            auto m = o.find("metadata");
            if (m == o.end() || !m->value().is_object())
                out.push_back({item, "metadata missing"});
            else
                check_meta(item, m->value().as_object(), "artifact");
        }
    }
    if (!dataset_metadata_json.empty()) {
        json::bj::value d = json::parse(dataset_metadata_json, "dataset metadata");
        if (!d.is_object()) out.push_back({"dataset", "dataset metadata must be a JSON object"});
        else check_meta("dataset", d.as_object(), "scientificWork");
    }
    return out;
}

}  // namespace fdp::amsc
