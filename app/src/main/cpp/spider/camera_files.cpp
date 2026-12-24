#include "dmcresource/spider/camera_files.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <string_view>

namespace dmcresource::spider {
namespace {

using Bytes = std::vector<std::uint8_t>;

// ITU-T T.81, Annex K: the example quantisation and Huffman tables.
constexpr std::array<std::uint8_t, 64> kZigzag{0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                                               41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                                               30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
constexpr std::array<std::uint8_t, 64> kLumaQuant{16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,
                                                  14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
                                                  18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,
                                                  49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
constexpr std::array<std::uint8_t, 64> kChromaQuant{17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99,
                                                    99, 99, 47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
                                                    99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99};
constexpr std::array<std::uint8_t, 16> kDcLumaCounts{0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
constexpr std::array<std::uint8_t, 16> kDcChromaCounts{0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0};
constexpr std::array<std::uint8_t, 12> kDcValues{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
constexpr std::array<std::uint8_t, 16> kAcLumaCounts{0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7D};
constexpr std::array<std::uint8_t, 162> kAcLumaValues{
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1,
    0x08, 0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26,
    0x27, 0x28, 0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56,
    0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84, 0x85,
    0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA,
    0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6,
    0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9,
    0xFA};
constexpr std::array<std::uint8_t, 16> kAcChromaCounts{0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77};
constexpr std::array<std::uint8_t, 162> kAcChromaValues{
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42,
    0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0, 0x15, 0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19,
    0x1A, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55,
    0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83,
    0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8,
    0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4,
    0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9,
    0xFA};

struct Code final { std::uint16_t bits{}; std::uint8_t length{}; };
using Codes = std::array<Code, 256>;

constexpr Codes codes_of(std::span<const std::uint8_t> counts, std::span<const std::uint8_t> values) {
    Codes out{};
    std::uint16_t code = 0;
    std::size_t next = 0;
    for (std::size_t length = 1; length <= 16; ++length, code = static_cast<std::uint16_t>(code << 1U))
        for (std::uint8_t i = 0; i < counts[length - 1U]; ++i) out[values[next++]] = {code++, static_cast<std::uint8_t>(length)};
    return out;
}
constexpr Codes kDcLuma = codes_of(kDcLumaCounts, kDcValues), kDcChroma = codes_of(kDcChromaCounts, kDcValues);
constexpr Codes kAcLuma = codes_of(kAcLumaCounts, kAcLumaValues), kAcChroma = codes_of(kAcChromaCounts, kAcChromaValues);

struct BitWriter final {
    Bytes& out;
    std::uint32_t held{};
    int count{};
    void put(std::uint32_t bits, int length) {
        held = (held << length) | (bits & ((1U << length) - 1U));
        for (count += length; count >= 8; count -= 8) {
            const auto byte = static_cast<std::uint8_t>(held >> (count - 8));
            out.push_back(byte);
            if (byte == 0xFFU) out.push_back(0U);
        }
    }
    void put(Code code) { put(code.bits, code.length); }
    void flush() { if (count > 0) put(0x7FU, 8 - count); }
};

using Block = std::array<float, 64>;

const std::array<std::array<float, 8>, 8>& cosines() {
    static const auto table = [] {
        std::array<std::array<float, 8>, 8> out{};
        for (std::size_t u = 0; u < 8; ++u)
            for (std::size_t x = 0; x < 8; ++x)
                out[u][x] = static_cast<float>((u == 0 ? std::sqrt(0.125) : 0.5) *
                                               std::cos((2.0 * static_cast<double>(x) + 1.0) * static_cast<double>(u) * std::numbers::pi / 16.0));
        return out;
    }();
    return table;
}

void write_block(BitWriter& bits, const Block& in, const std::array<float, 64>& scale, const Codes& dc, const Codes& ac, int& last_dc) {
    const auto& c = cosines();
    Block rows{};
    for (std::size_t y = 0; y < 8; ++y)
        for (std::size_t u = 0; u < 8; ++u) {
            float sum = 0.0F;
            for (std::size_t x = 0; x < 8; ++x) sum += in[y * 8U + x] * c[u][x];
            rows[y * 8U + u] = sum;
        }
    std::array<int, 64> level{};
    for (std::size_t i = 0; i < 64; ++i) {
        const std::size_t v = kZigzag[i] / 8U, u = kZigzag[i] % 8U;
        float sum = 0.0F;
        for (std::size_t y = 0; y < 8; ++y) sum += rows[y * 8U + u] * c[v][y];
        const float scaled = sum * scale[i];
        level[i] = static_cast<int>(scaled < 0.0F ? scaled - 0.5F : scaled + 0.5F);
    }
    const auto size_of = [](int value) { int size = 0; for (unsigned rest = static_cast<unsigned>(std::abs(value)); rest != 0U; rest >>= 1U) ++size; return size; };
    const auto put_value = [&](int value, int size) { if (size > 0) bits.put(static_cast<std::uint32_t>(value < 0 ? value - 1 : value), size); };
    const int step = level[0] - last_dc;
    last_dc = level[0];
    const int step_size = size_of(step);
    bits.put(dc[static_cast<std::size_t>(step_size)]);
    put_value(step, step_size);
    int zeros = 0;
    for (std::size_t i = 1; i < 64; ++i) {
        if (level[i] == 0) { ++zeros; continue; }
        for (; zeros > 15; zeros -= 16) bits.put(ac[0xF0]);
        const int size = size_of(level[i]);
        bits.put(ac[static_cast<std::size_t>(zeros * 16 + size)]);
        put_value(level[i], size);
        zeros = 0;
    }
    if (zeros > 0) bits.put(ac[0x00]);
}

void u16be(Bytes& out, int value) { out.push_back(static_cast<std::uint8_t>(value >> 8)); out.push_back(static_cast<std::uint8_t>(value)); }

void le(Bytes& out, std::uint32_t value, int size) { for (int i = 0; i < size; ++i) out.push_back(static_cast<std::uint8_t>(value >> (8 * i))); }
void tag(Bytes& out, std::string_view name) { out.insert(out.end(), name.begin(), name.end()); }

}  // namespace

std::vector<std::uint8_t> encode_jpeg(std::span<const std::uint8_t> rgba, int width, int height, int quality) {
    if (width <= 0 || height <= 0 || width > 65535 || height > 65535 ||
        rgba.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U) return {};
    quality = std::clamp(quality, 1, 100);
    const int half = quality >= 90 ? 1 : 2;  // chroma step
    const int percent = quality < 50 ? 5000 / quality : 200 - quality * 2;
    std::array<std::array<std::uint8_t, 64>, 2> table{};
    std::array<std::array<float, 64>, 2> scale{};
    for (std::size_t t = 0; t < 2; ++t)
        for (std::size_t i = 0; i < 64; ++i) {
            const int base = (t == 0 ? kLumaQuant : kChromaQuant)[kZigzag[i]];
            table[t][i] = static_cast<std::uint8_t>(std::clamp((base * percent + 50) / 100, 1, 255));
            scale[t][i] = 1.0F / static_cast<float>(table[t][i]);
        }

    Bytes out;
    out.reserve(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) / 3U + 1024U);
    out.insert(out.end(), {0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0});
    for (std::size_t t = 0; t < 2; ++t) {
        out.insert(out.end(), {0xFF, 0xDB, 0, 67, static_cast<std::uint8_t>(t)});
        out.insert(out.end(), table[t].begin(), table[t].end());
    }
    out.insert(out.end(), {0xFF, 0xC0, 0, 17, 8});
    u16be(out, height);
    u16be(out, width);
    out.insert(out.end(), {3, 1, static_cast<std::uint8_t>(half * 17), 0, 2, 0x11, 1, 3, 0x11, 1});
    const auto huffman = [&](std::uint8_t id, std::span<const std::uint8_t> counts, std::span<const std::uint8_t> values) {
        out.insert(out.end(), {0xFF, 0xC4});
        u16be(out, static_cast<int>(19U + values.size()));
        out.push_back(id);
        out.insert(out.end(), counts.begin(), counts.end());
        out.insert(out.end(), values.begin(), values.end());
    };
    huffman(0x00, kDcLumaCounts, kDcValues);
    huffman(0x10, kAcLumaCounts, kAcLumaValues);
    huffman(0x01, kDcChromaCounts, kDcValues);
    huffman(0x11, kAcChromaCounts, kAcChromaValues);
    out.insert(out.end(), {0xFF, 0xDA, 0, 12, 3, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0});

    BitWriter bits{out};
    std::array<int, 3> last{};
    const int unit = 8 * half;
    // One unit's colour planes, the picture's edge repeated past it.
    std::array<std::array<float, 256>, 3> plane{};
    for (int top = 0; top < height; top += unit)
        for (int left = 0; left < width; left += unit) {
            for (int y = 0; y < unit; ++y) {
                const std::uint8_t* row = rgba.data() + static_cast<std::size_t>(std::min(top + y, height - 1)) * static_cast<std::size_t>(width) * 4U;
                for (int x = 0; x < unit; ++x) {
                    const std::uint8_t* p = row + static_cast<std::size_t>(std::min(left + x, width - 1)) * 4U;
                    const float r = p[0], g = p[1], b = p[2];
                    const auto at = static_cast<std::size_t>(y * unit + x);
                    plane[0][at] = 0.299F * r + 0.587F * g + 0.114F * b - 128.0F;
                    plane[1][at] = -0.168736F * r - 0.331264F * g + 0.5F * b;
                    plane[2][at] = 0.5F * r - 0.418688F * g - 0.081312F * b;
                }
            }
            Block block{};
            for (int by = 0; by < half; ++by)
                for (int bx = 0; bx < half; ++bx) {
                    for (int y = 0; y < 8; ++y)
                        for (int x = 0; x < 8; ++x)
                            block[static_cast<std::size_t>(y * 8 + x)] = plane[0][static_cast<std::size_t>((by * 8 + y) * unit + bx * 8 + x)];
                    write_block(bits, block, scale[0], kDcLuma, kAcLuma, last[0]);
                }
            for (std::size_t part = 1; part < 3; ++part) {
                for (int y = 0; y < 8; ++y)
                    for (int x = 0; x < 8; ++x) {
                        float sum = 0.0F;
                        for (int dy = 0; dy < half; ++dy)
                            for (int dx = 0; dx < half; ++dx) sum += plane[part][static_cast<std::size_t>((y * half + dy) * unit + x * half + dx)];
                        block[static_cast<std::size_t>(y * 8 + x)] = sum / static_cast<float>(half * half);
                    }
                write_block(bits, block, scale[1], kDcChroma, kAcChroma, last[part]);
            }
        }
    bits.flush();
    out.insert(out.end(), {0xFF, 0xD9});
    return out;
}

// ---- The film -------------------------------------------------------------------

// RIFF AVI: hdrl (avih, a vids stream of MJPG, an auds one of PCM), movi (00dc a frame, 01wb its sound), idx1.
void JpegFilm::header() {
    const auto chunks = static_cast<std::uint32_t>(index_.size()), count = static_cast<std::uint32_t>(frames_);
    const std::uint32_t head = sound_ ? 292U : 192U;
    const auto w = static_cast<std::uint32_t>(width_), h = static_cast<std::uint32_t>(height_), rate = static_cast<std::uint32_t>(fps_);
    const auto movi = static_cast<std::uint32_t>(bytes_);
    Bytes b;
    tag(b, "RIFF"); le(b, 4U + 8U + head + 8U + 4U + movi + 8U + chunks * 16U, 4); tag(b, "AVI ");
    tag(b, "LIST"); le(b, head, 4); tag(b, "hdrl");
    tag(b, "avih"); le(b, 56, 4);
    for (const std::uint32_t v : {1'000'000U / rate, static_cast<std::uint32_t>(std::min<std::uint64_t>(std::uint64_t{largest_} * rate, 0xFFFFFFFFU)), 0U,
                                  sound_ ? 0x110U : 0x10U, count, 0U, sound_ ? 2U : 1U, largest_, w, h, 0U, 0U, 0U, 0U}) le(b, v, 4);
    tag(b, "LIST"); le(b, 116, 4); tag(b, "strl");
    tag(b, "strh"); le(b, 56, 4); tag(b, "vidsMJPG");
    for (const std::uint32_t v : {0U, 0U, 0U, 1U, rate, 0U, count, largest_, 0xFFFFFFFFU, 0U}) le(b, v, 4);
    le(b, 0, 2); le(b, 0, 2); le(b, w, 2); le(b, h, 2);
    tag(b, "strf"); le(b, 40, 4); le(b, 40, 4); le(b, w, 4); le(b, h, 4); le(b, 1, 2); le(b, 24, 2); tag(b, "MJPG"); le(b, w * h * 3U, 4);
    for (int i = 0; i < 4; ++i) le(b, 0, 4);
    if (sound_) {
        constexpr std::uint32_t hz = 48000U, frame = 4U;
        tag(b, "LIST"); le(b, 92, 4); tag(b, "strl");
        tag(b, "strh"); le(b, 56, 4); tag(b, "auds"); le(b, 0, 4);
        for (const std::uint32_t v : {0U, 0U, 0U, frame, hz * frame, 0U, sound_frames_, hz * frame / rate, 0xFFFFFFFFU, frame, 0U, 0U}) le(b, v, 4);
        tag(b, "strf"); le(b, 16, 4); le(b, 1, 2); le(b, 2, 2); le(b, hz, 4); le(b, hz * frame, 4); le(b, frame, 2); le(b, 16, 2);
    }
    tag(b, "LIST"); le(b, 4U + movi, 4); tag(b, "movi");
    out_.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

bool JpegFilm::begin(const std::filesystem::path& path, int width, int height, int fps, bool sound) {
    index_.clear();
    frames_ = 0;
    sound_ = sound;
    sound_frames_ = 0;
    bytes_ = 0;
    largest_ = 0;
    width_ = width;
    height_ = height;
    fps_ = std::clamp(fps, 1, 1000);
    out_.close();
    out_.clear();
    if (width <= 0 || height <= 0 || width > 65535 || height > 65535) return false;
    out_.open(path, std::ios::binary | std::ios::trunc);
    if (!out_) return false;
    header();
    return out_.good();
}

bool JpegFilm::chunk(const char* name, std::span<const std::uint8_t> data, bool sound) {
    if (!out_.is_open() || !out_ || data.empty() || bytes_ + data.size() + 9U + (index_.size() + 1U) * 16U > max_bytes) return false;
    Bytes head;
    tag(head, name);
    le(head, static_cast<std::uint32_t>(data.size()), 4);
    out_.write(reinterpret_cast<const char*>(head.data()), 8);
    out_.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (data.size() % 2U != 0U) out_.put('\0');
    if (!out_) return false;
    index_.push_back({static_cast<std::uint32_t>(bytes_ + 4U), static_cast<std::uint32_t>(data.size()), sound});
    bytes_ += 8U + data.size() + data.size() % 2U;
    return true;
}

bool JpegFilm::add(std::span<const std::uint8_t> rgba, int quality) {
    if (!out_.is_open()) return false;
    const Bytes picture = encode_jpeg(rgba, width_, height_, quality);
    if (!chunk("00dc", picture, false)) return false;
    ++frames_;
    largest_ = std::max(largest_, static_cast<std::uint32_t>(picture.size()));
    return true;
}

bool JpegFilm::add_sound(std::span<const std::int16_t> stereo) {
    if (!sound_ || stereo.size() < 2U) return false;
    Bytes data;
    data.reserve(stereo.size() * 2U);
    for (const std::int16_t sample : stereo.first(stereo.size() / 2U * 2U)) le(data, static_cast<std::uint16_t>(sample), 2);
    if (!chunk("01wb", data, true)) return false;
    sound_frames_ += static_cast<std::uint32_t>(stereo.size() / 2U);
    return true;
}

bool JpegFilm::finish() {
    if (!out_.is_open()) return false;
    const bool whole = out_.good();
    out_.clear();
    Bytes tail;
    tag(tail, "idx1");
    le(tail, static_cast<std::uint32_t>(index_.size() * 16U), 4);
    for (const Entry& entry : index_) {
        tag(tail, entry.sound ? "01wb" : "00dc");
        le(tail, 0x10, 4);
        le(tail, entry.offset, 4);
        le(tail, entry.size, 4);
    }
    const std::uint64_t head = 12U + (sound_ ? 300U : 200U) + 12U;
    out_.seekp(static_cast<std::streamoff>(head + bytes_));
    out_.write(reinterpret_cast<const char*>(tail.data()), static_cast<std::streamsize>(tail.size()));
    out_.seekp(0);
    header();
    const bool ok = out_.good();
    out_.close();
    return whole && ok && frames_ > 0;
}

}  // namespace dmcresource::spider
