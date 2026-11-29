#include "test_framework.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

int main() {
    int passed = 0;
    int failed = 0;
    std::string last_suite;

    for (const auto& tc : mod::test::registry()) {
        if (tc.suite != last_suite) {
            std::cout << "=== " << tc.suite << " ===\n";
            last_suite = tc.suite;
        }
        try {
            tc.fn();
            std::cout << "  PASS: " << tc.name << "\n";
            ++passed;
        } catch (const std::exception& e) {
            std::cerr << "  FAIL: " << tc.name << " (" << e.what() << ")\n";
            ++failed;
        }
    }

    std::cout << "\nSummary: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
