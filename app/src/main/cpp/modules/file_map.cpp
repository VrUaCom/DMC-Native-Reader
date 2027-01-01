#include "dmcresource/file_map.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "dmcresource/collision_shapes.h"
#include "dmcresource/effect_bank.h"
#include "dmcresource/environment_collision.h"
#include "dmcresource/known_fields.h"
#include "dmcresource/motion/coat_states.h"
#include "dmcresource/motion/motion_clip.h"
#include "dmcresource/motion/motion_script.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/script_words.h"
#include "dmcresource/stage_config.h"

namespace dmcresource::file_map {
namespace {

using Bytes = std::span<const std::uint8_t>;

template <class T>
[[nodiscard]] T get(Bytes b, std::uint64_t at) noexcept {
    T v{};
    if (at <= b.size() && sizeof v <= b.size() - at) std::memcpy(&v, b.data() + at, sizeof v);
    return v;
}
[[nodiscard]] std::uint16_t u16(Bytes b, std::uint64_t at) noexcept { return get<std::uint16_t>(b, at); }
[[nodiscard]] std::uint32_t u32(Bytes b, std::uint64_t at) noexcept { return get<std::uint32_t>(b, at); }
[[nodiscard]] std::uint64_t u64(Bytes b, std::uint64_t at) noexcept { return get<std::uint64_t>(b, at); }
[[nodiscard]] float f32(Bytes b, std::uint64_t at) noexcept { return get<float>(b, at); }

[[nodiscard]] std::string number(float v) {
    char text[32];
    std::snprintf(text, sizeof text, "%.6g", static_cast<double>(v));
    return text;
}
[[nodiscard]] std::string hex(std::uint64_t v, int digits = 1) {
    char text[24];
    std::snprintf(text, sizeof text, "0x%0*llX", digits, static_cast<unsigned long long>(v));
    return text;
}
[[nodiscard]] std::string floats(Bytes b, std::uint64_t at, int count) {
    std::string out;
    for (int i = 0; i < count; ++i) out += (i == 0 ? "" : ", ") + number(f32(b, at + static_cast<std::uint64_t>(i) * 4U));
    return out;
}
[[nodiscard]] std::uint64_t row_size(Row row) noexcept {
    switch (row) {
    case Row::Float3: return 12U;
    case Row::Float4: return 16U;
    case Row::Uv: case Row::Bytes4: case Row::Colour: case Row::Key2: return 4U;
    case Row::Words: return 2U;
    case Row::Key3: return 8U;
    case Row::None: break;
    }
    return 0U;
}
[[nodiscard]] std::string row_text(Bytes b, std::uint64_t at, Row row) {
    switch (row) {
    case Row::Float3: return floats(b, at, 3);
    case Row::Float4: return floats(b, at, 4);
    case Row::Uv: return number(static_cast<float>(get<std::int16_t>(b, at)) / 4096.0F) + ", " + number(static_cast<float>(get<std::int16_t>(b, at + 2U)) / 4096.0F);
    case Row::Bytes4: case Row::Colour:
        return std::to_string(get<std::uint8_t>(b, at)) + ", " + std::to_string(get<std::uint8_t>(b, at + 1U)) + ", " +
               std::to_string(get<std::uint8_t>(b, at + 2U)) + ", " + std::to_string(get<std::uint8_t>(b, at + 3U));
    case Row::Words: return hex(u16(b, at), 4);
    case Row::Key2: case Row::Key3: return "frame " + std::to_string(u16(b, at) & 0x7FFFU) + ", value " + std::to_string(u16(b, at + 2U));
    case Row::None: break;
    }
    return {};
}

// A named stretch of the file. Order does not matter; what lies inside another
// becomes a part of it. `rest`: it reaches to the next one, its end is not in
// the file.
struct Claim final {
    std::uint64_t at{}, size{};
    std::string name, value;
    What what{What::Known};
    Row row{Row::None};
    bool rest{};
};

struct Claims final {
    Bytes b;
    std::vector<Claim> all;

    void add(std::uint64_t at, std::uint64_t size, std::string name, std::string value = {}, What what = What::Known, Row row = Row::None) {
        if (at >= b.size() || size == 0U || size > b.size() - at) return;
        all.push_back({at, size, std::move(name), std::move(value), what, row, false});
    }
    void kept(std::uint64_t at, std::uint64_t size) { add(at, size, "Kept as it is", "nothing is known to read it", What::Kept); }
    void rest(std::uint64_t at, std::string name, std::string value) {
        if (at < b.size()) all.push_back({at, 0U, std::move(name), std::move(value), What::Known, Row::None, true});
    }
    void list(std::uint64_t at, std::uint64_t count, Row row, std::string name) {
        add(at, count * row_size(row), std::move(name), std::to_string(count) + " of them", What::Known, row);
    }
    void byte(std::uint64_t at, std::string name) { add(at, 1U, std::move(name), std::to_string(get<std::uint8_t>(b, at))); }
    void word(std::uint64_t at, std::string name) { add(at, 2U, std::move(name), std::to_string(u16(b, at))); }
    void whole(std::uint64_t at, std::string name) { add(at, 4U, std::move(name), std::to_string(u32(b, at))); }
    void real(std::uint64_t at, std::string name, int count = 1) { add(at, static_cast<std::uint64_t>(count) * 4U, std::move(name), floats(b, at, count)); }
    void place(std::uint64_t at, std::string name) { add(at, 8U, std::move(name), "at " + hex(u64(b, at))); }
    void letters(std::uint64_t at, std::uint64_t size, std::string name) {
        std::string words;
        for (std::uint64_t i = at; i < at + size && i < b.size() && b[static_cast<std::size_t>(i)] != 0U; ++i) {
            const auto v = b[static_cast<std::size_t>(i)];
            words += v >= 32U && v < 127U ? static_cast<char>(v) : ' ';
        }
        while (words.ends_with(' ')) words.pop_back();
        add(at, size, std::move(name), std::move(words));
    }
    void tag(std::uint64_t at = 0U) { letters(at, 4U, "Tag"); }
    void sixteenths(std::uint64_t at, std::string name) {
        std::string out;
        for (std::uint64_t i = 0U; i < 3U; ++i) out += (i == 0U ? "" : ", ") + number(static_cast<float>(get<std::int16_t>(b, at + i * 2U)) / 16.0F);
        add(at, 6U, std::move(name), std::move(out));
    }
};

[[nodiscard]] Map tree(Claims claims, std::string_view name) {
    const Bytes b = claims.b;
    Map map;
    map.size = b.size();
    auto& all = claims.all;
    std::ranges::stable_sort(all, [](const Claim& x, const Claim& y) {
        return x.at != y.at ? x.at < y.at : (x.rest ? 0U : x.size) > (y.rest ? 0U : y.size);
    });
    map.parts.push_back({0U, b.size(), std::string{name}, {}, What::Known, Row::None, -1, {}});
    std::vector<int> open{0};
    const auto put = [&](int parent, std::uint64_t at, std::uint64_t size, std::string title, std::string value, What what, Row row) {
        const int index = static_cast<int>(map.parts.size());
        map.parts.push_back({at, size, std::move(title), std::move(value), what, row, parent, {}});
        map.parts[static_cast<std::size_t>(parent)].inside.push_back(index);
        return index;
    };
    for (std::size_t i = 0U; i < all.size(); ++i) {
        auto& c = all[i];
        if (c.rest) {
            std::uint64_t end = b.size();
            for (std::size_t j = i + 1U; j < all.size(); ++j) if (all[j].at > c.at) { end = all[j].at; break; }
            for (const int p : open) if (const auto& q = map.parts[static_cast<std::size_t>(p)]; c.at < q.at + q.size) end = std::min(end, q.at + q.size);
            c.size = end - c.at;
        }
        while (open.size() > 1U) {
            const auto& p = map.parts[static_cast<std::size_t>(open.back())];
            if (c.at + c.size <= p.at + p.size) break;
            if (c.at >= p.at + p.size) { open.pop_back(); continue; }
            open.pop_back();  // it reaches over its end: both stand side by side
        }
        const auto& above = map.parts[static_cast<std::size_t>(open.back())];
        // The same stretch twice: the first name stays.
        if (open.size() > 1U && above.at == c.at && above.size == c.size) continue;
        if (c.size == b.size()) continue;
        open.push_back(put(open.back(), c.at, c.size, std::move(c.name), std::move(c.value), c.what, c.row));
    }
    // What lies between the parts.
    const auto count = map.parts.size();
    for (std::size_t i = 0U; i < count; ++i) {
        if (map.parts[i].inside.empty() && i != 0U) continue;
        const auto inside = map.parts[i].inside;
        map.parts[i].inside.clear();
        std::uint64_t at = map.parts[i].at;
        const std::uint64_t end = at + map.parts[i].size;
        const auto gap = [&](std::uint64_t to) {
            if (to <= at) return;
            const auto hole = b.subspan(static_cast<std::size_t>(at), static_cast<std::size_t>(to - at));
            const bool zero = std::ranges::all_of(hole, [](std::uint8_t v) { return v == 0U; });
            (void)put(static_cast<int>(i), at, to - at, zero ? "Zeros" : "Not explained", {}, zero ? What::Zeros : What::Unknown, Row::None);
        };
        for (const int child : inside) {
            gap(map.parts[static_cast<std::size_t>(child)].at);
            map.parts[i].inside.push_back(child);
            at = std::max(at, map.parts[static_cast<std::size_t>(child)].at + map.parts[static_cast<std::size_t>(child)].size);
        }
        gap(end);
    }
    std::uint64_t reached = 0U;  // parts may share bytes: each counts once
    const auto walk = [&](const auto& self, int index) -> void {
        const auto& p = map.parts[static_cast<std::size_t>(index)];
        if (!p.inside.empty()) { for (const int c : p.inside) self(self, c); return; }
        const auto end = p.at + p.size;
        const auto from = std::max(p.at, reached);
        if (end <= from) return;
        (p.what == What::Known ? map.known : p.what == What::Kept ? map.kept : p.what == What::Zeros ? map.zeros : map.unknown) += end - from;
        reached = end;
    };
    walk(walk, 0);
    return map;
}

// ---- the formats -----------------------------------------------------------

void nodes(Claims& c, std::uint64_t block, std::uint64_t count) {
    c.add(block, 0x20U, "Bones, head");
    const char* const names[] = {"Parent of each bone", "Order of the bones", "What hangs on each bone", "Where each bone stands"};
    for (std::uint64_t i = 0U; i < 4U; ++i) {
        const auto at = u32(c.b, block + i * 4U);
        c.add(block + i * 4U, 4U, std::string{names[i]} + ", place", hex(at) + " from here");
        if (at == 0U) continue;
        if (i < 3U) { c.add(block + at, count, names[i], std::to_string(count) + " bones"); continue; }
        c.add(block + at, count * 0x20U, names[i], std::to_string(count) + " bones");
        for (std::uint64_t n = 0U; n < count; ++n) {
            const auto o = block + at + n * 0x20U;
            c.add(o, 0x20U, "Bone " + std::to_string(n));
            c.real(o, "Place from its parent", 3);
            c.real(o + 0x0CU, "Length of it");
            c.real(o + 0x10U, "Turned by (radians)", 3);
            c.kept(o + 0x1CU, 4U);
        }
    }
}

// MOD, EFM and SCM: one layout; the last two streams differ.
void model(Claims& c, bool stage) {
    const Bytes b = c.b;
    c.add(0U, 0x40U, "Head");
    c.tag();
    c.real(4U, "Version");
    c.byte(0x10U, "Objects");
    c.byte(0x11U, "Bones");
    c.byte(0x12U, "Textures");
    c.byte(0x13U, stage ? "Bone the light is measured at" : "Bone used when a script names none");
    c.whole(0x14U, "Number of the file");
    c.place(0x20U, "Bones, place");
    for (const auto& [at, size] : {std::pair{8U, 8U}, {0x18U, 8U}, {0x28U, 0x18U}}) c.kept(at, size);
    const bool effect = !stage && b.size() > 3U && std::memcmp(b.data(), "EFM", 3U) == 0;
    const std::uint64_t objects = get<std::uint8_t>(b, 0x10U);
    c.add(0x40U, objects * 0x40U, "Objects");
    for (std::uint64_t i = 0U; i < objects; ++i) {
        const auto o = 0x40U + i * 0x40U;
        const std::string mine = "Object " + std::to_string(i);
        const std::uint64_t meshes = get<std::uint8_t>(b, o), table = u64(b, o + 8U);
        c.add(o, 0x40U, mine);
        c.byte(o, "Meshes");
        c.byte(o + 1U, "Transparency");
        c.word(o + 2U, "Vertices");
        c.kept(o + 4U, 4U);
        c.place(o + 8U, "Meshes, place");
        c.add(o + 0x10U, 4U, "Flags", hex(u32(b, o + 0x10U), 8));
        c.kept(o + 0x14U, 0x1CU);
        c.real(o + 0x30U, "Middle of the ball around it", 3);
        c.real(o + 0x3CU, "Size of the ball around it");
        if (meshes > 1U) c.add(table, meshes * 0x50U, mine + ", meshes");
        for (std::uint64_t m = 0U; m < meshes; ++m) {
            const auto r = table + m * 0x50U;
            if (r + 0x50U > b.size()) break;
            const std::string here = mine + ", mesh " + std::to_string(m);
            const std::uint64_t count = u16(b, r);
            c.add(r, 0x50U, here);
            c.word(r, "Vertices");
            c.word(r + 2U, "Texture");
            c.add(r + 4U, 8U, "Part of the texture it repeats", std::to_string(u16(b, r + 4U)) + ", " + std::to_string(u16(b, r + 6U)) + ", " +
                                                                   std::to_string(u16(b, r + 8U)) + ", " + std::to_string(u16(b, r + 10U)));
            c.kept(r + 0x0CU, 4U);
            struct Stream { std::uint64_t at; Row row; const char* name; };
            const auto stream = [&](const Stream& s) {
                const auto to = u64(b, r + s.at);
                c.add(r + s.at, 8U, std::string{s.name} + ", place", to == 0U ? "none" : "at " + hex(to));
                if (to != 0U) c.list(to, count, s.row, here + ": " + s.name);
            };
            stream({0x10U, Row::Float3, "points"});
            stream({0x18U, Row::Float3, "normals"});
            stream({0x20U, Row::Uv, "texture coordinates"});
            if (stage) {
                c.add(r + 0x28U, 8U, "Length of the rest", std::to_string(u64(b, r + 0x28U)));
                c.kept(r + 0x30U, 8U);
                stream({0x38U, Row::Colour, "colours, and where a strip ends"});
            } else {
                stream({0x28U, Row::Bytes4, "bones of each point"});
                stream({0x30U, Row::Words, "weights, and where a strip ends"});
                if (effect) stream({0x38U, Row::Colour, "colours"});
                else c.kept(r + 0x38U, 8U);
            }
            const auto triangles = u64(b, r + 0x40U);
            c.add(r + 0x40U, 8U, "Room for the triangles, place", hex(triangles) + " from the mesh");
            c.whole(r + 0x48U, "Triangle numbers (the game counts them)");
            c.kept(r + 0x4CU, 4U);
            if (triangles != 0U && triangles < b.size()) c.rest(r + triangles, here + ": room for the triangles", "the game fills it");
        }
    }
    if (const auto block = u64(b, 0x20U); block != 0U && block < b.size()) nodes(c, block, get<std::uint8_t>(b, 0x11U));
}

void shadow(Claims& c) {
    const Bytes b = c.b;
    c.add(0U, 0x20U, "Head");
    c.tag();
    c.real(4U, "Version");
    c.byte(0x10U, "Shapes");
    c.byte(0x11U, "Bones of the model");
    for (std::uint64_t i = 0U; i < get<std::uint8_t>(b, 0x10U); ++i) {
        const auto o = 0x20U + i * 0x40U;
        const std::string mine = "Shape " + std::to_string(i);
        const std::uint64_t points = u16(b, o), triangles = u16(b, o + 2U);
        c.add(o, 0x40U, mine);
        c.word(o, "Points");
        c.word(o + 2U, "Triangles");
        const char* const names[] = {"triangles", "neighbours of each triangle", "points", "bone of each point"};
        const std::uint64_t sizes[] = {triangles * 16U, triangles * 8U, points * 16U, points};
        for (std::uint64_t k = 0U; k < 4U; ++k) {
            c.place(o + 0x10U + k * 8U, std::string{names[k]} + ", place");
            c.add(u64(b, o + 0x10U + k * 8U), sizes[k], mine + ": " + names[k], std::to_string(k < 2U ? triangles : points) + " of them",
                  What::Known, k == 2U ? Row::Float4 : Row::None);
        }
    }
}

void motion(Claims& c) {
    const Bytes b = c.b;
    const auto read = dmcresource::motion::parse_motion(std::as_bytes(b));
    if (!read.ok()) return;
    const auto& d = *read.document;
    c.add(0U, d.header_size, "Head");
    c.add(0U, 4U, "Size of the head", std::to_string(u32(b, 0U)));
    c.tag(4U);
    c.kept(8U, 4U);
    c.real(0x0CU, "Length in frames");
    c.real(0x10U, "Frame a repeat starts at, when set (not proven)");
    c.real(0x14U, "Length in frames, again");
    c.word(0x18U, "Flags");
    c.word(0x1AU, "Tracks");
    c.word(0x1CU, "Bones");
    c.list(0x1EU, d.channel_domain_count, Row::Words, "What moves of each bone");
    // Which bone and which of its nine values each track turns.
    std::vector<std::string> owner;
    const char* const channel[] = {"place x", "place y", "place z", "turn x", "turn y", "turn z", "scale x", "scale y", "scale z"};
    for (std::size_t bone = 0U; bone < d.channel_masks.size(); ++bone)
        for (unsigned bit = 0U; bit < 9U; ++bit)
            if ((d.channel_masks[bone] >> bit & 1U) != 0U) owner.push_back("bone " + std::to_string(bone) + " " + channel[bit]);
    for (std::size_t i = 0U; i < d.tracks.size(); ++i) {
        const auto& t = d.tracks[i];
        c.add(t.offset, t.span, "Track " + std::to_string(i) + (i < owner.size() ? ": " + owner[i] : ""), std::to_string(t.key_count) + " keys");
        c.add(t.offset, 2U, "Size of the track", std::to_string(t.span));
        c.add(t.offset + 2U, 2U, "Keys", std::to_string(t.key_count));
        c.add(t.offset + 4U, 2U, "How the keys are packed", std::to_string(t.compression));
        c.add(t.offset + 6U, 2U, "First frame", std::to_string(t.start_time_raw));
        const std::uint64_t head = t.compression == 3U ? 0x20U : 0x10U;
        c.real(t.offset + 8U, "Lowest value and step of the packing", static_cast<int>(std::min<std::size_t>(t.quantization_float_count, 6U)));
        c.list(t.offset + head, t.key_count, t.compression == 3U ? Row::Key3 : Row::Key2, "Keys");
    }
}

void walls(Claims& c, std::string_view name) {
    const Bytes b = c.b;
    c.add(0U, 0x44U, "Head");
    c.tag();
    c.add(4U, 4U, "End of the file", hex(u32(b, 4U)));
    c.real(8U, "Lowest corner", 3);
    c.real(0x14U, "Highest corner", 3);
    c.add(0x20U, 12U, "Size of a cell");
    c.add(0x2CU, 12U, "Cells each way", std::to_string(u32(b, 0x2CU)) + ", " + std::to_string(u32(b, 0x30U)) + ", " + std::to_string(u32(b, 0x34U)));
    c.whole(0x38U, "Triangles");
    const std::uint64_t cells = 8U + std::uint64_t{u32(b, 0x3CU)}, first = 8U + std::uint64_t{u32(b, 0x40U)};
    c.add(0x3CU, 4U, "Cells, place", "at " + hex(cells));
    c.add(0x40U, 4U, "Triangles, place", "at " + hex(first));
    const auto source = environment_collision::parse(name, 0U, b);
    if (!source) return;
    const std::uint64_t count = std::uint64_t{u32(b, 0x2CU)} * u32(b, 0x30U) * u32(b, 0x34U);
    c.add(cells, count * 4U, "Where the list of each cell stands", std::to_string(count) + " cells");
    if (first > cells + count * 4U) c.add(cells + count * 4U, first - cells - count * 4U, "Triangles near each cell", "a list ends with -1");
    c.add(first, source->triangles.size() * 0x38U, "Triangles", std::to_string(source->triangles.size()) + " of them");
    for (std::size_t i = 0U; i < source->triangles.size(); ++i) {
        const auto o = first + i * 0x38U;
        c.add(o, 0x38U, "Triangle " + std::to_string(i), "lets through " + environment_collision::lets_through(source->triangles[i].flags));
        c.add(o, 4U, "Flags", hex(u32(b, o), 8));
        c.real(o + 4U, "First point", 3);
        c.real(o + 0x10U, "Second point", 3);
        c.real(o + 0x1CU, "Third point", 3);
        c.real(o + 0x28U, "Way it faces", 3);
        c.real(o + 0x34U, "Distance of its plane");
    }
}

void shapes(Claims& c) {
    const Bytes b = c.b;
    const auto read = collision::parse_shapes(b);
    for (std::size_t i = 0U; i < read.size(); ++i) {
        const auto o = i * collision::kShapeRecordSize;
        const auto type = static_cast<collision::ShapeType>(read[i].type);
        c.add(o, collision::kShapeRecordSize, "Shape " + std::to_string(i));
        c.add(o, 1U, "Kind", type == collision::ShapeType::Sphere ? "ball" : type == collision::ShapeType::Box ? "box"
                             : type == collision::ShapeType::Capsule ? "capsule" : std::to_string(read[i].type));
        switch (type) {
        case collision::ShapeType::Sphere: c.real(o + 0x10U, "Middle", 3); c.real(o + 0x20U, "Radius"); break;
        case collision::ShapeType::Box: c.real(o + 0x10U, "Middle", 3); c.real(o + 0x1CU, "Turned by (degrees)", 3); c.real(o + 0x28U, "Half of each side", 3); break;
        case collision::ShapeType::Capsule: c.real(o + 0x10U, "One end", 3); c.real(o + 0x20U, "Other end", 3); c.real(o + 0x30U, "Radius"); break;
        default: break;
        }
    }
}

void attacks(Claims& c) {
    const auto read = collision::parse_attack_index(c.b);
    for (std::size_t i = 0U; i < read.size(); ++i) {
        const auto& e = read[i];
        if (e.mask == 0U && e.bone == 0U && e.shape == 0U) continue;
        c.add(i * 4U, 4U, "Place " + std::to_string(i), "bone " + std::to_string(e.bone) + ", shape " + std::to_string(e.shape) +
              ((e.mask & 1U) != 0U ? ", strikes" : "") + ((e.mask & 2U) != 0U ? ", can be struck" : "") + ((e.mask & 4U) != 0U ? ", pushes" : ""));
    }
}

void picture(Claims& c, std::uint64_t at, std::uint64_t size, const std::string& name) {
    const Bytes b = c.b;
    if (at + 128U > b.size() || size < 128U || std::memcmp(b.data() + at, "DDS ", 4U) != 0) return;
    const auto width = u32(b, at + 16U), height = u32(b, at + 12U), levels = std::max(1U, u32(b, at + 28U));
    if (!name.empty()) c.add(at, size, name, std::to_string(width) + " x " + std::to_string(height));
    c.add(at, 128U, "Picture's head");
    c.add(at, 4U, "Tag", "DDS ");
    c.whole(at + 4U, "Size of the head");
    c.add(at + 8U, 4U, "Which values are set", hex(u32(b, at + 8U), 8));
    c.whole(at + 12U, "Height");
    c.whole(at + 16U, "Width");
    c.whole(at + 20U, "Bytes of the largest picture");
    c.whole(at + 28U, "Copies, each half the size");
    c.add(at + 80U, 4U, "Kind of pixels", hex(u32(b, at + 80U), 8));
    const std::string code{reinterpret_cast<const char*>(b.data() + at + 84U), 4U};
    if (u32(b, at + 84U) != 0U) c.letters(at + 84U, 4U, "Packed as");
    c.whole(at + 88U, "Bits of a pixel");
    std::uint64_t o = at + 128U;
    std::uint64_t block = code == "DXT1" ? 8U : code == "DXT3" || code == "DXT5" || code == "ATI2" || code == "BC5U" ? 16U : code == "ATI1" || code == "BC4U" ? 8U : 0U;
    if (code == "DX10") { c.add(o, 20U, "Second head (DX10)", "pixel format " + std::to_string(u32(b, o))); o += 20U; }
    const std::uint64_t end = at + size;
    for (std::uint32_t l = 0U; block != 0U && l < levels && l < 16U; ++l) {
        const std::uint64_t w = std::max(1U, width >> l), h = std::max(1U, height >> l), bytes = (w + 3U) / 4U * ((h + 3U) / 4U) * block;
        if (o + bytes > end) break;
        c.add(o, bytes, l == 0U ? "Pixels" : "Smaller copy " + std::to_string(l), std::to_string(w) + " x " + std::to_string(h));
        o += bytes;
    }
    if (block == 0U && o < end) c.add(o, end - o, "Pixels");
}

void lines_of_text(Claims& c) {
    const Bytes b = c.b;
    std::size_t at = 0U, line = 1U;
    while (at < b.size() && line <= 4000U) {
        std::size_t end = at;
        while (end < b.size() && b[end] != '\n' && b[end] != 0U) ++end;
        if (end < b.size() && b[end] == '\n') ++end;
        if (end == at) break;  // the zeros after the text
        std::string words{reinterpret_cast<const char*>(b.data()) + at, std::min<std::size_t>(end - at, 120U)};
        for (char& ch : words) if (static_cast<unsigned char>(ch) < 32U || static_cast<unsigned char>(ch) >= 127U) ch = ' ';
        while (!words.empty() && words.back() == ' ') words.pop_back();
        c.add(at, end - at, "Line " + std::to_string(line++), std::move(words));
        at = end;
    }
}

void lamps(Claims& c) {
    c.add(0U, 0x20U, "Head");
    c.tag();
    c.byte(4U, "Lights a model keeps");
    const auto colour = [&c](std::uint64_t at, std::string name) {
        c.add(at, 6U, std::move(name), std::to_string(u16(c.b, at)) + ", " + std::to_string(u16(c.b, at + 2U)) + ", " + std::to_string(u16(c.b, at + 4U)));
    };
    colour(6U, "Light from all sides, for what asks for it");
    colour(0x0CU, "Light from all sides");
    for (std::uint64_t i = 0U; 0x20U + (i + 1U) * 0x30U <= c.b.size(); ++i) {
        const auto o = 0x20U + i * 0x30U;
        const bool used = std::ranges::any_of(c.b.subspan(static_cast<std::size_t>(o), 0x30U), [](std::uint8_t v) { return v != 0U; });
        c.add(o, 0x30U, "Light " + std::to_string(i) + (used ? "" : " (not used)"));
        if (!used) continue;
        c.add(o, 1U, "Flags", hex(c.b[static_cast<std::size_t>(o)], 2));
        c.byte(o + 1U, "Colour modifier");
        c.byte(o + 2U, "Kind");
        c.real(o + 0x10U, "Place", 3);
        c.real(o + 0x1CU, "Fading");
        c.real(o + 0x20U, "Ranking");
        colour(o + 0x24U, "Colour");
    }
}

// ---- a stage's configuration ----
void head_of_config(Claims& c, const char* what) {
    c.add(0U, 0x10U, "Head");
    c.tag();
    c.word(4U, "Version");
    c.word(6U, what);
}
[[nodiscard]] std::uint64_t counted(const Claims& c, std::uint64_t record) {
    return std::min<std::uint64_t>(u16(c.b, 6U), (c.b.size() - std::min<std::size_t>(c.b.size(), 0x10U)) / record);
}
void entrances(Claims& c) {
    head_of_config(c, "Places");
    for (std::uint64_t i = 0U; i < counted(c, 0x30U); ++i) {
        const auto o = 0x10U + i * 0x30U;
        c.add(o, 0x30U, "Place " + std::to_string(i));
        c.whole(o, "Number");
        c.real(o + 4U, "Where", 3);
        c.real(o + 0x10U, "The player faces (degrees)");
        c.real(o + 0x14U, "The camera stands, from there (degrees)");
    }
}
void zones(Claims& c) {
    head_of_config(c, "Zones");
    for (std::uint64_t i = 0U; i < counted(c, 0x80U); ++i) {
        const auto o = 0x10U + i * 0x80U;
        const auto kind = u32(c.b, o + 4U);
        c.add(o, 0x80U, "Zone " + std::to_string(i), stage_config::zone_meaning(kind));
        c.whole(o, "Number");
        c.whole(o + 4U, "What it does");
        c.whole(o + 8U, "With");
        if (kind == 2U) {
            c.real(o + 0x0CU, "Clear near and far (255: clear)", 2);
            c.real(o + 0x14U, "Near and far", 2);
            c.add(o + 0x1CU, 4U, "Colour of the fog", row_text(c.b, o + 0x1CU, Row::Colour));
        }
        c.list(o + 0x20U, 4U, Row::Float4, "Corners on the floor");
        c.real(o + 0x60U, "Height it reaches");
    }
}
void items(Claims& c) {
    head_of_config(c, "Items");
    for (std::uint64_t i = 0U; i < counted(c, 0x14U); ++i) {
        const auto o = 0x10U + i * 0x14U;
        c.add(o, 0x14U, "Item " + std::to_string(i));
        c.whole(o, "Which item");
        c.real(o + 4U, "Where", 3);
        c.real(o + 0x10U, "Turned by");
    }
}
void stage_effects(Claims& c) {
    head_of_config(c, "Effects");
    for (std::uint64_t i = 0U; i < counted(c, 0x28U); ++i) {
        const auto o = 0x10U + i * 0x28U;
        c.add(o, 0x28U, "Effect " + std::to_string(i));
        c.word(o, "Kind");
        c.word(o + 2U, "Number");
        c.real(o + 4U, "Where", 3);
        c.real(o + 0x10U, "Turned by (degrees)", 3);
        c.real(o + 0x1CU, "Size", 3);
    }
}
void fights(Claims& c) {
    const auto read = stage_config::read_est(c.b);
    if (!read.ok()) return;
    const auto& d = read.document;
    head_of_config(c, "Fights");
    c.add(8U, 4U, "Table of the fights, place", "at " + hex(d.table_offset));
    c.add(d.table_offset, std::uint64_t{d.header.count} * stage_config::kEstModes * 4U, "Table of the fights");
    for (std::size_t r = 0U; r < d.rows.size(); ++r) {
        const auto o = d.table_offset + r * stage_config::kEstModes * 4U;
        c.add(o, stage_config::kEstModes * 4U, "Fight " + std::to_string(r));
        for (std::size_t m = 0U; m < stage_config::kEstModes; ++m)
            c.add(o + m * 4U, 4U, stage_config::kEstModeNames[m], d.rows[r][m] < 0 ? "none" : "program " + std::to_string(d.rows[r][m]) + " at " + hex(u32(c.b, o + m * 4U)));
    }
    for (std::size_t p = 0U; p < d.programs.size(); ++p) {
        const auto& program = d.programs[p];
        std::uint64_t end = program.offset;
        for (const auto& command : program.commands) {
            const auto word = script_words::wave(command.code);
            const auto size = 4U + command.arguments.size() * 4U;
            c.add(command.offset, size, word.name.empty() ? "Command " + std::to_string(command.code) : std::string{word.name}, script_words::arguments(word, command.arguments));
            end = command.offset + size;
        }
        if (program.terminated) { c.add(end, 4U, "End"); end += 4U; }
        c.add(program.offset, end - program.offset, "Program " + std::to_string(p));
    }
}

// Lists of places (two bytes each, ended by FFFF), then what they point to.
void script(Claims& c) {
    const Bytes b = c.b;
    const auto read = motion::MotionScriptFile::parse(b);
    if (!read) return;
    c.add(0U, 6U, "Head");
    const char* const heads[] = {"Actions, place", "Motions, place", "Third place"};
    for (std::uint64_t i = 0U; i < 3U; ++i) c.add(i * 2U, 2U, heads[i], hex(u16(b, i * 2U)));
    const auto lists = [&](std::uint64_t table, std::string_view group, const auto& row) {
        for (std::uint64_t bank = 0U; bank < 64U; ++bank) {
            const auto entry = u16(b, table + bank * 2U);
            if (entry == 0xFFFFU || table + entry >= b.size()) { c.add(table, bank * 2U + 2U, std::string{group} + ": groups, places", std::to_string(bank) + " of them"); return; }
            const auto sub = table + entry;
            std::uint64_t n = 0U;
            for (; n < 1024U && sub + n * 2U + 2U <= b.size(); ++n) {
                const auto at = u16(b, sub + n * 2U);
                if (at == 0xFFFFU) break;
                if (sub + at < b.size()) row(sub + at, bank, n);
            }
            c.add(sub, n * 2U + 2U, std::string{group} + " of group " + std::to_string(bank) + ", places", std::to_string(n) + " of them");
        }
    };
    const auto table = [&](std::uint64_t at) { return read->nested() ? at + u16(b, at) : at; };
    lists(table(u16(b, 0U)), "Actions", [&](std::uint64_t at, std::uint64_t bank, std::uint64_t n) {
        c.rest(at, "Action " + std::to_string(bank) + "/" + std::to_string(n), {});
    });
    if (!read->has_resources()) return;
    lists(table(u16(b, 2U)), "Motions", [&](std::uint64_t at, std::uint64_t bank, std::uint64_t n) {
        const auto rows = read->resource_row(static_cast<std::size_t>(bank), static_cast<std::size_t>(n));
        std::string ids;
        for (const auto& r : rows) ids += (ids.empty() ? "" : ", ") + std::to_string(r.id);
        c.add(at, 2U + rows.size() * 6U, "Motions of row " + std::to_string(bank) + "/" + std::to_string(n), ids.empty() ? "none" : "motion " + ids);
    });
}

void coat(Claims& c) {
    const Bytes b = c.b;
    const auto read = motion::CoatStates::parse(b);
    if (!read) return;
    const std::uint64_t data = read->count() * 4U;
    c.add(0U, data, "Where each state stands", std::to_string(data / 4U) + " states");
    for (std::uint64_t i = 0U; i < data / 4U; ++i) {
        const auto o = u16(b, i * 4U + 2U), first = u16(b, i * 4U);
        c.add(i * 4U, 4U, "State " + std::to_string(i), "at " + hex(o) + ", and " + hex(first));
        c.add(first, 0x14U, "First numbers of state " + std::to_string(i), "nothing is known to read them", What::Kept);
        c.add(o, 0x14U, "Numbers of state " + std::to_string(i));
        c.real(o, "Stiffness");
        c.real(o + 4U, "Pull up and down");
        c.real(o + 8U, "Wind", 3);
    }
}

// ---- cameras ----
void flights(Claims& c) {
    head_of_config(c, "Flights");
    for (std::uint64_t i = 0U; i < counted(c, 0x410U); ++i) {
        const auto o = 0x10U + i * 0x410U;
        const auto used = std::to_string(get<std::uint8_t>(c.b, o + 0x400U)) + " used";
        c.add(o, 0x410U, "Flight " + std::to_string(i));
        c.add(o, 0x180U, "Points of the eye", used, What::Known, Row::Float3);
        c.add(o + 0x180U, 0x180U, "Points it looks at", used, What::Known, Row::Float3);
        c.add(o + 0x300U, 0x80U, "Angle of view at each (radians)", used);
        c.add(o + 0x380U, 0x80U, "Roll at each (radians)", used);
        c.byte(o + 0x400U, "Points used");
        c.whole(o + 0x404U, "Length in frames");
    }
}
void cameras(Claims& c) {
    head_of_config(c, "Cameras");
    for (const auto& shot : stage_config::read_cam_shots(c.b)) {
        const auto o = shot.offset;
        c.add(o, 0x40U, "Head of the camera");
        c.byte(o, "Running number (nobody reads it)");
        c.byte(o + 1U, "Kind");
        c.byte(o + 2U, "Shadows while it is on");
        c.byte(o + 6U, "Only in the air raid");
        c.byte(o + 0x14U, "Zones");
        c.add(o + 0x15U, 32U, "Glides from camera, in frames (16 pairs)");
        c.byte(o + 0x35U, "Priority (the least wins)");
        c.byte(o + 0x3CU, "Group of screen effects");
        const auto body = o + 0x40U;
        const bool rail = shot.kind == stage_config::CamKind::Rail;
        if (rail || shot.kind == stage_config::CamKind::Fixed || shot.kind == stage_config::CamKind::Carried) {
            c.byte(body, "Aim held");
            c.byte(body + 1U, "What it looks at");
            c.byte(body + 2U, "Distance moves the eye");
            c.byte(body + 3U, "While the player jumps");
            c.real(body + 4U, "Angle in a fight, times");
            const auto aims = body + (rail ? 0x10U : 0x20U);
            if (!rail) c.real(body + 0x10U, "Fixed aim", 3);
            c.real(aims, "Aim along the player's own axes", 3);
            c.real(aims + 0x10U, "Aim beside the player", 3);
            c.real(aims + 0x20U, "Near, far, and the angle at each, times", 4);
            if (rail) {
                c.list(body + 0x40U, 32U, Row::Float3, "Rail of the eye");
                c.list(body + 0x1C0U, 32U, Row::Float3, "Rail of the aim");
                c.add(body + 0x340U, 0x80U, "Angle of view at each (radians)");
                c.add(body + 0x3C0U, 0x80U, "Roll at each (radians)");
                c.byte(body + 0x440U, "Points used");
            } else {
                c.real(body + 0x50U, "Eye", 3);
                c.real(body + 0x60U, "Angle of view (radians)");
                c.real(body + 0x64U, "Roll (radians)");
            }
        }
        for (std::size_t z = 0U; z < shot.zones.size(); ++z) {
            const auto at = shot.zones[z].offset;
            c.add(at, 0x50U, "Zone " + std::to_string(z));
            c.list(at, 4U, Row::Float4, "Corners on the floor");
            c.real(at + 0x40U, "Height it reaches");
        }
    }
}
void scene_camera(Claims& c) {
    const Bytes b = c.b;
    if (b.size() < 0x64U) return;
    c.add(0U, 0x60U, "Head");
    c.tag(4U);
    c.add(8U, 4U, "Which values move", hex(u32(b, 8U)));
    c.real(0x10U, "First and last frame, twice", 4);
    const char* const names[] = {"group x", "group y", "group z", "group turn x", "group turn y", "group turn z", "eye x", "eye y", "eye z",
                                 "aim x", "aim y", "aim z", "angle of view", "roll"};
    for (std::uint64_t i = 0U; i < 14U; ++i) c.real(0x20U + i * 4U, std::string{"At rest: "} + names[i]);
    c.whole(0x60U, "Tracks");
    std::uint64_t at = 0x64U;
    unsigned channel = 0U;
    for (std::uint32_t t = 0U; t < u32(b, 0x60U) && at + 8U <= b.size(); ++t, ++channel) {
        while (channel < 14U && (u32(b, 8U) >> channel & 1U) == 0U) ++channel;
        const std::uint64_t size = u16(b, at), keys = u16(b, at + 2U), stride = b[static_cast<std::size_t>(at) + 4U] == 1U ? 16U : 8U;
        if (channel >= 14U || size < 8U) return;
        c.add(at, size, std::string{"Track: "} + names[channel], std::to_string(keys) + " keys");
        c.word(at, "Size of the track");
        c.word(at + 2U, "Keys");
        c.byte(at + 4U, "Curved");
        for (std::uint64_t k = 0U; k < keys; ++k)
            c.add(at + 8U + k * stride, stride, "Key " + std::to_string(k), "frame " + std::to_string(u32(b, at + 8U + k * stride) & 0x7FFFU) + ", value " + number(f32(b, at + 12U + k * stride)));
        at += size;
    }
}
void shown_parts(Claims& c) {
    const Bytes b = c.b;
    if (b.size() < 0x20U) return;
    const std::uint64_t head = u32(b, 0U), count = b[0x1CU];
    c.add(0U, head, "Head");
    c.whole(0U, "Size of the head");
    c.tag(4U);
    c.real(0x0CU, "First and last frame, twice", 4);
    c.byte(0x1CU, "Parts");
    c.add(0x1DU, count, "Which parts have a track");
    c.whole(head, "Tracks");
    std::uint64_t at = head + 4U, part = 0U;
    for (std::uint32_t t = 0U; t < u32(b, head) && at + 16U <= b.size(); ++t, ++part) {
        while (part < count && get<std::uint8_t>(b, 0x1DU + part) == 0U) ++part;
        const std::uint64_t size = u16(b, at);
        if (part >= count || size < 16U) return;
        c.add(at, size, "Part " + std::to_string(part), std::to_string(u16(b, at + 2U)) + " keys");
        c.word(at, "Size of the track");
        c.word(at + 2U, "Keys");
        c.whole(at + 4U, "Kind");
        c.real(at + 8U, "Least and most value (shown below 0)", 2);
        c.add(at + 16U, std::uint64_t{u16(b, at + 2U)} * 4U, "Keys", "frame and value, the high byte first");
        at += size;
    }
}

// ---- effects ----
void colour_track(Claims& c, std::uint64_t at) {
    c.add(at, 0x53U, "Colours over its life", c.b[static_cast<std::size_t>(at) + 0x50U] != 0U ? "used" : "not used");
    for (std::uint64_t k = 0U; k < 4U; ++k) {
        c.word(at + k * 20U, "Step " + std::to_string(k) + ", frames");
        c.list(at + k * 20U + 4U, 4U, Row::Colour, "Step " + std::to_string(k) + ", colours");
    }
    c.byte(at + 0x50U, "Used");
    c.byte(at + 0x51U, "Begins again");
    c.byte(at + 0x52U, "Softly");
}
void effect(Claims& c, char kind) {
    const Bytes b = c.b;
    for (const auto fields : known_fields::effect_record_fields(kind, b)) {
        for (const auto& f : fields) {
            auto value = known_fields::value_text(b, f);
            if (const auto cut = value.rfind("  (+0x"); cut != std::string::npos) value.resize(cut);
            const auto size = f.as == known_fields::As::Byte ? 1U : f.as == known_fields::As::Half ? 2U : 4U;
            c.add(f.at, size, std::string{f.name}, std::move(value));
        }
    }
    if (kind == 'V' && b.size() >= 0x30U) {
        const auto count = std::min<std::uint64_t>(u16(b, 0U), 64U);
        c.word(0U, "Parts");
        for (std::uint64_t i = 0U; i < count; ++i) {
            const auto o = 4U + i * 0x2CU;
            if (o + 0x2CU > b.size()) break;
            const auto what = b[static_cast<std::size_t>(o)];
            c.add(o, 0x2CU, "Part " + std::to_string(i + 1U), std::string{what < 4U ? "PEGV"[what] : '?'} + " " + std::to_string(u16(b, o + 2U)));
            c.byte(o, "Kind (0 P, 1 E, 2 G, 3 V)");
            c.word(o + 2U, "Number of the record");
            c.add(o + 4U, 2U, "Starts after frames", std::to_string(get<std::int16_t>(b, o + 4U)));
            c.real(o + 8U, "Where", 3);
            c.real(o + 0x14U, "Turned by (degrees)", 3);
            c.real(o + 0x20U, "Size", 3);
        }
    }
    if (kind == 'P' && b.size() >= 0x150U && u32(b, 0U) == 2U) {
        const std::uint64_t d = std::uint64_t{u32(b, 0x10U)} + 0x10U;
        if (d + 0x130U > b.size()) return;
        c.whole(0U, "Version");
        c.add(0x10U, 4U, "Particles, place", hex(u32(b, 0x10U)) + " from 0x10");
        c.add(0x14U, 4U, "List of layers, place", hex(u32(b, 0x14U)) + " from 0x10");
        c.add(d, 0x130U, "Particles");
        const auto cls = b[static_cast<std::size_t>(d) + 1U];
        c.byte(d + 1U, "Class");
        c.letters(d + 2U, 14U, "Name");
        c.real(d + 0x20U, "Where", 3);
        c.real(d + 0x30U, "Turned by", 3);
        c.real(d + 0x40U, "Size", 3);
        c.add(d + 0x52U, 18U, "Moves, turns and grows each frame");
        c.byte(d + 0x65U, "Mixing");
        c.whole(d + 0x68U, "Lives, frames");
        colour_track(c, d + 0x6CU);
        c.word(d + 0xC0U, "Layers");
        if (cls == 3U) {
            c.sixteenths(d + 0xE2U, "Push outwards");
            c.sixteenths(d + 0xEEU, "Push one way");
            c.real(d + 0xF4U, "Slowed by, each frame", 3);
            c.sixteenths(d + 0x100U, "Start in a box of");
            c.real(d + 0x10CU, "Falls faster by, each frame");
            c.sixteenths(d + 0x116U, "Empty middle of the box");
            c.real(d + 0x11CU, "The slowing itself fades by", 3);
        }
        for (std::uint64_t i = 0U; i < std::min<std::uint64_t>(u16(b, d + 0xC0U), 8U); ++i) {
            const std::uint64_t l = std::uint64_t{u32(b, 0x18U + i * 4U)} + 0x10U;
            const std::string mine = "Layer " + std::to_string(i);
            c.add(0x18U + i * 4U, 4U, mine + ", place", hex(u32(b, 0x18U + i * 4U)) + " from 0x10");
            if (l + 0xA0U > b.size()) continue;
            c.add(l, 0xA0U, mine);
            c.real(l, "Where", 3);
            c.real(l + 0x10U, "Turned by", 3);
            c.real(l + 0x20U, "Size", 3);
            c.add(l + 0x30U, 18U, "Moves, turns and grows each frame");
            c.byte(l + 0x45U, "Mixing");
            colour_track(c, l + 0x48U);
        }
    }
}
// A bank's list of records, and the head of the archive of them.
void bank(Claims& c) {
    const Bytes b = c.b;
    const std::uint64_t list = u32(b, 8U), inner = u32(b, 12U);
    if (u32(b, 4U) < 2U || list >= inner || inner + 8U > b.size()) return;
    std::uint64_t end = list;
    while (end < inner && b[static_cast<std::size_t>(end)] != 0U) ++end;
    c.add(list, end - list, "List of the records", "a letter and a number each");
    const std::uint64_t slots = u32(b, inner + 4U);
    if (slots > (b.size() - inner - 8U) / 4U) return;
    c.add(inner, 8U + slots * 4U, "Head of the records");
    c.tag(inner);
    c.whole(inner + 4U, "Places for records");
    for (std::uint64_t i = 0U; i < slots; ++i)
        c.add(inner + 8U + i * 4U, 4U, "Record " + std::to_string(i) + ", place", hex(u32(b, inner + 8U + i * 4U)) + " from " + hex(inner));
    if (const auto read = effect_bank::parse_bank(b)) {
        const auto put = [&c, &b](Bytes part, std::string name, const auto& fill, What what = What::Known) {
            if (part.empty()) return;
            const auto at = static_cast<std::uint64_t>(part.data() - b.data());
            c.add(at, part.size(), std::move(name), what == What::Unknown ? "not explained inside" : "", what);
            Claims inner{part, {}};
            fill(inner);
            for (auto& claim : inner.all) { claim.at += at; c.all.push_back(std::move(claim)); }
        };
        for (const auto& r : read->records) {
            const std::string name = std::string{r.kind} + " " + std::to_string(r.id);
            put(r.bytes, name, [&r](Claims& inner) {
                if (r.kind == 'M' && r.bytes.size() >= 0x40U) { model(inner, false); return; }
                if (r.kind != 'T') { effect(inner, r.kind); return; }
                const auto dds = effect_bank::texture_dds(r);
                if (dds.empty()) return;
                inner.add(0U, r.bytes.size() - dds.size(), "Before the picture", "not explained inside", What::Unknown);
                picture(inner, r.bytes.size() - dds.size(), dds.size(), "Picture");
            });
            put(r.companion, "Textures of " + name, [](Claims&) {});
        }
    }
}

// ---- sounds ----
void sound_bank(Claims& c) {
    const Bytes b = c.b;
    if (b.size() < 0x20U) return;
    c.add(0U, 0x20U, "Head");
    c.tag();
    c.whole(0x0CU, "Size of this file's part");
    c.whole(0x10U, "Size of the sounds beside it");
    const char* const names[] = {"Programs", "Samples", "Sounds"};
    for (std::uint64_t i = 0U; i < 3U; ++i) {
        const std::uint64_t at = u32(b, 0x14U + i * 4U);
        c.add(0x14U + i * 4U, 4U, std::string{names[i]} + ", place", "at " + hex(at));
        if (at + 16U > b.size()) continue;
        c.add(at, u32(b, at + 4U), names[i], std::to_string(u32(b, at + 8U) + 1ULL) + " of them");
        c.tag(at);
        c.whole(at + 4U, "Size");
        c.whole(at + 8U, "Last number");
        for (std::uint64_t k = 0U, o = at + 16U; i == 2U && k <= u32(b, at + 8U) && o + 16U <= at + u32(b, at + 4U) && o + 16U <= b.size(); ++k, o += 16U) {
            c.add(o, 16U, "Sound " + std::to_string(k));
            c.add(o, 4U, "Place beside", hex(u32(b, o)));
            c.whole(o + 4U, "Bytes");
            c.whole(o + 12U, "Samples a second");
        }
    }
}
void sound_table(Claims& c) {
    c.add(0U, 0x10U, "Head");
    c.tag();
    for (std::uint64_t i = 0U; 0x10U + (i + 1U) * 0x20U <= c.b.size(); ++i) c.add(0x10U + i * 0x20U, 0x20U, "Sound " + std::to_string(i), "not explained inside", What::Unknown);
}

// What the reader of the format already said, where it said a place.
void told(Claims& c, const InspectionNode& node, std::uint64_t base, int depth) {
    std::uint64_t from = base;
    if (node.source_span.has_value()) {
        from = node.source_span->offset;
        if (depth > 0 && node.source_span->size != 0U) c.add(from, node.source_span->size, node.title);
    }
    for (const auto& p : node.properties) {
        if (p.size == 0U) continue;
        auto value = p.value;
        if (const auto cut = value.rfind("  (+0x"); cut != std::string::npos) value.resize(cut);
        c.add(from + p.at, p.size, p.key, std::move(value));
    }
    for (const auto& child : node.children) told(c, child, from, depth + 1);
}

[[nodiscard]] std::string trail(const Map& map, int part) {
    std::string out;
    for (int p = part; p > 0; p = map.parts[static_cast<std::size_t>(p)].parent)
        out = map.parts[static_cast<std::size_t>(p)].name + (out.empty() ? "" : " \xE2\x80\xBA ") + out;
    return out;
}

[[nodiscard]] std::string measure(std::uint64_t bytes) { return std::to_string(bytes) + (bytes == 1U ? " byte" : " bytes"); }

[[nodiscard]] std::string share(const Map& map) {
    const auto of = [&](std::uint64_t part) {
        char text[24];
        std::snprintf(text, sizeof text, "%.1f%%", map.size == 0U ? 0.0 : 100.0 * static_cast<double>(part) / static_cast<double>(map.size));
        return std::string{text};
    };
    std::string out = "Named: " + of(map.known);
    if (map.kept != 0U) out += ". In the format, but nothing is known to read it: " + of(map.kept);
    if (map.zeros != 0U) out += ". Zeros between: " + of(map.zeros);
    return out + ". Not explained: " + of(map.unknown) + ".";
}

void claim(Claims& c, Format format, std::string_view name) {
    const Bytes b = c.b;
    if (b.size() < 4U) return;
    switch (format) {
    case Format::Mod: if (b.size() >= 0x40U) model(c, false); break;
    case Format::Scm: if (b.size() >= 0x40U) model(c, true); break;
    case Format::Shw: if (b.size() >= 0x20U) shadow(c); break;
    case Format::Mot: motion(c); break;
    case Format::Hits: if (b.size() >= 0x44U) walls(c, name); break;
    case Format::CollisionShapes: shapes(c); break;
    case Format::AttackIndex: attacks(c); break;
    case Format::Dds: picture(c, 0U, b.size(), {}); break;
    case Format::Lig2: lamps(c); break;
    case Format::CoatStates: coat(c); break;
    case Format::StagePos: entrances(c); break;
    case Format::StageEve: zones(c); break;
    case Format::StageItm: items(c); break;
    case Format::StageSte: stage_effects(c); break;
    case Format::StageEst: fights(c); break;
    case Format::StageCam: cameras(c); break;
    case Format::Dca: flights(c); break;
    case Format::StageSef:
        c.tag();
        c.word(4U, "Effects");
        c.word(6U, "Valid mark");
        c.add(8U, std::uint64_t{u16(b, 4U)} * 8U, "Kind and place of each effect");
        break;
    case Format::DemoCamera: scene_camera(c); break;
    case Format::Hid: shown_parts(c); break;
    case Format::MotionScript: script(c); break;
    case Format::SoundHeader: sound_bank(c); break;
    case Format::SoundTable: sound_table(c); break;
    case Format::Tsc: case Format::Clt: case Format::Evt: case Format::StageText: case Format::NameIndex: case Format::DemoClips:
    case Format::MessageTable: case Format::PlainText: lines_of_text(c); break;
    case Format::Pac: case Format::Pnst: case Format::EffectBank: case Format::Demo: {
        const std::uint64_t slots = u32(b, 4U);
        if (slots > (b.size() - 8U) / 4U) break;
        c.add(0U, 8U + slots * 4U, "Head");
        c.tag();
        c.whole(4U, "Places for files");
        for (std::uint64_t i = 0U; i < slots; ++i) {
            const auto at = u32(b, 8U + i * 4U);
            c.add(8U + i * 4U, 4U, "File " + std::to_string(i) + ", place", at == 0U ? "empty" : "at " + hex(at));
        }
        if (format == Format::EffectBank) bank(c);
        break;
    }
    default: break;
    }
}

}  // namespace

int Map::part_at(std::uint64_t at, bool listed) const noexcept {
    if (parts.empty()) return -1;
    int now = 0;
    for (;;) {
        const auto& inside = parts[static_cast<std::size_t>(now)].inside;
        int next = -1;
        for (const int i : inside) {
            const auto& p = parts[static_cast<std::size_t>(i)];
            if (p.at > at) break;
            if (at < p.at + p.size) next = i;
        }
        if (next < 0 || (listed && parts[static_cast<std::size_t>(next)].inside.empty())) return now;
        now = next;
    }
}

std::span<const std::uint8_t> bytes_of(const Session& session) noexcept {
    if (session.span_source.available()) return session.span_source.view();
    if (session.source_bytes != nullptr) return *session.source_bytes;
    return {};
}

namespace {
// The player's numbers: the ones without a name are read by nothing known.
void unread_numbers(Claims& c, Format format) {
    const auto numbers = format == Format::FloatTable ? known_fields::kPlayerSettings : format == Format::PlayerTuning ? known_fields::move_settings(c.b).numbers : 0U;
    std::vector<char> named(numbers);
    for (const auto& claim : c.all) for (auto i = claim.at / 4U; claim.size < c.b.size() && i < numbers && i * 4U < claim.at + claim.size; ++i) named[static_cast<std::size_t>(i)] = 1;
    for (std::size_t i = 0U; i < numbers; ++i)
        if (named[i] == 0) c.add(i * 4U, 4U, "Number " + std::to_string(i), number(f32(c.b, i * 4U)) + ", nothing is known to read it", What::Kept);
}

[[nodiscard]] bool is_archive(Bytes b) noexcept {
    return b.size() >= 8U && (std::memcmp(b.data(), "PAC\0", 4U) == 0 || std::memcmp(b.data(), "PNST", 4U) == 0);
}

// The parts of a file inside an archive, moved to where it stands.
void inside(Claims& out, Claims file, std::uint64_t at) {
    for (auto& claim : file.all) {
        claim.at += at;
        out.all.push_back(std::move(claim));
    }
}

// An archive in an archive: its files by what they are.
[[nodiscard]] Claims nested(Bytes b, Format format, std::string_view name, int depth) {
    Claims c{b, {}};
    claim(c, format, name);
    if (depth > 3 || (format != Format::Pac && format != Format::Pnst) || !is_archive(b)) return c;
    const std::uint64_t slots = u32(b, 4U);
    if (slots > (b.size() - 8U) / 4U) return c;
    std::vector<std::uint64_t> places;
    for (std::uint64_t i = 0U; i < slots; ++i) if (const auto at = u32(b, 8U + i * 4U); at >= 8U + slots * 4U && at < b.size()) places.push_back(at);
    std::ranges::sort(places);
    for (std::uint64_t i = 0U; i < slots; ++i) {
        const auto at = u32(b, 8U + i * 4U);
        const auto next = std::ranges::upper_bound(places, at);
        if (at < 8U + slots * 4U || at >= b.size()) continue;
        const auto body = b.subspan(at, static_cast<std::size_t>((next == places.end() ? b.size() : *next) - at));
        const auto kind = probe({}, body.data(), body.size());
        c.add(at, body.size(), "#" + std::to_string(i) + (kind.recognized ? std::string{" "} + kind.family : ""));
        if (kind.recognized) inside(c, nested(body, kind.format, name, depth + 1), at);
    }
    return c;
}
}  // namespace

Map make(Format format, std::span<const std::uint8_t> bytes, std::string_view name) {
    const bool archive = is_archive(bytes) && format != Format::EffectBank;
    return tree(nested(bytes, archive && format != Format::Pnst ? Format::Pac : format, name, 0), name);
}

Map make(const Session& session) {
    const auto b = bytes_of(session);
    if (b.empty()) return {};
    Claims c{b, {}};
    // A scene put together from an archive is, in bytes, that archive.
    auto format = session.probe.format;
    const bool archive = is_archive(b);
    if (archive && format != Format::EffectBank) format = Format::Pac;
    const auto& root = session.inspection.root;
    const std::uint64_t base = root.source_span.has_value() ? root.source_span->offset : 0U;
    if (archive) {
        for (const auto& child : session.children) {
            const auto [at, size] = child.source_span;
            if (size == 0U || at >= b.size() || size > b.size() - at) continue;
            c.add(at, size, child_title_in_words(child));
            if (format == Format::EffectBank) continue;  // its records are its own reader's
            const auto body = b.subspan(static_cast<std::size_t>(at), static_cast<std::size_t>(size));
            auto file = nested(body, child.probe.format, child.probe.family, 1);
            if (const auto& told_root = child.inspection.root; !is_archive(body) && (!told_root.source_span.has_value() || told_root.source_span->offset == 0U)) told(file, told_root, 0U, 0);
            unread_numbers(file, child.probe.format);
            inside(c, std::move(file), at);
        }
    }
    claim(c, format, session.inspection.format);
    // A record of an effect bank is known by its letter alone ("G 13").
    const bool record = root.id.starts_with("fx-") && root.title.size() > 2U && root.title[1U] == ' ';
    if (record && format == Format::Unknown) effect(c, root.title[0U]);
    if (format == Format::Ptx) {
        for (const auto& slot : root.children)
            if (slot.source_span.has_value()) picture(c, slot.source_span->offset - base, slot.source_span->size, slot.title);
    }
    if (!archive && !record && base == 0U) told(c, root, 0U, 0);
    unread_numbers(c, format);
    return tree(std::move(c), record ? root.title.substr(0U, root.title.find(" \xC2\xB7 ")) : archive && format == Format::Pac ? "Archive" : session.inspection.format.empty() ? "File" : session.inspection.format);
}

std::string dump(std::span<const std::uint8_t> b, std::uint64_t at, int rows, int per_row) {
    std::string out;
    per_row = std::clamp(per_row, 4, 64);
    for (int r = 0; r < rows && at < b.size(); ++r, at += static_cast<std::uint64_t>(per_row)) {
        char text[24];
        std::snprintf(text, sizeof text, "%08llX ", static_cast<unsigned long long>(at));
        out += text;
        std::string plain;
        for (int i = 0; i < per_row; ++i) {
            if (i % 8 == 0 && i != 0) out += ' ';
            if (at + static_cast<std::uint64_t>(i) < b.size()) {
                const auto v = b[static_cast<std::size_t>(at) + static_cast<std::size_t>(i)];
                std::snprintf(text, sizeof text, " %02X", v);
                out += text;
                plain += v >= 32U && v < 127U ? static_cast<char>(v) : '.';
            } else {
                out += "   ";
            }
        }
        out += "  " + plain + "\n";
    }
    return out;
}

std::string at_words(const Map& map, std::span<const std::uint8_t> b, std::uint64_t at) {
    if (at >= b.size() || map.parts.empty()) return {};
    std::string out = "Byte " + hex(at) + " (" + std::to_string(at) + ")\n";
    const int part = map.part_at(at);
    const auto& p = map.parts[static_cast<std::size_t>(part)];
    if (part != 0) {
        out += trail(map, part) + "\n";
        if (!p.value.empty()) out += p.value + "\n";
        if (const auto size = row_size(p.row); size != 0U) {
            const auto index = (at - p.at) / size;
            out += "Number " + std::to_string(index) + ": " + row_text(b, p.at + index * size, p.row) + "\n";
        }
    }
    out += "As numbers: byte " + std::to_string(b[static_cast<std::size_t>(at)]);
    if (at + 2U <= b.size()) out += ", two bytes " + std::to_string(u16(b, at));
    if (at + 4U <= b.size()) {
        out += ", four bytes " + std::to_string(u32(b, at));
        if (const float f = f32(b, at); std::isfinite(f) && (f == 0.0F || (std::fabs(f) > 1.0e-9F && std::fabs(f) < 1.0e12F))) out += ", with a point " + number(f);
    }
    return out + "\n";
}

Found find(std::span<const std::uint8_t> b, std::string_view wanted, std::uint64_t from) {
    while (!wanted.empty() && wanted.front() == ' ') wanted.remove_prefix(1U);
    while (!wanted.empty() && wanted.back() == ' ') wanted.remove_suffix(1U);
    Found out{b.size(), false, {}};
    if (wanted.empty()) return out;
    const auto parse = [](std::string_view digits, int base) -> std::optional<std::uint64_t> {
        std::uint64_t v = 0U;
        const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), v, base);
        return error == std::errc{} && end == digits.data() + digits.size() && !digits.empty() ? std::optional{v} : std::nullopt;
    };
    std::optional<std::uint64_t> place;
    if (wanted.starts_with("0x") || wanted.starts_with("0X")) place = parse(wanted.substr(2U), 16);
    else if (wanted.starts_with("@")) place = parse(wanted.substr(1U), 10);
    if (place.has_value()) {
        out.as = "the place " + hex(*place);
        out.found = *place < b.size();
        if (out.found) out.at = *place;
        return out;
    }
    std::vector<std::uint8_t> needle;
    std::string digits;
    bool pairs = true;
    for (std::size_t i = 0U, run = 0U; i <= wanted.size() && pairs; ++i) {
        if (i == wanted.size() || wanted[i] == ' ') { pairs = run == 2U; run = 0U; continue; }
        pairs = std::isxdigit(static_cast<unsigned char>(wanted[i])) != 0;
        digits += wanted[i];
        ++run;
    }
    const auto put = [&needle](const auto value) {
        const auto raw = std::bit_cast<std::array<std::uint8_t, sizeof value>>(value);
        needle.assign(raw.begin(), raw.end());
    };
    const auto body = wanted.substr(0U, wanted.size() - 1U);
    if (pairs && wanted.find(' ') != std::string_view::npos) {
        for (std::size_t i = 0U; i + 1U < digits.size(); i += 2U) needle.push_back(static_cast<std::uint8_t>(*parse(std::string_view{digits}.substr(i, 2U), 16)));
        out.as = "the bytes " + std::string{wanted};
    } else if (float f = 0.0F; wanted.back() == 'f' && std::sscanf(std::string{body}.c_str(), "%f", &f) == 1 &&
                               body.find_first_not_of("-+.0123456789e") == std::string_view::npos) {
        put(f);
        out.as = "the number " + number(f) + " with a point";
    } else if (const auto v = wanted.back() == 'i' || wanted.back() == 'w' ? parse(body, 10) : std::nullopt; v.has_value() && *v <= 0xFFFFFFFFU) {
        if (wanted.back() == 'i') put(static_cast<std::uint32_t>(*v));
        else put(static_cast<std::uint16_t>(*v));
        out.as = "the number " + std::to_string(*v) + (wanted.back() == 'i' ? " in four bytes" : " in two bytes");
    } else {
        needle.assign(wanted.begin(), wanted.end());
        out.as = "the text " + std::string{wanted};
    }
    if (from >= b.size()) return out;
    const bool words = out.as.starts_with("the text");  // capitals do not matter there
    const auto same = [words](std::uint8_t x, std::uint8_t y) {
        const auto low = [](std::uint8_t v) { return v >= 'A' && v <= 'Z' ? static_cast<std::uint8_t>(v + 32U) : v; };
        return words ? low(x) == low(y) : x == y;
    };
    const auto hit = std::search(b.begin() + static_cast<std::ptrdiff_t>(from), b.end(), needle.begin(), needle.end(), same);
    if (hit != b.end()) {
        out.found = true;
        out.at = static_cast<std::uint64_t>(hit - b.begin());
    }
    return out;
}

Page page(const Map& map, std::span<const std::uint8_t> b, std::uint64_t at, int part, int rows, int per_row) {
    Page out;
    out.size = b.size();
    if (b.empty() || map.parts.empty()) return out;
    if (part <= -2 && -2 - part < static_cast<int>(map.parts.size())) {
        part = -2 - part;
        at = map.parts[static_cast<std::size_t>(part)].at;
    }
    at = std::min<std::uint64_t>(at, b.size() - 1U);
    rows = std::clamp(rows, 1, 256);
    per_row = std::clamp(per_row, 4, 64);
    out.part = part >= 0 && part < static_cast<int>(map.parts.size()) ? part : map.part_at(at, true);
    const auto& p = map.parts[static_cast<std::size_t>(out.part)];
    out.up = p.parent;
    out.at = at;
    const auto screen = static_cast<std::uint64_t>(rows) * static_cast<std::uint64_t>(per_row);
    out.back = at > screen ? at - screen : 0U;
    out.next = at + screen < b.size() ? at + screen : at;
    out.title = out.part == 0 ? p.name : trail(map, out.part);
    out.about = measure(p.size) + " from " + hex(p.at) + (p.value.empty() ? "" : "\n" + p.value);
    if (out.part == 0) out.about += "\n" + share(map);
    else if (p.what == What::Unknown) out.about += "\nNobody has explained these bytes yet.";
    if (at != p.at || p.inside.empty()) out.about += "\n" + at_words(map, b, at);
    while (out.about.ends_with('\n')) out.about.pop_back();
    out.bytes = dump(b, at, rows, per_row);
    constexpr std::size_t kMost = 1000U;
    for (const int i : p.inside) {
        if (out.lines.size() == kMost) {
            out.lines.push_back({"and " + std::to_string(p.inside.size() - kMost) + " more", {}, map.parts[static_cast<std::size_t>(i)].at, i});
            break;
        }
        const auto& c = map.parts[static_cast<std::size_t>(i)];
        out.lines.push_back({c.name + (c.inside.empty() ? "" : " \xE2\x80\xBA"),
                             hex(c.at) + ", " + measure(c.size) + (c.value.empty() ? "" : "  " + c.value), c.at, i});
    }
    return out;
}

std::string text(const Map& map) {
    std::string out;
    if (map.parts.empty()) return out;
    out = share(map) + "\n";
    const auto walk = [&](const auto& self, int index, int depth) -> void {
        const auto& p = map.parts[static_cast<std::size_t>(index)];
        out += std::string(static_cast<std::size_t>(depth) * 2U, ' ') + hex(p.at, 8) + " +" + hex(p.size) + "  " + p.name +
               (p.value.empty() ? "" : ": " + p.value) + "\n";
        for (const int c : p.inside) self(self, c, depth + 1);
    };
    walk(walk, 0, 0);
    return out;
}

namespace {
const Map& kept_map(const Session& session) {
    if (session.bytes_map == nullptr) session.bytes_map = std::make_shared<const Map>(make(session));
    return *session.bytes_map;
}
}  // namespace

std::vector<std::string> page_words(const Session* session, std::uint64_t at, int part, int rows, int per_row) {
    std::vector<std::string> out;
    if (session == nullptr) return out;
    const auto b = bytes_of(*session);
    const auto& map = kept_map(*session);
    if (b.empty() || map.parts.empty()) return out;
    auto p = page(map, b, at, part, rows, per_row);
    out = {std::move(p.title), std::move(p.about), std::move(p.bytes), std::to_string(p.size), std::to_string(p.at),
           std::to_string(p.back), std::to_string(p.next), std::to_string(p.part), std::to_string(p.up)};
    out.reserve(out.size() + p.lines.size() * 4U);
    for (auto& line : p.lines) {
        out.push_back(std::move(line.title));
        out.push_back(std::move(line.detail));
        out.push_back(std::to_string(line.at));
        out.push_back(std::to_string(line.part));
    }
    return out;
}

std::vector<std::string> find_words(const Session* session, std::string_view wanted, std::uint64_t from) {
    if (session == nullptr) return {"Nothing is open.", ""};
    const auto b = bytes_of(*session);
    auto found = find(b, wanted, from);
    if (!found.found && from != 0U && !found.as.empty()) found = find(b, wanted, 0U);
    if (found.as.empty()) return {"Type a place (0x1A0, @416), bytes (4D 4F 44), a number (1.5f, 300i, 300w) or text.", ""};
    if (!found.found) return {"Not in this file: " + found.as + ".", ""};
    return {"Found " + found.as + " at " + hex(found.at) + ".", std::to_string(found.at)};
}

std::string session_text(const Session* session) { return session == nullptr ? std::string{} : text(kept_map(*session)); }

}  // namespace dmcresource::file_map
