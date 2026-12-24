// Text for a shell is UTF-8 or it is made so: Android's JNI stops the app
// on anything else.
#include "dmcresource/text_utf8.h"

#include "dmcresource/messages.h"
#include "dmcresource/plain_text.h"
#include "dmcresource/raster_card.h"
#include "dmcresource/text_glyphs.h"

#include <cassert>
#include <string>

namespace text = dmcresource::text;

static_assert(text::is_utf8("plain.mod"));
static_assert(text::is_utf8("\xD0\xB0\xD0\xBD\xD1\x96"));          // Cyrillic
static_assert(text::is_utf8("\xE6\xAD\xA9\xE3\x81\x8F"));          // Japanese
static_assert(text::is_utf8("\xF0\x9F\x8E\xA5"));                  // a 4-byte character
static_assert(!text::is_utf8("\xD0"));                             // cut in half
static_assert(!text::is_utf8("a\x80z"));                           // a stray continuation
static_assert(!text::is_utf8("\xC0\xAF"));                         // overlong
static_assert(!text::is_utf8("\xED\xA0\x80"));                     // a surrogate
static_assert(!text::is_utf8("\xF4\x90\x80\x80"));                 // past U+10FFFF
static_assert(text::utf8_character("\xE6\xAD\xA9", 0) == 3U);
static_assert(text::utf8_character("abc", 5) == 0U);

// The game's Japanese texts are Shift-JIS, its western ones may be Windows-1252.
void encodings() {
    const std::string japanese{"\x83\x8D\x81\x5B\x83\x68 \x8E\xAF\x95\xCA"};  // "ロード 識別"
    assert(text::looks_like_shift_jis(japanese));
    assert(text::to_utf8(japanese) == "\xE3\x83\xAD\xE3\x83\xBC\xE3\x83\x89 \xE8\xAD\x98\xE5\x88\xA5");
    const std::string french{"d\xE9truit, \xE9t\xE9"};
    assert(!text::looks_like_shift_jis(french) && text::to_utf8(french) == "d\xC3\xA9truit, \xC3\xA9t\xC3\xA9");
    assert(text::to_utf8("plain") == "plain");

    // A message of kanji alone is read as the rest of its table is.
    const std::string table = "; \x83\x81\r\n# Msg 00001\r\n\t\"\x83\x8D\x81\x5B\x83\x68\"\r\n# End\r\n# Msg 00002\r\n\t\"\x8E\xAF\x95\xCA\"\r\n# End\r\n# AllEnd\r\n";
    const auto parsed = dmcresource::messages::parse_table("x_msg_jpn.txt", {reinterpret_cast<const std::uint8_t*>(table.data()), table.size()});
    assert(parsed && parsed->messages.at(2).pages.at(0).lines.at(0).text == "\xE8\xAD\x98\xE5\x88\xA5");
    const std::string note = "; \x83\x8D\x81\x5B\x83\x68\r\nload.txt\r\n";
    const auto lines = dmcresource::plain_text::lines({reinterpret_cast<const std::uint8_t*>(note.data()), note.size()}, 10U);
    assert(lines.size() == 2U && lines[0] == "; \xE3\x83\xAD\xE3\x83\xBC\xE3\x83\x89");
}

// Characters beyond ASCII are drawn; a wide one takes two cells.
void glyphs() {
    assert(text::glyph(U'\x8B58').bits != nullptr && text::glyph(U'\x8B58').wide);
    assert(text::glyph(U'\x00E9').bits != nullptr && !text::glyph(U'\x00E9').wide);
    assert(text::glyph(U'\x0407').bits != nullptr && text::glyph(U'\xAC00').bits == nullptr && text::glyph(U'A').bits == nullptr);
    const std::string mixed = "a\xE8\xAD\x98z";
    assert(text::cells(mixed) == 4U && text::prefix(mixed, 2U) == 1U && text::prefix(mixed, 3U) == 4U && text::prefix(mixed, 9U) == 5U);
    assert(text::prefix("\xE8\xAD\x98", 1U) == 3U);  // never nothing
    for (const int scale : {1, 2, 3, 4}) {
        dmcresource::raster::Canvas canvas{200, 60};
        assert(canvas.text(0, 4, mixed, dmcresource::raster::kLabel, scale) == 24 * scale);
        const auto image = canvas.take();
        std::size_t lit = 0U;
        for (int y = 0; y < 60; ++y)
            for (int x = 6 * scale; x < 18 * scale; ++x) lit += image.rgba8[static_cast<std::size_t>(y * 200 + x) * 4U] > 100U ? 1U : 0U;
        assert(lit > static_cast<std::size_t>(10 * scale * scale));
    }
}

int main() {
    encodings();
    glyphs();
    assert(text::as_utf8("plain.mod") == "plain.mod");
    assert(text::as_utf8("\xD0\xB0\xD0") == "\xD0\xB0?");
    assert(text::as_utf8("a\xFF\xFEz") == "a??z");
    assert(text::as_utf8("\xE6\xAD") == "??");
    assert(text::is_utf8(text::as_utf8(std::string("\x80\x81\xE6\xAD\xA9\xF8", 6))));
    return 0;
}
