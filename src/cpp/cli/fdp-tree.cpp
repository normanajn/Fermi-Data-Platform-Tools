// fdp-tree - show a Fermi Data Platform directory as a tree.
#include "common_cli.hpp"

#include <fdp/format.hpp>

#include <boost/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <map>

#if defined(_WIN32)
#  include <io.h>
#  include <windows.h>
#else
#  include <unistd.h>
#endif

using namespace fdp;
using namespace fdp::cli;

namespace {

namespace bj = boost::json;

struct Options {
    int level = -1;
    bool dirs_only = false, all = false, size = false, human = false, date = false, du = false;
    bool full_path = false, dirs_first = false, no_report = false, ascii = false;
};

struct Glyphs {
    const char *tee, *last, *pipe, *blank;
};
const Glyphs kUtf8{"\xe2\x94\x9c\xe2\x94\x80\xe2\x94\x80 ", "\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80 ",
                   "\xe2\x94\x82   ", "    "};
const Glyphs kAscii{"|-- ", "`-- ", "|   ", "    "};

// UTF-8 line drawing unless the locale (POSIX) or the console code page
// (Windows) says the terminal cannot show it.  Pipes always get UTF-8 on
// POSIX; on Windows a redirected stdout gets UTF-8 as well.
bool utf8_output() {
#if defined(_WIN32)
    if (!_isatty(_fileno(stdout))) return true;
    return GetConsoleOutputCP() == CP_UTF8;
#else
    for (const char *var : {"LC_ALL", "LC_CTYPE", "LANG"}) {
        const char *v = std::getenv(var);
        if (!v || !*v) continue;
        std::string s(v);
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return std::tolower(ch); });
        return s.find("utf-8") != std::string::npos || s.find("utf8") != std::string::npos;
    }
    return false;
#endif
}

std::string strip_slash(std::string p) {
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    return p;
}

std::string parent_of(const std::string &p) {
    auto pos = p.find_last_of('/');
    if (pos == std::string::npos) return "";
    return pos == 0 ? "/" : p.substr(0, pos);
}

struct Tree {
    std::string root;
    std::map<std::string, std::vector<Entry>> kids;   // directory path -> visible children (sorted)
    std::map<std::string, std::string> errors;
    std::map<std::string, std::int64_t> du;           // directory path -> bytes below it
    std::map<std::string, bool> partial;              // du is a lower bound (unlisted or unreadable dir below)
    long dirs = 0, files = 0;
    std::int64_t bytes = 0;
};

// A directory at the --level limit was not listed: its contents (and size)
// are unknown.
bool listed(const Tree &t, const std::string &dir, const Options &o) {
    if (o.level < 0 || dir == t.root) return true;
    size_t start = t.root == "/" ? 0 : t.root.size();
    long depth = std::count(dir.begin() + static_cast<long>(start), dir.end(), '/');
    return depth < o.level;
}

Tree build(Client &client, const std::string &arg, const Options &o) {
    Tree t;
    t.root = strip_slash(client.location(arg).path);
    auto entries = client.walk(arg, o.level, &t.errors);
    std::map<std::string, bool> hidden;   // directories excluded by -a, with everything below them
    for (auto &e : entries) {
        std::string path = strip_slash(e.path);
        std::string parent = parent_of(path);
        if (hidden.count(parent)) {
            if (e.is_dir()) hidden[path] = true;
            continue;
        }
        if (!o.all && !e.name.empty() && e.name[0] == '.') {
            if (e.is_dir()) hidden[path] = true;
            continue;
        }
        if (e.is_dir()) {
            ++t.dirs;
        } else {
            ++t.files;
            if (e.size > 0) {
                t.bytes += e.size;
                for (std::string p = parent; !p.empty() && p.size() >= t.root.size(); p = parent_of(p)) {
                    t.du[p] += e.size;
                    if (p == t.root || p == "/") break;
                }
            }
            if (o.dirs_only) continue;
        }
        if (e.is_dir() && (!listed(t, path, o) || t.errors.count(path)))
            for (std::string p = parent; !p.empty() && p.size() >= t.root.size(); p = parent_of(p)) {
                t.partial[p] = true;
                if (p == t.root || p == "/") break;
            }
        e.path = path;
        t.kids[parent].push_back(std::move(e));
    }
    for (auto &[dir, v] : t.kids)
        std::stable_sort(v.begin(), v.end(), [&](const Entry &a, const Entry &b) {
            if (o.dirs_first && a.is_dir() != b.is_dir()) return a.is_dir();
            return a.name < b.name;
        });
    return t;
}

std::string info(const Entry &e, const Tree &t, const Options &o) {
    if (!o.size && !o.date) return "";
    std::string s = "[";
    if (o.size) {
        std::int64_t n = e.size;
        if (e.is_dir()) {
            auto it = t.du.find(e.path);
            n = o.du && listed(t, e.path, o) ? (it == t.du.end() ? 0 : it->second) : -1;
        }
        std::string txt = n < 0 ? "-" : (o.human ? human_size(n) : std::to_string(n));
        if (n >= 0 && e.is_dir() && t.partial.count(e.path)) txt += "+";
        char buf[32];
        std::snprintf(buf, sizeof buf, o.human ? "%7s" : "%13s", txt.c_str());
        s += buf;
    }
    if (o.date) {
        if (o.size) s += " ";
        s += e.mtime ? format_time_local(e.mtime) : std::string(16, ' ');
    }
    return s + "]  ";
}

void print_dir(const Tree &t, const std::string &dir, const std::string &indent, const Options &o, const Glyphs &g) {
    auto it = t.kids.find(dir);
    if (it == t.kids.end()) return;
    const auto &v = it->second;
    for (size_t i = 0; i < v.size(); ++i) {
        const Entry &e = v[i];
        bool last = i + 1 == v.size();
        std::cout << indent << (last ? g.last : g.tee) << info(e, t, o) << (o.full_path ? e.path : e.name);
        if (e.is_dir()) {
            std::cout << "/";
            auto err = t.errors.find(e.path);
            if (err != t.errors.end()) std::cout << "  [error opening dir: " << err->second << "]";
        }
        std::cout << "\n";
        if (e.is_dir()) print_dir(t, e.path, indent + (last ? g.blank : g.pipe), o, g);
    }
}

bj::object to_json(const Tree &t, const std::string &dir, const Entry *self, const Options &o) {
    bj::object n;
    n["name"] = self ? self->name : dir;
    n["path"] = dir;
    n["type"] = "directory";
    if (self && self->mtime) n["mtime"] = self->mtime;
    bool complete = listed(t, dir, o);
    if (!complete) n["listed"] = false;
    if (o.du && complete) {
        auto it = t.du.find(dir);
        n["du"] = it == t.du.end() ? 0 : it->second;
        if (t.partial.count(dir)) n["du_partial"] = true;
    }
    auto err = t.errors.find(dir);
    if (err != t.errors.end()) n["error"] = err->second;
    bj::array contents;
    auto it = t.kids.find(dir);
    if (it != t.kids.end())
        for (const auto &e : it->second) {
            if (e.is_dir()) {
                contents.push_back(to_json(t, e.path, &e, o));
            } else {
                bj::object f;
                f["name"] = e.name;
                f["path"] = e.path;
                f["type"] = "file";
                f["size"] = e.size;
                if (e.mtime) f["mtime"] = e.mtime;
                contents.push_back(std::move(f));
            }
        }
    n["contents"] = std::move(contents);
    return n;
}

std::string report_line(long dirs, long files, std::int64_t bytes, size_t unreadable, const Options &o) {
    std::string s = std::to_string(dirs) + (dirs == 1 ? " directory" : " directories");
    if (!o.dirs_only) s += ", " + std::to_string(files) + (files == 1 ? " file" : " files");
    if (o.size) s += ", " + (o.human ? human_size(bytes) : std::to_string(bytes) + " bytes");
    if (unreadable) s += ", " + std::to_string(unreadable) + " unreadable";
    return s;
}

}  // namespace

int main(int argc, char **argv) {
    return run("fdp-tree", [&]() {
        Common c;
        Options o;
        std::string charset = "auto";
        std::vector<std::string> paths;
        auto visible = common_options(c, false);
        visible.add_options()
            ("level,L", po::value(&o.level)->value_name("N"), "descend at most N levels (default: all)")
            ("dirs-only,d", po::bool_switch(&o.dirs_only), "show directories only")
            ("all,a", po::bool_switch(&o.all), "include names starting with '.'")
            ("size,s", po::bool_switch(&o.size), "show file sizes in bytes")
            ("human-readable,H", po::bool_switch(&o.human), "show sizes as 1.2G etc. (implies -s)")
            ("du", po::bool_switch(&o.du), "show directory sizes: sum of the files listed below them (implies -s)")
            ("date,D", po::bool_switch(&o.date), "show modification times")
            ("full-path,f", po::bool_switch(&o.full_path), "print the full namespace path of each entry")
            ("dirsfirst", po::bool_switch(&o.dirs_first), "list directories before files")
            ("noreport", po::bool_switch(&o.no_report), "omit the directory/file count at the end")
            ("charset", po::value(&charset)->value_name("utf8|ascii|auto"),
             "line-drawing characters (default auto: UTF-8 when the terminal supports it)");
        po::options_description hidden;
        hidden.add_options()("path", po::value(&paths));
        po::positional_options_description pos;
        pos.add("path", -1);
        po::variables_map vm;
        if (!parse(argc, argv, "fdp-tree", "[options] [PATH|URL]...",
                   "Show the contents of a Fermi Data Platform directory as a tree.  PATH is\n"
                   "an absolute namespace path (/amsc/public/dune), a path relative to the fdp-cd\n"
                   "directory, or a https://, davs:// or root:// URL.  Default: the fdp-cd\n"
                   "directory (fdp-pwd).  The directories of each level are listed in parallel\n"
                   "(transfer.parallel threads).",
                   visible, pos, hidden, vm))
            return 0;
        if (vm.count("level") && o.level < 1) throw po::error("--level must be at least 1");
        if (charset == "ascii") o.ascii = true;
        else if (charset == "utf8" || charset == "utf-8") o.ascii = false;
        else if (charset == "auto") o.ascii = !utf8_output();
        else throw po::error("--charset must be utf8, ascii or auto");
        if (o.human || o.du) o.size = true;
        const Glyphs &g = o.ascii ? kAscii : kUtf8;

        auto client = make_client(c);
        if (paths.empty()) paths.push_back(".");
        int rc = 0;
        bj::array json_out;
        long dirs = 0, files = 0;
        std::int64_t bytes = 0;
        size_t unreadable = 0, shown = 0;
        for (const auto &p : paths) {
            Tree t;
            try {
                t = build(*client, p, o);
            } catch (const Error &e) {
                std::cerr << "fdp-tree: " << p << ": " << e.what() << "\n";
                rc = static_cast<int>(e.code());
                continue;
            }
            if (!t.errors.empty() && rc == 0) rc = static_cast<int>(ErrorCode::Partial);
            dirs += t.dirs;
            files += t.files;
            bytes += t.bytes;
            unreadable += t.errors.size();
            ++shown;
            if (c.json) {
                bj::object node = to_json(t, t.root, nullptr, o);
                node["report"] = bj::object{{"directories", t.dirs}, {"files", t.files}, {"bytes", t.bytes}};
                json_out.push_back(std::move(node));
                continue;
            }
            std::cout << t.root << (t.root == "/" ? "\n" : "/\n");
            print_dir(t, t.root, "", o, g);
        }
        if (c.json) {
            std::cout << bj::serialize(paths.size() == 1 && json_out.size() == 1 ? bj::value(json_out[0])
                                                                                 : bj::value(json_out))
                      << "\n";
        } else if (!o.no_report && shown) {
            std::cout << "\n" << report_line(dirs, files, bytes, unreadable, o) << "\n";
        }
        return rc;
    });
}
