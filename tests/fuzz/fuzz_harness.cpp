#include "fuzz_harness.hpp"

#include "util/utf8.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <unistd.h>
#include <utility>
#include <vector>

namespace mod::fuzz {

std::uint64_t splitmix64(std::uint64_t& state) noexcept {
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

std::uint64_t mix_seed(
    std::uint64_t base_seed,
    std::uint64_t salt_a,
    std::uint64_t salt_b
) noexcept {
    std::uint64_t s = base_seed ^ (salt_a * 0x9E3779B97F4A7C15ULL);
    (void)splitmix64(s);
    s ^= salt_b * 0xBF58476D1CE4E5B9ULL;
    return splitmix64(s);
}

std::string format_hex_u64(std::uint64_t v) {
    std::ostringstream oss;
    oss << "0x" << std::hex << std::setw(16) << std::setfill('0') << v;
    return oss.str();
}

Rng::Rng(std::uint64_t seed) noexcept {
    std::uint64_t sm = seed;
    for (auto& w : s_) {
        w = splitmix64(sm);
    }
}

std::uint64_t Rng::next_u64() noexcept {
    const std::uint64_t result = std::rotl(s_[1] * 5ULL, 7) * 9ULL;
    const std::uint64_t t = s_[1] << 17;
    s_[2] ^= s_[0];
    s_[3] ^= s_[1];
    s_[1] ^= s_[2];
    s_[0] ^= s_[3];
    s_[2] ^= t;
    s_[3] = std::rotl(s_[3], 45);
    return result;
}

std::uint64_t Rng::next_below(std::uint64_t bound) noexcept {
    if (bound <= 1) {
        return 0;
    }
    const std::uint64_t threshold = (-bound) % bound;
    for (;;) {
        const std::uint64_t r = next_u64();
        if (r >= threshold) {
            return r % bound;
        }
    }
}

std::size_t Rng::range(std::size_t lo, std::size_t hi) noexcept {
    if (hi <= lo) {
        return lo;
    }
    return lo + static_cast<std::size_t>(next_below(static_cast<std::uint64_t>(hi - lo) + 1ULL));
}

int Rng::range_int(int lo, int hi) noexcept {
    if (hi <= lo) {
        return lo;
    }
    const auto span = static_cast<std::uint64_t>(static_cast<std::int64_t>(hi) -
                                                 static_cast<std::int64_t>(lo)) + 1ULL;
    return static_cast<int>(static_cast<std::int64_t>(lo) +
                            static_cast<std::int64_t>(next_below(span)));
}

bool Rng::chance(std::uint64_t num, std::uint64_t den) noexcept {
    if (den == 0 || num == 0) {
        return false;
    }
    if (num >= den) {
        return true;
    }
    return next_below(den) < num;
}

char32_t Rng::random_codepoint() noexcept {
    const std::uint64_t bucket = next_below(100);
    if (bucket < 50) {
        return static_cast<char32_t>(range_int(0x20, 0x7E));
    }
    if (bucket < 64) {
        return pick<char32_t>({
            U'(', U')', U'{', U'}', U'[', U']', U'"', U'\'', U'\\',
            U'/', U'*', U';', U'#', U'|', U'?', U' ', U'\t'
        });
    }
    if (bucket < 76) {
        return pick<char32_t>({U'\u00E9', U'\u00F1', U'\u00FC', U'\u03B1', U'\u03BB', U'\u00DF'});
    }
    if (bucket < 88) {
        return pick<char32_t>({U'\u4E2D', U'\u6587', U'\u65E5', U'\uAC00', U'\u250C', U'\u2500'});
    }
    if (bucket < 94) {
        return pick<char32_t>({U'\U0001F600', U'\U0001F680', U'\U0001F4A1', U'\U0001F980'});
    }
    return pick<char32_t>({U'\u0301', U'\u0308', U'\u200B', U'\uFE0F'});
}

std::string Rng::utf8_text(std::size_t max_chars, bool allow_newlines) {
    const std::size_t count = range(0, max_chars);
    std::string out;
    out.reserve(count * 2);
    for (std::size_t i = 0; i < count; ++i) {
        if (allow_newlines && chance(1, 7)) {
            out.push_back('\n');
        } else {
            utf8::encode(random_codepoint(), out);
        }
    }
    return out;
}

std::string Rng::raw_bytes(std::size_t max_len) {
    const std::size_t len = range(0, max_len);
    std::string out;
    out.resize(len);
    for (std::size_t i = 0; i < len; ++i) {
        out[i] = static_cast<char>(next_below(256));
    }
    return out;
}

std::string Rng::code_line(SyntaxProfile profile, std::size_t max_tokens) {
    static constexpr std::array<std::string_view, 22> kBaseTokens = {
        "(", ")", "{", "}", "[", "]", "\"", "'", "\\",
        "a", "foo", "0", " ", "\t", "()", "{}", "[]",
        "\"hi\"", "'x'", "\\\"", "\xE4\xB8\xAD", "\xC3\xA9"
    };
    const std::size_t count = range(0, max_tokens);
    std::string out;
    out.reserve(count * 3);
    for (std::size_t i = 0; i < count; ++i) {
        if (chance(1, 5)) {
            switch (profile) {
                case SyntaxProfile::CLike:
                    out.append(pick<std::string_view>({"//", "/*", "*/", "\"\\", "'\\''"}));
                    break;
                case SyntaxProfile::Lisp:
                    out.append(pick<std::string_view>({";", "#|", "|#", "#\\(", "#\\)", "?\\(", "'("}));
                    break;
                case SyntaxProfile::Hash:
                    out.append(pick<std::string_view>({"#", "\"\\", "''"}));
                    break;
                case SyntaxProfile::Generic:
                    out.append(pick<std::string_view>({"(", ")", "{", "}", "[", "]"}));
                    break;
            }
        } else {
            out.append(kBaseTokens[range(0, kBaseTokens.size() - 1)]);
        }
    }
    return out;
}

TempDir::TempDir(std::string_view prefix) {
    std::string tmpl = (std::filesystem::temp_directory_path() / (std::string(prefix) + "XXXXXX")).string();
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    if (char* created = ::mkdtemp(buf.data())) {
        path_ = created;
    }
}

TempDir::~TempDir() {
    if (!path_.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
}

const std::filesystem::path& TempDir::path() const noexcept {
    return path_;
}

bool TempDir::valid() const noexcept {
    return !path_.empty();
}

std::vector<FuzzTarget>& registry() {
    static std::vector<FuzzTarget> targets;
    return targets;
}

FuzzRegistrar::FuzzRegistrar(std::string name, std::string description, void (*fn)(FuzzContext&)) {
    registry().push_back(FuzzTarget{std::move(name), std::move(description), fn});
}

void fail_at(
    const char* file,
    int line,
    std::string_view kind,
    std::string_view detail
) {
    std::ostringstream oss;
    oss << file << ':' << line << ": " << kind << ": " << detail;
    throw FuzzFailure(oss.str());
}

void check_at(bool ok, const char* file, int line, const char* expr, std::string_view msg) {
    if (!ok) {
        std::ostringstream oss;
        oss << "check failed (" << expr << "): " << msg;
        fail_at(file, line, "assertion", oss.str());
    }
}

} // namespace mod::fuzz
