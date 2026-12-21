#pragma once

#include "view/nesting.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mod::fuzz {

[[nodiscard]] std::uint64_t splitmix64(std::uint64_t& state) noexcept;
[[nodiscard]] std::uint64_t mix_seed(
    std::uint64_t base_seed,
    std::uint64_t salt_a,
    std::uint64_t salt_b
) noexcept;
[[nodiscard]] std::string format_hex_u64(std::uint64_t v);

// Deterministic PRNG (Xoshiro256**) for portable seed replay.
class Rng {
public:
    explicit Rng(std::uint64_t seed) noexcept;

    [[nodiscard]] std::uint64_t next_u64() noexcept;
    [[nodiscard]] std::uint64_t next_below(std::uint64_t bound) noexcept;
    [[nodiscard]] std::size_t range(std::size_t lo, std::size_t hi) noexcept;
    [[nodiscard]] int range_int(int lo, int hi) noexcept;
    [[nodiscard]] bool chance(std::uint64_t num, std::uint64_t den) noexcept;

    template <typename T>
    [[nodiscard]] T pick(std::initializer_list<T> choices) noexcept {
        const std::size_t idx = range(0, choices.size() - 1);
        return *(choices.begin() + static_cast<std::ptrdiff_t>(idx));
    }

    [[nodiscard]] char32_t random_codepoint() noexcept;
    [[nodiscard]] std::string utf8_text(std::size_t max_chars, bool allow_newlines = true);
    [[nodiscard]] std::string raw_bytes(std::size_t max_len);
    [[nodiscard]] std::string code_line(SyntaxProfile profile, std::size_t max_tokens = 24);

private:
    std::array<std::uint64_t, 4> s_{};
};

// RAII temporary directory for filesystem-backed fuzz targets.
class TempDir {
public:
    explicit TempDir(std::string_view prefix = "mod_fuzz_");
    ~TempDir();

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }
    [[nodiscard]] bool valid() const noexcept { return !path_.empty(); }

private:
    std::filesystem::path path_;
};

struct FuzzContext {
    Rng rng;
    std::size_t iter = 0;
    std::size_t steps = 250;
    std::uint64_t iter_seed = 0;
    std::size_t ops = 0;
};

struct FuzzFailure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct FuzzTarget {
    std::string name;
    std::string description;
    void (*fn)(FuzzContext&);
};

[[nodiscard]] std::vector<FuzzTarget>& registry();

struct FuzzRegistrar {
    FuzzRegistrar(std::string name, std::string description, void (*fn)(FuzzContext&));
};

#define MOD_FUZZ(target_name, desc)                                                        \
    static void mod_fuzz_##target_name(::mod::fuzz::FuzzContext& ctx);                     \
    static ::mod::fuzz::FuzzRegistrar mod_fuzz_reg_##target_name(                          \
        #target_name, desc, &mod_fuzz_##target_name                                        \
    );                                                                                     \
    static void mod_fuzz_##target_name(::mod::fuzz::FuzzContext& ctx)

#define FUZZ_CHECK(cond, msg)                                                              \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            std::ostringstream oss_;                                                       \
            oss_ << __FILE__ << ":" << __LINE__ << ": check failed (" << #cond << "): "    \
                 << (msg);                                                                 \
            throw ::mod::fuzz::FuzzFailure(oss_.str());                                    \
        }                                                                                  \
    } while (false)

#define FUZZ_CHECK_EQ(actual, expected, msg)                                               \
    do {                                                                                   \
        const auto& a_ = (actual);                                                         \
        const auto& e_ = (expected);                                                       \
        if (!(a_ == e_)) {                                                                 \
            std::ostringstream oss_;                                                       \
            oss_ << __FILE__ << ":" << __LINE__ << ": mismatch (" << #actual               \
                 << " == " << #expected << "): " << (msg);                                 \
            throw ::mod::fuzz::FuzzFailure(oss_.str());                                    \
        }                                                                                  \
    } while (false)

} // namespace mod::fuzz
