#ifndef TEXT_H
#define TEXT_H

#include <string>

std::string trim(const std::string& s);
std::string lower(std::string s);
std::string escapeHtml(const std::string& s);
/// Trims, drops NULs, control characters and invalid UTF-8 (PostgreSQL rejects
/// both; terminals would act on escape codes), and limits the length without splitting a character.
std::string cleanText(const std::string& s, size_t maxBytes);

/// cleanText with line breaks and tabs turned into spaces.
std::string oneLine(const std::string& s, size_t maxBytes);

bool validPhone(const std::string& s);
bool validEmail(const std::string& s);

#endif
