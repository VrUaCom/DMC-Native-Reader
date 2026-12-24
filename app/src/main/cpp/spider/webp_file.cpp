// A lossless WebP picture (RFC 9649, "WebP Lossless Bitstream"): green taken
// off red and blue, each pixel predicted from its neighbours, runs copied, the
// rest in prefix codes. No meta codes and no colour cache: a reader needs
// neither, and the file is still smaller than its PNG.
#include "dmcresource/spider/camera_files.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <functional>
#include <queue>
#include <string_view>
#include <utility>

namespace dmcresource::spider {
namespace {

class Bits final {
public:
    void put(std::uint32_t value, int count) {
        held_ |= static_cast<std::uint64_t>(value) << used_;
        used_ += count;
        while (used_ >= 8) {
            bytes.push_back(static_cast<std::uint8_t>(held_));
            held_ >>= 8;
            used_ -= 8;
        }
    }
    void finish() {
        if (used_ > 0) put(0U, 8 - used_);
    }
    std::vector<std::uint8_t> bytes;

private:
    std::uint64_t held_{};
    int used_{};
};

struct Code final {
    std::vector<std::uint8_t> length;
    std::vector<std::uint16_t> bits;  // first bit of the code lowest
    void put(Bits& out, std::size_t symbol) const { out.put(bits[symbol], length[symbol]); }
};

// Huffman lengths of at most `limit` bits: rare symbols are counted as less
// rare until the tree is flat enough.
Code make_code(const std::vector<std::uint32_t>& counts, int limit) {
    Code code{std::vector<std::uint8_t>(counts.size()), std::vector<std::uint16_t>(counts.size())};
    std::vector<std::size_t> used;
    for (std::size_t s = 0; s < counts.size(); ++s) if (counts[s] != 0U) used.push_back(s);
    if (used.size() < 2U) return code;  // written as a single symbol, no bits
    for (std::uint64_t least = 1;; least *= 2U) {
        using Node = std::pair<std::uint64_t, std::size_t>;
        std::priority_queue<Node, std::vector<Node>, std::greater<>> open;
        std::vector<std::size_t> parent(used.size() * 2U - 1U);
        for (std::size_t i = 0; i < used.size(); ++i) open.emplace(std::max<std::uint64_t>(counts[used[i]], least), i);
        for (std::size_t next = used.size(); next < parent.size(); ++next) {
            const Node a = open.top(); open.pop();
            const Node b = open.top(); open.pop();
            parent[a.second] = parent[b.second] = next;
            open.emplace(a.first + b.first, next);
        }
        std::vector<int> depth(parent.size());
        int deepest = 0;
        for (std::size_t n = parent.size() - 1U; n-- > 0U;) deepest = std::max(deepest, depth[n] = depth[parent[n]] + 1);
        if (deepest > limit) continue;
        for (std::size_t i = 0; i < used.size(); ++i) code.length[used[i]] = static_cast<std::uint8_t>(depth[i]);
        break;
    }
    std::array<std::uint32_t, 17> next{};
    for (const auto l : code.length) if (l != 0U) ++next[l + 1U];
    for (std::size_t l = 1; l < next.size(); ++l) next[l] = l == 1U ? 0U : (next[l - 1U] + next[l]) << 1U;
    // next[l] is now the first code of length l.
    for (std::size_t s = 0; s < code.length.size(); ++s) {
        const int l = code.length[s];
        if (l == 0) continue;
        const std::uint32_t value = next[static_cast<std::size_t>(l)]++;
        std::uint32_t turned = 0;
        for (int b = 0; b < l; ++b) turned |= (value >> b & 1U) << (l - 1 - b);
        code.bits[s] = static_cast<std::uint16_t>(turned);
    }
    return code;
}

// The code's lengths into the file; the code to write symbols with.
Code write_code(Bits& out, const std::vector<std::uint32_t>& counts) {
    std::vector<std::size_t> used;
    for (std::size_t s = 0; s < counts.size() && used.size() < 3U; ++s) if (counts[s] != 0U) used.push_back(s);
    if (used.empty()) used.push_back(0U);
    Code code = make_code(counts, 15);
    if (used.size() <= 2U && used.back() < 256U) {
        out.put(1U, 1);
        out.put(static_cast<std::uint32_t>(used.size() - 1U), 1);
        out.put(1U, 1);
        for (const auto s : used) out.put(static_cast<std::uint32_t>(s), 8);
        return code;
    }
    // Lengths as symbols: 0..15, 17 = 3..10 zeros, 18 = 11..138 zeros.
    struct Token final { std::uint8_t symbol, extra; };
    std::vector<Token> tokens;
    for (std::size_t s = 0; s < code.length.size();) {
        std::size_t run = 0;
        while (s + run < code.length.size() && code.length[s + run] == 0U && run < 138U) ++run;
        if (run >= 11U) tokens.push_back({18U, static_cast<std::uint8_t>(run - 11U)});
        else if (run >= 3U) tokens.push_back({17U, static_cast<std::uint8_t>(run - 3U)});
        else {
            tokens.push_back({code.length[s], 0U});
            run = 1U;
        }
        s += run;
    }
    std::vector<std::uint32_t> token_counts(19U);
    for (const auto& t : tokens) ++token_counts[t.symbol];
    if (std::ranges::count_if(token_counts, [](auto n) { return n != 0U; }) < 2) token_counts[token_counts[0] == 0U ? 0U : 1U] = 1U;  // a whole code
    const Code lengths = make_code(token_counts, 7);
    static constexpr std::array<std::uint8_t, 19> kOrder{17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    std::size_t stored = kOrder.size();
    while (stored > 4U && lengths.length[kOrder[stored - 1U]] == 0U) --stored;
    out.put(0U, 1);
    out.put(static_cast<std::uint32_t>(stored - 4U), 4);
    for (std::size_t i = 0; i < stored; ++i) out.put(lengths.length[kOrder[i]], 3);
    out.put(0U, 1);  // lengths for every symbol
    for (const auto& t : tokens) {
        lengths.put(out, t.symbol);
        if (t.symbol == 17U) out.put(t.extra, 3);
        if (t.symbol == 18U) out.put(t.extra, 7);
    }
    return code;
}

// A length or distance as a prefix symbol and its extra bits.
struct Prefix final { std::uint32_t symbol, extra; int bits; };
Prefix prefix_of(std::uint32_t value) {
    if (value <= 4U) return {value - 1U, 0U, 0};
    const std::uint32_t d = value - 1U;
    const int high = std::bit_width(d) - 1;
    return {2U * static_cast<std::uint32_t>(high) + (d >> (high - 1) & 1U), d & ((1U << (high - 1)) - 1U), high - 1};
}

// One picture of ARGB pixels. `main`: the picture itself, not a transform's.
void write_pixels(Bits& out, const std::vector<std::uint32_t>& px, std::size_t width, bool main) {
    struct Step final { std::uint32_t length, distance; };  // length 0: the pixel itself
    std::vector<Step> steps;
    constexpr std::size_t kLongest = 4096U, kFarthest = (1U << 20U) - 120U;
    std::vector<std::uint32_t> seen(1U << 16U, UINT32_MAX);
    const auto run = [&](std::size_t at, std::size_t back) {
        std::size_t n = 0;
        while (at + n < px.size() && n < kLongest && px[at + n] == px[at + n - back]) ++n;
        return n;
    };
    const auto slot = [&](std::size_t at) {
        std::uint64_t h = px[at];
        for (std::size_t i = 1; i < 4U; ++i) h = h * 0x9E3779B97F4A7C15U + px[at + i];
        return static_cast<std::size_t>(h * 0x9E3779B97F4A7C15U >> 48U);
    };
    std::vector<std::uint32_t> green(280U), red(256U), blue(256U), alpha(256U), distance(40U);
    for (std::size_t at = 0; at < px.size();) {
        std::size_t best = 0, back = 0;
        const auto consider = [&](std::size_t b) {
            if (b == 0U || b > at || b > kFarthest) return;
            if (const auto n = run(at, b); n > best) best = n, back = b;
        };
        consider(1U);
        consider(width);
        const bool hashed = at + 4U <= px.size();
        if (hashed) {
            auto& last = seen[slot(at)];
            if (last != UINT32_MAX) consider(at - last);
            last = static_cast<std::uint32_t>(at);
        }
        if (best >= 4U) {
            const auto code = static_cast<std::uint32_t>(back == width ? 1U : back == 1U ? 2U : back + 120U);
            steps.push_back({static_cast<std::uint32_t>(best), code});
            ++green[256U + prefix_of(static_cast<std::uint32_t>(best)).symbol];
            ++distance[prefix_of(code).symbol];
            at += best;
        } else {
            const std::uint32_t p = px[at++];
            steps.push_back({0U, 0U});
            ++green[p >> 8U & 255U];
            ++red[p >> 16U & 255U];
            ++blue[p & 255U];
            ++alpha[p >> 24U];
        }
    }
    out.put(0U, 1);  // no colour cache
    if (main) out.put(0U, 1);  // one group of codes
    const Code g = write_code(out, green), r = write_code(out, red), b = write_code(out, blue), a = write_code(out, alpha), d = write_code(out, distance);
    std::size_t at = 0;
    for (const auto& step : steps) {
        if (step.length == 0U) {
            const std::uint32_t p = px[at++];
            g.put(out, p >> 8U & 255U);
            r.put(out, p >> 16U & 255U);
            b.put(out, p & 255U);
            a.put(out, p >> 24U);
            continue;
        }
        const Prefix length = prefix_of(step.length), far = prefix_of(step.distance);
        g.put(out, 256U + length.symbol);
        out.put(length.extra, length.bits);
        d.put(out, far.symbol);
        out.put(far.extra, far.bits);
        at += step.length;
    }
}

constexpr int channel(std::uint32_t p, int shift) { return static_cast<int>(p >> shift & 255U); }

template <class F>
std::uint32_t each(F&& f) {
    std::uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) out |= (static_cast<std::uint32_t>(f(shift)) & 255U) << shift;
    return out;
}

// The predictors tried: left, top, their average, the nearer one, and the
// plane through three neighbours (modes 1, 2, 7, 11, 12 of the format).
constexpr std::array<int, 5> kModes{11, 12, 1, 2, 7};
std::uint32_t predict(int mode, std::uint32_t left, std::uint32_t top, std::uint32_t corner) {
    if (mode == 1) return left;
    if (mode == 2) return top;
    if (mode == 7) return each([&](int s) { return (channel(left, s) + channel(top, s)) / 2; });
    if (mode == 12) return each([&](int s) { return std::clamp(channel(left, s) + channel(top, s) - channel(corner, s), 0, 255); });
    int to_left = 0, to_top = 0;
    for (int s = 0; s < 32; s += 8) {
        to_left += std::abs(channel(top, s) - channel(corner, s));
        to_top += std::abs(channel(left, s) - channel(corner, s));
    }
    return to_left < to_top ? left : top;
}

std::uint32_t minus(std::uint32_t a, std::uint32_t b) {
    return each([&](int s) { return channel(a, s) - channel(b, s); });
}

}  // namespace

std::vector<std::uint8_t> encode_webp(std::span<const std::uint8_t> rgba, int width, int height) {
    constexpr int kLargest = 16383;
    if (width <= 0 || height <= 0 || width > kLargest || height > kLargest) return {};
    const std::size_t w = static_cast<std::size_t>(width), h = static_cast<std::size_t>(height);
    if (rgba.size() < w * h * 4U) return {};
    std::vector<std::uint32_t> px(w * h);
    bool clear = false;
    for (std::size_t i = 0; i < px.size(); ++i) {
        const std::uint32_t r = rgba[i * 4U], g = rgba[i * 4U + 1U], b = rgba[i * 4U + 2U], a = rgba[i * 4U + 3U];
        clear = clear || a != 255U;
        px[i] = a << 24U | ((r - g) & 255U) << 16U | g << 8U | ((b - g) & 255U);
    }
    constexpr std::size_t kBlockBits = 4U, kBlock = 1U << kBlockBits;
    const std::size_t across = (w + kBlock - 1U) >> kBlockBits, down = (h + kBlock - 1U) >> kBlockBits;
    std::vector<std::uint32_t> modes(across * down), rest(px.size());
    const auto guess = [&](int mode, std::size_t x, std::size_t y) {
        const std::size_t i = y * w + x;
        if (y == 0U) return x == 0U ? 0xFF000000U : px[i - 1U];
        if (x == 0U) return px[i - w];
        return predict(mode, px[i - 1U], px[i - w], px[i - w - 1U]);
    };
    for (std::size_t by = 0; by < down; ++by)
        for (std::size_t bx = 0; bx < across; ++bx) {
            const std::size_t x1 = std::min(w, (bx + 1U) * kBlock), y1 = std::min(h, (by + 1U) * kBlock);
            std::uint64_t least = UINT64_MAX;
            int chosen = kModes[0];
            for (const int mode : kModes) {
                std::uint64_t cost = 0;
                for (std::size_t y = by * kBlock; y < y1 && cost < least; ++y)
                    for (std::size_t x = bx * kBlock; x < x1; ++x) {
                        const std::uint32_t off = minus(px[y * w + x], guess(mode, x, y));
                        for (int s = 0; s < 32; s += 8) cost += static_cast<std::uint64_t>(std::min(channel(off, s), 256 - channel(off, s)));
                    }
                if (cost < least) least = cost, chosen = mode;
            }
            modes[by * across + bx] = 0xFF000000U | static_cast<std::uint32_t>(chosen) << 8U;
            for (std::size_t y = by * kBlock; y < y1; ++y)
                for (std::size_t x = bx * kBlock; x < x1; ++x) rest[y * w + x] = minus(px[y * w + x], guess(chosen, x, y));
        }

    Bits out;
    out.put(0x2FU, 8);
    out.put(static_cast<std::uint32_t>(width - 1), 14);
    out.put(static_cast<std::uint32_t>(height - 1), 14);
    out.put(clear ? 1U : 0U, 1);
    out.put(0U, 3);
    out.put(1U, 1);  // green taken off red and blue
    out.put(2U, 2);
    out.put(1U, 1);  // predictors
    out.put(0U, 2);
    out.put(kBlockBits - 2U, 3);
    write_pixels(out, modes, across, false);
    out.put(0U, 1);  // no more transforms
    write_pixels(out, rest, w, true);
    out.finish();

    const auto payload = static_cast<std::uint32_t>(out.bytes.size());
    if (payload % 2U != 0U) out.bytes.push_back(0U);
    std::vector<std::uint8_t> file;
    file.reserve(out.bytes.size() + 20U);
    const auto name = [&](std::string_view t) { file.insert(file.end(), t.begin(), t.end()); };
    const auto size = [&](std::uint32_t v) { for (int s = 0; s < 32; s += 8) file.push_back(static_cast<std::uint8_t>(v >> s)); };
    name("RIFF");
    size(static_cast<std::uint32_t>(out.bytes.size() + 12U));
    name("WEBPVP8L");
    size(payload);
    file.insert(file.end(), out.bytes.begin(), out.bytes.end());
    return file;
}

}  // namespace dmcresource::spider
