#include "Crypto.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include <stdexcept>

static std::string hex(const unsigned char* data, size_t n) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < n; ++i) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
    }
    return out;
}

static std::string randomHex(size_t bytes) {
    std::string raw(bytes, '\0');
    auto* p = reinterpret_cast<unsigned char*>(&raw[0]);
    if (RAND_bytes(p, static_cast<int>(bytes)) != 1) throw std::runtime_error("No secure random data available");
    return hex(p, bytes);
}

std::string randomToken() { return randomHex(32); }

std::string sha256Hex(const std::string& data) {
    unsigned char out[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char*>(data.data()), data.size(), out);
    return hex(out, sizeof out);
}

static std::string scrypt(const std::string& password, const std::string& salt) {
    unsigned char key[32];
    // N=2^15, r=8, p=3: an OWASP-recommended setting using 32 MB per attempt.
    if (EVP_PBE_scrypt(password.data(), password.size(), reinterpret_cast<const unsigned char*>(salt.data()),
                       salt.size(), 1 << 15, 8, 3, 64 * 1024 * 1024, key, sizeof key) != 1) {
        throw std::runtime_error("Password hashing failed");
    }
    return hex(key, sizeof key);
}

std::string hashPassword(const std::string& password) {
    std::string salt = randomHex(16);
    return "scrypt-15-8-3$" + salt + "$" + scrypt(password, salt);
}

bool constantTimeEquals(const std::string& a, const std::string& b) {
    return a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

bool verifyPassword(const std::string& password, const std::string& stored) {
    size_t first = stored.find('$'), second = stored.find('$', first + 1);
    if (first == std::string::npos || second == std::string::npos || stored.substr(0, first) != "scrypt-15-8-3") return false;
    return constantTimeEquals(scrypt(password, stored.substr(first + 1, second - first - 1)), stored.substr(second + 1));
}
