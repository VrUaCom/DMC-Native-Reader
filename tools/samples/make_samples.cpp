// Files of our own in the game's formats, for the guide's pictures and for
// trying the Reader without a game: a toy robot with two motions, a small
// stage and its configuration. Nothing in them comes from a game.
//
//   dmc_make_samples <folder>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Bytes = std::vector<std::uint8_t>;
struct V3 final {
    float x{}, y{}, z{};
};

template <typename T>
void put(Bytes& b, std::size_t at, T value) {
    if (b.size() < at + sizeof value) b.resize(at + sizeof value);
    std::memcpy(b.data() + at, &value, sizeof value);
}
void put(Bytes& b, std::size_t at, std::string_view text) {
    if (b.size() < at + text.size()) b.resize(at + text.size());
    std::memcpy(b.data() + at, text.data(), text.size());
}
void align(Bytes& b, std::size_t to) { b.resize((b.size() + to - 1U) / to * to); }

struct Corner final {
    V3 p, n;
    float u{}, v{};
    std::uint8_t bone{};
    std::array<std::uint8_t, 3> colour{128U, 128U, 128U};
};
using Surface = std::vector<Corner>;  // three a triangle

// A box from `low` to `high`; `tile`: the size of one round of the texture.
void box(Surface& out, V3 low, V3 high, std::uint8_t bone = 0U, float tile = 0.0F, std::array<std::uint8_t, 3> colour = {128U, 128U, 128U}) {
    static constexpr int kFaces[6][4][3] = {{{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}, {{1, 0, 0}, {0, 0, 0}, {0, 1, 0}, {1, 1, 0}},
                                            {{1, 0, 1}, {1, 0, 0}, {1, 1, 0}, {1, 1, 1}}, {{0, 0, 0}, {0, 0, 1}, {0, 1, 1}, {0, 1, 0}},
                                            {{0, 1, 1}, {1, 1, 1}, {1, 1, 0}, {0, 1, 0}}, {{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}}};
    static constexpr V3 kNormals[6] = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
    const V3 size{high.x - low.x, high.y - low.y, high.z - low.z};
    for (int f = 0; f < 6; ++f) {
        std::array<Corner, 4> c;
        for (int k = 0; k < 4; ++k) {
            const auto& at = kFaces[f][k];
            c[k].p = {low.x + size.x * static_cast<float>(at[0]), low.y + size.y * static_cast<float>(at[1]), low.z + size.z * static_cast<float>(at[2])};
            c[k].n = kNormals[f];
            c[k].bone = bone;
            c[k].colour = colour;
            const float wide = f < 2 || f > 3 ? size.x : size.z, tall = f < 4 ? size.y : size.z;
            c[k].u = (k == 1 || k == 2 ? 1.0F : 0.0F) * (tile > 0.0F ? wide / tile : 1.0F);
            c[k].v = (k < 2 ? 1.0F : 0.0F) * (tile > 0.0F ? tall / tile : 1.0F);
        }
        for (const int k : {0, 1, 2, 0, 2, 3}) out.push_back(c[k]);
    }
}

struct Node final {
    int parent{-1};
    V3 at;  // from its parent
};

// Objects of one mesh each, with a texture; the tables follow the layout the
// Reader's own parsers read (formats/mod.cpp, formats/scm.cpp).
Bytes model(std::string_view tag, const std::vector<std::pair<Surface, int>>& objects, const std::vector<Node>& nodes, int textures) {
    const bool stage = tag == "SCM ";
    Bytes b;
    put(b, 0U, tag);
    put(b, 4U, 1.01F);
    put(b, 0x10U, static_cast<std::uint8_t>(objects.size()));
    put(b, 0x11U, static_cast<std::uint8_t>(nodes.size()));
    put(b, 0x12U, static_cast<std::uint8_t>(textures));
    if (stage) put(b, 0x14U, std::uint32_t{300900U});
    b.resize(0x40U + objects.size() * 0x40U);
    std::vector<std::size_t> meshes;
    for (std::size_t i = 0; i < objects.size(); ++i) {
        const auto& [surface, texture] = objects[i];
        const std::size_t head = 0x40U + i * 0x40U, mesh = b.size();
        const auto count = static_cast<std::uint16_t>(surface.size());
        V3 low = surface.front().p, high = low;
        for (const auto& c : surface) {
            low = {std::min(low.x, c.p.x), std::min(low.y, c.p.y), std::min(low.z, c.p.z)};
            high = {std::max(high.x, c.p.x), std::max(high.y, c.p.y), std::max(high.z, c.p.z)};
        }
        const V3 middle{(low.x + high.x) / 2.0F, (low.y + high.y) / 2.0F, (low.z + high.z) / 2.0F};
        meshes.push_back(mesh);
        put(b, head, std::uint8_t{1U});
        put(b, head + 1U, std::uint8_t{0x80U});
        put(b, head + 2U, count);
        put(b, head + 8U, static_cast<std::uint64_t>(mesh));
        if (stage) put(b, head + 0x10U, std::uint32_t{0x4000U});
        put(b, head + 0x30U, middle.x);
        put(b, head + 0x34U, middle.y);
        put(b, head + 0x38U, middle.z);
        put(b, head + 0x3CU, std::hypot(high.x - middle.x, high.y - middle.y, high.z - middle.z));

        b.resize(mesh + 0x50U);
        put(b, mesh, count);
        put(b, mesh + 2U, static_cast<std::uint16_t>(texture));
        const auto stream = [&](std::size_t field, auto&& write) {
            align(b, 16U);
            put(b, mesh + field, static_cast<std::uint64_t>(b.size()));
            for (std::size_t k = 0; k < surface.size(); ++k) write(surface[k], k);
        };
        stream(0x10U, [&](const Corner& c, std::size_t) { for (const float v : {c.p.x, c.p.y, c.p.z}) put(b, b.size(), v); });
        stream(0x18U, [&](const Corner& c, std::size_t) { for (const float v : {c.n.x, c.n.y, c.n.z}) put(b, b.size(), v); });
        stream(0x20U, [&](const Corner& c, std::size_t) { for (const float v : {c.u, c.v}) put(b, b.size(), static_cast<std::int16_t>(std::lround(v * 4096.0F))); });
        // The first two points of a triangle end the strip before it.
        if (stage) {
            stream(0x38U, [&](const Corner& c, std::size_t k) { for (const std::uint8_t v : {c.colour[0], c.colour[1], c.colour[2], static_cast<std::uint8_t>(k % 3U < 2U ? 2U : 0U)}) put(b, b.size(), v); });
        } else {
            // The first byte is no joint; the three weights below go with the next three.
            stream(0x28U, [&](const Corner& c, std::size_t) { for (const std::uint8_t v : {std::uint8_t{}, static_cast<std::uint8_t>(c.bone * 4U), std::uint8_t{}, std::uint8_t{}}) put(b, b.size(), v); });
            stream(0x30U, [&](const Corner&, std::size_t k) { put(b, b.size(), static_cast<std::uint16_t>(0x1FU | (k % 3U < 2U ? 0x8000U : 0U))); });
        }
        align(b, 16U);
        if (!stage) put(b, mesh + 0x40U, static_cast<std::uint64_t>(b.size() - mesh));
    }
    // The nodes: parents, the order they are computed in, what each carries,
    // their places.
    const std::size_t domain = b.size(), n = nodes.size(), lane = (n + 3U) / 4U * 4U;
    put(b, 0x20U, static_cast<std::uint64_t>(domain));
    const std::size_t parents = 0x20U, order = parents + lane, carried = order + lane;
    const std::size_t places = (carried + lane + 15U) / 16U * 16U;
    b.resize(domain + places + n * 0x20U);
    for (const auto& [at, value] : {std::pair{0U, parents}, {4U, order}, {8U, carried}, {12U, places}}) put(b, domain + at, static_cast<std::uint32_t>(value));
    for (std::size_t i = 0; i < n; ++i) {
        b[domain + parents + i] = static_cast<std::uint8_t>(nodes[i].parent);
        b[domain + order + i] = static_cast<std::uint8_t>(i);
        b[domain + carried + i] = stage && i < objects.size() ? static_cast<std::uint8_t>(i) : 0U;
        const std::size_t at = domain + places + i * 0x20U;
        put(b, at, nodes[i].at.x);
        put(b, at + 4U, nodes[i].at.y);
        put(b, at + 8U, nodes[i].at.z);
        put(b, at + 12U, std::hypot(nodes[i].at.x, nodes[i].at.y, nodes[i].at.z));
    }
    align(b, 16U);
    if (stage) {
        // Room for the triangles the game writes itself, a block a mesh.
        for (std::size_t i = 0; i < objects.size(); ++i) {
            const std::size_t mesh = meshes[i];
            put(b, mesh + 0x40U, static_cast<std::uint64_t>(b.size() - mesh));
            b.resize(b.size() + (6U * (objects[i].first.size() - 2U) + 15U) / 16U * 16U, 0x12U);
        }
    }
    return b;
}

using Colour = std::array<int, 3>;
// A 64 x 64 DXT1 picture of 4 x 4 blocks, each one colour.
Bytes picture(auto&& colour) {
    constexpr std::uint32_t kSide = 64U;
    Bytes b(128U);
    put(b, 0U, std::string_view{"DDS "});
    for (const auto& [at, value] : {std::pair{4U, 124U}, {8U, 0x00081007U}, {12U, kSide}, {16U, kSide}, {20U, kSide * kSide / 2U}, {76U, 32U}, {80U, 4U}, {108U, 0x1000U}})
        put(b, at, static_cast<std::uint32_t>(value));
    put(b, 84U, std::string_view{"DXT1"});
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) {
            const Colour c = colour(x, y);
            const auto word = static_cast<std::uint16_t>((c[0] >> 3) << 11 | (c[1] >> 2) << 5 | (c[2] >> 3));
            put(b, b.size(), word);
            put(b, b.size(), std::uint16_t{0U});
            put(b, b.size(), std::uint32_t{0U});
        }
    return b;
}
Bytes texture_set(const std::vector<Bytes>& pictures) {
    Bytes b(0x800U);
    put(b, 0U, static_cast<std::uint32_t>(pictures.size()));
    for (std::size_t i = 0; i < pictures.size(); ++i) {
        const std::size_t at = b.size();
        const auto& dds = pictures[i];
        b.resize(at + 0x70U);
        for (const auto& [field, value] : {std::pair{0x08U, 0x00020185U}, {0x0CU, 0xAAE4U}, {0x10U, 0x00400040U}, {0x14U, 1U}, {0x20U, 0x40U}, {0x44U, 0x00400040U}, {0x60U, 4U}, {0x68U, 8U}})
            put(b, at + field, static_cast<std::uint32_t>(value));
        put(b, at + 0x48U, 1.0F / 64.0F);
        put(b, at + 0x4CU, 1.0F / 64.0F);
        put(b, at + 0x64U, static_cast<std::uint32_t>(dds.size()));
        b.insert(b.end(), dds.begin(), dds.end());
        align(b, 0x800U);
        put(b, 4U + i * 4U, static_cast<std::uint32_t>((b.size() - at) / 0x800U));
    }
    return b;
}
Bytes archive(const std::vector<Bytes>& files) {
    Bytes b;
    put(b, 0U, std::string_view{"PAC\0", 4U});
    put(b, 4U, static_cast<std::uint32_t>(files.size()));
    b.resize(8U + files.size() * 4U);
    align(b, 16U);
    for (std::size_t i = 0; i < files.size(); ++i) {
        put(b, 8U + i * 4U, static_cast<std::uint32_t>(b.size()));
        b.insert(b.end(), files[i].begin(), files[i].end());
        align(b, 16U);
    }
    return b;
}

// A turn of one bone: axis 0..2, radians at equal steps.
struct Turn final {
    int bone{}, axis{};
    std::vector<float> angles;
};
Bytes motion(int bones, float end, const std::vector<Turn>& turns, std::uint16_t first_turn_bit) {
    Bytes b(0x1EU);
    put(b, 4U, std::string_view{"MOT\0", 4U});
    put(b, 0x0CU, end);
    put(b, 0x14U, end);
    put(b, 0x1CU, static_cast<std::uint16_t>(bones));
    std::vector<std::uint16_t> masks(static_cast<std::size_t>(bones));
    for (const auto& t : turns) masks[static_cast<std::size_t>(t.bone)] |= static_cast<std::uint16_t>(first_turn_bit << t.axis);
    for (const auto m : masks) put(b, b.size(), m);
    align(b, 16U);
    put(b, 0U, static_cast<std::uint32_t>(b.size()));
    put(b, b.size(), static_cast<std::uint32_t>(turns.size()));
    // Tracks in the order of the bones and their axes.
    for (int bone = 0; bone < bones; ++bone)
        for (int axis = 0; axis < 3; ++axis)
            for (const auto& t : turns) {
                if (t.bone != bone || t.axis != axis) continue;
                float low = t.angles.front(), high = low;
                for (const float a : t.angles) low = std::min(low, a), high = std::max(high, a);
                const float range = std::max(high - low, 1.0e-4F);
                put(b, b.size(), static_cast<std::uint16_t>(16U + t.angles.size() * 4U));
                put(b, b.size(), static_cast<std::uint16_t>(t.angles.size()));
                put(b, b.size(), std::uint16_t{2U});
                put(b, b.size(), std::uint16_t{0U});
                put(b, b.size(), low);
                put(b, b.size(), range);
                for (std::size_t k = 0; k < t.angles.size(); ++k) {
                    put(b, b.size(), static_cast<std::uint16_t>(std::lround(end * static_cast<float>(k) / static_cast<float>(t.angles.size() - 1U))));
                    put(b, b.size(), static_cast<std::uint16_t>(std::lround((t.angles[k] - low) / range * 65535.0F)));
                }
            }
    return b;
}

// The shadow bodies: one closed box a bone.
Bytes shadow(const std::vector<std::pair<std::array<V3, 2>, std::uint8_t>>& boxes, int bones) {
    Bytes b(0x20U + boxes.size() * 0x40U);
    put(b, 0U, std::string_view{"SHW "});
    put(b, 4U, 0.5F);
    put(b, 0x10U, static_cast<std::uint8_t>(boxes.size()));
    put(b, 0x11U, static_cast<std::uint8_t>(bones));
    static constexpr std::uint32_t kFaces[12][3] = {{0, 2, 1}, {0, 3, 2}, {4, 5, 6}, {4, 6, 7}, {0, 1, 5}, {0, 5, 4}, {1, 2, 6}, {1, 6, 5}, {2, 3, 7}, {2, 7, 6}, {3, 0, 4}, {3, 4, 7}};
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const auto& [ends, bone] = boxes[i];
        const std::size_t record = 0x20U + i * 0x40U;
        put(b, record, std::uint16_t{8U});
        put(b, record + 2U, std::uint16_t{12U});
        align(b, 16U);
        put(b, record + 0x10U, static_cast<std::uint64_t>(b.size()));
        for (const auto& f : kFaces) {
            for (const auto v : f) put(b, b.size(), v);
            put(b, b.size(), std::uint32_t{0U});
        }
        put(b, record + 0x18U, static_cast<std::uint64_t>(b.size()));
        for (int f = 0; f < 12; ++f) {
            for (int e = 0; e < 3; ++e) {
                const auto a = kFaces[f][e], c = kFaces[f][(e + 1) % 3];
                std::uint16_t beside = 0U;
                for (int g = 0; g < 12; ++g)
                    for (int k = 0; g != f && k < 3; ++k)
                        if (kFaces[g][k] == c && kFaces[g][(k + 1) % 3] == a) beside = static_cast<std::uint16_t>(g);
                put(b, b.size(), beside);
            }
            put(b, b.size(), std::uint16_t{0U});
        }
        align(b, 16U);
        put(b, record + 0x20U, static_cast<std::uint64_t>(b.size()));
        const auto& [low, high] = ends;
        for (const float y : {low.y, high.y})
            for (const auto& [x, z] : {std::pair{low.x, low.z}, {high.x, low.z}, {high.x, high.z}, {low.x, high.z}})
                for (const float v : {x, y, z, 1.0F}) put(b, b.size(), v);
        put(b, record + 0x28U, static_cast<std::uint64_t>(b.size()));
        for (int k = 0; k < 8; ++k) put(b, b.size(), bone);
        align(b, 16U);
    }
    return b;
}

Bytes robot() {
    // Bones: 0 hips, 1 chest, 2 head, 3 4 left arm, 5 6 right arm, 7 8 left leg, 9 10 right leg.
    const std::vector<Node> bones{{-1, {0, 90, 0}}, {0, {0, 12, 0}}, {1, {0, 48, 0}}, {1, {27, 38, 0}}, {3, {0, -30, 0}}, {1, {-27, 38, 0}},
                                  {5, {0, -30, 0}}, {0, {12, 0, 0}},  {7, {0, -42, 0}}, {0, {-12, 0, 0}},   {9, {0, -42, 0}}};
    std::vector<std::pair<std::array<V3, 2>, std::uint8_t>> body{
        {{{{-18, -8, -11}, {18, 10, 11}}}, 0}, {{{{-22, -2, -13}, {22, 44, 13}}}, 1}, {{{{-14, 0, -13}, {14, 26, 13}}}, 2},
        {{{{-6, -28, -7}, {7, 6, 7}}}, 3},     {{{{-7, -32, -8}, {8, 0, 8}}}, 4},      {{{{-7, -28, -7}, {6, 6, 7}}}, 5},
        {{{{-8, -32, -8}, {7, 0, 8}}}, 6},     {{{{-8, -40, -8}, {8, 0, 8}}}, 7},      {{{{-9, -48, -9}, {9, 0, 15}}}, 8},
        {{{{-8, -40, -8}, {8, 0, 8}}}, 9},     {{{{-9, -48, -9}, {9, 0, 15}}}, 10}};
    // Written from their bones above; the file keeps them where they stand.
    std::vector<V3> stands;
    for (const auto& bone : bones) {
        const V3 from = bone.parent < 0 ? V3{} : stands[static_cast<std::size_t>(bone.parent)];
        stands.push_back({from.x + bone.at.x, from.y + bone.at.y, from.z + bone.at.z});
    }
    const auto placed = [&](V3 p, std::uint8_t bone) { return V3{p.x + stands[bone].x, p.y + stands[bone].y, p.z + stands[bone].z}; };
    for (auto& [ends, bone] : body)
        for (auto& p : ends) p = placed(p, bone);
    Surface shell, joints, face;
    for (const auto& [ends, bone] : body) box(bone == 0 || bone == 3 || bone == 5 || bone == 7 || bone == 9 ? joints : shell, ends[0], ends[1], bone, 48.0F);
    box(face, placed({-9, 10, 13}, 2), placed({-3, 17, 14.5F}, 2), 2);
    box(face, placed({3, 10, 13}, 2), placed({9, 17, 14.5F}, 2), 2);
    box(face, placed({-1.5F, 26, -1.5F}, 2), placed({1.5F, 38, 1.5F}, 2), 2);
    box(face, placed({-9, 14, 13}, 1), placed({9, 34, 15}, 1), 1);
    const auto plates = picture([](int x, int y) { return x == 0 || y == 0 || x == 15 || y == 15 ? Colour{20, 60, 90} : (x + y) % 7 == 0 ? Colour{60, 150, 190} : Colour{45, 125, 165}; });
    const auto dark = picture([](int x, int y) { return y % 4 == 0 ? Colour{30, 32, 38} : x % 8 == 0 ? Colour{90, 92, 100} : Colour{66, 68, 76}; });
    const auto lamp = picture([](int x, int y) { return x == 0 || y == 0 || x == 15 || y == 15 ? Colour{150, 80, 10} : Colour{250, 190, 60}; });
    const float s = 0.55F;
    const Bytes walk = motion(11, 40.0F, {{1, 1, {0.12F, 0, -0.12F, 0, 0.12F}}, {3, 0, {s, 0, -s, 0, s}}, {4, 0, {-0.5F, -0.3F, -0.2F, -0.3F, -0.5F}}, {5, 0, {-s, 0, s, 0, -s}},
                                          {6, 0, {-0.2F, -0.3F, -0.5F, -0.3F, -0.2F}}, {7, 0, {-s, 0, s, 0, -s}}, {8, 0, {0.2F, 0.7F, 0.1F, 0, 0.2F}}, {9, 0, {s, 0, -s, 0, s}},
                                          {10, 0, {0.1F, 0, 0.2F, 0.7F, 0.1F}}}, 0x008U);
    const Bytes wave = motion(11, 60.0F, {{2, 2, {0, 0.18F, 0, 0.18F, 0}}, {5, 2, {0, -2.4F, -2.4F, -2.4F, 0}}, {6, 2, {0, -0.6F, 0.3F, -0.6F, 0}}}, 0x008U);
    return archive({texture_set({plates, dark, lamp}), model("MOD ", {{shell, 0}, {joints, 1}, {face, 2}}, bones, 3), archive({walk, wave}), shadow(body, 11)});
}

struct Wall final {
    V3 low, high;
};
// A yard with a wall round it, a platform with steps, and crates.
const std::vector<Wall> kWalls{{{-1000, 0, -800}, {-940, 260, 800}}, {{940, 0, -800}, {1000, 260, 800}}, {{-1000, 0, -800}, {1000, 260, -740}}, {{-1000, 0, 740}, {-200, 260, 800}}, {{200, 0, 740}, {1000, 260, 800}}};
const std::vector<Wall> kBlocks{{{300, 0, -740}, {940, 120, -200}}, {{180, 0, -560}, {300, 40, -380}}, {{240, 40, -560}, {300, 80, -380}}, {{-700, 0, -500}, {-560, 140, -360}}, {{-560, 0, -470}, {-460, 100, -370}},
                                {{-660, 140, -470}, {-580, 220, -390}}, {{520, 0, 320}, {680, 130, 480}}, {{-300, 0, 300}, {-240, 300, 360}}, {{240, 0, 300}, {300, 300, 360}}};

Bytes collision() {
    struct Face final {
        V3 a, b, c, n;
        std::uint32_t kind;
    };
    std::vector<Face> faces;
    const auto add = [&](const Surface& s, std::uint32_t kind) {
        for (std::size_t i = 0; i + 2U < s.size(); i += 3U)
            if (s[i].n.y >= 0.0F) faces.push_back({s[i].p, s[i + 1U].p, s[i + 2U].p, s[i].n, kind});
    };
    Surface floor, blocks, walls;
    box(floor, {-1000, -20, -800}, {1000, 0, 800});
    for (const auto& w : kBlocks) box(blocks, w.low, w.high);
    for (const auto& w : kWalls) box(walls, w.low, w.high);
    add(floor, 1U);
    add(blocks, 2U);
    add(walls, 4U);
    // One cell for all of them.
    Bytes b(0x48U);
    put(b, 0U, std::string_view{"HITS"});
    int at = 0x08;
    for (const float v : {-1000.0F, -20.0F, -800.0F, 1000.0F, 300.0F, 800.0F, 2000.0F, 320.0F, 1600.0F}) put(b, static_cast<std::size_t>(at), v), at += 4;
    for (const std::uint32_t v : {1U, 1U, 1U, static_cast<std::uint32_t>(faces.size()), 0x3CU}) put(b, static_cast<std::size_t>(at), v), at += 4;
    const auto list = static_cast<std::uint32_t>(0x48U + faces.size() * 4U + 4U);
    put(b, 0x40U, list - 8U);
    put(b, 0x44U, std::uint32_t{0x40U});
    for (std::size_t i = 0; i < faces.size(); ++i) put(b, b.size(), static_cast<std::uint32_t>(i * 0x38U));
    put(b, b.size(), 0xFFFFFFFFU);
    for (const auto& f : faces) {
        put(b, b.size(), f.kind);
        for (const auto& p : {f.a, f.b, f.c, f.n})
            for (const float v : {p.x, p.y, p.z}) put(b, b.size(), v);
        put(b, b.size(), -(f.n.x * f.a.x + f.n.y * f.a.y + f.n.z * f.a.z));
    }
    put(b, 4U, static_cast<std::uint32_t>(b.size()));
    return b;
}

Bytes stage() {
    Surface floor, walls, blocks;
    // The floor in squares, so that light and colour can change over it.
    for (int x = 0; x < 10; ++x)
        for (int z = 0; z < 8; ++z) {
            const float x0 = -1000.0F + 200.0F * static_cast<float>(x), z0 = -800.0F + 200.0F * static_cast<float>(z);
            box(floor, {x0, -20, z0}, {x0 + 200, 0, z0 + 200}, 0U, 200.0F);
        }
    for (const auto& w : kWalls) box(walls, w.low, w.high, 0U, 160.0F);
    for (const auto& w : kBlocks) box(blocks, w.low, w.high, 0U, 140.0F);
    const auto slabs = picture([](int x, int y) { return x % 8 == 0 || y % 8 == 0 ? Colour{70, 74, 70} : (x * 7 + y * 3) % 5 == 0 ? Colour{126, 132, 120} : Colour{114, 120, 108}; });
    const auto bricks = picture([](int x, int y) { return y % 4 == 0 || (x + (y / 4 % 2) * 4) % 8 == 0 ? Colour{84, 70, 64} : Colour{150, 104, 84}; });
    const auto planks = picture([](int x, int y) { return x == 0 || x == 15 || y == 0 || y == 15 ? Colour{84, 58, 30} : y % 5 == 0 ? Colour{120, 84, 44} : Colour{170, 124, 70}; });
    return archive({texture_set({slabs, bricks, planks}), model("SCM ", {{floor, 0}, {walls, 1}, {blocks, 2}}, {{-1, {}}, {0, {}}, {0, {}}}, 3), collision()});
}

struct Writer final {
    Bytes b;
    void word(std::uint16_t v) { put(b, b.size(), v); }
    void number(std::uint32_t v) { put(b, b.size(), v); }
    void real(std::initializer_list<float> v) { for (const float f : v) put(b, b.size(), f); }
    void zeros(std::size_t n) { b.resize(b.size() + n); }
    void head(std::string_view tag, std::size_t count) {
        put(b, 0U, tag);
        b.resize(4U);
        word(1U);
        word(static_cast<std::uint16_t>(count));
        zeros(8U);
    }
    void area(float x0, float z0, float x1, float z1, float floor, float height) {
        for (const auto& [x, z] : {std::pair{x0, z0}, {x1, z0}, {x1, z1}, {x0, z1}}) real({x, floor, z, 1.0F});
        real({height});
        zeros(12U);
    }
};

Bytes configuration() {
    Writer spawn, events, cameras, items, effects;
    const float spawns[][4] = {{0, 0, 640, 180}, {620, 120, -480, 270}, {-820, 0, -620, 45}};
    spawn.head("POS", std::size(spawns));
    std::uint32_t tag = 0U;
    for (const auto& s : spawns) spawn.number(tag++), spawn.real({s[0], s[1], s[2], s[3]}), spawn.zeros(28U);
    events.head("EVE", 2U);
    for (const auto& [kind, x0, z0, x1, z1, floor] : {std::tuple{1U, -200.0F, 680.0F, 200.0F, 800.0F, 0.0F}, {5U, 480.0F, -660.0F, 860.0F, -300.0F, 120.0F}}) {
        events.number(0U), events.number(kind), events.number(0U), events.zeros(20U);
        events.area(x0, z0, x1, z1, floor, 200.0F);
        events.zeros(16U);
    }
    cameras.head("CAM", 1U);
    cameras.number(0x400U), cameras.zeros(16U), cameras.number(2U), cameras.zeros(0x28U);
    cameras.area(-940, 0, 940, 740, 0, 500);
    cameras.area(-940, -740, 940, 0, 0, 500);
    items.head("ITM", 2U);
    items.number(3U), items.real({-620, 220, -430, 0});
    items.number(11U), items.real({600, 130, 400, 0});
    align(items.b, 16U);
    const float torches[][3] = {{-270, 300, 330}, {270, 300, 330}};
    effects.head("STE", std::size(torches));
    for (const auto& t : torches) effects.word(3U), effects.word(1U), effects.real({t[0], t[1], t[2], 0, 0, 0, 1, 1, 1});

    Bytes lights(0x920U);
    put(lights, 0U, std::string_view{"LIG2"});
    put(lights, 4U, std::uint16_t{0U});
    for (std::size_t c = 0; c < 3U; ++c) put(lights, 0x06U + c * 2U, std::uint16_t{70U}), put(lights, 0x0CU + c * 2U, static_cast<std::uint16_t>(150U + c * 8U));
    struct Lamp final {
        std::uint8_t flags, type;
        V3 at;
        float reach;
        std::array<std::uint16_t, 3> rgb;
    };
    const Lamp lamps[] = {{1U, 0U, {-270, 330, 330}, 800, {600, 330, 110}}, {1U, 0U, {270, 330, 330}, 800, {600, 330, 110}}, {1U, 0U, {620, 320, -460}, 800, {120, 240, 520}}, {2U, 1U, {-4000, 6000, 3000}, 0, {120, 116, 104}}};
    for (std::size_t i = 0; i < std::size(lamps); ++i) {
        const std::size_t at = 0x20U + i * 0x30U;
        const auto& l = lamps[i];
        lights[at] = l.flags;
        lights[at + 2U] = l.type;
        put(lights, at + 0x10U, l.at.x);
        put(lights, at + 0x14U, l.at.y);
        put(lights, at + 0x18U, l.at.z);
        put(lights, at + 0x1CU, l.reach > 0.0F ? 1.0F / (l.reach * l.reach) : 0.0F);
        put(lights, at + 0x20U, l.reach > 0.0F ? 1.0F / (l.reach * l.reach) : 0.0F);
        for (std::size_t c = 0; c < 3U; ++c) put(lights, at + 0x24U + c * 2U, l.rgb[c]);
    }
    return archive({lights, cameras.b, events.b, spawn.b, items.b, effects.b});
}

void write(const std::filesystem::path& path, const Bytes& bytes) {
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    std::cout << path.string() << "  " << bytes.size() << " bytes\n";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "dmc_make_samples <folder>\n";
        return 2;
    }
    const std::filesystem::path folder{argv[1]};
    std::filesystem::create_directories(folder);
    write(folder / "robot.pac", robot());
    write(folder / "st900.pac", stage());
    write(folder / "st900cfg.pac", configuration());
}
