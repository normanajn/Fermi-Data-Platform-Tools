// fdp-put - upload files to the Fermi Data Platform.
#include "common_cli.hpp"

int main(int argc, char **argv) {
    return fdp::cli::upload_main(
        argc, argv, "fdp-put", "[options] SOURCE... [DEST]",
        "Upload local files or (with -R) directories to DEST on the Fermi Data\n"
        "Platform.  A relative DEST is taken under the fdp-cd directory (fdp-pwd);\n"
        "with one SOURCE, DEST defaults to that directory.\n"
        "dCache does not overwrite files: an existing destination is an\n"
        "error unless --replace or --skip-existing is given.  The adler32 checksum\n"
        "is sent with the upload and compared with dCache's afterwards.",
        false);
}
