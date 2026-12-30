#include "dmcresource/spider/qr_code.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <optional>
#include <utility>

namespace dmcresource::spider::qr {
namespace {

// Error correction M: data words, correction words per block, blocks, and
// where the version's one extra alignment pattern stands (0: none).
struct Version final { int data, correction, blocks, alignment; };
constexpr std::array<Version, 6> kVersions{{{16, 10, 1, 0}, {28, 16, 1, 18}, {44, 26, 1, 22}, {64, 18, 2, 26}, {86, 24, 2, 30}, {108, 16, 4, 34}}};

constexpr std::uint8_t multiply(std::uint8_t a, std::uint8_t b) noexcept {
    int out = 0;
    for (int bit = 7; bit >= 0; --bit) {
        out = (out << 1) ^ ((out >> 7) * 0x11D);
        out ^= ((b >> bit) & 1) * a;
    }
    return static_cast<std::uint8_t>(out);
}

std::vector<std::uint8_t> correction_of(const std::uint8_t* data, int count, int degree) {
    std::vector<std::uint8_t> divisor(static_cast<std::size_t>(degree), 0U);
    divisor.back() = 1U;
    std::uint8_t root = 1U;
    for (int i = 0; i < degree; ++i) {
        for (std::size_t j = 0; j < divisor.size(); ++j) {
            divisor[j] = multiply(divisor[j], root);
            if (j + 1U < divisor.size()) divisor[j] ^= divisor[j + 1U];
        }
        root = multiply(root, 2U);
    }
    std::vector<std::uint8_t> rest(static_cast<std::size_t>(degree), 0U);
    for (int i = 0; i < count; ++i) {
        const auto factor = static_cast<std::uint8_t>(data[i] ^ rest.front());
        rest.erase(rest.begin());
        rest.push_back(0U);
        for (std::size_t j = 0; j < rest.size(); ++j) rest[j] ^= multiply(divisor[j], factor);
    }
    return rest;
}

class Drawing final {
public:
    Drawing(int version, const Version& kind) : side_(version * 4 + 17), cells_(static_cast<std::size_t>(side_ * side_)), fixed_(cells_.size()) {
        for (int i = 0; i < side_; ++i) {
            fix(6, i, i % 2 == 0);
            fix(i, 6, i % 2 == 0);
        }
        finder(3, 3);
        finder(side_ - 4, 3);
        finder(3, side_ - 4);
        if (kind.alignment != 0)
            for (int y = -2; y <= 2; ++y)
                for (int x = -2; x <= 2; ++x)
                    fix(kind.alignment + x, kind.alignment + y, std::max(std::abs(x), std::abs(y)) != 1);
        format(0);
    }

    void words(const std::vector<std::uint8_t>& all) {
        std::size_t at = 0;
        for (int right = side_ - 1; right >= 1; right -= 2) {
            if (right == 6) right = 5;
            for (int step = 0; step < side_; ++step)
                for (int j = 0; j < 2; ++j) {
                    const int x = right - j;
                    const int y = ((right + 1) & 2) == 0 ? side_ - 1 - step : step;
                    if (fixed_[index(x, y)] != 0U || at >= all.size() * 8U) continue;
                    cells_[index(x, y)] = static_cast<std::uint8_t>((all[at >> 3U] >> (7U - (at & 7U))) & 1U);
                    ++at;
                }
        }
    }

    void mask(int which) {
        for (int y = 0; y < side_; ++y)
            for (int x = 0; x < side_; ++x) {
                if (fixed_[index(x, y)] != 0U) continue;
                bool flip = false;
                switch (which) {
                    case 0: flip = (x + y) % 2 == 0; break;
                    case 1: flip = y % 2 == 0; break;
                    case 2: flip = x % 3 == 0; break;
                    case 3: flip = (x + y) % 3 == 0; break;
                    case 4: flip = (x / 3 + y / 2) % 2 == 0; break;
                    case 5: flip = x * y % 2 + x * y % 3 == 0; break;
                    case 6: flip = (x * y % 2 + x * y % 3) % 2 == 0; break;
                    default: flip = ((x + y) % 2 + x * y % 3) % 2 == 0; break;
                }
                if (flip) cells_[index(x, y)] ^= 1U;
            }
    }

    // Error correction M is 00; the mask's number, then a BCH code of ten bits.
    void format(int which) {
        int rest = which;
        for (int i = 0; i < 10; ++i) rest = (rest << 1) ^ ((rest >> 9) * 0x537);
        const int bits = ((which << 10) | rest) ^ 0x5412;
        const auto bit = [bits](int i) { return ((bits >> i) & 1) != 0; };
        for (int i = 0; i <= 5; ++i) fix(8, i, bit(i));
        fix(8, 7, bit(6));
        fix(8, 8, bit(7));
        fix(7, 8, bit(8));
        for (int i = 9; i < 15; ++i) fix(14 - i, 8, bit(i));
        for (int i = 0; i < 8; ++i) fix(side_ - 1 - i, 8, bit(i));
        for (int i = 8; i < 15; ++i) fix(8, side_ - 15 + i, bit(i));
        fix(8, side_ - 8, true);
    }

    // How hard the picture is to read: runs, squares, finder look-alikes, balance.
    [[nodiscard]] long penalty() const {
        long score = 0, dark = 0;
        for (int turn = 0; turn < 2; ++turn)
            for (int a = 0; a < side_; ++a) {
                int run = 0;
                std::uint8_t colour = 2U;
                unsigned last = 0U;
                for (int b = 0; b < side_; ++b) {
                    const std::uint8_t cell = turn == 0 ? cells_[index(b, a)] : cells_[index(a, b)];
                    run = cell == colour ? run + 1 : 1;
                    colour = cell;
                    if (run == 5) score += 3;
                    else if (run > 5) ++score;
                    last = ((last << 1U) | cell) & 0x7FFU;
                    if (b >= 10 && (last == 0x05DU || last == 0x5D0U)) score += 40;
                }
            }
        for (int y = 0; y < side_; ++y)
            for (int x = 0; x < side_; ++x) {
                const std::uint8_t cell = cells_[index(x, y)];
                dark += cell;
                if (x + 1 < side_ && y + 1 < side_ && cell == cells_[index(x + 1, y)] && cell == cells_[index(x, y + 1)] &&
                    cell == cells_[index(x + 1, y + 1)]) score += 3;
            }
        const long total = static_cast<long>(side_) * side_;
        return score + (std::labs(dark * 20L - total * 10L) / total) * 10L;
    }

    [[nodiscard]] Code done() && { return {side_, std::move(cells_)}; }

private:
    [[nodiscard]] std::size_t index(int x, int y) const noexcept { return static_cast<std::size_t>(y * side_ + x); }
    void fix(int x, int y, bool dark) {
        cells_[index(x, y)] = dark ? 1U : 0U;
        fixed_[index(x, y)] = 1U;
    }
    void finder(int cx, int cy) {
        for (int y = -4; y <= 4; ++y)
            for (int x = -4; x <= 4; ++x) {
                const int far = std::max(std::abs(x), std::abs(y));
                if (cx + x >= 0 && cy + y >= 0 && cx + x < side_ && cy + y < side_) fix(cx + x, cy + y, far != 2 && far != 4);
            }
    }
    int side_;
    std::vector<std::uint8_t> cells_, fixed_;
};

}  // namespace

Code encode(std::string_view text) {
    for (std::size_t v = 0; v < kVersions.size(); ++v) {
        const Version& kind = kVersions[v];
        const auto room = static_cast<std::size_t>(kind.data);
        if (text.size() + 2U > room) continue;
        // Mode 0100, the length in eight bits, the bytes, 0000: whole words
        // shifted by four bits. Then the two filler words.
        std::vector<std::uint8_t> data{static_cast<std::uint8_t>(0x40U | (text.size() >> 4U))};
        std::uint8_t low = static_cast<std::uint8_t>(text.size() & 0xFU);
        for (const char c : text) {
            const auto byte = static_cast<std::uint8_t>(c);
            data.push_back(static_cast<std::uint8_t>((low << 4U) | (byte >> 4U)));
            low = byte & 0xFU;
        }
        data.push_back(static_cast<std::uint8_t>(low << 4U));
        for (std::uint8_t filler = 0xECU; data.size() < room; filler ^= 0xECU ^ 0x11U) data.push_back(filler);

        const int part = kind.data / kind.blocks;
        std::vector<std::uint8_t> all;
        std::vector<std::vector<std::uint8_t>> correction;
        for (int b = 0; b < kind.blocks; ++b) correction.push_back(correction_of(data.data() + b * part, part, kind.correction));
        for (int i = 0; i < part; ++i)
            for (int b = 0; b < kind.blocks; ++b) all.push_back(data[static_cast<std::size_t>(b * part + i)]);
        for (int i = 0; i < kind.correction; ++i)
            for (const auto& block : correction) all.push_back(block[static_cast<std::size_t>(i)]);

        Drawing plain(static_cast<int>(v) + 1, kind);
        plain.words(all);
        std::optional<Drawing> best;
        long least = 0;
        for (int which = 0; which < 8; ++which) {
            Drawing tried = plain;
            tried.mask(which);
            tried.format(which);
            const long score = tried.penalty();
            if (!best || score < least) {
                best = std::move(tried);
                least = score;
            }
        }
        return std::move(*best).done();
    }
    return {};
}

std::vector<std::uint8_t> picture(const Code& code, int scale, int* pixels) {
    if (pixels != nullptr) *pixels = 0;
    if (code.side <= 0 || scale < 1 || scale > 64) return {};
    const int side = (code.side + 8) * scale;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(side) * static_cast<std::size_t>(side) * 4U, 0xFFU);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x)
            if (code.at(x / scale - 4, y / scale - 4)) {
                auto* at = out.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(side) + static_cast<std::size_t>(x)) * 4U;
                at[0] = at[1] = at[2] = 0U;
            }
    if (pixels != nullptr) *pixels = side;
    return out;
}

}  // namespace dmcresource::spider::qr
