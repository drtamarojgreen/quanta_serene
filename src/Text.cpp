#include "Text.h"

#include <algorithm>

std::string trim(const std::string& s) {
    const char* ws = " \t\r\n\f\v";
    size_t a = s.find_first_not_of(ws);
    return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(ws) - a + 1);
}

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

std::string escapeHtml(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out += c;
        }
    }
    return out;
}

/// Length of the valid UTF-8 sequence at `i`, or 0.
static size_t sequenceLength(const std::string& s, size_t i) {
    auto byte = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
    unsigned char c = byte(i);
    if (c < 0x80) return 1;
    size_t n = c >= 0xC2 && c <= 0xDF ? 2 : (c & 0xF0) == 0xE0 ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
    if (!n || i + n > s.size()) return 0;
    for (size_t k = 1; k < n; ++k) if ((byte(i + k) & 0xC0) != 0x80) return 0;
    unsigned char d = byte(i + 1);
    if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d > 0x9F) || (c == 0xF0 && d < 0x90) || (c == 0xF4 && d > 0x8F)) return 0;
    return n;
}

std::string cleanText(const std::string& s, size_t maxBytes) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        size_t n = sequenceLength(s, i);
        if (n == 0) { ++i; continue; }
        unsigned char c = s[i];
        bool control = n == 1 && ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7F);
        // C1 controls (U+0080-U+009F) can drive a terminal just like ESC sequences.
        control = control || (n == 2 && c == 0xC2 && static_cast<unsigned char>(s[i + 1]) < 0xA0);
        if (!control) {
            if (out.size() + n > maxBytes) break;
            out.append(s, i, n);
        }
        i += n;
    }
    return trim(out);
}

std::string oneLine(const std::string& s, size_t maxBytes) {
    std::string out = s;
    for (char& c : out) if (c == '\n' || c == '\t' || c == '\r') c = ' ';
    return cleanText(out, maxBytes);
}

bool validPhone(const std::string& s) {
    if (s.size() > 40) return false;
    auto digits = std::count_if(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
    return digits >= 7 && s.find_first_not_of("0123456789+-(). /extEXT#") == std::string::npos;
}

bool validEmail(const std::string& s) {
    size_t at = s.find('@');
    return s.size() <= 254 && at != std::string::npos && at > 0 && s.find('@', at + 1) == std::string::npos &&
           s.find('.', at) != std::string::npos && s.back() != '.' && s.find_first_of(" \t\n<>\"") == std::string::npos;
}
