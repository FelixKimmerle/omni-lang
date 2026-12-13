// Runs all registered tests, or only those whose name contains the first
// command line argument:   omni_tests            omni_tests leo
// The exit code is the number of failed tests.
#include "support/source.hpp"
#include "test_framework.hpp"

#include <iostream>

int main(int argc, char** argv)
{
    std::string filter = argc > 1 ? argv[1] : "";
    int passed = 0;
    int failed = 0;
    for (const test::TestCase& test_case : test::registry()) {
        if (std::string(test_case.name).find(filter) == std::string::npos) continue;
        try {
            test_case.function();
            ++passed;
        } catch (const test::Failure& failure) {
            ++failed;
            std::cout << "FAIL " << test_case.name << "\n  " << failure.what() << "\n";
        } catch (const omni::Error& error) {
            ++failed;
            std::cout << "FAIL " << test_case.name << ": unexpected error\n" << error.format();
        } catch (const std::exception& error) {
            ++failed;
            std::cout << "FAIL " << test_case.name << ": unexpected exception: " << error.what() << "\n";
        }
    }
    std::cout << passed << " passed, " << failed << " failed\n";
    return failed;
}
