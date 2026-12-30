#include "dmcresource/spider/game_library.h"

#include <algorithm>
#include <array>

#include "dmcresource/motion/part_attachment.h"
#include "dmcresource/stage_markers.h"
#include "dmcresource/stage_room.h"

namespace dmcresource::spider {
namespace {

constexpr std::string_view kCommonEffects = "static_effect.pac";

std::string lowered(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

constexpr bool digit(char c) noexcept { return c >= '0' && c <= '9'; }

// Takes one or more digits off the front.
bool take_number(std::string_view& text) noexcept {
    std::size_t count = 0;
    while (count < text.size() && digit(text[count])) ++count;
    text.remove_prefix(count);
    return count > 0;
}

// `stem` is `prefix` and three digits: the main archive, not one of its companions.
bool numbered(std::string_view stem, std::string_view prefix) noexcept {
    return stem.size() == prefix.size() + 3U && stem.starts_with(prefix) &&
           std::all_of(stem.begin() + static_cast<std::ptrdiff_t>(prefix.size()), stem.end(), digit);
}

// mNN_cNN, mNN_sNN, mNN_vNN, mNN_bNN and their _movie archives.
bool cutscene(std::string_view stem) noexcept {
    if (!stem.starts_with('m')) return false;
    stem.remove_prefix(1);
    if (!take_number(stem) || stem.size() < 3U || stem[0] != '_' || std::string_view{"csvb"}.find(stem[1]) == std::string_view::npos) return false;
    stem.remove_prefix(2);
    return take_number(stem) && (stem.empty() || stem.starts_with('_'));
}

// The weapons' names, from the kits that list them.
std::string weapon_label(const std::string& name) {
    for (const char* character : {"pl000.pac", "pl021.pac"})
        for (const auto& entry : motion::character_kit(character))
            if (entry.kind == "weapon" && entry.file == name) return entry.label;
    return {};
}

}  // namespace

LibraryGroup library_group(std::string_view file_name) noexcept {
    constexpr std::string_view suffix = ".pac";
    if (file_name.size() <= suffix.size() || file_name.size() > 64U) return LibraryGroup::other;
    std::array<char, 64> buffer{};
    std::transform(file_name.begin(), file_name.end(), buffer.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    std::string_view name{buffer.data(), file_name.size()};
    if (!name.ends_with(suffix)) return LibraryGroup::other;
    const std::string_view stem = name.substr(0, name.size() - suffix.size());
    if (numbered(stem, "pl")) return LibraryGroup::characters;
    if (numbered(stem, "em")) return LibraryGroup::enemies;
    if (numbered(stem, "st")) return LibraryGroup::stages;
    if (stem.starts_with("plwp_")) return LibraryGroup::weapons;
    return cutscene(stem) ? LibraryGroup::cutscenes : LibraryGroup::other;
}

std::string_view library_group_title(LibraryGroup group) noexcept {
    switch (group) {
        case LibraryGroup::characters: return "Characters";
        case LibraryGroup::enemies: return "Enemies and bosses";
        case LibraryGroup::weapons: return "Weapons";
        case LibraryGroup::stages: return "Stages";
        case LibraryGroup::cutscenes: return "Cutscenes";
        case LibraryGroup::other: return "Other archives";
        case LibraryGroup::count: break;
    }
    return {};
}

bool GameLibrary::add(std::string_view name, std::string_view folder, std::string_view handle) {
    if (files_.size() >= max_files) return false;
    if (name.empty()) return true;
    const std::string key = lowered(name);
    LibraryFile file{std::string(name), {}, std::string(folder), std::string(handle), library_group(name)};
    if (file.group == LibraryGroup::weapons) file.label = weapon_label(key);
    if (file.label.empty()) file.label = key.ends_with(".pac") ? key.substr(0, key.size() - 4U) : std::string(name);
    by_name_[key].push_back(files_.size());
    files_.push_back(std::move(file));
    return files_.size() < max_files;
}

const LibraryFile* GameLibrary::find(std::string_view name, std::string_view near) const {
    const auto found = by_name_.find(lowered(name));
    if (found == by_name_.end()) return nullptr;
    if (!near.empty())
        for (const std::size_t index : found->second)
            if (files_[index].folder == near) return &files_[index];
    return &files_[found->second.front()];
}

std::vector<const LibraryFile*> GameLibrary::group(LibraryGroup group) const {
    std::vector<std::pair<std::string_view, const LibraryFile*>> found;
    for (const auto& [key, indices] : by_name_) {
        const LibraryFile& file = files_[indices.front()];
        if (file.group == group && key.ends_with(".pac")) found.emplace_back(key, &file);
    }
    std::ranges::sort(found, {}, &std::pair<std::string_view, const LibraryFile*>::first);
    std::vector<const LibraryFile*> out;
    out.reserve(found.size());
    for (const auto& entry : found) out.push_back(entry.second);
    return out;
}

std::vector<LibraryCompanion> GameLibrary::companions(std::string_view opened, std::string_view near) const {
    std::vector<LibraryCompanion> out;
    const auto want = [&](std::string role, std::string file, std::string label, bool start) {
        if (file.empty()) return;
        const LibraryFile* found = find(file, near);
        out.push_back({std::move(role), std::move(file), std::move(label), start, found != nullptr ? found->handle : std::string{}});
    };
    for (auto& entry : motion::character_kit(opened)) want(entry.kind, entry.file, entry.label, entry.start && entry.kind != "dt");
    if (library_group(opened) == LibraryGroup::stages) {
        if (const auto stage = stage_markers::stage_archives(opened)) {
            want("effects", stage->effects, "Stage effects", true);
            want("config", stage->config, "Stage config", true);
            want("sounds", stage->sounds, "Stage sounds", true);
        }
    }
    if (const auto lender = stage_room::effect_lender(opened); !lender.empty()) want("lender", std::string(lender), "Effects this enemy borrows", true);
    if (lowered(opened) != kCommonEffects) want("common", std::string(kCommonEffects), "Common effects", true);
    return out;
}

std::vector<KitRow> GameLibrary::kit(std::string_view opened, std::string_view near, std::string_view loaded) const {
    std::vector<std::string> names;
    while (!loaded.empty()) {
        const std::size_t end = loaded.find('\n');
        names.push_back(lowered(loaded.substr(0, end)));
        loaded = end == std::string_view::npos ? std::string_view{} : loaded.substr(end + 1U);
    }
    const auto with = companions(opened, near);
    std::vector<KitRow> out;
    for (const auto& [role, title] : {std::pair{"weapon", "Weapons"}, {"motions", "Motions by weapon"}, {"dt", "Devil Trigger"}})
        for (const auto& pac : with)
            if (pac.role == role)
                out.push_back({title, pac, pac.role == "dt", std::ranges::find(names, lowered(pac.file)) != names.end()});
    return out;
}

}  // namespace dmcresource::spider
