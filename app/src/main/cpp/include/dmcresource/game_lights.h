#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

// The game's light table (LIG2): 48 point / directional light records, the
// choice of the four lights that light a query point, the colour and
// vector matrices a renderer uploads for them, a model's three-light rig and
// the stage's four-light rig built from those matrices, and the light each rig
// casts on a vertex. Written clean-room from the behaviour specification
// docs/cleanroom/specs-v124/game_lights.md.
namespace dmcresource::game_lights {

inline constexpr std::size_t kRecordCount = 48;
inline constexpr std::size_t kHeaderSize = 0x20;
inline constexpr std::size_t kRecordSize = 0x30;
inline constexpr std::size_t kTableSize = kHeaderSize + kRecordCount * kRecordSize;  // 0x920

struct LightRecord {
    std::uint8_t index{};          // 0..47
    bool active{};                 // any of the record's 0x30 bytes is non-zero
    std::uint8_t flags{}, colour_modifier{}, type{};  // modifier != 0: a dark light
    std::array<float, 3> position{};
    float aux_w{};                 // dims a chosen point light with distance
    float falloff{};               // only ranks the lights (score)
    std::array<std::uint16_t, 3> rgb{};
};

struct LightTable {
    std::uint16_t version{};
    std::array<std::uint16_t, 6> header_words{};  // meaning unknown; for display
    std::array<LightRecord, kRecordCount> records{};
    std::int8_t static_light_count{};             // +0x04 as signed 8-bit: lights a model keeps
    std::array<float, 3> ambient{};               // u16 at +0x0C, +0x0E, +0x10 as floats, unscaled
    std::array<float, 3> ambient_mask2{};         // u16 at +0x06, +0x08, +0x0A: ambient when mask == 2
};

// Which light list a selection fills: main needs mask bit 4, secondary bit 8.
enum class ListKind : std::uint8_t { main, secondary };

// Null when shorter than 0x920 bytes, the magic is not "LIG2", or an active
// record has a non-finite position, aux_w or falloff; extra bytes are ignored.
[[nodiscard]] std::optional<LightTable> read_light_table(std::span<const std::uint8_t> bytes) noexcept;
// The table at the first 4-aligned offset where read_light_table succeeds.
[[nodiscard]] std::optional<LightTable> find_light_table(std::span<const std::uint8_t> bytes) noexcept;

// Candidate: active, type 0 or 1 (colour_modifier plays no part), the list's mask
// bit set, and, with f = flags (secondary: bit 3 cleared), either f & 4 with mask & 0x10,
// or low = f without bit 2 allowed: 1 needs mask & 3, 2 mask & 2, 3 mask & 1.
[[nodiscard]] bool is_candidate(const LightRecord& record, unsigned mask, ListKind list) noexcept;
// Type 0: max(0, 1 - |position - query|^2 * falloff); type 1: 1.
[[nodiscard]] float score(const LightRecord& record, std::array<float, 3> query) noexcept;

struct SelectedLights {
    int count{};                                  // 0..4
    std::array<int, 4> index{-1, -1, -1, -1};     // record index per slot
    std::array<float, 4> score{};
    std::array<float, 16> lc{};                   // 4 rows of 4: colour
    std::array<float, 16> lv{};                   // 4 rows of 4: vector
};

// Candidates in record order enter slot 3 only when scoring strictly above it,
// then rise past every slot scoring <= theirs (a later equal score goes above).
// With single given and mask & 2, it is scored and put in slot 0, shifting the
// others down (slot 3 dropped). lc row: (r, g, b, falloff | 1 for type 1);
// r, g, b are multiplied by -1 when colour_modifier != 0 (single included).
// lv row: (position - query, aux_w | 0 for type 1). Unused rows zero, index -1.
[[nodiscard]] SelectedLights select_lights(const LightTable& table, std::array<float, 3> query,
                                           unsigned mask, ListKind list = ListKind::main,
                                           const LightRecord* single = nullptr) noexcept;

struct ModelRig {
    int count{};                                         // 0..3 lights
    std::array<std::array<float, 3>, 3> direction{};     // unit vectors
    std::array<std::array<float, 3>, 3> colour{};        // 0..255 units (128 = 1)
    std::array<float, 3> ambient{};                      // 0..255 units
};

// Uses the first min(lights.count, 3, max(limit, 0)) slots. Per slot: attenuation
// a = max(0, 1 - |lv.xyz|^2 * lv.w) when lv.w != 0, else 1; colour = lc.rgb * a
// (score and lc.w unused); direction = lv.xyz normalised (zero stays zero).
// Ambient is table.ambient_mask2 when mask == 2 exactly, else table.ambient.
[[nodiscard]] ModelRig model_rig(const LightTable& table, const SelectedLights& lights,
                                 unsigned mask, int limit = 3) noexcept;

struct StageRig {
    int count{};                                          // 0..4 lights
    std::array<std::array<float, 3>, 4> position{};       // light positions
    std::array<float, 4> falloff{};
    std::array<std::array<float, 3>, 4> colour{};         // per unit of facing
    std::array<float, 3> ambient{};                       // 0..255 units
};

// Uses the first min(lights.count, 4, max(limit, 0)) slots. Per slot: position =
// query + lv.xyz; falloff = lv.w; colour = lc.rgb * K, K the float with bits
// 0x3B808081 (about 1/255; lc.w unused).
// Ambient is table.ambient when mask == 1 exactly, else table.ambient_mask2.
[[nodiscard]] StageRig stage_rig(const LightTable& table, const SelectedLights& lights,
                                 std::array<float, 3> query, unsigned mask, int limit = 4) noexcept;

// Type 0 with aux_w > 0: 1 / sqrt(aux_w), where the light has faded to nothing;
// otherwise 0 (the light does not fade).
[[nodiscard]] float lit_reach(const LightRecord& record) noexcept;
// Ambient plus, per light, colour * max(dot(d, normal) * a, 0), d = light position -
// position (not normalised), a = clamp(1 - |d|^2 * falloff, 0, 1). Sum not clamped.
[[nodiscard]] std::array<float, 3> stage_light(const StageRig& rig, std::array<float, 3> position,
                                               std::array<float, 3> normal) noexcept;
// Ambient plus, per light, colour * max(dot(direction, normal), 0). Sum not clamped.
[[nodiscard]] std::array<float, 3> model_light(const ModelRig& rig, std::array<float, 3> normal) noexcept;

// The number of records that pass the candidate rules (no score applied).
[[nodiscard]] std::size_t candidate_count(const LightTable& table, unsigned mask, ListKind list) noexcept;
// One line: "LIG2: 9 of 48 lights (6 point, 3 directional; 2 dark; 3 static
// kept)" (dark: colour_modifier != 0; +0x04 is the static-light count, not a
// version; counts are over active records). Empty on allocation failure.
[[nodiscard]] std::string describe(const LightTable& table) noexcept;

}  // namespace dmcresource::game_lights
