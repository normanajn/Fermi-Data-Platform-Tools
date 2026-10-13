// checksum.cpp - adler32 and sha256.
#include <fdp/checksum.hpp>
#include <fdp/error.hpp>

#include "util.hpp"

#include <openssl/evp.h>

#include <cstdio>
#include <vector>

namespace fdp {

void Adler32::update(const void *data, size_t n) {
    constexpr std::uint32_t MOD = 65521;
    constexpr size_t NMAX = 5552;   // largest n with no 32-bit overflow before the modulo
    const auto *p = static_cast<const unsigned char *>(data);
    while (n > 0) {
        size_t k = n < NMAX ? n : NMAX;
        n -= k;
        while (k--) {
            a_ += *p++;
            b_ += a_;
        }
        a_ %= MOD;
        b_ %= MOD;
    }
}

std::string Adler32::hex() const {
    char buf[9];
    std::snprintf(buf, sizeof buf, "%08x", value());
    return buf;
}

struct Sha256::Impl {
    EVP_MD_CTX *ctx = nullptr;
};

Sha256::Sha256() : impl_(new Impl) {
    impl_->ctx = EVP_MD_CTX_new();
    if (!impl_->ctx || EVP_DigestInit_ex(impl_->ctx, EVP_sha256(), nullptr) != 1)
        throw Error(ErrorCode::Generic, "OpenSSL sha256 initialisation failed");
}

Sha256::~Sha256() {
    if (impl_ && impl_->ctx) EVP_MD_CTX_free(impl_->ctx);
}

void Sha256::update(const void *data, size_t n) { EVP_DigestUpdate(impl_->ctx, data, n); }

std::string Sha256::hex() {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    EVP_DigestFinal_ex(impl_->ctx, md, &len);
    return util::hex(md, len);
}

std::string file_checksum(const std::string &path, const std::string &algo) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) throw Error(ErrorCode::NotFound, "cannot open " + path);
    std::vector<char> buf(1 << 20);
    Adler32 a;
    std::unique_ptr<Sha256> s;
    bool sha = algo == "sha256" || algo == "sha-256";
    if (!sha && algo != "adler32") {
        std::fclose(f);
        throw Error(ErrorCode::Unsupported, "unsupported checksum algorithm " + algo);
    }
    if (sha) s = std::make_unique<Sha256>();
    size_t n;
    while ((n = std::fread(buf.data(), 1, buf.size(), f)) > 0) {
        if (sha) s->update(buf.data(), n);
        else a.update(buf.data(), n);
    }
    bool err = std::ferror(f) != 0;
    std::fclose(f);
    if (err) throw Error(ErrorCode::Generic, "read error on " + path);
    return sha ? s->hex() : a.hex();
}

std::string digest_header_value(const std::string &header, const std::string &algo) {
    for (const auto &part : util::split(header, ',')) {
        auto eq = part.find('=');
        if (eq == std::string::npos) continue;
        std::string name = util::lower(util::trim(part.substr(0, eq)));
        std::string value = util::trim(part.substr(eq + 1));
        if (algo == "adler32" && name == "adler32") {
            // dCache sends 8 hex digits; normalise case and zero padding.
            std::string v = util::lower(value);
            while (v.size() < 8) v = "0" + v;
            return v;
        }
        if ((algo == "sha256" || algo == "sha-256") && name == "sha-256") {
            std::string raw = util::base64_decode(value);
            return util::hex(reinterpret_cast<const unsigned char *>(raw.data()), raw.size());
        }
    }
    return "";
}

}  // namespace fdp
