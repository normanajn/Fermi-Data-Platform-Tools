// diag.hpp - connectivity and token diagnostics (fdp-diag, GUI status pages).
#pragma once

#include <fdp/client.hpp>
#include <fdp/export.hpp>

#include <string>
#include <vector>

namespace fdp {

enum class CheckStatus { Ok, Warn, Fail, Skip };

struct Check {
    std::string name;
    CheckStatus status = CheckStatus::Ok;
    std::string detail;
    double seconds = 0;
};

FDP_API const char *check_status_name(CheckStatus s) noexcept;

// Run the standard checks: configuration, htgettoken, WebDAV, XRootD,
// MetaCat, AmSC data API, server clock skew, cached tokens, and (if path is
// non-empty) which role a read/write of path needs and whether the cached
// token's scopes cover it.  Never throws for check failures.
FDP_API std::vector<Check> run_diagnostics(Client &client, const std::string &path = "");

FDP_API std::string checks_to_json(const std::vector<Check> &checks);

}  // namespace fdp
