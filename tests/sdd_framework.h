#ifndef SDD_FRAMEWORK_H
#define SDD_FRAMEWORK_H

#include <cstdlib>
#include <exception>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

// Lightweight Specification-Driven Development (SDD) test harness.
// Every test case is bound to a formal SPEC-XXX identifier and requirement statement,
// ensuring direct traceability between docs/sdd-specifications.md and executable checks.
namespace sdd {

struct SpecCase {
    std::string id;
    std::string requirement;
    std::function<void()> body;
};

struct Failure : std::exception {
    std::string message;
    explicit Failure(std::string msg) : message(std::move(msg)) {}
    const char* what() const noexcept override { return message.c_str(); }
};

class Suite {
public:
    explicit Suite(std::string name) : name_(std::move(name)) {}

    void add(const std::string& id, const std::string& requirement, std::function<void()> body) {
        cases_.push_back({id, requirement, std::move(body)});
    }

    int run() const {
        const bool color = !std::getenv("NO_COLOR");
        auto paint = [color](const char* code, const std::string& s) {
            return color ? std::string("\033[") + code + "m" + s + "\033[0m" : s;
        };
        std::cout << paint("1;96", "=== SDD Suite: " + name_ + " ===") << "\n";
        int passed = 0, failed = 0;
        for (const auto& c : cases_) {
            try {
                c.body();
                ++passed;
                std::cout << "  " << paint("1;32", "[PASS]") << " " << paint("1", c.id) << "  " << c.requirement << "\n";
            } catch (const Failure& f) {
                ++failed;
                std::cout << "  " << paint("1;31", "[FAIL]") << " " << paint("1", c.id) << "  " << c.requirement << "\n"
                          << "         " << f.message << "\n";
            } catch (const std::exception& e) {
                ++failed;
                std::cout << "  " << paint("1;31", "[FAIL]") << " " << paint("1", c.id) << "  " << c.requirement << "\n"
                          << "         Unexpected exception: " << e.what() << "\n";
            }
        }
        std::cout << paint(failed ? "1;31" : "1;32",
                           "Result: " + std::to_string(passed) + " passed, " + std::to_string(failed) + " failed (" +
                               std::to_string(cases_.size()) + " specs)")
                  << "\n\n";
        return failed == 0 ? 0 : 1;
    }

private:
    std::string name_;
    std::vector<SpecCase> cases_;
};

template <typename A, typename B>
void expectEq(const A& actual, const B& expected, const char* exprA, const char* exprB, const char* file, int line) {
    if (!(actual == expected)) {
        std::ostringstream oss;
        oss << file << ":" << line << ": expected " << exprA << " == " << exprB << " (actual='" << actual << "', expected='" << expected << "')";
        throw Failure(oss.str());
    }
}

template <typename A, typename B>
void expectNe(const A& actual, const B& unexpected, const char* exprA, const char* exprB, const char* file, int line) {
    if (actual == unexpected) {
        std::ostringstream oss;
        oss << file << ":" << line << ": expected " << exprA << " != " << exprB << " (both='" << actual << "')";
        throw Failure(oss.str());
    }
}

inline void expectTrue(bool cond, const char* expr, const char* file, int line) {
    if (!cond) {
        std::ostringstream oss;
        oss << file << ":" << line << ": expected true for (" << expr << ")";
        throw Failure(oss.str());
    }
}

inline void expectContains(const std::string& haystack, const std::string& needle, const char* file, int line) {
    if (haystack.find(needle) == std::string::npos) {
        std::ostringstream oss;
        oss << file << ":" << line << ": expected string to contain \"" << needle << "\"";
        throw Failure(oss.str());
    }
}

inline void expectNotContains(const std::string& haystack, const std::string& needle, const char* file, int line) {
    if (haystack.find(needle) != std::string::npos) {
        std::ostringstream oss;
        oss << file << ":" << line << ": expected string NOT to contain \"" << needle << "\"";
        throw Failure(oss.str());
    }
}

}  // namespace sdd

#define EXPECT_EQ(a, b) ::sdd::expectEq((a), (b), #a, #b, __FILE__, __LINE__)
#define EXPECT_NE(a, b) ::sdd::expectNe((a), (b), #a, #b, __FILE__, __LINE__)
#define EXPECT_TRUE(cond) ::sdd::expectTrue(static_cast<bool>(cond), #cond, __FILE__, __LINE__)
#define EXPECT_FALSE(cond) ::sdd::expectTrue(!static_cast<bool>(cond), "!(" #cond ")", __FILE__, __LINE__)
#define EXPECT_CONTAINS(haystack, needle) ::sdd::expectContains((haystack), (needle), __FILE__, __LINE__)
#define EXPECT_NOT_CONTAINS(haystack, needle) ::sdd::expectNotContains((haystack), (needle), __FILE__, __LINE__)

#define EXPECT_THROWS(expr, ExcType)                                                                                \
    do {                                                                                                            \
        bool sdd_caught_ = false;                                                                                   \
        try {                                                                                                       \
            (void)(expr);                                                                                           \
        } catch (const ExcType&) {                                                                                  \
            sdd_caught_ = true;                                                                                     \
        }                                                                                                           \
        if (!sdd_caught_) {                                                                                         \
            throw ::sdd::Failure(std::string(__FILE__) + ":" + std::to_string(__LINE__) +                           \
                                 ": expected " #ExcType " from " #expr);                                            \
        }                                                                                                           \
    } while (0)

#define EXPECT_NO_THROW(expr)                                                                                       \
    do {                                                                                                            \
        try {                                                                                                       \
            (void)(expr);                                                                                           \
        } catch (const std::exception& e) {                                                                         \
            throw ::sdd::Failure(std::string(__FILE__) + ":" + std::to_string(__LINE__) +                           \
                                 ": unexpected exception from " #expr ": " + e.what());                             \
        }                                                                                                           \
    } while (0)

#endif
