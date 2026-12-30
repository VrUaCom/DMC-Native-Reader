#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

// Parts that hang on a body and still move by motions of their own: Beowulf's
// tail and wings, Arkham's second body, the flames of Geryon's horses, the
// core of Dullahan. Which motion pack each part's motion object plays, and
// which file of it, was read by running the classes of dmc3.exe
// (e454272e...) and noting every bind (0x140310980: object, joint count,
// file); docs/research/dmc3-action-effects-v200.md. Archive slots and
// indices only.
namespace dmcresource::motion {

struct OwnMotion final {
    std::string_view stem;      // "em030"
    std::uint32_t model_slot;   // the part's MOD / EFM
    std::uint32_t pack_slot;    // its motion pack; 0: the pack the body plays
    int index;                  // the file it repeats; -1: the body's index + `add`
    int add;
    bool listed{true};          // its files can also be picked by themselves
    std::uint32_t pack_add{};   // its pack is the body's pack + this
    int script{-1};             // the script slot that tells its file while an action plays
};

[[nodiscard]] std::span<const OwnMotion> own_motions() noexcept;
// Whether pack `pack_slot` of this archive moves a part of its own.
[[nodiscard]] bool is_own_motion_pack(std::string_view archive_name, std::uint32_t pack_slot) noexcept;
// The motion of the part whose model is `model_slot` while the body plays
// file `body_index` of pack `body_pack`.
struct OwnMotionFile final {
    std::uint32_t pack_slot{};
    std::uint32_t index{};
    bool repeats{};  // runs by its own clock, over and over
};
[[nodiscard]] std::optional<OwnMotionFile> own_motion_of(std::string_view archive_name, std::uint32_t model_slot,
                                                        int body_pack, int body_index) noexcept;
// The part whose files script `script_slot` tells; nullptr for a body's script.
[[nodiscard]] const OwnMotion* own_motion_by_script(std::string_view archive_name, int script_slot) noexcept;
// The archive slot in a part's name ("slot_0003.mod"), when it has one.
[[nodiscard]] std::optional<std::uint32_t> slot_in_name(std::string_view part_name) noexcept;

}  // namespace dmcresource::motion
