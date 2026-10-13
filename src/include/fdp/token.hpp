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

struct TokenSpec {
    std::string issuer;   // htgettoken -i
    std::string role;     // htgettoken -r (empty: issuer default role)
    bool operator<(const TokenSpec &o) const {
        return issuer < o.issuer || (issuer == o.issuer && role < o.role);
    }
};

struct FDP_API TokenInfo {
    std::string raw;                 // encoded JWT
    std::string source;              // file or environment variable it came from
    std::string subject;
    std::string issuer;              // "iss" claim (URL)
    std::vector<std::string> audience;
    std::vector<std::string> scopes; // "scope" claim split on spaces
    std::vector<std::string> groups; // "wlcg.groups"
    std::string username;            // "preferred_username" if present
    std::int64_t issued_at = 0;
    std::int64_t not_before = 0;
    std::int64_t expires = 0;

    std::int64_t seconds_left() const;
    bool expired() const { return seconds_left() <= 0; }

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

    // Project component of a storage path: /amsc/dune/x -> "dune",
    // /amsc/public/dune/x -> "dune".  Empty when it cannot be determined.
    std::string project_of(const std::string &path) const;

    // File in which the token for spec is kept.
    std::string token_file(const TokenSpec &spec) const;

    // Read and decode the cached token for spec, if any (expired or not).
    std::optional<TokenInfo> cached(const TokenSpec &spec) const;

    // Token from the environment / forced token file, if configured.
    std::optional<TokenInfo> override_token() const;

    // Return a token with at least min_lifetime seconds left, running
    // htgettoken when necessary.  interactive=false passes --nooidc so no
    // browser flow is started (Kerberos / existing vault token only).
    // headless=true passes --headless (device URL printed, no browser
    // launched) - used by the GUIs, which show the URL themselves.
    TokenInfo get(const TokenSpec &spec, bool interactive = true, bool force = false,
                  bool headless = false);

    // Convenience: token needed for an operation on path (empty optional for
    // public reads).  Honors the config's forced role / token file and the
    // environment override.  Uses the interactive/headless mode set below.
    std::optional<TokenInfo> for_path(const std::string &path, Access access, bool anonymous_ok = true);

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
        std::lock_guard<std::mutex> lock(output_mutex_);
        output_ = std::move(cb);
    }

    // Spec for a bare role name using the configured issuer.
    TokenSpec spec(const std::string &role) const { return {config_.issuer, role}; }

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
