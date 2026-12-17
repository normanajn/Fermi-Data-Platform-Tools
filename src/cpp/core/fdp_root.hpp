// fdp_root.hpp - the root CA of the FDP storage servers (internal, exported for
// the unit tests).
//
// amsc.fnal.gov and its pool nodes have certificates below "emSign Root CA -
// G1".  Mozilla, Apple and RHEL trust that root, Ubuntu's ca-certificates does
// not contain it.  libfdp brings it along and accepts it in addition to the
// system's CAs, only for requests to endpoints.webdav (D66).
#pragma once

#include <fdp/config.hpp>
#include <fdp/export.hpp>

#include <string>

namespace fdp {

FDP_API extern const char *const kFdpRootPem;

// True if a request to url may also use kFdpRootPem: it goes to the configured
// WebDAV endpoint over https and the user has not chosen CAs (transfer.ca_*).
// A redirect of such a request, to a dCache pool node, is covered as well.
FDP_API bool fdp_root_applies(const Config &config, const std::string &url);

}  // namespace fdp
