#include "Json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

static std::string escape(const std::string& s) {
    std::string res = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': res += "\\\""; break;
            case '\\': res += "\\\\"; break;
            case '\n': res += "\\n"; break;
            case '\r': res += "\\r"; break;
            case '\t': res += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    res += buf;
                } else {
                    res += static_cast<char>(c);
                }
        }
    }
    res += "\"";
    return res;
}

static std::string format_number(double value) {
    if (!std::isfinite(value)) return "null";
    char buf[40];
    // Whole numbers (ids, Unix timestamps) must survive a round trip exactly.
    if (value == std::floor(value) && std::fabs(value) < 9007199254740992.0) {
        std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(value));
    } else {
        std::snprintf(buf, sizeof buf, "%.17g", value);
    }
    return buf;
}

std::string JsonValue::serialize(int indent) const {
    switch (type) {
        case JsonType::Null: return "null";
        case JsonType::Bool: return bool_val ? "true" : "false";
        case JsonType::Number: return format_number(num_val);
        case JsonType::String: return escape(str_val);
        case JsonType::Array: {
            std::string res = "[";
            for (size_t i = 0; i < array_val.size(); ++i) {
                if (i) res += ", ";
                res += array_val[i].serialize(indent);
            }
            return res + "]";
        }
        case JsonType::Object: {
            std::string res = "{";
            bool first = true;
            for (auto const& pair : object_val) {
                if (!first) res += ", ";
                first = false;
                res += escape(pair.first) + ": " + pair.second.serialize(indent);
            }
            return res + "}";
        }
    }
    return "null";
}

namespace {

/// Strict recursive-descent parser. Feeds come from third parties, so malformed
/// input is always an error and nesting depth is bounded.
class JsonParser {
public:
    explicit JsonParser(const std::string& str) : s(str) {}

    JsonValue parseDocument() {
        JsonValue v = parseValue(0);
        skip_ws();
        if (pos != s.size()) fail("unexpected text after the end of the document");
        return v;
    }

private:
    static constexpr int kMaxDepth = 100;
    const std::string& s;
    size_t pos = 0;

    [[noreturn]] void fail(const std::string& why) const {
        throw std::runtime_error("Invalid JSON at character " + std::to_string(pos) + ": " + why);
    }

    char peek() const { return pos < s.size() ? s[pos] : '\0'; }

    void skip_ws() {
        while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n' || s[pos] == '\r')) pos++;
    }

    void expect(char c) {
        if (peek() != c) fail(std::string("expected '") + c + "'");
        pos++;
    }

    void literal(const char* word) {
        std::string w(word);
        if (s.compare(pos, w.size(), w) != 0) fail("unexpected value");
        pos += w.size();
    }

    JsonValue parseValue(int depth) {
        if (depth > kMaxDepth) fail("nested too deeply");
        skip_ws();
        char c = peek();
        if (c == '{') return parseObject(depth);
        if (c == '[') return parseArray(depth);
        if (c == '"') return JsonValue(parseString());
        if (c == 't') { literal("true"); return JsonValue(true); }
        if (c == 'f') { literal("false"); return JsonValue(false); }
        if (c == 'n') { literal("null"); return JsonValue(); }
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        fail("unexpected value");
    }

    JsonValue parseObject(int depth) {
        JsonValue v = JsonValue::object();
        expect('{');
        skip_ws();
        if (peek() == '}') { pos++; return v; }
        while (true) {
            skip_ws();
            std::string key = parseString();
            skip_ws();
            expect(':');
            v[key] = parseValue(depth + 1);
            skip_ws();
            if (peek() == ',') { pos++; continue; }
            expect('}');
            return v;
        }
    }

    JsonValue parseArray(int depth) {
        JsonValue v = JsonValue::array();
        expect('[');
        skip_ws();
        if (peek() == ']') { pos++; return v; }
        while (true) {
            v.push_back(parseValue(depth + 1));
            skip_ws();
            if (peek() == ',') { pos++; continue; }
            expect(']');
            return v;
        }
    }

    unsigned parseHex4() {
        unsigned code = 0;
        for (int i = 0; i < 4; ++i) {
            char c = peek();
            code <<= 4;
            if (c >= '0' && c <= '9') code |= c - '0';
            else if (c >= 'a' && c <= 'f') code |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') code |= c - 'A' + 10;
            else fail("bad \\u escape");
            pos++;
        }
        return code;
    }

    void appendUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    std::string parseString() {
        expect('"');
        std::string res;
        while (true) {
            if (pos >= s.size()) fail("unterminated string");
            char c = s[pos++];
            if (c == '"') return res;
            if (c != '\\') { res += c; continue; }
            char e = peek();
            pos++;
            switch (e) {
                case '"': case '\\': case '/': res += e; break;
                case 'n': res += '\n'; break;
                case 'r': res += '\r'; break;
                case 't': res += '\t'; break;
                case 'b': res += '\b'; break;
                case 'f': res += '\f'; break;
                case 'u': {
                    unsigned cp = parseHex4();
                    if (cp >= 0xD800 && cp < 0xDC00 && s.compare(pos, 2, "\\u") == 0) {
                        pos += 2;
                        unsigned low = parseHex4();
                        if (low < 0xDC00 || low > 0xDFFF) fail("bad surrogate pair");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    } else if (cp >= 0xD800 && cp <= 0xDFFF) {
                        fail("bad surrogate pair");
                    }
                    appendUtf8(res, cp);
                    break;
                }
                default: fail("bad escape");
            }
        }
    }

    JsonValue parseNumber() {
        size_t start = pos;
        while (pos < s.size() && std::string("+-.eE0123456789").find(s[pos]) != std::string::npos) pos++;
        std::string text = s.substr(start, pos - start);
        char* end = nullptr;
        double value = std::strtod(text.c_str(), &end);
        if (*end != '\0' || !std::isfinite(value)) fail("bad number");
        return JsonValue(value);
    }
};

}  // namespace

JsonValue JsonValue::parseStrict(const std::string& s) {
    return JsonParser(s).parseDocument();
}

JsonValue JsonValue::parse(const std::string& s) {
    try {
        return parseStrict(s);
    } catch (const std::runtime_error&) {
        return JsonValue();
    }
}
