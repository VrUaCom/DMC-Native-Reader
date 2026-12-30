#pragma once

#include <array>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "dmcresource/preflight.h"
#include "dmcresource/game_lights.h"
#include "dmcresource/image_preview.h"
#include "dmcresource/mesh.h"
#include "dmcresource/scene_projection.h"
#include "dmcresource/environment_collision.h"
#include "dmcresource/stage_slot.h"

// Viewer "room": a stage archive (st*.pac, a lone .scm, or any PAC with
// models) the user picked as the backdrop for every model instead of the
// plain floor. Read-only and presentation-only: the room never becomes part
// of the opened Session, it is drawn around it (view_renderer RenderFlag::Room).
namespace dmcresource {
struct Session;
}

namespace dmcresource::stage_room {

struct LitColours final {
    std::vector<std::array<std::uint8_t, 4>> rgba;
    std::uint64_t id{};  // no two alike
};

struct Room final {
    // Every SCM and MOD of the archive (nested PACs included, depth <= 3) in
    // its source coordinates, merged into one mesh. Textures come from the
    // nearest PTX that attaches (same container first, then the archive).
    Mesh mesh;
    std::vector<std::uint32_t> triangle_texture_slots;
    std::vector<ImagePreview> textures;
    // 1 for triangles whose texture has soft alpha (light shafts, decals):
    // the room pass blends them after the opaque surfaces.
    std::vector<std::uint8_t> translucent_triangles;
    // Where a model can stand: centres of upward-facing floor triangles, the
    // most central large floor first, then other large floors far apart.
    std::vector<Vec3> spots;
    std::size_t pieces{};
    std::size_t textured_pieces{};
    // One record per merged model: its triangle range in `mesh` and bounds.
    struct Piece final {
        std::string name;
        std::size_t first_triangle{};
        std::size_t triangle_count{};
        Vec3 bounds_min{};
        Vec3 bounds_max{};
        bool layout_object{};  // placed by the "# GAME" layout
    };
    std::vector<Piece> piece_info;
    // The objects the game lights one by one: their vertices, the place of
    // their node (it chooses their lights) and whether a model (MOD) or a
    // stage object (SCM) rig lights them.
    struct LitObject final {
        std::size_t first_vertex{};
        std::size_t vertex_count{};
        Vec3 node{};
        bool model{};
    };
    std::vector<LitObject> lit_objects;
    // Joint hierarchy of every merged model, in room coordinates (layout
    // objects moved with their placement): the bones view of a stage scene.
    HierarchyOverlay hierarchy;
    // Texture scrolls of the "# GAME" layout (`uv part, texture, U, V`): room
    // texture index and rate per game frame (texture units).
    struct UvScroll final {
        std::uint32_t texture{};
        float u_per_frame{};
        float v_per_frame{};
    };
    std::vector<UvScroll> uv_scrolls;
    // Effects the layout keeps on its objects (`eff V 98` + `epos`, e.g. the
    // burning drums): kind, id and the room position of the effect root.
    struct LayoutEffect final {
        char kind{};
        std::uint16_t id{};
        Vec3 position{};
        // A broken object's `beff`: played once from the moment the room was
        // switched to its broken state, not looped.
        bool once{};
        // The root's own turn (degrees) and size: a stage configuration's
        // STE record carries them (st006: scale 0.5); layout effects keep
        // the identity.
        Vec3 rotation_degrees{};
        Vec3 scale{1.0F, 1.0F, 1.0F};
    };
    std::vector<LayoutEffect> effects;
    // "# SET n BREAK" objects of the layout, and the same room with all of
    // them broken (bmodel shown, beff played; null when there are none).
    std::size_t breakable_objects{};
    std::shared_ptr<const Room> broken;
    // Environment collision sources are preserved independently from the
    // visible room mesh. HITS source ordering and physical slots remain part
    // of provenance; only the first source is selected for the optional
    // inspection overlay.
    std::vector<environment_collision::Source> collision_sources;
    std::vector<Vec3> collision_lines;
    // Kinds (distinct flag values) of the overlay source and the colour class
    // of each line pair of collision_lines (collision_color_class).
    std::vector<environment_collision::Kind> collision_kinds;
    std::vector<std::uint8_t> collision_line_kinds;
    std::string name;
    std::string detail;
    // Bumped whenever the mesh changes in place (a cutscene moving or hiding
    // its stage pieces), so cached GPU buffers are rebuilt.
    std::uint64_t revision{};
    // The vertex colours under a light table (lit_colours), kept for the
    // table they were made with.
    mutable std::shared_ptr<const game_lights::LightTable> lit_table;
    mutable std::shared_ptr<const LitColours> lit;
};

// The room's vertex colours under the stage's lights, as the game lights its
// stage: per vertex, once, each object with the lights its own node chooses
// (game_lights.h). 0x80 is a texel as it is. Null: no table, or a room
// without vertex colours.
[[nodiscard]] std::shared_ptr<const LitColours> lit_colours(const Room& room,
                                                            const std::shared_ptr<const game_lights::LightTable>& table);

// Builds a room from the archive bytes; nullptr when nothing in it draws.
[[nodiscard]] std::shared_ptr<const Room> build_room(std::string_view name,
                                                     const std::uint8_t* bytes,
                                                     std::size_t size) noexcept;

// A room from pieces already opened (each with its texture attached), in
// their order: piece k is Room::piece_info[k] and its vertices follow the
// previous pieces' one to one. A cutscene builds its stage this way, so it
// can move and hide the pieces. nullptr when nothing draws.
[[nodiscard]] std::shared_ptr<Room> assemble_room(std::string_view name, std::span<const Session* const> pieces,
                                                  std::span<const std::string> names) noexcept;
// Which triangles of a room blend after the opaque ones: those whose
// texture has soft alpha (recomputed after the room's triangles change).
void mark_translucent(Room& room);

// Floor spots of a merged mesh (exposed for tests).
[[nodiscard]] std::vector<Vec3> floor_spots(const Mesh& mesh, std::size_t limit = 8U);
// Orders spots as a walk: the first stays, then always the nearest one not
// yet visited (xz), so stepping through them goes to a neighbour each time.
void order_spots_as_walk(std::vector<Vec3>& spots) noexcept;
// Floor point nearest to `focus` in xz, not above it.
[[nodiscard]] std::optional<Vec3> floor_spots_near(const Mesh& mesh, const Vec3& focus);

// Break toggle of the viewer: draw every room / stage scene in its broken
// state (Room::broken) when it has one. `broken_frames` counts game frames
// (60 per second) since the toggle was switched on, the clock of `once`
// effects; negative while off.
void set_broken(bool broken) noexcept;
[[nodiscard]] bool broken() noexcept;
[[nodiscard]] float broken_frames() noexcept;
// The state of `room` to draw now.
[[nodiscard]] const Room& shown(const Room& room) noexcept;
[[nodiscard]] std::shared_ptr<const Room> shown(std::shared_ptr<const Room> room) noexcept;

// The room of the viewer (shared by every render; thread-safe).
void set_current(std::shared_ptr<const Room> room) noexcept;
[[nodiscard]] std::shared_ptr<const Room> current() noexcept;
// Spot the model stands on (wraps around the room's spots).
void set_spot(std::size_t index) noexcept;
[[nodiscard]] std::size_t spot() noexcept;
// A point the user placed the model on (double tap on the room floor); it
// wins over the listed spots until the room or the spot changes.
void place_at(const Vec3& point) noexcept;
// Where the model stands now: the placed point, else the current spot.
[[nodiscard]] Vec3 spot_position() noexcept;

// Room -> model space of the session drawn in it (the room pass of
// view_renderer): turned by `yaw` about `pivot` (the floor spot), then moved
// by `offset`, so the spot lands under the model's rest centre and feet.
struct Placement final {
    Vec3 pivot{};
    float yaw{};
    Vec3 offset{};
};
// The placement for a model whose rest vertices are `rest`, standing on the
// current spot, with the room turned by `yaw` radians.
[[nodiscard]] Placement placement_for(std::span<const Vec3> rest, float yaw) noexcept;
[[nodiscard]] Vec3 room_to_model(const Placement& placement, const Vec3& point) noexcept;
[[nodiscard]] Vec3 model_to_room(const Placement& placement, const Vec3& point) noexcept;
[[nodiscard]] Vec3 room_direction_to_model(const Placement& placement, const Vec3& direction) noexcept;

// Live stage collision. While a room with HITS is drawn around a session, its
// first HITS source (the detailed source 0) is the collision world of that
// session's runtime: characters are held out of walls and follow floors,
// shells hit walls and floors. The owner is the Session address.
struct ActiveCollision final {
    std::shared_ptr<const Room> room;
    Placement placement;
    // Changes whenever the room or its placement changes.
    std::uint64_t revision{};

    [[nodiscard]] const environment_collision::Source* source() const noexcept {
        return room && !room->collision_sources.empty() ? &room->collision_sources.front() : nullptr;
    }
};
void set_active_collision(const void* owner, std::shared_ptr<const Room> room,
                          const Placement& placement) noexcept;
void clear_active_collision(const void* owner) noexcept;
[[nodiscard]] std::optional<ActiveCollision> active_collision(const void* owner) noexcept;

// 0x14005E880 on the active HITS, in the owner's model space: the nearest hit
// of the segment, its point and normal in model space.
[[nodiscard]] std::optional<environment_collision::SegmentHit> segment_hit_model(
    const ActiveCollision& collision, const Vec3& from, const Vec3& to,
    std::uint16_t skip_mask = 0U) noexcept;

// A stage archive (st*.pac) opened as its assembled scene: the merged room
// (every SCM/MOD, the PNST objects at their layout, the stage textures) as a
// renderable session, its HITS kept in Session::stage for the collision view.
// nullptr when the archive holds no SCM.
[[nodiscard]] std::unique_ptr<Session> open_stage(std::string_view name, const std::uint8_t* bytes,
                                                  std::size_t size) noexcept;

// The stage's effect bank (st*_effect.pac, an FXBANK) the layout effects play
// from. It is held as a host Session that only carries the bank.
[[nodiscard]] std::shared_ptr<Session> make_effect_host(std::string_view name, const std::uint8_t* bytes,
                                                        std::size_t size) noexcept;
// One per StageSlot; without a slot, the active one.
void set_effect_host(std::shared_ptr<const Session> host) noexcept;
[[nodiscard]] std::shared_ptr<const Session> effect_host() noexcept;
void set_effect_host(StageSlot slot, std::shared_ptr<const Session> host) noexcept;
[[nodiscard]] std::shared_ptr<const Session> effect_host(StageSlot slot) noexcept;

// The stage's sound bank (se\snd_rNNN.pac, the fourth archive of a stage
// row in dmc3.exe's stage table 0x1405C4AA8): the archive's VAG opened as a
// session whose sounds the shell lists and plays. One per StageSlot.
struct SoundHost final {
    std::string archive_name;
    std::shared_ptr<const Session> bank;  // the VAG: session_sound_count > 0
    std::size_t count{};
    std::shared_ptr<const preflight::Receipt> receipt;
};
[[nodiscard]] std::shared_ptr<const SoundHost> make_sound_host(std::string_view name, const std::uint8_t* bytes,
                                                               std::size_t size) noexcept;
void set_sound_host(StageSlot slot, std::shared_ptr<const SoundHost> host) noexcept;
[[nodiscard]] std::shared_ptr<const SoundHost> sound_host(StageSlot slot) noexcept;

// The game's common effect bank (static_effect.pac: hits, sparks, auras the
// characters fire). One for the whole reader, beside the stage slots: a base
// room's or a stage's own bank does not replace it. nullptr: none loaded.
void set_common_effect_host(std::shared_ptr<const Session> host) noexcept;
[[nodiscard]] std::shared_ptr<const Session> common_effect_host() noexcept;

// Some enemies start effects whose records lie in another enemy's archive
// (the game keeps one table of all the banks loaded): that archive's file
// name, "" for the ones that need none.
[[nodiscard]] std::string_view effect_lender(std::string_view opened) noexcept;
// The effect banks of a whole enemy archive, for the ones that borrow from it.
[[nodiscard]] std::shared_ptr<Session> make_lender_host(std::string_view name, const std::uint8_t* bytes,
                                                        std::size_t size) noexcept;
void set_lender_host(std::shared_ptr<const Session> host) noexcept;
// The lender loaded, when it is the one `opened` borrows from.
[[nodiscard]] std::shared_ptr<const Session> lender_host(std::string_view opened) noexcept;

// The "# GAME" sets with a model that stand in the room, intact or broken
// (their order in the layout): DUMMY sets never; a STAY set whose "# SET"
// comment says broken (Shift-JIS 壊れ) in the broken state only, instead of
// the STAY set before it at the same pos.
[[nodiscard]] std::vector<std::size_t> layout_sets_shown(std::string_view layout, bool broken);

// A stage itself (SCM, or a session holding SCM children) never gets a room.
[[nodiscard]] bool is_stage_session(const Session& session) noexcept;

// ---- Where the viewer starts in a stage -------------------------------------
//
// A character's start (a stage configuration's spawn point: POS position and
// heading, 0 degrees looking along +z; st006's POS 0 stands at 2500 22 906
// facing into its arena) or, without one, the middle of all the stage's
// HITS collision stood on its floor (the layout and the room mesh reach far
// outside it, st006's terrain to y -5980).
struct Spawn final {
    Vec3 position{};
    float heading_degrees{};
    bool has_heading{};
};
// The camera of the start: it looks at the character's chest from behind
// and above (or from the most open side when that is blocked), never
// through the stage's walls (HITS segment test, then the room mesh).
struct StartView final {
    Vec3 target{};
    Vec3 eye{};
    bool from_spawn{};
};
[[nodiscard]] std::optional<StartView> start_view(const Room& room, const std::optional<Spawn>& spawn);
// Frames a stage session on a start: its framing box centred on the target,
// sized so the orbit distance is the eye's; the view's yaw and pitch.
[[nodiscard]] std::optional<std::array<float, 2>> frame_start(Session* session, const StartView& view);

}  // namespace dmcresource::stage_room
