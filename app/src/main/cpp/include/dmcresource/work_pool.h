#pragma once

// The machine's cores for one piece of work at a time. The threads are started
// once and wait between the pieces: a frame does not start threads of its own.
// What is split has to give the same result in any order and on any number of
// threads; each part writes only what is its own.

#include <algorithm>
#include <cstddef>
#include <functional>

namespace dmcresource::work {

// How many threads work together, the caller's included.
[[nodiscard]] int threads() noexcept;
// For tests and measurements: as many as this (0: as the machine has).
void limit_threads(int count) noexcept;

// part(0) .. part(count - 1), the caller working too; returns when all are
// done. The first exception of a part comes out here. Inside a part, and while
// another thread has the cores, the parts run one after another.
void each(int count, const std::function<void(int)>& part);

// [0, size) in ranges of at least `least`: range(begin, end).
template <class Range>
void ranges(std::size_t size, std::size_t least, Range&& range) {
    const std::size_t many = static_cast<std::size_t>(threads()) * 4U;
    const std::size_t step = std::max({least, (size + many - 1U) / many, std::size_t{1}});
    if (size <= step) {
        if (size != 0U) range(std::size_t{0}, size);
        return;
    }
    each(static_cast<int>((size + step - 1U) / step), [&](int i) {
        const std::size_t begin = static_cast<std::size_t>(i) * step;
        range(begin, std::min(size, begin + step));
    });
}

}  // namespace dmcresource::work
