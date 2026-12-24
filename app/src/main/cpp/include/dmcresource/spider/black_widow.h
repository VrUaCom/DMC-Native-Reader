#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "dmcresource/mesh.h"
#include "dmcresource/resource_capabilities.h"

namespace dmcresource::spider::black_widow {

// Black Widow owns platform-neutral application/UI decisions. Android/Java
// consumes this typed state but must not reconstruct it from diagnostics,
// filenames, retained URIs, or raw ResourceCapabilities combinations.
enum class StateFlag : std::uint64_t {
    CanRender                  = 1ULL << 0U,
    CanWireframe               = 1ULL << 1U,
    CanInspect                 = 1ULL << 2U,
    CanShowHierarchy           = 1ULL << 3U,
    HasSkinning                = 1ULL << 4U,
    HasSkinWeights             = 1ULL << 5U,
    HasTextureBindings         = 1ULL << 6U,
    CanPreviewImage            = 1ULL << 7U,
    HasChildResources          = 1ULL << 8U,
    IsText                     = 1ULL << 9U,
    IsContainer                = 1ULL << 10U,
    HasCollision               = 1ULL << 11U,
    HasAdjacency               = 1ULL << 12U,
    HasTransformSelectors      = 1ULL << 13U,
    CanShowUv                  = 1ULL << 14U,
    ChildBrowserMode           = 1ULL << 15U,
    TextureCompanionAttachable = 1ULL << 16U,
    TextureCompanionAttached   = 1ULL << 17U,
    UvMapView                  = 1ULL << 18U,
    CanInspectUv               = 1ULL << 19U,
    CanInspectMeshes           = 1ULL << 20U,
    CanInspectHierarchy        = 1ULL << 21U,
    CanExportPng               = 1ULL << 22U,
    CanAddModelPart            = 1ULL << 23U,
    CanStageCompanion          = 1ULL << 24U,
    CanReencodeTextures        = 1ULL << 25U,
    CanSaveSource              = 1ULL << 26U,
    ReencodeRebuildsContainer  = 1ULL << 27U,
    // Stage configuration over a stage scene or the room around a model.
    CanLoadStageConfig         = 1ULL << 28U,
    StageConfigLoaded          = 1ULL << 29U,
    StageMarkersShown          = 1ULL << 30U,
    // A sound the shell can play (PCM from the core).
    CanPlaySound               = 1ULL << 31U,
    // View tools of the opened session.
    CanShowShadows             = 1ULL << 32U,  // SHW hulls bound to the model
    CanShowHitboxes            = 1ULL << 33U,  // attack collision shapes on its bones
    CanShowStageCollision      = 1ULL << 34U,  // a stage scene with HITS
    CanFly                     = 1ULL << 35U,  // a stage, a room or a collision view
    CanBreakRoom               = 1ULL << 36U,  // the stage / room has a broken state
    RoomBroken                 = 1ULL << 37U,  // ... and it is shown broken
    CanShowLights              = 1ULL << 39U,  // light_scene.h: a light file or a stage with one
    CanGameCamera              = 1ULL << 38U,  // an opened stage whose config has a CAM camera at a spawn point
};

using StateBits = std::uint64_t;

[[nodiscard]] constexpr StateBits state_flag(StateFlag value) noexcept {
    return static_cast<StateBits>(value);
}

[[nodiscard]] constexpr bool has_state(StateBits state,
                                       StateFlag value) noexcept {
    return (state & state_flag(value)) != 0U;
}

struct ModelSessionView final {
    ResourceCapabilities capabilities{};
    bool renderable{};
    const Mesh* render_mesh{};
    std::span<const std::uint32_t> triangle_texture_slots{};
    bool hierarchy_available{};
    bool image_preview_available{};
    std::size_t child_resource_count{};
    bool texture_companion_attached{};
    bool uv_map_view{};
    bool uv_data_available{};
    std::size_t object_count{};
    std::size_t hierarchy_node_count{};
    bool part_texture_attachment_available{};
    bool png_export_available{};
    bool texture_reencode_available{};
    bool authored_source_available{};
    bool reencode_rebuilds_container{};
    // A stage is drawn: the session is a stage scene or a room is loaded.
    bool stage_drawn{};
    // A stage scene whose merged mesh has UVs and textures: its UV maps.
    bool stage_uv{};
    bool stage_config_loaded{};
    bool stage_markers_visible{};
    std::size_t sound_count{};
    bool shadow_bindings{};
    bool hitboxes{};
    bool stage_collision{};
    bool fly_space{};       // a stage scene, a stage archive, a room or HITS
    bool breakable{};
    bool broken{};
    bool game_camera{};     // spider::actions::game_camera_count of an opened stage
    bool lights{};
};

// Evaluates only platform-neutral session state. UINT32_MAX is the neutral
// sentinel for an unbound triangle; no PTX/MOD/SCM binary-format knowledge
// lives here. Composite sessions may explicitly advertise that at least one
// retained part has a complete local PTX binding even when the merged scene is
// not globally complete. Model-part/companion actions are exposed from typed
// model capabilities, never reconstructed from file-name or URI state in Java.
[[nodiscard]] StateBits evaluate_model_session(
    const ModelSessionView& session) noexcept;

}  // namespace dmcresource::spider::black_widow
