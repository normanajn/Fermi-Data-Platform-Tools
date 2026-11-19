// c_api.cpp - C ABI over fdp::Client (JSON in, JSON out).
#include <fdp/fdp.hpp>
#include <fdp/fdp_c.h>

#include "json.hpp"
#include "util.hpp"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>

struct fdp_client {
    std::unique_ptr<fdp::Client> client;
    std::mutex mutex;   // guards reconfiguration
    fdp_line_fn line_fn = nullptr;
    void *line_user = nullptr;
    std::atomic<bool> interactive{true};
    std::atomic<bool> headless{false};
};

namespace {

using fdp::json::bj::object;
using fdp::json::bj::value;

char *dup(const std::string &s) {
    char *p = static_cast<char *>(std::malloc(s.size() + 1));
    if (p) std::memcpy(p, s.c_str(), s.size() + 1);
    return p;
}

void set_out(char **out, const std::string &s) {
    if (out) *out = dup(s);
}

std::string str(const char *s) { return s ? std::string(s) : std::string(); }

template <typename Fn>
int guard(char **error, Fn &&fn) {
    if (error) *error = nullptr;
    try {
        return fn();
    } catch (const fdp::Error &e) {
        set_out(error, e.what());
        return static_cast<int>(e.code());
    } catch (const std::exception &e) {
        set_out(error, e.what());
        return FDP_E_GENERIC;
    }
}

void apply_mode(fdp_client *c) {
    c->client->tokens().set_login_mode(c->interactive, c->headless);
    if (c->line_fn) {
        auto fn = c->line_fn;
        void *user = c->line_user;
        c->client->tokens().set_output_callback([fn, user](const std::string &line) { fn(user, line.c_str()); });
    } else {
        c->client->tokens().set_output_callback({});
    }
}

const object &as_obj(const value &v) {
    static const object empty;
    return v.is_object() ? v.as_object() : empty;
}

value parse_args(const char *json) {
    std::string s = str(json);
    if (fdp::util::trim(s).empty()) return object();
    return fdp::json::parse(s, "arguments");
}

std::string get_s(const value &v, const char *k, const std::string &d = "") { return fdp::json::get_string(as_obj(v), k, d); }
bool get_b(const value &v, const char *k, bool d = false) { return fdp::json::get_bool(as_obj(v), k, d); }
std::int64_t get_i(const value &v, const char *k, std::int64_t d = 0) { return fdp::json::get_int(as_obj(v), k, d); }
std::vector<std::string> get_strings(const value &v, const char *k) {
    std::vector<std::string> out;
    auto it = as_obj(v).find(k);
    if (it != as_obj(v).end() && it->value().is_array())
        for (const auto &x : it->value().as_array())
            if (x.is_string()) out.emplace_back(x.as_string().data(), x.as_string().size());
    return out;
}

// JSON value -> text, for arguments that carry nested JSON (metadata, files).
std::string get_json(const value &v, const char *k, const std::string &d) {
    auto it = as_obj(v).find(k);
    if (it == as_obj(v).end() || it->value().is_null()) return d;
    if (it->value().is_string()) return std::string(it->value().as_string().data(), it->value().as_string().size());   // already-serialised JSON
    return fdp::json::serialize(it->value());
}

fdp::TransferOptions transfer_options(fdp_client *c, const char *options_json, fdp_progress_fn progress, void *user) {
    value o = parse_args(options_json);
    const fdp::Config &cfg = c->client->config();
    fdp::TransferOptions t;
    t.recursive = get_b(o, "recursive");
    t.skip_existing = get_b(o, "skip_existing");
    t.replace = get_b(o, "replace");
    t.resume = get_b(o, "resume");
    t.dry_run = get_b(o, "dry_run");
    t.make_parents = get_b(o, "make_parents", true);
    t.verify_checksum = get_b(o, "verify_checksum", cfg.verify_checksum);
    t.parallel = static_cast<int>(get_i(o, "parallel", cfg.parallel));
    if (progress) {
        t.progress = [progress, user](const fdp::Progress &p) {
            return progress(user, p.source.c_str(), p.destination.c_str(), p.bytes_done, p.bytes_total, p.file_index,
                            p.file_count) != 0;
        };
    }
    return t;
}

std::string token_json(const std::optional<fdp::TokenInfo> &t) { return t ? t->to_json() : "null"; }

int transfer_status(const fdp::TransferResult &r) {
    if (r.failed() == 0) return FDP_OK;
    return FDP_E_PARTIAL;
}

}  // namespace

extern "C" {

const char *fdp_version(void) { return fdp::version(); }

const char *fdp_error_name(int code) { return fdp::error_name(static_cast<fdp::ErrorCode>(code)); }

void fdp_free(void *p) { std::free(p); }

fdp_client *fdp_client_new(const char *config_path, const char *env_file, char **error) {
    fdp_client *out = nullptr;
    guard(error, [&] {
        auto c = std::make_unique<fdp_client>();
        c->client = std::make_unique<fdp::Client>(fdp::Config::load(str(config_path), str(env_file)));
        out = c.release();
        return 0;
    });
    return out;
}

void fdp_client_free(fdp_client *client) { delete client; }

int fdp_config_set(fdp_client *c, const char *key, const char *val, char **error) {
    return guard(error, [&] {
        std::lock_guard<std::mutex> lock(c->mutex);
        fdp::Config cfg = c->client->config();
        cfg.set(str(key), str(val));
        c->client->reconfigure(cfg);
        apply_mode(c);
        return 0;
    });
}

int fdp_config_get(fdp_client *c, const char *key, char **val, char **error) {
    return guard(error, [&] {
        set_out(val, c->client->config().get(str(key)));
        return 0;
    });
}

int fdp_config_yaml(fdp_client *c, char **yaml, char **error) {
    return guard(error, [&] {
        set_out(yaml, c->client->config().to_yaml());
        return 0;
    });
}

int fdp_config_save(fdp_client *c, const char *path, char **error) {
    return guard(error, [&] {
        std::string p = str(path);
        if (p.empty()) p = fdp::user_config_dir() + "/fdp.yaml";
        fdp::util::write_file_private(p, "# Written by libfdp " + std::string(fdp::version()) + "\n" + c->client->config().to_yaml());
        return 0;
    });
}

void fdp_set_login_mode(fdp_client *c, int interactive, int headless) {
    std::lock_guard<std::mutex> lock(c->mutex);
    c->interactive = interactive != 0;
    c->headless = headless != 0;
    apply_mode(c);
}

void fdp_set_output_callback(fdp_client *c, fdp_line_fn fn, void *user) {
    std::lock_guard<std::mutex> lock(c->mutex);
    c->line_fn = fn;
    c->line_user = user;
    apply_mode(c);
}

int fdp_list(fdp_client *c, const char *path, int recursive, char **json, char **error) {
    return guard(error, [&] {
        set_out(json, fdp::entries_to_json(c->client->list(str(path), recursive != 0)));
        return 0;
    });
}

int fdp_walk(fdp_client *c, const char *path, int max_depth, char **json, char **error) {
    return guard(error, [&] {
        std::map<std::string, std::string> errs;
        auto entries = c->client->walk(str(path), max_depth, &errs);
        object o;
        o["entries"] = fdp::json::parse(fdp::entries_to_json(entries), "entries");
        object eo;
        for (const auto &[k, v] : errs) eo[k] = v;
        o["errors"] = std::move(eo);
        set_out(json, fdp::json::serialize(o));
        return 0;
    });
}

int fdp_stat(fdp_client *c, const char *path, int with_checksum, char **json, char **error) {
    return guard(error, [&] {
        set_out(json, c->client->stat(str(path), with_checksum != 0).to_json());
        return 0;
    });
}

int fdp_mkdir(fdp_client *c, const char *path, int parents, char **error) {
    return guard(error, [&] {
        c->client->mkdir(str(path), parents != 0);
        return 0;
    });
}

int fdp_remove(fdp_client *c, const char *path, int recursive, int dry_run, char **json, char **error) {
    return guard(error, [&] {
        auto r = c->client->remove(str(path), recursive != 0, dry_run != 0);
        set_out(json, r.to_json());
        return transfer_status(r);
    });
}

int fdp_get(fdp_client *c, const char *const *sources, size_t n, const char *dest, const char *options_json,
            fdp_progress_fn progress, void *user, char **json, char **error) {
    return guard(error, [&] {
        std::vector<std::string> src;
        for (size_t i = 0; i < n; ++i) src.push_back(str(sources[i]));
        auto r = c->client->get(src, str(dest), transfer_options(c, options_json, progress, user));
        set_out(json, r.to_json());
        return transfer_status(r);
    });
}

int fdp_put(fdp_client *c, const char *const *sources, size_t n, const char *dest, const char *options_json,
            fdp_progress_fn progress, void *user, char **json, char **error) {
    return guard(error, [&] {
        std::vector<std::string> src;
        for (size_t i = 0; i < n; ++i) src.push_back(str(sources[i]));
        auto r = c->client->put(src, str(dest), transfer_options(c, options_json, progress, user));
        set_out(json, r.to_json());
        return transfer_status(r);
    });
}

int fdp_role_for(fdp_client *c, const char *path, int write, char **role, char **error) {
    return guard(error, [&] {
        fdp::Location loc = c->client->location(str(path));
        set_out(role, c->client->tokens().role_for(loc.path, write ? fdp::Access::Write : fdp::Access::Read));
        return 0;
    });
}

int fdp_token_for(fdp_client *c, const char *path, int write, char **json, char **error) {
    return guard(error, [&] {
        fdp::Location loc = c->client->location(str(path));
        set_out(json, c->client->tokens()
                          .choose(loc.path, write ? fdp::Access::Write : fdp::Access::Read,
                                  loc.protocol == fdp::Protocol::WebDAV)
                          .to_json());
        return 0;
    });
}

int fdp_token_status(fdp_client *c, const char *role, char **json, char **error) {
    return guard(error, [&] {
        auto &tm = c->client->tokens();
        set_out(json, token_json(tm.cached(tm.spec(str(role)))));
        return 0;
    });
}

int fdp_token_get(fdp_client *c, const char *role, int force, char **json, char **error) {
    return guard(error, [&] {
        auto &tm = c->client->tokens();
        set_out(json, tm.get(tm.spec(str(role)), c->interactive, force != 0, c->headless).to_json());
        return 0;
    });
}

int fdp_token_destroy(fdp_client *c, const char *role, char **error) {
    return guard(error, [&] {
        auto &tm = c->client->tokens();
        tm.destroy(tm.spec(str(role)));
        return 0;
    });
}

int fdp_roles(fdp_client *c, char **json, char **error) {
    return guard(error, [&] {
        const auto &cfg = c->client->config();
        auto &tm = c->client->tokens();
        fdp::json::bj::array arr;
        for (const auto &[project, rs0] : cfg.roles) {
            fdp::RoleSet rs = cfg.roles_for(project);
            object o;
            o["project"] = project;
            o["read"] = rs.read;
            o["write"] = rs.write;
            o["issuer"] = rs.issuer;
            o["read_ref"] = fdp::TokenSpec{rs.issuer, rs.read}.str();
            o["write_ref"] = fdp::TokenSpec{rs.issuer, rs.write}.str();
            o["read_token"] = fdp::json::parse(token_json(tm.cached({rs.issuer, rs.read})), "token");
            o["write_token"] = fdp::json::parse(token_json(tm.cached({rs.issuer, rs.write})), "token");
            arr.push_back(std::move(o));
        }
        set_out(json, fdp::json::serialize(arr));
        return 0;
    });
}

int fdp_tokens(fdp_client *c, char **json, char **error) {
    return guard(error, [&] {
        fdp::json::bj::array arr;
        for (const auto &t : c->client->tokens().discover()) arr.push_back(fdp::json::parse(t.to_json(), "token"));
        set_out(json, fdp::json::serialize(arr));
        return 0;
    });
}

int fdp_diagnostics(fdp_client *c, const char *path, char **json, char **error) {
    return guard(error, [&] {
        auto checks = fdp::run_diagnostics(*c->client, str(path));
        set_out(json, fdp::checks_to_json(checks));
        return 0;
    });
}

int fdp_metacat(fdp_client *c, const char *op_c, const char *args_json, char **json, char **error) {
    return guard(error, [&] {
        std::string op = str(op_c);
        value a = parse_args(args_json);
        fdp::MetaCat mc(c->client->config(), c->client->tokens());
        std::string out;
        if (op == "version") {
            out = fdp::json::serialize(value(mc.server_version()));
        } else if (op == "session") {
            auto s = mc.session();
            if (!s) out = "null";
            else {
                object o;
                o["user"] = s->user;
                o["expires"] = s->expires;
                o["seconds_left"] = s->seconds_left();
                out = fdp::json::serialize(o);
            }
        } else if (op == "login") {
            auto s = mc.login(get_s(a, "username"), get_s(a, "role"));
            object o;
            o["user"] = s.user;
            o["expires"] = s.expires;
            o["seconds_left"] = s.seconds_left();
            out = fdp::json::serialize(o);
        } else if (op == "logout") {
            out = mc.logout() ? "true" : "false";
        } else if (op == "namespaces") {
            out = mc.namespaces();
        } else if (op == "datasets") {
            out = mc.datasets(get_s(a, "pattern"));
        } else if (op == "dataset") {
            out = mc.dataset(get_s(a, "did"));
        } else if (op == "dataset_files") {
            out = mc.dataset_files(get_s(a, "did"), get_b(a, "with_metadata"));
        } else if (op == "file") {
            out = mc.file(get_s(a, "did"), get_b(a, "with_metadata", true), get_b(a, "with_provenance"),
                          get_b(a, "with_datasets", true));
        } else if (op == "query") {
            out = mc.query(get_s(a, "mql"), get_b(a, "with_metadata"), get_s(a, "namespace"));
        } else if (op == "find_by_path") {
            out = mc.find_by_path(c->client->location(get_s(a, "path")).path);
        } else if (op == "create_namespace") {
            out = mc.create_namespace(get_s(a, "name"), get_s(a, "owner_role"), get_s(a, "description"));
        } else if (op == "create_dataset") {
            out = mc.create_dataset(get_s(a, "did"), get_json(a, "metadata", "{}"), get_s(a, "description"));
        } else if (op == "update_dataset") {
            out = mc.update_dataset(get_s(a, "did"), get_json(a, "metadata", ""), get_s(a, "mode", "update"),
                                    get_s(a, "description"));
        } else if (op == "declare_files") {
            out = mc.declare_files(get_s(a, "dataset"), get_json(a, "files", "[]"), get_b(a, "dry_run"));
        } else if (op == "update_file_meta") {
            out = mc.update_file_meta(get_json(a, "files", "[]"), get_json(a, "metadata", "{}"), get_s(a, "mode", "update"));
        } else if (op == "generate") {
            fdp::amsc::GenerateOptions g;
            g.namespace_name = get_s(a, "namespace");
            g.dataset = get_s(a, "dataset");
            g.extension = get_s(a, "extension");
            g.description = get_s(a, "description");
            g.nsubdirs = static_cast<int>(get_i(a, "nsubdirs"));
            std::string bad = get_s(a, "bad_names", "abort");
            g.bad_names = bad == "fix" ? fdp::amsc::BadNames::Fix
                          : bad == "ignore" ? fdp::amsc::BadNames::Ignore
                                            : fdp::amsc::BadNames::Abort;
            g.recursive = get_b(a, "recursive", true);
            g.sha256 = get_b(a, "sha256", true);
            g.remote_path = get_s(a, "remote_path");
            // "paths": a selection of remote files and directories (GUIs).
            auto paths = get_strings(a, "paths");
            auto res = !paths.empty()      ? fdp::amsc::generate_remote_selection(*c->client, paths, g)
                       : get_b(a, "remote") ? fdp::amsc::generate_remote(*c->client, get_s(a, "directory"), g)
                                            : fdp::amsc::generate_local(c->client->config(), get_s(a, "directory"), g);
            object o;
            o["files"] = fdp::json::parse(res.files_json.empty() ? "[]" : res.files_json, "files");
            o["count"] = res.count;
            fdp::json::bj::array sk, rn, bd;
            for (const auto &s : res.skipped) sk.emplace_back(s);
            for (const auto &s : res.renamed) rn.emplace_back(s);
            for (const auto &s : res.bad) bd.emplace_back(s);
            o["skipped"] = sk;
            o["renamed"] = rn;
            o["bad"] = bd;
            out = fdp::json::serialize(o);
        } else if (op == "validate") {
            auto probs = fdp::amsc::validate(get_s(a, "namespace"), get_json(a, "files", ""), get_json(a, "dataset_metadata", ""));
            fdp::json::bj::array arr;
            for (const auto &p : probs) {
                object o;
                o["item"] = p.item;
                o["message"] = p.message;
                o["fatal"] = p.fatal;
                arr.push_back(std::move(o));
            }
            out = fdp::json::serialize(arr);
        } else if (op == "dataset_metadata") {
            out = fdp::amsc::dataset_metadata(c->client->config(), get_s(a, "dataset"), get_s(a, "description"),
                                              get_s(a, "remote_dir", "/"));
        } else {
            throw fdp::Error(fdp::ErrorCode::Usage, "unknown metacat operation '" + op + "'");
        }
        set_out(json, out);
        return 0;
    });
}

int fdp_globus(fdp_client *c, const char *op_c, const char *args_json, char **json, char **error) {
    return guard(error, [&] {
        std::string op = str(op_c);
        value a = parse_args(args_json);
        const fdp::Config &cfg = c->client->config();
        fdp::GlobusAuth auth(cfg);
        fdp::AmscDataApi api(cfg);
        object o;
        std::string out;
        if (op == "collections") {
            for (const auto &[n, id] : cfg.globus_collections) o[n] = id;
            out = fdp::json::serialize(o);
        } else if (op == "health") {
            out = api.health();
        } else if (op == "start_login") {
            std::vector<std::string> cols;
            auto it = as_obj(a).find("collections");
            if (it != as_obj(a).end() && it->value().is_array())
                for (const auto &x : it->value().as_array())
                    if (x.is_string()) cols.emplace_back(x.as_string().data(), x.as_string().size());
            auto r = auth.start_login(cols, get_s(a, "domain"));
            o["url"] = r.url;
            o["verifier"] = r.verifier;
            o["scope"] = r.scope;
            out = fdp::json::serialize(o);
        } else if (op == "finish_login") {
            fdp::GlobusLoginRequest r;
            r.verifier = get_s(a, "verifier");
            auto t = auth.finish_login(r, get_s(a, "code"));
            o["expires_at"] = t.expires_at;
            o["refreshable"] = !t.refresh_token.empty();
            out = fdp::json::serialize(o);
        } else if (op == "whoami") {
            auto t = auth.stored();
            if (!t) out = "null";
            else {
                o["resource_server"] = t->resource_server;
                o["expires_at"] = t->expires_at;
                o["seconds_left"] = t->seconds_left();
                o["refreshable"] = !t->refresh_token.empty();
                o["scope"] = t->scope;
                out = fdp::json::serialize(o);
            }
        } else if (op == "logout") {
            out = auth.logout() ? "true" : "false";
        } else if (op == "submit") {
            out = api.submit(auth.access_token(), fdp::globus_url(cfg, get_s(a, "source")),
                             fdp::globus_url(cfg, get_s(a, "destination")), get_s(a, "label"));
        } else if (op == "status") {
            out = api.status(auth.access_token(), get_s(a, "id"));
        } else if (op == "cancel") {
            out = api.cancel(auth.access_token(), get_s(a, "id"));
        } else {
            throw fdp::Error(fdp::ErrorCode::Usage, "unknown globus operation '" + op + "'");
        }
        set_out(json, out);
        return 0;
    });
}

}  // extern "C"
