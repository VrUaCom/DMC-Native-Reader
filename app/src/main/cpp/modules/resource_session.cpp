#include "dmcresource/slot_inflate.h"
#include "dmcresource/ptx_rgba.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/scm_layout_compat.h"
#include "dmcresource/spider/stage_actions.h"
#include "dmcresource/frame_profile.h"
#include "dmcresource/texture_reencode.h"
#include "dmcresource/demo_session.h"
#include "dmcresource/motion/action_effects.h"
#include "dmcresource/motion/motion_player.h"
#include "dmcresource/motion/skeleton_rig.h"
#include "dmc_rengine/formats/mod/world_transform.hpp"
#include "dmcresource/inspection_format.h"
#include "dmcresource/resource_limits.h"
#include "dmcresource/scene_projection.h"
#include "dmcresource/stage_room.h"
#include "dmcresource/view_gpu.h"
#include "dmcresource/stage_markers.h"
#include "dmcresource/sound.h"
#include "dmcresource/environment_collision.h"
#include "dmcresource/texture_companion.h"
#include "dmcresource/collision_debug.h"
#include "dmcresource/format_views.h"
#include "dmcresource/neutral_texture.h"
#include "dmcresource/raster_card.h"
#include "dmcresource/matrix_ops.h"
#include "dmcresource/particle_sprt.h"
#include "dmcresource/generator.h"

#include <span>
#include <chrono>
#include <array>
#include <cmath>
#include <algorithm>
#include <cstdint>
#include <limits>
#include <sstream>
#include <utility>

namespace dmcresource {
namespace {

void prepare_session_caches(Session* session) {
    if (session == nullptr) return;

    if (!dmcresource::materialize_hierarchy_overlay(
            session->scene, &session->hierarchy_overlay)) {
        session->hierarchy_overlay = {};
        if (!session->detail.empty()) session->detail += "\n";
        session->detail += "Hierarchy overlay rejected malformed node/matrix data";
    }

    if (session->renderable) {
        if (!session->scene.has_geometry() ||
            !dmcresource::materialize_render_scene(
                session->scene, &session->render_mesh)) {
            session->renderable = false;
            if (!session->detail.empty()) session->detail += "\n";
            session->detail +=
                "RenderScene projection rejected malformed or missing geometry";
            return;
        }

        if (!dmcresource::materialize_triangle_texture_slots(
                session->scene, &session->render_triangle_texture_slots)) {
            session->render_triangle_texture_slots.clear();
            if (!session->detail.empty()) session->detail += "\n";
            session->detail +=
                "Texture-slot projection unavailable: conflicting or malformed material bindings";
        }
    }
}

template<class Source>
std::unique_ptr<Session> make_session(Source&& source, std::string trace) {
    auto session = std::make_unique<Session>();
    session->probe = source.probe;
    session->capabilities = source.capabilities;
    session->inspection = std::forward<Source>(source).inspection;
    session->scene = std::forward<Source>(source).scene;
    session->image_preview = std::forward<Source>(source).image_preview;
    session->children = std::forward<Source>(source).children;
    session->detail = std::forward<Source>(source).detail;
    session->trace = std::move(trace);
    session->renderable = source.renderable;
    prepare_session_caches(session.get());
    return session;
}

void retain_lazy_child_sources(Session* session,
                               const std::uint8_t* bytes,
                               std::size_t size) {
    if (session == nullptr || bytes == nullptr || size == 0U) return;
    bool allocation_failed = false;
    for (auto& child : session->children) {
        if (child.has_picture() ||
            !has_capability(child.capabilities, ResourceCapability::ImagePreview)) {
            continue;
        }
        const auto offset64 = child.source_span.offset;
        const auto size64 = child.source_span.size;
        if (offset64 > static_cast<std::uint64_t>(size) ||
            size64 > static_cast<std::uint64_t>(size) - offset64) {
            continue;
        }
        const auto offset = static_cast<std::size_t>(offset64);
        const auto child_size = static_cast<std::size_t>(size64);
        try {
            child.source_bytes.assign(bytes + offset, bytes + offset + child_size);
        } catch (...) {
            child.source_bytes.clear();
            allocation_failed = true;
        }
    }
    if (allocation_failed) {
        if (!session->detail.empty()) session->detail += "\n";
        session->detail +=
            "Lazy child source retention unavailable for one or more image children";
    }
}

[[nodiscard]] bool update_max_texture_slot(std::uint32_t slot,
                                           bool* seen,
                                           std::uint32_t* max_slot) noexcept {
    if (seen == nullptr || max_slot == nullptr) return false;
    if (slot == kNoTextureSlot) return true;
    *seen = true;
    *max_slot = std::max(*max_slot, slot);
    return true;
}

[[nodiscard]] bool compute_texture_slot_span(
        const RenderScene& scene,
        const std::vector<std::uint32_t>& slots,
        std::uint32_t* out_span) noexcept {
    if (out_span == nullptr) return false;
    bool seen = false;
    std::uint32_t max_slot = 0U;
    for (const auto slot : slots) {
        if (!update_max_texture_slot(slot, &seen, &max_slot)) return false;
    }
    for (const auto& binding : scene.textures) {
        if (!update_max_texture_slot(binding.texture_slot, &seen, &max_slot)) return false;
    }
    if (!seen) {
        *out_span = 0U;
        return true;
    }
    if (max_slot == std::numeric_limits<std::uint32_t>::max()) return false;
    const std::uint64_t span = static_cast<std::uint64_t>(max_slot) + 1ULL;
    if (span >= static_cast<std::uint64_t>(kNoTextureSlot)) return false;
    *out_span = static_cast<std::uint32_t>(span);
    return true;
}

[[nodiscard]] bool add_u32_offset(std::uint32_t value, std::size_t offset,
                                  std::uint32_t* out) noexcept {
    if (out == nullptr) return false;
    if (offset > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
        return false;
    }
    const auto offset32 = static_cast<std::uint32_t>(offset);
    if (value > std::numeric_limits<std::uint32_t>::max() - offset32) return false;
    *out = value + offset32;
    return true;
}

[[nodiscard]] bool add_i32_offset(std::int32_t value, std::size_t offset,
                                  std::int32_t* out) noexcept {
    if (out == nullptr) return false;
    if (value < 0) {
        *out = value;
        return true;
    }
    if (offset > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
        return false;
    }
    const auto offset32 = static_cast<std::int32_t>(offset);
    if (value > std::numeric_limits<std::int32_t>::max() - offset32) return false;
    *out = value + offset32;
    return true;
}

[[nodiscard]] bool append_composite_projection(
        Session* merged,
        const Session& source,
        const CompositePart& part,
        bool* uv_complete,
        bool* slots_complete) {
    if (merged == nullptr || uv_complete == nullptr || slots_complete == nullptr) {
        return false;
    }

    const std::size_t node_base = merged->scene.nodes.size();
    const std::size_t vertex_base = merged->render_mesh.vertices.size();
    const auto& source_mesh = source.render_mesh;
    if (source_mesh.indices.size() % 3U != 0U) return false;

    try {
        for (const auto& source_node : part.scene.nodes) {
            auto node = source_node;
            if (!add_i32_offset(source_node.parent, node_base, &node.parent)) return false;
            if (!part.name.empty()) node.name = part.name + " / " + source_node.name;
            merged->scene.nodes.push_back(std::move(node));
        }

        merged->render_mesh.vertices.insert(
            merged->render_mesh.vertices.end(),
            source_mesh.vertices.begin(), source_mesh.vertices.end());
        // COLOR0 / blend channels ride along (neutral when a part has none);
        // the sheen once a part has one (earlier parts get none).
        if (source_mesh.has_sheen0()) {
            const auto before = merged->render_mesh.vertices.size() - source_mesh.vertices.size();
            if (merged->render_mesh.sheen0.size() < before) {
                merged->render_mesh.sheen0.resize(before, {0.0F, 0.0F});
            }
        }
        append_vertex_channels(source_mesh, true, true, &merged->render_mesh, true,
                               !merged->render_mesh.sheen0.empty() || source_mesh.has_sheen0());

        if (*uv_complete) {
            if (!source_mesh.has_uv0()) {
                merged->render_mesh.uv0.clear();
                *uv_complete = false;
            } else {
                merged->render_mesh.uv0.insert(
                    merged->render_mesh.uv0.end(),
                    source_mesh.uv0.begin(), source_mesh.uv0.end());
            }
        }

        for (const auto index : source_mesh.indices) {
            if (index >= source_mesh.vertices.size()) return false;
            std::uint32_t adjusted = 0U;
            if (!add_u32_offset(index, vertex_base, &adjusted)) return false;
            merged->render_mesh.indices.push_back(adjusted);
        }

        if (*slots_complete) {
            const std::size_t triangles = source_mesh.indices.size() / 3U;
            if (source.render_triangle_texture_slots.size() != triangles) {
                merged->render_triangle_texture_slots.clear();
                *slots_complete = false;
            } else {
                for (const auto slot : source.render_triangle_texture_slots) {
                    if (slot == kNoTextureSlot) {
                        merged->render_triangle_texture_slots.push_back(kNoTextureSlot);
                        continue;
                    }
                    const std::uint64_t remapped =
                        static_cast<std::uint64_t>(slot) +
                        static_cast<std::uint64_t>(part.texture_slot_base);
                    if (remapped >= static_cast<std::uint64_t>(kNoTextureSlot)) return false;
                    merged->render_triangle_texture_slots.push_back(
                        static_cast<std::uint32_t>(remapped));
                }
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

[[nodiscard]] bool has_required_texture_slots(const CompositePart& part) noexcept {
    for (const auto slot : part.render_triangle_texture_slots) {
        if (slot != kNoTextureSlot) return true;
    }
    return false;
}

[[nodiscard]] bool has_attachable_composite_part(const Session* session) noexcept {
    if (session == nullptr) return false;
    for (const auto& part : session->composite_parts) {
        if (texture_companion::can_attach({
                .scene = &part.scene,
                .triangle_texture_slots = part.render_triangle_texture_slots,
            })) {
            return true;
        }
    }
    return false;
}

void refresh_composite_texture_completion(Session* session) noexcept {
    if (session == nullptr || session->composite_parts.empty()) return;
    bool complete = true;
    bool any_required = false;
    for (const auto& part : session->composite_parts) {
        if (!has_required_texture_slots(part)) continue;
        any_required = true;
        if (!part.texture_companion_attached) complete = false;
    }
    session->texture_companion_attached = any_required && complete;
}

[[nodiscard]] bool session_png_export_available(const Session* session) noexcept {
    if (session == nullptr) return false;
    if (session->image_preview.available()) return true;
    if (session->uv_gallery) {
        if (session->uv_map_index &&
            *session->uv_map_index < session->uv_gallery->maps.size()) {
            return true;
        }
        return !session->uv_gallery->maps.empty();
    }
    if (session->children.empty()) return false;
    for (const auto& child : session->children) {
        if (!has_capability(child.capabilities, ResourceCapability::ImagePreview)) {
            return false;
        }
        if (!child.has_picture() && child.source_bytes.empty()) {
            return false;
        }
    }
    return true;
}

InspectionNode make_composite_inspection_part(const Session& source,
                                              const CompositePart& part,
                                              std::size_t index) {
    InspectionNode node;
    node.id = "mod-part-" + std::to_string(index);
    node.title = part.name;
    node.kind = InspectionKind::Collection;
    node.properties.push_back({"source_format", "MOD", EvidenceLevel::DataConfirmed});
    node.properties.push_back({"vertices", std::to_string(source.render_mesh.vertices.size()),
                               EvidenceLevel::DataConfirmed});
    node.properties.push_back({"triangles",
                               std::to_string(source.render_mesh.indices.size() / 3U),
                               EvidenceLevel::DataConfirmed});
    node.properties.push_back({"texture_slot_base", std::to_string(part.texture_slot_base),
                               EvidenceLevel::StructuralConfirmed});
    node.properties.push_back({"texture_slot_span", std::to_string(part.texture_slot_span),
                               EvidenceLevel::StructuralConfirmed});
    if (!source.inspection.empty()) node.children.push_back(source.inspection.root);
    return node;
}

[[nodiscard]] bool prepare_composite_capacity(
        Session* composite,
        const std::vector<const Session*>& sources,
        bool* uv_complete,
        bool* slots_complete) {
    if (composite == nullptr || uv_complete == nullptr || slots_complete == nullptr) {
        return false;
    }

    std::size_t total_vertices = 0U;
    std::size_t total_indices = 0U;
    std::size_t total_nodes = 0U;
    std::size_t total_triangles = 0U;
    *uv_complete = true;
    *slots_complete = true;

    for (const Session* source : sources) {
        if (source == nullptr || source->render_mesh.indices.size() % 3U != 0U) return false;
        if (source->render_mesh.vertices.size() > resource_limits::kMaxVertices - total_vertices ||
            source->render_mesh.indices.size() > resource_limits::kMaxIndices - total_indices) {
            return false;
        }
        total_vertices += source->render_mesh.vertices.size();
        total_indices += source->render_mesh.indices.size();
        const std::size_t triangles = source->render_mesh.indices.size() / 3U;
        if (triangles > resource_limits::kMaxIndices / 3U - total_triangles) return false;
        total_triangles += triangles;
        if (source->scene.nodes.size() >
            std::numeric_limits<std::size_t>::max() - total_nodes) {
            return false;
        }
        total_nodes += source->scene.nodes.size();
        *uv_complete = *uv_complete && source->render_mesh.has_uv0();
        *slots_complete = *slots_complete &&
            source->render_triangle_texture_slots.size() == triangles;
    }

    try {
        composite->composite_parts.reserve(sources.size());
        composite->scene.nodes.reserve(total_nodes);
        composite->render_mesh.vertices.reserve(total_vertices);
        composite->render_mesh.indices.reserve(total_indices);
        if (*uv_complete) composite->render_mesh.uv0.reserve(total_vertices);
        if (*slots_complete) composite->render_triangle_texture_slots.reserve(total_triangles);
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

std::unique_ptr<Session> session_from_child(const ChildResource& child) {
    // Bank-aware FXBANK children may carry both a visual surface and an
    // EXE-backed diagnostic surface. Opening them must preserve those parent-
    // resolved views instead of discarding bank context by reopening only the
    // isolated raw payload.
    if (child.info_preview.available() || child.lazy_info != nullptr) {
        auto session = make_session(child, child.trace);
        session->image_preview = child.picture();
        session->info_preview = child.lazy_info != nullptr ? child.lazy_info->get() : child.info_preview;
        session->info_preview_active = false;
        return session;
    }
    if (!child.image_preview.available() &&
        has_capability(child.capabilities, ResourceCapability::ImagePreview) &&
        !child.source_bytes.empty()) {
        const std::string filename = child.suggested_filename.empty()
            ? child.title
            : child.suggested_filename;
        auto materialized = open_session(
            filename, child.source_bytes.data(), child.source_bytes.size());
        if (materialized && materialized->image_preview.available()) {
            if (!materialized->detail.empty()) materialized->detail += "\n";
            materialized->detail += "Lazy child materialized from retained container payload";
            return materialized;
        }
    }
    // Container payloads (PAC slots) retain their bytes. Any recognized payload
    // is opened through the full registry so each file gets its own viewer.
    if (!child.source_bytes.empty() && child.probe.recognized) {
        const std::string filename = child.suggested_filename.empty()
            ? child.title
            : child.suggested_filename;
        auto materialized = open_session(
            filename, child.source_bytes.data(), child.source_bytes.size());
        if (materialized) {
            if (!materialized->detail.empty()) materialized->detail += "\n";
            materialized->detail += "Opened from container slot " + child.id;
            return materialized;
        }
    }
    // Unknown bytes open as the raw binary view, unless the container already
    // drew a view for them (e.g. an effect sprite over its bank texture).
    if (!child.source_bytes.empty() && !child.probe.recognized && !child.image_preview.available()) {
        const std::string filename = child.suggested_filename.empty()
            ? child.title
            : child.suggested_filename;
        auto raw = open_session(filename, child.source_bytes.data(), child.source_bytes.size());
        if (raw) {
            raw->detail += "\nOpened from container slot " + child.id;
            return raw;
        }
    }
    return make_session(child, child.trace);
}

[[nodiscard]] dmcresource::spider::black_widow::StateBits black_widow_state(
        const Session* session) noexcept {
    if (session == nullptr) return 0U;
    // The stage companions of what is asked about (stage_slot.h), read for
    // its slot without switching the active one (B8): a frame of one session
    // and a menu of another may ask at once.
    const auto slot = slot_for(session);
    std::size_t sounds = 0U;
    try {
        if (session->sound_bytes != nullptr) sounds = session_sound_count(session);
    } catch (...) {
        sounds = 0U;
    }
    // One snapshot of the room: another thread may change it meanwhile.
    const auto room = stage_room::current();
    return dmcresource::spider::black_widow::evaluate_model_session({
        .capabilities = session->capabilities,
        .renderable = session->renderable,
        .render_mesh = &session->render_mesh,
        .triangle_texture_slots = session->render_triangle_texture_slots,
        .hierarchy_available = session->hierarchy_overlay.available(),
        .image_preview_available =
            session_active_preview(session) != nullptr,
        .child_resource_count = session_child_count(session),
        .texture_companion_attached = session->texture_companion_attached,
        .uv_map_view = session->uv_gallery && session->uv_map_index &&
            *session->uv_map_index < session->uv_gallery->maps.size(),
        .uv_data_available = session->render_mesh.has_uv0() ||
            (session->uv_gallery && !session->uv_gallery->maps.empty()),
        .object_count = count_inspection_nodes(session->inspection.root, InspectionKind::Object),
        .hierarchy_node_count = session->scene.nodes.size(),
        .part_texture_attachment_available = has_attachable_composite_part(session),
        .png_export_available = session_png_export_available(session),
        .texture_reencode_available = session->source_bytes != nullptr,
        .authored_source_available = session->authored && session->source_bytes != nullptr,
        .reencode_rebuilds_container = session->container_source != nullptr,
        .stage_drawn = session->renderable &&
                       (session->stage != nullptr || (room != nullptr && !session->plan_scene())),
        .stage_uv = session->stage != nullptr && !demo::is_demo(session) && session->stage->mesh.has_uv0() &&
                    !session->stage->textures.empty(),
        .stage_config_loaded = stage_markers::current(slot) != nullptr,
        .stage_markers_visible = stage_markers::visible(),
        .sound_count = sounds,
        // Only real shadow files (SHW hulls bound to the model): a stage
        // scene is the floor itself, a collision view has none.
        .shadow_bindings = session->stage == nullptr && !session->shadow_bindings.empty(),
        .hitboxes = session->collision != nullptr,
        .stage_collision = session->stage != nullptr && !session->stage->collision_sources.empty(),
        .fly_space = session->renderable &&
                     (session->stage != nullptr || stage_room::is_stage_session(*session) ||
                      session->hits != nullptr || session->plan_scene() || room != nullptr),
        .breakable = session->stage != nullptr ? session->stage->broken != nullptr
                                               // The base room round a model: only to put it together again.
                                               : (session->renderable && room != nullptr && !session->plan_scene() && room->broken != nullptr &&
                                                  (stage_room::broken() || stage_room::is_stage_session(*session))),
        .broken = stage_room::broken(),
        .game_camera = session->stage != nullptr && !demo::is_demo(session) &&
                       stage_markers::current_matches(session->stage->name) &&
                       spider::actions::game_camera_count() > 0,
        .lights = session->renderable && light_scene::lights(session) != nullptr,
    });
}

bool session_has_dual_preview(const Session* session) noexcept {
    return session != nullptr &&
           session->image_preview.available() &&
           session->info_preview.available();
}

bool session_info_preview_active(const Session* session) noexcept {
    return session_has_dual_preview(session) && session->info_preview_active;
}

bool session_set_info_preview(Session* session, bool info) noexcept {
    if (!session_has_dual_preview(session)) return false;
    session->info_preview_active = info;
    return true;
}

const ImagePreview* session_active_preview(const Session* session) noexcept {
    if (session == nullptr) return nullptr;
    if (session->info_preview_active && session->info_preview.available()) {
        return &session->info_preview;
    }
    if (session->image_preview.available()) return &session->image_preview;
    if (session->info_preview.available()) return &session->info_preview;
    return nullptr;
}

namespace {

// Every opened file gets a picture: a session with no mesh, no pixels, no
// child list and no UV map draws its inspection card (title, properties,
// tree) over a hex dump of its bytes.
void attach_standalone_view(Session* session, std::span<const std::uint8_t> bytes) {
    if (session == nullptr || session->renderable || session->image_preview.available() ||
        !session->children.empty() || session->uv_gallery) {
        return;
    }
    try {
        session->image_preview =
            raster::render_info_card(session->inspection, session->detail, bytes);
        session->capabilities = session->capabilities | ResourceCapability::ImagePreview;
    } catch (...) {
        session->image_preview = {};
    }
}

// Files outside the registry (or rejected by their module) still open as raw
// binary: byte profile, strings, offset-table hint and hex dump. Read-only;
// nothing here claims a format.
std::unique_ptr<Session> open_binary_session(std::string_view name,
                                             std::span<const std::uint8_t> bytes,
                                             const PipelineResult& rejected) {
    if (bytes.empty()) return nullptr;
    try {
        auto session = std::make_unique<Session>();
        session->probe = rejected.probe;
        session->capabilities = capability(ResourceCapability::Inspection) |
                                ResourceCapability::ImagePreview;
        session->inspection.format = "BIN";
        session->inspection.root.id = "binary";
        session->inspection.root.title = std::string{name.substr(name.find_last_of("/\\") + 1U)};
        session->inspection.root.kind = InspectionKind::Document;
        session->inspection.root.source_span = SourceSpan{0U, bytes.size()};
        const bool recognized = rejected.probe.recognized;
        session->inspection.root.properties.push_back(
            {"Status",
             recognized ? std::string{rejected.probe.family} + " identity, module rejected the bytes"
                        : std::string{"no known format identity"},
             EvidenceLevel::Recognized});
        if (!rejected.detail.empty()) {
            session->inspection.root.properties.push_back(
                {"Reason", rejected.detail, EvidenceLevel::Recognized});
        }
        const auto profile = views::profile_binary(bytes);
        views::append_binary_inspection(session->inspection, profile);
        session->detail = "Raw binary view | bytes=" + std::to_string(bytes.size());
        session->trace = "modules:\n  [OK] native.binary-profile";
        session->image_preview =
            views::render_binary_view(session->inspection, session->detail, profile, bytes);
        return session;
    } catch (...) {
        return nullptr;
    }
}

}  // namespace

namespace {

// Keeps the source bytes of resources whose textures can be re-encoded
// (Spider texture re-encode action); everything else keeps no copy.
void retain_texture_source(Session* session, std::string_view name,
                           const std::uint8_t* bytes, std::size_t size) noexcept {
    if (session == nullptr || bytes == nullptr || size == 0U) return;
    try {
        const auto span = std::span<const std::byte>{reinterpret_cast<const std::byte*>(bytes), size};
        if (!texture_reencode::holds_textures(span)) return;
        session->source_bytes = std::make_shared<const std::vector<std::uint8_t>>(bytes, bytes + size);
        session->source_name = std::string{name};
    } catch (...) {
        session->source_bytes.reset();
    }
}

}  // namespace

namespace {

std::unique_ptr<Session> open_session_unchecked(std::string_view name, const std::uint8_t* bytes, std::size_t size);

}  // namespace

void assess_health(Session* session, std::string_view name, std::span<const std::uint8_t> bytes) {
    if (session == nullptr) return;
    const bool recognized = session->probe.format != Format::Unknown;
    session->health = file_health::check(name, bytes, recognized, session->non_canonical_notes);
}

namespace {
// A light scene's own colours, over one white texture.
void dress_light_scene(Session* session) {
    session->lights->scene = &session->render_mesh;
    session->attached_textures.assign(1U, light_scene::white());
    session->render_triangle_texture_slots.assign(session->render_mesh.indices.size() / 3U, 0U);
}

bool places_format(Format format) noexcept {
    return format == Format::StagePos || format == Format::StageEve || format == Format::StageCam || format == Format::StageItm ||
           format == Format::StageSte;
}

// The places a stage configuration or one of its files holds, over a plain
// floor; the lights beside them bring their own lit one.
void add_places(Session* session, std::string_view name, std::span<const std::uint8_t> bytes) {
    auto config = stage_markers::load_stage_config(name, bytes);
    if (config == nullptr) return;
    const auto around = place_scene::extent(*config);
    if (!around) return;
    session->render_mesh = place_scene::floor_mesh(*around);
    session->attached_textures.assign(1U, light_scene::white());
    session->render_triangle_texture_slots.assign(session->render_mesh.indices.size() / 3U, 0U);
    session->renderable = true;
    session->capabilities = session->capabilities | ResourceCapability::Geometry;
    session->image_preview = {};
    session->places->config = std::move(config);
}
}  // namespace

std::unique_ptr<Session> open_session(std::string_view name,
    const std::uint8_t* bytes, std::size_t size) {
    return open_session_retaining(name, bytes, size, nullptr);
}

std::unique_ptr<Session> open_session_retaining(std::string_view name, const std::uint8_t* bytes, std::size_t size,
                                                std::shared_ptr<const std::vector<std::uint8_t>>* opened) {
    if (opened != nullptr) opened->reset();
    // An archive of zlib-compressed files opens as the archive they make, and
    // a texture bundle with uncompressed textures with them as BC3.
    if (bytes != nullptr) {
        const std::span<const std::uint8_t> file{bytes, size};
        slot_inflate::Expanded what;
        if (auto expanded = slot_inflate::expand(file, &what)) {
            auto rebuilt = std::make_shared<const std::vector<std::uint8_t>>(std::move(*expanded));
            auto session = open_session(name, rebuilt->data(), rebuilt->size());
            if (session && opened != nullptr) *opened = rebuilt;
            if (session) {
                if (what.inflated > 0U) {
                    if (!session->detail.empty()) session->detail += "\n";
                    session->detail += "Its files are stored zlib-compressed; they are shown inflated.";
                }
                if (what.textures_compressed > 0U) {
                    if (!session->detail.empty()) session->detail += "\n";
                    session->detail += "Uncompressed textures of its PTX are shown encoded as BC3 (DXT5).";
                }
            }
            return session;
        }
        if (auto compressed = ptx_rgba::compress(file)) {
            auto rebuilt = std::make_shared<const std::vector<std::uint8_t>>(std::move(*compressed));
            auto session = open_session(name, rebuilt->data(), rebuilt->size());
            if (session && opened != nullptr) *opened = rebuilt;
            if (session) {
                if (!session->detail.empty()) session->detail += "\n";
                session->detail += "Its uncompressed textures are shown encoded as BC3 (DXT5).";
            }
            return session;
        }
    }
    auto session = open_session_unchecked(name, bytes, size);
    if (session && bytes != nullptr) assess_health(session.get(), name, std::span<const std::uint8_t>{bytes, size});
    if (session && opened != nullptr && bytes != nullptr) {
        *opened = std::make_shared<const std::vector<std::uint8_t>>(bytes, bytes + size);
    }
    return session;
}

std::unique_ptr<Session> open_description_session(std::string_view name, const std::uint8_t* bytes,
                                                  std::size_t size, std::string_view reason) {
    if (bytes == nullptr || size == 0U) return nullptr;
    PipelineResult described;
    // The identity comes from the name and the first bytes only (probe); the
    // module that would parse the file is not run.
    described.probe = probe(name, bytes, size);
    described.detail = std::string{reason};
    auto session = open_binary_session(name, std::span<const std::uint8_t>{bytes, size}, described);
    if (session) assess_health(session.get(), name, std::span<const std::uint8_t>{bytes, size});
    return session;
}

namespace {

std::unique_ptr<Session> open_session_unchecked(std::string_view name, const std::uint8_t* bytes, std::size_t size) {
    auto pipeline = dmcresource::run_decode_pipeline(name, bytes, size);
    if (!pipeline.accepted) {
        if (bytes == nullptr) return nullptr;
        return open_binary_session(name, std::span<const std::uint8_t>{bytes, size}, pipeline);
    }

    bool community_ptx = false;
    bool community_scm = false;
    for (const auto& module : pipeline.modules) {
        if (module.name != nullptr &&
            std::string_view{module.name} == "native.ptx-community-descriptors") {
            community_ptx = true;
        }
        if (module.name != nullptr && std::string_view{module.name} == scm_layout_compat::kModuleName) {
            community_scm = true;
        }
    }
    auto trace = pipeline_trace(pipeline);
    const auto childRoot = pipeline.child_source_root;
    auto session = make_session(std::move(pipeline), std::move(trace));
    session->child_source_root = childRoot;
    if (session && community_ptx) {
        session->non_canonical_notes.push_back(
            std::string{name} +
            ": texture descriptors were written by a community tool; the canonical "
            "validator rejects them, the viewer reads header, sector spans and DDS only");
    }
    if (session && community_scm) {
        session->non_canonical_notes.push_back(
            std::string{name} +
            ": mesh streams are laid out mesh by mesh, not in the game's stream order; "
            "every stream is read through its record offset, the canonical layout check rejects the order");
    }
    if (session && session->probe.format == Format::Hits && bytes != nullptr) {
        if (auto parsed = environment_collision::parse(name, 0U, std::span<const std::uint8_t>{bytes, size})) {
            session->hits = std::make_shared<const environment_collision::Source>(std::move(*parsed));
        }
    }
    // A light file is a scene of its lamps (light_scene.h).
    if (session && session->probe.format == Format::Lig2 && session->renderable && bytes != nullptr) {
        if (const auto table = game_lights::read_light_table(std::span<const std::uint8_t>{bytes, size}))
            session->lights->file = std::make_shared<const game_lights::LightTable>(*table);
        dress_light_scene(session.get());
    }
    // One file of places (POS, EVE, CAM, ITM, STE) is a scene of them; its map
    // from above stays the picture of an empty one.
    if (session && bytes != nullptr && places_format(session->probe.format)) {
        add_places(session.get(), name, std::span<const std::uint8_t>{bytes, size});
    }
    // An archive with no model that holds a stage's lights or places
    // (stNNNcfg.pac) is their scene too; its files stay browsable.
    if (session && !session->renderable && bytes != nullptr && !session->image_preview.available() &&
        has_capability(session->capabilities, ResourceCapability::Container)) {
        const std::span<const std::uint8_t> data{bytes, size};
        add_places(session.get(), name, data);
        if (auto found = light_scene::find_member(name, data)) {
            if (const auto& own = session->places->config; own != nullptr) {
                session->lights->around = place_scene::extent(*own);
                // Every lamp's reach at once would hide the places.
                session->lights->view = light_scene::View::lamps;
            }
            const auto& around = session->lights->around;
            if (auto scene = light_scene::scene(*found->table, around ? &*around : nullptr); scene.has_geometry()) {
                session->render_mesh = std::move(scene.meshes.front().mesh);
                dress_light_scene(session.get());
                session->renderable = true;
                session->capabilities = session->capabilities | ResourceCapability::Geometry;
                session->lights->file = std::move(found->table);
                session->lights->member = std::move(found->name);
                session->lights->bytes = std::move(found->bytes);
            }
        }
    }
    retain_lazy_child_sources(session.get(), bytes, size);
    // A cutscene opens as its scene (stage, models, camera); its files stay
    // browsable as the scene's children.
    if (session && session->probe.format == Format::Demo && bytes != nullptr) {
        if (auto scene = demo::open_demo(std::move(*session), name, bytes, size)) return scene;
    }
    // A movie opens as a timeline of its own (demo_session.h open_movie).
    if (session && (session->probe.format == Format::Wmv || session->probe.format == Format::Ipu) && bytes != nullptr) {
        if (auto movie = demo::open_movie(std::move(*session), name, bytes, size)) return movie;
    }
    attach_standalone_view(session.get(), std::span<const std::uint8_t>{bytes, size});
    retain_texture_source(session.get(), name, bytes, size);
    if (session && (session->probe.format == Format::Vag || session->probe.format == Format::Ogg) && bytes != nullptr) {
        session->sound_bytes = std::make_shared<const std::vector<std::uint8_t>>(bytes, bytes + size);
    }
    return session;
}

}  // namespace

std::unique_ptr<Session> compose_mod_sessions(
        const std::vector<const Session*>& sources,
        const std::vector<std::string>& names) {
    if (sources.size() < 2U || sources.size() != names.size()) return nullptr;

    auto composite = std::make_unique<Session>();
    composite->probe = sources.front() ? sources.front()->probe : ProbeResult{};
    composite->inspection.format = "MOD composite";
    composite->inspection.root.id = "mod-composite";
    composite->inspection.root.title = "Composite MOD Scene";
    composite->inspection.root.kind = InspectionKind::Document;
    composite->inspection.root.properties.push_back({
        "part_count", std::to_string(sources.size()), EvidenceLevel::DataConfirmed});
    composite->inspection.root.properties.push_back({
        "placement", "source coordinates; no inferred bone or weapon attachment",
        EvidenceLevel::StructuralConfirmed});

    for (const Session* source : sources) {
        if (source == nullptr || source->probe.format != Format::Mod ||
            !source->probe.content_confirmed || !source->renderable ||
            !source->scene.has_geometry()) {
            return nullptr;
        }
    }

    bool uv_complete = true;
    bool slots_complete = true;
    if (!prepare_composite_capacity(
            composite.get(), sources, &uv_complete, &slots_complete)) {
        return nullptr;
    }

    std::uint64_t next_slot_base = 0U;
    try {
        for (std::size_t index = 0U; index < sources.size(); ++index) {
            const Session* source = sources[index];
            CompositePart part;
            part.name = names[index].empty()
                ? "MOD part " + std::to_string(index + 1U)
                : names[index];
            part.scene = source->scene;
            part.render_triangle_texture_slots = source->render_triangle_texture_slots;
            if (!compute_texture_slot_span(
                    part.scene, part.render_triangle_texture_slots,
                    &part.texture_slot_span)) {
                return nullptr;
            }
            if (next_slot_base >= static_cast<std::uint64_t>(kNoTextureSlot)) return nullptr;
            if (next_slot_base + static_cast<std::uint64_t>(part.texture_slot_span) >=
                static_cast<std::uint64_t>(kNoTextureSlot)) {
                return nullptr;
            }
            part.texture_slot_base = static_cast<std::uint32_t>(next_slot_base);
            next_slot_base += static_cast<std::uint64_t>(part.texture_slot_span);

            composite->capabilities |= source->capabilities;
            composite->inspection.root.children.push_back(
                make_composite_inspection_part(*source, part, index));
            if (!append_composite_projection(
                    composite.get(), *source, part, &uv_complete, &slots_complete)) {
                return nullptr;
            }
            composite->composite_parts.push_back(std::move(part));
        }
    } catch (...) {
        return nullptr;
    }

    composite->renderable = !composite->render_mesh.vertices.empty() &&
        composite->render_mesh.indices.size() >= 3U;
    if (!composite->renderable) return nullptr;

    if (!materialize_hierarchy_overlay(composite->scene, &composite->hierarchy_overlay)) {
        composite->hierarchy_overlay = {};
    }
    composite->detail = "Composite MOD scene: " +
        std::to_string(composite->composite_parts.size()) +
        " canonical parts; source-local scenes retained once; one flattened render projection; "
        "placement uses source coordinates only; inferred bone/weapon attachments are disabled";
    composite->trace =
        "route=MOD[]->CompositePart[source-scene][]->RenderMesh; animation/physics=deferred";
    refresh_composite_texture_completion(composite.get());
    return composite;
}

std::size_t session_composite_part_count(const Session* session) noexcept {
    return session == nullptr ? 0U : session->composite_parts.size();
}

std::string session_composite_part_name(const Session* session, int index) {
    if (session == nullptr || index < 0 ||
        static_cast<std::size_t>(index) >= session->composite_parts.size()) {
        return {};
    }
    return session->composite_parts[static_cast<std::size_t>(index)].name;
}

std::optional<CompositePartState> session_composite_part_state(
        const Session* session, int index) {
    if (session == nullptr || index < 0 ||
        static_cast<std::size_t>(index) >= session->composite_parts.size()) {
        return std::nullopt;
    }

    const auto& part = session->composite_parts[static_cast<std::size_t>(index)];
    CompositePartState state;
    state.name = part.name;
    state.asset_id = part.asset_id;
    state.instance_id = part.instance_id;
    state.texture_companion_attached = part.texture_companion_attached;
    state.placement_mode = part.placement.mode;
    state.placement_resolved = part.placement.resolved;
    state.host_instance_id = part.placement.host_instance_id;
    state.attachment_selector = part.placement.attachment_selector;

    if (state.placement_resolved && state.host_instance_id != kInvalidInstanceId) {
        for (std::size_t host_index = 0U;
             host_index < session->composite_parts.size();
             ++host_index) {
            const auto& host = session->composite_parts[host_index];
            if (host.instance_id != state.host_instance_id) continue;
            state.host_part_index = host_index;
            state.host_name = host.name;
            if (state.attachment_selector != kNoAttachmentSelector &&
                static_cast<std::size_t>(state.attachment_selector) <
                    host.scene.nodes.size()) {
                state.attachment_name =
                    host.scene.nodes[static_cast<std::size_t>(
                        state.attachment_selector)].name;
            }
            break;
        }
    }

    return state;
}

std::string describe_composite_part_state(
        const Session* session, int index) {
    const auto state = session_composite_part_state(session, index);
    if (!state) return {};

    std::ostringstream out;
    out << state->name
        << "\nasset=" << state->asset_id
        << " | instance=" << state->instance_id
        << " | PTX=" << (state->texture_companion_attached ? "attached" : "not-attached")
        << "\nplacement="
        << (state->placement_mode == CompositePlacementMode::HostJoint
                ? "host-joint"
                : "source-coordinates")
        << " | resolved=" << (state->placement_resolved ? "yes" : "no");

    if (state->placement_resolved) {
        out << "\nhostInstance=" << state->host_instance_id;
        if (state->host_part_index != kNoCompositePart) {
            out << " | hostPart=" << state->host_part_index;
            if (!state->host_name.empty()) out << " (" << state->host_name << ")";
        }
        if (state->attachment_selector != kNoAttachmentSelector) {
            out << "\njoint=" << state->attachment_selector;
            if (!state->attachment_name.empty()) {
                out << " (" << state->attachment_name << ")";
            }
        }
    }

    return out.str();
}

std::size_t session_composite_part_node_count(
        const Session* session, int part_index) noexcept {
    if (session == nullptr || part_index < 0 ||
        static_cast<std::size_t>(part_index) >= session->composite_parts.size()) {
        return 0U;
    }
    return session->composite_parts[static_cast<std::size_t>(part_index)].scene.nodes.size();
}

std::string session_composite_part_node_name(
        const Session* session, int part_index, int node_index) {
    if (session == nullptr || part_index < 0 || node_index < 0 ||
        static_cast<std::size_t>(part_index) >= session->composite_parts.size()) {
        return {};
    }
    const auto& nodes =
        session->composite_parts[static_cast<std::size_t>(part_index)].scene.nodes;
    if (static_cast<std::size_t>(node_index) >= nodes.size()) return {};
    return nodes[static_cast<std::size_t>(node_index)].name;
}

std::optional<std::uint32_t> session_composite_part_default_attachment_selector(
        const Session* session, int part_index) noexcept {
    if (session == nullptr || part_index < 0 ||
        static_cast<std::size_t>(part_index) >= session->composite_parts.size()) {
        return std::nullopt;
    }
    const auto& part = session->composite_parts[static_cast<std::size_t>(part_index)];
    if (!part.scene.default_attachment_selector ||
        *part.scene.default_attachment_selector >= part.scene.nodes.size()) {
        return std::nullopt;
    }
    return part.scene.default_attachment_selector;
}

std::string describe_session_diagnostics(const Session* session) {
    if (session == nullptr) return {};

    using spider::black_widow::StateFlag;
    using spider::black_widow::has_state;
    struct NamedFlag final {
        StateFlag flag;
        const char* name;
    };
    static constexpr NamedFlag kFlags[] = {
        {StateFlag::CanRender, "CanRender"},
        {StateFlag::CanWireframe, "CanWireframe"},
        {StateFlag::CanInspect, "CanInspect"},
        {StateFlag::CanShowHierarchy, "CanShowHierarchy"},
        {StateFlag::HasSkinning, "HasSkinning"},
        {StateFlag::HasSkinWeights, "HasSkinWeights"},
        {StateFlag::HasTextureBindings, "HasTextureBindings"},
        {StateFlag::CanPreviewImage, "CanPreviewImage"},
        {StateFlag::HasChildResources, "HasChildResources"},
        {StateFlag::IsText, "IsText"},
        {StateFlag::IsContainer, "IsContainer"},
        {StateFlag::HasCollision, "HasCollision"},
        {StateFlag::HasAdjacency, "HasAdjacency"},
        {StateFlag::HasTransformSelectors, "HasTransformSelectors"},
        {StateFlag::CanShowUv, "CanShowUv"},
        {StateFlag::ChildBrowserMode, "ChildBrowserMode"},
        {StateFlag::TextureCompanionAttachable, "TextureCompanionAttachable"},
        {StateFlag::TextureCompanionAttached, "TextureCompanionAttached"},
        {StateFlag::UvMapView, "UvMapView"},
        {StateFlag::CanInspectUv, "CanInspectUv"},
        {StateFlag::CanInspectMeshes, "CanInspectMeshes"},
        {StateFlag::CanInspectHierarchy, "CanInspectHierarchy"},
        {StateFlag::CanExportPng, "CanExportPng"},
        {StateFlag::CanAddModelPart, "CanAddModelPart"},
        {StateFlag::CanStageCompanion, "CanStageCompanion"},
    };

    std::ostringstream out;
    out << "family=" << session->probe.family
        << " domain=" << session->probe.domain
        << " support=" << session->probe.support
        << " evidence=" << session->probe.evidence
        << " content_confirmed="
        << (session->probe.content_confirmed ? "true" : "false");

    if (!session->detail.empty()) {
        std::string detail = session->detail;
        for (char& ch : detail) {
            if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
        }
        out << "\n  detail=" << detail;
    }

    const auto bits = black_widow_state(session);
    out << "\n  black_widow=0x" << std::hex << bits << std::dec << " [";
    bool first = true;
    for (const auto& item : kFlags) {
        if (!has_state(bits, item.flag)) continue;
        if (!first) out << ",";
        first = false;
        out << item.name;
    }
    out << "]";
    return out.str();
}

std::string describe_session(const Session* session) {
    if (session == nullptr) return "no session";
    std::ostringstream out;
    out << session->probe.family
        << " | domain=" << session->probe.domain
        << " | support=" << session->probe.support
        << " | evidence=" << session->probe.evidence
        << " | identity="
        << (session->probe.content_confirmed ? "content-confirmed" : "extension/name-only");
    if (session->renderable) {
        out << " | vertices=" << session->render_mesh.vertices.size()
            << " | triangles=" << (session->render_mesh.indices.size() / 3u)
            << " | uv0=" << session->render_mesh.uv0.size();
    } else if (session->image_preview.available()) {
        out << " | imagePreview=" << session->image_preview.width
            << "x" << session->image_preview.height;
    } else {
        out << " | preview=inspection";
    }
    if (!session->children.empty()) {
        out << " | children=" << session->children.size();
    }
    if (!session->composite_parts.empty()) {
        out << " | compositeParts=" << session->composite_parts.size();
    }
    out << " | spatialHierarchy="
        << (session->hierarchy_overlay.available() ? "yes" : "no");
    if (!session->attached_textures.empty()) {
        std::size_t attached = 0U;
        for (const auto& texture : session->attached_textures) {
            if (texture.available()) ++attached;
        }
        out << " | companionTextures=" << attached;
    }
    if (!session->composite_parts.empty()) {
        out << "\nComposite parts:";
        for (const auto& part : session->composite_parts) {
            out << "\n- " << part.name
                << " | slotBase=" << part.texture_slot_base
                << " | slotSpan=" << part.texture_slot_span
                << " | PTX=" << (part.texture_companion_attached ? "attached" : "not-attached");
        }
    }
    if (!session->detail.empty()) out << "\n" << session->detail;
    if (!session->texture_attachment_detail.empty()) {
        out << "\n" << session->texture_attachment_detail;
    }
    if (!session->trace.empty()) out << "\n" << session->trace;
    return out.str();
}

namespace {

// Everything a view of a session needs; spans in `view` point into the
// vectors here, so a PreparedView is filled in place and never moved.
struct PreparedView final {
    ViewState view;
    int width{};
    int height{};
    const HierarchyOverlay* hierarchy{};
    const std::vector<std::uint32_t>* texture_slots{};
    const std::vector<ImagePreview>* textures{};
    // Presentation-only mesh/banks used for dynamic CShell visuals. The
    // canonical Session render_mesh/composite_parts are never mutated by
    // Shl spawn/despawn.
    Mesh presentation_mesh;
    std::vector<std::uint32_t> presentation_texture_slots;
    std::vector<ImagePreview> presentation_textures;
    std::vector<ViewState::EffectSprite> effect_sprites;
    bool dynamic_presentation{};
    std::vector<Vec3> floor_shadow;
    std::vector<Vec3> collision_lines;
    std::vector<Vec3> room_collision_lines;
    std::vector<std::uint8_t> room_collision_kinds;
    HierarchyOverlay stage_hierarchy;
    std::shared_ptr<const Session> effect_host;  // keeps the stage bank's textures alive
    std::shared_ptr<const Session> common_host;  // and the common bank's
    std::shared_ptr<const Session> lender_host;  // and the archive's this one borrows from
    std::shared_ptr<const stage_room::Room> room;
    // The stage configuration drawn over the room or stage scene, and its lines.
    std::shared_ptr<const stage_markers::StageConfig> stage_config;
    stage_markers::Overlay marker_overlay;
    std::shared_ptr<const game_lights::LightTable> lights;  // the lamps drawn
    std::shared_ptr<const stage_room::LitColours> lit_colours;
};

[[nodiscard]] const Session::EffectBank* find_effect_bank(
    const Session& session, std::uint32_t slot) noexcept {
    const auto it = std::find_if(
        session.effect_banks.begin(), session.effect_banks.end(),
        [slot](const Session::EffectBank& bank) {
            return bank.resource_slot == slot;
        });
    return it == session.effect_banks.end() ? nullptr : &*it;
}

[[nodiscard]] const effect_bank::Record* find_effect_record(
    const Session& session, char kind, std::uint16_t id,
    std::uint32_t slot) noexcept {
    const auto* bank = find_effect_bank(session, slot);
    if (bank == nullptr) return nullptr;
    const auto it = std::find_if(
        bank->bank.records.begin(), bank->bank.records.end(),
        [kind, id](const effect_bank::Record& record) {
            return record.kind == kind && record.id == id;
        });
    return it == bank->bank.records.end() ? nullptr : &*it;
}

[[nodiscard]] const ImagePreview* find_effect_texture(
    const Session& session, std::uint32_t slot, std::uint16_t id) noexcept {
    const auto* bank = find_effect_bank(session, slot);
    if (bank == nullptr) return nullptr;
    const auto it = std::find_if(
        bank->textures.begin(), bank->textures.end(),
        [id](const Session::EffectTexture& texture) { return texture.id == id; });
    return it == bank->textures.end() ? nullptr : &it->image;
}

[[nodiscard]] char effect_kind_for_dispatch(
    std::uint8_t dispatch_kind) noexcept;

[[nodiscard]] bool effect_child_shape_is_valid(
    const motion::EffectChildRef& child) noexcept;

[[nodiscard]] Matrix4 effect_child_matrix(
    const motion::EffectChildRef& child) noexcept {
    constexpr float kDegreesToRadians = 0.017453292519943295769F;
    const std::array<float, 3> translation = child.translation;
    const std::array<float, 3> rotation = {
        child.rotation_degrees[0] * kDegreesToRadians,
        child.rotation_degrees[1] * kDegreesToRadians,
        child.rotation_degrees[2] * kDegreesToRadians};
    Matrix4 out = motion::attach_local_matrix_zyx(translation, rotation);
    // The V registrar stores a scale triplet. DMC3's row-vector transform
    // domain applies those factors to the three local basis rows.
    for (std::size_t component = 0U; component < 3U; ++component) {
        const float scale = child.scale[component];
        if (!std::isfinite(scale)) return Matrix4{};
        for (std::size_t column = 0U; column < 3U; ++column) {
            out.values[component * 4U + column] *= scale;
        }
    }
    return out;
}

[[nodiscard]] bool compose_effect_world(
    const Matrix4& parent, const motion::EffectChildRef& child,
    Matrix4* out) noexcept {
    if (out == nullptr || !effect_child_shape_is_valid(child)) return false;
    const auto local = effect_child_matrix(child);
    // Same local*parent order as the canonical MOD world transform builder.
    return matrix_ops::multiply(local, parent, out);
}

[[nodiscard]] const effect_bank::Record* find_animation_record(
    const Session& session, std::uint32_t slot, std::uint16_t id) noexcept {
    return find_effect_record(session, 'A', id, slot);
}

[[nodiscard]] char effect_kind_for_dispatch(
    std::uint8_t dispatch_kind) noexcept {
    switch (dispatch_kind) {
    case 0U: return 'P';
    case 1U: return 'E';
    case 2U: return 'G';
    case 3U: return 'V';
    default: return '\0';
    }
}

[[nodiscard]] std::uint8_t dispatch_kind_for_effect_kind(
    char effect_kind) noexcept {
    switch (effect_kind) {
    case 'P': return 0U;
    case 'E': return 1U;
    case 'G': return 2U;
    case 'V': return 3U;
    default: return 0xFFU;
    }
}

[[nodiscard]] bool effect_child_shape_is_valid(
    const motion::EffectChildRef& child) noexcept {
    if (effect_kind_for_dispatch(child.dispatch_kind) != child.effect_kind) {
        return false;
    }
    for (const float value : child.translation) {
        if (!std::isfinite(value)) return false;
    }
    for (const float value : child.rotation_degrees) {
        if (!std::isfinite(value)) return false;
    }
    for (const float value : child.scale) {
        if (!std::isfinite(value)) return false;
    }
    return true;
}

// Camera forward of the view being prepared (same mirrored basis as the
// renderer). Mode-2 axial billboards turn their width toward it.
thread_local Vec3 g_effect_view_forward{0.0F, 0.0F, 1.0F};
thread_local Vec3 g_effect_view_right{1.0F, 0.0F, 0.0F};
thread_local Vec3 g_effect_view_up{0.0F, 1.0F, 0.0F};

void set_effect_view_basis(float yaw, float pitch) noexcept {
    const float cy = std::cos(yaw);
    const float sy = std::sin(yaw);
    const float cp = std::cos(pitch);
    const float sp = std::sin(pitch);
    // The renderer's mirrored camera basis (view_renderer.cpp, effect quads).
    g_effect_view_right = {-cy, 0.0F, -sy};
    g_effect_view_up = {0.0F, cp, -sp};
    // forward = right x up.
    g_effect_view_forward = {sy * cp, -cy * sp, -cy * cp};
}

[[nodiscard]] Vec3 effect_row_transform(const Vec3& p, const Matrix4& m) noexcept {
    return {
        p.x * m.values[0] + p.y * m.values[4] + p.z * m.values[8] + m.values[12],
        p.x * m.values[1] + p.y * m.values[5] + p.z * m.values[9] + m.values[13],
        p.x * m.values[2] + p.y * m.values[6] + p.z * m.values[10] + m.values[14],
    };
}

// E records of mode 5: the model the record names, scaled and turned by the
// record like a mode 2 quad, coloured by its track. Drawn in rest, a triangle
// at a time with the other effects.
void append_effect_model(const Session& session, const effect_bank::EffectDescriptor& descriptor,
                         const effect_bank::Record& record, std::uint32_t slot, const Matrix4& world, float age,
                         std::vector<ViewState::EffectSprite>* out) {
    const auto* bank = find_effect_bank(session, slot);
    if (bank == nullptr) return;
    const auto model = std::find_if(bank->models.begin(), bank->models.end(),
                                    [&](const Session::EffectModel& m) { return m.id == descriptor.model; });
    // A model that came without a texture is one the game does not draw (0x1402E461A).
    if (model == bank->models.end() || model->textures.empty()) return;
    constexpr float kDegreesToRadians = 0.017453292519943295769F;
    const Matrix4 rotation = motion::attach_local_matrix_zyx(
        {0.0F, 0.0F, 0.0F}, {descriptor.rotation_degrees[0] * kDegreesToRadians,
                             descriptor.rotation_degrees[1] * kDegreesToRadians,
                             descriptor.rotation_degrees[2] * kDegreesToRadians});
    Matrix4 local_to_world;
    if (!matrix_ops::multiply(rotation, world, &local_to_world)) return;
    std::array<std::uint8_t, 4> colour{0x80U, 0x80U, 0x80U, 0x80U};
    if (descriptor.colour_known) {
        const auto track = particle::read_track(record.bytes, effect_bank::kEffectColourTrack);
        const auto now = particle::track_color_at(track, 4U, age);
        for (std::size_t k = 0U; k < 4U; ++k) colour[k] = now[k];
    }
    if (colour[3] == 0U) return;
    const Mesh& mesh = model->mesh;
    const auto& scale = descriptor.scale;
    std::vector<Vec3> placed;
    placed.reserve(mesh.vertices.size());
    for (const auto& v : mesh.vertices) {
        placed.push_back(effect_row_transform({v.x * scale[0], v.y * scale[1], v.z * scale[2]}, local_to_world));
    }
    ViewState::EffectSprite sprite{};
    sprite.oriented = true;
    sprite.mapped = true;
    sprite.per_vertex = true;
    // The texture's slide, whole turns left out.
    std::array<float, 2> slide{};
    for (std::size_t k = 0U; descriptor.slides && k < 2U; ++k) {
        slide[k] = std::fmod(descriptor.slide_start[k] + descriptor.slide_speed[k] * age, 1.0F);
    }
    for (std::size_t t = 0U; t + 2U < mesh.indices.size(); t += 3U) {
        const std::array<std::uint32_t, 4> corner{mesh.indices[t], mesh.indices[t + 1U], mesh.indices[t + 2U], mesh.indices[t + 2U]};
        if (std::max({corner[0], corner[1], corner[2]}) >= placed.size()) continue;
        const std::size_t triangle = t / 3U;
        sprite.texture = nullptr;
        if (triangle < model->triangle_textures.size() && model->triangle_textures[triangle] < model->textures.size() &&
            model->textures[model->triangle_textures[triangle]].available()) {
            sprite.texture = &model->textures[model->triangle_textures[triangle]];
        }
        sprite.solid = sprite.texture == nullptr;
        const std::uint8_t own = corner[0] < mesh.blend0.size() ? mesh.blend0[corner[0]] & 0xFU : 0U;
        sprite.additive = descriptor.blend == effect_bank::kEffectBlendAdditive || own == 2U;
        for (std::size_t c = 0U; c < 4U; ++c) {
            const auto v = corner[c];
            sprite.corners[c] = placed[v];
            sprite.corner_uv[c] = mesh.has_uv0() ? std::array<float, 2>{mesh.uv0[v].u + slide[0], mesh.uv0[v].v + slide[1]} : std::array<float, 2>{};
            for (std::size_t k = 0U; k < 4U; ++k) {
                // Both colours count 0x80 as one.
                const int vertex = mesh.has_color0() ? mesh.color0[v][k] : 0x80;
                sprite.corner_tint[c][k] =
                    static_cast<std::uint8_t>(std::min(255, (static_cast<int>(colour[k]) * vertex / 128 * 255 + 64) / 128));
            }
        }
        out->push_back(sprite);
    }
}

[[nodiscard]] bool append_effect_sprite(
    const Session& session, const motion::EffectChildRef& child,
    const Matrix4& world, float age,
    std::vector<ViewState::EffectSprite>* out) {
    if (out == nullptr || child.effect_kind != 'E') return true;
    const auto* record = find_effect_record(
        session, 'E', child.effect_id, child.resource_slot);
    if (record == nullptr) return false;
    auto descriptor = effect_bank::effect_descriptor(*record);
    if (!descriptor.has_value()) return false;
    descriptor = effect_bank::effect_at(*descriptor, age);
    // CEffect draw 0x1402E5C70 dispatches modes 0/1/2/5; modes 3 and 4 draw
    // nothing. Mode 0 keeps its undecoded resource contract.
    if (descriptor->mode == 5U) {
        append_effect_model(session, *descriptor, *record, child.resource_slot, world, age, out);
        return true;
    }
    if (descriptor->mode != 1U && descriptor->mode != 2U) return true;

    effect_bank::SpriteFrame frame = descriptor->rectangle;
    std::uint16_t texture_id = descriptor->texture;
    if (descriptor->animation_gate == 1U && descriptor->animation != 0xFFFFU) {
        const auto* animation_record = find_animation_record(
            session, child.resource_slot, descriptor->animation);
        if (animation_record != nullptr) {
            const auto animation = effect_bank::sprite_animation(*animation_record);
            if (animation.has_value() && !animation->frames.empty()) {
                texture_id = animation->texture;
                // A frame every `frame_time` ticks of the effect's age; a
                // looping animation restarts at its loop frame, another
                // holds its last (st006's fire: 32 frames, 2 ticks each).
                const auto count = animation->frames.size();
                const float step = static_cast<float>(std::max<std::uint8_t>(animation->frame_time, 1U));
                auto index = static_cast<std::size_t>(std::max(age, 0.0F) / step);
                if (index >= count) {
                    const std::size_t restart = animation->loop_frame < count ? animation->loop_frame : 0U;
                    index = animation->loop ? restart + (index - count) % (count - restart) : count - 1U;
                }
                frame = animation->frames[index];
            }
        }
    }
    if (frame.w == 0U || frame.h == 0U) return true;
    const auto* texture = find_effect_texture(
        session, child.resource_slot, texture_id);
    if (texture == nullptr || !texture->available()) return false;
    const float inv_w = 1.0F / static_cast<float>(texture->width);
    const float inv_h = 1.0F / static_cast<float>(texture->height);
    ViewState::EffectSprite sprite{
        world,
        texture,
        static_cast<float>(frame.w),
        static_cast<float>(frame.h),
        static_cast<float>(frame.x) * inv_w,
        static_cast<float>(frame.y) * inv_h,
        static_cast<float>(frame.x + frame.w) * inv_w,
        static_cast<float>(frame.y + frame.h) * inv_h};
    if (descriptor->colour_known) {
        // The colour track at the effect's age; the PS2 colour scale (0x80
        // = 1.0) onto the renderer's (255 = 1.0). A sprite takes group 0
        // unless the track lerps four groups (one per corner).
        const auto track = particle::read_track(record->bytes, effect_bank::kEffectColourTrack);
        const auto colour = particle::track_color_at(track, 4U, age);
        const auto scale = [](std::uint8_t c) {
            return static_cast<std::uint8_t>(std::min(255, (static_cast<int>(c) * 255 + 64) / 128));
        };
        for (std::size_t k = 0U; k < 4U; ++k) sprite.tint[k] = scale(colour[k]);
        if (track.enabled && track.ease >= 2U) {
            sprite.per_vertex = true;
            for (std::size_t g = 0U; g < 4U; ++g) {
                for (std::size_t k = 0U; k < 4U; ++k) sprite.corner_tint[g][k] = scale(colour[g * 4U + k]);
            }
        }
        sprite.additive = descriptor->blend == effect_bank::kEffectBlendAdditive;
    }
    if (!descriptor->geometry_known) {
        out->push_back(sprite);
        return true;
    }
    const auto& a = descriptor->size;
    const auto& b = descriptor->pivot;
    const auto& scale = descriptor->scale;
    if (descriptor->mode == 1U) {
        // 0x1402E5D00: camera-facing, extents x in [-Bx, Ax-Bx], y in
        // [-By, Ay-By] on the screen, whose y runs down: up from the root
        // the sprite reaches By, down Ay - By (st006 / st002's fire E 7, 60 x
        // 120 pivoted at 30 100, rises from 20 below its root to 100 above,
        // its glow E 154 sitting 40 up at the flame's middle). Scaled by
        // |row i| of the effect world times the record scale (0x1402E5FC2).
        const auto row_length = [&world](std::size_t row) {
            const float* r = &world.values[row * 4U];
            return std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
        };
        const float sx = row_length(0U) * std::fabs(scale[0]);
        const float sy = row_length(1U) * std::fabs(scale[1]);
        if (!(sx > 0.0F) || !(sy > 0.0F) || !(a[0] > 0.0F) || !(a[1] > 0.0F)) {
            return true;
        }
        sprite.extents = true;
        sprite.left = -b[0] * sx;
        sprite.right = (a[0] - b[0]) * sx;
        sprite.bottom = -(a[1] - b[1]) * sy;
        sprite.top = b[1] * sy;
        if (scale[0] < 0.0F) std::swap(sprite.u0, sprite.u1);
        if (scale[1] < 0.0F) std::swap(sprite.v0, sprite.v1);
        out->push_back(sprite);
        return true;
    }
    // 0x1402E69E0: quad -B, -B+U, -B+U+V, -B+V with U = (Ax,0,Az),
    // V = (0,Ay,0), transformed by S (record scale), R(D) (0x1403304A0,
    // Rz*Ry*Rx) and the effect world.
    constexpr float kDegreesToRadians = 0.017453292519943295769F;
    const Matrix4 rotation = motion::attach_local_matrix_zyx(
        {0.0F, 0.0F, 0.0F},
        {descriptor->rotation_degrees[0] * kDegreesToRadians,
         descriptor->rotation_degrees[1] * kDegreesToRadians,
         descriptor->rotation_degrees[2] * kDegreesToRadians});
    Matrix4 local_to_world;
    if (!matrix_ops::multiply(rotation, world, &local_to_world)) return true;
    const auto place = [&](float x, float y, float z) {
        return effect_row_transform(
            {x * scale[0], y * scale[1], z * scale[2]}, local_to_world);
    };
    Vec3 c0 = place(-b[0], -b[1], -b[2]);
    Vec3 c1 = place(a[0] - b[0], -b[1], a[2] - b[2]);
    Vec3 c2 = place(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
    Vec3 c3 = place(-b[0], a[1] - b[1], -b[2]);
    if (descriptor->orientation != 0U) {
        // Variants 1..3 rebuild the width axis from the camera (cross
        // products at 0x1402E6CB8): keep the U edge, turn V to face the view.
        const Vec3 axis{c1.x - c0.x, c1.y - c0.y, c1.z - c0.z};
        const Vec3 width_edge{c3.x - c0.x, c3.y - c0.y, c3.z - c0.z};
        const float width = std::sqrt(width_edge.x * width_edge.x +
                                      width_edge.y * width_edge.y +
                                      width_edge.z * width_edge.z);
        const auto& f = g_effect_view_forward;
        Vec3 side{axis.y * f.z - axis.z * f.y, axis.z * f.x - axis.x * f.z,
                  axis.x * f.y - axis.y * f.x};
        const float side_length = std::sqrt(side.x * side.x + side.y * side.y + side.z * side.z);
        if (side_length > 1.0e-6F && width > 0.0F) {
            const float k = width / side_length;
            side = {side.x * k, side.y * k, side.z * k};
            const Vec3 mid{0.5F * (c0.x + c3.x), 0.5F * (c0.y + c3.y), 0.5F * (c0.z + c3.z)};
            c0 = {mid.x - 0.5F * side.x, mid.y - 0.5F * side.y, mid.z - 0.5F * side.z};
            c3 = {mid.x + 0.5F * side.x, mid.y + 0.5F * side.y, mid.z + 0.5F * side.z};
            c1 = {c0.x + axis.x, c0.y + axis.y, c0.z + axis.z};
            c2 = {c3.x + axis.x, c3.y + axis.y, c3.z + axis.z};
        }
    }
    sprite.oriented = true;
    sprite.corners = {c0, c1, c2, c3};
    out->push_back(sprite);
    return true;
}

// P records of class 3 (CPtclSprt00): a 12-quad burst simulated from tick 0
// to the entry's age (the EXE integrates 1.0 per 60 Hz update; the first
// update runs on the frame the entry appears). The draw is a pure function of
// age and the record, so the simulation is replayed per frame. Random draws
// use a fixed per-record seed: the retail generator is not reproducible
// across runs either. Classes other than 3 keep returning without drawing.
[[nodiscard]] bool append_effect_particles(
    const Session& session, const motion::EffectChildRef& child,
    const Matrix4& world, float age,
    std::vector<ViewState::EffectSprite>* out) {
    if (out == nullptr || child.effect_kind != 'P') return true;
    const auto* record = find_effect_record(
        session, 'P', child.effect_id, child.resource_slot);
    if (record == nullptr) return false;
    const auto def = particle::parse(record->bytes);
    if (!def.has_value()) return true;
    particle::Animation timing;
    const ImagePreview* texture = nullptr;
    const effect_bank::SpriteAnimation* animation_ptr = nullptr;
    std::optional<effect_bank::SpriteAnimation> animation;
    if (def->cls == 3U) {
        const auto* animation_record =
            find_animation_record(session, child.resource_slot, def->animation);
        if (animation_record == nullptr) return true;
        animation = effect_bank::sprite_animation(*animation_record);
        if (!animation.has_value() || animation->frames.empty()) return true;
        animation_ptr = &*animation;
        texture = find_effect_texture(session, child.resource_slot, animation->texture);
        if (texture == nullptr || !texture->available()) return true;
        timing.frame_time = animation->frame_time;
        timing.last_frame = static_cast<std::uint8_t>(
            std::min<std::size_t>(animation->frames.size() - 1U, 255U));
        timing.loop = animation->loop;
        timing.loop_frame = animation->loop_frame;
        timing.frame_count = static_cast<std::uint32_t>(animation->frames.size());
    }
    const std::uint32_t seed =
        (static_cast<std::uint32_t>(child.effect_id) + 1U) * 2654435761U ^
        (child.resource_slot * 40503U);
    particle::Simulation simulation(*def, timing, seed);
    const int updates = static_cast<int>(std::min(std::floor(age), 600.0F)) + 1;
    for (int i = 0; i < updates; ++i) {
        if (!simulation.update(world)) return true;  // expired
    }
    particle::Camera camera;
    camera.right = g_effect_view_right;
    camera.up = g_effect_view_up;
    camera.forward = g_effect_view_forward;
    std::vector<particle::Quad> quads;
    simulation.quads(world, camera, &quads);
    float u0 = 0.0F, v0 = 0.0F, u1 = 1.0F, v1 = 1.0F;
    if (animation_ptr != nullptr) {
        const auto& frame = animation_ptr->frames[std::min<std::size_t>(
            simulation.frame(), animation_ptr->frames.size() - 1U)];
        if (frame.w == 0U || frame.h == 0U) return true;
        const float inv_w = 1.0F / static_cast<float>(texture->width);
        const float inv_h = 1.0F / static_cast<float>(texture->height);
        // 0x140313EA0: u1 / v1 reach the last texel of the cell (size - 1).
        u0 = static_cast<float>(frame.x) * inv_w;
        v0 = static_cast<float>(frame.y) * inv_h;
        u1 = static_cast<float>(frame.x + frame.w - 1U) * inv_w;
        v1 = static_cast<float>(frame.y + frame.h - 1U) * inv_h;
    }
    for (const auto& quad : quads) {
        ViewState::EffectSprite sprite{};
        sprite.world = world;
        sprite.texture = texture;
        sprite.solid = texture == nullptr;
        sprite.u0 = u0;
        sprite.v0 = v0;
        sprite.u1 = u1;
        sprite.v1 = v1;
        sprite.oriented = true;
        sprite.corners = quad.corners;
        sprite.per_vertex = true;
        sprite.corner_tint = quad.rgba;
        sprite.line = quad.line;
        sprite.additive = quad.additive;
        out->push_back(sprite);
    }
    return true;
}

bool collect_effect_children(
    const Session& session, const motion::RuntimeEffectInstance& instance,
    const motion::EffectChildRef& child, const Matrix4& parent_world,
    float age, std::vector<ViewState::EffectSprite>* out, std::size_t depth);

// G records (CGenerator): an invisible spawner replayed from tick 0 to the
// entry's age; every spawn is a child effect (P, E, G or V) drawn at its own
// age. The generator ticks once per 60 Hz update with the entry's current
// world (earlier ticks reuse it: an approximation for moving owners). Random
// draws use a fixed per-record seed (the retail generator is unseeded).
[[nodiscard]] bool append_effect_generator(
    const Session& session, const motion::RuntimeEffectInstance& instance,
    const motion::EffectChildRef& child, const Matrix4& world, float age,
    std::vector<ViewState::EffectSprite>* out, std::size_t depth) {
    const auto* record = find_effect_record(
        session, 'G', child.effect_id, child.resource_slot);
    if (record == nullptr) return false;
    const auto def = generator::parse(record->bytes);
    if (!def.has_value()) return true;
    std::optional<generator::Clip> clip;
    if (def->motion == 1U) {
        const auto* clip_record = find_effect_record(
            session, 'C', def->clip, child.resource_slot);
        if (clip_record != nullptr) clip = generator::parse_clip(clip_record->bytes);
    }
    std::uint32_t state = (static_cast<std::uint32_t>(child.effect_id) + 1U) * 2654435761U ^
                          (child.resource_slot * 40503U) ^ 0x9E3779B9U;
    generator::Simulation simulation(
        *def,
        [&state]() {
            state = state * 1664525U + 1013904223U;  // 0x140059390 stand-in
            return state;
        },
        clip.has_value() ? &*clip : nullptr);
    const int ticks = static_cast<int>(std::min(std::floor(age), 600.0F)) + 1;
    std::vector<generator::Spawn> spawns;
    for (int i = 0; i < ticks; ++i) {
        if (!simulation.step(world, &spawns)) break;
    }
    // Many spawns of a fast generator are long dead: keep the newest ones.
    constexpr std::size_t kMaxSpawns = 160U;
    const std::size_t first = spawns.size() > kMaxSpawns ? spawns.size() - kMaxSpawns : 0U;
    const auto ticks_run = static_cast<float>(simulation.tick());
    for (std::size_t i = first; i < spawns.size(); ++i) {
        const auto& spawn = spawns[i];
        const char kind = effect_kind_for_dispatch(spawn.kind);
        if (kind == '\0') continue;
        // The creator runs inside tick `spawn.tick`; the child updates from the next one.
        const float child_age = ticks_run - static_cast<float>(spawn.tick) - 1.0F;
        if (child_age < 0.0F) continue;
        motion::EffectChildRef spawned;
        spawned.effect_kind = kind;
        spawned.effect_id = spawn.id;
        spawned.resource_slot = child.resource_slot;
        spawned.dispatch_kind = spawn.kind;
        spawned.scale = {1.0F, 1.0F, 1.0F};
        spawned.evidence = child.evidence;
        Matrix4 parent;
        parent.values = spawn.matrix;
        if (spawn.follow) {
            Matrix4 composed;
            Matrix4 live;
            live.values = simulation.parent_world();
            if (!matrix_ops::multiply(parent, live, &composed)) continue;
            parent = composed;
        }
        if (find_effect_record(session, kind, spawn.id, child.resource_slot) == nullptr) continue;
        (void)collect_effect_children(session, instance, spawned, parent, child_age, out, depth + 1U);
    }
    return true;
}

// V-local clock (0x140324A80): every update first adds dt (0x1403261B0,
// 1.0 per 60 Hz tick at unit speed) to V+0xF0, then spawns each entry whose
// signed i16 +0x04 threshold is below the accumulator. The spawn update is
// state 0 (0x140324C50) and only zeroes the accumulator, so an entry with
// threshold a appears at V age floor(a) + 1 (age 1 for a <= 0). Script frames
// are the same 60 Hz ticks.
[[nodiscard]] float effect_entry_spawn_age(std::int16_t activation) noexcept {
    return static_cast<float>(activation < 0 ? 0 : activation) + 1.0F;
}

bool collect_effect_children(
    const Session& session, const motion::RuntimeEffectInstance& instance,
    const motion::EffectChildRef& child, const Matrix4& parent_world,
    float age, std::vector<ViewState::EffectSprite>* out, std::size_t depth) {
    if (out == nullptr || depth >= 16U ||
        !effect_child_shape_is_valid(child) ||
        find_effect_record(session, child.effect_kind, child.effect_id,
                           child.resource_slot) == nullptr) {
        return false;
    }
    // `age` is this entry's own age: not spawned yet below zero.
    if (!(age >= 0.0F)) return true;
    Matrix4 world;
    if (!compose_effect_world(parent_world, child, &world)) return false;
    if (child.effect_kind == 'E') {
        const auto* record = find_effect_record(
            session, 'E', child.effect_id, child.resource_slot);
        const auto descriptor = record == nullptr
            ? std::optional<effect_bank::EffectDescriptor>{}
            : effect_bank::effect_descriptor(*record);
        // CEffect retires once its +0x80 countdown is negative: drawn for
        // ages 0..lifetime. A +0x84 record is held until its V is retired.
        if (descriptor.has_value() && descriptor->lifetime_known &&
            !descriptor->held_by_parent &&
            age > static_cast<float>(descriptor->lifetime_ticks)) {
            return true;
        }
        return append_effect_sprite(session, child, world, age, out);
    }
    if (child.effect_kind == 'P') {
        return append_effect_particles(session, child, world, age, out);
    }
    if (child.effect_kind == 'G') {
        return append_effect_generator(session, instance, child, world, age, out, depth);
    }
    if (child.effect_kind != 'V') return true;
    // Profile bindings may already carry the reverse-confirmed graph (Lady
    // currently does). Generic profiles are also allowed to provide only the
    // V root: in that case decode the exact child dispatch table from the
    // retained FXBANK record. No semantic name or guessed child is introduced.
    std::vector<motion::EffectChildRef> decoded_children;
    std::span<const motion::EffectChildRef> children = child.children;
    if (children.empty()) {
        const auto* record = find_effect_record(
            session, 'V', child.effect_id, child.resource_slot);
        const auto composite = record == nullptr
            ? std::optional<effect_bank::CompositeRecord>{}
            : effect_bank::composite_record(*record);
        if (composite.has_value()) {
            decoded_children.reserve(composite->entries.size());
            for (const auto& entry : composite->entries) {
                const char kind = effect_kind_for_dispatch(entry.dispatch_kind);
                if (kind == '\0') return false;
                motion::EffectChildRef decoded;
                decoded.effect_kind = kind;
                decoded.effect_id = entry.id;
                decoded.resource_slot = child.resource_slot;
                decoded.dispatch_kind = entry.dispatch_kind;
                decoded.translation = entry.translation;
                decoded.rotation_degrees = entry.rotation_degrees;
                decoded.scale = entry.scale;
                decoded.evidence = child.evidence;
                decoded.activation_offset = entry.activation_offset;
                decoded_children.push_back(decoded);
            }
            children = decoded_children;
        }
    }
    for (const auto& nested : children) {
        if (!collect_effect_children(
                session, instance, nested, world,
                age - effect_entry_spawn_age(nested.activation_offset),
                out, depth + 1U)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool build_effect_presentation(
    const Session& session, PreparedView* out) {
    if (out == nullptr || session.effect_runtime == nullptr) return false;
    try {
        set_effect_view_basis(out->view.yaw_radians, out->view.pitch_radians);
        std::vector<ViewState::EffectSprite> staged;
        const auto common = stage_room::common_effect_host();
        const auto lender = stage_room::lender_host(session.archive_name);
        // One effect that cannot be drawn leaves the others.
        for (const auto& instance : session.effect_runtime->presentation_instances()) {
            const auto& source = instance.source;
            if (!source.world_authoritative) continue;
            const std::size_t before = staged.size();
            const Session* host = &session;
            std::uint32_t slot = source.resource_slot;
            if (slot == motion::kCommonEffectSlot || slot == motion::kLenderEffectSlot) {
                // From the common bank (static_effect.pac), or another enemy's.
                const auto& from = slot == motion::kLenderEffectSlot ? lender : common;
                host = nullptr;
                for (std::size_t i = 0U; from != nullptr && i < from->effect_banks.size() && host == nullptr; ++i) {
                    slot = from->effect_banks[i].resource_slot;
                    if (find_effect_record(*from, source.effect_kind, static_cast<std::uint16_t>(source.effect_id), slot) != nullptr) {
                        host = from.get();
                    }
                }
                if (host == nullptr) continue;
                out->common_host = common;
                out->lender_host = lender;
            }
            bool drawn = true;
            if (!source.children.empty()) {
                // The binding's child span is the root V's entry table.
                for (const auto& child : source.children) {
                    drawn = drawn && collect_effect_children(*host, instance, child, source.world,
                                                             instance.age - effect_entry_spawn_age(child.activation_offset),
                                                             &staged, 0U);
                }
            } else {
                // A generic profile may register an E/V root without a prebuilt
                // child span. Resolve that root through the same raw bank path.
                motion::EffectChildRef root;
                root.effect_kind = source.effect_kind;
                root.effect_id = static_cast<std::uint16_t>(source.effect_id);
                root.resource_slot = slot;
                root.dispatch_kind = dispatch_kind_for_effect_kind(source.effect_kind);
                root.evidence = source.evidence;
                root.scale = {1.0F, 1.0F, 1.0F};
                drawn = collect_effect_children(*host, instance, root, source.world, instance.age, &staged, 0U);
            }
            if (!drawn) staged.resize(before);
        }
        if (staged.empty()) return false;
        out->effect_sprites.insert(
            out->effect_sprites.end(), staged.begin(), staged.end());
        return true;
    } catch (...) {
        return false;
    }
}

// Longest time (game frames) an effect shows: E lifetimes (+0x80) added to
// the V entry spawn ages; a record held by its parent counts 90.
[[nodiscard]] float effect_extent(const Session& host, char kind, std::uint16_t id, std::uint32_t slot,
                                  int depth) noexcept {
    if (depth > 8) return 0.0F;
    const auto* record = find_effect_record(host, kind, id, slot);
    if (record == nullptr) return 0.0F;
    if (kind == 'E') {
        const auto descriptor = effect_bank::effect_descriptor(*record);
        if (!descriptor.has_value()) return 0.0F;
        if (descriptor->lifetime_known && !descriptor->held_by_parent) {
            return static_cast<float>(descriptor->lifetime_ticks);
        }
        return 90.0F;
    }
    if (kind == 'P') {
        const auto def = particle::parse(record->bytes);
        if (!def.has_value()) return 0.0F;
        return def->life >= 0 ? static_cast<float>(def->life) + 1.0F : 90.0F;
    }
    if (kind == 'G') {
        const auto def = generator::parse(record->bytes);
        if (!def.has_value()) return 0.0F;
        // Spawning lasts `life` ticks (endless: assume a few seconds), then the
        // last child plays out.
        const float spawning = def->endless ? 300.0F : static_cast<float>(std::max(def->life, 0));
        const char child = effect_kind_for_dispatch(def->child_kind);
        const float tail = child == '\0' ? 0.0F : effect_extent(host, child, def->child_id, slot, depth + 1);
        return static_cast<float>(def->first_delay > 0 ? def->first_delay : 0) + spawning + tail;
    }
    if (kind != 'V') return 0.0F;
    const auto composite = effect_bank::composite_record(*record);
    if (!composite.has_value()) return 0.0F;
    float longest = 0.0F;
    for (const auto& entry : composite->entries) {
        const char child = effect_kind_for_dispatch(entry.dispatch_kind);
        if (child == '\0') continue;
        longest = std::max(longest, effect_entry_spawn_age(entry.activation_offset) +
                                        effect_extent(host, child, entry.id, slot, depth + 1));
    }
    return longest;
}

// The effects of a stage: those its layout keeps on its objects, then
// those its configuration places (STE, stage_markers::placed_effects).
[[nodiscard]] std::vector<stage_room::Room::LayoutEffect> stage_effects(const stage_room::Room& room) {
    auto effects = room.effects;
    for (const auto& placed : stage_markers::placed_effects(room.name)) {
        effects.push_back({.kind = placed.kind,
                           .id = placed.id,
                           .position = {placed.position.x, placed.position.y, placed.position.z},
                           .once = false,
                           .rotation_degrees = {placed.rotation_degrees.x, placed.rotation_degrees.y,
                                                placed.rotation_degrees.z},
                           .scale = {placed.scale.x, placed.scale.y, placed.scale.z}});
    }
    return effects;
}

// The stage's effects played in a loop from its effect bank, placed with
// the room.
void append_room_effects(std::span<const stage_room::Room::LayoutEffect> effects,
                         const std::shared_ptr<const Session>& host, const stage_room::Placement& placement,
                         float room_time, PreparedView* out) {
    if (out == nullptr || !host || effects.empty() || !(room_time > 0.0F)) return;
    set_effect_view_basis(out->view.yaw_radians, out->view.pitch_radians);
    motion::RuntimeEffectInstance instance;
    std::vector<ViewState::EffectSprite> staged;
    std::size_t index = 0U;
    for (const auto& effect : effects) {
        ++index;
        if (dispatch_kind_for_effect_kind(effect.kind) == 0xFFU) continue;
        motion::EffectChildRef root;
        root.effect_kind = effect.kind;
        root.effect_id = effect.id;
        root.resource_slot = 0U;
        root.dispatch_kind = dispatch_kind_for_effect_kind(effect.kind);
        root.evidence = motion::EvidenceStatus::EXE_AND_CORPUS_CONFIRMED;
        root.rotation_degrees = {effect.rotation_degrees.x, effect.rotation_degrees.y, effect.rotation_degrees.z};
        root.scale = {effect.scale.x, effect.scale.y, effect.scale.z};
        const float extent = effect_extent(*host, effect.kind, effect.id, 0U, 0);
        float age = 0.0F;
        if (effect.once) {
            // A broken object's beff plays once from the break toggle.
            age = stage_room::broken_frames();
            if (age < 0.0F || age > std::max(extent, 1.0F)) continue;
        } else {
            const float period = std::clamp(extent + 20.0F, 60.0F, 600.0F);
            // Each effect keeps its own phase so neighbours do not pulse together.
            age = std::fmod(room_time + static_cast<float>(index) * 17.0F, period);
        }
        Matrix4 world;
        const Vec3 x = stage_room::room_direction_to_model(placement, {1.0F, 0.0F, 0.0F});
        const Vec3 z = stage_room::room_direction_to_model(placement, {0.0F, 0.0F, 1.0F});
        const Vec3 at = stage_room::room_to_model(placement, effect.position);
        world.values = {x.x, x.y, x.z, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, z.x, z.y, z.z, 0.0F, at.x, at.y, at.z, 1.0F};
        (void)collect_effect_children(*host, instance, root, world, age, &staged, 0U);
    }
    if (staged.empty()) return;
    out->effect_host = host;
    out->effect_sprites.insert(out->effect_sprites.end(), staged.begin(), staged.end());
}

// A cutscene's effects (its Effect / EffectI clips) from its own effect
// bank, at the ages the timeline gives them.
void append_demo_effects(const Session& session, PreparedView* out) {
    if (out == nullptr || !demo::is_demo(&session)) return;
    const auto host = demo::effect_host(session);
    if (!host) return;
    const auto shots = demo::active_effects(session);
    if (shots.empty()) return;
    set_effect_view_basis(out->view.yaw_radians, out->view.pitch_radians);
    motion::RuntimeEffectInstance instance;
    std::vector<ViewState::EffectSprite> staged;
    for (const auto& shot : shots) {
        const auto dispatch = dispatch_kind_for_effect_kind(shot.kind);
        if (dispatch == 0xFFU) continue;
        // Without a cut the effect plays its own length once.
        if (!shot.cut && shot.age > std::max(effect_extent(*host, shot.kind, shot.id, 0U, 0), 1.0F)) continue;
        motion::EffectChildRef root;
        root.effect_kind = shot.kind;
        root.effect_id = shot.id;
        root.resource_slot = 0U;
        root.dispatch_kind = dispatch;
        root.evidence = motion::EvidenceStatus::STRUCTURAL_CONFIRMED;
        root.scale = {1.0F, 1.0F, 1.0F};
        (void)collect_effect_children(*host, instance, root, shot.world, shot.age, &staged, 0U);
    }
    if (staged.empty()) return;
    out->effect_host = host;
    out->effect_sprites.insert(out->effect_sprites.end(), staged.begin(), staged.end());
}

// The effect started from the ⋮ menu, on a wall clock, looping: at the feet
// of what is shown (a stage: its floor spot); with a free or a cutscene's
// camera, in the middle of the picture at the depth of the models.
void append_launched_effect(const Session& session, std::span<const Vec3> rest, PreparedView* out) {
    if (out == nullptr || !session.launched_effect) return;
    const auto& launched = *session.launched_effect;
    const Session& host = launched.host ? *launched.host : session;
    const auto dispatch = dispatch_kind_for_effect_kind(launched.kind);
    if (dispatch == 0xFFU) return;
    Vec3 at = out->view.room_pivot;
    if (!rest.empty()) {
        double x = 0.0, z = 0.0;
        float floor = std::numeric_limits<float>::infinity();
        for (const auto& v : rest) {
            x += v.x;
            z += v.z;
            floor = std::min(floor, v.y);
        }
        const auto n = static_cast<double>(rest.size());
        at = {static_cast<float>(x / n), floor, static_cast<float>(z / n)};
    }
    if (out->view.fly) {
        // In front of the nearest model in the middle of the picture (within
        // about 20 degrees of the view axis), so it is not hidden behind it.
        const auto& eye = out->view.fly_eye;
        const auto forward = camera_basis(out->view.yaw_radians, out->view.pitch_radians).forward;
        const auto along = [&](const Vec3& v) {
            return (v.x - eye.x) * forward.x + (v.y - eye.y) * forward.y + (v.z - eye.z) * forward.z;
        };
        float depth = std::max(along(at), 1.0F);
        const std::size_t step = std::max<std::size_t>(1U, rest.size() / 4096U);
        for (std::size_t i = 0U; i < rest.size(); i += step) {
            const auto& v = rest[i];
            const float t = along(v);
            if (!(t > 1.0F)) continue;
            const Vec3 off{v.x - eye.x - forward.x * t, v.y - eye.y - forward.y * t, v.z - eye.z - forward.z * t};
            if (off.x * off.x + off.y * off.y + off.z * off.z < t * t * 0.13F) depth = std::min(depth, t * 0.7F);
        }
        at = {eye.x + forward.x * depth, eye.y + forward.y * depth, eye.z + forward.z * depth};
    }
    const auto elapsed = std::chrono::steady_clock::now() - launched.started;
    const float frames = static_cast<float>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()) * 0.06F;
    const float age = std::fmod(frames, std::max(launched.period, 1.0F));
    set_effect_view_basis(out->view.yaw_radians, out->view.pitch_radians);
    motion::EffectChildRef root;
    root.effect_kind = launched.kind;
    root.effect_id = launched.id;
    root.resource_slot = launched.slot;
    root.dispatch_kind = dispatch;
    root.evidence = motion::EvidenceStatus::STRUCTURAL_CONFIRMED;
    root.scale = {1.0F, 1.0F, 1.0F};
    Matrix4 world;
    world.values = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, at.x, at.y, at.z, 1.0F};
    motion::RuntimeEffectInstance instance;
    std::vector<ViewState::EffectSprite> staged;
    (void)collect_effect_children(host, instance, root, world, age, &staged, 0U);
    if (staged.empty()) return;
    if (launched.host) out->effect_host = launched.host;
    out->effect_sprites.insert(out->effect_sprites.end(), staged.begin(), staged.end());
}

[[nodiscard]] Vec3 transform_dynamic_vertex(
    const Vec3& p, const Matrix4& m) noexcept {
    return {
        p.x * m.values[0] + p.y * m.values[4] + p.z * m.values[8] + m.values[12],
        p.x * m.values[1] + p.y * m.values[5] + p.z * m.values[9] + m.values[13],
        p.x * m.values[2] + p.y * m.values[6] + p.z * m.values[10] + m.values[14],
    };
}

[[nodiscard]] Vec3 transform_dynamic_normal(
    const Vec3& n, const Matrix4& m) noexcept {
    return {
        n.x * m.values[0] + n.y * m.values[4] + n.z * m.values[8],
        n.x * m.values[1] + n.y * m.values[5] + n.z * m.values[9],
        n.x * m.values[2] + n.y * m.values[6] + n.z * m.values[10],
    };
}

namespace mod_world = dmc::rengine::formats::mod::world_transform;

struct DynamicVertexInfluences final {
    std::array<std::uint32_t, 3> node{};
    std::array<float, 3> weight{};
    std::uint8_t count{};
};

[[nodiscard]] std::size_t dynamic_scene_vertex_count(
    const RenderScene& scene) noexcept {
    std::size_t total = 0U;
    for (const auto& primitive : scene.meshes) {
        total += primitive.mesh.vertices.size();
    }
    return total;
}

[[nodiscard]] bool flatten_dynamic_influences(
    const RenderScene& scene,
    std::size_t node_count,
    std::vector<DynamicVertexInfluences>* out) {
    if (out == nullptr) return false;
    out->clear();
    out->reserve(dynamic_scene_vertex_count(scene));
    for (std::size_t primitive = 0U; primitive < scene.meshes.size(); ++primitive) {
        const auto& source = scene.meshes[primitive].mesh;
        const SkinBinding* skin = nullptr;
        for (const auto& candidate : scene.skins) {
            if (candidate.mesh_primitive == primitive &&
                candidate.vertices.size() == source.vertices.size()) {
                skin = &candidate;
                break;
            }
        }
        for (std::size_t vertex = 0U; vertex < source.vertices.size(); ++vertex) {
            DynamicVertexInfluences influences;
            if (skin != nullptr) {
                for (const auto& joint : skin->vertices[vertex].influences) {
                    if (influences.count >= influences.node.size()) break;
                    if (joint.node_index >= node_count ||
                        !std::isfinite(joint.weight) || joint.weight <= 0.0F) {
                        continue;
                    }
                    influences.node[influences.count] = joint.node_index;
                    influences.weight[influences.count] = joint.weight;
                    ++influences.count;
                }
            }
            out->push_back(influences);
        }
    }
    return true;
}

[[nodiscard]] std::optional<Matrix4> lady_dynamic_component_node_world(
    const Session& session,
    std::uint8_t component,
    std::size_t local_node) noexcept {
    const motion::LadyComponentBinding* binding = nullptr;
    for (const auto& candidate : session.lady_component_bindings) {
        if (candidate.component == component) {
            binding = &candidate;
            break;
        }
    }
    if (binding == nullptr ||
        binding->part >= session.composite_parts.size() ||
        local_node >= session.composite_parts[binding->part].scene.nodes.size()) {
        return std::nullopt;
    }

    std::size_t node_begin = 0U;
    for (std::size_t part = 0U; part < binding->part; ++part) {
        const auto count = session.composite_parts[part].scene.nodes.size();
        if (count > std::numeric_limits<std::size_t>::max() - node_begin) {
            return std::nullopt;
        }
        node_begin += count;
    }
    if (node_begin + local_node >= session.scene.nodes.size()) {
        return std::nullopt;
    }
    return session.scene.nodes[node_begin + local_node].world;
}

[[nodiscard]] Vec3 dynamic_cross(const Vec3& a, const Vec3& b) noexcept {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

[[nodiscard]] float dynamic_length_sq(const Vec3& v) noexcept {
    return v.x * v.x + v.y * v.y + v.z * v.z;
}

[[nodiscard]] float dynamic_length(const Vec3& v) noexcept {
    return std::sqrt(std::max(dynamic_length_sq(v), 0.0F));
}

[[nodiscard]] Vec3 dynamic_normalize(
    Vec3 v, const Vec3& fallback) noexcept {
    float length_sq = dynamic_length_sq(v);
    if (!(length_sq > 1.0e-15F) || !std::isfinite(length_sq)) {
        v = fallback;
        length_sq = dynamic_length_sq(v);
    }
    if (!(length_sq > 1.0e-15F) || !std::isfinite(length_sq)) {
        return {1.0F, 0.0F, 0.0F};
    }
    const float inv = 1.0F / std::sqrt(length_sq);
    return {v.x * inv, v.y * inv, v.z * inv};
}

[[nodiscard]] std::array<mod_world::Matrix4f, 5> lady_slot30_worlds(
    const Vec3& anchor,
    const Vec3& endpoint) noexcept {
    const Vec3 delta{
        endpoint.x - anchor.x,
        endpoint.y - anchor.y,
        endpoint.z - anchor.z,
    };
    std::array<Vec3, 5> points{};
    for (std::size_t i = 0U; i < points.size(); ++i) {
        const float t = static_cast<float>(i) * 0.25F;
        points[i] = {
            anchor.x + delta.x * t,
            anchor.y + delta.y * t,
            anchor.z + delta.z * t,
        };
    }

    const Vec3 segment{
        points[1].x - points[0].x,
        points[1].y - points[0].y,
        points[1].z - points[0].z,
    };
    const float segment_length = dynamic_length(segment);
    const Vec3 direction = dynamic_normalize(segment, {1.0F, 0.0F, 0.0F});

    // 0x14032EEE0 with reference=(0,1,0,1): row0 follows the segment,
    // row2 = direction x reference, row1 = row2 x direction. The helper
    // perturbs the reference by +0.1 X/Y/Z if it is parallel.
    Vec3 reference{0.0F, 1.0F, 0.0F};
    Vec3 row2 = dynamic_cross(direction, reference);
    if (!(dynamic_length_sq(row2) > 1.0e-15F)) {
        reference.x += 0.1F;
        row2 = dynamic_cross(direction, reference);
    }
    if (!(dynamic_length_sq(row2) > 1.0e-15F)) {
        reference.y += 0.1F;
        row2 = dynamic_cross(direction, reference);
    }
    if (!(dynamic_length_sq(row2) > 1.0e-15F)) {
        reference.z += 0.1F;
        row2 = dynamic_cross(direction, reference);
    }
    row2 = dynamic_normalize(row2, {0.0F, 0.0F, 1.0F});
    const Vec3 row1 =
        dynamic_normalize(dynamic_cross(row2, direction), {0.0F, 1.0F, 0.0F});
    const float longitudinal_scale = segment_length / 70.0F;

    std::array<mod_world::Matrix4f, 5> current{};
    for (std::size_t i = 0U; i < current.size(); ++i) {
        current[i].values = {
            direction.x * longitudinal_scale,
            direction.y * longitudinal_scale,
            direction.z * longitudinal_scale,
            0.0F,
            row1.x, row1.y, row1.z, 0.0F,
            row2.x, row2.y, row2.z, 0.0F,
            points[i].x, points[i].y, points[i].z, 1.0F,
        };
    }
    return current;
}

[[nodiscard]] std::optional<std::vector<Vec3>> skin_lady_slot30(
    const Session& session,
    const Session::LadyDynamicVisual& visual) {
    if (visual.model_slot != 30U ||
        visual.source_scene.rig == nullptr ||
        visual.source_scene.rig->node_count() != 5U ||
        visual.source_mesh.vertices.empty()) {
        return std::nullopt;
    }

    const auto anchor_world =
        lady_dynamic_component_node_world(session, 0U, 2U);
    if (!anchor_world.has_value()) return std::nullopt;

    const Vec3 anchor{
        anchor_world->values[12],
        anchor_world->values[13],
        anchor_world->values[14],
    };
    const Vec3 endpoint{
        visual.world.values[12],
        visual.world.values[13],
        visual.world.values[14],
    };
    const auto current = lady_slot30_worlds(anchor, endpoint);
    const auto palette = mod_world::build_skin_palette(
        visual.source_scene.rig->domain,
        std::span<const mod_world::Matrix4f>{current.data(), current.size()});
    if (!palette.has_value() || palette->size() != current.size()) {
        return std::nullopt;
    }

    std::vector<DynamicVertexInfluences> influences;
    if (!flatten_dynamic_influences(
            visual.source_scene, current.size(), &influences) ||
        influences.size() != visual.source_mesh.vertices.size()) {
        return std::nullopt;
    }

    std::vector<Vec3> vertices;
    vertices.reserve(visual.source_mesh.vertices.size());
    for (std::size_t index = 0U;
         index < visual.source_mesh.vertices.size();
         ++index) {
        const auto& rest = visual.source_mesh.vertices[index];
        const auto& skin = influences[index];
        Vec3 moved = rest;
        float total = 0.0F;
        for (std::uint8_t k = 0U; k < skin.count; ++k) {
            total += skin.weight[k];
        }
        if (skin.count > 0U && total > 0.0F) {
            moved = {};
            for (std::uint8_t k = 0U; k < skin.count; ++k) {
                const auto& matrix = (*palette)[skin.node[k]].values;
                const Vec3 point{
                    rest.x * matrix[0] + rest.y * matrix[4] +
                        rest.z * matrix[8] + matrix[12],
                    rest.x * matrix[1] + rest.y * matrix[5] +
                        rest.z * matrix[9] + matrix[13],
                    rest.x * matrix[2] + rest.y * matrix[6] +
                        rest.z * matrix[10] + matrix[14],
                };
                const float weight = skin.weight[k] / total;
                moved.x += point.x * weight;
                moved.y += point.y * weight;
                moved.z += point.z * weight;
            }
        }
        if (!std::isfinite(moved.x) || !std::isfinite(moved.y) ||
            !std::isfinite(moved.z)) {
            return std::nullopt;
        }
        vertices.push_back(moved);
    }
    return vertices;
}

[[nodiscard]] bool build_lady_dynamic_presentation(
    const Session& session, PreparedView* out) {
    if (out == nullptr) return false;
    const bool any = std::any_of(
        session.lady_dynamic_visuals.begin(),
        session.lady_dynamic_visuals.end(),
        [](const Session::LadyDynamicVisual& v) { return v.active; });
    if (!any) return false;

    auto& mesh = out->presentation_mesh;
    mesh = session.render_mesh;
    out->presentation_textures = session.attached_textures;

    const std::size_t base_triangles = mesh.indices.size() / 3U;
    if (session.render_triangle_texture_slots.size() == base_triangles) {
        out->presentation_texture_slots =
            session.render_triangle_texture_slots;
    } else {
        out->presentation_texture_slots.assign(
            base_triangles, kNoTextureSlot);
    }

    const auto ensure_uv = [&mesh]() {
        if (mesh.uv0.empty()) mesh.uv0.assign(mesh.vertices.size(), {});
    };
    const auto ensure_color = [&mesh]() {
        if (mesh.color0.empty()) {
            mesh.color0.assign(mesh.vertices.size(), {128U, 128U, 128U, 128U});
        }
    };
    const auto ensure_blend = [&mesh]() {
        if (mesh.blend0.empty()) mesh.blend0.assign(mesh.vertices.size(), 0U);
    };
    const auto ensure_normal = [&mesh]() {
        if (mesh.normal0.empty()) mesh.normal0.assign(mesh.vertices.size(), {});
    };

    for (const auto& visual : session.lady_dynamic_visuals) {
        if (!visual.active || visual.source_mesh.vertices.empty() ||
            visual.source_mesh.indices.size() < 3U) {
            continue;
        }

        const std::size_t vertex_base = mesh.vertices.size();
        const std::size_t before = mesh.vertices.size();

        if (!mesh.uv0.empty() || visual.source_mesh.has_uv0()) ensure_uv();
        if (!mesh.color0.empty() || visual.source_mesh.has_color0()) ensure_color();
        if (!mesh.blend0.empty() || visual.source_mesh.has_blend0()) ensure_blend();
        if (!mesh.normal0.empty() || visual.source_mesh.has_normal0()) ensure_normal();

        mesh.vertices.reserve(mesh.vertices.size() + visual.source_mesh.vertices.size());
        const auto tether_vertices =
            visual.model_slot == 30U
                ? skin_lady_slot30(session, visual)
                : std::nullopt;
        if (tether_vertices.has_value()) {
            mesh.vertices.insert(
                mesh.vertices.end(),
                tether_vertices->begin(),
                tether_vertices->end());
        } else {
            for (const auto& v : visual.source_mesh.vertices) {
                mesh.vertices.push_back(
                    transform_dynamic_vertex(v, visual.world));
            }
        }

        if (!mesh.uv0.empty()) {
            if (visual.source_mesh.has_uv0()) {
                mesh.uv0.insert(mesh.uv0.end(),
                                visual.source_mesh.uv0.begin(),
                                visual.source_mesh.uv0.end());
            } else {
                mesh.uv0.resize(mesh.vertices.size());
            }
        }
        if (!mesh.color0.empty()) {
            if (visual.source_mesh.has_color0()) {
                mesh.color0.insert(mesh.color0.end(),
                                   visual.source_mesh.color0.begin(),
                                   visual.source_mesh.color0.end());
            } else {
                mesh.color0.resize(
                    mesh.vertices.size(), {128U, 128U, 128U, 128U});
            }
        }
        if (!mesh.sheen0.empty()) mesh.sheen0.resize(mesh.vertices.size(), {0.0F, 0.0F});
        if (!mesh.blend0.empty()) {
            if (visual.source_mesh.has_blend0()) {
                mesh.blend0.insert(mesh.blend0.end(),
                                   visual.source_mesh.blend0.begin(),
                                   visual.source_mesh.blend0.end());
            } else {
                mesh.blend0.resize(mesh.vertices.size(), 0U);
            }
        }
        if (!mesh.normal0.empty()) {
            if (visual.source_mesh.has_normal0()) {
                if (tether_vertices.has_value()) {
                    // The current renderer, like MOT preview, does not rebuild
                    // skinned normals. Preserve the source normals rather than
                    // incorrectly applying the Shl03 actor transform to a
                    // cable whose vertices use five independent bone worlds.
                    mesh.normal0.insert(
                        mesh.normal0.end(),
                        visual.source_mesh.normal0.begin(),
                        visual.source_mesh.normal0.end());
                } else {
                    for (const auto& n : visual.source_mesh.normal0) {
                        mesh.normal0.push_back(
                            transform_dynamic_normal(n, visual.world));
                    }
                }
            } else {
                mesh.normal0.resize(mesh.vertices.size());
            }
        }

        mesh.indices.reserve(mesh.indices.size() + visual.source_mesh.indices.size());
        for (const auto index : visual.source_mesh.indices) {
            if (index >= visual.source_mesh.vertices.size() ||
                vertex_base > std::numeric_limits<std::uint32_t>::max() - index) {
                return false;
            }
            mesh.indices.push_back(
                static_cast<std::uint32_t>(vertex_base + index));
        }

        const std::uint32_t texture_base =
            static_cast<std::uint32_t>(out->presentation_textures.size());
        out->presentation_textures.insert(
            out->presentation_textures.end(),
            visual.textures.begin(), visual.textures.end());

        const std::size_t dynamic_triangles =
            visual.source_mesh.indices.size() / 3U;
        if (visual.texture_slots.size() == dynamic_triangles) {
            for (const auto slot : visual.texture_slots) {
                if (slot == kNoTextureSlot) {
                    out->presentation_texture_slots.push_back(kNoTextureSlot);
                } else if (slot < visual.textures.size() &&
                           texture_base <=
                               std::numeric_limits<std::uint32_t>::max() - slot) {
                    out->presentation_texture_slots.push_back(
                        texture_base + slot);
                } else {
                    out->presentation_texture_slots.push_back(kNoTextureSlot);
                }
            }
        } else {
            out->presentation_texture_slots.insert(
                out->presentation_texture_slots.end(),
                dynamic_triangles, kNoTextureSlot);
        }

        if (mesh.vertices.size() <= before) return false;
    }

    out->dynamic_presentation =
        mesh.vertices.size() > session.render_mesh.vertices.size();
    return out->dynamic_presentation;
}

constexpr float kDollyMin = -2.0F;
constexpr std::uint32_t kRoomAnimateBit = 1U << 15U;
constexpr int kMaxRenderSide = 8192;
constexpr std::uint32_t kMeshLineShift = 16U;
constexpr std::uint32_t kCollisionLineShift = 22U;

// Room texture scrolls run on a wall clock (game frames, 60 per second) while
// the animate bit is set.
void set_room_animation(ViewState* view, const std::vector<stage_room::Room::UvScroll>& scrolls,
                        bool has_effects, std::uint32_t flags) {
    static thread_local std::vector<ViewState::RoomScroll> converted;
    converted.clear();
    if ((flags & kRoomAnimateBit) == 0U || (scrolls.empty() && !has_effects)) {
        view->room_scrolls = {};
        view->room_time = 0.0F;
        return;
    }
    for (const auto& scroll : scrolls) converted.push_back({scroll.texture, scroll.u_per_frame, scroll.v_per_frame});
    view->room_scrolls = converted;
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    // Wrapped, so the float keeps its precision over a long session.
    view->room_time = static_cast<float>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count() % 3600000LL) * 0.06F + 1.0F;
}

void prepare_view(const Session& session, int requested_width, int requested_height, float yaw,
                  float pitch, float zoom, std::uint32_t render_flags, const ViewControls& controls,
                  PreparedView* out) {
    // The stage companions of the session drawn: a stage scene its own, a
    // model the base room's (stage_slot.h).
    set_active_slot(slot_for(&session));
    const auto flags = static_cast<RenderFlags>(render_flags);
    auto& view = out->view;
    view.yaw_radians = yaw;
    view.pitch_radians = std::clamp(pitch, -1.55f, 1.55f);
    view.zoom = std::clamp(zoom, 0.15f, 8.0f);
    view.wireframe = has_render_flag(flags, RenderFlag::Wireframe);
    view.uv_layout = has_render_flag(flags, RenderFlag::UvLayout);
    view.framing_vertices = motion::motion_rest_vertices(&session);
    view.fallback_texture = &neutral_texture();
    view.smooth_textures = has_render_flag(flags, RenderFlag::SmoothTextures);
    view.unlit = has_render_flag(flags, RenderFlag::Unlit);
    view.fast_preview = has_render_flag(flags, RenderFlag::Preview);
    view.background = static_cast<std::uint8_t>((flags >> kRenderBackgroundShift) & 3U);
    view.pan_x = std::isfinite(controls.pan_x) ? std::clamp(controls.pan_x, -20.0F, 20.0F) : 0.0F;
    view.pan_y = std::isfinite(controls.pan_y) ? std::clamp(controls.pan_y, -20.0F, 20.0F) : 0.0F;
    view.dolly = std::isfinite(controls.dolly)
        ? std::clamp(controls.dolly, kDollyMin, session_dolly_limit(&session)) : 0.0F;
    // A cutscene's camera drives the view until the user takes it.
    // A worn one is never turned by it.
    if (const auto director = controls.warp == nullptr ? demo::director_view(session) : std::nullopt) {
        view.yaw_radians = director->yaw;
        view.pitch_radians = std::clamp(director->pitch, -1.55f, 1.55f);
        view.zoom = std::clamp(director->zoom, 0.15f, 8.0f);
        view.fly = true;
        view.fly_eye = director->eye;
        view.pan_x = view.pan_y = 0.0F;
        view.dolly = 0.0F;
    } else if (controls.fly && std::isfinite(controls.eye.x) && std::isfinite(controls.eye.y) &&
        std::isfinite(controls.eye.z)) {
        // Pan and dolly move the eye itself (a cutscene's camera taken by a
        // gesture keeps them; the fly mode starts them at zero).
        view.fly = true;
        view.fly_eye = controls.eye;
        view.fly_focus = demo::free_camera_focus(session);
    } else if (controls.has_pivot) {
        view.has_orbit_pivot = true;
        view.orbit_pivot = controls.pivot;
    }
    view.tile = controls.tile;
    view.post = controls.post;
    view.roll_radians = std::isfinite(controls.roll) ? controls.roll : 0.0F;
    view.present = controls.present;
    view.warp = controls.warp;
    view.eyes_share = controls.warp != nullptr;
    if (const auto fade = demo::fade_at(session); fade.amount > 0.0F) {
        view.fade = {static_cast<float>(fade.r), static_cast<float>(fade.g), static_cast<float>(fade.b),
                     std::min(fade.amount, 1.0F)};
    }
    if (std::isfinite(controls.lens_zoom) && controls.lens_zoom > 0.0F) view.zoom = controls.lens_zoom;
    if (std::isfinite(controls.zoom_scale) && controls.zoom_scale > 0.0F && controls.zoom_scale != 1.0F) {
        view.zoom = std::clamp(view.zoom * controls.zoom_scale, 0.05F, 64.0F);
    }

    // Up to 8K (7680 x 4320); the viewer asks for the size its Resolution
    // setting chose.
    out->width = std::clamp(requested_width, 64, kMaxRenderSide);
    out->height = std::clamp(requested_height, 64, kMaxRenderSide);
    // Line widths travel in the render flags: mesh lines in bits 16-21,
    // collision lines in bits 22-27 (image pixels, 0 = 1).
    {
        // Room wire opacity: bits 28-31 hold tenths + 1 (0 = not set).
        const auto coded = (flags >> 28U) & 15U;
        if (coded != 0U) view.room_wire_opacity = static_cast<float>(std::min(coded - 1U, 10U)) / 10.0F;
    }
    view.mesh_line_px = std::max(1, static_cast<int>((flags >> kMeshLineShift) & 63U));
    view.collision_line_px = std::max(1, static_cast<int>((flags >> kCollisionLineShift) & 63U));
    out->hierarchy = !view.uv_layout && has_render_flag(flags, RenderFlag::Hierarchy) &&
            session.hierarchy_overlay.available()
        ? &session.hierarchy_overlay
        : nullptr;
    out->texture_slots = session.render_triangle_texture_slots.empty() ? nullptr : &session.render_triangle_texture_slots;
    out->textures = session.attached_textures.empty() ? nullptr : &session.attached_textures;
    if (build_lady_dynamic_presentation(session, out)) {
        out->texture_slots = out->presentation_texture_slots.empty()
            ? nullptr : &out->presentation_texture_slots;
        out->textures = out->presentation_textures.empty()
            ? nullptr : &out->presentation_textures;
    }
    (void)build_effect_presentation(session, out);
    view.effect_sprites = out->effect_sprites;

    const auto& rest = view.framing_vertices.empty() ? std::span<const Vec3>{session.render_mesh.vertices}
                                                     : view.framing_vertices;
    // Camera follow: frame the model where its motion has taken it (x/z of
    // the vertex centre against the rest pose; height stays put).
    if (controls.follow && !view.fly && !view.framing_vertices.empty() && !session.render_mesh.vertices.empty()) {
        double rx = 0.0, rz = 0.0, cx = 0.0, cz = 0.0;
        for (const auto& v : view.framing_vertices) {
            rx += v.x;
            rz += v.z;
        }
        for (const auto& v : session.render_mesh.vertices) {
            cx += v.x;
            cz += v.z;
        }
        const auto rn = static_cast<double>(view.framing_vertices.size());
        const auto cn = static_cast<double>(session.render_mesh.vertices.size());
        view.frame_shift = {static_cast<float>(cx / cn - rx / rn), 0.0F, static_cast<float>(cz / cn - rz / rn)};
    }

    // SHW footprint on a floor under the feet (lowest rest vertex).
    // A collision view (.hits) stands on nothing: no floor under it.
    const bool collision_view = (session.hits != nullptr || session.plan_scene()) && session.shadow_bindings.empty();
    if (!view.uv_layout && session.stage == nullptr && !collision_view &&
        has_render_flag(flags, RenderFlag::Shadows)) {
        float floor_y = std::numeric_limits<float>::infinity();
        for (const auto& v : rest) floor_y = std::min(floor_y, v.y);
        if (std::isfinite(floor_y)) {
            // Shadows come only from shadow files (SHW hulls); without them
            // the model just stands on the floor.
            if (!session.shadow_bindings.empty()) {
                out->floor_shadow = shadow::floor_shadow_triangles(session, shadow::kViewerLightDirection, floor_y);
            }
            view.floor = true;
            view.floor_y = floor_y;
            view.floor_shadow = out->floor_shadow;
        }
    }
    // Room (stage_room.h): the chosen stage around the model, its floor spot
    // (or the point placed by a double tap) under the model's feet, turned
    // about that spot by the twist gesture; a stage itself has no room.
    if (!view.uv_layout && has_render_flag(flags, RenderFlag::Room) &&
        !stage_room::is_stage_session(session) && !session.plan_scene()) {
        out->room = stage_room::shown(stage_room::current());
    }
    if (out->room && !rest.empty()) {
        // A cutscene stands in stage coordinates: the room is not moved
        // under it (the game's own stage of a cutscene that does not carry
        // it, e.g. the shop for m01_c00, is the room the user picked).
        const auto placement = demo::is_demo(&session) ? stage_room::Placement{}
                                                       : stage_room::placement_for(rest, controls.room_yaw);
        view.room_mesh = &out->room->mesh;
        view.room_revision = out->room->revision;
        view.room_texture_slots = &out->room->triangle_texture_slots;
        view.room_textures = &out->room->textures;
        view.room_translucent_triangles = &out->room->translucent_triangles;
        const auto effects = stage_effects(*out->room);
        set_room_animation(&view, out->room->uv_scrolls, !effects.empty() && stage_room::effect_host() != nullptr, flags);
        append_room_effects(effects, stage_room::effect_host(), placement, view.room_time, out);
        view.effect_sprites = out->effect_sprites;
        view.room_pivot = placement.pivot;
        view.room_yaw = placement.yaw;
        view.room_offset = placement.offset;
        // The drawn room is the collision world of this session's runtime.
        if (!view.uv_layout && !out->room->collision_sources.empty()) {
            stage_room::set_active_collision(&session, out->room, placement);
        } else {
            stage_room::clear_active_collision(&session);
        }
    } else if (!view.uv_layout) {
        stage_room::clear_active_collision(&session);
    }
    // A stage opened as its scene: its merged mesh is drawn by the room pass
    // (near-plane clipped), turned about the floor spot by the twist gesture.
    if (!view.uv_layout && session.stage != nullptr) {
        const auto& stage = stage_room::shown(*session.stage);
        // A cutscene's models stand in the stage's own coordinates: its
        // stage never turns away from them.
        const float stage_yaw = demo::is_demo(&session) || !std::isfinite(controls.room_yaw) ? 0.0F : controls.room_yaw;
        view.room_mesh = &stage.mesh;
        view.room_revision = stage.revision;
        view.room_texture_slots = &stage.triangle_texture_slots;
        view.room_textures = &stage.textures;
        view.room_translucent_triangles = &stage.translucent_triangles;
        const auto effects = stage_effects(stage);
        set_room_animation(&view, stage.uv_scrolls, !effects.empty() && stage_room::effect_host() != nullptr, flags);
        append_room_effects(effects, stage_room::effect_host(), stage_room::Placement{view.room_pivot, stage_yaw, {}},
                            view.room_time, out);
        view.effect_sprites = out->effect_sprites;
        view.room_pivot = stage.spots.empty() ? Vec3{} : stage.spots.front();
        view.room_yaw = stage_yaw;
        view.room_offset = {};
        view.room_wire_main = true;
        // The joint hierarchy follows the twist like the meshes.
        if (out->hierarchy != nullptr && &session.hierarchy_overlay == out->hierarchy) {
            out->stage_hierarchy = session.hierarchy_overlay;
            const stage_room::Placement turn{view.room_pivot, view.room_yaw, {}};
            for (auto& point : out->stage_hierarchy.points) point = stage_room::room_to_model(turn, point);
            out->hierarchy = &out->stage_hierarchy;
        }
    }
    if (!view.uv_layout) {
        append_demo_effects(session, out);
        append_launched_effect(session, rest, out);
        view.effect_sprites = out->effect_sprites;
    }
    // Depth fog: a cutscene's GFG clip, else the configuration's fog of the
    // stage or room drawn.
    if (!view.uv_layout && !view.wireframe) {
        if (demo::is_demo(&session)) {
            if (const auto fog = demo::fog(session)) view.fog = *fog;
        } else if (session.stage != nullptr) {
            if (const auto fog = stage_markers::stage_fog(session.stage->name)) view.fog = *fog;
        } else if (out->room != nullptr) {
            if (const auto fog = stage_markers::stage_fog(out->room->name)) view.fog = *fog;
        }
        if (session.stage != nullptr) {
            view.stage_lights = stage_markers::stage_lights(session.stage->name);
        } else if (out->room != nullptr) {
            view.stage_lights = stage_markers::stage_lights(out->room->name);
        }
        // The model's own part asks at its node, where the pose has it.
        const auto& own = session.composite_parts.empty() ? session.scene : session.composite_parts.front().scene;
        if (const auto& joints = session.hierarchy_overlay; view.stage_lights != nullptr && own.default_attachment_selector && joints.available() &&
            *own.default_attachment_selector < std::min(own.nodes.size(), joints.points.size())) {
            view.light_query = joints.points[*own.default_attachment_selector];
        }
        // As the game does it, the stage's light is in its vertex colours.
        const stage_room::Room* lit = session.stage != nullptr ? &stage_room::shown(*session.stage) : out->room.get();
        if (game_lights_enabled() && !view.unlit && lit != nullptr && view.room_mesh == &lit->mesh) {
            out->lit_colours = stage_room::lit_colours(*lit, view.stage_lights);
            if (out->lit_colours != nullptr) {
                view.room_colours = &out->lit_colours->rgba;
                view.room_colours_id = out->lit_colours->id;
            }
        }
    }
    // Attack collision shapes on the current pose (debug meshes at000-at003).
    if (!view.uv_layout && session.collision != nullptr && has_render_flag(flags, RenderFlag::Collision)) {
        out->collision_lines = collision::posed_collision_lines(session);
        view.overlay_lines = out->collision_lines;
        view.overlay_lines_faint = session.collision->attack < 0;
    }
    if (!view.uv_layout && out->room != nullptr &&
        has_render_flag(flags, RenderFlag::RoomCollision) &&
        !out->room->collision_lines.empty()) {
        out->room_collision_lines = out->room->collision_lines;
        view.room_collision_lines = out->room_collision_lines;
        view.room_collision_kinds = out->room->collision_line_kinds;
    }
    // A HITS file opened on its own: the record edges outline its surfaces.
    if (!view.uv_layout && session.hits != nullptr && session.renderable &&
        out->room_collision_lines.empty()) {
        out->room_collision_lines = environment_collision::debug_lines(*session.hits);
        const auto kinds = environment_collision::kinds(*session.hits);
        out->room_collision_kinds = environment_collision::debug_line_kinds(*session.hits, kinds);
        for (auto& line : out->room_collision_kinds) {
            line = line < kinds.size() ? collision_color_class(kinds[line].flags) : 0U;
        }
        view.room_collision_lines = out->room_collision_lines;
        view.room_collision_kinds = out->room_collision_kinds;
    }
    // A stage opened as its scene shows its own HITS in place.
    if (!view.uv_layout && session.stage != nullptr &&
        has_render_flag(flags, RenderFlag::RoomCollision) &&
        !session.stage->collision_lines.empty()) {
        out->room_collision_lines = session.stage->collision_lines;
        view.room_collision_lines = out->room_collision_lines;
        view.room_collision_kinds = session.stage->collision_line_kinds;
    }
    // The stage configuration's spawn points, zones and paths over the room
    // or the stage scene (stage_markers.h).
    // Only over a stage opened as its own scene: the base room around a
    // model takes its configuration's light, fog and effects, not its
    // markers. Another stage's configuration is not drawn over this one.
    if (!view.uv_layout && stage_markers::visible() && session.stage != nullptr &&
        stage_markers::current_matches(session.stage->name)) {
        out->stage_config = stage_markers::current();
        if (out->stage_config != nullptr) {
            out->marker_overlay = stage_markers::build_overlay(*out->stage_config, stage_markers::selected());
        }
    }
    // The lights where they stand (light_scene.h); the chosen one is what the
    // view turns about, unless the user put the pivot elsewhere.
    if (!view.uv_layout) {
        const auto table = light_scene::lights(&session);
        const auto shown = light_scene::view(&session);
        if (table != nullptr && shown != light_scene::View::hidden) {
            const int selected = session.lights->selected;
            auto lamps = light_scene::overlay(*table, shown, selected, session.lights->file != nullptr,
                                              session.lights->around ? &*session.lights->around : nullptr);
            out->marker_overlay.lines.insert(out->marker_overlay.lines.end(), lamps.lines.begin(), lamps.lines.end());
            out->marker_overlay.labels.insert(out->marker_overlay.labels.end(), std::make_move_iterator(lamps.labels.begin()),
                                              std::make_move_iterator(lamps.labels.end()));
            out->lights = table;
            if (!view.fly && !view.has_orbit_pivot && selected >= 0 && static_cast<std::size_t>(selected) < table->records.size()) {
                const stage_room::Placement turn{view.room_pivot, view.room_yaw, view.room_offset};
                view.has_orbit_pivot = true;
                view.orbit_pivot = stage_room::room_to_model(turn, light_scene::drawn_at(*table, table->records[static_cast<std::size_t>(selected)]));
            }
        }
        if (const auto& state = *session.places; state.config != nullptr) {
            const bool lit = table != nullptr && shown != light_scene::View::hidden;
            // Beside places a lamp's name gives way, unless lamps are gone through.
            if (state.view != place_scene::kHidden && session.lights->selected < 0)
                for (auto& label : out->marker_overlay.labels) label.moves = false;
            auto places = place_scene::overlay(state, !lit);
            auto& all = out->marker_overlay;
            all.lines.insert(all.lines.end(), places.lines.begin(), places.lines.end());
            // The places' names before the lamps': where two meet, the first stays.
            all.labels.insert(all.labels.begin(), std::make_move_iterator(places.labels.begin()), std::make_move_iterator(places.labels.end()));
            if (state.about && state.selected >= 0 && !view.fly && !view.has_orbit_pivot) {
                view.has_orbit_pivot = true;
                view.orbit_pivot = place_scene::centre(state.config->markers[static_cast<std::size_t>(state.selected)]);
            }
        }
        view.marker_lines = out->marker_overlay.lines;
        view.marker_labels = out->marker_overlay.labels;
    }
}

}  // namespace

float session_camera_distance(const Session* session) noexcept {
    if (session == nullptr) return 0.0F;
    const auto rest = motion::motion_rest_vertices(session);
    return framing_camera_distance(rest.empty() ? std::span<const Vec3>{session->render_mesh.vertices} : rest);
}

bool room_animated(const Session* session) noexcept {
    try {
        if (session == nullptr) return false;
        if (session->launched_effect) return true;
        const bool has_host = stage_room::effect_host(slot_for(session)) != nullptr;
        const auto moves = [has_host](const stage_room::Room& room) {
            return !room.uv_scrolls.empty() || (has_host && !stage_effects(room).empty());
        };
        if (session->stage != nullptr) return moves(stage_room::shown(*session->stage));
        const auto room = stage_room::shown(stage_room::current());
        return room != nullptr && moves(*room);
    } catch (...) {
        return false;
    }
}

std::vector<EffectChoice> effect_choices(const Session* session) {
    std::vector<EffectChoice> out;
    if (session == nullptr) return out;
    const auto add = [&out](const Session& host, EffectChoice::Source source) {
        for (const char kind : {'V', 'G', 'E', 'P'}) {
            for (const auto& bank : host.effect_banks) {
                for (const auto& record : bank.bank.records) {
                    if (record.kind != kind || record.bytes.empty()) continue;
                    EffectChoice choice;
                    choice.kind = kind;
                    choice.id = record.id;
                    choice.slot = bank.resource_slot;
                    choice.source = source;
                    choice.bank = bank.archive.empty() ? host.archive_name : bank.archive;
                    choice.frames = effect_extent(host, kind, record.id, bank.resource_slot, 0);
                    if (kind == 'V') {
                        if (const auto composite = effect_bank::composite_record(record)) {
                            choice.parts = static_cast<int>(composite->entries.size());
                        }
                    }
                    out.push_back(choice);
                }
            }
        }
    };
    add(*session, EffectChoice::Source::own);
    if (const auto stage = stage_room::effect_host(slot_for(session)); stage && stage.get() != session) {
        add(*stage, EffectChoice::Source::stage);
    }
    if (const auto cutscene = demo::effect_host(*session)) add(*cutscene, EffectChoice::Source::cutscene);
    // The game's common bank last (static_effect.pac), unless the file is that bank.
    if (const auto common = stage_room::common_effect_host(); common && common.get() != session) {
        add(*common, EffectChoice::Source::common);
    }
    return out;
}

bool launch_effect(Session* session, const EffectChoice& choice) {
    if (session == nullptr) return false;
    std::shared_ptr<const Session> host;
    if (choice.source == EffectChoice::Source::stage) host = stage_room::effect_host(slot_for(session));
    if (choice.source == EffectChoice::Source::cutscene) host = demo::effect_host(*session);
    if (choice.source == EffectChoice::Source::common) host = stage_room::common_effect_host();
    if (choice.source != EffectChoice::Source::own && !host) return false;
    const Session& bank_host = host ? *host : *session;
    if (find_effect_record(bank_host, choice.kind, choice.id, choice.slot) == nullptr) return false;
    Session::LaunchedEffect launched;
    launched.kind = choice.kind;
    launched.id = choice.id;
    launched.slot = choice.slot;
    launched.host = std::move(host);
    launched.started = std::chrono::steady_clock::now();
    // One play and a short pause before it starts again.
    launched.period = std::clamp(effect_extent(bank_host, choice.kind, choice.id, choice.slot, 0) + 30.0F, 30.0F, 1200.0F);
    session->launched_effect = std::move(launched);
    return true;
}

void stop_launched_effect(Session* session) noexcept {
    if (session != nullptr) session->launched_effect.reset();
}

float session_dolly_limit(const Session* session) noexcept {
    // A stage or a cutscene set is walked through; a model is not passed.
    return session != nullptr && (session->stage != nullptr || demo::is_demo(session)) ? 4.0F : 0.9F;
}

RgbaImage render_session(const Session* session, int requested_width,
    int requested_height, float yaw, float pitch, float zoom, std::uint32_t render_flags) {
    return render_session(session, requested_width, requested_height, yaw, pitch, zoom, render_flags,
                          ViewControls{});
}

std::pair<int, int> uv_map_export_size(const Session* session) noexcept {
    if (session == nullptr || !session->uv_gallery || !session->uv_map_index ||
        *session->uv_map_index >= session->uv_gallery->maps.size()) {
        return {0, 0};
    }
    return uv_map_export_size(session->uv_gallery->maps[*session->uv_map_index]);
}

RgbaImage render_uv_map_export(const Session* session) {
    const auto [width, height] = uv_map_export_size(session);
    if (width <= 0 || height <= 0) return {};
    const auto& map = session->uv_gallery->maps[*session->uv_map_index];
    return render_uv_map_export(session->uv_gallery->coordinates, map.indices, width, height,
                                map.texture_width, map.texture_height);
}

RgbaImage render_session(const Session* session, int requested_width, int requested_height, float yaw,
                         float pitch, float zoom, std::uint32_t render_flags, const ViewControls& controls) {
    return render_session(session, requested_width, requested_height, yaw, pitch, zoom, render_flags, controls,
                          nullptr);
}

RgbaImage render_session(const Session* session, int requested_width, int requested_height, float yaw,
                         float pitch, float zoom, std::uint32_t render_flags, const ViewControls& controls,
                         std::vector<float>* depth) {
    if (depth != nullptr) depth->clear();
    if (session == nullptr) return {};
    if (session->uv_gallery && session->uv_map_index &&
        *session->uv_map_index < session->uv_gallery->maps.size()) {
        const auto& map = session->uv_gallery->maps[*session->uv_map_index];
        return render_uv_map(session->uv_gallery->coordinates, map.indices,
            std::clamp(requested_width, 64, kMaxRenderSide),
            std::clamp(requested_height, 64, kMaxRenderSide), zoom,
            map.texture_width, map.texture_height);
    }
    // A movie (or a cutscene's movie part) is the picture while it plays.
    if (auto picture = demo::movie_picture(*session, std::clamp(requested_width, 64, kMaxRenderSide),
                                           std::clamp(requested_height, 64, kMaxRenderSide))) {
        return std::move(*picture);
    }
    if (!session->renderable) return {};
    PreparedView prepared;
    {
        const frame_profile::Scope timed{frame_profile::Stage::Prepare};
        prepare_view(*session, requested_width, requested_height, yaw, pitch, zoom, render_flags, controls, &prepared);
    }
    prepared.view.depth_out = depth;
    if (prepared.dynamic_presentation) prepared.view.eyes_share = false;  // made for this frame alone
    const Mesh& presented =
        prepared.dynamic_presentation
            ? prepared.presentation_mesh
            : session->render_mesh;
    // A cutscene's Fade clips are in prepared.view.fade.
    return render_view(presented, prepared.width, prepared.height, prepared.view,
                       prepared.hierarchy, prepared.texture_slots, prepared.textures);
}

std::optional<Vec3> session_camera_eye(const Session* session, int requested_width, int requested_height,
                                       float yaw, float pitch, float zoom, std::uint32_t render_flags,
                                       const ViewControls& controls) {
    if (session == nullptr || !session->renderable || session->uv_gallery) return std::nullopt;
    PreparedView prepared;
    prepare_view(*session, requested_width, requested_height, yaw, pitch, zoom, render_flags, controls, &prepared);
    const Mesh& presented = prepared.dynamic_presentation ? prepared.presentation_mesh : session->render_mesh;
    if (presented.vertices.empty()) return std::nullopt;
    return view_camera_eye(presented, prepared.width, prepared.height, prepared.view);
}

SessionPick pick_session(const Session* session, int requested_width, int requested_height, float yaw,
                         float pitch, float zoom, std::uint32_t render_flags, const ViewControls& controls,
                         float x, float y) {
    SessionPick out;
    if (session == nullptr || !session->renderable || session->uv_gallery) return out;
    PreparedView prepared;
    prepare_view(*session, requested_width, requested_height, yaw, pitch, zoom, render_flags, controls, &prepared);
    if (prepared.view.uv_layout) return out;
    const auto* bones = session->hierarchy_overlay.available() ? &session->hierarchy_overlay : nullptr;
    const auto pick = pick_view(session->render_mesh, prepared.width, prepared.height, prepared.view, x, y, bones);
    out.model = pick.model;
    out.room = pick.room;
    out.room_floor = pick.room_floor;
    out.room_point = pick.room_point;
    out.joint = pick.joint;
    // A held stage configuration marker: the nearest drawn anchor within a
    // finger's reach.
    const auto& own_places = *session->places;
    if (const auto placed = own_places.config != nullptr ? own_places.config : prepared.stage_config; placed != nullptr) {
        const auto& config = *placed;
        std::vector<Vec3> anchors;
        std::vector<std::size_t> owners;
        for (std::size_t m = 0; m < config.markers.size(); ++m) {
            if (own_places.config != nullptr && !place_scene::shows(own_places, config.markers[m])) continue;
            for (const auto& anchor : stage_markers::pick_anchors(config, config.markers[m])) {
                anchors.push_back(anchor);
                owners.push_back(m);
            }
        }
        const auto projected =
            project_room_points(session->render_mesh, prepared.width, prepared.height, prepared.view, anchors);
        const float reach = std::max(24.0F, 0.06F * static_cast<float>(std::min(prepared.width, prepared.height)));
        out.marker = stage_markers::nearest_marker(projected, owners, x, y, reach);
        if (out.marker >= 0) {
            out.marker_title = config.markers[static_cast<std::size_t>(out.marker)].title;
            if (own_places.config != nullptr) {
                place_scene::hold(*session, out.marker);
                out.marker += place_scene::kFirstMarker;
            }
        }
    }
    if (out.marker < 0 && prepared.lights != nullptr) {
        std::vector<Vec3> lamps;
        std::vector<std::size_t> owners;
        for (const auto& light : prepared.lights->records) {
            if (!light.active || !light_scene::shows(light_scene::view(session), light)) continue;
            lamps.push_back(light_scene::drawn_at(*prepared.lights, light));
            owners.push_back(light.index);
        }
        const auto projected = project_room_points(session->render_mesh, prepared.width, prepared.height, prepared.view, lamps);
        const float finger = std::max(24.0F, 0.06F * static_cast<float>(std::min(prepared.width, prepared.height)));
        if (const int lamp = stage_markers::nearest_marker(projected, owners, x, y, finger); lamp >= 0) {
            out.marker = light_scene::kFirstMarker + lamp;
            out.marker_title = "Light " + std::to_string(lamp);
            light_scene::hold(*session);
        }
    }
    if (pick.joint >= 0 && static_cast<std::size_t>(pick.joint) < session->scene.nodes.size()) {
        // Composite scenes list their parts' nodes one part after another.
        std::string part;
        std::size_t local = static_cast<std::size_t>(pick.joint);
        std::size_t begin = 0U;
        for (const auto& p : session->composite_parts) {
            const auto count = p.scene.nodes.size();
            if (local >= begin && local < begin + count) {
                part = p.name;
                local -= begin;
                break;
            }
            begin += count;
        }
        const auto& name = session->scene.nodes[static_cast<std::size_t>(pick.joint)].name;
        out.joint_name = "joint " + std::to_string(local) + (name.empty() ? "" : " · " + name) +
                         (part.empty() ? "" : " (" + part + ")");
    }
    return out;
}
std::size_t session_sound_count(const Session* session) {
    if (session == nullptr || session->sound_bytes == nullptr) return 0U;
    if (sound::looks_like_ogg(*session->sound_bytes)) return 1U;
    return sound::read_vag(*session->sound_bytes).size();
}

std::string session_sound_title(const Session* session, std::size_t index) {
    if (session == nullptr || session->sound_bytes == nullptr) return {};
    if (sound::looks_like_ogg(*session->sound_bytes)) {
        return index == 0U ? session->source_name.empty() ? std::string{"Ogg Vorbis"} : session->source_name
                           : std::string{};
    }
    const auto chunks = sound::read_vag(*session->sound_bytes);
    if (index >= chunks.size()) return {};
    const auto& c = chunks[index];
    return "Sound " + std::to_string(index) + (c.name.empty() ? "" : " - " + c.name) + " (" +
           std::to_string(c.sample_rate) + " Hz)";
}

std::uint32_t session_sound_rate(const Session* session, std::size_t index) {
    if (session == nullptr || session->sound_bytes == nullptr) return 0U;
    if (sound::looks_like_ogg(*session->sound_bytes)) {
        const auto pcm = index == 0U ? sound::decode_ogg(*session->sound_bytes) : std::nullopt;
        return pcm ? pcm->sample_rate : 0U;
    }
    const auto chunks = sound::read_vag(*session->sound_bytes);
    return index < chunks.size() ? chunks[index].sample_rate : 0U;
}

std::vector<std::int16_t> session_sound_samples(const Session* session, std::size_t index) {
    if (session == nullptr || session->sound_bytes == nullptr) return {};
    if (sound::looks_like_ogg(*session->sound_bytes)) {
        const auto pcm = index == 0U ? sound::decode_ogg(*session->sound_bytes) : std::nullopt;
        return pcm ? sound::mono(*pcm) : std::vector<std::int16_t>{};
    }
    const auto chunks = sound::read_vag(*session->sound_bytes);
    if (index >= chunks.size()) return {};
    return sound::decode_vag(*session->sound_bytes, chunks[index]);
}

std::unique_ptr<Session> open_stage_marker_file(int marker) {
    const bool own = marker >= place_scene::kFirstMarker;
    const auto config = own ? place_scene::held() : stage_markers::current();
    if (own) marker -= place_scene::kFirstMarker;
    if (config == nullptr || marker < 0 || static_cast<std::size_t>(marker) >= config->markers.size()) return nullptr;
    const auto member = config->markers[static_cast<std::size_t>(marker)].member;
    if (member >= config->members.size()) return nullptr;
    const auto& file = config->members[member];
    return open_session(file.name, file.bytes->data(), file.bytes->size());
}

std::string stage_config_summary() {
    const auto config = stage_markers::current();
    if (config == nullptr) return {};
    std::vector<std::pair<stage_config::Kind, std::size_t>> counts;
    for (const auto& marker : config->markers) {
        auto it = std::find_if(counts.begin(), counts.end(), [&](const auto& c) { return c.first == marker.source; });
        if (it == counts.end()) counts.emplace_back(marker.source, 1U);
        else ++it->second;
    }
    std::string text = config->name + ": " + std::to_string(config->members.size()) + " file(s)";
    for (const auto& [kind, count] : counts) {
        text += ", " + std::to_string(count) + " " + stage_markers::kind_meaning(kind);
    }
    return text;
}

}  // namespace dmcresource
