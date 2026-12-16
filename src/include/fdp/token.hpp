// token.hpp - WLCG/SciToken bearer tokens obtained through htgettoken.
//
// libfdp never talks to vault itself.  It runs the htgettoken executable with
// a per-(issuer, role) output file, then reads and decodes the JWT.  The
// signature is not verified locally (the storage and MetaCat servers do that);
// decoding is only used for expiry, scope and diagnostics.
#pragma once

#include <fdp/config.hpp>
#include <fdp/export.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace fdp {

enum class Access { Read, Write };

// A token is identified by (issuer, role): the same role name can exist
// under several issuers (amsc:novaread vs nova:novaread), and each pair has
// its own cache file.  Text form: "ISSUER:ROLE" (TokenManager::spec parses it).
struct TokenSpec {
    std::string issuer;   // htgettoken -i
    std::string role;     // htgettoken -r (empty: issuer default role)
    bool operator<(const TokenSpec &o) const {
        return issuer < o.issuer || (issuer == o.issuer && role < o.role);
    }
    bool operator==(const TokenSpec &o) const { return issuer == o.issuer && role == o.role; }
    // "amsc:novaread"; "amsc:" for the issuer's default role.
    std::string str() const { return issuer + ":" + role; }
};

struct FDP_API TokenInfo {
    std::string raw;                 // encoded JWT
    std::string source;              // file or environment variable it came from
    std::string role;                // vault role: from the fdp_bt_* file name, else
                                     // inferred from wlcg.groups (empty: unknown/default)
    std::string subject;
    std::string issuer;              // "iss" claim (URL)
    std::string issuer_alias;        // htgettoken -i name it belongs to: from the fdp_bt_*
                                     // file name, else the first wlcg.groups component
                                     // (/amsc/duneread -> amsc); empty: unknown
    std::vector<std::string> audience;
    std::vector<std::string> scopes; // "scope" claim split on spaces
    std::vector<std::string> groups; // "wlcg.groups"
    std::string username;            // "preferred_username" if present
    std::int64_t issued_at = 0;
    std::int64_t not_before = 0;
    std::int64_t expires = 0;

    std::int64_t seconds_left() const;
    bool expired() const { return seconds_left() <= 0; }

    // "ISSUER:ROLE" when the issuer is known, else the bare role (resolved
    // through the roles map when passed back to TokenManager::spec).
    std::string ref() const { return issuer_alias.empty() ? role : issuer_alias + ":" + role; }

    // WLCG storage scope check.  path is absolute in the storage namespace
    // (/amsc/dune/x); base_path is the issuer's prefix (/amsc), which token
    // scopes are usually expressed relative to.  Returns true when a
    // storage.read (Read) or storage.create/storage.modify (Write) scope
    // covers the path, or when the token carries no storage scopes at all
    // (group-based tokens), in which case the server decides.
    bool allows(Access access, const std::string &path, const std::string &base_path) const;
    bool has_storage_scopes() const;

    std::string to_json() const;     // decoded claims summary, no raw token
};

// Decode a JWT payload (no signature check).  Throws Error(Auth) when the
// text is not a JWT.
FDP_API TokenInfo decode_token(const std::string &jwt);

// Vault role of a token from its wlcg.groups claim: the group
// "/<issuer>/<role>" (htgettoken -i ISSUER -r ROLE gives e.g.
// ["/amsc/novaendwrite", "/amsc"]), else the last component of the first
// two-level group.  Empty for issuer-default tokens.
FDP_API std::string infer_role(const TokenInfo &info, const std::string &issuer);
// The issuer alias that infer_role's group belongs to ("amsc" for
// /amsc/duneread); empty when no group identifies one.
FDP_API std::string infer_issuer_alias(const TokenInfo &info, const std::string &issuer);

// The token for_path() would send for an operation, decided without running
// htgettoken (TokenManager::choose).
struct FDP_API TokenChoice {
    std::string role;                // role asked for by -r / the roles map ("" = anonymous)
    std::string issuer;              // issuer of that role (htgettoken -i); "" when anonymous
    std::optional<TokenInfo> token;  // token that would be sent now (none: anonymous or fetch)
    // anonymous: no token (public WebDAV read); override: token.file /
    // $BEARER_TOKEN / $BEARER_TOKEN_FILE; forced: the -r role's cached token;
    // mapped: the roles-map role's cached token; scope: another token on disk
    // whose storage scopes cover the path; cached: below min_lifetime but
    // still valid, fetching disabled; fetch: htgettoken would run for role;
    // missing: no token and fetching disabled (the operation fails).
    std::string reason;
    bool covers = false;             // token's storage scopes allow the access (or it has none)

    // "ISSUER:ROLE" asked for; "" when anonymous.
    std::string ref() const { return role.empty() ? std::string() : issuer + ":" + role; }

    // One line for people: "amsc:novaendwrite, 1h05m left, /tmp/bt_u503 (storage
    // scope covers the path; map wants amsc:novaendread)".
    std::string summary() const;
    std::string to_json() const;
};

class FDP_API TokenManager {
public:
    using OutputCallback = std::function<void(const std::string &line)>;

    explicit TokenManager(const Config &config);

    // Role that should be used for path+access, according to the role map.
    // Returns an empty string for reads under the public path (no token)
    // unless anonymous_ok is false (the dCache xrootd door authenticates
    // every request), in which case the project's read role is used, or the
    // "amsc" project's read role when the path names no project.
    std::string role_for(const std::string &path, Access access, bool anonymous_ok = true) const;
    // The same decision with the issuer: roles.<project>.issuer, else
    // token.issuer; a forced role (token.role) is parsed with spec().
    // An empty role means anonymous.
    TokenSpec spec_for(const std::string &path, Access access, bool anonymous_ok = true) const;

    // Project component of a storage path: /amsc/dune/x -> "dune",
    // /amsc/public/dune/x -> "dune".  Empty when it cannot be determined.
    std::string project_of(const std::string &path) const;

    // File in which the token for spec is kept.
    std::string token_file(const TokenSpec &spec) const;

    // Read and decode the cached token for spec, if any (expired or not).
    // When libfdp's own file for the role is missing or below min_lifetime,
    // a discovered token of the same role with a longer lifetime is used
    // (e.g. one written by a plain "htgettoken -r ROLE" to bt_u<uid>).
    std::optional<TokenInfo> cached(const TokenSpec &spec) const;

    // Token from the environment / forced token file, if configured.
    std::optional<TokenInfo> override_token() const;

    // Every bearer token of the current user found on disk, expired or not:
    // fdp_bt_u<uid>_<issuer>_<role> (libfdp's own files) and htgettoken's
    // default bt_u<uid> plus bt_u<uid>-* / bt_u<uid>_* / bt_u<uid>.* in
    // token.dir if set, else $XDG_RUNTIME_DIR, the temporary directory and
    // /tmp, and the
    // files named by $BEARER_TOKEN_FILE and token.file.  Only regular files
    // owned by the user that decode as JWTs are returned; role is set from
    // the file name or wlcg.groups.  Sorted by role, longest lifetime first.
    std::vector<TokenInfo> discover() const;

    // Return a token with at least min_lifetime seconds left, running
    // htgettoken when necessary.  interactive=false passes --nooidc so no
    // browser flow is started (Kerberos / existing vault token only).
    // headless=true passes --headless (device URL printed, no browser
    // launched) - used by the GUIs, which show the URL themselves.
    // force=true (GUI Renew, fdp-token get --force / refresh) returns a newly
    // issued token with the full lifetime: htgettoken gets --minsecs = the
    // token lifetime (exp - iat) - 60 s, so vault cannot hand back its
    // cached, partly used token.
    TokenInfo get(const TokenSpec &spec, bool interactive = true, bool force = false,
                  bool headless = false);

    // Convenience: token needed for an operation on path (empty optional for
    // public reads).  Honors the config's forced role / token file and the
    // environment override.  Uses the interactive/headless mode set below.
    std::optional<TokenInfo> for_path(const std::string &path, Access access, bool anonymous_ok = true);

    // The decision for_path() makes, without fetching: which token (and why)
    // would be used for path+access now.  Reads local files only; used for
    // GUI tooltips and fdp-token which.
    TokenChoice choose(const std::string &path, Access access, bool anonymous_ok = true) const;

    // How for_path() runs htgettoken when a token must be fetched:
    // interactive=false never starts a browser login; headless=true prints
    // the device URL instead of opening a browser (GUIs).
    // allow_fetch=false: never run htgettoken, use cached tokens only
    // (diagnostics).
    void set_login_mode(bool interactive, bool headless, bool allow_fetch = true) {
        interactive_.store(interactive);
        headless_.store(headless);
        allow_fetch_.store(allow_fetch);
    }

    // Remove the cached token file for spec.  Returns true if one existed.
    bool destroy(const TokenSpec &spec);

    // Locate the htgettoken executable (config value, PATH).  Empty if not found.
    std::string htgettoken_path() const;

    // Receives htgettoken's output lines (stdout+stderr merged).  When unset,
    // htgettoken inherits the caller's terminal.
    void set_output_callback(OutputCallback cb) {
        // The old callback is destroyed after the lock is released: its
        // destructor may wait for the Python GIL.
        std::lock_guard<std::mutex> lock(output_mutex_);
        output_.swap(cb);
    }

    // Take over another manager's login mode and output callback
    // (Client::reconfigure: a new configuration must not reset them).
    void adopt_settings(TokenManager &from) {
        set_login_mode(from.interactive_.load(), from.headless_.load(), from.allow_fetch_.load());
        OutputCallback cb;
        {
            std::lock_guard<std::mutex> lock(from.output_mutex_);
            cb = from.output_;
        }
        set_output_callback(std::move(cb));
    }

    // Spec from a role reference: "ISSUER:ROLE" names both (":ROLE" and
    // "ISSUER:" use token.issuer / the default role).  A bare "ROLE" takes
    // the issuer the roles map gives it when every project that lists the
    // role agrees on one, else token.issuer; when projects with different
    // issuers list it, Error(Usage) asks for ISSUER:ROLE.
    TokenSpec spec(const std::string &ref) const;

    // token.issuer plus every roles.<project>.issuer, sorted, no duplicates.
    std::vector<std::string> issuers() const;

    const Config &config() const { return config_; }

private:
    Config config_;
    // $BEARER_TOKEN / $BEARER_TOKEN_FILE as they were when the manager was
    // created: the XRootD backend sets BEARER_TOKEN_FILE itself for the ztn
    // plugin, which must not turn into a user override.
    std::string env_token_;
    std::string env_token_file_;
    OutputCallback output_;
    std::mutex output_mutex_;               // guards output_ only
    std::atomic<bool> interactive_{true};
    std::atomic<bool> headless_{false};
    std::atomic<bool> allow_fetch_{true};
    mutable std::mutex mutex_;              // serialises htgettoken runs
};

}  // namespace fdp
