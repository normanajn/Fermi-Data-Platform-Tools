// fdp-cd - set the remote working directory used by the fdp-* tools.
#include "common_cli.hpp"

#include <boost/json.hpp>

#include <cstdlib>
#include <iostream>

using namespace fdp;
using namespace fdp::cli;

int main(int argc, char **argv) {
    return run("fdp-cd", [&]() {
        Common c;
        bool no_check = false;
        std::vector<std::string> args;
        auto visible = common_options(c, false);
        visible.add_options()("no-check", po::bool_switch(&no_check),
                              "do not check on the server that DIR exists and is a directory");
        po::options_description hidden;
        hidden.add_options()("dir", po::value(&args));
        po::positional_options_description pos;
        pos.add("dir", -1);
        po::variables_map vm;
        if (!parse(argc, argv, "fdp-cd", "[options] [DIR|-]",
                   "Change the remote working directory of the fdp-* tools.  Relative paths\n"
                   "given to fdp-ls, fdp-get, fdp-put, fdp-rm, fdp-mkdir, fdp-stat, fdp-tpc,\n"
                   "fdp-meta and fdp-token are taken relative to it.  DIR is resolved against\n"
                   "the current one; without DIR the directory is reset to /amsc (storage.\n"
                   "base_path); '-' returns to the previous directory.  The directory is kept\n"
                   "in ~/.config/fdp/cwd (cwd.$FDP_SESSION when FDP_SESSION is set).",
                   visible, pos, hidden, vm))
            return 0;
        if (args.size() > 1) throw po::error("too many arguments");
        if (!c.cwd.empty()) throw po::error("--cwd cannot be used with fdp-cd");
        auto client = make_client(c);
        const Config &cfg = client->config();
        std::string old = client->location(".").path;
        CwdState st = load_cwd_state();

        std::string target;
        bool dash = !args.empty() && args[0] == "-";
        if (args.empty()) {
            target = cfg.base_path;
        } else if (dash) {
            if (st.previous.empty()) throw Error(ErrorCode::Usage, "no previous directory");
            target = st.previous;
        } else {
            target = args[0];
        }
        Location loc = client->location(target);
        // Only the namespace path is kept; protocol and server come from the
        // configuration, so a URL must point at the configured endpoint.
        std::string endpoint = loc.protocol == Protocol::XRootD ? cfg.xrootd_url : cfg.webdav_url;
        if (Location::looks_remote(target) && loc.server != client->location(endpoint + "/").server)
            throw Error(ErrorCode::Usage, target + ": not on the configured endpoint " + endpoint);
        // The namespace root itself is not readable with a project token.
        if (!no_check && loc.path != cfg.base_path) {
            Entry e = client->stat(loc.path);
            if (!e.is_dir()) throw Error(ErrorCode::Usage, loc.path + ": not a directory");
        }
        save_cwd_state({loc.path, old});
        if (c.json)
            std::cout << boost::json::serialize(boost::json::object{{"cwd", loc.path}, {"previous", old}}) << "\n";
        else if (dash || c.verbose)
            std::cout << loc.path << "\n";
        const char *env_cwd = std::getenv("FDP_STORAGE_CWD");
        if (env_cwd && *env_cwd && !c.quiet)
            std::cerr << "fdp-cd: note: FDP_STORAGE_CWD=" << env_cwd << " is set and overrides " << cwd_state_file()
                      << "\n";
        return 0;
    });
}
