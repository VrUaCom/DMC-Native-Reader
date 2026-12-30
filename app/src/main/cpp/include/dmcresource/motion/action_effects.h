#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "dmcresource/motion/effect_runtime.h"

// The effects a character's actions start, for Dante and every enemy class but the sin family
// (enemy_effects.h) and Lady (motion_player.cpp). Nothing in the archives
// names them: each class's own code starts them. Those classes were run
// outside this repository (dmc3.exe e454272e..., the class, its action script,
// its models and the spawn API as they are) through millions of game frames
// and each start was noted: the action and its motion frame, the effect, and the model
// part and joint it is put on. Only what recurs is kept
// (docs/research/dmc3-action-effects-v200.md says how); archive slots,
// numbers, frames and joints only.
namespace dmcresource::motion {

struct ActionEffect final {
    std::string_view stem;        // "em035"
    std::string_view owner;       // the class: "CEm035"
    std::uint8_t script_slot{};   // the archive's action script
    std::uint8_t bank{};
    std::uint8_t action{};
    std::uint16_t frame{};        // motion frame it starts at
    std::uint16_t every{};        // started again every so many frames (0: once) ...
    std::uint16_t until{};        // ... up to this one
    char kind{};
    std::uint16_t id{};
    std::string_view file;        // the added archive that holds the model ("plwp_sword"); empty: the same archive
    std::uint8_t part_slot{};     // the model it is put on (archive slot; kWhereItStands: none)
    std::uint8_t joint{};
    bool follows{};               // stays with the joint; else left where it starts
    std::uint8_t mode{};          // 0 the joint's matrix, 1 its place only, 2 its turn only, 3 without its scale
    std::uint8_t choice{};        // the game picks one of `choices` that share a start
    std::uint8_t choices{};       // (0: always)
    std::int16_t offset{-1};      // index into action_effect_offsets, -1 none
};

// Effects that do not come from the enemy's own bank come from the common one
// (static_effect.pac), kept under this resource slot.
inline constexpr std::uint32_t kCommonEffectSlot = 0xFFFFU;
// Put where the enemy stands, on the ground, not on a joint.
inline constexpr std::uint8_t kWhereItStands = 0xFFU;
inline constexpr std::uint8_t kActionEffectActor = 0x30U;

[[nodiscard]] std::span<const ActionEffect> action_effects() noexcept;
// Row-vector matrix put before the joint's.
[[nodiscard]] std::span<const std::array<float, 12>> action_effect_offsets() noexcept;
// The rows of one archive (one class of it when `owner` is not empty).
[[nodiscard]] std::span<const ActionEffect> action_effects_of(std::string_view archive_name) noexcept;

// The motion frame an action of the archive's own script begins at when its
// class, not the script, says so (Dante's follow-up blows share one long
// motion); 0 when nothing is known.
[[nodiscard]] std::uint16_t action_start_frame(std::string_view archive_name, std::uint32_t script_slot,
                                               std::size_t bank, std::size_t action) noexcept;

[[nodiscard]] bool action_effects_match(const dmcresource::Session* session) noexcept;
// One binding per row whose effect is loaded; the row is the actor state.
[[nodiscard]] bool install_action_effects(dmcresource::Session* session);
void action_effects_step(dmcresource::Session* session, float frame) noexcept;
void action_effects_reset(dmcresource::Session* session) noexcept;

}  // namespace dmcresource::motion
