#include "dmcresource/picture_view.h"

#include <algorithm>
#include <cmath>

namespace dmcresource::picture_view {
namespace {

constexpr float kStray = 10.0F;   // dp a tap may move
constexpr float kTwice = 40.0F;   // dp between two taps
constexpr double kTapSeconds = 0.3;

[[nodiscard]] bool usable(Size a) noexcept {
    return std::isfinite(a.width) && std::isfinite(a.height) && a.width > 0.0F && a.height > 0.0F;
}

[[nodiscard]] float zoom_of(const State& state) noexcept {
    return std::isfinite(state.zoom) && state.zoom > 1.0F ? state.zoom : 1.0F;
}

void hold_inside(State& state, Size view, Size picture) noexcept {
    const float scale = fit_scale(view, picture) * zoom_of(state);
    const auto limit = [](float pan, float drawn, float room) {
        const float most = std::max(0.0F, (drawn - room) * 0.5F);
        return std::isfinite(pan) ? std::clamp(pan, -most, most) : 0.0F;
    };
    state.pan_x = limit(state.pan_x, picture.width * scale, view.width);
    state.pan_y = limit(state.pan_y, picture.height * scale, view.height);
}

}  // namespace

float fit_scale(Size view, Size picture) noexcept {
    if (!usable(view) || !usable(picture)) return 1.0F;
    return std::min(view.width / picture.width, view.height / picture.height);
}

float most_zoom(Size view, Size picture) noexcept { return std::max(kLeastMost, kPixel / fit_scale(view, picture)); }

Rect place(const State& state, Size view, Size picture) noexcept {
    if (!usable(view) || !usable(picture)) return {};
    State held = state;
    hold_inside(held, view, picture);
    const float scale = fit_scale(view, picture) * zoom_of(held);
    const float width = picture.width * scale, height = picture.height * scale;
    return {(view.width - width) * 0.5F + held.pan_x, (view.height - height) * 0.5F + held.pan_y, width, height};
}

bool zoom_at(State& state, float factor, float x, float y, Size view, Size picture) noexcept {
    if (!usable(view) || !usable(picture) || !std::isfinite(factor) || factor <= 0.0F || !std::isfinite(x) || !std::isfinite(y)) return false;
    const float before = zoom_of(state);
    const float after = std::clamp(before * factor, 1.0F, most_zoom(view, picture));
    if (after == before) return false;
    // What lies under the point stays under it.
    const float from_x = x - view.width * 0.5F, from_y = y - view.height * 0.5F;
    state.pan_x = from_x - (from_x - state.pan_x) * after / before;
    state.pan_y = from_y - (from_y - state.pan_y) * after / before;
    state.zoom = after;
    hold_inside(state, view, picture);
    return true;
}

bool move(State& state, float dx, float dy, Size view, Size picture) noexcept {
    if (!usable(view) || !usable(picture) || !std::isfinite(dx) || !std::isfinite(dy)) return false;
    const float x = state.pan_x, y = state.pan_y;
    state.pan_x += dx;
    state.pan_y += dy;
    hold_inside(state, view, picture);
    return state.pan_x != x || state.pan_y != y;
}

bool toggle(State& state, float x, float y, Size view, Size picture) noexcept {
    if (!usable(view) || !usable(picture)) return false;
    if (zoom_of(state) > 1.01F) {
        state.zoom = 1.0F;
        state.pan_x = state.pan_y = 0.0F;
        return true;
    }
    // A long page fills the view's width; a picture of the view's own shape doubles.
    const float fill = std::max(view.width / picture.width, view.height / picture.height) / fit_scale(view, picture);
    return zoom_at(state, std::max(2.0F, fill), x, y, view, picture);
}

bool touch(State& state, spider::touch::Phase phase, std::int64_t changed, std::span<const spider::touch::Finger> fingers,
           double seconds, float density, Size view, Size picture) noexcept {
    using spider::touch::Phase;
    if (phase == Phase::cancel) {
        state.fingers = 0;
        state.tap_at = 0.0;
        return false;
    }
    // The first two fingers that stay down.
    const spider::touch::Finger* on[2]{};
    int count = 0;
    for (const auto& finger : fingers) {
        if (phase == Phase::up && finger.id == changed) continue;
        if (count < 2) on[count++] = &finger;
    }
    const float dp = std::isfinite(density) && density > 0.0F ? density : 1.0F;
    if (count == 0) {
        const bool tapped = state.fingers == 1 && state.strayed <= kStray * dp && seconds - state.down_at < kTapSeconds;
        state.fingers = 0;
        if (!tapped) {
            state.tap_at = 0.0;
            return false;
        }
        const bool second = state.tap_at > 0.0 && seconds - state.tap_at < 2.0 * kTapSeconds &&
                            std::hypot(state.mid_x - state.tap_x, state.mid_y - state.tap_y) <= kTwice * dp;
        state.tap_at = second ? 0.0 : seconds;
        state.tap_x = state.mid_x;
        state.tap_y = state.mid_y;
        return second && toggle(state, state.mid_x, state.mid_y, view, picture);
    }
    const float x = count == 2 ? (on[0]->x + on[1]->x) * 0.5F : on[0]->x;
    const float y = count == 2 ? (on[0]->y + on[1]->y) * 0.5F : on[0]->y;
    const float span = count == 2 ? std::max(1.0F, std::hypot(on[0]->x - on[1]->x, on[0]->y - on[1]->y)) : 0.0F;
    bool shown = false;
    if (phase == Phase::move && count == state.fingers) {
        state.strayed += std::hypot(x - state.mid_x, y - state.mid_y);
        // A finger that may still be tapping moves nothing.
        if (count == 2 || state.strayed > kStray * dp) shown = move(state, x - state.mid_x, y - state.mid_y, view, picture);
        if (count == 2 && state.span > 0.0F) shown |= zoom_at(state, span / state.span, x, y, view, picture);
    } else {
        if (state.fingers == 0) {
            state.strayed = 0.0F;
            state.down_at = seconds;
        }
        if (count == 2) state.strayed = 1.0e6F;  // no tap any more
        state.fingers = count;
    }
    state.mid_x = x;
    state.mid_y = y;
    state.span = span;
    return shown;
}

}  // namespace dmcresource::picture_view
