#include "Prompt.h"

#include <iostream>

#include "Platform.h"

std::string readSecret(const std::string& question) {
    std::cout << question << " " << std::flush;
    platform::showTyping(false);
    std::string secret;
    platform::readLine(secret);
    platform::showTyping(true);
    std::cout << "\n";
    return secret;
}
