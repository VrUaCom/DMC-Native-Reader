#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The members of a stage configuration archive (stNNNcfg.pac), read from
// their bytes. Ported from dmc-rengine-cpp formats/stage_cfg, whose readers
// were checked against every byte of the retail files.
//
// - POS: 16-byte header (POS\0, u16 version, u16 count), 48-byte records to
//   the end of the file: u32, position, heading and camera in degrees, zeros. Records
//   past `count` are zero. What the game places with them: spawn positions.
// - EVE: 16-byte header, exactly `count` 128-byte records: u32 number, u32
//   what the zone does (zone_meaning), u32 argument, of fog (2) at +0x0C how
//   clear it is near and far (255: clear), both distances and R, G, B; at +0x20
//   four (x, y, z, 1) corners of a floor quadrilateral, at +0x60 the height
//   the volume reaches. Event zones.
// - CAM: 16-byte header, `count` records: 0x40 bytes, a body by the record's
//   kind, then its zones, 0x50 bytes each (CamShot below).
// - ITM: 16-byte header, `count` 20-byte records (item id, position, rotation
//   about Y), zero-padded to 16 bytes. Static item placements.
// - STE: 16-byte header, `count` 40-byte records: two u16, position, rotation
//   in degrees and scale, three floats each.
// - EST: 16-byte header (EST\0, u16 version, u16 count, u32 table offset); at
//   the table `count` rows of five u32 program offsets, one per difficulty
//   mode. A program is commands (low byte the code, next byte how many i32
//   arguments follow) ended by a zero word.
// - SEF: header (SEF\0, u16 section count, u16) and from +0x08 a table of
//   (u32 value, u32 offset) pairs up to the first section.
namespace dmcresource::stage_config {

enum class Kind : std::uint8_t { Pos, Eve, Cam, Itm, Ste, Est, Sef };

[[nodiscard]] const char* kind_name(Kind kind) noexcept;
// Which member the bytes are, by their tag; false when none.
[[nodiscard]] bool identify(std::span<const std::uint8_t> bytes, Kind* kind) noexcept;

struct Vec3 final {
    float x{}, y{}, z{};
};

struct Header final {
    std::uint16_t version{};
    std::uint16_t count{};
};

enum class Severity : std::uint8_t { Info, Warning, Error };

struct Note final {
    Severity severity{Severity::Info};
    std::string code;
    std::string message;
    std::uint64_t offset{};
};

struct Quad final {
    std::array<Vec3, 4> corners{};
    bool homogeneous{true};  // every corner's fourth component is 1
    bool level{true};        // the four corners share one height
};

struct PosRecord final {
    std::uint64_t offset{};
    std::uint32_t tag{};
    Vec3 position;
    float heading_degrees{};
    float camera_degrees{};  // of the free camera, from the heading
    bool tail_zero{true};
};
struct PosDocument final {
    Header header;
    std::uint32_t capacity{};  // (size - 16) / 48
    std::vector<PosRecord> records;
};

struct EveRecord final {
    std::uint64_t offset{};
    std::uint32_t field0{};
    std::uint32_t kind{};  // groups the records
    std::uint32_t argument{};
    std::array<float, 4> fog{};  // kind 2: clear near, clear far, near, far
    std::array<std::uint8_t, 3> fog_colour{};
    Quad area;
    float extent{};
    bool rest_zero{true};
};
// What happens in an event zone: 0x1401A9420, by the record's kind.
[[nodiscard]] const char* zone_meaning(std::uint32_t kind) noexcept;
struct EveDocument final {
    Header header;
    std::vector<EveRecord> records;
};

struct CamArea final {
    std::uint64_t offset{};
    Quad quad;
    float extent{};
    // The record it belongs to.
    int record{-1};
};
struct CamPath final {
    std::uint64_t offset{};
    std::vector<Vec3> points;
};
// What the top view shows of the cameras (CamShot has all of them).
struct CamDocument final {
    Header header;
    std::vector<CamArea> areas;  // every record's zones
    std::vector<CamPath> paths;  // the rails: of the eye, then of the place it looks at
};

struct ItmRecord final {
    std::uint64_t offset{};
    std::uint32_t item_id{};
    Vec3 position;
    float rotation_y{};
};
struct ItmDocument final {
    Header header;
    std::vector<ItmRecord> records;
};

struct SteRecord final {
    std::uint64_t offset{};
    std::uint16_t kind{};
    std::uint16_t number{};
    Vec3 position;
    Vec3 rotation_degrees;
    Vec3 scale;
};
struct SteDocument final {
    Header header;
    std::vector<SteRecord> records;
};

inline constexpr std::size_t kEstModes = 5U;
inline constexpr std::array<const char*, kEstModes> kEstModeNames{
    "Easy", "Normal", "Hard", "Very Hard", "Dante Must Die"};
struct EstCommand final {
    std::uint64_t offset{};
    std::uint8_t code{};
    std::vector<std::int32_t> arguments;
};
struct EstProgram final {
    std::uint64_t offset{};
    std::vector<EstCommand> commands;
    bool terminated{};
};
struct EstDocument final {
    Header header;
    std::uint32_t table_offset{};
    std::vector<std::array<std::int32_t, kEstModes>> rows;  // indices into programs; -1 none
    std::vector<EstProgram> programs;
    std::uint64_t unexplained_bytes{};
};

struct SefSection final {
    std::uint32_t value{};
    std::uint64_t offset{};
    std::uint64_t size{};
};
struct SefDocument final {
    std::uint16_t sections_declared{};
    std::uint16_t field6{};
    std::vector<SefSection> sections;
};

template <typename Document>
struct Result final {
    bool recognized{};
    Document document;
    std::vector<Note> notes;

    [[nodiscard]] bool ok() const noexcept {
        if (!recognized) return false;
        for (const auto& note : notes) {
            if (note.severity == Severity::Error) return false;
        }
        return true;
    }
};

using Bytes = std::span<const std::uint8_t>;
[[nodiscard]] Result<PosDocument> read_pos(Bytes bytes);
[[nodiscard]] Result<EveDocument> read_eve(Bytes bytes);
[[nodiscard]] Result<CamDocument> read_cam(Bytes bytes);
[[nodiscard]] Result<ItmDocument> read_itm(Bytes bytes);

// ---- CAM: the game's cameras ------------------------------------------------
//
// Every record is one camera and the zones where it is used. Head 0x40: +0x00
// a running number nobody reads, +0x01 the kind, +0x02 the shadows while it is
// on (0: as they are, else mode - 1), +0x06 1: only while the player flies in
// Devil Trigger (Air Raid), +0x14 the zone count, +0x15 sixteen pairs (camera
// before, frames of blending), +0x35 the priority (the least wins), +0x3C the
// group of screen effects. Then the body, 0x70 bytes, of a rail 0x450 (kind 2,
// 0x860, is in no file). Each zone: four (x, y, z, 1) floor corners and the
// height they reach.
//   Body of a fixed (0) and a carried (3) camera: +0 lock, +1 aim, +2 zoom, +3
// jump, +4 angle times in a fight, +0x10 the fixed aim, +0x20 an aim in the
// player's own axes, +0x30 an aim beside the player, +0x40 d0 d1 m0 m1 (angle
// times by distance), +0x50 the eye (kind 3: from the player), +0x60 the angle
// of view and +0x64 the roll in radians. Of a rail (1): the same to +4, then
// +0x10 and +0x20 the two aims, +0x30 d0 d1 m0 m1, +0x40 32 eyes, +0x1C0 32
// aims, +0x340 32 angles, +0x3C0 32 rolls, +0x440 how many.
// Evidence: 189 of the game's 189 files read to their last byte.
enum class CamKind : std::uint8_t { Fixed = 0, Rail = 1, WideRail = 2, Carried = 3, FreeTurned = 4, Free = 5 };

struct CamShot final {
    std::uint64_t offset{};
    std::uint64_t size{};
    CamKind kind{};
    std::uint8_t shadows{};         // +0x02
    bool air_raid_only{};           // +0x06
    std::uint8_t priority{};
    std::uint8_t effect_group{};
    std::vector<std::pair<std::uint8_t, std::uint8_t>> blends;  // camera before, frames
    std::uint8_t lock{};            // 1: the aim's height stays, 2: only its height moves
    std::uint8_t aim{};             // 0 the place, 1 own_aim, 2 beside
    bool zoom_moves_eye{};
    std::uint8_t jump{};
    float fight_angle{};            // angle of view times this in a fight; 0: as it is
    Vec3 own_aim;                   // in the player's own axes
    Vec3 beside;                    // added to the player's place
    std::array<float, 4> by_distance{};  // d0, d1, m0, m1
    std::vector<Vec3> eye;          // fixed, carried: one point; rail: the eye rail
    std::vector<Vec3> target;       // the fixed aim; rail: the aim rail
    std::vector<float> fov;         // radians, one per eye point
    std::vector<float> roll;        // radians
    std::vector<CamArea> zones;
};
// Empty unless the records walk the whole file as described.
[[nodiscard]] std::vector<CamShot> read_cam_shots(Bytes bytes);

// The camera the game takes for a player who came to `player` and stands: of
// the shots whose zone holds the player the one of least priority, the first
// of equals. None for the free camera (kinds 4 and 5) and outside every zone.
struct CamView final {
    Vec3 eye;
    Vec3 target;
    float fov_radians{};
    int shot{-1};
};
[[nodiscard]] bool zone_holds(const CamArea& zone, const Vec3& point) noexcept;
[[nodiscard]] std::optional<CamView> cam_view_at(const std::vector<CamShot>& shots, const Vec3& player);
[[nodiscard]] Result<SteDocument> read_ste(Bytes bytes);
[[nodiscard]] Result<EstDocument> read_est(Bytes bytes);
[[nodiscard]] Result<SefDocument> read_sef(Bytes bytes);

}  // namespace dmcresource::stage_config
