#pragma once

#include <string>
#include <string_view>

namespace mod::base64 {

[[nodiscard]] std::string encode(std::string_view data);

} // namespace mod::base64
