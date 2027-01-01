#include "dmcresource/work_pool.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <mutex>
#include <thread>
#include <utility>

namespace dmcresource::work {
namespace {

std::atomic<int> g_limit{0};
thread_local bool t_inside = false;  // this thread is at work on a part

struct Pool final {
    std::mutex turn;  // one piece of work at a time
    std::mutex lock;
    std::condition_variable begin, done;
    const std::function<void(int)>* part{};
    int count{}, wanted{};  // parts, and the threads that may help
    int started{}, joined{}, busy{};
    std::uint64_t piece{};
    std::atomic<int> next{0};
    std::exception_ptr failed;

    void work(const std::function<void(int)>& todo, int parts) {
        t_inside = true;
        for (int i = next.fetch_add(1); i < parts; i = next.fetch_add(1)) {
            try {
                todo(i);
            } catch (...) {
                const std::lock_guard guard{lock};
                if (!failed) failed = std::current_exception();
                next.store(parts);
            }
        }
        t_inside = false;
    }
    void helper() {
        std::uint64_t seen = 0U;
        for (std::unique_lock guard{lock};;) {
            begin.wait(guard, [&] { return piece != seen && part != nullptr && joined < wanted; });
            seen = piece;
            ++joined;
            ++busy;
            const auto& todo = *part;
            const int parts = count;
            guard.unlock();
            work(todo, parts);
            guard.lock();
            if (--busy == 0) done.notify_all();
        }
    }
    void run(int parts, const std::function<void(int)>& todo, int helpers) {
        std::unique_lock guard{lock};
        try {
            for (; started < helpers; ++started) std::thread([this] { helper(); }).detach();
        } catch (...) {
            // No more threads: the ones there are, and the caller, do it all.
        }
        failed = nullptr;
        next.store(0);
        part = &todo;
        count = parts;
        wanted = helpers;
        joined = 0;
        ++piece;
        guard.unlock();
        if (helpers == 1) begin.notify_one(); else begin.notify_all();
        work(todo, parts);
        guard.lock();
        part = nullptr;  // who has not come yet stays away
        done.wait(guard, [&] { return busy == 0; });
        if (failed) std::rethrow_exception(std::exchange(failed, nullptr));
    }
};

// Never taken down: its threads may still wait when the process ends.
Pool& pool() {
    static Pool* const shared = new Pool;
    return *shared;
}

int machine() noexcept {
    static const int cores = std::clamp(static_cast<int>(std::thread::hardware_concurrency()), 1, 16);
    return cores;
}

}  // namespace

int threads() noexcept {
    const int limit = g_limit.load(std::memory_order_relaxed);
    return limit > 0 ? std::min(limit, 16) : machine();
}
void limit_threads(int count) noexcept { g_limit.store(std::max(0, count)); }

void each(int count, const std::function<void(int)>& part) {
    if (count <= 0) return;
    const int helpers = std::min(threads(), count) - 1;
    if (helpers > 0 && !t_inside) {
        auto& shared = pool();
        if (const std::unique_lock turn{shared.turn, std::try_to_lock}; turn.owns_lock()) {
            shared.run(count, part, helpers);
            return;
        }
    }
    for (int i = 0; i < count; ++i) part(i);
}

}  // namespace dmcresource::work
