// The shell's own drawing: a 0x00RRGGBB buffer, rectangles, scaled pictures
// and 8x12 text (ASCII and Cyrillic; other characters from the core).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "dmc_reader.h"
#include "font_ascii.inl"
#include "font_cyrillic.inl"

namespace dmc_desktop {

struct Rect {
    int x{}, y{}, w{}, h{};
    [[nodiscard]] bool contains(int px, int py) const noexcept {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
    [[nodiscard]] bool operator==(const Rect&) const = default;
};

inline constexpr int kGlyphWidth = 8;
inline constexpr int kGlyphHeight = 12;

// Decodes one UTF-8 character; a broken byte is U+FFFD and one byte long.
inline char32_t next_char(std::string_view text, std::size_t* at) {
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned char first = byte(*at);
    int more = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : first >= 0xC0 ? 1 : 0;
    char32_t code = more == 3 ? first & 0x07U : more == 2 ? first & 0x0FU : more == 1 ? first & 0x1FU : first;
    if ((more == 0 && first >= 0x80U) || *at + static_cast<std::size_t>(more) >= text.size()) {
        ++*at;
        return U'\xFFFD';
    }
    for (int i = 1; i <= more; ++i) {
        const unsigned char next = byte(*at + static_cast<std::size_t>(i));
        if ((next & 0xC0U) != 0x80U) { ++*at; return U'\xFFFD'; }
        code = (code << 6U) | (next & 0x3FU);
    }
    *at += static_cast<std::size_t>(more) + 1U;
    return code;
}

// Characters this font has no glyph for, as ones it has ("" drops one).
inline const char* fallback_text(char32_t code) {
    switch (code) {
        case 0x00A0: return " ";
        case 0x00B0: return " deg";
        case 0x00B7: case 0x2022: return "\x7F";  // a centred dot, drawn below
        case 0x00B1: return "+/-";
        case 0x00BD: return "1/2";
        case 0x00D7: return "x";
        case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212: return "-";
        case 0x2018: case 0x2019: case 0x02BC: return "'";
        case 0x201C: case 0x201D: case 0x00AB: case 0x00BB: return "\"";
        case 0x2026: return "...";
        case 0x2190: return "<-";
        case 0x2192: return "->";
        case 0x203A: return ">";
        case 0x2713: case 0x2714: return "+";
        case 0x2715: case 0x2716: return "x";
        case 0xFE0E: case 0xFE0F: case 0x200D: return "";
        default: return code >= 0x2190 ? "" : "?";
    }
}

// The text as glyph indices: 32..126 ASCII, 127 the dot, 128.. Cyrillic; from
// kCoreGlyph on a character of the core's, a wide one with a 0 cell after it.
inline constexpr std::uint32_t kCoreGlyph = 0x10000U;
inline std::vector<std::uint32_t> glyphs_of(std::string_view text) {
    std::vector<std::uint32_t> out;
    out.reserve(text.size());
    for (std::size_t at = 0; at < text.size();) {
        const char32_t code = next_char(text, &at);
        if (code == U'\t') { out.push_back(32); out.push_back(32); continue; }
        if (code >= 32 && code < 127) { out.push_back(static_cast<std::uint8_t>(code)); continue; }
        if (code >= 0x400 && code < 0x460) { out.push_back(static_cast<std::uint8_t>(128 + code - 0x400)); continue; }
        if (code == 0x490 || code == 0x491) { out.push_back(static_cast<std::uint8_t>(128 + 96 + code - 0x490)); continue; }
        if (code == U'\n') { out.insert(out.end(), {32, 127, 32}); continue; }  // a line break in one line
        if (code < 32) continue;
        const std::string_view plain = fallback_text(code);
        bool wide = false;
        if ((plain.empty() || plain == "?") && dmc_text_glyph(static_cast<std::uint32_t>(code), 16, nullptr, &wide)) {
            out.push_back(kCoreGlyph + static_cast<std::uint32_t>(code));
            if (wide) out.push_back(0U);
            continue;
        }
        for (const char* c = fallback_text(code); *c != '\0'; ++c) out.push_back(static_cast<std::uint8_t>(*c));
    }
    return out;
}

inline int text_width(std::string_view text) { return static_cast<int>(glyphs_of(text).size()) * kGlyphWidth; }

class Canvas {
public:
    void resize(int width, int height) {
        width_ = std::max(1, width);
        height_ = std::max(1, height);
        pixels_.assign(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_), 0U);
        clip_ = {0, 0, width_, height_};
    }
    [[nodiscard]] int width() const noexcept { return width_; }
    [[nodiscard]] int height() const noexcept { return height_; }
    [[nodiscard]] const std::uint32_t* data() const noexcept { return pixels_.data(); }

    void clip(const Rect& r) {
        const int x0 = std::clamp(r.x, 0, width_), y0 = std::clamp(r.y, 0, height_);
        const int x1 = std::clamp(r.x + r.w, x0, width_), y1 = std::clamp(r.y + r.h, y0, height_);
        clip_ = {x0, y0, x1 - x0, y1 - y0};
    }
    void unclip() { clip_ = {0, 0, width_, height_}; }

    void fill(const Rect& r, std::uint32_t colour) {
        const int x0 = std::max(r.x, clip_.x), x1 = std::min(r.x + r.w, clip_.x + clip_.w);
        const int y0 = std::max(r.y, clip_.y), y1 = std::min(r.y + r.h, clip_.y + clip_.h);
        if (x1 <= x0) return;
        for (int y = y0; y < y1; ++y) std::fill(row(y) + x0, row(y) + x1, colour);
    }
    void outline(const Rect& r, std::uint32_t colour) {
        fill({r.x, r.y, r.w, 1}, colour);
        fill({r.x, r.y + r.h - 1, r.w, 1}, colour);
        fill({r.x, r.y, 1, r.h}, colour);
        fill({r.x + r.w - 1, r.y, 1, r.h}, colour);
    }
    void line(int x0, int y0, int x1, int y1, std::uint32_t colour) {
        const int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
        const int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
        // A line far outside (a core rounding slip) must not loop for long.
        if (dx > 65536 || -dy > 65536) return;
        for (int error = dx + dy;;) {
            if (clip_.contains(x0, y0)) row(y0)[x0] = colour;
            if (x0 == x1 && y0 == y1) break;
            const int twice = 2 * error;
            if (twice >= dy) { error += dy; x0 += sx; }
            if (twice <= dx) { error += dx; y0 += sy; }
        }
    }
    void dot(int cx, int cy, int radius, std::uint32_t colour) {
        for (int y = -radius; y <= radius; ++y)
            for (int x = -radius; x <= radius; ++x)
                if (x * x + y * y <= radius * radius && clip_.contains(cx + x, cy + y)) row(cy + y)[cx + x] = colour;
    }
    // One line of text cut to `max_width` pixels (0: not cut); returns its end.
    // `keep_end`: a name whose end tells it from its neighbours loses its start.
    int text(int x, int y, std::string_view words, std::uint32_t colour, int max_width = 0, bool keep_end = false) {
        auto glyphs = glyphs_of(words);
        const std::size_t room = max_width > 0 ? static_cast<std::size_t>(max_width / kGlyphWidth) : glyphs.size();
        if (glyphs.size() > room) {
            if (keep_end) {
                glyphs.erase(glyphs.begin(), glyphs.end() - static_cast<std::ptrdiff_t>(room));
                for (std::size_t i = 0; i < std::min<std::size_t>(room, 2U); ++i) glyphs[i] = '.';
            } else {
                glyphs.resize(room);
                for (std::size_t i = room > 2 ? room - 2 : 0; i < room; ++i) glyphs[i] = '.';
            }
        }
        for (const std::uint32_t glyph : glyphs) {
            draw_glyph(x, y, glyph, colour);
            x += kGlyphWidth;
        }
        return x;
    }
    void text_centred(const Rect& r, std::string_view words, std::uint32_t colour) {
        const int width = std::min(text_width(words), r.w);
        text(r.x + (r.w - width) / 2, r.y + (r.h - kGlyphHeight) / 2, words, colour, r.w);
    }
    // RGBA8 pixels scaled into `r` (nearest; the core has already filtered).
    void picture(const Rect& r, int source_width, int source_height, const std::uint8_t* rgba, bool blend = false) {
        if (r.w <= 0 || r.h <= 0 || source_width <= 0 || source_height <= 0 || rgba == nullptr) return;
        const int x0 = std::max(r.x, clip_.x), x1 = std::min(r.x + r.w, clip_.x + clip_.w);
        const int y0 = std::max(r.y, clip_.y), y1 = std::min(r.y + r.h, clip_.y + clip_.h);
        if (x1 <= x0) return;
        // Which source pixel each column takes: the same on every row.
        columns_.resize(static_cast<std::size_t>(x1 - x0));
        for (int x = x0; x < x1; ++x)
            columns_[static_cast<std::size_t>(x - x0)] = static_cast<std::uint32_t>(static_cast<std::int64_t>(x - r.x) * source_width / r.w * 4);
        for (int y = y0; y < y1; ++y) {
            const auto sy = static_cast<std::int64_t>(y - r.y) * source_height / r.h;
            const std::uint8_t* from = rgba + sy * source_width * 4;
            std::uint32_t* to = row(y);
            for (int x = x0; x < x1; ++x) {
                const std::uint8_t* p = from + columns_[static_cast<std::size_t>(x - x0)];
                if (!blend || p[3] == 255U) {
                    to[x] = (std::uint32_t{p[0]} << 16U) | (std::uint32_t{p[1]} << 8U) | p[2];
                } else {
                    const std::uint32_t a = p[3], under = to[x];
                    const auto mix = [&](std::uint32_t top, std::uint32_t shift) {
                        return ((top * a + ((under >> shift) & 255U) * (255U - a)) / 255U) << shift;
                    };
                    to[x] = mix(p[0], 16U) | mix(p[1], 8U) | mix(p[2], 0U);
                }
            }
        }
    }

private:
    [[nodiscard]] std::uint32_t* row(int y) noexcept {
        return pixels_.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width_);
    }
    void draw_glyph(int x, int y, std::uint32_t glyph, std::uint32_t colour) {
        if (glyph == 0U) return;  // the second cell of a wide one
        if (glyph >= kCoreGlyph) {
            constexpr int kSide = 16;
            std::uint8_t dots[kSide * kSide];
            if (!dmc_text_glyph(glyph - kCoreGlyph, kSide, dots, nullptr)) return;
            for (int r = 0; r < kSide; ++r)
                for (int c = 0; c < kSide; ++c)
                    if (dots[r * kSide + c] != 0U && clip_.contains(x + c, y + r - 3)) row(y + r - 3)[x + c] = colour;
            return;
        }
        if (glyph == 127) return fill({x + 3, y + 5, 2, 2}, colour);
        const std::uint8_t* bits = glyph >= 128 ? kFontCyrillic8x12[std::min<std::uint32_t>(glyph - 128U, 97U)]
                                                : kFont8x12[std::clamp<std::uint32_t>(glyph, 32U, 126U) - 32U];
        for (int r = 0; r < kGlyphHeight; ++r)
            for (int c = 0; c < kGlyphWidth; ++c)
                if (((bits[r] >> (7 - c)) & 1) != 0 && clip_.contains(x + c, y + r)) row(y + r)[x + c] = colour;
    }

    int width_{}, height_{};
    Rect clip_{};
    std::vector<std::uint32_t> pixels_, columns_;
};

}  // namespace dmc_desktop
