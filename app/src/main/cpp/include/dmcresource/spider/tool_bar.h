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
};

// What only the shell knows: what its view shows now.
struct ToolFacts final {
    bool uv_view{};  // the flat UV view of the model
    bool wireframe{};
    bool bones{};
    bool shadows{};
    bool stage_collision{};
    bool sound_playing{};
    bool flying{};
    bool info_shown{};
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
[[nodiscard]] HitboxStep toggle_body_collision(Session* session, int view);

}  // namespace dmcresource::spider
