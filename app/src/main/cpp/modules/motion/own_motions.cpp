#include "dmcresource/motion/own_motions.h"

#include <array>
#include <cctype>

namespace dmcresource::motion {
namespace {

constexpr std::array<OwnMotion, 10> kOwn{{
    {"em012", 3U, 0U, -1, 10},  // Dullahan's core: files 10.. of the body's pack
    {"em029", 13U, 15U, -1, 0},  // the carriage behind Geryon
    {"em029", 17U, 19U, 0, 0},  // the horses' flames
    {"em029", 21U, 23U, 0, 0},
    {"em029", 25U, 27U, 0, 0},
    {"em029", 29U, 31U, 0, 0},
    {"em030", 3U, 4U, 0, 0},   // Beowulf's tail
    {"em030", 5U, 6U, 0, 0},   // and wings
    {"em032", 2U, 4U, -1, 0},  // Arkham's second body: the body's file, its own pack
    {"em035", 25U, 37U, -1, 0, false},  // Vergil's second blade
}};

[[nodiscard]] bool has_stem(std::string_view name, std::string_view stem) noexcept {
    for (std::size_t start = 0U; start + stem.size() <= name.size(); ++start) {
        std::size_t i = 0U;
        while (i < stem.size() && std::tolower(static_cast<unsigned char>(name[start + i])) == stem[i]) ++i;
        if (i == stem.size()) return true;
    }
    return false;
}

}  // namespace

std::span<const OwnMotion> own_motions() noexcept { return kOwn; }

bool is_own_motion_pack(std::string_view archive_name, std::uint32_t pack_slot) noexcept {
    for (const auto& own : kOwn) {
        if (own.pack_slot != 0U && own.pack_slot == pack_slot && own.listed && has_stem(archive_name, own.stem)) return true;
    }
    return false;
}

std::optional<OwnMotionFile> own_motion_of(std::string_view archive_name, std::uint32_t model_slot, int body_pack,
                                           int body_index) noexcept {
    for (const auto& own : kOwn) {
        if (own.model_slot != model_slot || !has_stem(archive_name, own.stem)) continue;
        // One of the part's own files is played by itself.
        if (own.pack_slot != 0U && body_pack == static_cast<int>(own.pack_slot) && body_index >= 0) {
            return OwnMotionFile{own.pack_slot, static_cast<std::uint32_t>(body_index), false};
        }
        if (own.index >= 0) return OwnMotionFile{own.pack_slot, static_cast<std::uint32_t>(own.index), true};
        if (body_index < 0 || (own.pack_slot == 0U && body_pack < 0)) return std::nullopt;
        return OwnMotionFile{own.pack_slot != 0U ? own.pack_slot : static_cast<std::uint32_t>(body_pack),
                             static_cast<std::uint32_t>(body_index + own.add), false};
    }
    return std::nullopt;
}

std::optional<std::uint32_t> slot_in_name(std::string_view part_name) noexcept {
    constexpr std::string_view kMark = "slot_";
    const auto at = part_name.rfind(kMark);
    if (at == std::string_view::npos) return std::nullopt;
    std::uint32_t slot = 0U;
    std::size_t digits = 0U;
    for (std::size_t i = at + kMark.size(); i < part_name.size() && digits < 6U; ++i, ++digits) {
        if (part_name[i] < '0' || part_name[i] > '9') break;
        slot = slot * 10U + static_cast<std::uint32_t>(part_name[i] - '0');
    }
    if (digits == 0U) return std::nullopt;
    return slot;
}

}  // namespace dmcresource::motion
