// A PNG without a library: the smallest-sum filter of each row, then DEFLATE
// with the fixed codes and a hash of the last places three bytes stood at.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "dmcresource/spider/blender.h"

namespace dmcresource::spider::blender {
namespace {

class Bits final {
public:
    explicit Bits(std::vector<std::uint8_t>& out) : out_(out) {}
    void put(std::uint32_t value, int count) {
        held_ |= static_cast<std::uint64_t>(value) << static_cast<unsigned>(have_);
        have_ += count;
        while (have_ >= 8) {
            out_.push_back(static_cast<std::uint8_t>(held_));
            held_ >>= 8U;
            have_ -= 8;
        }
    }
    // Huffman codes go in from their first bit.
    void code(std::uint32_t value, int count) {
        std::uint32_t turned = 0;
        for (int i = 0; i < count; ++i) turned |= ((value >> static_cast<unsigned>(i)) & 1U) << static_cast<unsigned>(count - 1 - i);
        put(turned, count);
    }
    void symbol(std::uint32_t s) {
        if (s < 144U) code(0x30U + s, 8);
        else if (s < 256U) code(0x190U + s - 144U, 9);
        else if (s < 280U) code(s - 256U, 7);
        else code(0xC0U + s - 280U, 8);
    }
    void finish() { if (have_ > 0) put(0, 8 - have_); }

private:
    std::vector<std::uint8_t>& out_;
    std::uint64_t held_{};
    int have_{};
};

constexpr std::array<std::uint16_t, 29> kLengths{3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::array<std::uint16_t, 30> kDistances{1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};

void deflate(const std::vector<std::uint8_t>& in, std::vector<std::uint8_t>& out) {
    Bits bits(out);
    bits.put(1, 1);  // the last block
    bits.put(1, 2);  // fixed codes
    constexpr std::size_t kTable = 1U << 15U;
    std::vector<std::size_t> last(kTable, SIZE_MAX);
    const auto place = [&in](std::size_t at) {
        const std::uint32_t three = in[at] | (static_cast<std::uint32_t>(in[at + 1U]) << 8U) | (static_cast<std::uint32_t>(in[at + 2U]) << 16U);
        return static_cast<std::size_t>((three * 2654435761U) >> 17U);
    };
    std::size_t at = 0;
    while (at < in.size()) {
        std::size_t length = 0, back = 0;
        if (at + 3U <= in.size()) {
            const std::size_t slot = place(at), before = last[slot];
            last[slot] = at;
            if (before != SIZE_MAX && at - before <= 32768U) {
                const std::size_t most = std::min<std::size_t>(258U, in.size() - at);
                while (length < most && in[before + length] == in[at + length]) ++length;
                back = at - before;
            }
        }
        if (length < 3U) {
            bits.symbol(in[at++]);
            continue;
        }
        const auto l = static_cast<std::size_t>(std::upper_bound(kLengths.begin(), kLengths.end(), length) - kLengths.begin()) - 1U;
        bits.symbol(static_cast<std::uint32_t>(257U + l));
        bits.put(static_cast<std::uint32_t>(length - kLengths[l]), l < 8U || l == 28U ? 0 : static_cast<int>(l / 4U) - 1);
        const auto d = static_cast<std::size_t>(std::upper_bound(kDistances.begin(), kDistances.end(), back) - kDistances.begin()) - 1U;
        bits.code(static_cast<std::uint32_t>(d), 5);
        bits.put(static_cast<std::uint32_t>(back - kDistances[d]), d < 4U ? 0 : static_cast<int>(d / 2U) - 1);
        for (std::size_t i = 1; i < length; ++i)
            if (at + i + 3U <= in.size()) last[place(at + i)] = at + i;
        at += length;
    }
    bits.symbol(256U);
    bits.finish();
}

std::uint32_t crc(const std::uint8_t* data, std::size_t size) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t n = 0; n < 256U; ++n) {
            std::uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = (c & 1U) != 0U ? 0xEDB88320U ^ (c >> 1U) : c >> 1U;
            t[n] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xFFFFFFFFU;
    for (std::size_t i = 0; i < size; ++i) c = table[(c ^ data[i]) & 255U] ^ (c >> 8U);
    return ~c;
}

void big(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<std::uint8_t>(v >> static_cast<unsigned>(shift)));
}

void chunk(std::vector<std::uint8_t>& out, const char* name, const std::vector<std::uint8_t>& data) {
    big(out, static_cast<std::uint32_t>(data.size()));
    const std::size_t from = out.size();
    out.insert(out.end(), name, name + 4);
    out.insert(out.end(), data.begin(), data.end());
    big(out, crc(out.data() + from, out.size() - from));
}

}  // namespace

std::vector<std::uint8_t> encode_png(const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height) {
    if (rgba == nullptr || width == 0U || height == 0U || width > 16384U || height > 16384U) return {};
    const std::size_t stride = static_cast<std::size_t>(width) * 4U;
    std::vector<std::uint8_t> rows, tried(stride), best(stride);
    rows.reserve((stride + 1U) * height);
    const std::vector<std::uint8_t> none(stride, 0U);
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::uint8_t* row = rgba + stride * y;
        const std::uint8_t* up = y == 0U ? none.data() : row - stride;
        std::uint8_t kind = 0;
        long least = -1;
        for (const int filter : {0, 1, 2, 4}) {
            long sum = 0;
            for (std::size_t x = 0; x < stride; ++x) {
                const int a = x >= 4U ? row[x - 4U] : 0, b = up[x], c = x >= 4U ? up[x - 4U] : 0;
                int guess = 0;
                if (filter == 1) guess = a;
                else if (filter == 2) guess = b;
                else if (filter == 4) {
                    const int pa = std::abs(b - c), pb = std::abs(a - c), pc = std::abs(a + b - 2 * c);
                    guess = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                }
                tried[x] = static_cast<std::uint8_t>(row[x] - guess);
                sum += std::abs(static_cast<int>(static_cast<std::int8_t>(tried[x])));
            }
            if (least < 0 || sum < least) {
                least = sum;
                kind = static_cast<std::uint8_t>(filter);
                best.swap(tried);
            }
        }
        rows.push_back(kind);
        rows.insert(rows.end(), best.begin(), best.end());
    }
    std::vector<std::uint8_t> packed{0x78U, 0x01U};
    deflate(rows, packed);
    std::uint32_t a = 1U, b = 0U;
    for (const std::uint8_t byte : rows) {
        a = (a + byte) % 65521U;
        b = (b + a) % 65521U;
    }
    big(packed, (b << 16U) | a);

    std::vector<std::uint8_t> out{0x89U, 'P', 'N', 'G', '\r', '\n', 0x1AU, '\n'}, head;
    big(head, width);
    big(head, height);
    head.insert(head.end(), {8U, 6U, 0U, 0U, 0U});
    chunk(out, "IHDR", head);
    chunk(out, "IDAT", packed);
    chunk(out, "IEND", {});
    return out;
}

}  // namespace dmcresource::spider::blender
