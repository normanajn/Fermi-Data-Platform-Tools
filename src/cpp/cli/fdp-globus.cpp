// fdp-globus - Globus login and transfers through the AmSC data movement API.
#include "common_cli.hpp"

#include <fdp/globus.hpp>

#include <boost/json.hpp>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

using namespace fdp;
using namespace fdp::cli;
namespace bj = boost::json;

namespace {

void open_browser(const std::string &url) {
#if defined(__APPLE__)
    std::string cmd = "open '" + url + "' >/dev/null 2>&1";
#elif defined(_WIN32)
    std::string cmd = "start \"\" \"" + url + "\"";
#else
    if (std::getenv("SSH_CLIENT")) return;
    std::string cmd = "xdg-open '" + url + "' >/dev/null 2>&1";
#endif
    if (std::system(cmd.c_str()) != 0) { /* the URL is printed anyway */ }
}

std::string field(const std::string &json, const char *key) {
    auto v = bj::parse(json);
    const bj::object *o = v.is_object() ? &v.as_object() : nullptr;
    if (!o && v.is_array() && !v.as_array().empty() && v.as_array()[0].is_object()) o = &v.as_array()[0].as_object();
    if (!o) return "";
    auto it = o->find(key);
    if (it == o->end() || it->value().is_null()) return "";
    return it->value().is_string() ? std::string(it->value().as_string().data(), it->value().as_string().size()) : bj::serialize(it->value());
}

}  // namespace

int main(int argc, char **argv) {
    return run("fdp-globus", [&]() {
        Common c;
        std::vector<std::string> args, collections;
        std::string domain, label;
        bool wait = false;
        int interval = 30;
        auto visible = common_options(c, false);
        visible.add_options()
            ("collection,C", po::value(&collections)->composing()->value_name("NAME|UUID"),
             "login: mapped collection needing data_access consent (repeatable)")
            ("domain", po::value(&domain)->value_name("DOMAIN"), "login: required identity domain, e.g. nersc.gov")
            ("label,l", po::value(&label)->value_name("TEXT"), "submit: transfer label")
            ("wait,w", po::bool_switch(&wait), "submit/status: poll until the transfer finishes")
            ("interval", po::value(&interval)->value_name("SECONDS"), "poll interval for --wait (default 30)");
        po::options_description hidden;
        hidden.add_options()("arg", po::value(&args));
        po::positional_options_description pos;
        pos.add("arg", -1);
        po::variables_map vm;
        if (!parse(argc, argv, "fdp-globus", "COMMAND [ARGS] [options]",
                   "Globus transfers through the AmSC data movement API (amsc-data-api.nersc.gov).\n\n"
                   "Commands:\n"
                   "  login [-C COLL]...      Globus login (PKCE); consent to data_access on mapped collections\n"
                   "  logout | whoami         remove / show the stored Globus token\n"
                   "  token                   print the access token (for curl / the web UI)\n"
                   "  collections             list the configured collection names\n"
                   "  health                  AmSC data API health\n"
                   "  submit SRC DST          submit a transfer; SRC/DST are NAME:/path, UUID:/path or globus:// URLs\n"
                   "  status ID               transfer status\n"
                   "  cancel ID               cancel a transfer",
                   visible, pos, hidden, vm))
            return 0;
        if (args.empty()) throw po::error("no COMMAND given");
        std::string cmd = args[0];
        Config cfg = make_config(c);
        GlobusAuth auth(cfg);
        AmscDataApi api(cfg);

        if (cmd == "login") {
            auto req = auth.start_login(collections, domain);
            std::cerr << "Log in to Globus here:\n\n  " << req.url << "\n\n";
            if (!c.no_browser) open_browser(req.url);
            std::cerr << "Enter the resulting Authorization Code: " << std::flush;
            std::string code;
            if (!std::getline(std::cin, code)) throw Error(ErrorCode::Usage, "no authorization code entered");
            GlobusToken t = auth.finish_login(req, code);
            std::cout << "Globus login stored in " << auth.token_file() << " (access token valid "
                      << human_duration(t.seconds_left()) << (t.refresh_token.empty() ? ", no refresh token" : ", refreshable")
                      << ")\n";
        } else if (cmd == "logout") {
            std::cout << (auth.logout() ? "removed " : "no token at ") << auth.token_file() << "\n";
        } else if (cmd == "whoami") {
            auto t = auth.stored();
            if (!t) {
                std::cout << "not logged in to Globus\n";
                return static_cast<int>(ErrorCode::Auth);
            }
            std::cout << "file:     " << auth.token_file() << "\nresource: " << t->resource_server << "\nexpires:  "
                      << format_time_utc(t->expires_at) << " (" << human_duration(t->seconds_left()) << ")\nrefresh:  "
                      << (t->refresh_token.empty() ? "no" : "yes") << "\nscope:    " << t->scope << "\n";
        } else if (cmd == "token") {
            std::cout << auth.access_token() << "\n";
        } else if (cmd == "collections") {
            for (const auto &[name, id] : cfg.globus_collections) std::cout << name << "  " << id << "\n";
        } else if (cmd == "health") {
            std::cout << api.health() << "\n";
        } else if (cmd == "submit") {
            if (args.size() != 3) throw po::error("submit needs SRC and DST");
            std::string src = globus_url(cfg, args[1]), dst = globus_url(cfg, args[2]);
            std::string out = api.submit(auth.access_token(), src, dst, label);
            std::string id = field(out, "transfer_uuid");
            if (c.json || id.empty()) std::cout << out << "\n";
            else std::cout << "submitted " << src << " -> " << dst << "\ntransfer_uuid: " << id << "\n";
            if (wait && !id.empty()) args = {"status", id};
            else return 0;
        }
        if (args[0] == "status" || args[0] == "cancel") {
            if (args.size() != 2) throw po::error(args[0] + " needs a transfer id");
            if (args[0] == "cancel") {
                std::cout << api.cancel(auth.access_token(), args[1]) << "\n";
                return 0;
            }
            for (;;) {
                std::string out = api.status(auth.access_token(), args[1]);
                std::string st = field(out, "status");
                if (c.json || !wait) std::cout << out << "\n";
                else std::cerr << "status: " << st << "  bytes: " << field(out, "bytes_transferred") << "\n";
                if (!wait || st == "SUCCEEDED" || st == "FAILED" || st == "CANCELED" || st == "INACTIVE") {
                    if (wait && !c.json) std::cout << out << "\n";
                    return st == "FAILED" ? 1 : 0;
                }
                std::this_thread::sleep_for(std::chrono::seconds(std::max(5, interval)));
            }
        } else if (cmd != "login" && cmd != "logout" && cmd != "whoami" && cmd != "token" && cmd != "collections" &&
                   cmd != "health" && cmd != "submit") {
            throw po::error("unknown command '" + cmd + "'");
        }
        return 0;
    });
}
