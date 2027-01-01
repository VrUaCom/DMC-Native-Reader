#pragma once

// What every byte of an open file is: the file's parts by their places, each
// with a name and what it holds, and the bytes themselves. What nobody has
// explained stands as unexplained, never under a guessed name. Read only.

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "dmcresource/dmc_resource.h"

namespace dmcresource {
struct Session;
}

namespace dmcresource::file_map {

enum class What : std::uint8_t {
    Known,    // it has a name here
    Kept,     // it has a place in the format, but nothing is known to read it
    Zeros,    // only zero bytes between two parts
    Unknown,  // bytes no part claims
};

// How the values of a list stand in the file, to read the one under a byte.
enum class Row : std::uint8_t { None, Float3, Float4, Uv, Bytes4, Words, Colour, Key2, Key3 };

struct Part final {
    std::uint64_t at{};
    std::uint64_t size{};
    std::string name;
    std::string value;
    What what{What::Known};
    Row row{Row::None};
    int parent{-1};
    std::vector<int> inside;  // by place
};

struct Map final {
    std::uint64_t size{};
    std::vector<Part> parts;  // 0: the whole file
    std::uint64_t known{}, kept{}, zeros{}, unknown{};  // bytes, together `size`
    // The smallest part at a byte; `listed`: the smallest one with parts in it.
    [[nodiscard]] int part_at(std::uint64_t at, bool listed = false) const noexcept;
};

// Empty (no parts) when the session's bytes are not at hand: a scene put
// together from several files.
[[nodiscard]] std::span<const std::uint8_t> bytes_of(const Session& session) noexcept;
[[nodiscard]] Map make(const Session& session);
[[nodiscard]] Map make(Format format, std::span<const std::uint8_t> bytes, std::string_view name);

// "00000040  4D 4F 44 20 ...  MOD ." rows of `per_row` bytes from `at`.
[[nodiscard]] std::string dump(std::span<const std::uint8_t> bytes, std::uint64_t at, int rows, int per_row);
// What stands at a byte: its parts from the file down, its value when it is in
// a list, and the bytes read as numbers.
[[nodiscard]] std::string at_words(const Map& map, std::span<const std::uint8_t> bytes, std::uint64_t at);

// Where the next `wanted` stands from `from` on, or the size when nowhere.
// "0x1A0" and "@416" are places; "4D 4F 44" bytes; "1.5f" and "300i" a number
// in four bytes, "300w" in two; anything else text as it is.
struct Found final {
    std::uint64_t at{};
    bool found{};
    std::string as;  // what was looked for, in words
};
[[nodiscard]] Found find(std::span<const std::uint8_t> bytes, std::string_view wanted, std::uint64_t from);

// One screen of it: the bytes from a place, and the parts of the part there.
struct Line final {
    std::string title, detail;
    std::uint64_t at{};
    int part{};
};
struct Page final {
    std::uint64_t size{}, at{}, back{}, next{};  // back / next: the pages beside it
    int part{};
    int up{-1};         // the part above this one, -1 at the file
    std::string title;  // "Object 3 > Mesh 0"
    std::string about;
    std::string bytes;
    std::vector<Line> lines;
};
// `part` -1: the one at `at`; -2 - n: part n, from its start.
[[nodiscard]] Page page(const Map& map, std::span<const std::uint8_t> bytes, std::uint64_t at, int part, int rows, int per_row);

// For the shells: a page as its words, in this order: title, about, bytes,
// size, at, back, next, part, up; then title, detail, at, part of each line.
// Empty when the session's bytes are not at hand.
[[nodiscard]] std::vector<std::string> page_words(const Session* session, std::uint64_t at, int part, int rows, int per_row);
// What was looked for and how it went, in words, then its place ("" when it is
// nowhere). From the start again when it is not after `from`.
[[nodiscard]] std::vector<std::string> find_words(const Session* session, std::string_view wanted, std::uint64_t from);
// The map of the open file as text.
[[nodiscard]] std::string session_text(const Session* session);

// The whole map as text, a part a line.
[[nodiscard]] std::string text(const Map& map);

}  // namespace dmcresource::file_map
