// SDD Suite 4: Security, Cryptography, Sealing & Rate Limiting Specifications
// Covers randomToken, SHA-256, scrypt password hashing, constantTimeEquals,
// CMS AES-256-GCM sealing/unsealing for encrypted notes, and RateLimiter.

#include "sdd_framework.h"

#include <stdexcept>
#include <string>

#include "../src/Accounts.h"
#include "../src/Crypto.h"
#include "../src/Sealing.h"

int main() {
    sdd::Suite suite("Security, Cryptography, Encrypted Notes Sealing & Rate Limiting");

    // --------------------------------------------------------- SPEC-SEC-*
    suite.add("SPEC-SEC-001", "randomToken() produces unique 64-character lowercase hex tokens (256 bits)", [] {
        const std::string a = randomToken();
        const std::string b = randomToken();
        EXPECT_EQ(a.size(), static_cast<size_t>(64));
        EXPECT_EQ(b.size(), static_cast<size_t>(64));
        EXPECT_NE(a, b);
        EXPECT_EQ(a.find_first_not_of("0123456789abcdef"), std::string::npos);
    });

    suite.add("SPEC-SEC-002", "sha256Hex() matches NIST FIPS 180-4 test vectors", [] {
        EXPECT_EQ(sha256Hex(""), std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
        EXPECT_EQ(sha256Hex("abc"), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    });

    suite.add("SPEC-SEC-003", "constantTimeEquals() compares equal, unequal, and differing-length strings accurately", [] {
        EXPECT_TRUE(constantTimeEquals("secret-token", "secret-token"));
        EXPECT_FALSE(constantTimeEquals("secret-token", "secret-tokeN"));
        EXPECT_FALSE(constantTimeEquals("short", "shorter"));
    });

    suite.add("SPEC-SEC-004", "hashPassword() and verifyPassword() use salted scrypt and reject wrong or malformed hashes", [] {
        const std::string h1 = hashPassword("correct-horse-battery-staple");
        const std::string h2 = hashPassword("correct-horse-battery-staple");
        EXPECT_NE(h1, h2);  // unique random salt per hash
        EXPECT_CONTAINS(h1, "scrypt-15-8-3$");
        EXPECT_TRUE(verifyPassword("correct-horse-battery-staple", h1));
        EXPECT_FALSE(verifyPassword("wrong-passphrase", h1));
        EXPECT_FALSE(verifyPassword("anything", "invalid-format"));
    });

    // --------------------------------------------------------- SPEC-SEAL-*
    suite.add("SPEC-SEAL-001", "makeKeyPair(), seal(), PrivateKey::unlock(), and open() encrypt and decrypt clinical notes via CMS AES-256-GCM", [] {
        const KeyPair pair = makeKeyPair("serene-passphrase-2026");
        EXPECT_CONTAINS(pair.certificate, "BEGIN CERTIFICATE");
        EXPECT_CONTAINS(pair.privateKey, "BEGIN ENCRYPTED PRIVATE KEY");

        const std::string plaintext = "Session note: client reported improved sleep hygiene and reduced anxiety.";
        const std::string sealed = seal(pair.certificate, plaintext);
        EXPECT_NOT_CONTAINS(sealed, "sleep hygiene");

        // Wrong passphrase cannot unlock
        EXPECT_FALSE(PrivateKey::unlock(pair, "wrong-passphrase-2026").has_value());

        // Correct passphrase unlocks and decrypts exact plaintext
        auto key = PrivateKey::unlock(pair, "serene-passphrase-2026");
        EXPECT_TRUE(key.has_value());
        EXPECT_EQ(key->open(sealed), plaintext);
    });

    suite.add("SPEC-SEAL-002", "PrivateKey::open() rejects tampered ciphertext and ciphertext sealed for a different key", [] {
        const KeyPair pairA = makeKeyPair("passphrase-alpha-1234");
        const KeyPair pairB = makeKeyPair("passphrase-beta-5678");
        const std::string sealedA = seal(pairA.certificate, "Confidential note");

        auto keyA = PrivateKey::unlock(pairA, "passphrase-alpha-1234");
        auto keyB = PrivateKey::unlock(pairB, "passphrase-beta-5678");
        EXPECT_TRUE(keyA.has_value() && keyB.has_value());

        // Key B cannot open Key A's sealed payload
        EXPECT_THROWS(keyB->open(sealedA), std::runtime_error);

        // Tampering with ciphertext fails authenticated decryption
        std::string tampered = sealedA;
        tampered[tampered.size() / 2] ^= 0x55;
        EXPECT_THROWS(keyA->open(tampered), std::runtime_error);
    });

    // --------------------------------------------------------- SPEC-RATE-*
    suite.add("SPEC-RATE-001", "RateLimiter enforces per-address request ceilings independently", [] {
        RateLimiter limiter(3, 60);
        EXPECT_TRUE(limiter.allow("10.0.0.1"));
        EXPECT_TRUE(limiter.allow("10.0.0.1"));
        EXPECT_TRUE(limiter.allow("10.0.0.1"));
        EXPECT_FALSE(limiter.allow("10.0.0.1"));
        // Different address is tracked independently
        EXPECT_TRUE(limiter.allow("10.0.0.2"));
    });

    return suite.run();
}
