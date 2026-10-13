// checksum.hpp - adler32 (dCache native) and sha256 (AmSC metadata) checksums.
#pragma once

#include <fdp/export.hpp>

#include <cstdint>
#include <memory>
#include <string>

namespace fdp {

class FDP_API Adler32 {
public:
    void update(const void *data, size_t n);
    std::uint32_t value() const { return (b_ << 16) | a_; }
    std::string hex() const;      // 8 lower-case hex digits, as dCache reports it

private:
    std::uint32_t a_ = 1, b_ = 0;
};

class FDP_API Sha256 {
public:
    Sha256();
    ~Sha256();
    Sha256(const Sha256 &) = delete;
    Sha256 &operator=(const Sha256 &) = delete;
    void update(const void *data, size_t n);
    std::string hex();            // finalises; 64 lower-case hex digits

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Checksums of a local file.  algo: "adler32" or "sha256".
FDP_API std::string file_checksum(const std::string &path, const std::string &algo);

// Parse an RFC 3230 Digest header ("adler32=0a1b2c3d,sha-256=<base64>") and
// return the hex value for algo ("adler32" or "sha256"), or "" if absent.
FDP_API std::string digest_header_value(const std::string &header, const std::string &algo);

}  // namespace fdp
