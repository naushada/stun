// crypto.h — small hashing/HMAC/random helpers backed by OpenSSL. Low-level
// primitives only; no project types.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace framework {

// MD5 digest (16 bytes).
std::vector<uint8_t> md5(const std::string& data);
std::vector<uint8_t> md5(const uint8_t* data, size_t len);

// HMAC-SHA1 (20 bytes).
std::vector<uint8_t> hmac_sha1(const std::vector<uint8_t>& key, const uint8_t* data, size_t len);
std::vector<uint8_t> hmac_sha1(const std::vector<uint8_t>& key, const std::string& data);
std::vector<uint8_t> hmac_sha1(const std::vector<uint8_t>& key, const std::vector<uint8_t>& data);

// `n` cryptographically random bytes (throws std::runtime_error on failure).
std::vector<uint8_t> random_bytes(size_t n);

// Lowercase hex encoding of `data`.
std::string hex_encode(const std::vector<uint8_t>& data);

}  // namespace framework
