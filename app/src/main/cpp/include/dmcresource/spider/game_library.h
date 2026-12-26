#pragma once

// The game folder, the same for every shell. A shell walks its folder (paths,
// security-scoped URLs, Android documents) and gives each file's name, folder
// and its own handle; what the files are, which belong together and in what
// order they are listed is decided here.

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dmcresource::spider {

enum class LibraryGroup : int { characters, enemies, weapons, stages, cutscenes, other, count };

struct LibraryFile final {
    std::string name;    // as the shell spelled it
    std::string label;   // "pl000", or a weapon's name where the core knows it
    std::string folder;  // the shell's, compared only
    std::string handle;  // the shell's, returned only
    LibraryGroup group{LibraryGroup::other};
};

// An archive that comes with an opened one. Roles: "weapon", "motions", "dt"
// (motion::character_kit), "effects", "config", "sounds"
// (stage_markers::stage_archives) and "common" (static_effect.pac, every file).
struct LibraryCompanion final {
    std::string role;
    std::string file;
    std::string label;
    bool start{};        // added as the file opens
    std::string handle;  // empty: not in the library
};

// One PAC of an opened character's kit, in the order a menu lists them.
struct KitRow final {
    std::string title;  // the group: "Weapons", "Motions by weapon", "Devil Trigger"
    LibraryCompanion pac;
    bool dt{};  // takes the body's place instead of joining it
    bool on{};  // among what is loaded: a tap takes it off
};

[[nodiscard]] LibraryGroup library_group(std::string_view file_name) noexcept;
[[nodiscard]] std::string_view library_group_title(LibraryGroup group) noexcept;

class GameLibrary final {
public:
    // How deep and how much a shell walks: one limit for all.
    static constexpr std::size_t max_depth = 4;
    static constexpr std::size_t max_files = 40'000;

    // False once max_files is reached: the walk can stop.
    bool add(std::string_view name, std::string_view folder, std::string_view handle);
    [[nodiscard]] std::size_t size() const noexcept { return files_.size(); }
    // By name in any case; one in `near` first, else the first added. nullptr: none.
    [[nodiscard]] const LibraryFile* find(std::string_view name, std::string_view near = {}) const;
    // The .pac files of a group by name; a name found in several folders once.
    [[nodiscard]] std::vector<const LibraryFile*> group(LibraryGroup group) const;
    [[nodiscard]] std::vector<LibraryCompanion> companions(std::string_view opened, std::string_view near = {}) const;
    // `loaded`: the file names put on now, one a line (the DT body too).
    [[nodiscard]] std::vector<KitRow> kit(std::string_view opened, std::string_view near, std::string_view loaded) const;

private:
    std::vector<LibraryFile> files_;
    std::unordered_map<std::string, std::vector<std::size_t>> by_name_;
};

}  // namespace dmcresource::spider
