#pragma once

// The game folder, the same for every shell. A shell walks its folder (paths,
// security-scoped URLs, Android documents) and gives each file's name, folder
// and its own handle; what the files are, which belong together and in what
// order they are listed is decided here.

#include <cstddef>
#include <cstdint>
#include <memory>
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
    int volume{-1};       // of volumes(): the file is inside it
    std::string inside;   // its path there, "GData.afs/st001.pac"
    std::uint64_t size{}; // known for a volume's files
};

// An NBZ volume among the files added.
struct LibraryVolume final {
    std::string name;
    std::string folder;
    std::string error;     // why it could not be read; empty: it was
    std::size_t files{};
    std::uint64_t bytes{};
    int number{-1};        // of DMC3-N.nbz
};

// A line of a list of files: what a shell shows and the handle it opens.
struct LibraryLine final {
    std::string title;
    std::string detail;
    std::string handle;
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

namespace volume { struct Volume; }

// NBZ volumes: a file named *.nbz whose handle is a path is opened as it is
// added (game_volume.h) and every file in it joins the library; the shell
// calls volume::fetch before it reads a handle. Where a name is in several
// places the game's own order holds: DMC3-N.nbz with the highest N, down to
// DMC3-0.nbz, as long as no number is missing; then loose files; then any
// other volume.
class GameLibrary final {
public:
    // How deep and how much a shell walks: one limit for all.
    static constexpr std::size_t max_depth = 4;
    static constexpr std::size_t max_files = 200'000;

    // False once max_files is reached: the walk can stop.
    bool add(std::string_view name, std::string_view folder, std::string_view handle);
    // A volume the shell opened itself (Android), or why it could not.
    bool add_volume(std::string_view name, std::string_view folder, const volume::Volume* opened, std::string_view error);
    [[nodiscard]] std::size_t size() const noexcept { return files_.size(); }
    [[nodiscard]] const std::vector<LibraryVolume>& volumes() const noexcept { return volumes_; }
    // One line a volume: how much is in it, or why the game or the Reader leaves it out.
    [[nodiscard]] std::vector<LibraryLine> volume_lines() const;
    // Every file whose name or path has all the words of `text` (all files for
    // none), by name, at most `limit`; `total`: how many there are.
    [[nodiscard]] std::vector<LibraryLine> search(std::string_view text, std::size_t limit, std::size_t* total = nullptr) const;
    // By name in any case; one in `near` first, else the game's order, else the first added. nullptr: none.
    [[nodiscard]] const LibraryFile* find(std::string_view name, std::string_view near = {}) const;
    // The .pac files of a group by name; a name found in several folders once.
    [[nodiscard]] std::vector<const LibraryFile*> group(LibraryGroup group) const;
    [[nodiscard]] std::vector<LibraryCompanion> companions(std::string_view opened, std::string_view near = {}) const;
    // `loaded`: the file names put on now, one a line (the DT body too).
    [[nodiscard]] std::vector<KitRow> kit(std::string_view opened, std::string_view near, std::string_view loaded) const;

private:
    [[nodiscard]] int rank(const LibraryFile& file) const noexcept;
    [[nodiscard]] const LibraryFile* best(const std::vector<std::size_t>& same, std::string_view near) const noexcept;
    // How many volumes the game reads in a folder: DMC3-0.nbz on, to the first missing.
    [[nodiscard]] int reached(std::string_view folder) const noexcept;
    void put(LibraryFile file);

    std::vector<LibraryVolume> volumes_;
    std::vector<LibraryFile> files_;
    std::unordered_map<std::string, std::vector<std::size_t>> by_name_;
};

}  // namespace dmcresource::spider
