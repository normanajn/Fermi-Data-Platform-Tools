// common_cli.cpp - shared option handling for fdp-* tools.
#include "common_cli.hpp"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>

#if defined(_WIN32)
#  include <io.h>
#  define isatty _isatty
#  define fileno _fileno
#else
#  include <unistd.h>
#endif

namespace fdp::cli {

po::options_description common_options(Common &c, bool transfer) {
    po::options_description o("Common options");
    o.add_options()
        ("help,h", "show this help and exit")
        ("version", "show version and exit")
        ("config", po::value(&c.config_file)->value_name("FILE"),
         "configuration file (default: $FDP_CONFIG, ./config/fdp.yaml, ~/.config/fdp/fdp.yaml)")
        ("env-file", po::value(&c.env_file)->value_name("FILE"), ".env file (default: $FDP_ENV_FILE, ./.env)")
        ("set", po::value(&c.sets)->composing()->value_name("KEY=VALUE"),
         "override a configuration key, e.g. --set endpoints.webdav=https://host:2880 (repeatable)")
        ("role", po::value(&c.role)->value_name("[ISSUER:]ROLE"),
         "vault role for every operation (default: from the roles map, e.g. amsc:duneread); a bare ROLE "
         "takes its issuer from the roles map")
        ("issuer,i", po::value(&c.issuer)->value_name("NAME"),
         "default token issuer, token.issuer (default: amsc); roles.<project>.issuer overrides it per project")
        ("token-file", po::value(&c.token_file)->value_name("FILE"), "use this bearer token file as is")
        ("protocol", po::value(&c.protocol)->value_name("webdav|xrootd"),
         "protocol for bare /amsc/... paths (default: webdav)")
        ("server", po::value(&c.server)->value_name("URL"), "WebDAV server URL (default: https://amsc.fnal.gov:2880)")
        ("cwd", po::value(&c.cwd)->value_name("DIR"),
         "remote directory for relative paths (default: the fdp-cd directory, else /amsc)")
        ("ca-path", po::value(&c.ca_path)->value_name("DIR"), "CA certificate directory")
        ("no-browser", po::bool_switch(&c.no_browser), "never start a browser login when a token is needed")
        ("json", po::bool_switch(&c.json), "machine-readable JSON output")
        ("verbose,v", po::bool_switch(&c.verbose), "verbose output (HTTP trace with -vv style --set transfer.verbose=true)")
        ("quiet,q", po::bool_switch(&c.quiet), "only print errors");
    if (transfer) {
        o.add_options()
            ("parallel,j", po::value(&c.parallel)->value_name("N"), "concurrent file transfers (default: 4)")
            ("no-verify", po::bool_switch(&c.no_verify), "skip adler32 checksum verification");
    }
    return o;
}

std::string cwd_state_file() {
    std::string name = "cwd";
    const char *session = std::getenv("FDP_SESSION");
    if (session && *session) {
        name += ".";
        for (const char *p = session; *p; ++p) name += std::isalnum(static_cast<unsigned char>(*p)) || *p == '-' ? *p : '_';
    }
    return user_config_dir() + "/" + name;
}

CwdState load_cwd_state() {
    CwdState s;
    std::ifstream in(cwd_state_file());
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("cwd: ", 0) == 0) s.cwd = line.substr(5);
        else if (line.rfind("previous: ", 0) == 0) s.previous = line.substr(10);
    }
    return s;
}

void save_cwd_state(const CwdState &s) {
    namespace fs = std::filesystem;
    fs::path file = cwd_state_file();
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        out << "# fdp-cd state: remote working directory of the fdp-* tools\n"
            << "cwd: " << s.cwd << "\n";
        if (!s.previous.empty()) out << "previous: " << s.previous << "\n";
        if (!out) throw Error(ErrorCode::Generic, "cannot write " + tmp.string());
    }
    fs::rename(tmp, file, ec);
    if (ec) throw Error(ErrorCode::Generic, "cannot write " + file.string() + ": " + ec.message());
}

Config make_config(const Common &c) {
    Config cfg = Config::load(c.config_file, c.env_file);
    const char *env_cwd = std::getenv("FDP_STORAGE_CWD");
    if (!env_cwd || !*env_cwd) {
        CwdState st = load_cwd_state();
        if (!st.cwd.empty()) cfg.cwd = st.cwd;
    }
    for (const auto &kv : c.sets) {
        auto eq = kv.find('=');
        if (eq == std::string::npos) throw Error(ErrorCode::Usage, "--set expects KEY=VALUE, got '" + kv + "'");
        cfg.set(kv.substr(0, eq), kv.substr(eq + 1));
    }
    if (!c.role.empty()) cfg.role = c.role;
    if (!c.issuer.empty()) cfg.issuer = c.issuer;
    // "--role R -i I" names the token I:R; without this a bare R would take
    // its issuer from the roles map.
    if (!c.role.empty() && !c.issuer.empty() && c.role.find(':') == std::string::npos)
        cfg.role = c.issuer + ":" + c.role;
    if (!c.token_file.empty()) cfg.token_file = c.token_file;
    if (!c.protocol.empty()) cfg.set("storage.default_protocol", c.protocol);
    if (!c.server.empty()) cfg.webdav_url = c.server;
    if (!c.ca_path.empty()) cfg.ca_path = c.ca_path;
    if (!c.cwd.empty()) cfg.cwd = c.cwd;
    if (c.parallel > 0) cfg.parallel = c.parallel;
    if (c.no_verify) cfg.verify_checksum = false;
    return cfg;
}

std::unique_ptr<Client> make_client(const Common &c) {
    auto client = std::make_unique<Client>(make_config(c));
    client->tokens().set_login_mode(!c.no_browser, false);
    return client;
}

int run(const char *prog, const std::function<int()> &main_fn) {
    try {
        return main_fn();
    } catch (const po::error &e) {
        std::cerr << prog << ": " << e.what() << "\nTry '" << prog << " --help'.\n";
        return static_cast<int>(ErrorCode::Usage);
    } catch (const Error &e) {
        std::cerr << prog << ": " << e.what() << "\n";
        return static_cast<int>(e.code());
    } catch (const std::exception &e) {
        std::cerr << prog << ": " << e.what() << "\n";
        return 1;
    }
}

void add_recursive_option(po::options_description &visible, bool &recursive, const char *help) {
    visible.add_options()("recursive,R", po::bool_switch(&recursive), help);
}

bool parse(int argc, char **argv, const char *prog, const char *synopsis, const char *description,
           const po::options_description &visible, const po::positional_options_description &pos,
           const po::options_description &hidden, po::variables_map &vm) {
    bool removed_r = false, complete_options = false;
    po::options_description retired;
    retired.add_options()(",r", po::bool_switch(&removed_r), "removed")
        ("complete-options", po::bool_switch(&complete_options), "for shell completion");
    po::options_description all;
    all.add(visible).add(hidden).add(retired);
    po::store(po::command_line_parser(argc, argv).options(all).positional(pos).run(), vm);
    po::notify(vm);   // sets removed_r
    if (complete_options) {
        // One line per visible option for the shell completion scripts:
        // --long <TAB> -s <TAB> VALUE (empty for switches) <TAB> description.
        for (const auto &o : visible.options()) {
            std::string shortname = o->canonical_display_name(po::command_line_style::allow_dash_for_short);
            if (shortname.size() != 2 || shortname[0] != '-') shortname.clear();   // e.g. "config" for --config
            std::string value = o->semantic()->max_tokens() > 0 ? o->semantic()->name() : "";
            std::cout << (o->long_name().empty() ? "" : "--" + o->long_name()) << "\t" << shortname << "\t"
                      << value << "\t" << o->description() << "\n";
        }
        return false;
    }
    if (removed_r)
        throw po::error("-r is not an option: use --role ROLE for a vault role, -R (--recursive) for directories");
    if (vm.count("help")) {
        std::cout << "Usage: " << prog << " " << synopsis << "\n\n" << description << "\n\n" << visible
                  << "\nSee " << prog << "(1) for details.\n";
        return false;
    }
    if (vm.count("version")) {
        std::cout << prog << " " << version() << "\n";
        return false;
    }
    return true;
}

bool stderr_is_tty() { return isatty(fileno(stderr)) != 0; }

struct ProgressPrinter::Impl {
    bool enabled;
    std::mutex mutex;
    std::map<std::string, Progress> active;
    std::chrono::steady_clock::time_point last{};
    size_t last_len = 0;
};

ProgressPrinter::ProgressPrinter(bool enabled) : impl_(new Impl) { impl_->enabled = enabled; }

ProgressPrinter::~ProgressPrinter() {
    finish();
    delete impl_;
}

ProgressCallback ProgressPrinter::callback() {
    if (!impl_->enabled) return {};
    return [this](const Progress &p) {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->active[p.source] = p;
        auto now = std::chrono::steady_clock::now();
        if (now - impl_->last < std::chrono::milliseconds(200)) return true;
        impl_->last = now;
        std::int64_t done = 0, total = 0;
        for (const auto &kv : impl_->active) {
            done += kv.second.bytes_done;
            if (kv.second.bytes_total > 0) total += kv.second.bytes_total;
        }
        char line[256];
        std::string name = p.source.substr(p.source.find_last_of("/\\") + 1);
        std::snprintf(line, sizeof line, "[%d/%d] %s  %s / %s", p.file_index, p.file_count, name.c_str(),
                      human_size(done).c_str(), total > 0 ? human_size(total).c_str() : "?");
        std::string s = line;
        if (s.size() < impl_->last_len) s += std::string(impl_->last_len - s.size(), ' ');
        impl_->last_len = std::string(line).size();
        std::fprintf(stderr, "\r%s", s.c_str());
        std::fflush(stderr);
        if (total > 0 && p.bytes_total > 0 && p.bytes_done >= p.bytes_total) impl_->active.erase(p.source);
        return true;
    };
}

void ProgressPrinter::finish() {
    if (!impl_ || !impl_->enabled) return;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->last_len) {
        std::fprintf(stderr, "\r%s\r", std::string(impl_->last_len, ' ').c_str());
        impl_->last_len = 0;
    }
}

int report(const TransferResult &r, const Common &c, const char *verb) {
    if (c.json) {
        std::cout << r.to_json() << "\n";
    } else {
        for (const auto &i : r.items) {
            switch (i.status) {
            case ItemStatus::Failed:
                std::cerr << "FAILED  " << i.source << (i.destination.empty() ? "" : " -> " + i.destination) << ": "
                          << i.error << "\n";
                break;
            case ItemStatus::Skipped:
                if (!c.quiet) std::cout << "skipped " << i.source << " (" << i.error << ")\n";
                break;
            case ItemStatus::Planned:
                std::cout << "would " << verb << " " << i.source
                          << (i.destination.empty() ? "" : " -> " + i.destination) << "\n";
                break;
            case ItemStatus::Done:
                if (c.verbose)
                    std::cout << verb << " " << i.source << (i.destination.empty() ? "" : " -> " + i.destination)
                              << "  " << human_size(i.bytes) << (i.checksum.empty() ? "" : "  " + i.checksum) << "\n";
                break;
            }
        }
        if (!c.quiet && (r.done() || r.failed() || r.skipped())) {
            std::cerr << verb << ": " << r.done() << " done, " << r.skipped() << " skipped, " << r.failed()
                      << " failed, " << human_size(r.bytes()) << "\n";
        }
    }
    if (r.failed() == 0) return 0;
    if (r.done() == 0 && r.items.size() == 1) {
        if (r.items.front().code) return r.items.front().code;
        // Items without a code (e.g. built by hand): classify by message.
        const std::string &e = r.items.front().error;
        if (e.find("exists") != std::string::npos) return static_cast<int>(ErrorCode::Exists);
        if (e.find("HTTP 401") != std::string::npos || e.find("HTTP 403") != std::string::npos ||
            e.find("htgettoken") != std::string::npos)
            return static_cast<int>(ErrorCode::Auth);
        if (e.find("HTTP 404") != std::string::npos || e.find("not found") != std::string::npos)
            return static_cast<int>(ErrorCode::NotFound);
        if (e.find("mismatch") != std::string::npos) return static_cast<int>(ErrorCode::Checksum);
        return 1;
    }
    return static_cast<int>(ErrorCode::Partial);
}

std::string format_entry_long(const Entry &e, bool human_sizes) {
    char buf[64];
    std::string size = e.is_dir() ? "-" : (human_sizes ? human_size(e.size) : std::to_string(e.size));
    std::snprintf(buf, sizeof buf, "%c %12s  %s  ", e.is_dir() ? 'd' : '-', size.c_str(),
                  e.mtime ? format_time_local(e.mtime).c_str() : "                ");
    return std::string(buf) + e.name + (e.is_dir() ? "/" : "");
}

int upload_main(int argc, char **argv, const char *prog, const char *synopsis, const char *description,
                bool dest_required) {
    return run(prog, [&]() {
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
        if (!parse(argc, argv, prog, synopsis, description, opts_desc, pos, hidden, vm))
            return 0;
        if (args.empty()) throw po::error(dest_required ? "need SOURCE... DEST" : "need at least one SOURCE");
        if (dest_required && args.size() < 2) throw po::error("missing DEST (fdp-put uploads to the fdp-cd directory)");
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

}  // namespace fdp::cli
