// fdp-diag - check FDP endpoints, htgettoken and tokens.
#include "common_cli.hpp"

#include <fdp/diag.hpp>

#include <cstdio>
#include <iostream>

using namespace fdp;
using namespace fdp::cli;

int main(int argc, char **argv) {
    return run("fdp-diag", [&]() {
        Common c;
        std::string path;
        bool show_config = false;
        auto visible = common_options(c, false);
        visible.add_options()("show-config", po::bool_switch(&show_config), "print the effective configuration as YAML");
        po::options_description hidden;
        hidden.add_options()("path", po::value(&path));
        po::positional_options_description pos;
        pos.add("path", 1);
        po::variables_map vm;
        if (!parse(argc, argv, "fdp-diag", "[options] [PATH]",
                   "Check configuration, htgettoken, the WebDAV/XRootD doors, MetaCat, the AmSC\n"
                   "data API, clock skew and cached tokens.  With PATH, also report which role\n"
                   "reading and writing PATH needs and whether the cached token covers it.",
                   visible, pos, hidden, vm))
            return 0;
        auto client = make_client(c);
        if (show_config) {
            std::cout << client->config().to_yaml();
            return 0;
        }
        auto checks = run_diagnostics(*client, path);
        int rc = 0;
        if (c.json) {
            std::cout << checks_to_json(checks) << "\n";
        } else {
            for (const auto &ch : checks) {
                std::printf("%-5s %-16s %6.2fs  %s\n", check_status_name(ch.status), ch.name.c_str(), ch.seconds,
                            ch.detail.c_str());
            }
        }
        for (const auto &ch : checks)
            if (ch.status == CheckStatus::Fail) rc = 1;
        return rc;
    });
}
