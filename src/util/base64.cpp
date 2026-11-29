#include "util/base64.hpp"

#include <array>
#include <cstddef>

namespace mod::base64 {

std::string encode(std::string_view data) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);

    std::size_t i = 0;
    while (i + 3 <= data.size()) {
        const auto b0 = static_cast<unsigned char>(data[i]);
        const auto b1 = static_cast<unsigned char>(data[i + 1]);
        const auto b2 = static_cast<unsigned char>(data[i + 2]);
        out.push_back(kAlphabet[(b0 >> 2) & 0x3Fu]);
        out.push_back(kAlphabet[((b0 & 0x03u) << 4) | ((b1 >> 4) & 0x0Fu)]);
        out.push_back(kAlphabet[((b1 & 0x0Fu) << 2) | ((b2 >> 6) & 0x03u)]);
        out.push_back(kAlphabet[b2 & 0x3Fu]);
        i += 3;
    }

    const std::size_t rem = data.size() - i;
    if (rem == 1) {
        const auto b0 = static_cast<unsigned char>(data[i]);
        out.push_back(kAlphabet[(b0 >> 2) & 0x3Fu]);
        out.push_back(kAlphabet[(b0 & 0x03u) << 4]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        const auto b0 = static_cast<unsigned char>(data[i]);
        const auto b1 = static_cast<unsigned char>(data[i + 1]);
        out.push_back(kAlphabet[(b0 >> 2) & 0x3Fu]);
        out.push_back(kAlphabet[((b0 & 0x03u) << 4) | ((b1 >> 4) & 0x0Fu)]);
        out.push_back(kAlphabet[(b1 & 0x0Fu) << 2]);
        out.push_back('=');
    }

    return out;
}

} // namespace mod::base64
