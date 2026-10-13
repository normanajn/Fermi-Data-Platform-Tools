// cadir.hpp - CA certificate directory for XRootD TLS (internal).
#pragma once

#include <fdp/config.hpp>

#include <string>

namespace fdp {

// Make sure XrdCl can verify TLS servers: if $X509_CERT_DIR is unset and
// /etc/grid-security/certificates does not exist, point X509_CERT_DIR at
// transfer.ca_path, or at a hashed directory generated once from the system
// CA bundle (~/.cache/fdp/certificates).  Returns the directory in use ("" if
// none could be prepared).  Thread-safe; does its work once per process.
std::string ensure_x509_cert_dir(const Config &config);

}  // namespace fdp
