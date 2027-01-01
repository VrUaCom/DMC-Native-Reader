// The shared threads: every part once, any size, errors, work inside work,
// several callers at once.
#undef NDEBUG
#include <atomic>
#include <cassert>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <vector>

#include "dmcresource/work_pool.h"

using namespace dmcresource;

int main() {
    for (const int threads : {1, 2, 5, 16, 0}) {
        work::limit_threads(threads);
        assert(work::threads() >= 1 && work::threads() <= 16);
        for (const int count : {0, 1, 2, 7, 1000}) {
            std::vector<std::atomic<int>> done(static_cast<std::size_t>(count));
            work::each(count, [&](int i) { ++done[static_cast<std::size_t>(i)]; });
            for (const auto& d : done) assert(d == 1);
        }
        for (const std::size_t size : {std::size_t{0}, std::size_t{1}, std::size_t{99}, std::size_t{100001}}) {
            std::vector<int> done(size);
            work::ranges(size, 10U, [&](std::size_t begin, std::size_t end) {
                assert(begin < end && end <= size);
                for (auto i = begin; i < end; ++i) ++done[i];
            });
            assert(std::accumulate(done.begin(), done.end(), std::size_t{0}) == size);
        }
        // An error comes out to the caller, and the next piece of work is whole.
        bool told = false;
        try {
            work::each(50, [](int i) { if (i == 20) throw std::runtime_error("part"); });
        } catch (const std::runtime_error&) { told = true; }
        assert(told);
        // Work that splits its own parts.
        std::atomic<int> inner{0};
        work::each(8, [&](int) { work::each(8, [&](int) { ++inner; }); });
        assert(inner == 64);
        // Several callers: each gets its own done.
        std::atomic<int> all{0};
        std::vector<std::thread> callers;
        for (int c = 0; c < 4; ++c)
            callers.emplace_back([&] { for (int k = 0; k < 200; ++k) work::each(9, [&](int) { ++all; }); });
        for (auto& c : callers) c.join();
        assert(all == 4 * 200 * 9);
    }
    std::cout << "work pool: ok\n";
}
