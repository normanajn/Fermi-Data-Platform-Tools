// fdp-get - download files from the Fermi Data Platform.
#include "common_cli.hpp"

#include <iostream>

using namespace fdp;
using namespace fdp::cli;

int main(int argc, char **argv) {
    return run("fdp-get", [&]() {
        Common c;
        bool recursive = false, force = false, skip = false, resume = false, dry = false, progress = false;
        std::vector<std::string> args;
        auto visible = common_options(c, true);
        visible.add_options()
            ("force,f", po::bool_switch(&force), "overwrite existing local files")
            ("skip-existing", po::bool_switch(&skip), "leave existing local files alone")
            ("resume", po::bool_switch(&resume), "continue partial downloads (*.fdp-part)")
            ("dry-run,n", po::bool_switch(&dry), "show what would be downloaded")
            ("progress,P", po::bool_switch(&progress), "show progress even when stderr is not a terminal");
        po::options_description hidden;
        hidden.add_options()("arg", po::value(&args));
        po::positional_options_description pos;
        pos.add("arg", -1);
        po::variables_map vm;
        // Rebuild common options without the -r short alias for --role.
        po::options_description fixed("Options");
        for (const auto &opt : visible.options()) {
            if (opt->long_name() == "role") {
                fixed.add_options()("role", po::value(&c.role)->value_name("ROLE"),
                                    "vault role for every operation (default: from the roles map)");
                continue;
            }
            fixed.add(opt);
        }
        add_recursive_option(fixed, recursive, "download directories recursively");
        if (!parse(argc, argv, "fdp-get", "[options] SOURCE... [DEST]",
                   "Download files or (with -R) directories from the Fermi Data Platform to\n"
                   "the local path DEST (default with one SOURCE: the current local directory).\n"
                   "Relative SOURCE paths are taken under the fdp-cd directory (fdp-pwd).\n"
                   "Downloads go to DEST.fdp-part and are renamed after the adler32 checksum\n"
                   "reported by dCache has been verified.",
                   fixed, pos, hidden, vm))
            return 0;
        if (args.empty()) throw po::error("need at least one SOURCE");
        std::string dest = ".";
        if (args.size() > 1) {
            dest = args.back();
            args.pop_back();
        }
        auto client = make_client(c);
        ProgressPrinter printer(!c.quiet && !c.json && (progress || stderr_is_tty()));
        TransferOptions opts;
        opts.recursive = recursive;
        opts.replace = force;
        opts.skip_existing = skip;
        opts.resume = resume;
        opts.dry_run = dry;
        opts.verify_checksum = client->config().verify_checksum;
        opts.parallel = client->config().parallel;
        opts.progress = printer.callback();
        auto result = client->get(args, dest, opts);
        printer.finish();
        return report(result, c, "get");
    });
}
