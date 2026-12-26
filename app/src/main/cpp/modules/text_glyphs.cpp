#include "dmcresource/text_glyphs.h"

#include <algorithm>
#include <span>
#include <vector>

#include "dmcresource/slot_inflate.h"
#include "dmcresource/text_utf8.h"

namespace dmcresource::text {
namespace {

#include "../third_party/noto_text/text_glyphs.inl"

constexpr std::size_t kGlyphBytes = 50U, kTrails = 0xFDU - 0x40U, kLeads = 60U;

// The table as it was packed: count, codes in order, pictures, Shift-JIS.
struct Table final {
    std::vector<std::uint8_t> bytes;
    std::size_t count{};

    Table() {
        std::vector<std::uint8_t> packed;
        packed.reserve(kPackedSize);
        for (std::size_t i = 0; i < kPackedSize; ++i) packed.push_back(static_cast<std::uint8_t>(kPacked[i / 8U] >> (8U * (i % 8U))));
        auto out = slot_inflate::inflate_zlib(packed, kUnpackedSize);
        if (!out || out->size() != kUnpackedSize) return;
        bytes = std::move(*out);
        count = word(0);
        if (2U + count * (2U + kGlyphBytes) + kLeads * kTrails * 2U != bytes.size()) bytes.clear(), count = 0U;
    }
    [[nodiscard]] std::uint16_t word(std::size_t at) const noexcept { return static_cast<std::uint16_t>(bytes[at] | (bytes[at + 1U] << 8U)); }
    [[nodiscard]] const std::uint8_t* find(char32_t code) const noexcept {
        std::size_t low = 0U, high = count;
        while (low < high) {
            const std::size_t middle = (low + high) / 2U;
            if (word(2U + middle * 2U) < code) low = middle + 1U;
            else high = middle;
        }
        return low < count && word(2U + low * 2U) == code ? bytes.data() + 2U + count * 2U + low * kGlyphBytes : nullptr;
    }
    // 0: no such pair.
    [[nodiscard]] char32_t shift_jis(unsigned lead, unsigned trail) const noexcept {
        if (trail < 0x40U || trail > 0xFCU) return 0U;
        const unsigned row = lead < 0xA0U ? lead - 0x81U : lead - 0xE0U + 31U;
        return row < kLeads ? word(2U + count * (2U + kGlyphBytes) + (row * kTrails + trail - 0x40U) * 2U) : 0U;
    }
};
// Null when there is no memory for it: the texts keep their boxes.
const Table* table() noexcept {
    static const Table* const held = []() -> const Table* {
        try {
            static const Table one;
            return one.count != 0U ? &one : nullptr;
        } catch (...) { return nullptr; }
    }();
    return held;
}

[[nodiscard]] constexpr bool is_lead(unsigned c) noexcept { return (c >= 0x81U && c <= 0x9FU) || (c >= 0xE0U && c <= 0xFCU); }
[[nodiscard]] constexpr bool is_half_kana(char32_t c) noexcept { return c >= 0xFF61U && c < 0xFFA0U; }

}  // namespace

void append_utf8(std::string* out, char32_t code) {
    const auto put = [out](char32_t v) { out->push_back(static_cast<char>(v)); };
    if (code < 0x80U) return put(code);
    if (code < 0x800U) return put(0xC0U | (code >> 6U)), put(0x80U | (code & 0x3FU));
    if (code < 0x10000U) return put(0xE0U | (code >> 12U)), put(0x80U | ((code >> 6U) & 0x3FU)), put(0x80U | (code & 0x3FU));
    put(0xF0U | (code >> 18U)), put(0x80U | ((code >> 12U) & 0x3FU)), put(0x80U | ((code >> 6U) & 0x3FU)), put(0x80U | (code & 0x3FU));
}

bool looks_like_shift_jis(std::string_view s) {
    const auto* const t = table();
    if (t == nullptr) return false;
    std::size_t pairs = 0U, kana = 0U, single = 0U;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80U) continue;
        if (c >= 0xA1U && c <= 0xDFU) { ++single; continue; }  // half-width kana
        if (!is_lead(c) || i + 1U >= s.size() || t->shift_jis(c, static_cast<unsigned char>(s[i + 1U])) == 0U) return false;
        ++pairs;
        if (c <= 0x83U) ++kana;
        ++i;
    }
    // Windows-1252 has no letter at 0x81..0x83, where the kana are.
    return pairs > 0U && kana * 8U >= pairs && single <= pairs;
}

std::string from_shift_jis(std::string_view s) {
    const auto* const t = table();
    std::string out;
    out.reserve(s.size() * 2U);
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80U) { out.push_back(s[i]); continue; }
        if (c >= 0xA1U && c <= 0xDFU) { append_utf8(&out, 0xFF61U + c - 0xA1U); continue; }
        const char32_t code = t != nullptr && is_lead(c) && i + 1U < s.size() ? t->shift_jis(c, static_cast<unsigned char>(s[i + 1U])) : 0U;
        append_utf8(&out, code != 0U ? code : 0xFFFDU);
        if (code != 0U) ++i;
    }
    return out;
}

// 0x80..0x9F as the code page has them.
std::string from_1252(std::string_view s) {
    static constexpr std::uint16_t kHigh[32] = {
        0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
        0x2039, 0x0152, 0x008D, 0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
        0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178};
    std::string out;
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        append_utf8(&out, c >= 0x80U && c < 0xA0U ? kHigh[c - 0x80U] : c);
    }
    return out;
}

std::string to_utf8(std::string_view s) {
    if (is_utf8(s)) return std::string{s};
    return looks_like_shift_jis(s) ? from_shift_jis(s) : from_1252(s);
}

char32_t next(std::string_view s, std::size_t* at) noexcept {
    const auto first = static_cast<unsigned char>(s[*at]);
    const std::size_t n = first < 0x80U ? 1U : (first >> 5U) == 6U ? 2U : (first >> 4U) == 14U ? 3U : (first >> 3U) == 30U ? 4U : 0U;
    if (n == 0U || *at + n > s.size() || !is_utf8(s.substr(*at, n))) return ++*at, U'\xFFFD';
    char32_t code = n == 1U ? first : first & (0xFFU >> (n + 1U));
    for (std::size_t k = 1; k < n; ++k) code = (code << 6U) | (static_cast<unsigned char>(s[*at + k]) & 0x3FU);
    *at += n;
    return code;
}

Glyph glyph(char32_t code) noexcept {
    if (code < 0xA0U || code > 0xFFFFU) return {};
    const auto* const t = table();
    return {t != nullptr ? t->find(code) : nullptr, code >= 0x2000U && !is_half_kana(code)};
}

bool dot_at(const Glyph& g, int side, int x, int y) noexcept {
    if (g.bits == nullptr || side <= 0 || x < 0 || y < 0 || x >= side || y >= side) return false;
    if (side >= kGlyphSide) return dot(g, x * kGlyphSide / side, y * kGlyphSide / side);
    // Smaller: on where its dots cover two fifths of the pixel.
    int covered = 0;
    const auto shared = [side](int from, int at) {  // of pixel `at` and source dot `from`, in 1 / (20 side)
        return std::max(0, std::min((at + 1) * kGlyphSide, (from + 1) * side) - std::max(at * kGlyphSide, from * side));
    };
    for (int sy = y * kGlyphSide / side; sy < kGlyphSide && sy * side < (y + 1) * kGlyphSide; ++sy)
        for (int sx = x * kGlyphSide / side; sx < kGlyphSide && sx * side < (x + 1) * kGlyphSide; ++sx)
            if (dot(g, sx, sy)) covered += shared(sx, x) * shared(sy, y);
    return covered * 5 >= kGlyphSide * kGlyphSide * 2;
}

std::size_t cells(std::string_view s) noexcept {
    std::size_t out = 0U;
    for (std::size_t at = 0U; at < s.size();) out += glyph(next(s, &at)).wide ? 2U : 1U;
    return out;
}

std::size_t prefix(std::string_view s, std::size_t room) noexcept {
    std::size_t at = 0U, used = 0U;
    while (at < s.size()) {
        const std::size_t before = at;
        used += glyph(next(s, &at)).wide ? 2U : 1U;
        if (used > room && before > 0U) return before;
    }
    return at;
}

}  // namespace dmcresource::text
