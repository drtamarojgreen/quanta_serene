#ifndef CRYPTO_H
#define CRYPTO_H

#include <string>

std::string randomToken();  ///< 256 random bits, hex encoded
std::string sha256Hex(const std::string& data);
std::string hashPassword(const std::string& password);  ///< salted scrypt
bool verifyPassword(const std::string& password, const std::string& stored);
bool constantTimeEquals(const std::string& a, const std::string& b);

#endif
