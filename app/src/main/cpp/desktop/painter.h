// Draws the view on a thread of its own, so a slow frame does not stop the
// window: one frame at a time, and while it is drawn the window goes on with
// the picture it has.
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "dmc_reader.h"

namespace dmc_desktop {

class Painter final {
public:
    using Session = std::shared_ptr<dmc_session>;
    Painter() = default;
    Painter(const Painter&) = delete;
    Painter& operator=(const Painter&) = delete;
    ~Painter() {
        {
            const std::lock_guard guard{lock_};
            ends_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    [[nodiscard]] bool busy() const {
        const std::lock_guard guard{lock_};
        return stage_ == Stage::asked;
    }
    // Only when not busy.
    void ask(Session session, int width, int height, const dmc_view& view) {
        {
            const std::lock_guard guard{lock_};
            session_ = std::move(session);
            width_ = width;
            height_ = height;
            view_ = view;
            stage_ = Stage::asked;
            unwanted_ = false;
        }
        if (!thread_.joinable()) thread_ = std::thread([this] { work(); });
        wake_.notify_all();
    }
    // The frame asked for, once it is drawn; waits for it no longer than this.
    bool take(std::chrono::milliseconds wait, int* width, int* height, std::vector<std::uint8_t>* rgba, int* result) {
        std::unique_lock guard{lock_};
        if (!done_.wait_for(guard, wait, [this] { return stage_ != Stage::asked; }) || stage_ != Stage::drawn) return false;
        stage_ = Stage::idle;
        if (unwanted_) return false;
        *width = width_;
        *height = height_;
        *result = result_;
        rgba->swap(rgba_);
        return true;
    }
    // What is being drawn belongs to something no longer shown.
    void forget() {
        const std::lock_guard guard{lock_};
        unwanted_ = true;
    }
    void finish() {
        std::unique_lock guard{lock_};
        done_.wait(guard, [this] { return stage_ != Stage::asked; });
    }

private:
    enum class Stage { idle, asked, drawn };
    void work() {
        for (std::unique_lock guard{lock_};;) {
            wake_.wait(guard, [this] { return ends_ || stage_ == Stage::asked; });
            if (stage_ != Stage::asked) return;
            Session session = std::move(session_);
            session_.reset();
            const dmc_view view = view_;
            const int width = width_, height = height_;
            guard.unlock();
            int result = 0;
            try {
                rgba_.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U);
                result = dmc_render(session.get(), width, height, &view, rgba_.data(), rgba_.size());
            } catch (...) {
                result = 0;  // no memory for the picture
            }
            if (result == 0) rgba_.clear();
            session.reset();
            guard.lock();
            result_ = result;
            stage_ = Stage::drawn;
            done_.notify_all();
        }
    }

    mutable std::mutex lock_;
    std::condition_variable wake_, done_;
    Stage stage_{Stage::idle};
    bool ends_{}, unwanted_{};
    Session session_;
    int width_{}, height_{}, result_{};
    dmc_view view_{};
    std::vector<std::uint8_t> rgba_;  // the painter's while asked
    std::thread thread_;
};

}  // namespace dmc_desktop
