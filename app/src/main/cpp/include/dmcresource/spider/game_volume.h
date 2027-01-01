#pragma once

// The game's NBZ volumes (ZIP archives), read in place. Opening one reads its
// directory only; a file inside is read when it is asked for, into the shell's
// cache folder, and from there on it is a file like any other. The volume is
// never written to.
//
// A file inside has a path of its own under the cache folder
// ("<cache>/nbz-<id>/GData.afs/st001.pac") before it is there: `fetch` brings
// it. <id> changes with the volume, so another volume's bytes are never shown.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace dmcresource::spider::volume {

struct Member final {
    std::string path;  // as the volume spells it, with '/'
    std::string safe;  // the same as a file name every system takes; no two alike
    std::uint32_t crc{}, stored{}, size{}, header{};
    std::uint16_t method{}, flags{};
};

struct Volume final {
    std::string name;    // "DMC3-0.nbz"
    std::string folder;  // the shell's
    std::string id;      // "nbz-…"
    std::vector<Member> members;  // files only
    std::uint64_t bytes{};        // of the volume
};

[[nodiscard]] bool is_volume(std::string_view file_name) noexcept;
// N of DMC3-N.nbz, a volume the game itself looks for; -1 for any other name.
[[nodiscard]] int game_number(std::string_view file_name) noexcept;

// Where files are brought to; the shell's own cache folder.
void set_cache(std::string_view folder);

// Reads the directory of the volume, or gives the one read before when the
// file is still the same. nullptr with the reason in `why`.
[[nodiscard]] std::shared_ptr<const Volume> open(std::string_view path, std::string_view name, std::string_view folder, std::string* why);
// The same for an open descriptor (Android documents); it is duplicated.
[[nodiscard]] std::shared_ptr<const Volume> open_descriptor(int descriptor, std::string_view name, std::string_view folder, std::string* why);

[[nodiscard]] std::string path_of(const Volume& volume, const Member& member);
// Whether `path` is one of a volume's files (there or not), and of which.
[[nodiscard]] bool is_inside(std::string_view path) noexcept;
// The folder its volume is in, for a file or folder inside one; else empty.
[[nodiscard]] std::string home(std::string_view path);
struct Origin final {
    std::string volume, folder, member;  // empty: no such file
};
[[nodiscard]] Origin origin(std::string_view path);

// Brings the file `path` names, checked against the volume's CRC-32. True as
// well when `path` is no volume's file: there is nothing to bring.
[[nodiscard]] bool fetch(std::string_view path, std::string* why);

// The bytes of the file `path` names, checked the same way, kept nowhere.
[[nodiscard]] bool read(std::string_view path, std::vector<std::uint8_t>* out, std::string* why);

// Reads the file `path` names and compares its checksum, keeping nothing.
[[nodiscard]] bool verify(std::string_view path, std::string* why);

// Tests: how much the cache keeps; the files used longest ago go first.
void set_budget(std::uint64_t bytes) noexcept;

}  // namespace dmcresource::spider::volume
