// tpc.hpp - WebDAV third-party copy (HTTP COPY) between dCache instances.
#pragma once

#include <fdp/client.hpp>
#include <fdp/export.hpp>

#include <string>

namespace fdp {

struct TpcOptions {
    enum class Mode { Pull, Push };
    Mode mode = Mode::Pull;
    // Token for the endpoint that is not on FDP (e.g. fndcadoor.fnal.gov).
    // Empty issuer: the FDP project name of the FDP side (dune, mu2e, ...).
    std::string other_issuer;
    std::string other_role;
    std::string other_token_file;     // use this token as is instead
    ProgressCallback progress;
    std::atomic<bool> *cancel = nullptr;
};

// Copy source -> destination where one side is on FDP and the other is a
// WebDAV URL.  Pull: the FDP door fetches from the source.  Push: the source
// door sends to FDP.  Reproduces the curl commands in the FDP documentation
// (Secure-Redirection, X-No-Delegate, Credential: none,
// TransferHeaderAuthorization).  Returns the transferred item.
FDP_API TransferItem third_party_copy(Client &client, const std::string &source, const std::string &destination,
                                      const TpcOptions &opts);

// Parse a dCache perf-marker stream; returns bytes transferred so far and
// sets status to "success: ..." / "failure: ..." when present (internal,
// exposed for tests).
FDP_API std::int64_t parse_perf_markers(const std::string &text, std::string &status);

}  // namespace fdp
