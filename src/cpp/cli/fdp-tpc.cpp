// fdp-tpc - WebDAV third-party copy between another dCache and FDP.
#include "common_cli.hpp"

#include <fdp/tpc.hpp>

#include <iostream>

using namespace fdp;
using namespace fdp::cli;

int main(int argc, char **argv) {
    return run("fdp-tpc", [&]() {
        Common c;
        std::string mode = "pull", other_issuer, other_role, other_token;
        std::vector<std::string> args;
        auto visible = common_options(c, false);
        visible.add_options()
            ("mode,m", po::value(&mode)->value_name("pull|push"), "pull: FDP fetches from SOURCE (default); push: SOURCE sends to FDP")
            ("other-issuer", po::value(&other_issuer)->value_name("NAME"),
             "token issuer for the non-FDP side (default: the FDP project, e.g. dune)")
            ("other-role", po::value(&other_role)->value_name("ROLE"), "vault role for the non-FDP side")
            ("other-token-file", po::value(&other_token)->value_name("FILE"), "bearer token file for the non-FDP side");
        po::options_description hidden;
        hidden.add_options()("arg", po::value(&args));
        po::positional_options_description pos;
        pos.add("arg", -1);
        po::variables_map vm;
        if (!parse(argc, argv, "fdp-tpc", "[options] SOURCE DEST",
                   "Server-to-server WebDAV copy (HTTP COPY) between FDP and another dCache,\n"
                   "e.g. https://fndcadoor.fnal.gov:2880/pnfs/... -> /amsc/dune/...  One side\n"
                   "must be on FDP; its token comes from the roles map (dunewrite for a DEST\n"
                   "under /amsc/dune), the other from --other-issuer (htgettoken -i).",
                   visible, pos, hidden, vm))
            return 0;
        if (args.size() != 2) throw po::error("need SOURCE and DEST");
        if (mode != "pull" && mode != "push") throw po::error("--mode must be pull or push");
        auto client = make_client(c);
        TpcOptions opts;
        opts.mode = mode == "push" ? TpcOptions::Mode::Push : TpcOptions::Mode::Pull;
        opts.other_issuer = other_issuer;
        opts.other_role = other_role;
        opts.other_token_file = other_token;
        ProgressPrinter printer(!c.quiet && !c.json && stderr_is_tty());
        opts.progress = printer.callback();
        TransferResult r;
        r.items.push_back(third_party_copy(*client, args[0], args[1], opts));
        printer.finish();
        return report(r, c, "copy");
    });
}
