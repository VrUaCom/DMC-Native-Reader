#include "dmcresource/spider/session_actions.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>

#include "dmcresource/composite_builder.h"
#include "dmcresource/composite_placement.h"
#include "dmcresource/scene_projection.h"
#include "dmcresource/spider/cpp23_language.h"

namespace dmcresource::spider::actions {
namespace {

namespace crusader = dmcresource::spider::crusader;
namespace spider_cpp = dmcresource::spider::cpp23;
constexpr crusader::OperationId kComposeMods = 1U;

struct ComposeState final {
    const std::vector<const Session*>* parts{};
    const std::vector<std::string>* names{};
    int primary_host_index{0};
    std::unique_ptr<Session> result;
};

bool compose_operation(void* raw, std::uint32_t) noexcept {
    auto* state = static_cast<ComposeState*>(raw);
    if (state == nullptr || state->parts == nullptr || state->names == nullptr) {
        return false;
    }
    try {
        const bool has_explicit_host = state->primary_host_index >= 0;
        if (has_explicit_host &&
            static_cast<std::size_t>(state->primary_host_index) >= state->parts->size()) {
            return false;
        }

        auto built = composite_builder::build_mod_composite(
            *state->parts, *state->names,
            composite_builder::BuildOptions{
                .primary_host_index = has_explicit_host
                    ? static_cast<std::size_t>(state->primary_host_index)
                    : 0U,
                .resolve_default_joint_attachments = false,
            });
        if (!built) return false;
        state->result = std::move(built.session);
        if (!state->result->trace.empty()) state->result->trace += "\n";
        state->result->trace += has_explicit_host
            ? "[OK] spider.cpp23/crusader.action.compose-mods primary-host"
            : "[OK] spider.cpp23/crusader.action.compose-mods source-only";
        return true;
    } catch (...) {
        state->result.reset();
        return false;
    }
}

const crusader::Plan& compose_plan() {
    static const crusader::Plan plan = [] {
        crusader::Plan out;
        out.instructions.push_back({
            .operation = kComposeMods,
            .operand = 0U,
            .dependency_begin = 0U,
            .dependency_count = 0U,
            .domain = crusader::Domain::cpu,
        });
        return out;
    }();
    return plan;
}

[[nodiscard]] std::unique_ptr<Session> execute_compose(
    const std::vector<const Session*>& parts,
    const std::vector<std::string>& names,
    int primary_host_index) noexcept {
    try {
        ComposeState state{
            .parts = &parts,
            .names = &names,
            .primary_host_index = primary_host_index,
            .result = {},
        };
        static const std::array bindings{
            crusader::OperationBinding{
                .operation = kComposeMods,
                .execute = &compose_operation,
            },
        };

        // compose_plan() builds a dynamic NativePlan on first use. Keep that
        // allocation inside this noexcept product boundary so failure returns
        // no composite instead of terminating the process.
        const auto report = spider_cpp::execute(compose_plan(), bindings, state);
        if (!report.ok()) return nullptr;
        return std::move(state.result);
    } catch (...) {
        return nullptr;
    }
}

// One part of a composite as the session it came from: its own scene, at its
// own coordinates.
[[nodiscard]] bool part_session(const Session& composite, std::size_t index, Session* out) {
    const CompositePart& part = composite.composite_parts[index];
    out->probe = composite.probe;
    out->capabilities = composite.capabilities;
    out->renderable = true;
    out->scene = part.scene;
    out->render_triangle_texture_slots = part.render_triangle_texture_slots;
    if (const auto& shown = composite.inspection.root.children; index < shown.size() && !shown[index].children.empty()) {
        out->inspection.format = "MOD";
        out->inspection.root = shown[index].children.front();
    }
    return materialize_render_scene(out->scene, &out->render_mesh);
}

// What was done to the base's parts, on the same parts of `grown`.
[[nodiscard]] bool carry_over(const Session& base, Session* grown) {
    const std::size_t kept = std::max<std::size_t>(base.composite_parts.size(), 1U);
    const std::size_t triangles = base.render_mesh.indices.size() / 3U;
    auto& slots = grown->render_triangle_texture_slots;
    if (!base.attached_textures.empty() && base.render_triangle_texture_slots.size() == triangles && slots.size() >= triangles) {
        // Triangles come part by part, so the base's are the first. A slot
        // that is not in the bank is a wish of a part without textures yet.
        const auto bank = static_cast<std::uint32_t>(base.attached_textures.size());
        for (std::size_t i = 0U; i < slots.size(); ++i) {
            const std::uint32_t was = i < triangles ? base.render_triangle_texture_slots[i] : kNoTextureSlot;
            slots[i] = was < bank ? was : kNoTextureSlot;
        }
        grown->attached_textures = base.attached_textures;
        grown->texture_overrides = base.texture_overrides;
        grown->texture_attachment_detail = base.texture_attachment_detail;
        for (std::size_t i = 0U; i < kept; ++i) {
            const bool single = base.composite_parts.empty();
            grown->composite_parts[i].texture_companion_attached =
                single ? base.texture_companion_attached : base.composite_parts[i].texture_companion_attached;
            grown->composite_parts[i].texture_attachment_detail =
                single ? base.texture_attachment_detail : base.composite_parts[i].texture_attachment_detail;
        }
    }
    grown->non_canonical_notes = base.non_canonical_notes;
    grown->receipts = base.receipts;
    grown->span_source = base.span_source;

    // A part hangs where its host stands, so the host goes first.
    std::vector<bool> placed(kept, true);
    for (std::size_t i = 0U; i < base.composite_parts.size(); ++i)
        placed[i] = base.composite_parts[i].placement.mode == CompositePlacementMode::SourceCoordinates;
    for (std::size_t round = 0U; round < kept; ++round) {
        for (std::size_t i = 0U; i < kept; ++i) {
            if (placed[i]) continue;
            const CompositePlacement& was = base.composite_parts[i].placement;
            if (was.host_part_index >= kept || !placed[was.host_part_index]) continue;
            if (!composite_placement::attach_to_host_joint(grown, was.host_part_index, i, was.attachment_selector).ok()) return false;
            placed[i] = true;
        }
    }
    return std::ranges::all_of(placed, [](bool done) { return done; });
}

}  // namespace

GrownModel add_models(
    const Session* base,
    std::string_view base_name,
    const std::vector<const Session*>& more,
    const std::vector<std::string>& names) noexcept {
    try {
        if (base == nullptr || more.empty() || more.size() != names.size()) return {};
        std::vector<Session> own(base->composite_parts.size());
        std::vector<const Session*> parts;
        std::vector<std::string> all;
        for (std::size_t i = 0U; i < own.size(); ++i) {
            const auto mode = base->composite_parts[i].placement.mode;
            if (mode != CompositePlacementMode::SourceCoordinates && mode != CompositePlacementMode::HostJoint) return {};
            if (!part_session(*base, i, &own[i])) return {};
            parts.push_back(&own[i]);
            all.push_back(base->composite_parts[i].name);
        }
        if (own.empty()) {
            parts.push_back(base);
            all.emplace_back(base_name);
        }
        parts.insert(parts.end(), more.begin(), more.end());
        all.insert(all.end(), names.begin(), names.end());

        GrownModel out{execute_compose(parts, all, 0), {}};
        if (!out.session || !carry_over(*base, out.session.get())) return {};
        for (const std::string& name : all) (out.title += out.title.empty() ? "" : " + ") += name;
        out.session->trace += " grown-from=" + std::to_string(parts.size() - more.size());
        // A part without textures: the whole is not complete.
        out.session->texture_companion_attached = std::ranges::all_of(out.session->composite_parts, [](const CompositePart& part) {
            return part.texture_companion_attached ||
                   std::ranges::all_of(part.render_triangle_texture_slots, [](std::uint32_t slot) { return slot == kNoTextureSlot; });
        }) && !out.session->attached_textures.empty();
        return out;
    } catch (...) {
        return {};
    }
}

std::unique_ptr<Session> compose_mod_sessions(
    const std::vector<const Session*>& parts,
    const std::vector<std::string>& names) noexcept {
    // Compatibility/product default for v33 Android: part 0 is the primary
    // host. The Add-MOD path guarantees that the already-open live base model
    // occupies part 0. Call the explicit overload with -1 when the caller has
    // no authoritative host context and wants source-coordinate composition.
    return execute_compose(parts, names, 0);
}

std::unique_ptr<Session> compose_mod_sessions(
    const std::vector<const Session*>& parts,
    const std::vector<std::string>& names,
    int primary_host_index) noexcept {
    return execute_compose(parts, names, primary_host_index);
}

}  // namespace dmcresource::spider::actions
