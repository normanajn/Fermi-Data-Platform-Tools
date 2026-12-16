// bindings.cpp - pybind11 module fdptools._native over the libfdp C++ API.
#include <fdp/fdp.hpp>

#include <pybind11/functional.h>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

namespace py = pybind11;
using namespace fdp;

namespace {

py::object g_error;   // fdptools._native.FDPError

// A Python callable owned by C++ callbacks.  The last reference may go away on
// a libfdp thread or inside a call that released the GIL, so the deleter takes
// it (not after interpreter shutdown: the object is leaked then).
std::shared_ptr<py::object> hold_callable(const py::object &cb) {
    return std::shared_ptr<py::object>(new py::object(cb), [](py::object *p) {
        if (!Py_IsInitialized()) {
            p->release();
            delete p;
            return;
        }
        py::gil_scoped_acquire gil;
        delete p;
    });
}

TransferOptions make_options(bool recursive, bool skip_existing, bool replace, bool resume, bool verify, bool dry_run,
                             bool make_parents, int parallel, py::object progress) {
    TransferOptions o;
    o.recursive = recursive;
    o.skip_existing = skip_existing;
    o.replace = replace;
    o.resume = resume;
    o.verify_checksum = verify;
    o.dry_run = dry_run;
    o.make_parents = make_parents;
    o.parallel = parallel;
    if (!progress.is_none()) {
        // Called from libfdp worker threads: take the GIL for the callback.
        auto fn = hold_callable(progress);
        o.progress = [fn](const Progress &p) {
            py::gil_scoped_acquire gil;
            try {
                py::object r = (*fn)(p);
                return r.is_none() || r.cast<bool>();
            } catch (py::error_already_set &e) {
                e.restore();
                PyErr_Print();
                return false;
            }
        };
    }
    return o;
}

}  // namespace

PYBIND11_MODULE(_native, m) {
    m.doc() = "Native libfdp bindings for the Fermi Data Platform (use the fdptools package API).";
    m.attr("__version__") = version();
    m.attr("xrootd_available") = xrootd_available();

    g_error = py::reinterpret_borrow<py::object>(PyErr_NewException("fdptools._native.FDPError", PyExc_RuntimeError, nullptr));
    m.attr("FDPError") = g_error;
    py::register_exception_translator([](std::exception_ptr p) {
        try {
            if (p) std::rethrow_exception(p);
        } catch (const Error &e) {
            py::object args = py::make_tuple(e.what(), static_cast<int>(e.code()), error_name(e.code()), e.http_status());
            PyErr_SetObject(g_error.ptr(), args.ptr());
        }
    });

    // ---------------------------------------------------------------- config
    py::class_<RoleSet>(m, "RoleSet")
        .def(py::init<>())
        .def_readwrite("read", &RoleSet::read)
        .def_readwrite("write", &RoleSet::write)
        .def_readwrite("issuer", &RoleSet::issuer, "htgettoken -i of both roles; empty = token.issuer");

    py::class_<Config>(m, "Config")
        .def(py::init<>())
        .def_static("load", &Config::load, py::arg("config_path") = "", py::arg("env_file") = "",
                    "defaults < YAML file < .env < environment")
        .def_static("keys", &Config::keys)
        .def("set", &Config::set, py::arg("key"), py::arg("value"))
        .def("get", &Config::get, py::arg("key"))
        .def("to_yaml", &Config::to_yaml)
        .def("apply_yaml_string", &Config::apply_yaml_string)
        .def("roles_for", &Config::roles_for)
        .def_readwrite("roles", &Config::roles)
        .def_readonly("sources", &Config::sources)
        .def_readwrite("role", &Config::role)
        .def_readwrite("token_file", &Config::token_file)
        .def_readwrite("webdav_url", &Config::webdav_url)
        .def_readwrite("parallel", &Config::parallel)
        .def_readwrite("verify_checksum", &Config::verify_checksum);

    // ---------------------------------------------------------------- tokens
    py::enum_<Access>(m, "Access").value("READ", Access::Read).value("WRITE", Access::Write);

    py::class_<TokenInfo>(m, "TokenInfo")
        .def_readonly("source", &TokenInfo::source)
        .def_readonly("role", &TokenInfo::role)
        .def_readonly("subject", &TokenInfo::subject)
        .def_readonly("issuer", &TokenInfo::issuer)
        .def_readonly("issuer_alias", &TokenInfo::issuer_alias)
        .def_property_readonly("ref", &TokenInfo::ref, "ISSUER:ROLE (bare role when the issuer is unknown)")
        .def_readonly("username", &TokenInfo::username)
        .def_readonly("audience", &TokenInfo::audience)
        .def_readonly("scopes", &TokenInfo::scopes)
        .def_readonly("groups", &TokenInfo::groups)
        .def_readonly("expires", &TokenInfo::expires)
        .def_readonly("issued_at", &TokenInfo::issued_at)
        .def_property_readonly("seconds_left", &TokenInfo::seconds_left)
        .def_property_readonly("expired", &TokenInfo::expired)
        .def_readonly("raw", &TokenInfo::raw, "the encoded bearer token (secret)")
        .def("allows", &TokenInfo::allows, py::arg("access"), py::arg("path"), py::arg("base_path"))
        .def("to_json", &TokenInfo::to_json)
        .def("__repr__", [](const TokenInfo &t) {
            return "<TokenInfo sub=" + t.subject + " left=" + human_duration(t.seconds_left()) + ">";
        });
    m.def("decode_token", &decode_token, py::arg("jwt"));
    m.def("infer_role", &infer_role, py::arg("info"), py::arg("issuer"));

    py::class_<TokenSpec>(m, "TokenSpec")
        .def(py::init<>())
        .def(py::init([](const std::string &issuer, const std::string &role) { return TokenSpec{issuer, role}; }),
             py::arg("issuer"), py::arg("role"))
        .def_readwrite("issuer", &TokenSpec::issuer)
        .def_readwrite("role", &TokenSpec::role)
        .def("__str__", &TokenSpec::str)
        .def("__eq__", &TokenSpec::operator==)
        .def("__repr__", [](const TokenSpec &s) { return "<TokenSpec " + s.str() + ">"; });

    py::class_<TokenChoice>(m, "TokenChoice")
        .def_readonly("role", &TokenChoice::role)
        .def_readonly("issuer", &TokenChoice::issuer)
        .def_property_readonly("ref", &TokenChoice::ref)
        .def_readonly("token", &TokenChoice::token)
        .def_readonly("reason", &TokenChoice::reason)
        .def_readonly("covers", &TokenChoice::covers)
        .def("summary", &TokenChoice::summary)
        .def("to_json", &TokenChoice::to_json)
        .def("__repr__", [](const TokenChoice &c) {
            return "<TokenChoice role=" + c.ref() + " reason=" + c.reason +
                   (c.token ? " source=" + c.token->source : std::string()) + ">";
        });

    py::class_<TokenManager>(m, "TokenManager")
        .def("role_for", &TokenManager::role_for, py::arg("path"), py::arg("access"), py::arg("anonymous_ok") = true)
        .def("project_of", &TokenManager::project_of)
        .def("spec", &TokenManager::spec, py::arg("ref"), "TokenSpec from ISSUER:ROLE or a bare ROLE")
        .def("spec_for", &TokenManager::spec_for, py::arg("path"), py::arg("access"), py::arg("anonymous_ok") = true)
        .def("issuers", &TokenManager::issuers)
        .def("token_file", [](TokenManager &t, const std::string &role) { return t.token_file(t.spec(role)); })
        .def("cached", [](TokenManager &t, const std::string &role) { return t.cached(t.spec(role)); })
        .def("get",
             [](TokenManager &t, const std::string &role, bool interactive, bool force, bool headless) {
                 return t.get(t.spec(role), interactive, force, headless);
             },
             py::arg("role"), py::arg("interactive") = true, py::arg("force") = false, py::arg("headless") = false,
             py::call_guard<py::gil_scoped_release>())
        .def("destroy", [](TokenManager &t, const std::string &role) { return t.destroy(t.spec(role)); })
        .def("override_token", &TokenManager::override_token)
        .def("choose", &TokenManager::choose, py::arg("path"), py::arg("access"), py::arg("anonymous_ok") = true,
             "token for_path() would use, without running htgettoken")
        .def("discover", &TokenManager::discover, "every token on disk (role from file name or wlcg.groups)")
        .def("htgettoken_path", &TokenManager::htgettoken_path)
        .def("set_login_mode", &TokenManager::set_login_mode, py::arg("interactive"), py::arg("headless"),
             py::arg("allow_fetch") = true)
        .def("set_output_callback", [](TokenManager &t, py::object cb) {
            if (cb.is_none()) {
                t.set_output_callback({});
                return;
            }
            auto fn = hold_callable(cb);
            t.set_output_callback([fn](const std::string &line) {
                py::gil_scoped_acquire gil;
                (*fn)(line);
            });
        });

    // ---------------------------------------------------------------- storage
    py::enum_<Protocol>(m, "Protocol").value("WEBDAV", Protocol::WebDAV).value("XROOTD", Protocol::XRootD);
    py::enum_<EntryType>(m, "EntryType")
        .value("FILE", EntryType::File)
        .value("DIRECTORY", EntryType::Directory)
        .value("OTHER", EntryType::Other);
    py::enum_<ItemStatus>(m, "ItemStatus")
        .value("DONE", ItemStatus::Done)
        .value("SKIPPED", ItemStatus::Skipped)
        .value("FAILED", ItemStatus::Failed)
        .value("PLANNED", ItemStatus::Planned);

    py::class_<Location>(m, "Location")
        .def_static("parse", &Location::parse)
        .def_readonly("protocol", &Location::protocol)
        .def_readonly("server", &Location::server)
        .def_readonly("path", &Location::path)
        .def("url", &Location::url)
        .def("__repr__", [](const Location &l) { return "<Location " + l.url() + ">"; });

    py::class_<Entry>(m, "Entry")
        .def_readonly("path", &Entry::path)
        .def_readonly("name", &Entry::name)
        .def_readonly("type", &Entry::type)
        .def_readonly("size", &Entry::size)
        .def_readonly("mtime", &Entry::mtime)
        .def_readonly("checksums", &Entry::checksums)
        .def_property_readonly("is_dir", &Entry::is_dir)
        .def("to_json", &Entry::to_json)
        .def("__repr__", [](const Entry &e) {
            return "<Entry " + e.path + (e.is_dir() ? "/" : " " + std::to_string(e.size)) + ">";
        });

    py::class_<Progress>(m, "Progress")
        .def_readonly("source", &Progress::source)
        .def_readonly("destination", &Progress::destination)
        .def_readonly("bytes_done", &Progress::bytes_done)
        .def_readonly("bytes_total", &Progress::bytes_total)
        .def_readonly("file_index", &Progress::file_index)
        .def_readonly("file_count", &Progress::file_count);

    py::class_<TransferItem>(m, "TransferItem")
        .def_readonly("source", &TransferItem::source)
        .def_readonly("destination", &TransferItem::destination)
        .def_readonly("bytes", &TransferItem::bytes)
        .def_readonly("status", &TransferItem::status)
        .def_readonly("checksum", &TransferItem::checksum)
        .def_readonly("error", &TransferItem::error)
        .def_readonly("code", &TransferItem::code)
        .def_readonly("seconds", &TransferItem::seconds);

    py::class_<TransferResult>(m, "TransferResult")
        .def_readonly("items", &TransferResult::items)
        .def_property_readonly("done", &TransferResult::done)
        .def_property_readonly("skipped", &TransferResult::skipped)
        .def_property_readonly("failed", &TransferResult::failed)
        .def_property_readonly("bytes", &TransferResult::bytes)
        .def("to_json", &TransferResult::to_json);

    py::class_<Client>(m, "Client")
        .def(py::init<Config>(), py::arg("config"))
        .def_property_readonly("config", [](Client &c) { return c.config(); })
        .def("tokens", &Client::tokens, py::return_value_policy::reference_internal)
        .def("reconfigure", &Client::reconfigure)
        .def("location", &Client::location)
        .def("stat", &Client::stat, py::arg("path"), py::arg("with_checksum") = false,
             py::call_guard<py::gil_scoped_release>())
        .def("exists", &Client::exists, py::call_guard<py::gil_scoped_release>())
        .def("list", &Client::list, py::arg("path"), py::arg("recursive") = false,
             py::call_guard<py::gil_scoped_release>())
        .def(
            "walk",
            [](Client &c, const std::string &path, int max_depth) {
                std::map<std::string, std::string> errors;
                std::vector<Entry> entries;
                {
                    py::gil_scoped_release nogil;
                    entries = c.walk(path, max_depth, &errors);
                }
                return py::make_tuple(entries, errors);
            },
            py::arg("path"), py::arg("max_depth") = -1,
            "Depth-limited recursive listing in pre-order: (entries, {dir: error}).")
        .def("mkdir", py::overload_cast<const std::string &, bool>(&Client::mkdir), py::arg("path"), py::arg("parents") = false,
             py::call_guard<py::gil_scoped_release>())
        .def("remove", &Client::remove, py::arg("path"), py::arg("recursive") = false, py::arg("dry_run") = false,
             py::call_guard<py::gil_scoped_release>())
        .def("read_bytes",
             [](Client &c, const std::string &path) {
                 std::string data;
                 {
                     py::gil_scoped_release nogil;
                     c.read(path, [&](const char *d, size_t n) {
                         data.append(d, n);
                         return true;
                     });
                 }
                 return py::bytes(data);
             },
             py::arg("path"))
        .def("get",
             [](Client &c, const std::vector<std::string> &sources, const std::string &dest, bool recursive,
                bool skip_existing, bool replace, bool resume, bool verify, bool dry_run, int parallel,
                py::object progress) {
                 auto o = make_options(recursive, skip_existing, replace, resume, verify, dry_run, true, parallel, progress);
                 py::gil_scoped_release nogil;
                 return c.get(sources, dest, o);
             },
             py::arg("sources"), py::arg("dest"), py::arg("recursive") = false, py::arg("skip_existing") = false,
             py::arg("replace") = false, py::arg("resume") = false, py::arg("verify") = true, py::arg("dry_run") = false,
             py::arg("parallel") = 4, py::arg("progress") = py::none())
        .def("put",
             [](Client &c, const std::vector<std::string> &sources, const std::string &dest, bool recursive,
                bool skip_existing, bool replace, bool make_parents, bool verify, bool dry_run, int parallel,
                py::object progress) {
                 auto o = make_options(recursive, skip_existing, replace, false, verify, dry_run, make_parents, parallel,
                                       progress);
                 py::gil_scoped_release nogil;
                 return c.put(sources, dest, o);
             },
             py::arg("sources"), py::arg("dest"), py::arg("recursive") = false, py::arg("skip_existing") = false,
             py::arg("replace") = false, py::arg("make_parents") = true, py::arg("verify") = true,
             py::arg("dry_run") = false, py::arg("parallel") = 4, py::arg("progress") = py::none());

    // ---------------------------------------------------------------- tpc
    m.def("third_party_copy",
          [](Client &c, const std::string &src, const std::string &dst, bool push, const std::string &other_issuer,
             const std::string &other_role, const std::string &other_token_file) {
              TpcOptions o;
              o.mode = push ? TpcOptions::Mode::Push : TpcOptions::Mode::Pull;
              o.other_issuer = other_issuer;
              o.other_role = other_role;
              o.other_token_file = other_token_file;
              py::gil_scoped_release nogil;
              return third_party_copy(c, src, dst, o);
          },
          py::arg("client"), py::arg("source"), py::arg("destination"), py::arg("push") = false,
          py::arg("other_issuer") = "", py::arg("other_role") = "", py::arg("other_token_file") = "");

    // ---------------------------------------------------------------- diagnostics
    m.def("diagnostics",
          [](Client &c, const std::string &path) {
              std::vector<Check> checks;
              {
                  py::gil_scoped_release nogil;
                  checks = run_diagnostics(c, path);
              }
              return checks_to_json(checks);
          },
          py::arg("client"), py::arg("path") = "");

    // ---------------------------------------------------------------- metacat (JSON text)
    py::class_<MetaCat>(m, "MetaCat")
        .def(py::init([](Client &c) { return new MetaCat(c.config(), c.tokens()); }), py::keep_alive<1, 2>())
        .def("server_version", &MetaCat::server_version, py::call_guard<py::gil_scoped_release>())
        .def("session",
             [](MetaCat &mc) -> py::object {
                 auto s = mc.session();
                 if (!s) return py::none();
                 py::dict d;
                 d["user"] = s->user;
                 d["expires"] = s->expires;
                 d["seconds_left"] = s->seconds_left();
                 d["service"] = s->service;
                 return d;
             })
        .def("login",
             [](MetaCat &mc, const std::string &user, const std::string &role) {
                 MetaCatSession s;
                 {
                     py::gil_scoped_release nogil;
                     s = mc.login(user, role);
                 }
                 py::dict d;
                 d["user"] = s.user;
                 d["expires"] = s.expires;
                 return d;
             },
             py::arg("username") = "", py::arg("role") = "")
        .def("logout", &MetaCat::logout)
        .def("namespaces", &MetaCat::namespaces, py::call_guard<py::gil_scoped_release>())
        .def("get_namespace", &MetaCat::get_namespace, py::call_guard<py::gil_scoped_release>())
        .def("datasets", &MetaCat::datasets, py::arg("namespace_pattern") = "", py::call_guard<py::gil_scoped_release>())
        .def("dataset", &MetaCat::dataset, py::call_guard<py::gil_scoped_release>())
        .def("dataset_files", &MetaCat::dataset_files, py::arg("did"), py::arg("with_metadata") = false,
             py::call_guard<py::gil_scoped_release>())
        .def("file", &MetaCat::file, py::arg("did"), py::arg("with_metadata") = true, py::arg("with_provenance") = false,
             py::arg("with_datasets") = true, py::call_guard<py::gil_scoped_release>())
        .def("query", &MetaCat::query, py::arg("mql"), py::arg("with_metadata") = false,
             py::arg("default_namespace") = "", py::call_guard<py::gil_scoped_release>())
        .def("find_by_path", &MetaCat::find_by_path, py::call_guard<py::gil_scoped_release>())
        .def("create_namespace", &MetaCat::create_namespace, py::arg("name"), py::arg("owner_role") = "",
             py::arg("description") = "", py::call_guard<py::gil_scoped_release>())
        .def("create_dataset", &MetaCat::create_dataset, py::arg("did"), py::arg("metadata_json") = "{}",
             py::arg("description") = "", py::call_guard<py::gil_scoped_release>())
        .def("update_dataset", &MetaCat::update_dataset, py::arg("did"), py::arg("metadata_json"),
             py::arg("mode") = "update", py::arg("description") = "", py::call_guard<py::gil_scoped_release>())
        .def("declare_files", &MetaCat::declare_files, py::arg("dataset_did"), py::arg("files_json"),
             py::arg("dry_run") = false, py::call_guard<py::gil_scoped_release>())
        .def("update_file_meta", &MetaCat::update_file_meta, py::arg("files_json"), py::arg("metadata_json"),
             py::arg("mode") = "update", py::call_guard<py::gil_scoped_release>());

    // ---------------------------------------------------------------- AmSC helpers
    py::module_ a = m.def_submodule("amsc", "AmSC catalog metadata helpers");
    a.def("name_ok", &amsc::name_ok);
    a.def("fix_name", &amsc::fix_name);
    a.def("generate",
          [](Client &c, const std::string &directory, bool remote, const std::string &ns, const std::string &dataset,
             const std::string &extension, int nsubdirs, const std::string &bad_names, const std::string &description,
             const std::string &remote_path, bool recursive, bool sha256) {
              amsc::GenerateOptions g;
              g.namespace_name = ns;
              g.dataset = dataset;
              g.extension = extension;
              g.nsubdirs = nsubdirs;
              g.bad_names = bad_names == "fix" ? amsc::BadNames::Fix
                            : bad_names == "ignore" ? amsc::BadNames::Ignore
                                                    : amsc::BadNames::Abort;
              g.description = description;
              g.remote_path = remote_path;
              g.recursive = recursive;
              g.sha256 = sha256;
              amsc::GenerateResult r;
              {
                  py::gil_scoped_release nogil;
                  r = remote ? amsc::generate_remote(c, directory, g) : amsc::generate_local(c.config(), directory, g);
              }
              py::dict d;
              d["files_json"] = r.files_json;
              d["count"] = r.count;
              d["skipped"] = r.skipped;
              d["renamed"] = r.renamed;
              d["bad"] = r.bad;
              return d;
          },
          py::arg("client"), py::arg("directory"), py::arg("remote") = false, py::arg("namespace") = "",
          py::arg("dataset") = "", py::arg("extension") = "", py::arg("nsubdirs") = 0, py::arg("bad_names") = "abort",
          py::arg("description") = "", py::arg("remote_path") = "", py::arg("recursive") = true,
          py::arg("sha256") = true);
    a.def("generate_selection",
          [](Client &c, const std::vector<std::string> &paths, const std::string &ns, const std::string &dataset,
             const std::string &extension, int nsubdirs, const std::string &bad_names, const std::string &description,
             bool recursive, bool sha256) {
              amsc::GenerateOptions g;
              g.namespace_name = ns;
              g.dataset = dataset;
              g.extension = extension;
              g.nsubdirs = nsubdirs;
              g.bad_names = bad_names == "fix" ? amsc::BadNames::Fix
                            : bad_names == "ignore" ? amsc::BadNames::Ignore
                                                    : amsc::BadNames::Abort;
              g.description = description;
              g.recursive = recursive;
              g.sha256 = sha256;
              amsc::GenerateResult r;
              {
                  py::gil_scoped_release nogil;
                  r = amsc::generate_remote_selection(c, paths, g);
              }
              py::dict d;
              d["files_json"] = r.files_json;
              d["count"] = r.count;
              d["skipped"] = r.skipped;
              d["renamed"] = r.renamed;
              d["bad"] = r.bad;
              return d;
          },
          py::arg("client"), py::arg("paths"), py::arg("namespace") = "", py::arg("dataset") = "",
          py::arg("extension") = "", py::arg("nsubdirs") = 0, py::arg("bad_names") = "abort",
          py::arg("description") = "", py::arg("recursive") = true, py::arg("sha256") = true);
    a.def("dataset_metadata", &amsc::dataset_metadata);
    a.def("validate",
          [](const std::string &ns, const std::string &files_json, const std::string &dataset_json) {
              py::list out;
              for (const auto &p : amsc::validate(ns, files_json, dataset_json)) {
                  py::dict d;
                  d["item"] = p.item;
                  d["message"] = p.message;
                  d["fatal"] = p.fatal;
                  out.append(d);
              }
              return out;
          },
          py::arg("namespace"), py::arg("files_json"), py::arg("dataset_metadata_json") = "");

    // ---------------------------------------------------------------- globus
    py::class_<GlobusToken>(m, "GlobusToken")
        .def_readonly("resource_server", &GlobusToken::resource_server)
        .def_readonly("access_token", &GlobusToken::access_token)
        .def_readonly("scope", &GlobusToken::scope)
        .def_readonly("expires_at", &GlobusToken::expires_at)
        .def_property_readonly("seconds_left", &GlobusToken::seconds_left)
        .def_property_readonly("refreshable", [](const GlobusToken &t) { return !t.refresh_token.empty(); });
    py::class_<GlobusLoginRequest>(m, "GlobusLoginRequest")
        .def(py::init<>())
        .def_readwrite("url", &GlobusLoginRequest::url)
        .def_readwrite("verifier", &GlobusLoginRequest::verifier)
        .def_readwrite("scope", &GlobusLoginRequest::scope);
    py::class_<GlobusAuth>(m, "GlobusAuth")
        .def(py::init<const Config &>())
        .def("scope_for", &GlobusAuth::scope_for)
        .def("start_login", &GlobusAuth::start_login, py::arg("collections") = std::vector<std::string>{},
             py::arg("domain") = "")
        .def("finish_login", &GlobusAuth::finish_login, py::call_guard<py::gil_scoped_release>())
        .def("stored", &GlobusAuth::stored)
        .def("access_token", &GlobusAuth::access_token, py::call_guard<py::gil_scoped_release>())
        .def("logout", &GlobusAuth::logout)
        .def_property_readonly("token_file", &GlobusAuth::token_file);
    py::class_<AmscDataApi>(m, "AmscDataApi")
        .def(py::init<const Config &>())
        .def("health", &AmscDataApi::health, py::call_guard<py::gil_scoped_release>())
        .def("submit", &AmscDataApi::submit, py::arg("token"), py::arg("source_url"), py::arg("destination_url"),
             py::arg("label") = "", py::call_guard<py::gil_scoped_release>())
        .def("status", &AmscDataApi::status, py::call_guard<py::gil_scoped_release>())
        .def("cancel", &AmscDataApi::cancel, py::call_guard<py::gil_scoped_release>());
    m.def("globus_url", &globus_url);

    // ---------------------------------------------------------------- misc
    m.def("file_checksum", &file_checksum, py::arg("path"), py::arg("algo") = "adler32",
          py::call_guard<py::gil_scoped_release>());
    m.def("human_size", &human_size);
    m.def("human_duration", &human_duration);
}
