// fdp-cp - copy local files to an explicit destination on the Fermi Data Platform.
#include "common_cli.hpp"

int main(int argc, char **argv) {
    return fdp::cli::upload_main(
        argc, argv, "fdp-cp", "[options] SOURCE... DEST",
        "Copy local files or (with -R) directories to DEST on the Fermi Data Platform,\n"
        "with cp(1) argument rules: DEST is always the last argument and is required.\n"
        "With one SOURCE, DEST is the new file name unless it ends in '/' or is an\n"
        "existing directory; with several SOURCEs DEST is a directory.  A relative\n"
        "DEST is taken under the fdp-cd directory (fdp-pwd); give an absolute path or\n"
        "URL to be independent of it.  Otherwise the same as fdp-put: dCache does not\n"
        "overwrite (--replace, --skip-existing) and adler32 checksums are verified.",
        true);
}
