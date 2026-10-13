// cadir.cpp - CA certificate directory for XRootD TLS.
#include "cadir.hpp"

#include "util.hpp"

#include <openssl/pem.h>
#include <openssl/x509.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <mutex>

namespace fs = std::filesystem;

namespace fdp {

namespace {

void set_env(const char *name, const std::string &value) {
#if defined(_WIN32)
    _putenv_s(name, value.c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}

std::string cache_dir() {
#if defined(_WIN32)
    std::string base = util::getenv_str("LOCALAPPDATA");
    if (!base.empty()) return base + "\\fdp\\certificates";
#endif
    std::string x = util::getenv_str("XDG_CACHE_HOME");
    return (x.empty() ? home_dir() + "/.cache" : x) + "/fdp/certificates";
}

// Split a PEM bundle into OpenSSL-hashed files (<subject hash>.<n>).
int write_hashed(const std::string &bundle, const std::string &dir) {
    FILE *f = std::fopen(bundle.c_str(), "r");
    if (!f) return 0;
    util::make_dirs(dir);
    std::map<unsigned long, int> seen;
    int n = 0;
    while (X509 *x = PEM_read_X509(f, nullptr, nullptr, nullptr)) {
        unsigned long h = X509_subject_name_hash(x);
        char name[32];
        std::snprintf(name, sizeof name, "%08lx.%d", h, seen[h]++);
        std::string path = util::join_path(dir, name);
        if (FILE *o = std::fopen(path.c_str(), "w")) {
            PEM_write_X509(o, x);
            std::fclose(o);
            ++n;
        }
        X509_free(x);
    }
    std::fclose(f);
    return n;
}

}  // namespace

std::string ensure_x509_cert_dir(const Config &config) {
    static std::once_flag once;
    static std::string result;
    std::call_once(once, [&] {
        std::string env = util::getenv_str("X509_CERT_DIR");
        if (!env.empty()) {
            result = env;
            return;
        }
        if (!config.ca_path.empty()) {
            set_env("X509_CERT_DIR", config.ca_path);
            result = config.ca_path;
            return;
        }
        if (util::is_dir("/etc/grid-security/certificates")) {
            result = "/etc/grid-security/certificates";
            return;
        }
        std::string dir = cache_dir();
        std::error_code ec;
        bool populated = util::is_dir(dir) && !fs::is_empty(dir, ec);
        if (!populated) {
            std::vector<std::string> bundles;
            if (!config.ca_file.empty()) bundles.push_back(config.ca_file);
            for (const char *b : {"/etc/ssl/cert.pem", "/opt/homebrew/etc/ca-certificates/cert.pem",
                                  "/usr/local/etc/ca-certificates/cert.pem", "/etc/pki/tls/certs/ca-bundle.crt",
                                  "/etc/ssl/certs/ca-certificates.crt"})
                bundles.emplace_back(b);
            for (const auto &b : bundles) {
                if (util::is_file(b) && write_hashed(b, dir) > 0) {
                    populated = true;
                    break;
                }
            }
        }
        if (populated) {
            set_env("X509_CERT_DIR", dir);
            result = dir;
        }
    });
    return result;
}

}  // namespace fdp
