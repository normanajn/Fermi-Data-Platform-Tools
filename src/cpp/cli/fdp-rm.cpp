// fdp-rm - remove files and directories on the Fermi Data Platform.
#include "common_cli.hpp"

#include <iostream>

using namespace fdp;
using namespace fdp::cli;

int main(int argc, char **argv) {
    return run("fdp-rm", [&]() {
        Common c;
        bool recursive = false, force = false, dry = false;
        std::vector<std::string> paths;
        auto visible = common_options(c, false);
        po::options_description opts_desc("Options");
        for (const auto &opt : visible.options()) {
            if (opt->long_name() == "role") {
                opts_desc.add_options()("role", po::value(&c.role)->value_name("ROLE"),
                                        "vault role (default: the project's write role)");
                continue;
            }
            opts_desc.add(opt);
        }
        opts_desc.add_options()
            ("force,f", po::bool_switch(&force), "do not ask for confirmation")
            ("dry-run,n", po::bool_switch(&dry), "show what would be removed");
        po::options_description hidden;
        hidden.add_options()("path", po::value(&paths));
        add_recursive_option(opts_desc, recursive, "remove directories and their contents");
        po::positional_options_description pos;
        pos.add("path", -1);
        po::variables_map vm;
        if (!parse(argc, argv, "fdp-rm", "[options] PATH...",
                   "Remove files (and with -R, directories) on the Fermi Data Platform.\n"
                   "Relative paths are taken under the fdp-cd directory (fdp-pwd).\n"
                   "Asks for confirmation unless -f is given.  The answer is read from stdin;\n"
                   "no answer (end of input, e.g. from a script) cancels with exit status 10.",
                   opts_desc, pos, hidden, vm))
            return 0;
        if (paths.empty()) throw po::error("no PATH given");
        auto client = make_client(c);
        TransferResult total;
        for (const auto &p : paths) {
            if (!force && !dry) {
                // Plan first so the user sees how much will go.
                auto plan = client->remove(p, recursive, true);
                std::cerr << "Remove " << plan.items.size() << " item(s) under " << client->location(p).path
                          << "? [y/N] ";
                std::string answer;
                if (!std::getline(std::cin, answer)) {
                    // No answer is not "no": a script would otherwise see
                    // success although nothing was removed.
                    std::cerr << "\n";
                    throw Error(ErrorCode::Cancelled, "no answer on stdin; nothing removed (use -f to remove without asking)");
                }
                if (answer != "y" && answer != "Y" && answer != "yes") {
                    std::cerr << "skipped " << p << "\n";
                    continue;
                }
            }
            auto r = client->remove(p, recursive, dry);
            total.items.insert(total.items.end(), r.items.begin(), r.items.end());
        }
        return report(total, c, "rm");
    });
}
