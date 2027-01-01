#include "dmcresource/file_facts.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <utility>

#include "dmc_rengine/formats/mod.hpp"
#include "dmc_rengine/formats/model_texture_companion.hpp"
#include "dmcresource/dds_bcn.h"
#include "dmcresource/motion/motion_player.h"
#include "dmcresource/shadow_hull.h"

namespace dmcresource::preflight {
namespace {

std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t at) noexcept {
    std::uint32_t v = 0;
    if (at + 4U <= b.size()) std::memcpy(&v, b.data() + at, 4U);
    return v;
}

constexpr const char* kTimes = " \xC3\x97 ";

// The box around points, as "176 x 181 x 36" of the game's units.
struct Box final {
    float low[3]{1.0e30F, 1.0e30F, 1.0e30F}, high[3]{-1.0e30F, -1.0e30F, -1.0e30F};
    void add(float x, float y, float z) noexcept {
        const float at[3]{x, y, z};
        for (int i = 0; i < 3; ++i) {
            low[i] = std::min(low[i], at[i]);
            high[i] = std::max(high[i], at[i]);
        }
    }
    [[nodiscard]] std::string text() const {
        std::string out;
        for (int i = 0; i < 3; ++i) {
            const float side = high[i] - low[i];
            if (!std::isfinite(side) || side < 0.0F || side > 1.0e9F) return {};
            out += (i == 0 ? "" : kTimes) + std::to_string(std::lround(side));
        }
        return out;
    }
};

void picture(const std::string& name, std::span<const std::uint8_t> dds, Contents* out) {
    const auto read = dds_bcn::parse(std::as_bytes(dds));
    const std::uint32_t width = u32(dds, 16U), height = u32(dds, 12U), levels = u32(dds, 28U), bits = u32(dds, 88U);
    const bool header = dds.size() >= 128U && std::memcmp(dds.data(), "DDS ", 4U) == 0;
    std::string value = "not a picture the Reader knows";
    if (read.ok()) {
        value = std::to_string(read.document.width) + kTimes + std::to_string(read.document.height) + ", " +
                std::string{dds_bcn::format_name(read.document.format)};
    } else if (header && u32(dds, 84U) == 0U && bits != 0U) {
        value = std::to_string(width) + kTimes + std::to_string(height) + ", " + std::to_string(bits) + " bits a pixel";
        if (std::uint64_t{width} * height * bits / 8U + 128U > dds.size()) {
            out->remarks.push_back({true, name + " is cut short: its size needs more bytes than are there"});
        }
    } else if (header && (read.status == dds_bcn::Status::payload_out_of_bounds || read.status == dds_bcn::Status::truncated)) {
        value = std::to_string(width) + kTimes + std::to_string(height) + ", cut short";
        out->remarks.push_back({true, name + " is cut short: its size needs more bytes than are there"});
    } else {
        out->remarks.push_back({false, name + " is no picture the Reader can read"});
    }
    // 0 is how the game's own sets leave it; 1 is one level and no more.
    if (header && levels == 1U && std::max(width, height) >= 64U) {
        value += ", no smaller copies";
        out->remarks.push_back({false, name + " (" + std::to_string(width) + kTimes + std::to_string(height) +
                                           ") has no smaller copies (mip levels): from afar it can shimmer"});
    }
    out->facts.push_back({name, std::move(value), digest_of(dds)});
}

// From the headers: stage geometry, and a model whose body cannot be read.
void counts(std::span<const std::uint8_t> b, Contents* out) {
    std::size_t meshes = 0, vertices = 0;
    const std::size_t objects = b[0x10];
    for (std::size_t i = 0; i < objects && 0x80U + i * 0x40U <= b.size(); ++i) {
        const auto* at = b.data() + 0x40U + i * 0x40U;
        meshes += at[0];
        vertices += static_cast<std::size_t>(at[2]) | static_cast<std::size_t>(at[3]) << 8U;
    }
    out->facts.push_back({"Objects", std::to_string(objects)});
    out->facts.push_back({"Meshes", std::to_string(meshes)});
    out->facts.push_back({"Vertices", std::to_string(vertices)});
    out->facts.push_back({"Bones", std::to_string(b[0x11])});
}

void model(std::span<const std::uint8_t> b, Contents* out) {
    namespace mod = dmc::rengine::formats::mod;
    counts(b, out);
    if (std::memcmp(b.data(), "MOD ", 4U) != 0) return;  // an effect's (EFM): the same head, another body
    const auto read = mod::Parser::parse(std::as_bytes(b));
    if (!read.ok()) {
        std::string why;
        for (const auto& said : read.diagnostics) {
            if (said.severity == dmc::rengine::formats::ParseSeverity::error) {
                why = ": " + said.message;
                break;
            }
        }
        out->remarks.push_back({true, "the model cannot be read" + why});
        return;
    }
    Box box;
    for (const auto& object : read.document.outer_models) {
        for (const auto& mesh : object.meshes) {
            out->highest_texture = std::max(out->highest_texture, static_cast<int>(mesh.texture_slot));
            for (const auto& at : mesh.positions) box.add(at.x, at.y, at.z);
        }
    }
    if (auto size = box.text(); !size.empty()) out->facts.push_back({"Size", std::move(size)});
    if (out->highest_texture >= 0) out->facts.push_back({"Textures up to number", std::to_string(out->highest_texture)});
}

void shadow_shape(std::span<const std::uint8_t> b, Contents* out) {
    const auto hulls = shadow::parse_hulls(b.data(), b.size());
    if (!hulls) {
        out->remarks.push_back({true, "the shadow shape cannot be read"});
        return;
    }
    Box box;
    for (const auto& hull : hulls->hulls)
        for (const auto& at : hull.vertices) box.add(at.x, at.y, at.z);
    out->facts.push_back({"Shapes", std::to_string(hulls->hulls.size())});
    out->facts.push_back({"Triangles", std::to_string(hulls->triangle_count())});
    out->facts.push_back({"Bones", std::to_string(hulls->node_count)});
    if (auto size = box.text(); !size.empty()) out->facts.push_back({"Size", std::move(size)});
    // Closed: every side of a triangle has one neighbour, the other way round.
    const auto open = static_cast<std::size_t>(std::ranges::count_if(hulls->hulls, [](const shadow::Hull& hull) {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> sides;
        for (std::size_t i = 0; i + 2U < hull.indices.size(); i += 3U)
            for (std::size_t k = 0; k < 3U; ++k) sides.emplace_back(hull.indices[i + k], hull.indices[i + (k + 1U) % 3U]);
        std::ranges::sort(sides);
        return std::ranges::adjacent_find(sides) != sides.end() ||
               !std::ranges::all_of(sides, [&](const auto& side) { return std::ranges::binary_search(sides, std::pair{side.second, side.first}); });
    }));
    if (open > 0U) {
        out->remarks.push_back({false, std::to_string(open) + " of its " + std::to_string(hulls->hulls.size()) +
                                           " shapes are not closed: the shadow can have holes or streaks"});
    }
    if (hulls->vertex_count() > 0U && hulls->max_selector() >= hulls->node_count) {
        out->remarks.push_back({false, "a point hangs on bone " + std::to_string(hulls->max_selector()) + ", but the shape is for " +
                                           std::to_string(hulls->node_count) + " bones (counted from 0)"});
    }
}

}  // namespace

std::uint64_t digest_of(std::span<const std::uint8_t> b) noexcept {
    std::uint64_t h = 0x9E3779B97F4A7C15ULL ^ b.size();
    std::size_t i = 0;
    for (; i + 8U <= b.size(); i += 8U) {
        std::uint64_t v = 0;
        std::memcpy(&v, b.data() + i, 8U);
        h = (h ^ v) * 0xFF51AFD7ED558CCDULL;
        h ^= h >> 32U;
    }
    std::uint64_t v = 0;
    if (i < b.size()) std::memcpy(&v, b.data() + i, b.size() - i);
    h = (h ^ v) * 0xC4CEB9FE1A85EC53ULL;
    h ^= h >> 29U;
    return h == 0U ? 1U : h;
}

Contents contents_of(Format format, std::span<const std::uint8_t> b) {
    Contents out;
    switch (format) {
        case Format::Mod:
            if (b.size() >= 0x40U) model(b, &out);
            break;
        case Format::Scm:
            if (b.size() >= 0x40U) counts(b, &out);
            break;
        case Format::Shw: shadow_shape(b, &out); break;
        case Format::Ptx: {
            const auto set = dmc::rengine::formats::model_family::parse_texture_companion(std::as_bytes(b));
            out.textures = static_cast<int>(set.texture_count);
            out.facts.push_back({"Textures", std::to_string(set.texture_count)});
            for (const auto& entry : set.entries) {
                const auto end = entry.payload_offset + entry.allocated_size;
                if (entry.image_offset() >= end || end > b.size()) continue;
                picture("Texture " + std::to_string(entry.index), b.subspan(entry.image_offset(), end - entry.image_offset()), &out);
            }
            break;
        }
        case Format::Dds:
            if (b.size() >= 4U && std::memcmp(b.data(), "DDS ", 4U) == 0) picture("Picture", b, &out);
            break;
        case Format::Mot: out.facts.push_back({"Frames", std::to_string(static_cast<long>(motion::motion_frames(b)))}); break;
        default: break;
    }
    return out;
}

std::string in_short(const std::vector<Fact>& facts) {
    std::string out;
    for (const auto& fact : facts) {
        if (fact.digest != 0U && fact.name != "Picture") continue;
        if (!out.empty()) out += ", ";
        if (fact.name == "Size" || fact.name == "Picture") {
            out += fact.value;
            continue;
        }
        std::string name = fact.name;
        name[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[0])));
        if (name == "textures up to number") {
            out += name + " " + fact.value;
            continue;
        }
        if (fact.value == "1") name = name == "vertices" ? "vertex" : name == "meshes" ? "mesh" : name.substr(0U, name.size() - 1U);
        out += fact.value + " " + name;
    }
    return out;
}

}  // namespace dmcresource::preflight
