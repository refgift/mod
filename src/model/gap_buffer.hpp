#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace mod {

class GapBuffer {
public:
    GapBuffer() = default;
    explicit GapBuffer(std::string_view initial);

    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] char at(std::size_t pos) const noexcept;
    [[nodiscard]] std::size_t capacity_bytes() const noexcept;

    [[nodiscard]] std::string to_string() const;
    void append_to(std::string& out) const;
    void append_range_to(std::size_t pos, std::size_t count, std::string& out) const;

    void insert(std::size_t pos, char c);
    void insert(std::size_t pos, std::string_view s);
    void erase(std::size_t pos, std::size_t count = 1) noexcept;
    [[nodiscard]] GapBuffer split_off(std::size_t pos);

private:
    void move_gap(std::size_t pos) noexcept;
    void grow_gap(std::size_t needed);

    std::vector<char> storage_;
    std::size_t gap_start_ = 0;
    std::size_t gap_end_ = 0;
};

} // namespace mod
