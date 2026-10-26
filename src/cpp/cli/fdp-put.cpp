// fdp-put - upload files to the Fermi Data Platform.
#include "common_cli.hpp"

#include <iostream>

using namespace fdp;
using namespace fdp::cli;

int main(int argc, char **argv) {
    return run("fdp-put", [&]() {
        Common c;
        bool recursive = false, replace = false, skip = false, dry = false, progress = false, no_mkdir = false;
        std::vector<std::string> args;
        auto visible = common_options(c, true);
        po::options_description opts_desc("Options");
        for (const auto &opt : visible.options()) {
            if (opt->long_name() == "role") {
                opts_desc.add_options()("role", po::value(&c.role)->value_name("ROLE"),
                                        "vault role (default: the project's write role, e.g. dunewrite)");
                continue;
            }
            opts_desc.add(opt);
        }
        opts_desc.add_options()
            ("replace", po::bool_switch(&replace), "delete existing remote files before uploading")
            ("skip-existing", po::bool_switch(&skip), "leave existing remote files alone")
            ("no-mkdir", po::bool_switch(&no_mkdir), "do not create missing remote directories")
            ("dry-run,n", po::bool_switch(&dry), "show what would be uploaded")
            ("progress,P", po::bool_switch(&progress), "show progress even when stderr is not a terminal");
        po::options_description hidden;
        hidden.add_options()("arg", po::value(&args));
        add_recursive_option(opts_desc, recursive, "upload directories recursively");
        po::positional_options_description pos;
        pos.add("arg", -1);
        po::variables_map vm;
        if (!parse(argc, argv, "fdp-put", "[options] SOURCE... [DEST]",
                   "Upload local files or (with -R) directories to DEST on the Fermi Data\n"
                   "Platform.  A relative DEST is taken under the fdp-cd directory (fdp-pwd);\n"
                   "with one SOURCE, DEST defaults to that directory.\n"
                   "dCache does not overwrite files: an existing destination is an\n"
                   "error unless --replace or --skip-existing is given.  The adler32 checksum\n"
                   "is sent with the upload and compared with dCache's afterwards.",
                   opts_desc, pos, hidden, vm))
            return 0;
        if (args.empty()) throw po::error("need at least one SOURCE");
        if (replace && skip) throw po::error("--replace and --skip-existing are mutually exclusive");
        std::string dest = "./";   // the remote working directory, as a directory
        if (args.size() > 1) {
            dest = args.back();
            args.pop_back();
        }
        auto client = make_client(c);
        ProgressPrinter printer(!c.quiet && !c.json && (progress || stderr_is_tty()));
        TransferOptions opts;
        opts.recursive = recursive;
        opts.replace = replace;
        opts.skip_existing = skip;
        opts.make_parents = !no_mkdir;
        opts.dry_run = dry;
        opts.verify_checksum = client->config().verify_checksum;
        opts.parallel = client->config().parallel;
        opts.progress = printer.callback();
        auto result = client->put(args, dest, opts);
        printer.finish();
        return report(result, c, "put");
    });
}
