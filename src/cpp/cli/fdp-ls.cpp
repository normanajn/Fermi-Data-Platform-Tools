// fdp-ls - list Fermi Data Platform directories.
#include "common_cli.hpp"

#include <iostream>

using namespace fdp;
using namespace fdp::cli;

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
        po::options_description hidden;
        hidden.add_options()("path", po::value(&paths));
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
