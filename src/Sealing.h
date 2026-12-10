#ifndef SEALING_H
#define SEALING_H

#include <memory>
#include <optional>
#include <string>

// Encryption that only the holder of a private key can undo. Everyone else, including the
// person who wrote a text, can seal it but not open it again. The format is the standard
// CMS with AES-256-GCM, so `openssl cms -decrypt` can open it too.

struct KeyPair {
    std::string certificate;  ///< PEM, public
    std::string privateKey;   ///< PEM, encrypted with a passphrase
};
KeyPair makeKeyPair(const std::string& passphrase);

std::string seal(const std::string& certificate, const std::string& text);

class PrivateKey {
public:
    /// Nothing if the passphrase is wrong.
    static std::optional<PrivateKey> unlock(const KeyPair& pair, const std::string& passphrase);
    /// Throws if `sealed` was made for another key or has been altered.
    std::string open(const std::string& sealed) const;

private:
    struct Parts;
    std::shared_ptr<const Parts> parts;
};

#endif
