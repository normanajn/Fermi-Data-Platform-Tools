// fdp-pwd - print the remote working directory used by the fdp-* tools.
#include "common_cli.hpp"

#include <boost/json.hpp>

#include <cstdlib>
#include <iostream>

using namespace fdp;
using namespace fdp::cli;

int main(int argc, char **argv) {
    return run("fdp-pwd", [&]() {
        Common c;
        bool url = false;
        auto visible = common_options(c, false);
        visible.add_options()("url,u", po::bool_switch(&url), "print the full URL instead of the namespace path");
        po::options_description hidden;
        po::positional_options_description pos;
        po::variables_map vm;
        if (!parse(argc, argv, "fdp-pwd", "[options]",
                   "Print the remote working directory of the fdp-* tools (set with fdp-cd),\n"
                   "against which relative paths are resolved.",
                   visible, pos, hidden, vm))
            return 0;
        Config cfg = make_config(c);
        Location loc = Location::parse(".", cfg);
        // Where the value came from, highest precedence first.
        std::string source;
        bool set_cwd = false;
        for (const auto &kv : c.sets) set_cwd = set_cwd || kv.rfind("storage.cwd=", 0) == 0;
        const char *env_cwd = std::getenv("FDP_STORAGE_CWD");
        if (!c.cwd.empty() || set_cwd)
            source = "command line";
        else if (env_cwd && *env_cwd)
            source = "environment (FDP_STORAGE_CWD)";
        else if (!load_cwd_state().cwd.empty())
            source = cwd_state_file();
        else if (!cfg.cwd.empty())
            source = "configuration (storage.cwd)";
        else
            source = "default (storage.base_path)";
        if (c.json) {
            std::cout << boost::json::serialize(
                             boost::json::object{{"cwd", loc.path}, {"url", loc.url()}, {"source", source}})
                      << "\n";
            return 0;
        }
        std::cout << (url ? loc.url() : loc.path) << "\n";
        if (c.verbose) std::cerr << "source: " << source << "\n";
        return 0;
    });
}
