#include "dmcresource/spider/tool_bar.h"

#include <algorithm>
#include <cstdio>
#include <numbers>

#include "dmcresource/collision_debug.h"
#include "dmcresource/flat_view.h"
#include "dmcresource/light_scene.h"
#include "dmcresource/spider/black_widow.h"
#include "dmcresource/spider/camera.h"

namespace dmcresource::spider {
namespace {

namespace widow = black_widow;
using Flag = widow::StateFlag;

constexpr std::uint8_t kHit = 1U, kBody = 2U | 4U;  // collision_debug.h: hit, hurt, push

}  // namespace

std::vector<ToolButton> tool_bar(const Session* session, const ToolFacts& facts) {
    std::vector<ToolButton> bar;
    const auto add = [&](Tool id, const char* glyph, const char* name, const char* help, const char* detail = "", bool on = false) {
        bar.push_back({id, glyph, name, help, detail, on});
    };
    if (session == nullptr) {
        add(Tool::open, "\xE2\x86\x91", "Open", "Open a resource, or several MOD files as one model");
        return bar;
    }
    const auto state = black_widow_state(session);
    const auto has = [state](Flag flag) { return widow::has_state(state, flag); };
    const bool view = !facts.uv_view;

    const bool photo = facts.camera_tools && view && has(Flag::CanRender) && !has(Flag::CanExportPng);
    if (photo && camera::finder_on()) {
        // The viewfinder is up: the camera's own buttons, as on the phone.
        add(Tool::camera_mode, "\xE2\x86\xA9", "Exit", "Back to the scene", "", true);
        add(Tool::picture, "\xF0\x9F\x93\xB7", "Picture", "Take a picture");
        add(Tool::raw_picture, "RAW", "RAW", "Take a RAW picture (DNG)");
        add(Tool::video, facts.recording ? "\xE2\x96\xA0" : "\xF0\x9F\x8E\xA5", facts.recording ? "Stop" : "Video",
            facts.recording ? "Stop recording" : "Record a video", "", facts.recording);
        add(Tool::focus_near, "\xE2\x88\x92", "Near", "Focus ring: nearer");
        add(Tool::focus_far, "+", "Far", "Focus ring: farther");
        add(Tool::focus_lock, "AF", "AF lock", "Lock the focus where it is, or let it go");
        add(Tool::tilt_left, "\xE2\x86\xBA", "Tilt -", "Tilt the camera a degree to the left");
        add(Tool::tilt_right, "\xE2\x86\xBB", "Tilt +", "Tilt the camera a degree to the right");
        add(Tool::level, "\xE2\x8A\x96", "Level", "Level the camera");
        if (camera::polarizer_turnable()) add(Tool::polarizer, "CPL", "CPL", "Turn the polarizer's ring");
        add(Tool::camera_settings, "\xF0\x9F\x8E\x9B", "Setup", "Camera settings");
        add(Tool::reset, "\xF0\x9F\x94\x84", "Reset", "Reset the view");
        if (has(Flag::CanFly)) add(Tool::fly, "\xE2\x9C\x88", "Fly", "Fly: the camera moves through the scene", "", facts.flying);
        return bar;
    }
    if (has(Flag::CanExportPng)) {
        const bool many = session_child_count(session) > 0U;
        add(Tool::export_png, "\xE2\x86\x93", "PNG", many ? "Export all images as PNG" : "Export the image as PNG");
    } else if (has(Flag::CanRender)) {
        add(Tool::reset, "\xF0\x9F\x94\x84", "Reset", "Reset the view");
    }
    if (has(Flag::CanWireframe) || has(Flag::CanInspectMeshes))
        add(Tool::wireframe, "W", "Wire", "Wireframe", has(Flag::CanInspectMeshes) ? "Meshes" : "", facts.wireframe);
    if ((view && has(Flag::CanShowHierarchy)) || has(Flag::CanInspectHierarchy))
        add(Tool::bones, "\xF0\x9F\xA6\xB4", "Bones", "Bones / hierarchy", has(Flag::CanInspectHierarchy) ? "Hierarchy" : "", facts.bones);
    // Beside the wireframe, where they are read; or while one is on.
    if (view && has(Flag::CanWireframe) && (facts.wireframe || facts.bounds || facts.normals)) {
        add(Tool::bounds, "\xE2\x96\xAD", "Bounds", "The model's bounds", "", facts.bounds);
        add(Tool::normals, "\xE2\x86\x97", "Normals", "The surfaces' normals", "", facts.normals);
    }
    if (view && has(Flag::CanShowShadows)) add(Tool::shadows, "\xE2\x97\x90", "Shadow", "Shadows (SHW)", "", facts.shadows);
    if (view && has(Flag::CanShowHitboxes)) {
        add(Tool::hitboxes, "\xE2\x97\x8E", "Hits", "Attack collision: every attack, each in turn, off", "Collision report",
            facts.hitboxes >= HitboxView::all);
        add(Tool::body_collision, "\xF0\x9F\x9B\xA1", "Body", "Body collision: where the character is struck and what bumps",
            "Collision report", facts.hitboxes == HitboxView::body);
    }
    if (view && has(Flag::CanShowStageCollision))
        add(Tool::stage_collision, "\xE2\x96\xA6", "Stage", "Stage collision (HITS)", "Stage collision report", facts.stage_collision);
    if (view && has(Flag::CanShowLights)) {
        const bool shown = light_scene::view(session) != light_scene::View::hidden;
        add(Tool::lights, "\xF0\x9F\x92\xA1", "Lights", "Lights: with how far each shines, the stage's, the characters', the lamps alone, off", "Lights", shown);
        if (shown) {
            add(Tool::light_before, "\xE2\x97\x80", "Light -", "The light before");
            add(Tool::light_next, "\xE2\x96\xB6", "Light +", "The next light");
        }
    }
    if (view && flat_view::available(session)) {
        const bool flat = flat_view::on(session);
        add(Tool::flat, flat ? "3D" : "2D", flat ? "3D" : "2D", flat ? "In space" : "Flat: the plan from above", "", flat);
    }
    if (view && session->renderable && session->places->config != nullptr)
        add(Tool::places, "\xF0\x9F\x93\x8D", "Places", "Places: spawn points, zones, cameras, items, effects; each kind in turn, off", "",
            session->places->view != place_scene::kHidden);
    if (has(Flag::CanPlaySound))
        add(Tool::sound, facts.sound_playing ? "\xE2\x96\xA0" : "\xE2\x96\xB6", "Sound", facts.sound_playing ? "Stop the sound" : "Play the sound",
            "Sounds", facts.sound_playing);
    if (view && has(Flag::CanFly)) add(Tool::fly, "\xE2\x9C\x88", "Fly", "Fly: the camera moves through the scene", "", facts.flying);
    if (view && has(Flag::CanBreakRoom))
        add(Tool::break_room, "\xE2\x9C\x96", "Break", "Break the stage's objects", "", has(Flag::RoomBroken));
    if (has(Flag::CanShowUv) || has(Flag::CanInspectUv))
        add(Tool::uv_maps, "UV", "UV", "UV maps, one per texture", has(Flag::CanInspectUv) ? "UV" : "", facts.uv_view);
    if (has(Flag::CanGameCamera)) add(Tool::game_camera, "\xF0\x9F\x8E\xA5", "Camera", "Game camera: the next spawn point");
    if (has(Flag::CanInspect)) add(Tool::info, "\xE2\x84\xB9", "Info", "Resource information", "", facts.info_shown);
    if (photo) add(Tool::camera_mode, "\xF0\x9F\x93\xB7", "Photo", "Photo camera: viewfinder, focus, pictures and video");
    return bar;
}

HitboxStep next_hitboxes(Session* session, int view) {
    if (session == nullptr) return {};
    const auto ids = collision::collision_attack_ids(*session);
    int next = HitboxView::all;
    if (view >= HitboxView::all) {
        const auto now = std::ranges::find(ids, view);
        const auto after = view == HitboxView::all ? ids.begin() : now == ids.end() ? now : now + 1;
        next = after == ids.end() ? HitboxView::hidden : *after;
    }
    if (next == HitboxView::hidden) return {next, "Hitboxes off"};
    if (!collision::select_collision_roles(session, kHit) || !collision::select_collision_attack(session, next))
        return {HitboxView::hidden, "This file has no attack collision"};
    return {next, "Hitboxes: " + collision::describe_collision_selection(*session)};
}

std::string tilt_camera(int way) {
    char text[32];
    const float roll = camera::turn_roll(static_cast<float>(way < 0 ? -1 : 1) * std::numbers::pi_v<float> / 180.0F);
    std::snprintf(text, sizeof text, "Roll %+.0f\xC2\xB0", static_cast<double>(roll) * 180.0 / std::numbers::pi);
    return text;
}

std::string turn_filter() {
    char text[32];
    const float angle = camera::turn_polarizer(std::numbers::pi_v<float> / 8.0F);
    std::snprintf(text, sizeof text, "Polarizer %.0f\xC2\xB0", static_cast<double>(angle) * 180.0 / std::numbers::pi);
    return text;
}

HitboxStep toggle_body_collision(Session* session, int view) {
    if (session == nullptr) return {};
    if (view == HitboxView::body) return {HitboxView::hidden, "Body collision off"};
    if (!collision::select_collision_roles(session, kBody)) return {HitboxView::hidden, "This file has no body collision"};
    return {HitboxView::body, "Body collision: " + collision::describe_collision_selection(*session)};
}

}  // namespace dmcresource::spider
