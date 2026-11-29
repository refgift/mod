#include "model/gap_buffer.hpp"

#include <algorithm>
#include <cstring>

namespace mod {

GapBuffer::GapBuffer(std::string_view initial) {
    if (initial.empty()) {
        return;
    }
    const std::size_t gap = 16;
    storage_.resize(initial.size() + gap);
    std::memcpy(storage_.data(), initial.data(), initial.size());
    gap_start_ = initial.size();
    gap_end_ = storage_.size();
}

std::size_t GapBuffer::size() const noexcept {
    return storage_.size() - (gap_end_ - gap_start_);
}

bool GapBuffer::empty() const noexcept {
    return size() == 0;
}

char GapBuffer::at(std::size_t pos) const noexcept {
    if (pos < gap_start_) {
        return storage_[pos];
    }
    return storage_[pos + (gap_end_ - gap_start_)];
}

std::size_t GapBuffer::capacity_bytes() const noexcept {
    return storage_.capacity();
}

std::string GapBuffer::to_string() const {
    std::string out;
    out.reserve(size());
    append_to(out);
    return out;
}

void GapBuffer::append_to(std::string& out) const {
    if (gap_start_ > 0) {
        out.append(storage_.data(), gap_start_);
    }
    const std::size_t suffix_len = storage_.size() - gap_end_;
    if (suffix_len > 0) {
        out.append(storage_.data() + gap_end_, suffix_len);
    }
}

void GapBuffer::append_range_to(std::size_t pos, std::size_t count, std::string& out) const {
    const std::size_t n = size();
    if (pos >= n || count == 0) {
        return;
    }
    count = std::min(count, n - pos);

    if (pos < gap_start_) {
        const std::size_t first_part = std::min(count, gap_start_ - pos);
        out.append(storage_.data() + pos, first_part);
        pos += first_part;
        count -= first_part;
    }
    if (count > 0) {
        const std::size_t phys = pos + (gap_end_ - gap_start_);
        out.append(storage_.data() + phys, count);
    }
}

void GapBuffer::move_gap(std::size_t pos) noexcept {
    const std::size_t n = size();
    pos = std::min(pos, n);
    if (pos == gap_start_) {
        return;
    }
    if (pos < gap_start_) {
        const std::size_t delta = gap_start_ - pos;
        std::memmove(storage_.data() + gap_end_ - delta, storage_.data() + pos, delta);
        gap_start_ = pos;
        gap_end_ -= delta;
    } else {
        const std::size_t delta = pos - gap_start_;
        std::memmove(storage_.data() + gap_start_, storage_.data() + gap_end_, delta);
        gap_start_ = pos;
        gap_end_ += delta;
    }
}

void GapBuffer::grow_gap(std::size_t needed) {
    const std::size_t current_gap = gap_end_ - gap_start_;
    if (current_gap >= needed) {
        return;
    }
    const std::size_t used = size();
    const std::size_t min_size = used + needed + 16;
    const std::size_t new_size = std::max(storage_.size() * 2, min_size);
    std::vector<char> next(new_size);

    if (gap_start_ > 0) {
        std::memcpy(next.data(), storage_.data(), gap_start_);
    }
    const std::size_t suffix_len = storage_.size() - gap_end_;
    const std::size_t new_gap_end = new_size - suffix_len;
    if (suffix_len > 0) {
        std::memcpy(next.data() + new_gap_end, storage_.data() + gap_end_, suffix_len);
    }

    storage_ = std::move(next);
    gap_end_ = new_gap_end;
}

void GapBuffer::insert(std::size_t pos, char c) {
    insert(pos, std::string_view(&c, 1));
}

void GapBuffer::insert(std::size_t pos, std::string_view s) {
    if (s.empty()) {
        return;
    }
    pos = std::min(pos, size());
    move_gap(pos);
    grow_gap(s.size());
    std::memcpy(storage_.data() + gap_start_, s.data(), s.size());
    gap_start_ += s.size();
}

void GapBuffer::erase(std::size_t pos, std::size_t count) noexcept {
    const std::size_t n = size();
    if (pos >= n || count == 0) {
        return;
    }
    count = std::min(count, n - pos);
    move_gap(pos);
    gap_end_ += count;
}

GapBuffer GapBuffer::split_off(std::size_t pos) {
    pos = std::min(pos, size());
    move_gap(pos);
    const std::size_t suffix_len = storage_.size() - gap_end_;
    GapBuffer tail(std::string_view(storage_.data() + gap_end_, suffix_len));
    gap_end_ = storage_.size();
    return tail;
}

} // namespace mod
