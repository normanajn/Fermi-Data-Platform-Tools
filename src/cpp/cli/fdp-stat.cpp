// fdp-stat - show details of files on the Fermi Data Platform.
#include "common_cli.hpp"

#include <iostream>

using namespace fdp;
using namespace fdp::cli;

int main(int argc, char **argv) {
    return run("fdp-stat", [&]() {
        Common c;
        bool checksum = false;
        std::vector<std::string> paths;
        auto visible = common_options(c, false);
        visible.add_options()("checksum,c", po::bool_switch(&checksum), "also query the checksum (XRootD; WebDAV always reports it)");
        po::options_description hidden;
        hidden.add_options()("path", po::value(&paths));
        po::positional_options_description pos;
        pos.add("path", -1);
        po::variables_map vm;
        if (!parse(argc, argv, "fdp-stat", "[options] PATH...",
                   "Show type, size, modification time, checksums and URLs of remote files.\n"
                   "Relative paths are taken under the fdp-cd directory (fdp-pwd).",
                   visible, pos, hidden, vm))
            return 0;
        if (paths.empty()) throw po::error("no PATH given");
        auto client = make_client(c);
        int rc = 0;
        std::vector<Entry> all;
        for (const auto &p : paths) {
            try {
                Entry e = client->stat(p, checksum);
                if (c.json) {
                    all.push_back(e);
                    continue;
                }
                Location loc = client->location(p);
                std::cout << "path:     " << e.path << "\n"
                          << "type:     " << (e.is_dir() ? "directory" : "file") << "\n";
                if (!e.is_dir()) std::cout << "size:     " << e.size << " (" << human_size(e.size) << ")\n";
                if (e.mtime) std::cout << "modified: " << format_time_utc(e.mtime) << "\n";
                for (const auto &[algo, v] : e.checksums) std::cout << algo << ":" << std::string(9 - std::min<size_t>(8, algo.size()), ' ') << v << "\n";
                std::cout << "url:      " << loc.url() << "\n";
                if (loc.protocol == Protocol::WebDAV) {
                    Location x = client->location(client->config().xrootd_url + "/" + e.path);
                    std::cout << "xrootd:   " << x.url() << "\n";
                }
                if (paths.size() > 1) std::cout << "\n";
            } catch (const Error &e) {
                std::cerr << "fdp-stat: " << e.what() << "\n";
                rc = static_cast<int>(e.code());
            }
        }
        if (c.json) std::cout << entries_to_json(all) << "\n";
        return rc;
    });
}
