// fdp-token - obtain, inspect and remove FDP bearer tokens (via htgettoken).
#include "common_cli.hpp"

#include <boost/json.hpp>

#include <iomanip>
#include <iostream>
#include <set>

using namespace fdp;
using namespace fdp::cli;

namespace {

void print_info(const TokenInfo &t, const TokenSpec &spec) {
    std::cout << "role:     " << (spec.role.empty() ? "(default)" : spec.role) << "  issuer: " << spec.issuer
              << "  (" << spec.str() << ")\n"
              << "file:     " << t.source << "\n"
              << "subject:  " << t.subject << (t.username.empty() ? "" : "  (" + t.username + ")") << "\n"
              << "iss:      " << t.issuer << "\n"
              << "expires:  " << (t.expires ? format_time_utc(t.expires) : "never") << "  ("
              << human_duration(t.seconds_left()) << " left)\n";
    std::cout << "scopes:   ";
    for (size_t i = 0; i < t.scopes.size(); ++i) std::cout << (i ? "\n          " : "") << t.scopes[i];
    std::cout << "\n";
    if (!t.groups.empty()) {
        std::cout << "groups:  ";
        for (const auto &g : t.groups) std::cout << " " << g;
        std::cout << "\n";
    }
    if (!t.audience.empty()) {
        std::cout << "aud:     ";
        for (const auto &a : t.audience) std::cout << " " << a;
        std::cout << "\n";
    }
}

}  // namespace

int main(int argc, char **argv) {
    return run("fdp-token", [&]() {
        Common c;
        std::string command, for_path;
        bool write = false, force = false, headless = false, raw = false;
        auto visible = common_options(c, false);
        visible.add_options()
            ("for", po::value(&for_path)->value_name("PATH"), "pick the role from the roles map for PATH (which: the path)")
            ("write,w", po::bool_switch(&write), "with --for / which: write access instead of read")
            ("force", po::bool_switch(&force), "get: fetch a newly issued, full-lifetime token even if the cached one is valid")
            ("headless", po::bool_switch(&headless), "get: print the login URL instead of opening a browser")
            ("raw", po::bool_switch(&raw), "show: print only the encoded token");
        po::options_description hidden;
        std::string which_path;
        hidden.add_options()("command", po::value(&command))("path", po::value(&which_path));
        po::positional_options_description pos;
        pos.add("command", 1).add("path", 1);
        po::variables_map vm;
        if (!parse(argc, argv, "fdp-token", "COMMAND [options]",
                   "Manage FDP bearer tokens.  Tokens are obtained with htgettoken and kept in\n"
                   "one file per (issuer, role), so read and write roles do not overwrite each\n"
                   "other.\n\n"
                   "Commands:\n"
                   "  get      obtain or refresh a token (runs htgettoken; may open a browser)\n"
                   "  show     decode and show the cached token (--raw: print it)\n"
                   "  list     show the role map and the state of each cached token\n"
                   "  scan     list every token found on disk (also plain htgettoken output\n"
                   "           such as /tmp/bt_u<uid>), with the role from wlcg.groups\n"
                   "  refresh  renew the tokens of every discovered role (--role ROLE: just one);\n"
                   "           never opens a browser unless --headless is given\n"
                   "  which PATH  show the token an operation on PATH would use (-w: write;\n"
                   "           --protocol / root:// URLs: XRootD), without running htgettoken\n"
                   "  path     print the token file path\n"
                   "  env      print 'export BEARER_TOKEN_FILE=...' for use with curl/gfal\n"
                   "  destroy  delete the cached token file",
                   visible, pos, hidden, vm))
            return 0;
        if (command.empty()) throw po::error("no COMMAND given (get, show, list, scan, refresh, which, path, env, destroy)");
        Config cfg = make_config(c);
        TokenManager tm(cfg);

        if (command == "list") {
            std::set<std::string> projects;
            for (const auto &[p, rs] : cfg.roles) projects.insert(p);
            boost::json::array rows;
            if (!c.json)
                std::cout << std::left << std::setw(12) << "PROJECT" << std::setw(8) << "ACCESS" << std::setw(10) << "ISSUER"
                          << std::setw(14) << "ROLE" << "TOKEN\n";
            for (const auto &p : projects) {
                RoleSet rs = cfg.roles_for(p);
                for (const auto &[access, role] : {std::pair<std::string, std::string>{"read", rs.read}, {"write", rs.write}}) {
                    TokenSpec spec{rs.issuer, role};
                    auto t = tm.cached(spec);
                    std::string state = !t ? "none" : (t->expired() ? "expired" : human_duration(t->seconds_left()) + " left");
                    if (c.json) {
                        // Built with Boost.JSON: Windows paths and role names need escaping.
                        rows.push_back(boost::json::object{{"project", p},
                                                           {"access", access},
                                                           {"issuer", rs.issuer},
                                                           {"role", role},
                                                           {"ref", spec.str()},
                                                           {"seconds_left", t ? t->seconds_left() : 0},
                                                           {"file", tm.token_file(spec)}});
                    } else {
                        std::cout << std::left << std::setw(12) << p << std::setw(8) << access << std::setw(10)
                                  << rs.issuer << std::setw(14) << role << state << "\n";
                    }
                }
            }
            if (c.json) std::cout << boost::json::serialize(rows) << "\n";
            if (auto o = tm.override_token(); o && !c.json)
                std::cout << "\nnote: " << o->source << " is set and is used instead of the role tokens"
                          << " (token.honor_env=false to disable)\n";
            return 0;
        }

        if (command == "scan") {
            auto found = tm.discover();
            if (c.json) {
                std::cout << "[";
                for (size_t i = 0; i < found.size(); ++i) std::cout << (i ? "," : "") << found[i].to_json();
                std::cout << "]\n";
                return 0;
            }
            if (found.empty()) {
                std::cout << "no tokens found\n";
                return 0;
            }
            std::cout << std::left << std::setw(10) << "ISSUER" << std::setw(16) << "ROLE" << std::setw(12) << "STATE"
                      << "FILE\n";
            for (const auto &t : found) {
                std::string state = t.expired() ? "expired" : human_duration(t.seconds_left()) + " left";
                std::cout << std::left << std::setw(10) << (t.issuer_alias.empty() ? "?" : t.issuer_alias)
                          << std::setw(16) << (t.role.empty() ? "(default)" : t.role) << std::setw(12) << state
                          << t.source << "\n";
                if (c.verbose) {
                    std::string storage;
                    for (const auto &s : t.scopes)
                        if (s.rfind("storage.", 0) == 0) storage += (storage.empty() ? "" : " ") + s;
                    std::cout << "    " << storage << "\n";
                }
            }
            return 0;
        }
        if (command == "which") {
            std::string p = !which_path.empty() ? which_path : for_path;
            if (p.empty()) throw po::error("which: give a PATH");
            Location loc = Location::parse(p, cfg);
            TokenChoice ch = tm.choose(loc.path, write ? Access::Write : Access::Read,
                                       loc.protocol == Protocol::WebDAV);
            if (c.json) {
                std::cout << ch.to_json() << "\n";
            } else {
                std::cout << loc.path << " (" << (write ? "write" : "read") << ", " << protocol_name(loc.protocol)
                          << "): " << ch.summary() << "\n";
                if (ch.token && c.verbose)
                    print_info(*ch.token, {ch.token->issuer_alias.empty() ? ch.issuer : ch.token->issuer_alias,
                                           ch.token->role});
            }
            return ch.reason == "missing" ? static_cast<int>(ErrorCode::Auth) : 0;
        }
        if (command == "refresh") {
            // Renew under the issuer each token came from (amsc:novaread and
            // nova:novaread are separate tokens).
            std::set<TokenSpec> roles;
            if (!cfg.role.empty()) roles.insert(tm.spec(cfg.role));
            else
                for (const auto &t : tm.discover())
                    if (!t.role.empty()) roles.insert({t.issuer_alias.empty() ? cfg.issuer : t.issuer_alias, t.role});
            if (roles.empty()) throw Error(ErrorCode::Auth, "no tokens found to refresh (fdp-token get --role ROLE)");
            int failed = 0;
            for (const auto &r : roles) {
                try {
                    TokenInfo t = tm.get(r, headless, true, headless);
                    if (!c.quiet) std::cout << std::left << std::setw(22) << r.str() << human_duration(t.seconds_left())
                                            << " left  " << t.source << "\n";
                } catch (const Error &e) {
                    ++failed;
                    std::cerr << "fdp-token: " << r.str() << ": " << e.what() << "\n";
                }
            }
            return failed ? static_cast<int>(ErrorCode::Auth) : 0;
        }

        TokenSpec spec = tm.spec(cfg.role);
        if (!for_path.empty()) {
            Location loc = Location::parse(for_path, cfg);
            spec = tm.spec_for(loc.path, write ? Access::Write : Access::Read);
            if (spec.role.empty()) {
                std::cout << loc.path << " is public: no token needed for reading\n";
                return 0;
            }
        }
        const std::string &role = spec.role;
        if (role.empty() && command != "show")
            throw po::error("specify a role with --role [ISSUER:]ROLE or a path with --for PATH");

        if (command == "get") {
            TokenInfo t = tm.get(spec, !c.no_browser, force, headless);
            if (c.json) std::cout << t.to_json() << "\n";
            else if (!c.quiet) print_info(t, spec);
            return 0;
        }
        if (command == "show") {
            std::optional<TokenInfo> t;
            if (role.empty()) {
                t = tm.override_token();
                if (!t) throw Error(ErrorCode::Auth, "no role given and no $BEARER_TOKEN / $BEARER_TOKEN_FILE set");
            } else {
                t = tm.cached(spec);
                if (!t) throw Error(ErrorCode::Auth, "no cached token for role " + spec.str() + " (run: fdp-token get --role " + spec.str() + ")");
            }
            if (raw) std::cout << t->raw << "\n";
            else if (c.json) std::cout << t->to_json() << "\n";
            else print_info(*t, spec);
            return t->expired() ? static_cast<int>(ErrorCode::Auth) : 0;
        }
        if (command == "path") {
            std::cout << tm.token_file(spec) << "\n";
            return 0;
        }
        if (command == "env") {
            std::cout << "export BEARER_TOKEN_FILE=" << tm.token_file(spec) << "\n";
            return 0;
        }
        if (command == "destroy") {
            bool removed = tm.destroy(spec);
            if (!c.quiet) std::cout << (removed ? "removed " : "no token at ") << tm.token_file(spec) << "\n";
            return 0;
        }
        throw po::error("unknown command '" + command + "'");
    });
}
