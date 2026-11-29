#include "crypto.h"

#define OPENSSL_SUPPRESS_DEPRECATED  // MD5()/HMAC() are deprecated in OpenSSL 3.x
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/md5.h>
#include <openssl/rand.h>

#include <stdexcept>

namespace framework {

std::vector<uint8_t> md5(const uint8_t* data, size_t len) {
    std::vector<uint8_t> out(16);
    MD5(data, len, out.data());
    return out;
}

std::vector<uint8_t> md5(const std::string& data) {
    return md5(reinterpret_cast<const uint8_t*>(data.data()), data.size());
}

std::vector<uint8_t> hmac_sha1(const std::vector<uint8_t>& key, const uint8_t* data, size_t len) {
    std::vector<uint8_t> out(20);
    unsigned int out_len = 0;
    HMAC(EVP_sha1(), key.data(), static_cast<int>(key.size()), data, len, out.data(), &out_len);
    out.resize(out_len);
    return out;
}

std::vector<uint8_t> hmac_sha1(const std::vector<uint8_t>& key, const std::string& data) {
    return hmac_sha1(key, reinterpret_cast<const uint8_t*>(data.data()), data.size());
}

std::vector<uint8_t> hmac_sha1(const std::vector<uint8_t>& key, const std::vector<uint8_t>& data) {
    return hmac_sha1(key, data.data(), data.size());
}

std::vector<uint8_t> random_bytes(size_t n) {
    std::vector<uint8_t> out(n);
    if (n > 0 && RAND_bytes(out.data(), static_cast<int>(n)) != 1)
        throw std::runtime_error("RAND_bytes failed");
    return out;
}

std::string hex_encode(const std::vector<uint8_t>& data) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(data.size() * 2);
    for (uint8_t b : data) {
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 0xf]);
    }
    return out;
}

}  // namespace framework
