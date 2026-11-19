// config.cpp - layered configuration: defaults < YAML < .env < environment < set().
#include <fdp/config.hpp>
#include <fdp/error.hpp>

#include "util.hpp"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <sstream>

#if defined(_WIN32)
#  include <stdlib.h>
#else
#  include <pwd.h>
#  include <sys/stat.h>
#  include <unistd.h>
extern char **environ;
#endif

namespace fdp {

namespace {

using Setter = std::function<void(Config &, const std::string &)>;
using Getter = std::function<std::string(const Config &)>;

struct Field {
    const char *key;
    Setter set;
    Getter get;
};

Field str_field(const char *key, std::string Config::*m) {
    return {key, [m](Config &c, const std::string &v) { c.*m = v; },
            [m](const Config &c) { return c.*m; }};
}

Field long_field(const char *key, long Config::*m) {
    return {key,
            [m, key](Config &c, const std::string &v) {
                try {
                    size_t pos = 0;
                    long n = std::stol(v, &pos);
                    if (pos != v.size()) throw std::invalid_argument(v);
                    c.*m = n;
                } catch (const std::exception &) {
                    throw Error(ErrorCode::Config, std::string(key) + ": not an integer: '" + v + "'");
                }
            },
            [m](const Config &c) { return std::to_string(c.*m); }};
}

Field int_field(const char *key, int Config::*m) {
    return {key,
            [m, key](Config &c, const std::string &v) {
                try {
                    size_t pos = 0;
                    int n = std::stoi(v, &pos);
                    if (pos != v.size()) throw std::invalid_argument(v);
                    c.*m = n;
                } catch (const std::exception &) {
                    throw Error(ErrorCode::Config, std::string(key) + ": not an integer: '" + v + "'");
                }
            },
            [m](const Config &c) { return std::to_string(c.*m); }};
}

Field bool_field(const char *key, bool Config::*m) {
    return {key,
            [m, key](Config &c, const std::string &v) {
                auto b = util::parse_bool(v);
                if (!b) throw Error(ErrorCode::Config, std::string(key) + ": not a boolean: '" + v + "'");
                c.*m = *b;
            },
            [m](const Config &c) { return std::string(c.*m ? "true" : "false"); }};
}

const std::vector<Field> &fields() {
    static const std::vector<Field> f = {
        str_field("endpoints.webdav", &Config::webdav_url),
        str_field("endpoints.xrootd", &Config::xrootd_url),
        str_field("endpoints.metacat", &Config::metacat_url),
        str_field("endpoints.metacat_auth", &Config::metacat_auth_url),
        str_field("endpoints.amsc_data_api", &Config::amsc_data_api_url),
        str_field("storage.base_path", &Config::base_path),
        str_field("storage.public_path", &Config::public_path),
        str_field("storage.cwd", &Config::cwd),
        {"storage.default_protocol",
         [](Config &c, const std::string &v) {
             std::string l = util::lower(v);
             if (l != "webdav" && l != "xrootd")
                 throw Error(ErrorCode::Config, "storage.default_protocol: expected webdav or xrootd, got '" + v + "'");
             c.default_protocol = l;
         },
         [](const Config &c) { return c.default_protocol; }},
        str_field("token.vault", &Config::vault),
        str_field("token.issuer", &Config::issuer),
        str_field("token.htgettoken", &Config::htgettoken),
        str_field("token.dir", &Config::token_dir),
        long_field("token.min_lifetime", &Config::min_lifetime),
        bool_field("token.honor_env", &Config::honor_env_token),
        str_field("token.role", &Config::role),
        str_field("token.file", &Config::token_file),
        str_field("metacat.username", &Config::metacat_username),
        str_field("metacat.token_file", &Config::metacat_token_file),
        str_field("globus.client_id", &Config::globus_client_id),
        str_field("globus.resource_server", &Config::globus_resource_server),
        str_field("globus.domain", &Config::globus_domain),
        str_field("globus.token_file", &Config::globus_token_file),
        int_field("transfer.parallel", &Config::parallel),
        int_field("transfer.retries", &Config::retries),
        long_field("transfer.timeout", &Config::timeout),
        long_field("transfer.stall_timeout", &Config::stall_timeout),
        long_field("transfer.connect_timeout", &Config::connect_timeout),
        bool_field("transfer.verify_checksum", &Config::verify_checksum),
        str_field("transfer.ca_path", &Config::ca_path),
        str_field("transfer.ca_file", &Config::ca_file),
        bool_field("transfer.verbose", &Config::verbose),
    };
    return f;
}

const Field *find_field(const std::string &key) {
    for (const auto &f : fields())
        if (key == f.key) return &f;
    return nullptr;
}

// FDP_ENDPOINTS_WEBDAV -> endpoints.webdav, using the known key list so that
// keys containing '_' (endpoints.metacat_auth) map back unambiguously.
std::string env_to_key(const std::string &name) {
    if (name.rfind("FDP_", 0) != 0) return "";
    std::string rest = util::lower(name.substr(4));
    for (const auto &f : fields()) {
        std::string k = f.key;
        std::replace(k.begin(), k.end(), '.', '_');
        if (k == rest) return f.key;
    }
    // roles.<project>.<read|write|issuer>; project may itself contain '_'.
    if (rest.rfind("roles_", 0) == 0) {
        auto pos = rest.rfind('_');
        std::string what = rest.substr(pos + 1);
        std::string project = rest.substr(6, pos - 6);
        if (!project.empty() && (what == "read" || what == "write" || what == "issuer"))
            return "roles." + project + "." + what;
    }
    if (rest.rfind("globus_collections_", 0) == 0 && rest.size() > 19)
        return "globus.collections." + rest.substr(19);
    return "";
}

void walk_yaml(Config &c, const YAML::Node &node, const std::string &prefix, const std::string &origin) {
    if (node.IsMap()) {
        for (const auto &kv : node) {
            std::string key = kv.first.as<std::string>();
            walk_yaml(c, kv.second, prefix.empty() ? key : prefix + "." + key, origin);
        }
    } else if (node.IsScalar()) {
        c.set(prefix, node.as<std::string>());
    } else if (node.IsNull()) {
        c.set(prefix, "");
    } else {
        throw Error(ErrorCode::Config, origin + ": " + prefix + ": lists are not supported here");
    }
}

}  // namespace

void Config::set(const std::string &key, const std::string &value) {
    if (const Field *f = find_field(key)) {
        f->set(*this, value);
        return;
    }
    // roles.<project>.<read|write|issuer>
    if (key.rfind("roles.", 0) == 0) {
        auto pos = key.rfind('.');
        std::string project = key.substr(6, pos - 6);
        std::string what = key.substr(pos + 1);
        if (pos > 6 && !project.empty() && (what == "read" || what == "write" || what == "issuer")) {
            // ':' separates issuer and role in ISSUER:ROLE references.
            if (value.find(':') != std::string::npos)
                throw Error(ErrorCode::Config, key + ": invalid name '" + value + "'");
            auto &rs = roles[project];
            (what == "read" ? rs.read : what == "write" ? rs.write : rs.issuer) = value;
            return;
        }
    }
    if (key.rfind("globus.collections.", 0) == 0 && key.size() > 19) {
        if (value.empty())
            globus_collections.erase(key.substr(19));
        else
            globus_collections[key.substr(19)] = value;
        return;
    }
    throw Error(ErrorCode::Config, "unknown configuration key '" + key + "'");
}

std::string Config::get(const std::string &key) const {
    if (const Field *f = find_field(key)) return f->get(*this);
    if (key.rfind("roles.", 0) == 0) {
        auto pos = key.rfind('.');
        std::string project = key.substr(6, pos - 6);
        std::string what = key.substr(pos + 1);
        RoleSet rs = roles_for(project);
        if (what == "read") return rs.read;
        if (what == "write") return rs.write;
        if (what == "issuer") return rs.issuer;
    }
    if (key.rfind("globus.collections.", 0) == 0) {
        auto it = globus_collections.find(key.substr(19));
        return it == globus_collections.end() ? "" : it->second;
    }
    throw Error(ErrorCode::Config, "unknown configuration key '" + key + "'");
}

std::vector<std::string> Config::keys() {
    std::vector<std::string> out;
    for (const auto &f : fields()) out.emplace_back(f.key);
    return out;
}

RoleSet Config::roles_for(const std::string &project) const {
    RoleSet rs;
    auto it = roles.find(project);
    if (it != roles.end()) rs = it->second;
    if (rs.read.empty()) rs.read = project + "read";
    if (rs.write.empty()) rs.write = project + "write";
    if (rs.issuer.empty()) rs.issuer = issuer;
    return rs;
}

void Config::apply_yaml_string(const std::string &text) {
    YAML::Node root;
    try {
        root = YAML::Load(text);
    } catch (const YAML::Exception &e) {
        throw Error(ErrorCode::Config, std::string("YAML parse error: ") + e.what());
    }
    if (root.IsNull()) return;
    if (!root.IsMap()) throw Error(ErrorCode::Config, "configuration must be a YAML mapping");
    walk_yaml(*this, root, "", "<yaml>");
}

void Config::apply_yaml_file(const std::string &path) {
    YAML::Node root;
    try {
        root = YAML::LoadFile(path);
    } catch (const YAML::BadFile &) {
        throw Error(ErrorCode::Config, "cannot read configuration file " + path);
    } catch (const YAML::Exception &e) {
        throw Error(ErrorCode::Config, path + ": " + e.what());
    }
    if (!root.IsNull()) {
        if (!root.IsMap()) throw Error(ErrorCode::Config, path + ": configuration must be a YAML mapping");
        walk_yaml(*this, root, "", path);
    }
    sources.push_back(path);
}

void Config::apply_env_file(const std::string &path) {
    std::ifstream in(path);
    if (!in) throw Error(ErrorCode::Config, "cannot read env file " + path);
    std::string line;
    int lineno = 0;
    while (std::getline(in, line)) {
        ++lineno;
        line = util::trim(line);
        if (line.empty() || line[0] == '#') continue;
        if (line.rfind("export ", 0) == 0) line = util::trim(line.substr(7));
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string name = util::trim(line.substr(0, eq));
        std::string value = util::trim(line.substr(eq + 1));
        if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
            value = value.substr(1, value.size() - 2);
        std::string key = env_to_key(name);
        if (key.empty()) continue;
        try {
            set(key, value);
        } catch (const Error &e) {
            throw Error(ErrorCode::Config, path + ":" + std::to_string(lineno) + ": " + e.what());
        }
    }
    sources.push_back(path);
}

void Config::apply_environment() {
    std::vector<std::pair<std::string, std::string>> vars;
#if defined(_WIN32)
    char **env = _environ;
#else
    char **env = environ;
#endif
    for (char **e = env; e && *e; ++e) {
        std::string kv = *e;
        auto eq = kv.find('=');
        if (eq == std::string::npos) continue;
        vars.emplace_back(kv.substr(0, eq), kv.substr(eq + 1));
    }
    std::sort(vars.begin(), vars.end());
    for (const auto &[name, value] : vars) {
        std::string key = env_to_key(name);
        if (key.empty()) continue;
        try {
            set(key, value);
        } catch (const Error &e) {
            throw Error(ErrorCode::Config, "environment " + name + ": " + e.what());
        }
    }
}

namespace {

// ./config/fdp.yaml and ./.env are found by looking in the current
// directory; they can set token.htgettoken (executed) and the endpoints that
// receive tokens, so in someone else's directory they must not be used.
// Files named explicitly (--config, $FDP_CONFIG, --env-file, $FDP_ENV_FILE)
// are trusted.
void check_cwd_file_owner(const std::string &path) {
#if !defined(_WIN32)
    struct stat st;
    if (stat(path.c_str(), &st) == 0 && st.st_uid != getuid() && st.st_uid != 0)
        throw Error(ErrorCode::Config, "./" + path + " belongs to another user (uid " + std::to_string(st.st_uid) +
                                           "); not read.  Name it with --config / --env-file if you trust it");
#else
    (void)path;
#endif
}

}  // namespace

Config Config::load(const std::string &config_path, const std::string &env_file) {
    Config c;
    std::string path = config_path;
    if (path.empty()) path = util::getenv_str("FDP_CONFIG");
    if (!path.empty()) {
        c.apply_yaml_file(path);
    } else {
        for (const std::string &candidate : {std::string("config/fdp.yaml"), user_config_dir() + "/fdp.yaml"}) {
            if (util::is_file(candidate)) {
                if (candidate == "config/fdp.yaml") check_cwd_file_owner(candidate);
                c.apply_yaml_file(candidate);
                break;
            }
        }
    }
    std::string envf = env_file;
    if (envf.empty()) envf = util::getenv_str("FDP_ENV_FILE");
    if (!envf.empty())
        c.apply_env_file(envf);
    else if (util::is_file(".env")) {
        check_cwd_file_owner(".env");
        c.apply_env_file(".env");
    }
    c.apply_environment();
    return c;
}

std::string Config::to_yaml() const {
    YAML::Emitter out;
    out << YAML::BeginMap;
    std::string current;
    // Group the flat keys by their first component.
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> groups;
    std::vector<std::string> order;
    for (const auto &f : fields()) {
        std::string k = f.key;
        auto dot = k.find('.');
        std::string g = k.substr(0, dot);
        if (!groups.count(g)) order.push_back(g);
        groups[g].emplace_back(k.substr(dot + 1), f.get(*this));
    }
    for (const auto &g : order) {
        out << YAML::Key << g << YAML::Value << YAML::BeginMap;
        for (const auto &[k, v] : groups[g]) out << YAML::Key << k << YAML::Value << v;
        if (g == "globus") {
            out << YAML::Key << "collections" << YAML::Value << YAML::BeginMap;
            for (const auto &[n, id] : globus_collections) out << YAML::Key << n << YAML::Value << id;
            out << YAML::EndMap;
        }
        out << YAML::EndMap;
    }
    out << YAML::Key << "roles" << YAML::Value << YAML::BeginMap;
    for (const auto &[project, rs] : roles) {
        out << YAML::Key << project << YAML::Value << YAML::Flow << YAML::BeginMap
            << YAML::Key << "read" << YAML::Value << rs.read
            << YAML::Key << "write" << YAML::Value << rs.write;
        if (!rs.issuer.empty()) out << YAML::Key << "issuer" << YAML::Value << rs.issuer;
        out << YAML::EndMap;
    }
    out << YAML::EndMap;
    out << YAML::EndMap;
    return std::string(out.c_str()) + "\n";
}

std::string home_dir() {
    std::string h = util::getenv_str("HOME");
#if defined(_WIN32)
    if (h.empty()) h = util::getenv_str("USERPROFILE");
#else
    if (h.empty()) {
        if (const passwd *pw = getpwuid(getuid())) h = pw->pw_dir;
    }
#endif
    return h;
}

std::string user_config_dir() {
#if defined(_WIN32)
    std::string a = util::getenv_str("APPDATA");
    if (!a.empty()) return a + "\\fdp";
#endif
    std::string x = util::getenv_str("XDG_CONFIG_HOME");
    if (!x.empty()) return x + "/fdp";
    return home_dir() + "/.config/fdp";
}

std::string user_name() {
    std::string u = util::getenv_str("USER");
    if (u.empty()) u = util::getenv_str("USERNAME");
#if !defined(_WIN32)
    if (u.empty()) {
        if (const passwd *pw = getpwuid(getuid())) u = pw->pw_name;
    }
#endif
    return u;
}

}  // namespace fdp
