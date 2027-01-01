#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "dmcresource/inspection_document.h"

namespace dmcresource::effect_bank {
struct Record;
}

// Files that are only numbers at fixed places: what is known of each place.
// A place without a name is shown as its number and never guessed at.
namespace dmcresource::known_fields {

enum class As : std::uint8_t {
    Float,    // f32
    Whole,    // u32
    Byte,     // u8
    Half,     // u16
    Colour,   // u8 R, G, B, A
    Objects,  // u8[128]: one value for each object id 0x80..0xFF
};

struct Field final {
    std::uint16_t at{};
    As as{As::Float};
    std::string_view name;
    std::string_view unit;
    EvidenceLevel evidence{EvidenceLevel::ExeConfirmed};
};

// "300 units  (+0x84)"; empty when the file ends before it.
[[nodiscard]] std::string value_text(std::span<const std::uint8_t> bytes, const Field& field);
void add(InspectionNode& node, std::span<const std::uint8_t> bytes, std::span<const Field> fields);

// ---- the player's settings (player archive slot 9) ------------------------
// 224 numbers from the first byte on. The file has no tag: what used to be
// taken for one, "ff&A", is its first number, 10.4, as the speed upwards of
// the first knock-down. The same bytes for every character and costume.
// A number without a field is one that nothing in the game reads.
inline constexpr std::size_t kPlayerSettings = 224U;
[[nodiscard]] std::span<const Field> player_settings() noexcept;

// ---- the settings of the moves (player archive slot 11) -------------------
// Dante's has 448 numbers, Vergil's is his own with 168; the same place means
// different things in the two. Empty for a file that is neither.
struct MoveSettings final {
    std::string_view owner;
    std::size_t numbers{};
    std::span<const Field> fields;
};
[[nodiscard]] MoveSettings move_settings(std::span<const std::uint8_t> bytes) noexcept;

// ---- screen effects (the sections of SEF) ---------------------------------
// The game copies each kind's values field by field (0x14031F050).
struct ScreenEffect final {
    std::string_view name;     // empty: no such kind
    std::string_view meaning;
    std::size_t least{};       // bytes; the last one is the draw group
    std::span<const Field> fields;
};
[[nodiscard]] ScreenEffect screen_effect(std::uint32_t kind) noexcept;

// ---- effect records -------------------------------------------------------
// E and G field by field, P and V in words; nothing for the other kinds.
void add_effect_record(InspectionNode& node, const effect_bank::Record& record);
// The named places of an E or G record.
[[nodiscard]] std::vector<std::span<const Field>> effect_record_fields(char kind, std::span<const std::uint8_t> bytes);

// ---- DCA: the camera flights of a stage -----------------------------------
// Header 0x10, records 0x410 (0x140056540 picks one, 0x140056640 plays it):
// 32 points of the eye, 32 of the place it looks at, an angle of view and a
// roll for each, then how many are used and how long the flight is. A smooth
// curve goes through the points.
struct CameraPath final {
    std::vector<std::array<float, 3>> eye, target;
    std::vector<float> view_degrees, roll_degrees;
    std::int32_t frames{};
};
[[nodiscard]] std::optional<std::vector<CameraPath>> camera_paths(std::span<const std::uint8_t> bytes);

// ---- SPUMAPDT: the sound memory of the console ----------------------------
// u32 count at +8, then `count` maps of 16 region sizes from +0x10; the
// regions lie one after another (0x140339D80).
inline constexpr std::size_t kSoundRegions = 16U;
inline constexpr std::uint32_t kFirstSoundRegion = 0x5020U;
[[nodiscard]] std::vector<std::array<std::uint32_t, kSoundRegions>> sound_memory_maps(std::span<const std::uint8_t> bytes);

}  // namespace dmcresource::known_fields
