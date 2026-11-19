// diag.cpp - connectivity and token diagnostics.
#include <fdp/diag.hpp>
#include <fdp/error.hpp>

#include "http.hpp"
#include "json.hpp"
#include "util.hpp"

#include <chrono>
#include <cstdlib>
#include <functional>
#include <set>

namespace fdp {

const char *check_status_name(CheckStatus s) noexcept {
    switch (s) {
    case CheckStatus::Ok: return "ok";
    case CheckStatus::Warn: return "warn";
    case CheckStatus::Fail: return "FAIL";
    case CheckStatus::Skip: return "skip";
    }
    return "?";
}

namespace {

using Clock = std::chrono::steady_clock;

Check timed(const std::string &name, const std::function<void(Check &)> &fn) {
    Check c;
    c.name = name;
    auto t0 = Clock::now();
    try {
        fn(c);
    } catch (const std::exception &e) {
        c.status = CheckStatus::Fail;
        c.detail = e.what();
    }
    c.seconds = std::chrono::duration<double>(Clock::now() - t0).count();
    return c;
}

}  // namespace

std::vector<Check> run_diagnostics(Client &client, const std::string &path) {
    const Config &cfg = client.config();
    // Diagnostics never start a login.  Checks that need a token use their
    // own cache-only TokenManager, so the client's login mode is untouched.
    std::vector<Check> out;

    out.push_back(timed("config", [&](Check &c) {
        c.detail = "libfdp " + std::string(version()) + "; sources: ";
        if (cfg.sources.empty()) c.detail += "(defaults + environment)";
        for (size_t i = 0; i < cfg.sources.size(); ++i) c.detail += (i ? ", " : "") + cfg.sources[i];
        c.detail += std::string("; xrootd support: ") + (xrootd_available() ? "yes" : "no");
    }));

    out.push_back(timed("htgettoken", [&](Check &c) {
        std::string p = client.tokens().htgettoken_path();
        if (p.empty()) {
            c.status = CheckStatus::Fail;
            c.detail = "'" + cfg.htgettoken + "' not found on PATH; set token.htgettoken";
        } else {
            c.detail = p;
        }
    }));

    std::int64_t server_date = 0;
    out.push_back(timed("webdav", [&](Check &c) {
        Location loc = Location::parse(cfg.webdav_url + cfg.public_path, cfg);
        auto req = http::make_request(cfg, "PROPFIND", loc.url());
        req.headers.push_back("Depth: 0");
        req.timeout = 30;
        auto r = http::perform(req);
        if (r.status != 207) http::raise(r, "PROPFIND " + loc.url());
        server_date = util::parse_http_date(r.header("date"));
        c.detail = loc.url() + " answered 207";
    }));

    out.push_back(timed("clock", [&](Check &c) {
        if (!server_date) {
            c.status = CheckStatus::Skip;
            c.detail = "no server Date header";
            return;
        }
        std::int64_t skew = util::now_epoch() - server_date;
        c.detail = "local - server = " + std::to_string(skew) + " s";
        if (std::llabs(skew) > 60) c.status = CheckStatus::Warn;
    }));

    out.push_back(timed("xrootd", [&](Check &c) {
        if (!xrootd_available()) {
            c.status = CheckStatus::Skip;
            c.detail = "built without XRootD";
            return;
        }
        Location loc = Location::parse(cfg.xrootd_url + "/" + cfg.public_path, cfg);
        TokenSpec want = client.tokens().spec_for(loc.path, Access::Read, false);
        auto t = client.tokens().cached(want);
        if ((!t || t->expired()) && !client.tokens().override_token()) {
            c.status = CheckStatus::Skip;
            c.detail = "the xrootd door requires a token even for public data; none cached for role " + want.str();
            return;
        }
        TokenManager cached_only(cfg);
        cached_only.set_login_mode(false, false, false);
        make_backend(Protocol::XRootD, cfg, cached_only)->stat(loc);
        c.detail = loc.url() + " stat ok";
    }));

    out.push_back(timed("metacat", [&](Check &c) {
        auto req = http::make_request(cfg, "GET", cfg.metacat_url + "/data/version");
        req.timeout = 30;
        auto r = http::perform(req);
        if (!r.ok()) http::raise(r, "GET " + req.url);
        c.detail = cfg.metacat_url + " server version " + util::trim(r.body);
    }));

    out.push_back(timed("amsc-data-api", [&](Check &c) {
        auto req = http::make_request(cfg, "GET", cfg.amsc_data_api_url + "/health");
        req.timeout = 30;
        auto r = http::perform(req);
        if (!r.ok()) {
            c.status = CheckStatus::Warn;
            c.detail = req.url + ": " + (r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error);
            return;
        }
        c.detail = req.url + " " + util::trim(r.body).substr(0, 120);
    }));

    auto &tm = client.tokens();
    if (auto o = tm.override_token()) {
        out.push_back(timed("token-env", [&](Check &c) {
            c.detail = o->source + ": " + (o->expired() ? "expired" : util::human_duration(o->seconds_left()) + " left");
            c.status = o->expired() ? CheckStatus::Fail : CheckStatus::Warn;
            c.detail += " (overrides role tokens)";
        }));
    }
    // (issuer, role) pairs: the same role name under two issuers is two tokens.
    std::set<TokenSpec> roles;
    for (const auto &[p, rs0] : cfg.roles) {
        RoleSet rs = cfg.roles_for(p);
        roles.insert({rs.issuer, rs.read});
        roles.insert({rs.issuer, rs.write});
    }
    auto found = tm.discover();   // tokens of roles outside the map too
    for (const auto &t : found)
        if (!t.role.empty()) roles.insert({t.issuer_alias.empty() ? cfg.issuer : t.issuer_alias, t.role});
    for (const auto &role : roles) {
        out.push_back(timed("token " + role.str(), [&](Check &c) {
            auto t = tm.cached(role);
            if (!t) {
                c.status = CheckStatus::Skip;
                c.detail = "none cached (fdp-token get --role " + role.str() + ")";
                return;
            }
            c.status = t->expired() ? CheckStatus::Warn : CheckStatus::Ok;
            c.detail = (t->expired() ? std::string("expired") : util::human_duration(t->seconds_left()) + " left") +
                       "; scopes: ";
            for (size_t i = 0; i < t->scopes.size(); ++i) c.detail += (i ? " " : "") + t->scopes[i];
        }));
    }

    if (!path.empty()) {
        for (Access a : {Access::Read, Access::Write}) {
            const char *what = a == Access::Read ? "read" : "write";
            out.push_back(timed(std::string("path ") + what, [&](Check &c) {
                Location loc = Location::parse(path, cfg);
                TokenSpec want = tm.spec_for(loc.path, a);
                if (want.role.empty()) {
                    c.detail = loc.path + ": public, no token needed";
                    return;
                }
                c.detail = loc.path + ": role " + want.str();
                auto t = tm.cached(want);
                if (!t || t->expired() || !t->allows(a, loc.path, cfg.base_path)) {
                    // Another discovered token may cover the path (as for_path() would use it).
                    for (const auto &d : found) {
                        if (!d.expired() && d.issuer_alias == want.issuer && d.has_storage_scopes() &&
                            d.allows(a, loc.path, cfg.base_path)) {
                            c.detail += " (map); covered by the " + (d.role.empty() ? std::string("default") : d.ref()) +
                                        " token in " + d.source;
                            return;
                        }
                    }
                }
                if (!t) {
                    c.status = CheckStatus::Warn;
                    c.detail += ", no cached token";
                } else if (t->expired()) {
                    c.status = CheckStatus::Warn;
                    c.detail += ", token expired";
                } else if (!t->allows(a, loc.path, cfg.base_path)) {
                    c.status = CheckStatus::Fail;
                    c.detail += ", token scopes do not cover this path";
                } else {
                    c.detail += ", token scopes cover it";
                }
            }));
        }
    }
    return out;
}

std::string checks_to_json(const std::vector<Check> &checks) {
    json::bj::array arr;
    for (const auto &c : checks) {
        json::bj::object o;
        o["name"] = c.name;
        o["status"] = check_status_name(c.status);
        o["detail"] = c.detail;
        o["seconds"] = c.seconds;
        arr.push_back(std::move(o));
    }
    return json::serialize(arr);
}

}  // namespace fdp
