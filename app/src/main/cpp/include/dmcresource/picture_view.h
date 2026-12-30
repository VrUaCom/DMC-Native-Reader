#pragma once

// Looking at a flat picture (a font, a texture, a page of text): it starts
// whole, is enlarged about the finger or the pointer and moved under it, and
// never leaves the view. One set of rules for every shell; pure functions on
// a value. Coordinates are the view's pixels, from its top left.

#include <cstdint>
#include <span>

#include "dmcresource/spider/touch.h"

namespace dmcresource::picture_view {

struct Size final {
    float width{};
    float height{};
};

struct Rect final {
    float x{};
    float y{};
    float width{};
    float height{};
};

// All zero: the whole picture, no finger down.
struct State final {
    float zoom{};  // 1 (or 0): the whole picture fits
    float pan_x{};
    float pan_y{};  // the picture's middle from the view's
    // The touch under way.
    int fingers{};
    float mid_x{}, mid_y{}, span{};
    float strayed{};
    double down_at{};
    double tap_at{};
    float tap_x{}, tap_y{};
};

inline constexpr float kPixel = 16.0F;  // the closest: a picture's pixel over this many of the view's
inline constexpr float kLeastMost = 8.0F;

[[nodiscard]] float fit_scale(Size view, Size picture) noexcept;
[[nodiscard]] float most_zoom(Size view, Size picture) noexcept;
// Where the picture is drawn now.
[[nodiscard]] Rect place(const State& state, Size view, Size picture) noexcept;
// Each: whether anything changed.
bool zoom_at(State& state, float factor, float x, float y, Size view, Size picture) noexcept;
bool move(State& state, float dx, float dy, Size view, Size picture) noexcept;
// A double tap or click: filling the view about that point, or whole again.
bool toggle(State& state, float x, float y, Size view, Size picture) noexcept;
// One finger moves, two enlarge and move, two taps toggle. `fingers`: every
// finger on the view, the one going up (`changed`) too.
bool touch(State& state, spider::touch::Phase phase, std::int64_t changed, std::span<const spider::touch::Finger> fingers,
           double seconds, float density, Size view, Size picture) noexcept;

}  // namespace dmcresource::picture_view
