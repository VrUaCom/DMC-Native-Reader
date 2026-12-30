#include "dmcresource/spider/view_switches.h"

#include <algorithm>

#include "dmcresource/resource_session.h"
#include "dmcresource/stage_room.h"

namespace dmcresource::spider {

RenderFlags switched_flag(Tool tool) noexcept {
    switch (tool) {
        case Tool::wireframe: return render_flag(RenderFlag::Wireframe);
        case Tool::bones: return render_flag(RenderFlag::Hierarchy);
        case Tool::shadows: return render_flag(RenderFlag::Shadows);
        case Tool::bounds: return render_flag(RenderFlag::Bounds);
        case Tool::normals: return render_flag(RenderFlag::Normals);
        case Tool::stage_collision: return render_flag(RenderFlag::RoomCollision);
        default: return 0U;
    }
}

std::string press_switch(const Session* session, Tool tool, RenderFlags* flags) {
    const RenderFlags flag = switched_flag(tool);
    if (session == nullptr || flags == nullptr || flag == 0U) return {};
    // The bar itself says which of them this file has.
    if (std::ranges::none_of(tool_bar(session, {.wireframe = true}), [tool](const ToolButton& b) { return b.id == tool; })) return {};
    *flags ^= flag;
    const bool on = (*flags & flag) != 0U;
    switch (tool) {
        case Tool::wireframe: return on ? "Wireframe" : "Wireframe off";
        case Tool::bones: return on ? "Bones shown" : "Bones hidden";
        case Tool::shadows: return on ? "Shadows shown" : "Shadows hidden";
        case Tool::bounds: return on ? "Bounds shown" : "Bounds hidden";
        case Tool::normals: return on ? "Normals shown" : "Normals hidden";
        default: break;
    }
    if (!on) return "Stage collision hidden (still active)";
    std::size_t sources = session->stage != nullptr ? session->stage->collision_sources.size() : 0U;
    if (sources == 0U) {
        *flags |= render_flag(RenderFlag::Room);
        if (const auto room = stage_room::current()) sources = room->collision_sources.size();
    }
    return "Stage collision shown: " + std::to_string(sources) + (sources == 1U ? " HITS source" : " HITS sources");
}

}  // namespace dmcresource::spider
