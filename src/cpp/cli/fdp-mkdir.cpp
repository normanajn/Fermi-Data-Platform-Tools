// fdp-mkdir - create directories on the Fermi Data Platform.
#include "common_cli.hpp"

#include <iostream>

using namespace fdp;
using namespace fdp::cli;

int main(int argc, char **argv) {
    return run("fdp-mkdir", [&]() {
        Common c;
        bool parents = false;
        std::vector<std::string> paths;
        auto visible = common_options(c, false);
        visible.add_options()("parents,p", po::bool_switch(&parents), "create missing parents; no error if it exists");
        po::options_description hidden;
        hidden.add_options()("path", po::value(&paths));
        po::positional_options_description pos;
        pos.add("path", -1);
        po::variables_map vm;
        if (!parse(argc, argv, "fdp-mkdir", "[options] PATH...",
                   "Create directories on the Fermi Data Platform (uses the project's write role).\n"
                   "Relative paths are taken under the fdp-cd directory (fdp-pwd).",
                   visible, pos, hidden, vm))
            return 0;
        if (paths.empty()) throw po::error("no PATH given");
        auto client = make_client(c);
        int rc = 0;
        for (const auto &p : paths) {
            try {
                client->mkdir(p, parents);
                if (c.verbose) std::cout << "created " << client->location(p).path << "\n";
            } catch (const Error &e) {
                std::cerr << "fdp-mkdir: " << e.what() << "\n";
                rc = static_cast<int>(e.code());
            }
        }
        return rc;
    });
}
