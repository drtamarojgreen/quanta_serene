#ifndef PROMPT_H
#define PROMPT_H

#include <string>

/// Asks for a password or passphrase without showing it. Without a terminal, reads a line.
std::string readSecret(const std::string& question);

#endif
