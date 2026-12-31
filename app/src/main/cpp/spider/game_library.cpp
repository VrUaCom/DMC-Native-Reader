#include "dmcresource/spider/game_library.h"

#include <algorithm>
#include <array>

#include "dmcresource/motion/part_attachment.h"
#include "dmcresource/spider/game_volume.h"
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

std::string size_text(std::uint64_t bytes) {
    if (bytes < 1024U) return std::to_string(bytes) + " B";
    const char* unit = "KB";
    std::uint64_t tenths = bytes * 10U / 1024U;
    for (const char* next : {"MB", "GB"})
        if (tenths >= 10'240U) {
            tenths /= 1024U;
            unit = next;
        }
    return std::to_string(tenths / 10U) + (tenths < 100U ? "." + std::to_string(tenths % 10U) : "") + " " + unit;
}

// The last folders of a path or of a document's id: enough to tell two apart.
std::string folder_text(std::string_view folder) {
    std::size_t at = folder.size();
    for (int n = 0; n < 2 && at != std::string_view::npos && at > 0U; ++n) at = folder.find_last_of("/\\:", at - 1U);
    return std::string(at == std::string_view::npos ? folder : folder.substr(at + 1U));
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

void GameLibrary::put(LibraryFile file) {
    const std::string key = lowered(file.name);
    file.group = library_group(file.name);
    if (file.group == LibraryGroup::weapons) file.label = weapon_label(key);
    if (file.label.empty()) file.label = key.ends_with(".pac") ? key.substr(0, key.size() - 4U) : file.name;
    by_name_[key].push_back(files_.size());
    files_.push_back(std::move(file));
}

bool GameLibrary::add(std::string_view name, std::string_view folder, std::string_view handle) {
    if (files_.size() >= max_files) return false;
    // A volume's file already brought to the cache is known by its volume.
    if (name.empty() || volume::is_inside(handle)) return true;
    LibraryFile file;
    file.name = name;
    file.folder = folder;
    file.handle = handle;
    put(std::move(file));
    if (volume::is_volume(name) && handle.find("://") == std::string_view::npos) {
        std::string error;
        const auto opened = volume::open(handle, name, folder, &error);
        return add_volume(name, folder, opened.get(), error);
    }
    return files_.size() < max_files;
}

bool GameLibrary::add_volume(std::string_view name, std::string_view folder, const volume::Volume* opened, std::string_view error) {
    for (const LibraryVolume& other : volumes_)
        if (lowered(other.name) == lowered(name) && other.folder == folder) return files_.size() < max_files;  // walked twice
    const int index = static_cast<int>(volumes_.size());
    volumes_.push_back({std::string(name), std::string(folder), std::string(error), opened != nullptr ? opened->members.size() : 0U,
                        opened != nullptr ? opened->bytes : 0U, volume::game_number(name)});
    if (opened == nullptr) return files_.size() < max_files;
    for (const volume::Member& member : opened->members) {
        if (files_.size() >= max_files) return false;
        LibraryFile file;
        file.name = member.path.substr(member.path.rfind('/') + 1U);
        file.folder = folder;
        file.handle = volume::path_of(*opened, member);
        file.volume = index;
        file.inside = member.path;
        file.size = member.size;
        put(std::move(file));
    }
    return files_.size() < max_files;
}

int GameLibrary::reached(std::string_view folder) const noexcept {
    for (int number = 0;; ++number)
        if (std::ranges::none_of(volumes_, [&](const LibraryVolume& v) { return v.number == number && v.folder == folder; })) return number;
}

int GameLibrary::rank(const LibraryFile& file) const noexcept {
    if (file.volume < 0) return 1;
    const LibraryVolume& volume = volumes_[static_cast<std::size_t>(file.volume)];
    return volume.number >= 0 && volume.number < reached(volume.folder) ? 2 + volume.number : 0;
}

const LibraryFile* GameLibrary::best(const std::vector<std::size_t>& same, std::string_view near) const noexcept {
    const LibraryFile* out = nullptr;
    int most = -1;
    for (const std::size_t index : same) {
        const LibraryFile& file = files_[index];
        const int value = (same.size() > 1U ? rank(file) : 0) + (!near.empty() && file.folder == near ? 100'000 : 0);
        if (value <= most) continue;
        most = value;
        out = &file;
    }
    return out;
}

const LibraryFile* GameLibrary::find(std::string_view name, std::string_view near) const {
    const auto found = by_name_.find(lowered(name));
    const std::string home = volume::home(near);  // beside a volume's file is where the volume is
    if (!home.empty()) near = home;
    return found != by_name_.end() ? best(found->second, near) : nullptr;
}

std::vector<const LibraryFile*> GameLibrary::group(LibraryGroup group) const {
    std::vector<std::pair<std::string_view, const LibraryFile*>> found;
    for (const auto& [key, indices] : by_name_) {
        if (files_[indices.front()].group == group && key.ends_with(".pac")) found.emplace_back(key, best(indices, {}));
    }
    std::ranges::sort(found, {}, &std::pair<std::string_view, const LibraryFile*>::first);
    std::vector<const LibraryFile*> out;
    out.reserve(found.size());
    for (const auto& entry : found) out.push_back(entry.second);
    return out;
}

std::vector<LibraryLine> GameLibrary::volume_lines() const {
    std::vector<LibraryLine> out;
    for (const LibraryVolume& volume : volumes_) {
        std::string detail = volume.error;
        if (detail.empty()) {
            detail = std::to_string(volume.files) + (volume.files == 1U ? " file, " : " files, ") + size_text(volume.bytes);
            if (volume.number < 0) detail += "; the game does not look for this name";
            else if (const int first = reached(volume.folder); volume.number >= first)
                detail += "; the game does not read it: DMC3-" + std::to_string(first) + ".nbz is missing";
        }
        out.push_back({volume.name, std::move(detail), {}});
    }
    return out;
}

std::vector<LibraryLine> GameLibrary::search(std::string_view text, std::size_t limit, std::size_t* total) const {
    std::vector<std::string> words;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find(' ', at), text.size());
        if (end > at) words.push_back(lowered(text.substr(at, end - at)));
        at = end + 1U;
    }
    std::vector<std::pair<std::string_view, std::size_t>> found;
    for (const auto& [key, indices] : by_name_)
        for (const std::size_t index : indices) {
            const std::string whole = words.empty() ? std::string{} : key + "\n" + lowered(files_[index].inside) + "\n" + lowered(files_[index].label);
            if (std::ranges::all_of(words, [&](const std::string& word) { return whole.find(word) != std::string::npos; })) found.emplace_back(key, index);
        }
    std::ranges::sort(found);
    if (total != nullptr) *total = found.size();
    std::vector<LibraryLine> out;
    for (const auto& [key, index] : found) {
        if (out.size() >= limit) break;
        const LibraryFile& file = files_[index];
        std::string detail;
        if (file.volume >= 0) {
            const std::size_t slash = file.inside.rfind('/');
            detail = size_text(file.size) + ", " + volumes_[static_cast<std::size_t>(file.volume)].name +
                     (slash != std::string::npos ? ": " + file.inside.substr(0, slash) : std::string{});
        } else {
            detail = folder_text(file.folder);
        }
        const auto& same = by_name_.at(std::string(key));
        if (const LibraryFile* used = best(same, {}); same.size() > 1U && used != nullptr && used != &file && rank(*used) > rank(file))
            detail += used->volume >= 0 ? "; the game takes the one in " + volumes_[static_cast<std::size_t>(used->volume)].name : "; a loose file comes first";
        const std::string plain = lowered(file.name);
        out.push_back({file.label == plain || file.label + ".pac" == plain ? file.name : file.name + "  " + file.label, std::move(detail), file.handle});
    }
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
