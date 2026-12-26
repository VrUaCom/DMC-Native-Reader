#pragma once

// The bar of view tools under the picture, the same in every shell: which
// buttons a file has, their order, names and what a long press (a right
// click) opens. A shell draws the buttons and runs the one that is pressed.

#include <string>
#include <vector>

#include "dmcresource/resource_session.h"

namespace dmcresource::spider {

enum class Tool : int {
    open = 1,
    reset = 2,
    export_png = 3,
    wireframe = 4,
    bones = 5,
    shadows = 6,
    hitboxes = 7,         // next_hitboxes
    body_collision = 8,   // toggle_body_collision
    stage_collision = 9,
    sound = 10,
    fly = 11,
    break_room = 12,
    uv_maps = 13,
    game_camera = 14,     // Companion::StageGameCamera
    info = 15,
    // The photo camera (spider/camera.h), for a shell without a camera bar of its own.
    camera_mode = 16,
    picture = 17,
    raw_picture = 18,
    video = 19,
    focus_near = 20,
    focus_far = 21,
    focus_lock = 22,
    level = 23,
    camera_settings = 24,
    bounds = 25,
    normals = 26,
    tilt_left = 27,       // tilt_camera(-1)
    tilt_right = 28,      // tilt_camera(+1)
    polarizer = 29,       // turn_filter
    lights = 30,          // light_scene::next_view
    light_before = 31,    // light_scene::step(-1)
    light_next = 32,      // light_scene::step(+1)
    places = 33,          // place_scene::next_view
    flat = 34,            // flat_view::toggle, then the session is shown anew
};

// What only the shell knows: what its view shows now.
struct ToolFacts final {
    bool uv_view{};  // the flat UV view of the model
    bool wireframe{};
    bool bones{};
    bool shadows{};
    bool bounds{};
    bool normals{};
    bool stage_collision{};
    bool sound_playing{};
    bool flying{};
    bool info_shown{};
    bool camera_tools{};  // the photo camera's buttons belong in this bar
    bool recording{};
    int hitboxes{};  // HitboxView of next_hitboxes
};

struct ToolButton final {
    Tool id{};
    std::string glyph;   // for a square button
    std::string name;    // one short word
    std::string help;    // what a press does
    std::string detail;  // what a long press opens; empty: nothing
    bool on{};
};

// Only the buttons that do something for this file, in order.
[[nodiscard]] std::vector<ToolButton> tool_bar(const Session* session, const ToolFacts& facts);

// The character's collision on the view: hidden, every attack (-1), one
// attack (its id, 0 and up) or the body (hurt and push).
struct HitboxView final {
    static constexpr int hidden = -2;
    static constexpr int all = -1;
    static constexpr int body = -3;
};

struct HitboxStep final {
    int view{HitboxView::hidden};
    std::string message;
};

// Hidden, every attack, each attack in turn, hidden. Selects it in the session.
[[nodiscard]] HitboxStep next_hitboxes(Session* session, int view);
// The camera tools' steps, with the line to show: a degree of roll (`way` -1
// or 1) and an eighth of a turn of the polarizer's ring.
[[nodiscard]] std::string tilt_camera(int way);
[[nodiscard]] std::string turn_filter();
[[nodiscard]] HitboxStep toggle_body_collision(Session* session, int view);

}  // namespace dmcresource::spider
