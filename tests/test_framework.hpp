// A minimal unit-test framework, so the project needs nothing but a compiler.
//
//     TEST(addition_works) {
//         CHECK(1 + 1 == 2);
//         CHECK_EQ(std::string("a") + "b", "ab");
//     }
//
// TEST registers the function in a global list before main() runs (through
// the constructor of a static object); test_main.cpp runs them all.
#pragma once

#include <functional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace test {

struct TestCase {
    const char* name;
    void (*function)();
};

inline std::vector<TestCase>& registry()
{
    static std::vector<TestCase> tests;  // a function-local static: safe initialisation order
    return tests;
}

struct Registrar {
    Registrar(const char* name, void (*function)()) { registry().push_back({name, function}); }
};

struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

inline std::string location(const char* file, int line) { return std::string(file) + ":" + std::to_string(line); }

}  // namespace test

#define TEST(name)                                                   \
    static void name();                                              \
    static test::Registrar registrar_##name(#name, name);            \
    static void name()

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) throw test::Failure(test::location(__FILE__, __LINE__) + ": CHECK(" #condition ") failed"); \
    } while (0)

#define CHECK_EQ(actual, expected)                                                               \
    do {                                                                                         \
        const auto& actual_value = (actual);                                                     \
        const auto& expected_value = (expected);                                                 \
        if (!(actual_value == expected_value)) {                                                 \
            std::ostringstream message;                                                          \
            message << test::location(__FILE__, __LINE__) << ": CHECK_EQ(" #actual ", " #expected ")\n" \
                    << "  actual:   " << actual_value << "\n  expected: " << expected_value;    \
            throw test::Failure(message.str());                                                  \
        }                                                                                        \
    } while (0)

/// Checks that `statement` throws omni::Error whose message contains `fragment`.
#define CHECK_ERROR(statement, fragment)                                                         \
    do {                                                                                         \
        bool thrown = false;                                                                     \
        try {                                                                                    \
            statement;                                                                           \
        } catch (const omni::Error& error) {                                                     \
            thrown = true;                                                                       \
            if (error.message().find(fragment) == std::string::npos) {                           \
                throw test::Failure(test::location(__FILE__, __LINE__) + ": wrong error: " +     \
                                    error.message() + "\n  expected it to contain: " + (fragment)); \
            }                                                                                    \
        }                                                                                        \
        if (!thrown) throw test::Failure(test::location(__FILE__, __LINE__) + ": no error thrown"); \
    } while (0)
