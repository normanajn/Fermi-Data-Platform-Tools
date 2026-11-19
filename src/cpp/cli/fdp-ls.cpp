// fdp-ls - list Fermi Data Platform directories.
#include "common_cli.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>

#if !defined(_WIN32)
#  include <sys/stat.h>
#  include <unistd.h>
#endif

using namespace fdp;
using namespace fdp::cli;

namespace {

namespace fs = std::filesystem;

// Per-user cache directory for completion listings; empty if it cannot be
// used safely (exists but is not a private directory owned by the user).
std::string completion_cache_dir() {
    const char *rt = std::getenv("XDG_RUNTIME_DIR");
    std::error_code ec;
    fs::path base = rt && *rt ? fs::path(rt) : fs::temp_directory_path(ec);
    if (ec) return "";
#if defined(_WIN32)
    fs::path dir = base / "fdp-complete";
    fs::create_directories(dir, ec);
    return ec ? "" : dir.string();
#else
    fs::path dir = base / ("fdp-complete-u" + std::to_string(getuid()));
    ::mkdir(dir.c_str(), 0700);
    struct stat st {};
    if (::lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != getuid() || (st.st_mode & 077))
        return "";
    return dir.string();
#endif
}

// Hidden --complete PREFIX for the shell completion scripts: print the
// remote entries that complete PREFIX, directories with a trailing '/'.
// Never runs htgettoken (cached tokens or anonymous access only), gives up
// after a few seconds and caches each listing for $FDP_COMPLETE_TTL seconds
// (default 30, 0 disables).  Errors print nothing.
int complete_remote(const Common &c, const std::string &prefix) {
    Config cfg = make_config(c);
    cfg.connect_timeout = 2;
    cfg.timeout = 4;
    cfg.retries = 0;
    Client client(cfg);
    client.tokens().set_login_mode(false, false, false);
    auto slash = prefix.find_last_of('/');
    std::string dir_text = slash == std::string::npos ? "" : prefix.substr(0, slash + 1);
    std::string stem = prefix.substr(dir_text.size());
    if (dir_text.size() >= 2 && dir_text.compare(dir_text.size() - 2, 2, "//") == 0 &&
        dir_text.find("://") == dir_text.size() - 3)
        return 0;   // "https://" with no host yet
    Location loc = client.location(dir_text.empty() ? "." : dir_text);

    long ttl = 30;
    if (const char *t = std::getenv("FDP_COMPLETE_TTL")) ttl = std::atol(t);
    std::string cache_dir = ttl > 0 ? completion_cache_dir() : "";
    std::string cache_file;
    auto now = static_cast<long long>(
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    std::vector<std::pair<std::string, bool>> entries;   // name, is_dir
    bool cached = false;
    if (!cache_dir.empty()) {
        char key[32];
        std::snprintf(key, sizeof key, "%016zx", std::hash<std::string>{}(loc.url()));
        cache_file = cache_dir + "/" + key;
        std::ifstream in(cache_file);
        long long stamp = 0;
        std::string url, line;
        if (in >> stamp && std::getline(in >> std::ws, url) && url == loc.url() && now - stamp < ttl) {
            while (std::getline(in, line))
                if (line.size() > 2) entries.emplace_back(line.substr(2), line[0] == 'd');
            cached = true;
        }
    }
    if (!cached) {
        for (const auto &e : client.list(loc.url()))
            if (e.name.find('\n') == std::string::npos) entries.emplace_back(e.name, e.is_dir());
        if (!cache_file.empty()) {
            std::ofstream out(cache_file + ".tmp", std::ios::trunc);
            out << now << "\n" << loc.url() << "\n";
            for (const auto &[name, dir] : entries) out << (dir ? "d " : "f ") << name << "\n";
            out.close();
            std::error_code ec;
            if (out) fs::rename(cache_file + ".tmp", cache_file, ec);
        }
    }
    for (const auto &[name, dir] : entries) {
        if (name.compare(0, stem.size(), stem) != 0) continue;
        if (!name.empty() && name[0] == '.' && (stem.empty() || stem[0] != '.')) continue;
        std::cout << dir_text << name << (dir ? "/" : "") << "\n";
    }
    return 0;
}

// Hidden --complete-roles: role names from the roles map and from token
// files on disk, bare and as ISSUER:ROLE.
int complete_roles(const Common &c) {
    Client client(make_config(c));
    std::set<std::string> roles;
    for (const auto &[project, rs0] : client.config().roles) {
        RoleSet rs = client.config().roles_for(project);
        for (const auto &r : {rs.read, rs.write}) {
            roles.insert(r);
            roles.insert(rs.issuer + ":" + r);
        }
    }
    for (const auto &t : client.tokens().discover())
        if (!t.role.empty()) {
            roles.insert(t.role);
            roles.insert(t.ref());
        }
    for (const auto &r : roles)
        if (!r.empty()) std::cout << r << "\n";
    return 0;
}

}  // namespace

int main(int argc, char **argv) {
    return run("fdp-ls", [&]() {
        Common c;
        bool longfmt = false, recursive = false, human = false, dir_only = false;
        std::vector<std::string> paths;
        auto visible = common_options(c, false);
        visible.add_options()
            ("long,l", po::bool_switch(&longfmt), "long format: type, size, modification time")
            ("recursive,R", po::bool_switch(&recursive), "list subdirectories recursively")
            ("human-readable,H", po::bool_switch(&human), "sizes as 1.2G etc. (with -l)")
            ("directory,d", po::bool_switch(&dir_only), "list the directory entry itself, not its contents");
        std::string complete_prefix;
        bool complete_prefix_given = false, complete_roles_flag = false, complete_keys_flag = false;
        po::options_description hidden;
        hidden.add_options()("path", po::value(&paths))
            ("complete", po::value(&complete_prefix)->implicit_value("")->notifier([&](const std::string &) {
                 complete_prefix_given = true;
             }), "shell completion: remote entries completing PREFIX")
            ("complete-roles", po::bool_switch(&complete_roles_flag), "shell completion: role names")
            ("complete-keys", po::bool_switch(&complete_keys_flag), "shell completion: --set keys");
        po::positional_options_description pos;
        pos.add("path", -1);
        po::variables_map vm;
        if (!parse(argc, argv, "fdp-ls", "[options] [PATH|URL]...",
                   "List files on the Fermi Data Platform.  PATH is an absolute namespace path\n"
                   "(/amsc/public/dune), a path relative to the fdp-cd directory (public/dune\n"
                   "while that is /amsc), or a https://, davs:// or root:// URL.  Default: the\n"
                   "fdp-cd directory (fdp-pwd).",
                   visible, pos, hidden, vm))
            return 0;
        if (complete_roles_flag) return complete_roles(c);
        if (complete_keys_flag) {
            for (const auto &k : Config::keys()) std::cout << k << "\n";
            return 0;
        }
        if (complete_prefix_given) {
            try {
                return complete_remote(c, complete_prefix);
            } catch (const std::exception &) {
                return 0;
            }
        }
        auto client = make_client(c);
        if (paths.empty()) paths.push_back(".");

        std::vector<Entry> all;
        int rc = 0;
        for (size_t i = 0; i < paths.size(); ++i) {
            std::vector<Entry> entries;
            try {
                if (dir_only) {
                    entries.push_back(client->stat(paths[i]));
                } else {
                    entries = client->list(paths[i], recursive);
                }
            } catch (const Error &e) {
                std::cerr << "fdp-ls: " << e.what() << "\n";
                rc = static_cast<int>(e.code());
                continue;
            }
            if (c.json) {
                all.insert(all.end(), entries.begin(), entries.end());
                continue;
            }
            if (paths.size() > 1) std::cout << (i ? "\n" : "") << client->location(paths[i]).path << ":\n";
            std::string prefix = client->location(paths[i]).path;
            for (auto e : entries) {
                if (recursive && !dir_only) {
                    // Show paths relative to the listed directory.
                    std::string rel = e.path.substr(std::min(e.path.size(), prefix.size()));
                    while (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
                    e.name = rel;
                }
                if (longfmt)
                    std::cout << format_entry_long(e, human) << "\n";
                else
                    std::cout << e.name << (e.is_dir() ? "/" : "") << "\n";
            }
        }
        if (c.json) std::cout << entries_to_json(all) << "\n";
        return rc;
    });
}
