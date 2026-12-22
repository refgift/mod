#pragma once

#include <stdexcept>
#include <string>
#include <vector>

namespace mod::test {

struct TestCase {
    std::string suite;
    std::string name;
    void (*fn)();
};

[[nodiscard]] std::vector<TestCase>& registry();

struct Registrar {
    Registrar(std::string suite, std::string name, void (*fn)());
};

struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void check_true(bool ok, const char* file, int line, const char* expr);
void check_eq_failed(const char* file, int line, const char* actual_expr, const char* expected_expr);

#define MOD_TEST(suite, name)                                                     \
    static void mod_test_##suite##_##name();                                      \
    static ::mod::test::Registrar mod_reg_##suite##_##name(                       \
        #suite, #name, &mod_test_##suite##_##name                                 \
    );                                                                            \
    static void mod_test_##suite##_##name()

#define EXPECT_TRUE(cond)                                                         \
    ::mod::test::check_true(static_cast<bool>(cond), __FILE__, __LINE__, #cond)

#define EXPECT_FALSE(cond) EXPECT_TRUE(!(cond))

#define EXPECT_EQ(actual, expected)                                               \
    do {                                                                          \
        const auto& a_ = (actual);                                                \
        const auto& e_ = (expected);                                              \
        if (!(a_ == e_)) {                                                        \
            ::mod::test::check_eq_failed(__FILE__, __LINE__, #actual, #expected); \
        }                                                                         \
    } while (false)

} // namespace mod::test
