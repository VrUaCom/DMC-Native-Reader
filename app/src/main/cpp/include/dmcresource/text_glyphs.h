#pragma once

// The game's texts beyond ASCII: their bytes as UTF-8 (the Japanese tables are
// Shift-JIS, the others UTF-8 or Windows-1252), and a picture of each character
// for the views and shells that draw text themselves (third_party/noto_text).

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace dmcresource::text {

void append_utf8(std::string* out, char32_t code);

// Whether bytes that are not UTF-8 read as Japanese Shift-JIS: all of them
// whole characters of it, some of them kana or Japanese punctuation.
[[nodiscard]] bool looks_like_shift_jis(std::string_view s);
[[nodiscard]] std::string from_shift_jis(std::string_view s);
[[nodiscard]] std::string from_1252(std::string_view s);
// Whichever of the three it is.
[[nodiscard]] std::string to_utf8(std::string_view s);

// The character at `*at`, which moves past it; a broken byte is U+FFFD.
[[nodiscard]] char32_t next(std::string_view s, std::size_t* at) noexcept;

// Its picture: 20 rows of 20 bits, most significant first, no gaps (50 bytes).
struct Glyph final {
    const std::uint8_t* bits{};  // null: none
    bool wide{};                 // takes two cells of a fixed-width text
};
inline constexpr int kGlyphSide = 20;
[[nodiscard]] Glyph glyph(char32_t code) noexcept;
[[nodiscard]] constexpr bool dot(const Glyph& g, int x, int y) noexcept {
    const int i = y * kGlyphSide + x;
    return ((g.bits[i >> 3] >> (7 - (i & 7))) & 1) != 0;
}
// Whether the picture drawn `side` pixels high has a dot at (x, y).
[[nodiscard]] bool dot_at(const Glyph& g, int side, int x, int y) noexcept;

// Cells a text takes: two for a wide character, one for the others.
[[nodiscard]] std::size_t cells(std::string_view s) noexcept;
// The bytes of `s` that fit in `room` cells (one character at least).
[[nodiscard]] std::size_t prefix(std::string_view s, std::size_t room) noexcept;

}  // namespace dmcresource::text
