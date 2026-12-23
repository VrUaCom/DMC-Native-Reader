#include "dmcresource/spider/tool_bar.h"

#include <algorithm>

#include "dmcresource/collision_debug.h"
#include "dmcresource/spider/black_widow.h"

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
    if (view && has(Flag::CanShowShadows)) add(Tool::shadows, "\xE2\x97\x90", "Shadow", "Shadows (SHW)", "", facts.shadows);
    if (view && has(Flag::CanShowHitboxes)) {
        add(Tool::hitboxes, "\xE2\x97\x8E", "Hits", "Attack collision: every attack, each in turn, off", "Collision report",
            facts.hitboxes >= HitboxView::all);
        add(Tool::body_collision, "\xF0\x9F\x9B\xA1", "Body", "Body collision: where the character is struck and what bumps",
            "Collision report", facts.hitboxes == HitboxView::body);
    }
    if (view && has(Flag::CanShowStageCollision))
        add(Tool::stage_collision, "\xE2\x96\xA6", "Stage", "Stage collision (HITS)", "Stage collision report", facts.stage_collision);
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

HitboxStep toggle_body_collision(Session* session, int view) {
    if (session == nullptr) return {};
    if (view == HitboxView::body) return {HitboxView::hidden, "Body collision off"};
    if (!collision::select_collision_roles(session, kBody)) return {HitboxView::hidden, "This file has no body collision"};
    return {HitboxView::body, "Body collision: " + collision::describe_collision_selection(*session)};
}

}  // namespace dmcresource::spider
