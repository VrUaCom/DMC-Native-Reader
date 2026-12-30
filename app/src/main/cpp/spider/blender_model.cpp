// The opened model as one binary glTF 2.0 file (blender.h).

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <utility>

#include "dmc_rengine/formats/mod/world_transform.hpp"
#include "dmcresource/game_material.h"
#include "dmcresource/matrix_ops.h"
#include "dmcresource/motion/motion_player.h"
#include "dmcresource/motion/skeleton_rig.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/scene_projection.h"
#include "dmcresource/spider/blender.h"
#include "dmcresource/stage_room.h"
#include "dmcresource/text_utf8.h"

namespace dmcresource::spider::blender {
namespace {

static_assert(std::endian::native == std::endian::little);  // as every platform here, and as glTF

constexpr float kMetres = 0.01F;
constexpr float kFramesPerSecond = 60.0F;
constexpr std::size_t kMostFrames = 20'000U;
constexpr std::uint64_t kMostBytes = 1'500'000'000U;

struct Pose final {
    std::array<float, 3> move{};
    std::array<float, 4> turn{0.0F, 0.0F, 0.0F, 1.0F};
    std::array<float, 3> scale{1.0F, 1.0F, 1.0F};
};

std::optional<Matrix4> inverse(const Matrix4& m) {
    const auto& v = m.values;
    const double a = v[0], b = v[1], c = v[2], d = v[4], e = v[5], f = v[6], g = v[8], h = v[9], i = v[10];
    const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (!std::isfinite(det) || std::fabs(det) < 1e-12) return std::nullopt;
    Matrix4 out;
    auto& o = out.values;
    const std::array<double, 9> r{(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det, (f * g - d * i) / det, (a * i - c * g) / det,
                                  (c * d - a * f) / det, (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det};
    for (std::size_t row = 0; row < 3U; ++row)
        for (std::size_t col = 0; col < 3U; ++col) o[row * 4U + col] = static_cast<float>(r[row * 3U + col]);
    for (std::size_t col = 0; col < 3U; ++col)
        o[12U + col] = static_cast<float>(-(v[12] * r[col] + v[13] * r[3U + col] + v[14] * r[6U + col]));
    return out;
}

// A row-vector matrix (its rows are the axes) apart into scale, turn, move.
Pose apart(const Matrix4& m) {
    Pose out;
    const auto& v = m.values;
    out.move = {v[12], v[13], v[14]};
    std::array<std::array<double, 3>, 3> r{};
    for (std::size_t row = 0; row < 3U; ++row) {
        const double x = v[row * 4U], y = v[row * 4U + 1U], z = v[row * 4U + 2U];
        const double length = std::sqrt(x * x + y * y + z * z);
        out.scale[row] = static_cast<float>(length);
        if (length < 1e-9) return out;
        r[row] = {x / length, y / length, z / length};
    }
    const double det = r[0][0] * (r[1][1] * r[2][2] - r[1][2] * r[2][1]) - r[0][1] * (r[1][0] * r[2][2] - r[1][2] * r[2][0]) +
                       r[0][2] * (r[1][0] * r[2][1] - r[1][1] * r[2][0]);
    if (det < 0.0) {
        out.scale[0] = -out.scale[0];
        for (double& x : r[0]) x = -x;
    }
    // r[row] is where axis `row` goes: column `row` of the usual matrix.
    const double t = r[0][0] + r[1][1] + r[2][2];
    std::array<double, 4> q{};
    if (t > 0.0) {
        const double s = std::sqrt(t + 1.0) * 2.0;
        q = {(r[1][2] - r[2][1]) / s, (r[2][0] - r[0][2]) / s, (r[0][1] - r[1][0]) / s, 0.25 * s};
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        const double s = std::sqrt(1.0 + r[0][0] - r[1][1] - r[2][2]) * 2.0;
        q = {0.25 * s, (r[1][0] + r[0][1]) / s, (r[2][0] + r[0][2]) / s, (r[1][2] - r[2][1]) / s};
    } else if (r[1][1] > r[2][2]) {
        const double s = std::sqrt(1.0 + r[1][1] - r[0][0] - r[2][2]) * 2.0;
        q = {(r[1][0] + r[0][1]) / s, 0.25 * s, (r[2][1] + r[1][2]) / s, (r[2][0] - r[0][2]) / s};
    } else {
        const double s = std::sqrt(1.0 + r[2][2] - r[0][0] - r[1][1]) * 2.0;
        q = {(r[2][0] + r[0][2]) / s, (r[2][1] + r[1][2]) / s, 0.25 * s, (r[0][1] - r[1][0]) / s};
    }
    const double length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (std::size_t i = 0; i < 4U; ++i) out.turn[i] = static_cast<float>(q[i] / length);
    return out;
}

Matrix4 together(const Pose& p) {
    const auto [x, y, z, w] = p.turn;
    const std::array<std::array<float, 3>, 3> r{{{1.0F - 2.0F * (y * y + z * z), 2.0F * (x * y + z * w), 2.0F * (x * z - y * w)},
                                                {2.0F * (x * y - z * w), 1.0F - 2.0F * (x * x + z * z), 2.0F * (y * z + x * w)},
                                                {2.0F * (x * z + y * w), 2.0F * (y * z - x * w), 1.0F - 2.0F * (x * x + y * y)}}};
    Matrix4 out;
    for (std::size_t row = 0; row < 3U; ++row)
        for (std::size_t col = 0; col < 3U; ++col) out.values[row * 4U + col] = r[row][col] * p.scale[row];
    for (std::size_t col = 0; col < 3U; ++col) out.values[12U + col] = p.move[col];
    return out;
}

// ---- The file ---------------------------------------------------------------

std::string json_text(std::string_view text) {
    std::string out = "\"";
    for (const char c : dmcresource::text::as_utf8(text)) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') (out += '\\') += c;
        else if (u < 0x20U) {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", u);
            out += code;
        } else out += c;
    }
    return out + '"';
}

std::string number(float value) {
    if (!std::isfinite(value)) return "0";
    char text[40];
    // The locale must not turn the point into a comma.
    int n = std::snprintf(text, sizeof text, "%.9g", static_cast<double>(value));
    for (int i = 0; i < n; ++i) if (text[i] == ',') text[i] = '.';
    return {text, static_cast<std::size_t>(std::max(n, 0))};
}

struct List final {
    std::string text;
    std::size_t count{};
    std::size_t add(const std::string& one) {
        if (count != 0U) text += ',';
        text += one;
        return count++;
    }
};

struct Gltf final {
    std::vector<std::uint8_t> data;
    List views, accessors, meshes, nodes, skins, materials, textures, images, animations;
    std::vector<std::vector<std::size_t>> children;  // by node, written at the end
    std::vector<std::string> node_text;

    std::size_t view(const void* from, std::size_t size, int target) {
        while (data.size() % 4U != 0U) data.push_back(0U);
        const std::size_t at = data.size();
        const auto* bytes = static_cast<const std::uint8_t*>(from);
        data.insert(data.end(), bytes, bytes + size);
        return views.add("{\"buffer\":0,\"byteOffset\":" + std::to_string(at) + ",\"byteLength\":" + std::to_string(size) +
                         (target != 0 ? ",\"target\":" + std::to_string(target) : "") + "}");
    }
    template <typename T>
    std::size_t accessor(const std::vector<T>& values, int component, const char* type, int target = 0, const std::string& more = {}) {
        const std::size_t v = view(values.data(), values.size() * sizeof(T), target);
        return accessors.add("{\"bufferView\":" + std::to_string(v) + ",\"componentType\":" + std::to_string(component) + ",\"count\":" +
                             std::to_string(values.size()) + ",\"type\":\"" + type + "\"" + more + "}");
    }
    std::size_t node(std::string text, std::optional<std::size_t> parent) {
        node_text.push_back(std::move(text));
        children.emplace_back();
        if (parent) children[*parent].push_back(node_text.size() - 1U);
        return node_text.size() - 1U;
    }
};

constexpr int kFloat = 5126, kUint = 5125, kUshort = 5123;

std::string three(const std::array<float, 3>& v) { return "[" + number(v[0]) + "," + number(v[1]) + "," + number(v[2]) + "]"; }

struct Part final {
    std::string name;
    const RenderScene* scene{};
    std::size_t first_vertex{}, first_node{}, vertices{};
    Mesh rest;                       // as in the file, before any pose
    std::vector<Matrix4> unbind;     // the inverse of each joint's place at rest
    bool jointed{};
    std::vector<std::vector<Pose>> frames;  // [frame][joint]
};

std::vector<Pose> poses_of(const Session& session, const Part& part) {
    std::vector<Pose> out(part.scene->nodes.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        const Matrix4& world = session.scene.nodes[part.first_node + i].world;
        const int parent = part.scene->nodes[i].parent;
        Matrix4 local = world;
        if (parent >= 0 && static_cast<std::size_t>(parent) < out.size()) {
            const auto back = inverse(session.scene.nodes[part.first_node + static_cast<std::size_t>(parent)].world);
            if (!back || !matrix_ops::multiply(world, *back, &local)) local = world;
        }
        out[i] = apart(local);
    }
    return out;
}

std::vector<Matrix4> worlds_of(const Part& part, const std::vector<Pose>& poses) {
    std::vector<Matrix4> out(poses.size());
    std::vector<std::uint8_t> done(poses.size());
    // A parent may stand after its child in the file.
    const auto place = [&](const auto& self, std::size_t i, int deep) -> void {
        if (done[i] != 0U || deep > 512) return;
        out[i] = together(poses[i]);
        const int parent = part.scene->nodes[i].parent;
        if (parent >= 0 && static_cast<std::size_t>(parent) < poses.size()) {
            self(self, static_cast<std::size_t>(parent), deep + 1);
            Matrix4 world;
            if (matrix_ops::multiply(out[i], out[static_cast<std::size_t>(parent)], &world)) out[i] = world;
        }
        done[i] = 1U;
    };
    for (std::size_t i = 0; i < poses.size(); ++i) place(place, i, 0);
    return out;
}

const SkinBinding* skin_of(const RenderScene& scene, std::size_t mesh) {
    for (const auto& skin : scene.skins)
        if (skin.mesh_primitive == mesh && skin.vertices.size() == scene.meshes[mesh].mesh.vertices.size()) return &skin;
    return nullptr;
}

// What is drawn: a model's own mesh, or a stage's room.
struct Shown final {
    const Mesh& mesh;
    const std::vector<std::uint32_t>& slots;
    const std::vector<ImagePreview>& textures;
};

// Whether what the file will say puts the model where the view has it.
bool same_as_view(const Session& session, const Part& part, const std::vector<Pose>& poses) {
    const auto worlds = worlds_of(part, poses);
    std::vector<Matrix4> palette(worlds.size());
    for (std::size_t i = 0; i < worlds.size(); ++i)
        if (!matrix_ops::multiply(part.unbind[i], worlds[i], &palette[i])) return false;
    Vec3 low{1e30F, 1e30F, 1e30F}, high{-1e30F, -1e30F, -1e30F};
    for (const Vec3& p : part.rest.vertices) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    const float slack = 0.02F + 0.002F * std::max({high.x - low.x, high.y - low.y, high.z - low.z});
    std::size_t at = 0;
    for (std::size_t m = 0; m < part.scene->meshes.size(); ++m) {
        const auto* skin = skin_of(*part.scene, m);
        for (std::size_t v = 0; v < part.scene->meshes[m].mesh.vertices.size(); ++v, ++at) {
            if (skin == nullptr || skin->vertices[v].influences.empty()) return false;
            Vec3 sum{};
            float total = 0.0F;
            for (const auto& one : skin->vertices[v].influences) {
                Vec3 moved;
                if (one.weight <= 0.0F) continue;
                if (one.node_index >= palette.size() || !matrix_ops::transform_point(part.rest.vertices[at], palette[one.node_index], &moved)) return false;
                sum = {sum.x + moved.x * one.weight, sum.y + moved.y * one.weight, sum.z + moved.z * one.weight};
                total += one.weight;
            }
            const Vec3& seen = session.render_mesh.vertices[part.first_vertex + at];
            if (total <= 0.0F || std::fabs(sum.x / total - seen.x) > slack || std::fabs(sum.y / total - seen.y) > slack ||
                std::fabs(sum.z / total - seen.z) > slack) return false;
        }
    }
    return true;
}

std::size_t material(Gltf& file, const Shown& shown, std::uint32_t slot, std::uint8_t blend, std::map<std::uint32_t, std::size_t>& pictures) {
    const ImagePreview* picture = slot < shown.textures.size() && shown.textures[slot].available() ? &shown.textures[slot] : nullptr;
    // The game blends most of a character's skin and cloth too; what is solid
    // in the picture is written as solid, or Blender draws it out of order.
    bool see_through = blend >= 2U && blend != 4U;
    std::string text = "{\"name\":";
    if (picture != nullptr) {
        auto [found, fresh] = pictures.try_emplace(slot, 0U);
        if (fresh) {
            const auto png = encode_png(picture->rgba8.data(), picture->width, picture->height);
            const std::size_t at = file.view(png.data(), png.size(), 0);
            const std::size_t image = file.images.add("{\"name\":\"texture " + std::to_string(slot) + "\",\"mimeType\":\"image/png\",\"bufferView\":" + std::to_string(at) + "}");
            found->second = file.textures.add("{\"source\":" + std::to_string(image) + ",\"sampler\":0}");
        }
        std::size_t clear = 0, soft = 0;
        for (std::size_t i = 3; i < picture->rgba8.size(); i += 4U) {
            clear += picture->rgba8[i] < 250U ? 1U : 0U;
            soft += picture->rgba8[i] > 24U && picture->rgba8[i] < 230U ? 1U : 0U;
        }
        const bool cut = clear != 0U;
        see_through = see_through || (blend != 0U && soft * 50U > picture->rgba8.size() / 4U);
        text += json_text("texture " + std::to_string(slot) + (blend == 0U ? "" : " blend " + std::to_string(blend)));
        text += ",\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":" + std::to_string(found->second) + "},\"metallicFactor\":0,\"roughnessFactor\":1}";
        if (cut && !see_through) text += ",\"alphaMode\":\"MASK\",\"alphaCutoff\":0.5";
    } else {
        text += json_text(slot == kNoTextureSlot ? std::string{"no texture"} : "texture " + std::to_string(slot) + " (not loaded)");
        text += ",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.6,0.6,0.6,1],\"metallicFactor\":0,\"roughnessFactor\":1}";
    }
    if (see_through) text += ",\"alphaMode\":\"BLEND\"";
    return file.materials.add(text + ",\"doubleSided\":true,\"extras\":{\"dmc_texture_slot\":" +
                              (slot == kNoTextureSlot ? std::string{"-1"} : std::to_string(slot)) + ",\"dmc_blend_mode\":" + std::to_string(blend) + "}}");
}

using Triangle = std::array<std::uint32_t, 3>;

// One object of the game's file as one glTF mesh; its triangles by material.
std::optional<std::size_t> mesh_of(Gltf& file, const Shown& shown, const Part& part, const std::string& name,
                                   const std::map<std::pair<std::uint32_t, std::uint8_t>, std::vector<Triangle>>& groups,
                                   std::map<std::pair<std::uint32_t, std::uint8_t>, std::size_t>& materials,
                                   std::map<std::uint32_t, std::size_t>& pictures, const std::vector<std::vector<JointWeight>>& weights) {
    const Mesh& mesh = shown.mesh;
    std::string primitives;
    for (const auto& [key, triangles] : groups) {
        std::map<std::uint32_t, std::uint32_t> places;
        std::vector<std::uint32_t> from, indices;
        for (const Triangle& t : triangles)
            for (const std::uint32_t v : t) {
                const auto [found, fresh] = places.try_emplace(v, static_cast<std::uint32_t>(from.size()));
                if (fresh) from.push_back(v);
                indices.push_back(found->second);
            }
        std::vector<std::array<float, 3>> positions, normals;
        std::vector<std::array<float, 2>> uvs;
        std::vector<std::array<float, 4>> colours, shares;
        std::vector<std::array<std::uint16_t, 4>> joints;
        std::array<float, 3> low{1e30F, 1e30F, 1e30F}, high{-1e30F, -1e30F, -1e30F};
        bool normal = mesh.has_normal0();
        for (const std::uint32_t v : from) {
            const Vec3& p = part.jointed ? part.rest.vertices[v - part.first_vertex] : mesh.vertices[v];
            positions.push_back({p.x, p.y, p.z});
            for (std::size_t i = 0; i < 3U; ++i) {
                low[i] = std::min(low[i], positions.back()[i]);
                high[i] = std::max(high[i], positions.back()[i]);
            }
            if (normal) {
                const Vec3& n = mesh.normal0[v];
                const float length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                if (length > 1e-6F && std::isfinite(length)) normals.push_back({n.x / length, n.y / length, n.z / length});
                else normal = false;
            }
            if (mesh.has_uv0()) uvs.push_back({mesh.uv0[v].u, mesh.uv0[v].v});
            if (mesh.has_color0()) {
                const auto& c = mesh.color0[v];
                colours.push_back({std::min(c[0] / 128.0F, 1.0F), std::min(c[1] / 128.0F, 1.0F), std::min(c[2] / 128.0F, 1.0F), std::min(c[3] / 128.0F, 1.0F)});
            }
            if (part.jointed) {
                std::array<std::uint16_t, 4> j{};
                std::array<float, 4> w{};
                float total = 0.0F;
                std::size_t n = 0;
                for (const auto& one : weights[v - part.first_vertex]) {
                    if (one.weight <= 0.0F || n == 4U) continue;
                    j[n] = static_cast<std::uint16_t>(one.node_index);
                    total += w[n++] = one.weight;
                }
                for (float& one : w) one /= total;
                joints.push_back(j);
                shares.push_back(w);
            }
        }
        // glTF's front is counter-clockwise; the stored normals say which way
        // these triangles face.
        if (normal) {
            long facing = 0;
            for (std::size_t i = 0; i + 2U < indices.size(); i += 3U) {
                const auto &a = positions[indices[i]], &b = positions[indices[i + 1U]], &c = positions[indices[i + 2U]], &n = normals[indices[i]];
                const std::array<float, 3> u{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                const float d = (u[1] * v[2] - u[2] * v[1]) * n[0] + (u[2] * v[0] - u[0] * v[2]) * n[1] + (u[0] * v[1] - u[1] * v[0]) * n[2];
                facing += d > 0.0F ? 1 : d < 0.0F ? -1 : 0;
            }
            if (facing < 0) for (std::size_t i = 0; i + 2U < indices.size(); i += 3U) std::swap(indices[i + 1U], indices[i + 2U]);
        }
        auto [found, fresh] = materials.try_emplace(key, 0U);
        if (fresh) found->second = material(file, shown, key.first, key.second, pictures);
        std::string text = "{\"attributes\":{\"POSITION\":" + std::to_string(file.accessor(positions, kFloat, "VEC3", 34962, ",\"min\":" + three(low) + ",\"max\":" + three(high)));
        if (normal) text += ",\"NORMAL\":" + std::to_string(file.accessor(normals, kFloat, "VEC3", 34962));
        if (!uvs.empty()) text += ",\"TEXCOORD_0\":" + std::to_string(file.accessor(uvs, kFloat, "VEC2", 34962));
        if (!colours.empty()) text += ",\"COLOR_0\":" + std::to_string(file.accessor(colours, kFloat, "VEC4", 34962));
        if (!joints.empty()) {
            text += ",\"JOINTS_0\":" + std::to_string(file.accessor(joints, kUshort, "VEC4", 34962));
            text += ",\"WEIGHTS_0\":" + std::to_string(file.accessor(shares, kFloat, "VEC4", 34962));
        }
        text += "},\"indices\":" + std::to_string(file.accessor(indices, kUint, "SCALAR", 34963)) + ",\"material\":" + std::to_string(found->second) + "}";
        primitives += (primitives.empty() ? "" : ",") + text;
    }
    if (primitives.empty()) return std::nullopt;
    return file.meshes.add("{\"name\":" + json_text(name) + ",\"primitives\":[" + primitives + "]}");
}

template <typename T, typename Get>
bool still(const std::vector<std::vector<Pose>>& frames, std::size_t joint, const T& first, Get get) {
    for (const auto& frame : frames)
        for (std::size_t i = 0; i < first.size(); ++i)
            if (std::fabs(get(frame[joint])[i] - first[i]) > 1e-6F) return false;
    return true;
}

std::string safe_name(std::string_view name) {
    std::string out;
    for (const char c : name.substr(name.find_last_of("/\\") + 1U)) {
        const auto u = static_cast<unsigned char>(c);
        out += u < 0x20U || std::strchr("\\/:*?\"<>|", c) != nullptr ? '_' : c;
    }
    out = dmcresource::text::as_utf8(out);
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    std::size_t end = std::min<std::size_t>(out.size(), 80U);
    while (end < out.size() && end > 0U && (static_cast<unsigned char>(out[end]) & 0xC0U) == 0x80U) --end;
    out.resize(end);
    return out.empty() ? "model" : out;
}

constexpr std::string_view kScript = R"script(# Run by the Blender that DMC Native Reader starts: opens the copy beside this
# file in a new scene and says how it went. Nothing is written to a game file.
import json, os, sys, traceback
import bpy

here = os.path.dirname(os.path.abspath(__file__))
said = os.path.join(here, "blender_result.txt")

def say(line):
    with open(said + ".part", "w", encoding="utf-8") as out:
        out.write(line + "\n")
    os.replace(said + ".part", said)

try:
    with open(os.path.join(here, "handoff.json"), encoding="utf-8") as source:
        handoff = json.load(source)
    if handoff["contract"] != "dmc.blender-handoff/1":
        raise RuntimeError("this script and the handoff are of different versions")
    for thing in list(bpy.data.objects):
        bpy.data.objects.remove(thing, do_unlink=True)
    scene = bpy.context.scene
    scene.render.fps = 60
    scene.render.fps_base = 1.0
    bpy.ops.import_scene.gltf(filepath=os.path.join(here, handoff["model"]))
    # The motion is what plays, whatever this version of Blender does with an
    # imported one (some only put it aside as an NLA track).
    for thing in bpy.data.objects:
        data = thing.animation_data
        if data is None:
            continue
        strips = [strip for track in data.nla_tracks for strip in track.strips if strip.action]
        slot = None
        if data.action is None and strips:
            slot = getattr(strips[0], "action_slot", None)
            data.action = strips[0].action
        if data.action is not None and hasattr(data, "action_slot") and data.action_slot is None:
            suitable = list(data.action_suitable_slots)
            data.action_slot = slot if slot in suitable else suitable[0] if suitable else None
        for track in data.nla_tracks:
            track.mute = True
            track.is_solo = False
        data.use_nla = False
    if handoff["frames"] > 1:
        scene.frame_start = 0
        scene.frame_end = handoff["frames"] - 1
        scene.frame_set(0)
    for key in ("name", "contract"):
        scene["dmc_" + key] = handoff[key]
    scene["dmc_files"] = json.dumps(handoff["files"])
    if not bpy.app.background:
        for window in bpy.context.window_manager.windows:
            for area in window.screen.areas:
                if area.type == "VIEW_3D":
                    area.spaces.active.shading.type = "MATERIAL"
                    area.spaces.active.clip_end = 10000
    meshes = [thing for thing in bpy.data.objects if thing.type == "MESH" and thing.material_slots]
    bones = sum(len(thing.data.bones) for thing in bpy.data.objects if thing.type == "ARMATURE")
    say("ok: Blender %s opened %s: %d objects, %d bones, %d motions." %
        (bpy.app.version_string, handoff["name"], len(meshes), bones, len(bpy.data.actions)))
except Exception as problem:
    traceback.print_exc()
    say("failed: Blender %s could not open it: %s" % (bpy.app.version_string, problem))
)script";

}  // namespace

Handoff make(Session* session, std::string_view name, float frame) {
    Handoff out;
    // A stage draws its room, whole or broken as the view has it.
    const stage_room::Room* room = session != nullptr && session->stage != nullptr ? &stage_room::shown(*session->stage) : nullptr;
    if (session == nullptr) {
        out.message = "There is no model here to open in Blender.";
        return out;
    }
    const Shown shown = room != nullptr ? Shown{room->mesh, room->triangle_texture_slots, room->textures}
                                        : Shown{session->render_mesh, session->render_triangle_texture_slots, session->attached_textures};
    if (shown.mesh.vertices.empty() || shown.mesh.indices.empty()) {
        out.message = "There is no model here to open in Blender.";
        return out;
    }
    const Mesh& mesh = shown.mesh;
    const std::size_t triangles = mesh.indices.size() / 3U;

    // ---- The parts, their joints, and whether they carry over ----------------
    std::vector<Part> parts;
    std::size_t vertex = 0, node = 0;
    const auto add = [&](std::string title, const RenderScene& scene) {
        Part part;
        part.name = std::move(title);
        part.scene = &scene;
        part.first_vertex = vertex;
        part.first_node = node;
        for (const auto& one : scene.meshes) part.vertices += one.mesh.vertices.size();
        vertex += part.vertices;
        node += scene.nodes.size();
        parts.push_back(std::move(part));
    };
    if (session->composite_parts.empty()) add(safe_name(name), session->scene);
    else for (const auto& part : session->composite_parts) add(part.name, part.scene);
    const bool whole = room == nullptr && vertex == mesh.vertices.size();
    const bool nodes_known = node == session->scene.nodes.size();
    for (Part& part : parts) {
        if (!whole || !nodes_known || part.vertices == 0U || part.scene->rig == nullptr || part.scene->nodes.empty() || part.scene->nodes.size() > 65535U ||
            !materialize_render_scene(*part.scene, &part.rest) || part.rest.vertices.size() != part.vertices) continue;
        part.jointed = true;
        const auto back = dmc::rengine::formats::mod::world_transform::build_model_space_inverse_rest_matrices(part.scene->rig->domain);
        if (!back || back->size() != part.scene->nodes.size()) {
            part.jointed = false;
            continue;
        }
        for (const auto& one : *back) {
            Matrix4 m;
            m.values = one.values;
            part.unbind.push_back(m);
        }
    }

    // ---- Its motion, frame by frame, checked against the view -----------------
    const float end = room == nullptr && motion::has_motion(session) ? motion::motion_end_frame(session) : 0.0F;
    const bool moving = std::isfinite(end) && end >= 1.0F;
    const std::size_t frames = moving ? std::min(static_cast<std::size_t>(end) + 1U, kMostFrames) : 1U;
    for (std::size_t f = 0; f < frames; ++f) {
        if (moving && !motion::apply_motion_frame(session, static_cast<float>(f))) {
            out.message = "The motion could not be walked through.";
            (void)motion::apply_motion_frame(session, std::isfinite(frame) ? frame : 0.0F);
            return out;
        }
        const bool look = f == 0U || f + 1U == frames || f == frames / 2U;
        for (Part& part : parts) {
            if (!part.jointed) continue;
            part.frames.push_back(poses_of(*session, part));
            if (look && !same_as_view(*session, part, part.frames.back())) part.jointed = false;
        }
    }
    if (moving) (void)motion::apply_motion_frame(session, std::isfinite(frame) ? frame : 0.0F);

    // ---- The triangles by part, object and material ---------------------------
    const bool slots = shown.slots.size() == triangles;
    using Key = std::pair<std::uint32_t, std::uint8_t>;
    struct Object final { std::string name; std::map<Key, std::vector<Triangle>> groups; };
    std::vector<std::vector<Object>> objects(parts.size());
    struct Owner final { std::uint32_t part{}, object{}; };
    std::vector<Owner> owners(mesh.vertices.size());
    std::vector<std::uint32_t> pieces;
    if (whole) {
        std::size_t at = 0;
        for (std::size_t p = 0; p < parts.size(); ++p) {
            std::map<std::uint32_t, std::uint32_t> places;
            for (const auto& one : parts[p].scene->meshes) {
                const auto [found, fresh] = places.try_emplace(one.object_index, static_cast<std::uint32_t>(objects[p].size()));
                if (fresh) objects[p].push_back({parts[p].name + " object " + std::to_string(one.object_index), {}});
                for (std::size_t v = 0; v < one.mesh.vertices.size(); ++v) owners[at++] = {static_cast<std::uint32_t>(p), found->second};
            }
        }
    } else {
        parts.resize(1U);
        objects.assign(1U, {Object{safe_name(name), {}}});
        // A stage: its pieces, by their triangles.
        if (room != nullptr)
            for (const auto& piece : room->piece_info) {
                objects[0].push_back({piece.name, {}});
                pieces.resize(triangles);
                for (std::size_t t = piece.first_triangle; t < piece.first_triangle + piece.triangle_count && t < triangles; ++t)
                    pieces[t] = static_cast<std::uint32_t>(objects[0].size() - 1U);
            }
    }
    for (std::size_t t = 0; t < triangles; ++t) {
        const Triangle one{mesh.indices[t * 3U], mesh.indices[t * 3U + 1U], mesh.indices[t * 3U + 2U]};
        if (std::ranges::any_of(one, [&](std::uint32_t v) { return v >= mesh.vertices.size(); }) || one[0] == one[1] || one[1] == one[2] || one[0] == one[2]) continue;
        const Owner owner = pieces.empty() ? owners[one[0]] : Owner{0U, pieces[t]};
        const std::uint32_t slot = slots ? shown.slots[t] : kNoTextureSlot;
        const std::uint8_t blend = mesh.has_blend0() ? game_material::material_blend(mesh.blend0[one[0]]) : std::uint8_t{0};
        objects[owner.part][owner.object].groups[{slot, blend}].push_back(one);
        ++out.triangles;
    }

    // ---- glTF -------------------------------------------------------------------
    Gltf file;
    const std::string base = safe_name(name);
    std::string source;
    for (const auto& receipt : session->receipts)
        if (receipt != nullptr)
            source += (source.empty() ? "" : ",") + std::string{"{\"role\":"} + json_text(receipt->role) + ",\"name\":" + json_text(receipt->name) + ",\"size\":" +
                      std::to_string(receipt->size) + ",\"sha256\":" + json_text(receipt->sha256) + ",\"format\":" + json_text(receipt->route) + "}";
    const std::size_t root = file.node("\"name\":" + json_text(base) + ",\"scale\":[" + number(kMetres) + "," + number(kMetres) + "," + number(kMetres) +
                                           "],\"extras\":{\"dmc_contract\":" + json_text(kContract) + "}", std::nullopt);
    std::map<Key, std::size_t> materials;
    std::map<std::uint32_t, std::size_t> pictures;
    std::vector<std::size_t> top{root};
    List channels, samplers;
    std::optional<std::size_t> clock;
    for (std::size_t p = 0; p < parts.size(); ++p) {
        Part& part = parts[p];
        std::optional<std::size_t> skin;
        std::vector<std::vector<JointWeight>> weights;
        if (part.jointed) {
            const std::size_t holder = file.node("\"name\":" + json_text(part.name + " skeleton"), root);
            const std::size_t first = file.node_text.size();
            const auto& start = part.frames.front();
            const auto& bones = part.scene->nodes;
            for (std::size_t i = 0; i < bones.size(); ++i) {
                const Pose& at = start[i];
                (void)file.node("\"name\":" + json_text(bones[i].name.empty() ? "bone " + std::to_string(i) : bones[i].name) + ",\"translation\":" + three(at.move) +
                                    ",\"rotation\":[" + number(at.turn[0]) + "," + number(at.turn[1]) + "," + number(at.turn[2]) + "," + number(at.turn[3]) +
                                    "],\"scale\":" + three(at.scale), std::nullopt);
            }
            std::string joints;
            for (std::size_t i = 0; i < bones.size(); ++i) {
                const int parent = bones[i].parent;
                file.children[parent >= 0 && static_cast<std::size_t>(parent) < bones.size() ? first + static_cast<std::size_t>(parent) : holder].push_back(first + i);
                joints += (i == 0U ? "" : ",") + std::to_string(first + i);
            }
            std::vector<std::array<float, 16>> unbind;
            for (Matrix4 m : part.unbind) {
                m.values[3] = m.values[7] = m.values[11] = 0.0F;
                m.values[15] = 1.0F;
                unbind.push_back(m.values);
            }
            skin = file.skins.add("{\"name\":" + json_text(part.name) + ",\"inverseBindMatrices\":" + std::to_string(file.accessor(unbind, kFloat, "MAT4")) +
                                  ",\"skeleton\":" + std::to_string(holder) + ",\"joints\":[" + joints + "]}");
            for (std::size_t m = 0; m < part.scene->meshes.size(); ++m)
                for (const auto& one : skin_of(*part.scene, m)->vertices) weights.push_back(one.influences);
            out.joints += bones.size();

            if (frames > 1U) {
                if (!clock) {
                    std::vector<float> seconds(frames);
                    for (std::size_t f = 0; f < frames; ++f) seconds[f] = static_cast<float>(f) / kFramesPerSecond;
                    clock = file.accessor(seconds, kFloat, "SCALAR", 0, ",\"min\":[0],\"max\":[" + number(seconds.back()) + "]");
                }
                const auto track = [&](std::size_t joint, const char* path, std::size_t values) {
                    const std::size_t s = samplers.add("{\"input\":" + std::to_string(*clock) + ",\"output\":" + std::to_string(values) + ",\"interpolation\":\"LINEAR\"}");
                    (void)channels.add("{\"sampler\":" + std::to_string(s) + ",\"target\":{\"node\":" + std::to_string(first + joint) + ",\"path\":\"" + path + "\"}}");
                };
                for (std::size_t i = 0; i < bones.size(); ++i) {
                    // The shorter way round from frame to frame.
                    for (std::size_t f = 1; f < frames; ++f) {
                        const auto& before = part.frames[f - 1U][i].turn;
                        auto& now = part.frames[f][i].turn;
                        if (before[0] * now[0] + before[1] * now[1] + before[2] * now[2] + before[3] * now[3] < 0.0F) for (float& v : now) v = -v;
                    }
                    const Pose& at = part.frames.front()[i];
                    if (!still(part.frames, i, at.move, [](const Pose& q) -> const auto& { return q.move; })) {
                        std::vector<std::array<float, 3>> values;
                        for (const auto& f : part.frames) values.push_back(f[i].move);
                        track(i, "translation", file.accessor(values, kFloat, "VEC3"));
                    }
                    if (!still(part.frames, i, at.turn, [](const Pose& q) -> const auto& { return q.turn; })) {
                        std::vector<std::array<float, 4>> values;
                        for (const auto& f : part.frames) values.push_back(f[i].turn);
                        track(i, "rotation", file.accessor(values, kFloat, "VEC4"));
                    }
                    if (!still(part.frames, i, at.scale, [](const Pose& q) -> const auto& { return q.scale; })) {
                        std::vector<std::array<float, 3>> values;
                        for (const auto& f : part.frames) values.push_back(f[i].scale);
                        track(i, "scale", file.accessor(values, kFloat, "VEC3"));
                    }
                }
            }
        } else if (whole && part.scene->rig != nullptr && part.vertices != 0U) {
            ++out.fixed_parts;
        }
        for (const Object& object : objects[p]) {
            const auto made = mesh_of(file, shown, part, object.name, object.groups, materials, pictures, weights);
            if (!made) continue;
            ++out.objects;
            // A skinned mesh stands where its joints put it, whatever its node's parents.
            const std::string text = "\"name\":" + json_text(object.name) + ",\"mesh\":" + std::to_string(*made) + (skin ? ",\"skin\":" + std::to_string(*skin) : "");
            const std::size_t at = file.node(text, skin ? std::nullopt : std::optional{root});
            if (skin) top.push_back(at);
            if (file.data.size() > kMostBytes) {
                out.message = "The model is too large for one file.";
                return out;
            }
        }
    }
    if (out.objects == 0U) {
        out.message = "There is no model here to open in Blender.";
        return out;
    }
    if (channels.count != 0U) {
        (void)file.animations.add("{\"name\":" + json_text(base + " motion") + ",\"channels\":[" + channels.text + "],\"samplers\":[" + samplers.text + "]}");
        out.frames = frames;
    }
    out.textures = pictures.size();

    std::string nodes;
    for (std::size_t i = 0; i < file.node_text.size(); ++i) {
        nodes += (i == 0U ? "{" : ",{") + file.node_text[i];
        if (!file.children[i].empty()) {
            nodes += ",\"children\":[";
            for (std::size_t c = 0; c < file.children[i].size(); ++c) nodes += (c == 0U ? "" : ",") + std::to_string(file.children[i][c]);
            nodes += "]";
        }
        nodes += "}";
    }
    std::string scene;
    for (const std::size_t one : top) scene += (scene.empty() ? "" : ",") + std::to_string(one);
    while (file.data.size() % 4U != 0U) file.data.push_back(0U);
    std::string json = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"DMC Native Reader\"},\"scene\":0,\"scenes\":[{\"nodes\":[" + scene + "]}],\"nodes\":[" + nodes +
                       "],\"buffers\":[{\"byteLength\":" + std::to_string(file.data.size()) + "}]";
    const auto list = [&json](const char* title, const List& one) { if (one.count != 0U) json += ",\"" + std::string{title} + "\":[" + one.text + "]"; };
    list("bufferViews", file.views);
    list("accessors", file.accessors);
    list("meshes", file.meshes);
    list("skins", file.skins);
    list("materials", file.materials);
    list("textures", file.textures);
    list("images", file.images);
    list("animations", file.animations);
    if (file.textures.count != 0U) json += ",\"samplers\":[{\"magFilter\":9729,\"minFilter\":9987,\"wrapS\":10497,\"wrapT\":10497}]";
    json += "}";
    while (json.size() % 4U != 0U) json += ' ';

    File model{base + ".glb", {}};
    const auto word = [&model](std::size_t v) { for (unsigned s = 0; s < 32U; s += 8U) model.bytes.push_back(static_cast<std::uint8_t>(v >> s)); };
    model.bytes.reserve(28U + json.size() + file.data.size());
    word(0x46546C67U);
    word(2U);
    word(28U + json.size() + file.data.size());
    word(json.size());
    word(0x4E4F534AU);
    model.bytes.insert(model.bytes.end(), json.begin(), json.end());
    word(file.data.size());
    word(0x004E4942U);
    model.bytes.insert(model.bytes.end(), file.data.begin(), file.data.end());

    const auto text_file = [](std::string title, std::string_view text) { return File{std::move(title), {text.begin(), text.end()}}; };
    const std::string about = "{\n  \"contract\": " + json_text(kContract) + ",\n  \"name\": " + json_text(base) + ",\n  \"model\": " + json_text(model.name) +
                              ",\n  \"unit\": \"metres; the game's lengths are centimetres\",\n  \"objects\": " + std::to_string(out.objects) + ",\n  \"triangles\": " +
                              std::to_string(out.triangles) + ",\n  \"joints\": " + std::to_string(out.joints) + ",\n  \"textures\": " + std::to_string(out.textures) +
                              ",\n  \"frames\": " + std::to_string(std::max<std::size_t>(out.frames, 1U)) + ",\n  \"frames_per_second\": 60,\n  \"parts_without_bones\": " +
                              std::to_string(out.fixed_parts) + ",\n  \"files\": [" + source + "],\n  \"not_included\": [\"effects\", \"collision\", \"sheen\", \"the game's own shading\"]\n}\n";
    out.files.push_back(std::move(model));
    out.files.push_back(text_file("handoff.json", about));
    out.files.push_back(text_file("open_in_blender.py", kScript));
    const auto many = [](std::size_t n, const char* what) { return std::to_string(n) + " " + what + (n == 1U ? "" : "s"); };
    out.message = many(out.objects, "object") + ", " + many(out.triangles, "triangle") + ", " + many(out.textures, "texture") +
                  (out.joints != 0U ? ", " + many(out.joints, "joint") : std::string{}) +
                  (out.frames != 0U ? ", the motion that is on: " + many(out.frames, "frame") : std::string{});
    if (out.fixed_parts != 0U) out.message += "\n" + many(out.fixed_parts, "part") + " could not keep its bones exactly and stands in its pose now.";
    if (moving && static_cast<std::size_t>(end) + 1U > kMostFrames) out.message += "\nThe motion is cut at " + std::to_string(kMostFrames) + " frames.";
    return out;
}

}  // namespace dmcresource::spider::blender
