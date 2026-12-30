#pragma once

// Fingers on the view: one recogniser for every touch screen. A shell hands
// over what its fingers do and how much time passes; the core moves the view
// and says what the shell has to do (a tap, a picture, the next motion).
//
//   one finger    turns the view, a flick keeps it turning; tap, double tap,
//                 long press (then a drag scrubs a motion); from an edge: the
//                 motion before / after, the bars; in camera mode the right
//                 edge is the focus ring
//   two           pan, pinch, twist; one held and the other slid up / down on
//                 the other half: the camera itself moves; held together: the
//                 camera moves sideways without a zoom; camera mode: a tap
//                 levels it, a twist turns the polarizer
//   three         a tap takes a picture, a swipe the position before / after,
//                 two twisted round a held one turn the camera; camera mode:
//                 roll and exposure
//   four          a tap: the camera follows the model, or stays

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "dmcresource/view_gesture.h"

namespace dmcresource::spider::touch {

// What the user may switch off (the Gestures window).
enum Gesture : std::uint32_t {
    kPan = 1U << 0U,
    kDoubleTap = 1U << 1U,
    kEdgeMotion = 1U << 2U,
    kTapPause = 1U << 3U,
    kFling = 1U << 4U,
    kScrub = 1U << 5U,
    kTwist = 1U << 6U,
    kThreeSwipe = 1U << 7U,
    kTopUi = 1U << 8U,
    kBone = 1U << 9U,
    kScreenshot = 1U << 10U,
    kFollow = 1U << 11U,
    kDolly = 1U << 12U,
    kClosePan = 1U << 13U,
    kTurn = 1U << 14U,
    kAllGestures = (1U << 15U) - 1U
};

// Each with what it does, in the order of the Gestures window. One finger
// turning the view and a pinch are always on.
[[nodiscard]] std::vector<std::pair<Gesture, std::string>> gesture_list();
inline constexpr const char* kGesturesAlways = "Always on: one finger turns the view, pinch zooms.";

enum class Phase : int { down = 0, move = 1, up = 2, cancel = 3 };

struct Finger final {
    std::int64_t id{};
    float x{};  // view pixels
    float y{};
};

struct Surface final {
    int width{1};
    int height{1};
    float density{1.0F};   // pixels per dp (point)
    float per_mm{6.3F};    // pixels per millimetre of the glass
    std::uint32_t allowed{kAllGestures};
    bool room_shown{};     // a twist turns the model in its room
    bool flat{};           // the UV layout: a canvas, moved and enlarged
};

struct View final {
    view_gesture::Orbit orbit;
    float dolly{};
    bool follow{};
};

enum class Act : int {
    moved = 1,          // the view changed: draw it
    tap = 2,            // at x, y; value 1: in camera mode
    double_tap = 3,     // the same
    hold = 4,           // the same; the shell may answer with scrub()
    scrub = 5,          // by `value` motion frames
    scrub_end = 6,
    step_motion = 7,    // value -1 / 1
    step_variant = 8,   // value -1 / 1
    toggle_bars = 9,
    take_picture = 10,
    step_exposure = 11, // value -1 / 1
    level = 12,         // level the camera
    say = 13,           // show `line`
    camera_taken = 14,  // a cutscene's camera is the finger's now
    show_zoom = 15,     // read-out at x, y: value the zoom; line as text
    show_dolly = 16,    // x, y the held finger, x2, y2 the moving one; value units, value2 1: to a target
    show_turn = 17,     // x, y the held finger; value degrees
    fade_readout = 18,
    drop_readout = 19,
    follow = 20         // value 1 / 0, line to show
};

struct Event final {
    Act act{};
    float x{};
    float y{};
    float x2{};
    float y2{};
    float value{};
    float value2{};
    std::string line{};
};

// What the recogniser asks for only when a gesture needs it (both may wait
// for a frame being drawn).
struct Host final {
    // A cutscene drives the camera: the view it stands at now, taken from it.
    std::function<std::optional<view_gesture::Orbit>()> take_camera;
    // Framing distance in model units and the dolly's limit.
    std::function<std::pair<float, float>()> camera_metrics;
};

class Recogniser final {
public:
    // `fingers`: every finger on the view, the one going up too; `changed`:
    // the finger that came down or goes up. `seconds`: any clock that runs on.
    std::vector<Event> touch(Phase phase, std::int64_t changed, std::span<const Finger> fingers, double seconds,
                             const Surface& surface, const Host& host, View* view);
    // Time passing: a long press, a lone tap, the turn after a flick. Called
    // with every drawn frame while busy().
    std::vector<Event> tick(double seconds, const Surface& surface, View* view);
    [[nodiscard]] bool busy() const noexcept;
    // Fingers are down, or the view still turns.
    [[nodiscard]] bool moving() const noexcept;
    // The held finger steps through the motion from now on.
    void scrub() noexcept;
    // Forgets everything (another file, a reset view, flying).
    void clear() noexcept;

private:
    enum class Edge { none, left, right, top, focus };
    enum class Pair { undecided, normal, dolly, close_pan };
    enum class Triple { undecided, normal, turn };
    enum class Camera3 { undecided, roll, exposure };
    struct Sample { double at{}; float x{}, y{}; };

    void claim(const Host& host, View* view, std::vector<Event>* out);
    void begin_multi(std::span<const Finger> fingers, std::int64_t skip);
    void begin_pair(std::span<const Finger> fingers, const Surface& surface);
    void begin_triple(std::span<const Finger> fingers, const Surface& surface);
    void decide_pair(std::span<const Finger> fingers, const Surface& surface, const Host& host, View* view, std::vector<Event>* out);
    void decide_triple(std::span<const Finger> fingers, const Surface& surface, std::vector<Event>* out);
    void move_one(const Finger& finger, const Surface& surface, const Host& host, View* view, std::vector<Event>* out);
    void move_flat(std::span<const Finger> fingers, const Surface& surface, View* view, std::vector<Event>* out);
    void move_many(std::span<const Finger> fingers, const Surface& surface, const Host& host, View* view, std::vector<Event>* out);
    void move_dolly(std::span<const Finger> fingers, const Surface& surface, View* view, std::vector<Event>* out);
    void move_turn(std::span<const Finger> fingers, View* view, std::vector<Event>* out);
    void move_camera3(std::span<const Finger> fingers, float y, const Surface& surface, std::vector<Event>* out);
    void finish(const Finger& last, double seconds, const Surface& surface, View* view, std::vector<Event>* out);
    void end_readouts(std::vector<Event>* out);

    bool down_{};
    bool camera_{};        // camera mode, read when the touch began
    bool claimed_{};
    int most_{};           // fingers at once in this touch
    std::int64_t turning_{-1};  // the finger that turns the view
    float last_x_{}, last_y_{}, down_x_{}, down_y_{};
    double down_at_{};
    bool strayed_{};       // it moved too far for a tap
    bool held_{}, scrubbing_{}, second_{};
    Edge edge_{};
    std::vector<Sample> path_;

    bool tap_waits_{};
    float tap_x_{}, tap_y_{};
    double tap_at_{};

    int count_{};
    float mid_x_{}, mid_y_{}, many_x_{}, many_y_{}, angle_{};
    std::size_t flat_count_{};  // the UV layout: the fingers its middle and span are of
    float flat_x_{}, flat_y_{}, flat_span_{};
    float shift_{};
    bool shift_taken_{};
    Pair pair_{Pair::normal};
    std::array<Finger, 2> pair_from_{};
    bool pair_close_{}, zoom_shown_{};
    float span_{}, span_zoom_{1.0F}, touch_zoom_{1.0F};
    std::int64_t hold_id_{-1}, drag_id_{-1};
    float drag_y_{}, dolly_base_{}, dolly_limit_{0.9F};
    Triple triple_{Triple::normal};
    std::array<Finger, 3> triple_from_{};
    std::array<std::int64_t, 2> twist_ids_{};
    bool turned_{};
    float turn_angle_{}, turn_total_{};
    Camera3 camera3_{Camera3::undecided};
    bool camera3_used_{};
    float camera3_from_{}, camera3_angle_{}, camera3_y_{}, exposure_y_{};

    view_gesture::Spin spin_{};
    double spin_at_{};
};

}  // namespace dmcresource::spider::touch
