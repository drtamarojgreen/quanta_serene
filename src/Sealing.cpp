#include "Sealing.h"

#include <openssl/asn1.h>
#include <openssl/cms.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/pkcs12.h>
#include <openssl/rand.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>

#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace {

template <typename T, void (*Free)(T*)>
struct Deleter { void operator()(T* p) const { Free(p); } };
using Bio = std::unique_ptr<BIO, Deleter<BIO, BIO_free_all>>;
using Cert = std::unique_ptr<X509, Deleter<X509, X509_free>>;
using Key = std::unique_ptr<EVP_PKEY, Deleter<EVP_PKEY, EVP_PKEY_free>>;
using Cms = std::unique_ptr<CMS_ContentInfo, Deleter<CMS_ContentInfo, CMS_ContentInfo_free>>;

[[noreturn]] void fail(const std::string& what) {
    ERR_clear_error();
    throw std::runtime_error(what);
}

Bio memory(const std::string& data) { return Bio(BIO_new_mem_buf(data.data(), static_cast<int>(data.size()))); }
Bio buffer() { return Bio(BIO_new(BIO_s_mem())); }
std::string contents(const Bio& b) {
    char* data = nullptr;
    long n = BIO_get_mem_data(b.get(), &data);
    return std::string(data, n);
}

Cert readCertificate(const std::string& pem) {
    Cert c(PEM_read_bio_X509(memory(pem).get(), nullptr, nullptr, nullptr));
    if (!c) fail("The administrator's public key is damaged.");
    return c;
}

/// PKCS#8 with scrypt, at the most memory that OpenSSL will accept when reading it back.
std::string encryptKey(EVP_PKEY* key, const std::string& passphrase) {
    std::unique_ptr<PKCS8_PRIV_KEY_INFO, Deleter<PKCS8_PRIV_KEY_INFO, PKCS8_PRIV_KEY_INFO_free>> plain(EVP_PKEY2PKCS8(key));
    unsigned char salt[16];
    if (!plain || RAND_bytes(salt, sizeof salt) != 1) fail("The key could not be encrypted.");
    X509_ALGOR* method = PKCS5_pbe2_set_scrypt(EVP_aes_256_cbc(), salt, sizeof salt, nullptr, 1 << 14, 8, 8);
    if (!method) fail("The key could not be encrypted.");
    std::unique_ptr<X509_SIG, Deleter<X509_SIG, X509_SIG_free>> sealed(
        PKCS8_set0_pbe(passphrase.data(), static_cast<int>(passphrase.size()), plain.get(), method));
    if (!sealed) { X509_ALGOR_free(method); fail("The key could not be encrypted."); }
    Bio out = buffer();
    if (!PEM_write_bio_PKCS8(out.get(), sealed.get())) fail("The key could not be written.");
    return contents(out);
}

}  // namespace

KeyPair makeKeyPair(const std::string& passphrase) {
    Key key(EVP_RSA_gen(3072));
    Cert cert(X509_new());
    if (!key || !cert) fail("No key could be made.");
    // The certificate is only a container for the public key; nothing checks its dates.
    unsigned char serial[8];
    if (RAND_bytes(serial, sizeof serial) != 1) fail("No key could be made.");
    std::uint64_t number;
    std::memcpy(&number, serial, sizeof number);
    ASN1_INTEGER_set_uint64(X509_get_serialNumber(cert.get()), number >> 1);
    X509_set_version(cert.get(), 2);
    X509_gmtime_adj(X509_getm_notBefore(cert.get()), 0);
    X509_time_adj_ex(X509_getm_notAfter(cert.get()), 365 * 50, 0, nullptr);
    X509_NAME* name = X509_get_subject_name(cert.get());
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("QuantaSerene notes"), -1, -1, 0);
    X509_set_issuer_name(cert.get(), name);
    Bio out = buffer();
    if (!X509_set_pubkey(cert.get(), key.get()) || !X509_sign(cert.get(), key.get(), EVP_sha256()) || !PEM_write_bio_X509(out.get(), cert.get())) {
        fail("No key could be made.");
    }
    return {contents(out), encryptKey(key.get(), passphrase)};
}

std::string seal(const std::string& certificate, const std::string& text) {
    Cert cert = readCertificate(certificate);
    struct Stack {
        STACK_OF(X509)* s = sk_X509_new_null();
        ~Stack() { sk_X509_free(s); }
    } to;
    sk_X509_push(to.s, cert.get());
    Cms cms(CMS_encrypt(to.s, memory(text).get(), EVP_aes_256_gcm(), CMS_BINARY));
    Bio out = buffer();
    if (!cms || !i2d_CMS_bio(out.get(), cms.get())) fail("The text could not be encrypted.");
    return contents(out);
}

struct PrivateKey::Parts { Cert certificate; Key key; };

std::optional<PrivateKey> PrivateKey::unlock(const KeyPair& pair, const std::string& passphrase) {
    auto give = [](char* into, int size, int, void* from) {
        const auto& p = *static_cast<const std::string*>(from);
        if (static_cast<int>(p.size()) > size) return -1;
        std::memcpy(into, p.data(), p.size());
        return static_cast<int>(p.size());
    };
    auto parts = std::make_shared<Parts>();
    parts->certificate = readCertificate(pair.certificate);
    parts->key.reset(PEM_read_bio_PrivateKey(memory(pair.privateKey).get(), nullptr, give, const_cast<std::string*>(&passphrase)));
    ERR_clear_error();
    if (!parts->key || X509_check_private_key(parts->certificate.get(), parts->key.get()) != 1) {
        ERR_clear_error();
        return std::nullopt;
    }
    PrivateKey out;
    out.parts = parts;
    return out;
}

std::string PrivateKey::open(const std::string& sealed) const {
    Cms cms(d2i_CMS_bio(memory(sealed).get(), nullptr));
    Bio out = buffer();
    // With GCM, success also means that nothing was altered.
    if (!cms || CMS_decrypt(cms.get(), parts->key.get(), parts->certificate.get(), nullptr, out.get(), CMS_BINARY) != 1) {
        fail("It was made for another key, or has been altered.");
    }
    return contents(out);
}
