// common_cli.hpp - shared option handling, output and error reporting for fdp-* tools.
#pragma once

#include <fdp/fdp.hpp>

#include <boost/program_options.hpp>

#include <functional>
#include <string>
#include <vector>

namespace fdp::cli {

namespace po = boost::program_options;

struct Common {
    std::string config_file;
    std::string env_file;
    std::vector<std::string> sets;     // --set key=value
    std::string role;
    std::string issuer;
    std::string token_file;
    std::string protocol;
    std::string server;
    std::string ca_path;
    std::string cwd;                   // --cwd DIR
    int parallel = 0;
    bool verbose = false;
    bool quiet = false;
    bool json = false;
    bool no_verify = false;
    bool no_browser = false;
};

// Options shared by every tool.  transfer=true adds --parallel / --no-verify.
po::options_description common_options(Common &c, bool transfer);

// -R/--recursive for fdp-get / fdp-put / fdp-rm (as fdp-ls -R).
void add_recursive_option(po::options_description &visible, bool &recursive, const char *help);

// Build the effective configuration: file < .env < fdp-cd state < environment
// < command line.
Config make_config(const Common &c);

// Remote working directory kept by fdp-cd.  The state file is
// <user_config_dir>/cwd, or cwd.<FDP_SESSION> when $FDP_SESSION is set (one
// directory per shell with `export FDP_SESSION=$$`).  It supplies
// storage.cwd unless $FDP_STORAGE_CWD, --cwd or --set storage.cwd is given.
struct CwdState {
    std::string cwd;        // absolute namespace path; empty: not set
    std::string previous;   // for fdp-cd -
};
std::string cwd_state_file();
CwdState load_cwd_state();
void save_cwd_state(const CwdState &s);

// Client with the login mode derived from the options.
std::unique_ptr<Client> make_client(const Common &c);

// Run main_fn, mapping exceptions to messages and exit statuses
// (fdp::ErrorCode values; 2 for usage errors).
int run(const char *prog, const std::function<int()> &main_fn);

// Parse argv with the given visible options and positionals.  Prints
// help/version and returns false when the program should exit 0.  -r is
// rejected in every tool with a message pointing to -R and --role (it meant
// --recursive in fdp-get/put/rm and --role elsewhere until 0.9.1).
bool parse(int argc, char **argv, const char *prog, const char *synopsis, const char *description,
           const po::options_description &visible, const po::positional_options_description &pos,
           const po::options_description &hidden, po::variables_map &vm);

// Thread-safe one-line progress display on stderr (only when it is a TTY
// and not quiet).
class ProgressPrinter {
public:
    explicit ProgressPrinter(bool enabled);
    ~ProgressPrinter();
    ProgressCallback callback();
    void finish();

private:
    struct Impl;
    Impl *impl_;
};

// Print a transfer result: one line per non-done item (and per done item
// when verbose), then a summary.  Returns the exit status.
int report(const TransferResult &r, const Common &c, const char *verb);

// Body of fdp-put and fdp-cp: upload SOURCE... to DEST.  With
// dest_required (fdp-cp) the last argument is always DEST and at least two
// arguments are needed; otherwise (fdp-put) DEST defaults to the fdp-cd
// directory when only one argument is given.
int upload_main(int argc, char **argv, const char *prog, const char *synopsis, const char *description,
                bool dest_required);

bool stderr_is_tty();
std::string format_entry_long(const Entry &e, bool human);

}  // namespace fdp::cli
