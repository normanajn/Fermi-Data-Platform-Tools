// config.hpp - layered configuration for libfdp.
//
// Precedence (highest first): explicit set() calls (command line)
// > environment (FDP_*) > .env file > YAML config file > built-in defaults.
//
// Every scalar setting has a dotted key ("endpoints.webdav").  The matching
// environment variable is FDP_ + the key upper-cased with '.' -> '_'
// (FDP_ENDPOINTS_WEBDAV).  Role map entries use "roles.<project>.<read|write|issuer>"
// (FDP_ROLES_DUNE_WRITE, FDP_ROLES_NOVA_ISSUER).
#pragma once

#include <fdp/export.hpp>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace fdp {

// Vault roles of one project.  issuer is the htgettoken -i name both roles
// belong to; empty means token.issuer.  The same role name can exist under
// several issuers (amsc:novaread and nova:novaread are different tokens).
struct RoleSet {
    std::string read;
    std::string write;
    std::string issuer;
    bool operator==(const RoleSet &o) const { return read == o.read && write == o.write && issuer == o.issuer; }
    bool operator!=(const RoleSet &o) const { return !(*this == o); }
};

struct FDP_API Config {
    // endpoints
    std::string webdav_url = "https://amsc.fnal.gov:2880";
    std::string xrootd_url = "root://amsc.fnal.gov";
    std::string metacat_url = "https://metacat.fnal.gov:9443/amsc_meta_prod/app";
    std::string metacat_auth_url = "https://metacat.fnal.gov:8143/auth/amsc";
    std::string amsc_data_api_url = "https://amsc-data-api.nersc.gov";

    // storage layout
    std::string base_path = "/amsc";            // namespace root on dCache
    std::string public_path = "/amsc/public";   // readable without a token
    std::string default_protocol = "webdav";    // webdav | xrootd
    std::string cwd;                            // base for relative paths; empty: base_path
                                                // (relative values are taken under base_path)

    // tokens
    std::string vault = "htvaultprod.fnal.gov";
    std::string issuer = "amsc";                // default issuer; roles.<project>.issuer overrides it
    std::string htgettoken = "htgettoken";      // executable name or path
    std::string token_dir;                      // empty: $XDG_RUNTIME_DIR or temp dir
    long min_lifetime = 300;                    // refresh when fewer seconds remain
    bool honor_env_token = true;                // use $BEARER_TOKEN / $BEARER_TOKEN_FILE
    std::string role;                           // forced role for all operations
    std::string token_file;                     // forced token file for all operations
    std::map<std::string, RoleSet> roles = {
        {"dune", {"duneread", "dunewrite", ""}},
        {"mu2e", {"mu2eread", "mu2ewrite", ""}},
        {"nova", {"novaread", "novawrite", ""}},
        {"amsc", {"amscana", "amscana", ""}},
    };

    // metacat
    std::string metacat_username;               // empty: login user name
    std::string metacat_token_file;             // empty: ~/.config/fdp/metacat_token

    // globus / AmSC data movement API.  Defaults: the public native-app
    // client and resource server used by the AmSC generate_token.py script.
    std::string globus_client_id = "57554043-6dd8-410b-8ece-cd54e9c003bb";
    std::string globus_resource_server = "08da012c-6998-46f9-9375-a6985ebe3f2b";
    std::string globus_domain;                  // session_required_single_domain, e.g. nersc.gov
    std::string globus_token_file;              // empty: ~/.config/fdp/globus_tokens.json
    std::map<std::string, std::string> globus_collections = {
        {"fdp_public", "73edb319-d876-4143-b5fc-5a47c61b0c02"},
        {"nersc", "9d6d994a-6d04-11e5-ba46-22000b92c6ec"},
    };

    // transfers
    int parallel = 4;
    int retries = 3;
    long timeout = 600;          // seconds, whole request, metadata calls only (0 = none)
    long stall_timeout = 120;    // seconds without progress before a data transfer is aborted (0 = none)
    long connect_timeout = 30;
    bool verify_checksum = true;
    std::string ca_path;         // CA directory (e.g. /etc/grid-security/certificates)
    std::string ca_file;         // CA bundle file
    bool verbose = false;

    // Files that contributed to this configuration, for diagnostics.
    std::vector<std::string> sources;

    // Load defaults < config file < .env < environment.
    // config_path: explicit file; if empty, search $FDP_CONFIG,
    // ./config/fdp.yaml, ~/.config/fdp/fdp.yaml.
    // env_file: explicit .env; if empty, $FDP_ENV_FILE, then ./.env.
    static Config load(const std::string &config_path = "", const std::string &env_file = "");

    // Built-in defaults only (for tests).
    static Config defaults() { return Config{}; }

    // Set a dotted key from a string; throws fdp::Error(Config) on unknown
    // keys or bad values.
    void set(const std::string &key, const std::string &value);
    std::string get(const std::string &key) const;
    static std::vector<std::string> keys();

    // Apply a YAML document / .env file / the process environment.
    void apply_yaml_file(const std::string &path);
    void apply_yaml_string(const std::string &text);
    void apply_env_file(const std::string &path);
    void apply_environment();

    std::string to_yaml() const;

    // Role names for a project, falling back to <project>read / <project>write;
    // issuer filled in from token.issuer when the project does not set one.
    RoleSet roles_for(const std::string &project) const;
};

// Path helpers shared by the CLI and GUIs.
FDP_API std::string home_dir();
FDP_API std::string user_config_dir();   // ~/.config/fdp (or %APPDATA%\fdp)
FDP_API std::string user_name();

}  // namespace fdp
