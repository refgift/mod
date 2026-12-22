#include "test_framework.hpp"

#include <sstream>
#include <stdexcept>

namespace mod::test {

std::vector<TestCase>& registry() {
    static std::vector<TestCase> cases;
    return cases;
}

Registrar::Registrar(std::string suite, std::string name, void (*fn)()) {
    registry().push_back(TestCase{std::move(suite), std::move(name), fn});
}

void check_true(bool ok, const char* file, int line, const char* expr) {
    if (ok) {
        return;
    }
    std::ostringstream oss;
    oss << file << ':' << line << ": expected true: " << expr;
    throw Failure(oss.str());
}

void check_eq_failed(
    const char* file,
    int line,
    const char* actual_expr,
    const char* expected_expr
) {
    std::ostringstream oss;
    oss << file << ':' << line << ": mismatch for " << actual_expr
        << " == " << expected_expr;
    throw Failure(oss.str());
}

} // namespace mod::test
