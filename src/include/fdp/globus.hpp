// globus.hpp - Globus Auth (OAuth2 native app + PKCE) and the AmSC data movement API.
#pragma once

#include <fdp/config.hpp>
#include <fdp/export.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace fdp {

struct FDP_API GlobusToken {
    std::string resource_server;
    std::string access_token;
    std::string refresh_token;
    std::string scope;
    std::int64_t expires_at = 0;
    std::int64_t seconds_left() const;
};

struct GlobusLoginRequest {
    std::string url;            // open in a browser; the page shows an authorization code
    std::string verifier;       // PKCE code verifier, needed by finish_login()
    std::string scope;
};

class FDP_API GlobusAuth {
public:
    explicit GlobusAuth(const Config &config);

    // Scope for the AmSC API with the transfer scope and the data_access
    // consents of the given mapped collections (UUIDs or configured names).
    std::string scope_for(const std::vector<std::string> &collections) const;

    GlobusLoginRequest start_login(const std::vector<std::string> &collections, const std::string &domain = "") const;
    GlobusToken finish_login(const GlobusLoginRequest &req, const std::string &auth_code);

    std::optional<GlobusToken> stored() const;
    // Access token for the AmSC API, refreshed when fewer than 300 s remain.
    // Order: $GLOBUS_ACCESS_TOKEN, then the stored (refreshed) token.
    std::string access_token();
    bool logout();

    const std::string &token_file() const { return token_file_; }

private:
    GlobusToken token_request(const std::string &form);
    void save(const GlobusToken &t) const;

    Config config_;
    std::string token_file_;
};

// Resolve "NAME:/path", "UUID:/path" or "globus://UUID/path" to a globus:// URL.
FDP_API std::string globus_url(const Config &config, const std::string &spec);

class FDP_API AmscDataApi {
public:
    explicit AmscDataApi(const Config &config);
    std::string health();
    // Returns the API's JSON (contains transfer_uuid).
    std::string submit(const std::string &token, const std::string &source_url, const std::string &destination_url,
                       const std::string &label);
    std::string status(const std::string &token, const std::string &transfer_uuid);
    std::string cancel(const std::string &token, const std::string &transfer_uuid);

private:
    Config config_;
};

}  // namespace fdp
