#pragma once

// Spider Tarantula: one long job over many things. The same work for each,
// some at a time, a place to stop, and one result for each in the order they
// were given. A thing that fails is a result like any other: it never ends
// the job. (A few steps in a fixed order are Crusader's, plan_builder.h.)

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace dmcresource::spider::tarantula {

struct Progress final {
    std::size_t done{}, total{};
    std::size_t last{};  // the thing just finished
};

struct Control final {
    // After each thing, one call at a time, from the worker that did it; false stops: what is
    // under way is finished, nothing new begins.
    std::function<bool(const Progress&)> step;
    unsigned workers{};  // 0: as many as the machine has, no more than 8
};

template <class Result>
struct Run final {
    bool stopped{};
    std::vector<std::optional<Result>> results;  // by the thing's number; empty: not begun
};

// `work(i)` makes the result of thing i; what it throws becomes `failed(i, why)`.
template <class Result, class Work, class Failed>
[[nodiscard]] Run<Result> run(std::size_t count, Work&& work, Failed&& failed, const Control& control = {}) {
    Run<Result> out;
    out.results.resize(count);
    std::atomic<std::size_t> next{0U};
    std::atomic<bool> stop{false};
    std::mutex telling;
    std::size_t done = 0U;
    const auto worker = [&] {
        while (!stop.load()) {
            const std::size_t i = next.fetch_add(1U);
            if (i >= count) return;
            try {
                out.results[i].emplace(work(i));
            } catch (const std::exception& error) {
                out.results[i].emplace(failed(i, std::string{error.what()}));
            } catch (...) {
                out.results[i].emplace(failed(i, std::string{"an unknown failure"}));
            }
            const std::lock_guard guard{telling};
            ++done;
            if (control.step && !stop.load() && !control.step({done, count, i})) stop.store(true);
        }
    };
    unsigned workers = control.workers != 0U ? control.workers : std::clamp(std::thread::hardware_concurrency(), 1U, 8U);
    workers = static_cast<unsigned>(std::min<std::size_t>(workers, count));
    std::vector<std::thread> others;
    for (unsigned i = 1U; i < workers; ++i) {
        try {
            others.emplace_back(worker);
        } catch (...) {
            break;  // no more threads to be had: fewer do it
        }
    }
    worker();
    for (auto& other : others) other.join();
    out.stopped = done < count;
    return out;
}

}  // namespace dmcresource::spider::tarantula
