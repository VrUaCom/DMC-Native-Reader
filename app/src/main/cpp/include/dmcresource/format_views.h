#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "dmcresource/known_fields.h"
#include "dmcresource/collision_shapes.h"
#include "dmcresource/effect_bank.h"
#include "dmcresource/image_preview.h"
#include "dmcresource/inspection_document.h"
#include "dmcresource/motion/cloth_chain.h"
#include "dmcresource/motion/motion_script.h"
#include "dmcresource/motion/uv_scroll.h"

// Stand-alone 2D views of files that have no mesh or pixels of their own. Each
// view draws what the file holds with the same ports the 3D playback uses:
//   TSC  - U/V offset of every scroll record over 240 game frames (step_scroll)
//          plus a scrolled checker strip per record;
//   CLT  - every chain block as its bone list (node + axis), gravity and wind
//          arrows and the solver parameters;
//   motion script - banks (pl000_00_N) with script counts, played MOT ids,
//          wait blocks and the weapon attach states each bank uses;
//   binary - byte profile of an unknown payload: entropy strip per block, byte
//          histogram, printable strings, candidate offset tables, hex dump.
namespace dmcresource::views {

inline constexpr int kViewWidth = 1080;
inline constexpr int kViewHeight = 1440;

[[nodiscard]] ImagePreview render_tsc_view(const std::vector<motion::ScrollRecord>& records);
[[nodiscard]] ImagePreview render_clt_view(const std::vector<motion::ClothParams>& blocks);
[[nodiscard]] ImagePreview render_motion_script_view(const motion::MotionScriptFile& file);

// Collision shapes in bone space: front (X/Y) and side (Z/Y) projections,
// spheres as circles, capsules as two circles joined, boxes as their
// rotated outline; each labelled with its record index.
[[nodiscard]] ImagePreview render_collision_view(const std::vector<collision::Shape>& shapes);

// Sprite animation (effect kind A): the texture (when the bank holds it) with
// every frame rectangle numbered, and the frames in a row. `texture` may be
// nullptr (frames drawn as outlines on the texture's pixel grid).
[[nodiscard]] ImagePreview render_sprite_view(const effect_bank::SpriteAnimation& animation,
                                              std::uint32_t record_id, const ImagePreview* texture);

// FXBANK effect-record views recovered from the runtime consumers. T keeps its
// decoded DDS view, A keeps render_sprite_view, and M uses the ordinary model
// renderer. This view covers the remaining registered effect kinds so a PNST
// gallery never has to represent them as empty black tiles. E may receive its
// resolved T texture and optional A animation from the owning bank.
[[nodiscard]] ImagePreview render_effect_record_view(
    const effect_bank::Record& record,
    const ImagePreview* texture = nullptr,
    const effect_bank::SpriteAnimation* animation = nullptr);

// Cleaner Visual-mode projection. It intentionally uses only confirmed runtime
// links/fields; missing linked previews stay explicit instead of being guessed.
struct EffectLinkedVisual final {
    char kind{};
    std::uint32_t id{};
    std::array<float, 3> translation{};
    std::array<float, 3> rotation_degrees{};
    std::array<float, 3> scale{1.0F, 1.0F, 1.0F};
    const ImagePreview* preview{};
};

[[nodiscard]] ImagePreview render_effect_visual_view(
    const effect_bank::Record& record,
    const ImagePreview* texture = nullptr,
    const effect_bank::SpriteAnimation* animation = nullptr,
    std::span<const EffectLinkedVisual> linked = {});

// Attack index: every entry (id, target mask, bone, shape).
[[nodiscard]] ImagePreview render_attack_index_view(const std::vector<collision::AttackEntry>& entries);

// Pictures of number files (modules/format_charts.cpp); every value also
// stands in Info as text.
// Rows of numbers, a bar per value within its column; NaN: no number there.
struct NumberTable final {
    std::string title;
    std::string note;
    std::vector<std::string> columns;
    std::vector<std::vector<float>> rows;
};
[[nodiscard]] ImagePreview render_number_table(const NumberTable& table);

// Camera flights from above, a panel each: the way of the eye, where it looks,
// and the line of sight at every point. Straight lines join the points.
[[nodiscard]] ImagePreview render_camera_paths(const std::vector<known_fields::CameraPath>& paths);

// A sound bank's sounds as long as they play.
struct SoundSpan final {
    std::uint32_t offset{}, bytes{}, rate{};
    [[nodiscard]] double seconds() const noexcept { return rate == 0U ? 0.0 : bytes / 16U * 28.0 / rate; }  // SPU ADPCM
};
[[nodiscard]] ImagePreview render_sound_bank_view(const std::vector<SoundSpan>& sounds);

// Clips on the cutscene's timeline; a rumble list also as its two motors'
// strength (LMotorSt -> LMotorEd, SMotorSt -> SMotorEd).
struct ClipSpan final {
    float from{}, to{};
    std::string label;
    bool motors{};
    std::array<float, 4> motor{};  // large start, large end, small start, small end
};
[[nodiscard]] ImagePreview render_clips_view(const std::vector<ClipSpan>& clips);

struct BinaryProfile final {
    std::size_t size{};
    double entropy{};           // bits per byte over the whole file
    double zero_ratio{};
    double printable_ratio{};
    std::vector<std::string> strings;       // printable runs >= 5 chars (first 32)
    std::vector<std::size_t> string_offsets;
    std::string fourcc;                     // first four bytes when printable
    std::uint32_t u32_0{}, u32_4{}, u32_8{}, u32_12{};
    // Leading u32 run that looks like an ascending offset table (< size).
    std::size_t offset_table_entries{};
    // Aligned u32 words that read as ordinary float32 values (|v| in
    // [1e-4, 1e5]) among the non-zero words.
    double float_ratio{};
    // Record stride guess: the step (4..512) at which non-zero bytes repeat
    // best inside the first 64 KiB; 0 when nothing repeats.
    std::size_t stride{};
    double stride_score{};
    std::vector<float> block_entropy;       // per block of `block_size`
    std::size_t block_size{};
    std::vector<std::uint32_t> histogram;   // 256 bins
};

[[nodiscard]] BinaryProfile profile_binary(std::span<const std::uint8_t> bytes);

// Adds the profile to an inspection document (root properties + a
// "Strings" child).
void append_binary_inspection(InspectionDocument& inspection, const BinaryProfile& profile);

[[nodiscard]] ImagePreview render_binary_view(const InspectionDocument& inspection,
                                              std::string_view detail,
                                              const BinaryProfile& profile,
                                              std::span<const std::uint8_t> bytes);

}  // namespace dmcresource::views
