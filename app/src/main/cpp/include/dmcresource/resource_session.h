#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dmcresource/file_links.h"
#include "dmcresource/file_health.h"
#include "dmcresource/preflight.h"
#include "dmcresource/composite_model.h"
#include "dmcresource/effect_bank.h"
#include "dmcresource/uv_gallery.h"
#include "dmcresource/decode_pipeline.h"
#include "dmcresource/motion/coat_states.h"
#include "dmcresource/motion/effect_runtime.h"
#include "dmcresource/motion/motion_script.h"
#include "dmcresource/motion/object_visibility.h"
#include "dmcresource/motion/part_attachment.h"
#include "dmcresource/motion/uv_scroll.h"
#include "dmcresource/shadow_hull.h"
#include "dmcresource/spider/black_widow.h"
#include "dmcresource/view_renderer.h"
#include "dmcresource/workspace_graph.h"

#include "dmcresource/light_scene.h"

namespace dmcresource::file_map {
struct Map;
}

namespace dmcresource {

namespace motion {
struct MotionState;
}
namespace collision {
struct CollisionBinding;
}
namespace stage_room {
struct Room;
}
namespace environment_collision {
struct Source;
}
namespace demo {
struct Player;
}

// Portable product session; platform shells own only handles and byte transport.
struct Session {
    dmcresource::ProbeResult probe;
    dmcresource::ResourceCapabilities capabilities{};
    dmcresource::InspectionDocument inspection;
    dmcresource::RenderScene scene;
    // Primary visual/playback-facing preview.
    dmcresource::ImagePreview image_preview;
    // Optional evidence/diagnostic view of the same logical effect/resource.
    dmcresource::ImagePreview info_preview;
    bool info_preview_active{};
    // What was chosen to play (spider/shared_scene.h, Playing): 1 the action's
    // row a, 2 the archive's motion a, 3 the script a with the motion b.
    struct ChosenMotion final { int kind{}, a{-1}, b{-1}; } chosen_motion;
    std::vector<dmcresource::ChildResource> children;
    // Internal provenance for children copied from an assembled archive: their
    // offsets stay relative to that archive, while inspection.root may describe
    // the composed model instead. Never generated for derived children.
    std::optional<SourceSpan> child_source_root;

    dmcresource::Mesh render_mesh;
    dmcresource::HierarchyOverlay hierarchy_overlay;
    std::vector<std::uint32_t> render_triangle_texture_slots;

    // Render-bank indexed decoded textures. For a single model this normally
    // matches canonical source slots. Composite Spider actions may remap triangle
    // slots onto one shared or mixed bank while each CompositePart retains the
    // authoritative source-local slot identity separately.
    std::vector<dmcresource::ImagePreview> attached_textures;
    // Pictures shown instead of some of them (texture_override.h): by slot,
    // the file's name and the original to restore. Presentation only.
    struct TextureOverride final {
        std::string name;
        dmcresource::ImagePreview original;
    };
    std::map<std::size_t, TextureOverride> texture_overrides;
    std::string texture_attachment_detail;
    bool texture_companion_attached{};

    // Native product/workspace authority for stable resource/instance/binding
    // identity. Java URI arrays and flattened render tables are lifecycle or
    // derived presentation state and must not replace this graph.
    WorkspaceGraph workspace_graph;

    // Non-empty only for an explicitly composed multi-MOD scene. Parts retain
    // source-local scene/node/texture namespaces, stable workspace identity and
    // explicit placement state. The top-level Session owns derived render/
    // hierarchy caches only; it is not a second format authority.
    std::vector<CompositePart> composite_parts;

    std::string detail;
    std::string trace;
    // Canonical source archive name for assembled PAC sessions. Runtime
    // MotionScript-to-MOT routing uses it to apply EXE-confirmed group maps
    // where available and deterministic corpus binding otherwise.
    std::string archive_name;
    bool renderable{};
    // A stage archive opened as its assembled scene (stage_room::open_stage):
    // the merged room it was built from, with its HITS collision.
    std::shared_ptr<const stage_room::Room> stage;
    // A HITS file opened on its own: the parsed records, for the kind colours.
    std::shared_ptr<const environment_collision::Source> hits;
    // Its lights and how they are shown (light_scene.h); never null.
    std::shared_ptr<light_scene::State> lights{std::make_shared<light_scene::State>()};
    // A stage configuration opened as a scene: its places (place_scene.h).
    std::shared_ptr<place_scene::State> places{std::make_shared<place_scene::State>()};
    // Shown flat, as its plan (flat_view.h).
    bool flat{};
    // An archive: which of its files belong together (file_links.h), and the
    // group its opened files share, made when the first is opened.
    std::vector<FileLink> links;
    mutable std::shared_ptr<const FileGroup> link_group;
    mutable std::map<int, int> link_places;
    // A file opened from such an archive: its group and its place in it.
    std::shared_ptr<const FileGroup> group;
    int group_file{-1};
    // A scene of lights or places: its floor is not the game's, it stands in no room.
    [[nodiscard]] bool plan_scene() const noexcept { return lights->file != nullptr || places->config != nullptr; }

    // Motions discovered while assembling a PAC (read-only copies of the
    // retained payloads). Played through motion::load_motion.
    struct MotionPayload final {
        struct ScriptLink final {
            std::size_t script_index{};
            std::size_t bank{};
            std::size_t action{};
            // CEm034 state that starts this action, when recovered. -1 means
            // the action can still be executed by its script controller but
            // no actor-state entry is implied by current evidence.
            int lady_state{-1};
            // Body lane mask: bit0=lane0, bit1=lane1. 0 for non-body scripts.
            std::uint8_t lady_lane_mask{};
        };

        std::string name;
        std::vector<std::uint8_t> bytes;
        // Motion script address (pl000_00_<bank>.pac, MOT index); -1 unknown.
        int bank{-1};
        int index{-1};
        // Motion PAC this MOT sits in (archive slot) and its slot there;
        // -1 when the MOT is not inside a nested motion PAC.
        int pack_slot{-1};
        int mot_slot{-1};
        // Script actions that play it ("act 3,7 loop"), empty when unknown.
        std::string actions;
        // Every script controller in this PAC that references this MOT.
        std::vector<ScriptLink> script_links;
    };
    std::vector<MotionPayload> motion_library;
    // The files that move parts hanging on the body (motion/own_motions.h),
    // whether or not the library lists them.
    std::vector<MotionPayload> own_motion_files;

    // Non-canonical reads the viewer still shows (orange warning in the UI).
    std::vector<std::string> non_canonical_notes;
    // Whether the file as it lies on disk is one the game would take
    // (file_health.h), checked when it opens; the Info button's dot.
    file_health::Report health;
    // The files this came from, the opened one first, with their SHA-256 and
    // slots (preflight.h); empty for a part of a file. And those of the last
    // preflight report, to say what changed.
    std::vector<std::shared_ptr<const preflight::Receipt>> receipts;
    std::vector<std::shared_ptr<const preflight::Receipt>> preflight_files;

    // Bytes the session was opened from, kept only for resources whose
    // textures the Spider re-encode action can rewrite (DDS, PTX, single
    // gfxTexture, PAC with texture slots). `authored` marks sessions produced
    // by such an action: their source_bytes are the file to save.
    std::shared_ptr<const std::vector<std::uint8_t>> source_bytes;
    std::string source_name;
    // A sound resource (VAG): its bytes, decoded on demand by session_sound.
    std::shared_ptr<const std::vector<std::uint8_t>> sound_bytes;
    bool authored{};
    // Set when the session was opened from a slot of a PAC that kept its
    // bytes: the container a texture re-encode rebuilds, so the result is the
    // file the game loads. Shared, so it outlives the parent session.
    std::shared_ptr<const std::vector<std::uint8_t>> container_source;
    std::string container_name;
    int container_slot{-1};

    // The bytes the session was read from, which the children's source spans
    // are relative to: for an archive stored with zlib-compressed slots the
    // inflated archive the core rebuilt, not the file. Kept for the map of the
    // file (file_map.h) and for an engine host's dmc_child_texture /
    // dmc_child_effect_bank. A child shares its parent's buffer as a
    // sub-range. Never changed or saved.
    struct SpanSource final {
        std::shared_ptr<const std::vector<std::uint8_t>> bytes;
        std::size_t offset{};
        std::size_t size{};

        [[nodiscard]] bool available() const noexcept {
            return bytes != nullptr && offset <= bytes->size() && size <= bytes->size() - offset;
        }
        [[nodiscard]] std::span<const std::uint8_t> view() const noexcept {
            if (!available()) return {};
            return std::span<const std::uint8_t>{*bytes}.subspan(offset, size);
        }
    };
    SpanSource span_source;
    // What each of these bytes is, made when it is first asked for.
    mutable std::shared_ptr<const file_map::Map> bytes_map;

    // SHW shadow hulls placed on this session's models (PAC assembly).
    std::vector<shadow::ShadowBinding> shadow_bindings;

    enum class MotionScriptRole : std::uint8_t {
        Primary,
        LadyBody,
        LadyComponent0,
    };
    struct MotionScriptBinding final {
        std::uint32_t archive_slot{};
        MotionScriptRole role{MotionScriptRole::Primary};
        std::shared_ptr<const motion::MotionScriptFile> script;
        std::uint32_t archive{};  // 0 the archive itself, 1.. one added to it (a weapon)
    };

    // Backward-compatible primary script used by player weapon-state playback.
    // Enemy/boss archives may retain multiple independent controllers below.
    std::shared_ptr<const motion::MotionScriptFile> motion_script;
    std::vector<MotionScriptBinding> motion_scripts;
    std::vector<motion::WeaponBinding> weapon_bindings;
    // The motion files of the added weapons, by class and place in their pack.
    struct WeaponMotion final {
        std::string_view class_name;
        int file{};
        std::vector<std::uint8_t> bytes;
    };
    std::vector<WeaponMotion> weapon_motions;
    // Which body objects the player class draws now (hands, Beowulf parts):
    // motion/object_visibility.h. Null for any other model.
    std::shared_ptr<motion::ObjectVisibility> object_visibility;
    // The player's coat states (archive slot 10, motion/coat_states.h), the
    // composite part of the coat, its .clt parameters and the state applied.
    std::shared_ptr<const motion::CoatStates> coat_states;
    std::optional<std::size_t> coat_part;
    std::vector<motion::ClothParams> coat_base_blocks;
    motion::ClothParams coat_base;
    int coat_state{0};
    // Enemy class of an em000-style archive position (EnemyVariant) and the
    // composite part its weapon model was attached as (script object 1).
    std::string enemy_class;
    std::optional<std::size_t> enemy_weapon_part;
    // Composite part of the enemy body model. Its joints are the entries of
    // the CEm000 joint array obj+0x6D8 (0x14030F850: entry k +0x110 = joint k
    // world), which the event handler 0x1401C3130 attaches effects to.
    std::optional<std::size_t> enemy_body_part;
    // Class event "death" (control code 0x3E7 -> obj+0x2EF4): the Script Play
    // frame it was triggered at, and the last frame the bridge saw.
    std::optional<float> enemy_death_start;
    float enemy_script_frame{};
    // Actor instances the enemy bridge spawned, keyed by (actor << 16 |
    // actor_state), valid for effect runtime reset generation
    // enemy_effect_generation.
    std::vector<std::pair<std::uint32_t, std::uint64_t>> enemy_effect_actors;
    std::uint64_t enemy_effect_generation{};
    // Action effects (motion/action_effects.h): the frame last seen and how
    // many times the action started over; and, when the archive showed one
    // model alone, its slot.
    float action_effect_frame{-1.0F};
    // Where the character stood when each effect in flight was let go (action_effects.h ShotEffect).
    std::vector<std::pair<std::uint32_t, Matrix4>> shot_places;
    std::uint32_t action_effect_round{};
    std::optional<std::uint32_t> single_model_slot;

    // Boss-Lady CEm034 uses a different runtime: five persistent component
    // managers with two placement presets, plus separate dynamic CShell actors.
    // Keep this separate from player WeaponBinding so a single scalar weapon
    // state cannot silently collapse the recovered multi-channel contract.
    std::vector<motion::LadyComponentBinding> lady_component_bindings;

    // Script-owned effect state. Raw MOT playback never feeds this runtime;
    // profile bridges provide evidence-backed bindings and Script Play is the
    // only producer. Visibility is presentation-only and must not reset state.
    std::shared_ptr<motion::EffectRuntime> effect_runtime;
    bool effects_visible{true};
    // Owned profile data used by the generic installer. Each profile may
    // replace this table when its Script controller is selected; MotionPlayer
    // does not inspect character names or effect semantics.
    std::vector<motion::EffectBinding> script_effect_bindings;
    // Session-owned storage for nested binding spans. Profile providers may
    // supply temporary vectors; the session must retain the full graph before
    // Script Play or runtime construction can outlive the provider call.
    std::vector<std::shared_ptr<std::vector<motion::EffectChildRef>>>
        script_effect_child_groups;
    // Optional profile-owned producer for any Script Play profile. Its
    // prepare/reset/step hooks are called only by Script Play; raw MOT never
    // enters this path. The producer feeds the one shared EffectRuntime.
    motion::ScriptEffectBridge script_effect_bridge{};
    // Direct PAC slots whose payload was identified as an EXE FXBANK. Runtime
    // bindings may only resolve against these retained resource identities;
    // an absent slot is never substituted with another bank or child record.
    std::vector<std::uint32_t> effect_bank_slots;
    // Exact `(kind,u16 id)` keys parsed from those banks. This is a resource
    // availability gate, not a semantic effect-name table.
    std::vector<motion::EffectResourceRef> effect_resources;

    // Retained resource-backed FXBANK data. The parsed record spans point into
    // `source`, so a runtime presentation lookup never falls back to a
    // different bank or to a synthetic effect resource.
    struct EffectTexture final {
        std::uint16_t id{};
        ImagePreview image;
    };
    // An M record ready to draw: its model in rest, a texture per triangle.
    struct EffectModel final {
        std::uint16_t id{};
        Mesh mesh;
        std::vector<std::uint32_t> triangle_textures;  // into `textures`
        std::vector<ImagePreview> textures;
    };
    struct EffectBank final {
        std::uint32_t resource_slot{};
        std::shared_ptr<const std::vector<std::uint8_t>> source;
        effect_bank::Bank bank;
        std::vector<EffectTexture> textures;
        std::vector<EffectModel> models;
        std::string archive;  // the added archive it came with (a weapon); empty: the session's own
    };
    std::vector<EffectBank> effect_banks;

    // An effect started from the ⋮ menu (spider/effect_launcher.h): played
    // on a wall clock from `started`, looping every `period` game frames, at
    // the model's feet (a stage: its floor spot).
    struct LaunchedEffect final {
        char kind{};
        std::uint16_t id{};
        std::uint32_t slot{};
        std::shared_ptr<const Session> host;  // null: this session's own banks
        std::chrono::steady_clock::time_point started{};
        float period{60.0F};
    };
    std::optional<LaunchedEffect> launched_effect;

    // Dynamic CEm034 CShell visuals stay outside the persistent composite.
    // Source geometry/textures are retained once; active/world are presentation
    // state driven only by the recovered Shl actor lifecycle.
    struct LadyDynamicVisual final {
        std::uint8_t actor{};   // CEm034Shl00..05 index
        std::uint32_t model_slot{};
        // Preserve the canonical MOD scene for dynamic skeletal deformation
        // (slot30 uses its five-node skin domain). source_mesh is the retained
        // flattened rest projection consumed by the presentation layer.
        RenderScene source_scene;
        Mesh source_mesh;
        std::vector<std::uint32_t> texture_slots;
        std::vector<ImagePreview> textures;
        Matrix4 world{};
        // Retail CEm034Shl02 passes a separately normalized copy of the
        // selected slot20 matrix to V423. It is not the actor render basis.
        Matrix4 effect_parent_world{};
        // Shl03: velocity per tick. Shl02: unit flight direction (shell+0x140
        // before the speed factor) and the init position (shell+0x80).
        Vec3 velocity{};
        Vec3 origin{};
        // CShell state byte (+0x08): 1 flight, 2 explode.
        std::uint8_t shell_state{};
        bool explode_emitted{};
        // Shl02: flight age at which the shell met the stage HITS (<0 none).
        float hit_age{-1.0F};
        // lane/channel/value of the MotionScript signal that spawned it.
        std::array<std::uint8_t, 3> spawn_signal{0xFFU, 0xFFU, 0xFFU};
        float spawn_frame{-1.0F};
        float last_update_frame{-1.0F};
        float retire_frame{-1.0F};  // <0 = owner/state controlled
        bool active{};
        // slot30 shares Shl03 actor transform but has an additional internal
        // tether deformation domain that is not yet claimed pixel-exact.
        bool exact_deformation{true};
    };
    std::vector<LadyDynamicVisual> lady_dynamic_visuals;

    // Attack collision handle (index + shapes) on the body bones; drawn with
    // RenderFlag::Collision (collision_debug.h).
    std::shared_ptr<collision::CollisionBinding> collision;

    // TSC texture scroll ranges (CDrawUV), advanced with motion playback.
    std::vector<motion::UvScrollBinding> uv_scrolls;

    // Bound MOT playback state (read-only preview; see motion/motion_player.h).
    std::shared_ptr<motion::MotionState> motion;

    std::shared_ptr<const UvGallery> uv_gallery;
    std::optional<std::size_t> uv_map_index;

    // A cutscene opened as its scene (demo_session.h): the timeline, the
    // tracks and the cutscene camera.
    std::shared_ptr<demo::Player> demo;
};

[[nodiscard]] std::unique_ptr<Session> open_session(std::string_view name,
    const std::uint8_t* bytes, std::size_t size);
// The file as its description only: the byte profile, strings and hex view
// every unknown file gets, with `reason` shown as why. No format module
// parses the bytes and nothing is drawn from them, so a file that stopped
// the viewer before still opens.
[[nodiscard]] std::unique_ptr<Session> open_description_session(std::string_view name,
    const std::uint8_t* bytes, std::size_t size, std::string_view reason);
// Checks the bytes a session opened from as a file on disk (file_health.h),
// with the session's non-canonical notes; open_session does it.
void assess_health(Session* session, std::string_view name, std::span<const std::uint8_t> bytes);
[[nodiscard]] std::unique_ptr<Session> session_from_child(const ChildResource& child);
[[nodiscard]] std::unique_ptr<Session> open_uv_gallery(const Session* model);
// An opened UV map's PNG: its pixel size (the texture's resolution, see
// uv_map_export_size(const UvMap&); 0 x 0 for any other session) and the image,
// the texture rectangle filling it so the drawing overlays the texture.
[[nodiscard]] std::pair<int, int> uv_map_export_size(const Session* session) noexcept;
[[nodiscard]] RgbaImage render_uv_map_export(const Session* session);

// Low-level composition primitive used by the Spider session-action layer.
// Platform/JNI callers must use spider::actions::compose_mod_sessions instead.
[[nodiscard]] std::unique_ptr<Session> compose_mod_sessions(
    const std::vector<const Session*>& parts,
    const std::vector<std::string>& names);

[[nodiscard]] std::size_t session_composite_part_count(const Session* session) noexcept;
[[nodiscard]] std::string session_composite_part_name(const Session* session, int index);
struct CompositePartState final {
    std::string name;
    AssetId asset_id{kInvalidAssetId};
    InstanceId instance_id{kInvalidInstanceId};
    bool texture_companion_attached{};
    CompositePlacementMode placement_mode{CompositePlacementMode::SourceCoordinates};
    bool placement_resolved{};
    InstanceId host_instance_id{kInvalidInstanceId};
    std::size_t host_part_index{kNoCompositePart};
    std::uint32_t attachment_selector{kNoAttachmentSelector};
    std::string host_name;
    std::string attachment_name;
};

[[nodiscard]] std::optional<CompositePartState> session_composite_part_state(
    const Session* session, int index);
[[nodiscard]] std::string describe_composite_part_state(
    const Session* session, int index);

[[nodiscard]] std::size_t session_composite_part_node_count(
    const Session* session, int part_index) noexcept;
[[nodiscard]] std::string session_composite_part_node_name(
    const Session* session, int part_index, int node_index);
[[nodiscard]] std::optional<std::uint32_t> session_composite_part_default_attachment_selector(
    const Session* session, int part_index) noexcept;
[[nodiscard]] std::size_t session_child_count(const Session* session) noexcept;
[[nodiscard]] std::string session_child_title(const Session* session, int index);
// "#0 · Texture set (PTX) · 162 KiB".
[[nodiscard]] std::string child_title_in_words(const ChildResource& child);
[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> session_child_preview_size(
    const Session* session, int index) noexcept;
// PTX previews are borrowed. Generated previews use caller-owned scratch only.
[[nodiscard]] const ImagePreview* session_child_preview(
    const Session* session, int index, ImagePreview* scratch);
[[nodiscard]] std::unique_ptr<Session> open_session_child(const Session* session, int index);
// The bytes of a child, as its parent holds them; none when it holds none.
[[nodiscard]] Session::SpanSource session_child_bytes(const Session& parent, std::size_t index);
// open_session, also handing back the bytes the session's child spans are
// relative to: the inflated / BC3-rewritten archive when the file needed it,
// else a copy of the file. *opened is left empty when the file did not open.
[[nodiscard]] std::unique_ptr<Session> open_session_retaining(
    std::string_view name, const std::uint8_t* bytes, std::size_t size,
    std::shared_ptr<const std::vector<std::uint8_t>>* opened);
// The files of a session that opens as a scene but is an archive (a
// cutscene's PAC): the same children as a file gallery, nothing drawn.
[[nodiscard]] std::unique_ptr<Session> open_files_view(const Session* session);

// Dual Visual / Info surface. The active preview is the image exposed to
// platform shells; sessions without info_preview behave exactly as before.
[[nodiscard]] bool session_has_dual_preview(const Session* session) noexcept;
[[nodiscard]] bool session_info_preview_active(const Session* session) noexcept;
[[nodiscard]] bool session_set_info_preview(Session* session, bool info) noexcept;
[[nodiscard]] const ImagePreview* session_active_preview(const Session* session) noexcept;
[[nodiscard]] std::string describe_session(const Session* session);
[[nodiscard]] std::string describe_session_diagnostics(const Session* session);
[[nodiscard]] spider::black_widow::StateBits black_widow_state(const Session* session) noexcept;

// Texture attachment is intentionally absent from this generic session API.
// Product attachment actions are owned by dmcresource::spider::actions so JNI,
// desktop shells and future platforms cannot bypass the Spider execution layer.
[[nodiscard]] RgbaImage render_session(const Session* session, int requested_width,
    int requested_height, float yaw, float pitch, float zoom, std::uint32_t render_flags);

// Camera and room controls from the viewer's gestures.
struct ViewControls final {
    float pan_x{};     // camera-plane shift, in framing radii
    float pan_y{};
    float room_yaw{};  // room turned about the model's spot (radians)
    bool follow{};     // camera follows the model as its motion moves it
    // Camera dolly as a fraction of the framing distance (session_camera_distance):
    // >0 moves the camera toward the model, <0 away.
    float dolly{};
    // Fly camera at `eye` (view_renderer.h ViewState::fly); pan, dolly and
    // follow are ignored while it flies.
    bool fly{};
    Vec3 eye{};
    // Orbit pivot left by a flight (camera_control.h): the orbit turns round
    // it instead of the framed model.
    bool has_pivot{};
    Vec3 pivot{};
    // The photo camera (spider/camera.h): a fixed lens replaces the zoom (the
    // cutscene camera's too) when > 0, and a picture of another shape than
    // the view scales it so it frames what the viewfinder shows.
    float lens_zoom{};
    float zoom_scale{1.0F};
    // A tile of a picture larger than one render (view_renderer.h).
    ViewState::Tile tile{};
    // The photo camera's development, done by the GPU when it draws.
    const CameraPost* post{};
    // The camera's roll about its axis (radians).
    float roll{};
    // The frame may go straight to the view's window (view_renderer.h);
    // only the view's own frames ask, never a capture.
    bool present{};
    // An eye of a headset (view_gpu.h).
    const EyeWarp* warp{};
};

// World position of the camera of that view (the start of a fly camera).
[[nodiscard]] std::optional<Vec3> session_camera_eye(const Session* session, int requested_width,
    int requested_height, float yaw, float pitch, float zoom, std::uint32_t render_flags,
    const ViewControls& controls);

// Model-unit distance of the camera from the framed model at dolly 0 (0 when
// the session has nothing to frame).
[[nodiscard]] float session_camera_distance(const Session* session) noexcept;
// Dolly range of a session: a stage scene can be entered, a model cannot be
// passed through.
[[nodiscard]] float session_dolly_limit(const Session* session) noexcept;
// Whether the stage or room the session draws moves on its own: texture
// scrolls, or effects (its layout's or its configuration's STE) with the
// stage's effect bank loaded. The shell keeps redrawing it while true.
[[nodiscard]] bool room_animated(const Session* session) noexcept;

// The effects the view can play by themselves (the ⋮ menu's Effects):
// every V, G, E and P record of this session's banks, of the stage effect
// bank and of a cutscene's bank, in that order.
struct EffectChoice final {
    enum class Source : std::uint8_t { own, stage, cutscene, common };
    char kind{};
    std::uint16_t id{};
    std::uint32_t slot{};
    Source source{};
    float frames{};   // one play, in game frames (60 a second)
    int parts{};      // a V's entries
    std::string bank; // the archive the bank came with
};
[[nodiscard]] std::vector<EffectChoice> effect_choices(const Session* session);
// Starts `choice` on the view, from its first frame, looping (false: it is
// not in the banks any more).
bool launch_effect(Session* session, const EffectChoice& choice);
void stop_launched_effect(Session* session) noexcept;

[[nodiscard]] RgbaImage render_session(const Session* session, int requested_width,
    int requested_height, float yaw, float pitch, float zoom, std::uint32_t render_flags,
    const ViewControls& controls);
// The same frame with each pixel's distance from the camera in `depth`
// (infinity where nothing was drawn; empty for a movie or a UV map).
[[nodiscard]] RgbaImage render_session(const Session* session, int requested_width,
    int requested_height, float yaw, float pitch, float zoom, std::uint32_t render_flags,
    const ViewControls& controls, std::vector<float>* depth);

// What lies under image pixel (x, y) of that same view: the model, the room
// (with the room point) and the nearest drawn joint ("joint 9 · name (part)").
struct SessionPick final {
    bool model{};
    bool room{};
    bool room_floor{};
    Vec3 room_point{};
    int joint{-1};
    std::string joint_name;
    // The stage configuration marker held (stage_markers::current()), -1 none.
    int marker{-1};
    std::string marker_title;
};

// Sounds of a session (the chunks of a VAG): how many, the name and sample
// rate of one, and its samples as 16-bit mono PCM (empty for a bad index).
[[nodiscard]] std::size_t session_sound_count(const Session* session);
[[nodiscard]] std::string session_sound_title(const Session* session, std::size_t index);
[[nodiscard]] std::uint32_t session_sound_rate(const Session* session, std::size_t index);
[[nodiscard]] std::vector<std::int16_t> session_sound_samples(const Session* session, std::size_t index);

// Opens the file a marker of the current stage configuration comes from, as
// its own resource (Info and its map); nullptr when there is none.
[[nodiscard]] std::unique_ptr<Session> open_stage_marker_file(int marker);
// What the current stage configuration holds, in one line; empty when none.
[[nodiscard]] std::string stage_config_summary();

[[nodiscard]] SessionPick pick_session(const Session* session, int requested_width,
    int requested_height, float yaw, float pitch, float zoom, std::uint32_t render_flags,
    const ViewControls& controls, float x, float y);

}  // namespace dmcresource
