#pragma once

// The phone in a headset with lenses: two eyes, the head as the camera, and
// the picture bent so that the lens straightens it again.
//
// A shell hands over how the phone is turned (and, where it can, how far it
// walked), the size of the glass in pixels and per millimetre, and a button
// pressed; it shows the frames. What the lenses need, where the eyes stand,
// how large the world is and what the button does are decided here.

#include <array>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include "dmcresource/resource_session.h"
#include "dmcresource/spider/stage_actions.h"
#include "dmcresource/view_gpu.h"

namespace dmcresource::spider::headset {

// The screen behind the lenses, held sideways.
struct Screen final {
    int width{}, height{};
    float per_mm_x{}, per_mm_y{};  // pixels a millimetre
};

// What a headset's maker tells of it (Google Cardboard's terms).
struct Lenses final {
    float between_mm{};    // from one lens' middle to the other's
    float to_screen_mm{};
    float bottom_mm{};     // from the tray the phone stands on to the lenses; 0: they are at the screen's middle
    float k1{}, k2{};      // tan(seen) = tan(screen) * (1 + k1 r^2 + k2 r^4)
    float field{};         // radians from a lens' middle to the edge of what it shows
};

// The numbers of a frame, the same for the chip and the CPU: EyeWarp without
// its eye. `side`: the longest side an eye's picture may have.
[[nodiscard]] EyeWarp bend(const Screen& screen, const Lenses& lenses, int side);
// Where the eye's picture (0..1, rows down) is seen at a pixel of the screen;
// nothing: dark. `turn`: from the head now to the head the picture was drawn for.
[[nodiscard]] std::optional<std::array<float, 2>> seen_at(const EyeWarp& warp, int eye, float x, float y,
                                                          const std::array<float, 9>& turn) noexcept;
// Both pictures as the screen shows them.
[[nodiscard]] RgbaImage through_lenses(const EyeWarp& warp, const RgbaImage& left, const RgbaImage& right,
                                       const std::array<float, 9>& turn);

// How the head is turned: radians, as the camera's (view_renderer.h).
struct Turn final { float yaw{}, pitch{}, roll{}; };
// From directions seen with the head `now` to the camera's they were drawn with.
[[nodiscard]] std::array<float, 9> between(const Turn& drawn, const Turn& now) noexcept;

class Headset final {
public:
    // What the user chose, one short text the shell stores.
    void restore(std::string_view text);
    [[nodiscard]] std::string text() const;
    // The choices before the phone goes in; press() takes an item's id and
    // moves to the next value.
    [[nodiscard]] actions::Menu choices() const;
    void press(int id);

    // The head stands where the view's camera does, level, facing what it
    // faces. False: there is no scene to stand in.
    bool enter(const Session* session, int width, int height, float yaw, float zoom, std::uint32_t render_flags,
               const ViewControls& controls);
    void leave() noexcept;
    [[nodiscard]] bool worn() const noexcept;

    // The phone's sensors, from any thread: heading to the right, elevation
    // up, roll clockwise (radians); metres walked as it faces.
    void turn(float heading, float elevation, float roll) noexcept;
    void walk(float forward, float right, float up) noexcept;

    // The headset's one button, or a touch of the glass.
    enum class Tap : int { Once = 0, Twice = 1, Held = 2 };
    // What the shell does then; facing ahead again is done here.
    enum class Step : int { None = 0, PlayOrPause = 1, NextMotion = 2 };
    Step tap(Tap tap) noexcept;

    // The eyes' places and the turn a frame is drawn with.
    struct Eyes final {
        Turn turn;
        std::array<Vec3, 2> at{};  // left, right
    };
    [[nodiscard]] Eyes eyes() const noexcept;

    // One frame. Empty pixels with a size: it is on the view's window
    // already; a width of 0: nothing could be drawn.
    [[nodiscard]] RgbaImage render(const Session* session, const Screen& screen, std::uint32_t render_flags, bool present);

private:
    [[nodiscard]] Turn head() const noexcept;
    [[nodiscard]] float units() const noexcept;  // of the scene to a metre
    [[nodiscard]] Lenses lenses() const noexcept;

    mutable std::mutex lock_;
    bool worn_{};
    Vec3 neck_{};        // where the head turns about
    float yaw_{};        // of the camera when the phone faced `heading_`
    std::optional<float> heading_;
    Turn phone_{};
    bool walks_{};
    std::array<int, 5> chosen_{1, 2, 2, 2, 1};
};

// The process' one headset.
[[nodiscard]] Headset& worn() noexcept;

}  // namespace dmcresource::spider::headset
