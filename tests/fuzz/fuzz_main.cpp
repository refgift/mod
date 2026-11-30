#include "fuzz_harness.hpp"

#include <charconv>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct CliOptions {
    std::vector<std::string> targets;
    std::optional<std::uint64_t> seed;
    std::size_t iters = 200;
    std::size_t steps = 250;
    double seconds = 0.0;
    bool list_only = false;
    bool verbose = false;
    bool show_help = false;
};

std::uint64_t entropy_seed() {
    std::random_device rd;
    std::uint64_t s = (static_cast<std::uint64_t>(rd()) << 32) ^ static_cast<std::uint64_t>(rd());
    const auto now = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count()
    );
    s ^= now;
    return mod::fuzz::splitmix64(s);
}

std::optional<std::uint64_t> parse_u64(std::string_view sv) noexcept {
    if (sv.empty()) {
        return std::nullopt;
    }
    int base = 10;
    if (sv.size() > 2 && sv[0] == '0' && (sv[1] == 'x' || sv[1] == 'X')) {
        base = 16;
        sv.remove_prefix(2);
    }
    if (sv.empty()) {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), value, base);
    if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
        return std::nullopt;
    }
    return value;
}

std::optional<double> parse_positive_double(std::string_view sv) {
    if (sv.empty()) {
        return std::nullopt;
    }
    std::string copy(sv);
    char* end = nullptr;
    const double v = std::strtod(copy.c_str(), &end);
    if (end != copy.c_str() + copy.size() || v < 0.0) {
        return std::nullopt;
    }
    return v;
}

void print_usage(const char* argv0) {
    std::cout
        << "Usage: " << argv0 << " [options]\n"
        << "Options:\n"
        << "  --target <name|all>  Run a specific target (repeatable; default: all)\n"
        << "  --seed <dec|0xhex>   Deterministic 64-bit PRNG seed (default: random)\n"
        << "  --iters <n>          Iterations per target (default: 200)\n"
        << "  --steps <n>          Operations per stateful iteration (default: 250)\n"
        << "  --seconds <n>        Time budget per target in seconds (overrides --iters)\n"
        << "  --list               List registered fuzz targets\n"
        << "  --verbose            Print per-target timing and operation counts\n"
        << "  --help               Show this help\n";
}

bool parse_cli(int argc, char** argv, CliOptions& opts) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        auto need_val = [&](std::string_view flag) -> std::optional<std::string_view> {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for " << flag << "\n";
                return std::nullopt;
            }
            return std::string_view(argv[++i]);
        };

        if (arg == "--help" || arg == "-h") {
            opts.show_help = true;
            return true;
        }
        if (arg == "--list") {
            opts.list_only = true;
            continue;
        }
        if (arg == "--verbose" || arg == "-v") {
            opts.verbose = true;
            continue;
        }
        if (arg == "--target" || arg == "-t") {
            auto val = need_val(arg);
            if (!val) return false;
            if (*val != "all") {
                opts.targets.emplace_back(*val);
            }
            continue;
        }
        if (arg == "--seed" || arg == "-s") {
            auto val = need_val(arg);
            if (!val) return false;
            auto parsed = parse_u64(*val);
            if (!parsed) {
                std::cerr << "Invalid --seed: " << *val << "\n";
                return false;
            }
            opts.seed = *parsed;
            continue;
        }
        if (arg == "--iters" || arg == "-n") {
            auto val = need_val(arg);
            if (!val) return false;
            auto parsed = parse_u64(*val);
            if (!parsed || *parsed == 0) {
                std::cerr << "Invalid --iters: " << *val << "\n";
                return false;
            }
            opts.iters = static_cast<std::size_t>(*parsed);
            continue;
        }
        if (arg == "--steps") {
            auto val = need_val(arg);
            if (!val) return false;
            auto parsed = parse_u64(*val);
            if (!parsed || *parsed == 0) {
                std::cerr << "Invalid --steps: " << *val << "\n";
                return false;
            }
            opts.steps = static_cast<std::size_t>(*parsed);
            continue;
        }
        if (arg == "--seconds") {
            auto val = need_val(arg);
            if (!val) return false;
            auto parsed = parse_positive_double(*val);
            if (!parsed) {
                std::cerr << "Invalid --seconds: " << *val << "\n";
                return false;
            }
            opts.seconds = *parsed;
            continue;
        }

        std::cerr << "Unknown option: " << arg << "\n";
        return false;
    }
    return true;
}

std::uint64_t hash_target_name(std::string_view name) noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    for (const char ch : name) {
        h ^= static_cast<unsigned char>(ch);
        h *= 1099591628211ULL;
    }
    return h;
}

} // namespace

int main(int argc, char** argv) {
    CliOptions opts;
    if (!parse_cli(argc, argv, opts)) {
        print_usage(argv[0]);
        return EXIT_FAILURE;
    }
    if (opts.show_help) {
        print_usage(argv[0]);
        return EXIT_SUCCESS;
    }

    const auto& all_targets = mod::fuzz::registry();
    if (opts.list_only) {
        for (const auto& t : all_targets) {
            std::cout << "  " << t.name << " — " << t.description << "\n";
        }
        return EXIT_SUCCESS;
    }

    std::vector<const mod::fuzz::FuzzTarget*> selected;
    if (opts.targets.empty()) {
        for (const auto& t : all_targets) {
            selected.push_back(&t);
        }
    } else {
        for (const auto& wanted : opts.targets) {
            bool found = false;
            for (const auto& t : all_targets) {
                if (t.name == wanted) {
                    selected.push_back(&t);
                    found = true;
                    break;
                }
            }
            if (!found) {
                std::cerr << "Unknown fuzz target: " << wanted << "\n";
                return EXIT_FAILURE;
            }
        }
    }

    const std::uint64_t seed = opts.seed.value_or(entropy_seed());
    const std::string seed_hex = mod::fuzz::format_hex_u64(seed);
    std::cout << "mod_fuzz: seed=" << seed_hex;
    if (opts.seconds > 0.0) {
        std::cout << " seconds=" << opts.seconds << "/target";
    } else {
        std::cout << " iters=" << opts.iters;
    }
    std::cout << " steps=" << opts.steps << " targets=" << selected.size() << "\n";
    std::cout << "Replay: " << argv[0] << " --seed " << seed_hex
              << " --iters " << opts.iters << " --steps " << opts.steps << "\n"
              << std::flush;

    std::size_t passed_targets = 0;
    std::size_t total_iters = 0;
    std::size_t total_ops = 0;
    const auto overall_start = std::chrono::steady_clock::now();

    for (const auto* target : selected) {
        const std::uint64_t name_salt = hash_target_name(target->name);
        const auto target_start = std::chrono::steady_clock::now();
        std::size_t target_iters = 0;
        std::size_t target_ops = 0;

        for (std::size_t iter = 0; ; ++iter) {
            if (opts.seconds > 0.0) {
                const double elapsed = std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - target_start
                ).count();
                if (iter > 0 && elapsed >= opts.seconds) {
                    break;
                }
            } else if (iter >= opts.iters) {
                break;
            }

            const std::uint64_t iter_seed = mod::fuzz::mix_seed(seed, name_salt, iter);
            mod::fuzz::FuzzContext ctx{
                .rng = mod::fuzz::Rng(iter_seed),
                .iter = iter,
                .steps = opts.steps,
                .iter_seed = iter_seed,
                .ops = 0,
            };

            try {
                target->fn(ctx);
            } catch (const std::exception& e) {
                std::cerr << "\nFAIL [" << target->name << "] iter=" << iter
                          << " iter_seed=" << mod::fuzz::format_hex_u64(iter_seed) << "\n"
                          << "  " << e.what() << "\n"
                          << "Reproduce:\n"
                          << "  " << argv[0] << " --target " << target->name
                          << " --seed " << seed_hex
                          << " --iters " << (iter + 1)
                          << " --steps " << opts.steps << "\n";
                return EXIT_FAILURE;
            }

            ++target_iters;
            target_ops += ctx.ops;
        }

        const double target_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - target_start
        ).count();
        ++passed_targets;
        total_iters += target_iters;
        total_ops += target_ops;

        std::cout << "  PASS: " << target->name << " (" << target_iters << " iters";
        if (opts.verbose) {
            std::cout << ", " << target_ops << " ops, " << std::fixed << std::setprecision(1)
                      << target_ms << " ms";
        }
        std::cout << ")\n" << std::flush;
    }

    const double total_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - overall_start
    ).count();
    std::cout << "\nSummary: " << passed_targets << "/" << selected.size()
              << " targets passed (" << total_iters << " iters, " << total_ops << " ops, "
              << std::fixed << std::setprecision(1) << total_ms << " ms)\n";
    return EXIT_SUCCESS;
}
