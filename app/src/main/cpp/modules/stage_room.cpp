#include "dmcresource/stage_room.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <charconv>
#include <cmath>
#include <limits>
#include <mutex>
#include <optional>
#include <sstream>
#include <utility>

#include "dmcresource/archive_entry.h"
#include "dmcresource/effect_host.h"
#include "dmcresource/render_scene.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/spider/session_actions.h"

namespace dmcresource::stage_room {
namespace {

constexpr std::size_t kMaxDepth = 3U;
constexpr std::size_t kMaxPtxTries = 6U;

struct Item final {
    std::string name;
    std::string container;
    Format format{Format::Unknown};
    const std::vector<std::uint8_t>* bytes{};
    std::uint32_t slot{std::numeric_limits<std::uint32_t>::max()};
};

[[nodiscard]] std::uint32_t physical_slot(const ChildResource& child) noexcept {
    constexpr std::string_view prefix = "slot-";
    if (!child.id.starts_with(prefix)) return std::numeric_limits<std::uint32_t>::max();
    std::uint32_t slot = 0U;
    const auto* first = child.id.data() + prefix.size();
    const auto* last = child.id.data() + child.id.size();
    const auto parsed = std::from_chars(first, last, slot);
    return parsed.ec == std::errc{} && parsed.ptr == last
        ? slot
        : std::numeric_limits<std::uint32_t>::max();
}

// Same walk as PAC assembly: nested PACs are opened and kept alive; effect
// banks and PNSTs (effects, trails) are not room geometry.
void walk(const Session& container,
          const std::string& prefix,
          std::size_t depth,
          std::vector<std::unique_ptr<Session>>* owner,
          std::vector<Item>* out) {
    for (const auto& child : container.children) {
        if (child.source_bytes.empty()) continue;
        const auto kind = archive::classify_payload(child.source_bytes.data(), child.source_bytes.size());
        const std::string name = prefix + child.suggested_filename;
        if (kind.format == Format::Pac) {
            if (depth >= kMaxDepth) continue;
            auto nested = open_session(name, child.source_bytes.data(), child.source_bytes.size());
            if (!nested || nested->children.empty()) continue;
            owner->push_back(std::move(nested));
            walk(*owner->back(), name + "/", depth + 1U, owner, out);
            continue;
        }
        if (kind.format == Format::Scm || kind.format == Format::Mod ||
            kind.format == Format::Ptx || kind.format == Format::Hits) {
            out->push_back({name, prefix, kind.format, &child.source_bytes,
                            physical_slot(child)});
        }
    }
}

// PTX candidates for a model: nearest before / after it in its container,
// then the rest of the archive by distance.
[[nodiscard]] std::vector<std::size_t> ptx_candidates(const std::vector<Item>& items, std::size_t index) {
    std::vector<std::pair<std::size_t, std::size_t>> ranked;  // (rank, item)
    for (std::size_t i = 0U; i < items.size(); ++i) {
        if (items[i].format != Format::Ptx) continue;
        const std::size_t distance = i < index ? index - i : i - index;
        const bool same = items[i].container == items[index].container;
        ranked.emplace_back((same ? 0U : 1000000U) + distance * 2U + (i > index ? 1U : 0U), i);
    }
    std::sort(ranked.begin(), ranked.end());
    std::vector<std::size_t> out;
    for (const auto& [rank, i] : ranked) {
        if (out.size() >= kMaxPtxTries) break;
        out.push_back(i);
    }
    return out;
}

struct GameSet;
void place(Mesh& mesh, const GameSet& set);

void append(const Session& piece, Room* room, bool layout_object = false, std::string name = {},
            const GameSet* set = nullptr) {
    const auto& src = piece.render_mesh;
    auto& dst = room->mesh;
    {
        Room::Piece info;
        info.name = std::move(name);
        info.first_triangle = dst.indices.size() / 3U;
        info.triangle_count = src.indices.size() / 3U;
        info.layout_object = layout_object;
        Vec3 lo{1.0e30F, 1.0e30F, 1.0e30F}, hi{-1.0e30F, -1.0e30F, -1.0e30F};
        for (const auto& v : src.vertices) {
            lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
            hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
        }
        info.bounds_min = lo;
        info.bounds_max = hi;
        room->piece_info.push_back(std::move(info));
    }
    const auto base = static_cast<std::uint32_t>(dst.vertices.size());
    const auto count = src.vertices.size();
    // What the game lights one by one: an SCM's objects, each at its node; a
    // MOD as one, at its first node.
    {
        const auto at = [&](std::size_t node) {
            Mesh point;
            const auto& nodes = piece.scene.nodes;
            const auto& m = node < nodes.size() ? nodes[node].world.values : Matrix4{}.values;
            point.vertices = {{m[12], m[13], m[14]}};
            if (set != nullptr) place(point, *set);
            return point.vertices[0];
        };
        const bool model = piece.probe.format == Format::Mod;
        std::size_t total = 0U;
        for (const auto& object : piece.scene.meshes) total += object.mesh.vertices.size();
        if (!model && total == count) {
            std::size_t first = base;
            for (const auto& object : piece.scene.meshes) {
                const auto vertices = object.mesh.vertices.size();
                room->lit_objects.push_back({first, vertices, at(object.node_index < 0 ? 0U : static_cast<std::size_t>(object.node_index)), false});
                first += vertices;
            }
        } else {
            room->lit_objects.push_back({base, count, at(0U), model});
        }
    }
    const bool had = base > 0U;
    // Keep every optional channel either full or empty across pieces.
    const auto grow = [&](auto& channel, bool piece_has, auto fill, const auto& source) {
        const bool room_has = !channel.empty() || (!had && piece_has);
        if (!room_has && !piece_has) return;
        if (channel.empty()) channel.assign(base, fill);
        if (piece_has) {
            channel.insert(channel.end(), source.begin(), source.end());
        } else {
            channel.insert(channel.end(), count, fill);
        }
    };
    grow(dst.uv0, src.has_uv0(), Vec2{}, src.uv0);
    grow(dst.color0, src.has_color0(), std::array<std::uint8_t, 4>{0x80U, 0x80U, 0x80U, 0x80U}, src.color0);
    grow(dst.normal0, src.has_normal0(), Vec3{}, src.normal0);
    grow(dst.blend0, src.has_blend0(), std::uint8_t{0U}, src.blend0);
    dst.vertices.insert(dst.vertices.end(), src.vertices.begin(), src.vertices.end());
    for (const auto i : src.indices) dst.indices.push_back(base + i);

    const auto texture_base = static_cast<std::uint32_t>(room->textures.size());
    const auto triangles = src.indices.size() / 3U;
    const bool slotted = piece.render_triangle_texture_slots.size() == triangles && !piece.attached_textures.empty();
    for (std::size_t t = 0U; t < triangles; ++t) {
        const auto slot = slotted ? piece.render_triangle_texture_slots[t] : kNoTextureSlot;
        room->triangle_texture_slots.push_back(
            slot == kNoTextureSlot || slot >= piece.attached_textures.size() ? kNoTextureSlot : texture_base + slot);
    }
    if (slotted) {
        room->textures.insert(room->textures.end(), piece.attached_textures.begin(), piece.attached_textures.end());
    }
}

// Stage layout text (top-level "# GAME" slot; record parser near
// 0x140247720): per "# SET n <kind>" block `model` (byte at +0), `pos`
// (+0x10), `rot` in degrees (+0x20, stored as radians), `scale` (+0x30);
// the CONFIG block holds `cam_init`.
struct GameSet final {
    std::string kind;
    int model{-1};
    Vec3 pos{};
    Vec3 rot{};
    Vec3 scale{1.0F, 1.0F, 1.0F};
    // `uv part, texture, U, V`: texture scroll of the placed model.
    std::vector<std::array<float, 4>> uv;
    // `eff K ID` with `epos x, y, z`: an effect the object keeps.
    char effect_kind{};
    int effect_id{-1};
    Vec3 effect_pos{};
    // "# SET n BREAK" (CStageSetBreak, parser 0x14024A540): the model after
    // breaking, the effect played then (`beff`; an `epos` after it is its own
    // position, object +0x6F0) and `remain` (0 none, 1 on, 2 on2).
    int broken_model{-1};
    char broken_effect_kind{};
    int broken_effect_id{-1};
    Vec3 broken_effect_pos{};
    std::uint8_t remain{};
    // A STAY object the designers marked broken in the comment of its "# SET"
    // line (Shift-JIS 壊れ, st006: "入口氷壊れ（デモ用）", the entrance ice
    // broken, for the demo): the broken state of the STAY object before it
    // at the same pos, which a cutscene swaps in. Shown in the room's broken
    // state instead of that object (an inference from the layout text; the
    // game swaps them from its scripts).
    bool broken_variant{};
    bool has_broken_variant{};
};

// 壊れ ("broken") in Shift-JIS, as the layout comments write it.
constexpr std::string_view kBrokenNote{"\x89\xF3\x82\xEA"};

struct GameLayout final {
    std::vector<GameSet> sets;
    bool has_camera{};
    Vec3 camera{};
};

[[nodiscard]] std::vector<float> numbers(std::string_view line) {
    std::vector<float> out;
    std::string token;
    const auto flush = [&] {
        if (token.empty()) return;
        try {
            std::size_t used = 0U;
            const float v = std::stof(token, &used);
            if (used == token.size()) out.push_back(v);
        } catch (...) {
        }
        token.clear();
    };
    for (const char c : line) {
        if (c == ';') break;
        if (c == ',' || c == ' ' || c == '\t' || c == '\r') {
            flush();
        } else {
            token.push_back(c);
        }
    }
    flush();
    return out;
}

[[nodiscard]] GameLayout parse_game(std::string_view text) {
    GameLayout out;
    GameSet* current = nullptr;
    bool after_beff = false;  // the parser's r14b: `epos` fills the eff or beff slot
    std::size_t start = 0U;
    while (start < text.size()) {
        auto end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        auto line = text.substr(start, end - start);
        start = end + 1U;
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1U);
        if (line.starts_with("$") || line.starts_with("# GAME_END")) break;
        if (line.starts_with("# SET")) {
            auto rest = line.substr(5U);
            const auto words = numbers(rest);  // the set number
            (void)words;
            std::string kind;
            std::size_t i = 0U;
            while (i < rest.size() && (rest[i] == ' ' || rest[i] == '\t')) ++i;
            while (i < rest.size() && rest[i] != ' ' && rest[i] != '\t') ++i;  // number
            while (i < rest.size() && (rest[i] == ' ' || rest[i] == '\t')) ++i;
            while (i < rest.size() && rest[i] > ' ' && rest[i] != ';') kind.push_back(rest[i++]);
            const auto note = rest.find(';');
            out.sets.push_back(GameSet{});
            out.sets.back().broken_variant =
                kind == "STAY" && note != std::string_view::npos && rest.substr(note).find(kBrokenNote) != std::string_view::npos;
            out.sets.back().kind = std::move(kind);
            current = &out.sets.back();
            after_beff = false;
            continue;
        }
        if (current == nullptr) continue;
        const auto key_end = line.find_first_of(" \t");
        if (key_end == std::string_view::npos) continue;
        const auto key = line.substr(0U, key_end);
        const auto values = numbers(line.substr(key_end));
        if (key == "model" && !values.empty()) {
            current->model = static_cast<int>(values[0]);
        } else if (key == "pos" && values.size() >= 3U) {
            current->pos = {values[0], values[1], values[2]};
        } else if (key == "rot" && values.size() >= 3U) {
            current->rot = {values[0], values[1], values[2]};
        } else if (key == "scale" && values.size() >= 3U) {
            current->scale = {values[0], values[1], values[2]};
        } else if (key == "eff" || key == "beff") {
            // "V 98": a kind letter and a decimal id.
            const auto rest = line.substr(key_end);
            std::size_t i = 0U;
            while (i < rest.size() && (rest[i] == ' ' || rest[i] == '\t')) ++i;
            if (i < rest.size() && std::isalpha(static_cast<unsigned char>(rest[i]))) {
                after_beff = key == "beff";
                (after_beff ? current->broken_effect_kind : current->effect_kind) = rest[i];
                const auto id = numbers(rest.substr(i + 1U));
                if (!id.empty()) (after_beff ? current->broken_effect_id : current->effect_id) = static_cast<int>(id[0]);
            }
        } else if (key == "epos" && values.size() >= 3U) {
            (after_beff ? current->broken_effect_pos : current->effect_pos) = Vec3{values[0], values[1], values[2]};
        } else if (key == "bmodel" && !values.empty()) {
            current->broken_model = static_cast<int>(values[0]);
        } else if (key == "remain") {
            auto rest = line.substr(key_end);
            rest = rest.substr(0U, rest.find(';'));
            current->remain = rest.find("on2") != std::string_view::npos ? 2U
                              : rest.find("on") != std::string_view::npos ? 1U : 0U;
        } else if (key == "uv" && values.size() >= 4U) {
            current->uv.push_back({values[0], values[1], values[2], values[3]});
        } else if (key == "cam_init" && values.size() >= 3U) {
            out.has_camera = true;
            out.camera = {values[0], values[1], values[2]};
        }
    }
    // A broken variant pairs with the STAY object right before it at the same
    // place (st006: 100 / 101, 102 / 103, 104 / 105).
    for (std::size_t i = 0U; i < out.sets.size(); ++i) {
        auto& variant = out.sets[i];
        if (!variant.broken_variant) continue;
        auto* intact = i > 0U ? &out.sets[i - 1U] : nullptr;
        const bool same_place = intact != nullptr && intact->pos.x == variant.pos.x &&
                                intact->pos.y == variant.pos.y && intact->pos.z == variant.pos.z;
        if (same_place && intact->kind == "STAY" && !intact->broken_variant) {
            intact->has_broken_variant = true;
        } else {
            variant.broken_variant = false;  // nothing it replaces: a plain object
        }
    }
    return out;
}

// Whether a layout object stands in the room in one of its states: DUMMY
// objects are a cutscene's (st006: the ice shards, parked 5000 to the side)
// and never do; a designer-marked broken variant replaces its intact object
// in the broken state only.
[[nodiscard]] bool set_shown(const GameSet& set, bool broken) noexcept {
    if (set.kind == "DUMMY") return false;
    return !((set.broken_variant && !broken) || (set.has_broken_variant && broken));
}

// Scale, rotate (degrees; X then Y then Z, all zero in the samples) and
// move a placed object's mesh.
void place(Mesh& mesh, const GameSet& set) {
    constexpr float kRad = 3.14159265358979F / 180.0F;
    const float cx = std::cos(set.rot.x * kRad), sx = std::sin(set.rot.x * kRad);
    const float cy = std::cos(set.rot.y * kRad), sy = std::sin(set.rot.y * kRad);
    const float cz = std::cos(set.rot.z * kRad), sz = std::sin(set.rot.z * kRad);
    const auto turn = [&](Vec3 v) {
        v = {v.x, cx * v.y - sx * v.z, sx * v.y + cx * v.z};
        v = {cy * v.x + sy * v.z, v.y, -sy * v.x + cy * v.z};
        return Vec3{cz * v.x - sz * v.y, sz * v.x + cz * v.y, v.z};
    };
    for (auto& v : mesh.vertices) {
        const auto r = turn({v.x * set.scale.x, v.y * set.scale.y, v.z * set.scale.z});
        v = {r.x + set.pos.x, r.y + set.pos.y, r.z + set.pos.z};
    }
    for (auto& n : mesh.normal0) n = turn(n);
}

// Joint hierarchy of a merged model, optionally moved by its layout placement
// (the same turn as place()).
void merge_hierarchy(const Session& piece, const GameSet* set, Room* room) {
    const auto& src = piece.hierarchy_overlay;
    if (!src.available()) return;
    constexpr float kRad = 3.14159265358979F / 180.0F;
    auto& dst = room->hierarchy;
    const auto base = dst.points.size();
    for (std::size_t i = 0U; i < src.points.size(); ++i) {
        Vec3 v = src.points[i];
        if (set != nullptr) {
            const float cx = std::cos(set->rot.x * kRad), sx = std::sin(set->rot.x * kRad);
            const float cy = std::cos(set->rot.y * kRad), sy = std::sin(set->rot.y * kRad);
            const float cz = std::cos(set->rot.z * kRad), sz = std::sin(set->rot.z * kRad);
            v = {v.x * set->scale.x, v.y * set->scale.y, v.z * set->scale.z};
            v = {v.x, cx * v.y - sx * v.z, sx * v.y + cx * v.z};
            v = {cy * v.x + sy * v.z, v.y, -sy * v.x + cy * v.z};
            v = {cz * v.x - sz * v.y + set->pos.x, sz * v.x + cz * v.y + set->pos.y, v.z + set->pos.z};
        }
        dst.points.push_back(v);
        dst.kinds.push_back(i < src.kinds.size() ? src.kinds[i] : RenderNodeKind{});
    }
    for (const auto& edge : src.edges) {
        dst.edges.push_back({edge.parent + static_cast<std::uint32_t>(base), edge.child + static_cast<std::uint32_t>(base)});
    }
    dst.spatial = true;
}

[[nodiscard]] Vec3 sub(const Vec3& a, const Vec3& b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
[[nodiscard]] Vec3 cross(const Vec3& a, const Vec3& b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
[[nodiscard]] float length(const Vec3& a) noexcept { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }

[[nodiscard]] bool stage_child(const ChildResource& child, std::size_t depth) noexcept {
    if (child.probe.format == Format::Scm) return true;
    if (depth >= kMaxDepth) return false;
    return std::any_of(child.children.begin(), child.children.end(),
                       [depth](const ChildResource& c) { return stage_child(c, depth + 1U); });
}

std::mutex g_mutex;
std::shared_ptr<const Room> g_room;
std::size_t g_spot = 0U;
std::optional<Vec3> g_placed;
// Active collision (owner = Session address) and its revision counter.
const void* g_collision_owner = nullptr;
std::optional<ActiveCollision> g_collision;
std::uint64_t g_collision_revision = 0U;
std::array<std::shared_ptr<const Session>, 2> g_effect_host;
std::array<std::shared_ptr<const SoundHost>, 2> g_sound_host;
std::shared_ptr<const Session> g_common_effect_host;
std::shared_ptr<const Session> g_lender_host;
std::atomic<int> g_active_slot{0};

}  // namespace

std::optional<Vec3> floor_spots_near(const Mesh& mesh, const Vec3& focus) {
    // Floor triangle under (or nearest to) the focus in xz, below its height.
    std::optional<Vec3> best;
    float best_score = std::numeric_limits<float>::max();
    const bool normals = mesh.has_normal0();
    for (std::size_t t = 0U; t + 2U < mesh.indices.size(); t += 3U) {
        const auto ia = mesh.indices[t], ib = mesh.indices[t + 1U], ic = mesh.indices[t + 2U];
        if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() || ic >= mesh.vertices.size()) continue;
        const auto& a = mesh.vertices[ia];
        const auto& b = mesh.vertices[ib];
        const auto& c = mesh.vertices[ic];
        const Vec3 n = cross(sub(b, a), sub(c, a));
        const float twice = length(n);
        if (!(twice > 1.0e-4F)) continue;
        float ny = std::fabs(n.y) / twice;
        if (normals) {
            const float s = mesh.normal0[ia].y + mesh.normal0[ib].y + mesh.normal0[ic].y;
            const Vec3 sn{mesh.normal0[ia].x + mesh.normal0[ib].x + mesh.normal0[ic].x, s,
                          mesh.normal0[ia].z + mesh.normal0[ib].z + mesh.normal0[ic].z};
            const float l = length(sn);
            if (l > 0.0F) ny = s / l;
        }
        if (ny < 0.7F) continue;
        const Vec3 centre{(a.x + b.x + c.x) / 3.0F, (a.y + b.y + c.y) / 3.0F, (a.z + b.z + c.z) / 3.0F};
        if (centre.y > focus.y) continue;
        // Closest in xz, then the highest floor below the focus.
        const float dx = centre.x - focus.x, dz = centre.z - focus.z;
        const float score = std::sqrt(dx * dx + dz * dz) + (focus.y - centre.y) * 0.25F;
        if (score < best_score) {
            best_score = score;
            best = centre;
        }
    }
    return best;
}

void order_spots_as_walk(std::vector<Vec3>& spots) noexcept {
    // From the first spot, always on to the nearest one not yet visited (in
    // xz), so "Next floor spot" steps to a neighbour instead of across the room.
    for (std::size_t i = 1U; i + 1U < spots.size(); ++i) {
        std::size_t best = i;
        float best_distance = std::numeric_limits<float>::max();
        for (std::size_t j = i; j < spots.size(); ++j) {
            const float dx = spots[j].x - spots[i - 1U].x, dz = spots[j].z - spots[i - 1U].z;
            const float distance = dx * dx + dz * dz;
            if (distance < best_distance) {
                best_distance = distance;
                best = j;
            }
        }
        std::swap(spots[i], spots[best]);
    }
}

std::vector<Vec3> floor_spots(const Mesh& mesh, std::size_t limit) {
    struct Floor final {
        Vec3 centre;
        float area{};
        Vec3 a, b, c;
    };
    std::vector<Floor> floors;
    const bool normals = mesh.has_normal0();
    for (std::size_t t = 0U; t + 2U < mesh.indices.size(); t += 3U) {
        const auto ia = mesh.indices[t], ib = mesh.indices[t + 1U], ic = mesh.indices[t + 2U];
        if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() || ic >= mesh.vertices.size()) continue;
        const auto& a = mesh.vertices[ia];
        const auto& b = mesh.vertices[ib];
        const auto& c = mesh.vertices[ic];
        const Vec3 n = cross(sub(b, a), sub(c, a));
        const float twice = length(n);
        if (!(twice > 1.0e-4F) || !std::isfinite(twice)) continue;
        bool up = false;
        if (normals) {
            const Vec3 s{mesh.normal0[ia].x + mesh.normal0[ib].x + mesh.normal0[ic].x,
                         mesh.normal0[ia].y + mesh.normal0[ib].y + mesh.normal0[ic].y,
                         mesh.normal0[ia].z + mesh.normal0[ib].z + mesh.normal0[ic].z};
            const float l = length(s);
            up = l > 0.0F ? s.y / l > 0.7F : std::fabs(n.y) / twice > 0.9F;
        } else {
            up = std::fabs(n.y) / twice > 0.9F;
        }
        if (!up) continue;
        floors.push_back({{(a.x + b.x + c.x) / 3.0F, (a.y + b.y + c.y) / 3.0F, (a.z + b.z + c.z) / 3.0F},
                          twice * 0.5F, a, b, c});
    }
    std::vector<Vec3> out;
    if (floors.empty()) {
        if (mesh.vertices.empty()) return out;
        Vec3 lo{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                std::numeric_limits<float>::max()};
        Vec3 hi{-lo.x, -lo.y, -lo.z};
        for (const auto& v : mesh.vertices) {
            lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
            hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
        }
        out.push_back({(lo.x + hi.x) * 0.5F, lo.y, (lo.z + hi.z) * 0.5F});
        return out;
    }
    // Area-weighted centre of all floors and their horizontal extent.
    double wx = 0.0, wz = 0.0, total = 0.0;
    float minx = floors[0].centre.x, maxx = minx, minz = floors[0].centre.z, maxz = minz;
    for (const auto& f : floors) {
        wx += static_cast<double>(f.centre.x) * f.area;
        wz += static_cast<double>(f.centre.z) * f.area;
        total += f.area;
        minx = std::min(minx, f.centre.x);
        maxx = std::max(maxx, f.centre.x);
        minz = std::min(minz, f.centre.z);
        maxz = std::max(maxz, f.centre.z);
    }
    const float cx = static_cast<float>(wx / total);
    const float cz = static_cast<float>(wz / total);
    const float extent = std::max({maxx - minx, maxz - minz, 1.0F});
    // Floors are often tessellated evenly: among the larger half pick the one
    // nearest the centre, then the largest floors spread over the room.
    // The centre itself when a floor lies under it (largest such floor;
    // height from that triangle's plane).
    float cover = 0.0F;
    for (const auto& f : floors) {
        const float d = (f.b.z - f.c.z) * (f.a.x - f.c.x) + (f.c.x - f.b.x) * (f.a.z - f.c.z);
        if (std::fabs(d) < 1.0e-6F) continue;
        const float l0 = ((f.b.z - f.c.z) * (cx - f.c.x) + (f.c.x - f.b.x) * (cz - f.c.z)) / d;
        const float l1 = ((f.c.z - f.a.z) * (cx - f.c.x) + (f.a.x - f.c.x) * (cz - f.c.z)) / d;
        const float l2 = 1.0F - l0 - l1;
        if (l0 < 0.0F || l1 < 0.0F || l2 < 0.0F || f.area <= cover) continue;
        cover = f.area;
        if (out.empty()) out.push_back({});
        out[0] = {cx, l0 * f.a.y + l1 * f.b.y + l2 * f.c.y, cz};
    }
    std::vector<float> areas;
    areas.reserve(floors.size());
    for (const auto& f : floors) areas.push_back(f.area);
    std::nth_element(areas.begin(), areas.begin() + static_cast<std::ptrdiff_t>(areas.size() / 2U), areas.end());
    const float median = areas[areas.size() / 2U];
    std::size_t best = 0U;
    float best_distance = std::numeric_limits<float>::max();
    for (std::size_t i = 0U; i < floors.size(); ++i) {
        if (floors[i].area < median) continue;
        const float dx = floors[i].centre.x - cx, dz = floors[i].centre.z - cz;
        const float d = dx * dx + dz * dz;
        if (d < best_distance) {
            best_distance = d;
            best = i;
        }
    }
    if (out.empty()) out.push_back(floors[best].centre);
    std::vector<std::size_t> order(floors.size());
    for (std::size_t i = 0U; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return floors[a].area > floors[b].area; });
    const float spacing = extent * 0.15F;
    for (const auto i : order) {
        if (out.size() >= limit) break;
        const auto& p = floors[i].centre;
        const bool apart = std::all_of(out.begin(), out.end(), [&](const Vec3& q) {
            const float dx = p.x - q.x, dz = p.z - q.z;
            return dx * dx + dz * dz > spacing * spacing;
        });
        if (apart) out.push_back(p);
    }
    return out;
}

namespace {

// One state of a room: intact, or with every BREAK object broken.
std::shared_ptr<Room> build_room_state(std::string_view name, const std::uint8_t* bytes, std::size_t size,
                                       bool broken) {
    {
        if (bytes == nullptr || size == 0U) return nullptr;
        auto root = open_session(name, bytes, size);
        if (!root) return nullptr;
        auto room = std::make_shared<Room>();
        room->name = std::string{name};
        std::vector<std::unique_ptr<Session>> owner;
        std::vector<Item> items;
        walk(*root, "", 0U, &owner, &items);
        std::size_t scm = 0U, mod = 0U;
        if (items.empty() && root->renderable && !root->render_mesh.vertices.empty()) {
            // A lone .scm / .mod: the file itself is the room.
            ++room->pieces;
            merge_hierarchy(*root, nullptr, room.get());
            append(*root, room.get());
        }
        for (std::size_t i = 0U; i < items.size(); ++i) {
            if (items[i].format != Format::Scm && items[i].format != Format::Mod) continue;
            auto piece = open_session(items[i].name, items[i].bytes->data(), items[i].bytes->size());
            if (!piece || !piece->renderable || piece->render_mesh.vertices.empty() ||
                piece->render_mesh.indices.size() < 3U) {
                continue;
            }
            for (const auto p : ptx_candidates(items, i)) {
                if (spider::actions::attach_ptx(piece.get(), items[p].name, items[p].bytes->data(),
                                                items[p].bytes->size())) {
                    ++room->textured_pieces;
                    break;
                }
            }
            (items[i].format == Format::Scm ? scm : mod) += 1U;
            ++room->pieces;
            merge_hierarchy(*piece, nullptr, room.get());
            append(*piece, room.get(), false, items[i].name);
        }
        // Stage objects: the "# GAME" layout places model k (k-th model entry
        // of the top-level PNST, EFM / SCM / MOD in order, MOT PACs skipped)
        // at its pos / rot / scale. Broken variants (bmodel) are not shown.
        std::size_t objects = 0U;
        GameLayout layout;
        const Session* object_bank = nullptr;
        std::unique_ptr<Session> bank_owner;
        for (const auto& child : root->children) {
            const auto& b = child.source_bytes;
            if (b.size() > 6U && std::string_view{reinterpret_cast<const char*>(b.data()), 6U} == "# GAME") {
                layout = parse_game({reinterpret_cast<const char*>(b.data()), b.size()});
            } else if (!b.empty() && object_bank == nullptr &&
                       archive::classify_payload(b.data(), b.size()).format == Format::Pnst) {
                bank_owner = open_session(child.suggested_filename, b.data(), b.size());
                if (bank_owner && !bank_owner->children.empty()) object_bank = bank_owner.get();
            }
        }
        if (object_bank != nullptr && !layout.sets.empty()) {
            // Layout model k is the PNST entry in slot 10 * k (slots 10 k + 1.. hold
            // the model's companions, e.g. its motion PAC); a stage may skip numbers.
            std::vector<const ChildResource*> models;
            for (const auto& child : object_bank->children) {
                if (child.source_bytes.empty()) continue;
                const auto format = archive::classify_payload(child.source_bytes.data(), child.source_bytes.size()).format;
                if (format != Format::Mod && format != Format::Scm) continue;
                const auto slot = physical_slot(child);
                if (slot == std::numeric_limits<std::uint32_t>::max() || slot % 10U != 0U) {
                    models.push_back(&child);  // unnumbered: keep the order
                    continue;
                }
                const auto index = static_cast<std::size_t>(slot / 10U);
                if (index > 1024U) continue;
                if (models.size() <= index) models.resize(index + 1U, nullptr);
                models[index] = &child;
            }
            for (const auto& set : layout.sets) {
                if (!set_shown(set, broken)) continue;
                // Broken (0x14024AE40): the object switches to its bmodel, or
                // is removed (0x1403261E0) when it has none.
                const int model = broken && set.kind == "BREAK" ? set.broken_model : set.model;
                if (model < 0 || static_cast<std::size_t>(model) >= models.size()) continue;
                if (models[static_cast<std::size_t>(model)] == nullptr) continue;
                const auto& child = *models[static_cast<std::size_t>(model)];
                auto piece = open_session(child.suggested_filename, child.source_bytes.data(), child.source_bytes.size());
                if (!piece || !piece->renderable || piece->render_mesh.indices.size() < 3U) continue;
                // Objects use the stage texture bank (the PNST holds none).
                for (std::size_t i = 0U; i < items.size(); ++i) {
                    if (items[i].format != Format::Ptx || !items[i].container.empty()) continue;
                    if (spider::actions::attach_ptx(piece.get(), items[i].name, items[i].bytes->data(),
                                                    items[i].bytes->size())) {
                        ++room->textured_pieces;
                        break;
                    }
                }
                place(piece->render_mesh, set);
                ++objects;
                ++room->pieces;
                merge_hierarchy(*piece, &set, room.get());
                const auto texture_base = static_cast<std::uint32_t>(room->textures.size());
                append(*piece, room.get(), true, child.suggested_filename, &set);
                for (const auto& uv : set.uv) {
                    // Rates read as 1/4096 of the texture per game frame, the
                    // unit family of CDrawUV (an inference: the layout reader
                    // of the EXE is not traced for this key).
                    if (uv[1] < 0.0F) continue;
                    room->uv_scrolls.push_back({texture_base + static_cast<std::uint32_t>(uv[1]),
                                                uv[2] / 4096.0F, uv[3] / 4096.0F});
                }
            }
        }
        for (const auto& set : layout.sets) {
            // Intact: `eff` at epos (state 0 spawn, 0x1402E7CA0 at epos x the
            // object matrix). Broken: the eff is retired and `beff` spawned
            // once at its own position (object +0x6F0).
            const bool broken_set = broken && set.kind == "BREAK";
            const char kind = broken_set ? set.broken_effect_kind : set.effect_kind;
            const int id = broken_set ? set.broken_effect_id : set.effect_id;
            if (id < 0 || kind == '\0') continue;
            Mesh point;
            point.vertices = {broken_set ? set.broken_effect_pos : set.effect_pos};
            place(point, set);
            room->effects.push_back({kind, static_cast<std::uint16_t>(id), point.vertices[0], broken_set});
        }
        for (const auto& item : items) {
            if (item.format != Format::Hits || item.bytes == nullptr || item.bytes->empty()) continue;
            const auto parsed = environment_collision::parse(
                item.name, item.slot,
                std::span<const std::uint8_t>{item.bytes->data(), item.bytes->size()});
            if (parsed) room->collision_sources.push_back(*parsed);
        }
        if (!room->collision_sources.empty()) {
            // The first physical HITS source is the explicit default debug
            // source. Other sources remain available as separate provenance
            // records and are not merged or reinterpreted.
            room->collision_lines = environment_collision::debug_lines(
                room->collision_sources.front());
            room->collision_kinds = environment_collision::kinds(room->collision_sources.front());
            // Each line pair's colour class, from its record's flags.
            room->collision_line_kinds = environment_collision::debug_line_kinds(
                room->collision_sources.front(), room->collision_kinds);
            for (auto& line : room->collision_line_kinds) {
                line = line < room->collision_kinds.size() ? collision_color_class(room->collision_kinds[line].flags) : 0U;
            }
        }
        if (room->mesh.indices.size() < 3U) return nullptr;
        mark_translucent(*room);
        room->spots = floor_spots(room->mesh);
        // Stand first where the game frames the stage: the floor spot nearest
        // to the midpoint of cam_init and the placed objects.
        if (layout.has_camera && room->spots.size() > 1U) {
            Vec3 focus = layout.camera;
            std::size_t placed = 0U;
            Vec3 sum{};
            for (const auto& set : layout.sets) {
                if (set.model < 0 || (set.pos.x == 0.0F && set.pos.y == 0.0F && set.pos.z == 0.0F)) continue;
                sum = {sum.x + set.pos.x, sum.y + set.pos.y, sum.z + set.pos.z};
                ++placed;
            }
            if (placed > 0U) {
                const float k = 1.0F / static_cast<float>(placed);
                focus = {(focus.x + sum.x * k) * 0.5F, focus.y, (focus.z + sum.z * k) * 0.5F};
            }
            const auto near_focus = floor_spots_near(room->mesh, focus);
            if (near_focus) room->spots.insert(room->spots.begin(), *near_focus);
        }
        order_spots_as_walk(room->spots);
        std::ostringstream detail;
        detail << room->name << ": " << room->pieces << " pieces (" << scm << " SCM, " << mod << " MOD, "
               << objects << " placed objects), "
               << room->textured_pieces << " textured, " << room->mesh.vertices.size() << " vertices, "
               << room->mesh.indices.size() / 3U << " triangles, " << room->spots.size() << " floor spots";
        if (!room->collision_sources.empty()) {
            std::size_t triangles = 0U;
            for (const auto& source : room->collision_sources) triangles += source.triangles.size();
            detail << ", " << room->collision_sources.size() << " HITS collision source(s), "
                   << triangles << " triangle-plane records";
            for (const auto& source : room->collision_sources) {
                detail << "\n  HITS " << source.resource_name << " slot=";
                if (source.resource_slot == std::numeric_limits<std::uint32_t>::max()) {
                    detail << "unknown";
                } else {
                    detail << source.resource_slot;
                }
                detail << " grid=" << source.grid_count_x << 'x' << source.grid_count_y << 'x'
                       << source.grid_count_z << " triangles=" << source.triangles.size()
                       << " refs=" << source.cell_reference_count;
            }
        }
        std::size_t breakable = 0U;
        for (const auto& set : layout.sets) breakable += set.kind == "BREAK" || set.broken_variant ? 1U : 0U;
        if (breakable > 0U) {
            detail << ", " << breakable << " breakable objects";
            if (broken) detail << " (broken)";
        }
        room->detail = detail.str();
        room->breakable_objects = breakable;
        return room;
    }
}

}  // namespace

void mark_translucent(Room& room) {
    // Soft-alpha textures: more than 2 % of texels between 8 and 239.
    std::vector<std::uint8_t> soft(room.textures.size(), 0U);
    for (std::size_t i = 0U; i < room.textures.size(); ++i) {
        const auto& t = room.textures[i];
        if (!t.available()) continue;
        std::size_t partial = 0U;
        for (std::size_t o = 3U; o < t.rgba8.size(); o += 4U) {
            if (t.rgba8[o] >= 8U && t.rgba8[o] < 240U) ++partial;
        }
        soft[i] = partial * 50U > t.rgba8.size() / 4U ? 1U : 0U;
    }
    room.translucent_triangles.clear();
    room.translucent_triangles.reserve(room.triangle_texture_slots.size());
    for (const auto slot : room.triangle_texture_slots) {
        room.translucent_triangles.push_back(slot < soft.size() ? soft[slot] : 0U);
    }
}

std::shared_ptr<Room> assemble_room(std::string_view name, std::span<const Session* const> pieces,
                                    std::span<const std::string> names) noexcept {
    try {
        auto room = std::make_shared<Room>();
        room->name = std::string{name};
        for (std::size_t i = 0U; i < pieces.size(); ++i) {
            const Session* piece = pieces[i];
            if (piece == nullptr) continue;
            ++room->pieces;
            if (!piece->attached_textures.empty()) ++room->textured_pieces;
            merge_hierarchy(*piece, nullptr, room.get());
            append(*piece, room.get(), false, i < names.size() ? names[i] : std::string{});
        }
        if (room->mesh.indices.size() < 3U) return nullptr;
        mark_translucent(*room);
        room->spots = floor_spots(room->mesh);
        order_spots_as_walk(room->spots);
        std::ostringstream detail;
        detail << room->name << ": " << room->pieces << " pieces, " << room->textured_pieces << " textured, "
               << room->mesh.vertices.size() << " vertices, " << room->mesh.indices.size() / 3U << " triangles";
        room->detail = detail.str();
        return room;
    } catch (...) {
        return nullptr;
    }
}

std::shared_ptr<const LitColours> lit_colours(const Room& room, const std::shared_ptr<const game_lights::LightTable>& table) {
    const Mesh& mesh = room.mesh;
    if (table == nullptr || !mesh.has_color0()) return nullptr;
    static std::mutex mutex;
    const std::lock_guard lock{mutex};
    if (room.lit != nullptr && room.lit_table == table && room.lit->rgba.size() == mesh.color0.size()) return room.lit;
    static std::atomic<std::uint64_t> next{0U};
    auto out = std::make_shared<LitColours>();
    out->id = ++next;
    out->rgba = mesh.color0;
    // The masks the game's two kinds of holder ask with (research note,
    // Gates 48 and 49): stage objects 1, models 2.
    constexpr unsigned kStage = 1U, kModel = 2U, kTable = 4U;
    const auto byte = [](float v) { return static_cast<std::uint8_t>(std::clamp(std::lround(v), 0L, 255L)); };
    for (const auto& object : room.lit_objects) {
        const std::array node{object.node.x, object.node.y, object.node.z};
        const auto chosen = game_lights::select_lights(*table, node, (object.model ? kModel : kStage) | kTable);
        const auto stage = game_lights::stage_rig(*table, chosen, node, kStage, table->static_light_count);
        const auto model = game_lights::model_rig(*table, chosen, kModel);
        const auto end = std::min(object.first_vertex + object.vertex_count, mesh.vertices.size());
        for (std::size_t i = object.first_vertex; i < end; ++i) {
            const auto& p = mesh.vertices[i];
            const Vec3 n = mesh.has_normal0() ? mesh.normal0[i] : Vec3{};
            auto& c = out->rgba[i];
            if (object.model) {
                // The model shader takes no vertex colour: 128 is 1.
                const auto light = game_lights::model_light(model, {n.x, n.y, n.z});
                for (std::size_t k = 0U; k < 3U; ++k) c[k] = byte(light[k]);
            } else {
                // Light x (colour / 255) / 255, and the texel twice that.
                const auto light = game_lights::stage_light(stage, {p.x, p.y, p.z}, {n.x, n.y, n.z});
                for (std::size_t k = 0U; k < 3U; ++k) c[k] = byte(256.0F / (255.0F * 255.0F) * light[k] * static_cast<float>(c[k]));
            }
        }
    }
    room.lit_table = table;
    room.lit = std::move(out);
    return room.lit;
}

std::shared_ptr<const Room> build_room(std::string_view name, const std::uint8_t* bytes, std::size_t size) noexcept {
    try {
        auto room = build_room_state(name, bytes, size, false);
        if (room && room->breakable_objects > 0U) room->broken = build_room_state(name, bytes, size, true);
        return room;
    } catch (...) {
        return nullptr;
    }
}

namespace {
std::atomic<bool> g_broken{false};
std::atomic<std::int64_t> g_broken_since_ms{0};

std::int64_t now_ms() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
}  // namespace

void set_broken(bool broken) noexcept {
    if (broken) g_broken_since_ms.store(now_ms());
    g_broken.store(broken);
}

bool broken() noexcept { return g_broken.load(); }

float broken_frames() noexcept {
    if (!g_broken.load()) return -1.0F;
    return static_cast<float>(now_ms() - g_broken_since_ms.load()) * 0.06F;
}

const Room& shown(const Room& room) noexcept {
    return g_broken.load() && room.broken ? *room.broken : room;
}

std::shared_ptr<const Room> shown(std::shared_ptr<const Room> room) noexcept {
    if (room && g_broken.load() && room->broken) return room->broken;
    return room;
}

void set_current(std::shared_ptr<const Room> room) noexcept {
    const std::lock_guard lock{g_mutex};
    g_room = std::move(room);
    g_spot = 0U;
    g_placed.reset();
}

std::shared_ptr<const Room> current() noexcept {
    const std::lock_guard lock{g_mutex};
    return g_room;
}

void set_spot(std::size_t index) noexcept {
    const std::lock_guard lock{g_mutex};
    g_spot = g_room && !g_room->spots.empty() ? index % g_room->spots.size() : 0U;
    g_placed.reset();
}

void place_at(const Vec3& point) noexcept {
    const std::lock_guard lock{g_mutex};
    if (g_room) g_placed = point;
}

Vec3 spot_position() noexcept {
    const std::lock_guard lock{g_mutex};
    if (g_placed) return *g_placed;
    if (!g_room || g_room->spots.empty()) return {};
    return g_room->spots[g_spot % g_room->spots.size()];
}

std::size_t spot() noexcept {
    const std::lock_guard lock{g_mutex};
    return g_spot;
}

Placement placement_for(std::span<const Vec3> rest, float yaw) noexcept {
    Placement out;
    const Vec3 spot = spot_position();
    out.pivot = spot;
    out.yaw = std::isfinite(yaw) ? yaw : 0.0F;
    if (rest.empty()) return out;
    double sx = 0.0, sz = 0.0;
    float low = std::numeric_limits<float>::infinity();
    for (const auto& v : rest) {
        sx += v.x;
        sz += v.z;
        low = std::min(low, v.y);
    }
    const auto n = static_cast<double>(rest.size());
    out.offset = {static_cast<float>(sx / n) - spot.x, low - spot.y, static_cast<float>(sz / n) - spot.z};
    return out;
}

Vec3 room_to_model(const Placement& placement, const Vec3& v) noexcept {
    // Same as view_renderer's room vertex placement.
    const float c = std::cos(placement.yaw), s = std::sin(placement.yaw);
    const float x = v.x - placement.pivot.x, z = v.z - placement.pivot.z;
    return {c * x + s * z + placement.pivot.x + placement.offset.x, v.y + placement.offset.y,
            -s * x + c * z + placement.pivot.z + placement.offset.z};
}

Vec3 model_to_room(const Placement& placement, const Vec3& v) noexcept {
    const float c = std::cos(placement.yaw), s = std::sin(placement.yaw);
    const float x = v.x - placement.pivot.x - placement.offset.x;
    const float z = v.z - placement.pivot.z - placement.offset.z;
    return {c * x - s * z + placement.pivot.x, v.y - placement.offset.y, s * x + c * z + placement.pivot.z};
}

Vec3 room_direction_to_model(const Placement& placement, const Vec3& d) noexcept {
    const float c = std::cos(placement.yaw), s = std::sin(placement.yaw);
    return {c * d.x + s * d.z, d.y, -s * d.x + c * d.z};
}

void set_active_collision(const void* owner, std::shared_ptr<const Room> room,
                          const Placement& placement) noexcept {
    const std::lock_guard lock{g_mutex};
    const bool same = g_collision && g_collision_owner == owner && g_collision->room == room &&
                      g_collision->placement.yaw == placement.yaw &&
                      g_collision->placement.pivot.x == placement.pivot.x &&
                      g_collision->placement.pivot.y == placement.pivot.y &&
                      g_collision->placement.pivot.z == placement.pivot.z &&
                      g_collision->placement.offset.x == placement.offset.x &&
                      g_collision->placement.offset.y == placement.offset.y &&
                      g_collision->placement.offset.z == placement.offset.z;
    if (same) return;
    g_collision_owner = owner;
    g_collision = ActiveCollision{std::move(room), placement, ++g_collision_revision};
}

void clear_active_collision(const void* owner) noexcept {
    const std::lock_guard lock{g_mutex};
    if (g_collision_owner != owner || !g_collision) return;
    g_collision.reset();
    g_collision_owner = nullptr;
    ++g_collision_revision;
}

std::optional<ActiveCollision> active_collision(const void* owner) noexcept {
    const std::lock_guard lock{g_mutex};
    if (owner == nullptr || g_collision_owner != owner || !g_collision || g_collision->source() == nullptr) {
        return std::nullopt;
    }
    return g_collision;
}

std::optional<environment_collision::SegmentHit> segment_hit_model(
    const ActiveCollision& collision, const Vec3& from, const Vec3& to, std::uint16_t skip_mask) noexcept {
    const auto* source = collision.source();
    if (source == nullptr) return std::nullopt;
    auto hit = environment_collision::segment_hit(source[0], model_to_room(collision.placement, from),
                                                  model_to_room(collision.placement, to), skip_mask);
    if (!hit) return std::nullopt;
    hit->point = room_to_model(collision.placement, hit->point);
    hit->normal = room_direction_to_model(collision.placement, hit->normal);
    return hit;
}

// Framing box of a stage scene: about one character on the floor spot.
constexpr float kStageFrameHalf = 120.0F;
constexpr float kStageFrameHeight = 200.0F;

std::unique_ptr<Session> open_stage(std::string_view name, const std::uint8_t* bytes,
                                    std::size_t size) noexcept {
    try {
        if (bytes == nullptr || size == 0U) return nullptr;
        auto archive = open_session(name, bytes, size);
        if (!archive || !is_stage_session(*archive)) return nullptr;
        std::shared_ptr<const Room> room = build_room(name, bytes, size);
        if (!room) return nullptr;
        // The largest SCM gives the session its canonical identity
        // (probe, inspection, capabilities); the drawn mesh is the room.
        const ChildResource* main = nullptr;
        const auto find = [&main](const auto& self, const std::vector<ChildResource>& children,
                                  std::size_t depth) -> void {
            for (const auto& child : children) {
                if (!child.source_bytes.empty() && child.probe.format == Format::Scm &&
                    (main == nullptr || child.source_bytes.size() > main->source_bytes.size())) {
                    main = &child;
                }
                if (depth < 3U) self(self, child.children, depth + 1U);
            }
        };
        find(find, archive->children, 0U);
        if (main == nullptr) return nullptr;
        auto stage = open_session(main->suggested_filename, main->source_bytes.data(), main->source_bytes.size());
        if (!stage) return nullptr;
        // The stage is drawn by the room pass (near-plane clipped, so the
        // camera can stand inside it). The session mesh is only a
        // character-sized framing box on the first floor spot, with one
        // degenerate triangle: the camera starts where a model would stand
        // (this box until start_view frames the floor's middle).
        Vec3 spot{};
        if (!room->spots.empty()) {
            spot = room->spots.front();
        } else if (!room->mesh.vertices.empty()) {
            spot = room->mesh.vertices.front();
        }
        Mesh anchor;
        for (const float y : {0.0F, kStageFrameHeight}) {
            for (const float x : {-kStageFrameHalf, kStageFrameHalf}) {
                for (const float z : {-kStageFrameHalf, kStageFrameHalf}) {
                    anchor.vertices.push_back({spot.x + x, spot.y + y, spot.z + z});
                }
            }
        }
        anchor.indices = {0U, 0U, 0U};
        stage->render_mesh = std::move(anchor);
        stage->render_triangle_texture_slots.clear();
        stage->attached_textures.clear();
        stage->hierarchy_overlay = room->hierarchy;
        stage->renderable = true;
        stage->archive_name = std::string{name};
        stage->detail = room->detail;
        stage->children = std::move(archive->children);
        // All session children came from the one stage PAC opened above. The
        // drawn stage identity comes from the largest SCM child (a copied byte
        // range), so its root span is not the children's coordinate space.
        // Keep the archive span as internal provenance; inspection.root stays
        // the SCM-identified stage document.
        stage->child_source_root = archive->child_source_root.has_value()
                                       ? archive->child_source_root
                                       : archive->inspection.root.source_span;
        stage->stage = std::move(room);
        // Framed on the middle of its walkable floor (the configuration's
        // spawn point, once one is loaded, comes from stage_start_view).
        if (const auto view = start_view(*stage->stage, std::nullopt)) (void)frame_start(stage.get(), *view);
        return stage;
    } catch (...) {
        return nullptr;
    }
}

std::shared_ptr<Session> make_effect_host(std::string_view name, const std::uint8_t* bytes,
                                          std::size_t size) noexcept {
    try {
        if (bytes == nullptr || size == 0U) return nullptr;
        auto source = std::make_shared<std::vector<std::uint8_t>>(bytes, bytes + size);
        auto loaded = load_effect_bank(source, 0U);
        if (!loaded || loaded->bank.records.empty()) return nullptr;
        auto host = std::make_shared<Session>();
        host->archive_name = std::string{name};
        host->receipts.push_back(preflight::receive("stage effects", name, {bytes, size}));
        host->effect_banks.push_back(std::move(*loaded));
        return host;
    } catch (...) {
        return nullptr;
    }
}

void set_effect_host(StageSlot slot, std::shared_ptr<const Session> host) noexcept {
    const std::lock_guard lock{g_mutex};
    g_effect_host[static_cast<std::size_t>(slot)] = std::move(host);
}

std::shared_ptr<const Session> effect_host(StageSlot slot) noexcept {
    const std::lock_guard lock{g_mutex};
    return g_effect_host[static_cast<std::size_t>(slot)];
}

std::shared_ptr<const SoundHost> make_sound_host(std::string_view name, const std::uint8_t* bytes,
                                                 std::size_t size) noexcept {
    try {
        if (bytes == nullptr || size == 0U) return nullptr;
        auto opened = open_session(name, bytes, size);
        if (opened == nullptr) return nullptr;
        // The archive itself or one of its files (snd_rNNN.pac: a SNDHD and a VAG).
        std::shared_ptr<const Session> bank;
        if (session_sound_count(opened.get()) > 0U) {
            bank = std::shared_ptr<const Session>{std::move(opened)};
        } else {
            for (std::size_t i = 0; i < opened->children.size() && bank == nullptr; ++i) {
                auto child = open_session_child(opened.get(), static_cast<int>(i));
                if (child != nullptr && session_sound_count(child.get()) > 0U) bank = std::move(child);
            }
        }
        if (bank == nullptr) return nullptr;
        auto host = std::make_shared<SoundHost>();
        host->archive_name = std::string{name};
        host->count = session_sound_count(bank.get());
        host->receipt = preflight::receive("stage sounds", name, {bytes, size});
        host->bank = std::move(bank);
        return host;
    } catch (...) {
        return nullptr;
    }
}

void set_sound_host(StageSlot slot, std::shared_ptr<const SoundHost> host) noexcept {
    const std::lock_guard lock{g_mutex};
    g_sound_host[static_cast<std::size_t>(slot)] = std::move(host);
}

std::shared_ptr<const SoundHost> sound_host(StageSlot slot) noexcept {
    const std::lock_guard lock{g_mutex};
    return g_sound_host[static_cast<std::size_t>(slot)];
}

void set_common_effect_host(std::shared_ptr<const Session> host) noexcept {
    const std::lock_guard lock{g_mutex};
    g_common_effect_host = std::move(host);
}

std::shared_ptr<const Session> common_effect_host() noexcept {
    const std::lock_guard lock{g_mutex};
    return g_common_effect_host;
}

namespace {
[[nodiscard]] std::string plain_name(std::string_view name) {
    const auto slash = name.find_last_of("/\\");
    if (slash != std::string_view::npos) name.remove_prefix(slash + 1U);
    std::string out{name};
    for (char& c : out) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    return out;
}
}  // namespace

std::string_view effect_lender(std::string_view opened) noexcept {
    // Whose records the classes ask for (docs/research/dmc3-action-effects-v200.md).
    constexpr std::array<std::pair<std::string_view, std::string_view>, 4> kLenders{{
        {"em000.pac", "em007.pac"}, {"em006.pac", "em000.pac"}, {"em007.pac", "em000.pac"}, {"em021.pac", "em017.pac"}}};
    try {
        const std::string name = plain_name(opened);
        for (const auto& [borrower, lender] : kLenders) if (borrower == name) return lender;
    } catch (...) {
    }
    return {};
}

std::shared_ptr<Session> make_lender_host(std::string_view name, const std::uint8_t* bytes, std::size_t size) noexcept {
    try {
        if (bytes == nullptr || size == 0U) return nullptr;
        const auto archive = open_session(name, bytes, size);
        if (!archive) return nullptr;
        auto host = std::make_shared<Session>();
        host->archive_name = plain_name(name);
        std::uint32_t slot = 0U;
        for (const auto& child : archive->children) {
            ++slot;
            if (!effect_bank::looks_like_bank(child.source_bytes)) continue;
            auto loaded = load_effect_bank(std::make_shared<std::vector<std::uint8_t>>(child.source_bytes), slot);
            if (loaded && !loaded->bank.records.empty()) host->effect_banks.push_back(std::move(*loaded));
        }
        return host->effect_banks.empty() ? nullptr : host;
    } catch (...) {
        return nullptr;
    }
}

void set_lender_host(std::shared_ptr<const Session> host) noexcept {
    const std::lock_guard lock{g_mutex};
    g_lender_host = std::move(host);
}

std::shared_ptr<const Session> lender_host(std::string_view opened) noexcept {
    const auto lender = effect_lender(opened);
    const std::lock_guard lock{g_mutex};
    return !lender.empty() && g_lender_host != nullptr && g_lender_host->archive_name == lender ? g_lender_host : nullptr;
}

void set_effect_host(std::shared_ptr<const Session> host) noexcept { set_effect_host(active_slot(), std::move(host)); }

std::shared_ptr<const Session> effect_host() noexcept { return effect_host(active_slot()); }

}  // namespace dmcresource::stage_room

namespace dmcresource {

StageSlot slot_for(const Session* session) noexcept {
    return session != nullptr && session->stage != nullptr ? StageSlot::scene : StageSlot::base;
}

void set_active_slot(StageSlot slot) noexcept { stage_room::g_active_slot.store(static_cast<int>(slot)); }

StageSlot active_slot() noexcept { return static_cast<StageSlot>(stage_room::g_active_slot.load()); }

}  // namespace dmcresource

namespace dmcresource::stage_room {

namespace {

// Möller-Trumbore: the distance along `dir` (unit) from `from` to the
// triangle, if it is hit within `limit`.
[[nodiscard]] bool ray_hits(const Vec3& from, const Vec3& dir, float limit, const Vec3& a, const Vec3& b,
                            const Vec3& c) noexcept {
    const Vec3 e1{b.x - a.x, b.y - a.y, b.z - a.z}, e2{c.x - a.x, c.y - a.y, c.z - a.z};
    const Vec3 p{dir.y * e2.z - dir.z * e2.y, dir.z * e2.x - dir.x * e2.z, dir.x * e2.y - dir.y * e2.x};
    const float det = e1.x * p.x + e1.y * p.y + e1.z * p.z;
    if (std::fabs(det) < 1.0e-8F) return false;
    const float inv = 1.0F / det;
    const Vec3 s{from.x - a.x, from.y - a.y, from.z - a.z};
    const float u = (s.x * p.x + s.y * p.y + s.z * p.z) * inv;
    if (u < 0.0F || u > 1.0F) return false;
    const Vec3 q{s.y * e1.z - s.z * e1.y, s.z * e1.x - s.x * e1.z, s.x * e1.y - s.y * e1.x};
    const float v = (dir.x * q.x + dir.y * q.y + dir.z * q.z) * inv;
    if (v < 0.0F || u + v > 1.0F) return false;
    const float t = (e2.x * q.x + e2.y * q.y + e2.z * q.z) * inv;
    return t > 0.0F && t < limit;
}

// Whether the segment from `from` to `to` passes clear of the stage: its
// collision first, then the room mesh it draws.
[[nodiscard]] bool clear_between(const Room& room, const Vec3& from, const Vec3& to) noexcept {
    for (const auto& source : room.collision_sources) {
        if (environment_collision::segment_hit(source, from, to)) return false;
    }
    Vec3 dir{to.x - from.x, to.y - from.y, to.z - from.z};
    const float length = std::hypot(dir.x, dir.y, dir.z);
    if (length < 1.0e-3F) return true;
    dir = {dir.x / length, dir.y / length, dir.z / length};
    const auto& m = room.mesh;
    for (std::size_t t = 0; t + 2U < m.indices.size(); t += 3U) {
        const auto ia = m.indices[t], ib = m.indices[t + 1U], ic = m.indices[t + 2U];
        if (ia >= m.vertices.size() || ib >= m.vertices.size() || ic >= m.vertices.size()) continue;
        if (ray_hits(from, dir, length, m.vertices[ia], m.vertices[ib], m.vertices[ic])) return false;
    }
    return true;
}

// The middle of all the stage's collision (every HITS record of every
// source, st006: 475 -800 0 .. 4542 1700 5500, middle 2508 450 2750), stood
// on its floor: of the floor records under that middle, the one whose
// height is nearest the floors' area-weighted mean height (st006: 0), so a
// ledge or a pit under the middle is not taken for the floor. With no floor
// under it, the floor record nearest it; with no floor at all, the middle.
[[nodiscard]] std::optional<Vec3> collision_middle(const Room& room) {
    Vec3 lo{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    Vec3 hi{-lo.x, -lo.y, -lo.z};
    double height_sum = 0.0, area_sum = 0.0;
    std::vector<Vec3> floor_centres;
    for (const auto& source : room.collision_sources) {
        for (const auto& t : source.triangles) {
            for (const auto* p : {&t.point_a, &t.point_b, &t.point_c}) {
                lo = {std::min(lo.x, p->x), std::min(lo.y, p->y), std::min(lo.z, p->z)};
                hi = {std::max(hi.x, p->x), std::max(hi.y, p->y), std::max(hi.z, p->z)};
            }
            if (t.normal.y < environment_collision::kWallNormalY) continue;
            const Vec3 e1{t.point_b.x - t.point_a.x, t.point_b.y - t.point_a.y, t.point_b.z - t.point_a.z};
            const Vec3 e2{t.point_c.x - t.point_a.x, t.point_c.y - t.point_a.y, t.point_c.z - t.point_a.z};
            const double area = 0.5 * std::hypot(e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z,
                                                  e1.x * e2.y - e1.y * e2.x);
            const Vec3 c{(t.point_a.x + t.point_b.x + t.point_c.x) / 3.0F,
                         (t.point_a.y + t.point_b.y + t.point_c.y) / 3.0F,
                         (t.point_a.z + t.point_b.z + t.point_c.z) / 3.0F};
            floor_centres.push_back(c);
            height_sum += c.y * area;
            area_sum += area;
        }
    }
    if (!(lo.x <= hi.x)) return std::nullopt;
    const Vec3 middle{(lo.x + hi.x) * 0.5F, (lo.y + hi.y) * 0.5F, (lo.z + hi.z) * 0.5F};
    if (floor_centres.empty()) return middle;
    const float mean = area_sum > 0.0 ? static_cast<float>(height_sum / area_sum) : floor_centres.front().y;
    // Every floor height in the column through the middle, top down.
    std::optional<float> best;
    for (const auto& source : room.collision_sources) {
        float top = hi.y + 1.0F;
        for (int guard = 0; guard < 64; ++guard) {
            const auto y = environment_collision::floor_below(source, {middle.x, top, middle.z}, top - lo.y + 1.0F);
            if (!y) break;
            if (!best || std::fabs(*y - mean) < std::fabs(*best - mean)) best = *y;
            top = *y - 2.0F;  // floor_below takes floors up to 1 above the point
        }
    }
    if (best) return Vec3{middle.x, *best, middle.z};
    return *std::min_element(floor_centres.begin(), floor_centres.end(), [&middle](const Vec3& a, const Vec3& b) {
        return std::hypot(a.x - middle.x, a.z - middle.z) < std::hypot(b.x - middle.x, b.z - middle.z);
    });
}

}  // namespace

std::optional<StartView> start_view(const Room& room, const std::optional<Spawn>& spawn) {
    try {
        std::optional<Vec3> foot;
        if (spawn) foot = spawn->position;
        if (!foot) foot = collision_middle(room);
        if (!foot && !room.spots.empty()) foot = room.spots.front();
        if (!foot) return std::nullopt;
        constexpr float kChest = 110.0F;  // a character's chest above its feet
        const Vec3 target{foot->x, foot->y + kChest, foot->z};
        // Behind the character (its heading; 0 degrees looks along +z), then
        // round it, nearer when nothing is clear far away.
        constexpr float kRad = 3.14159265358979F / 180.0F;
        const float heading = spawn && spawn->has_heading ? spawn->heading_degrees * kRad : 0.0F;
        StartView out;
        out.target = target;
        out.from_spawn = spawn.has_value();
        for (const float distance : {520.0F, 400.0F, 280.0F, 180.0F}) {
            for (const float turn : {0.0F, 30.0F, -30.0F, 60.0F, -60.0F, 90.0F, -90.0F, 120.0F, -120.0F, 150.0F,
                                     -150.0F, 180.0F}) {
                const float a = heading + turn * kRad;
                const Vec3 eye{target.x - std::sin(a) * distance, target.y + distance * 0.35F,
                               target.z - std::cos(a) * distance};
                // A little past the eye, so it does not stand against a wall.
                const Vec3 beyond{target.x + (eye.x - target.x) * 1.15F, target.y + (eye.y - target.y) * 1.15F,
                                  target.z + (eye.z - target.z) * 1.15F};
                if (clear_between(room, target, beyond)) {
                    out.eye = eye;
                    return out;
                }
            }
        }
        // Nowhere clear: close behind.
        out.eye = {target.x - std::sin(heading) * 120.0F, target.y + 40.0F, target.z - std::cos(heading) * 120.0F};
        return out;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<std::array<float, 2>> frame_start(Session* session, const StartView& view) {
    if (session == nullptr) return std::nullopt;
    const Vec3 d{view.target.x - view.eye.x, view.target.y - view.eye.y, view.target.z - view.eye.z};
    const float distance = std::hypot(d.x, d.y, d.z);
    if (!(distance > 1.0F)) return std::nullopt;
    // view_renderer's orbit stands 1.3 r / sin(0.5) from the framing centre,
    // r the box's centre-to-corner span (half side a: a sqrt 3).
    const float half = distance * std::sin(0.5F) / (1.3F * std::sqrt(3.0F));
    Mesh anchor;
    for (const float y : {-half, half}) {
        for (const float x : {-half, half}) {
            for (const float z : {-half, half}) {
                anchor.vertices.push_back({view.target.x + x, view.target.y + y, view.target.z + z});
            }
        }
    }
    anchor.indices = {0U, 0U, 0U};
    session->render_mesh = std::move(anchor);
    // camera_basis: forward (eye to target) = (cos p sin y, sin p, cos p cos y).
    const float flat = std::hypot(d.x, d.z);
    return std::array<float, 2>{flat > 1.0e-4F ? std::atan2(d.x, d.z) : 0.0F, std::atan2(d.y, std::max(flat, 1.0e-4F))};
}

std::vector<std::size_t> layout_sets_shown(std::string_view layout, bool broken) {
    std::vector<std::size_t> out;
    const auto parsed = parse_game(layout);
    for (std::size_t i = 0U; i < parsed.sets.size(); ++i) {
        if (parsed.sets[i].model >= 0 && set_shown(parsed.sets[i], broken)) out.push_back(i);
    }
    return out;
}

bool is_stage_session(const Session& session) noexcept {
    // A cutscene is its own scene: its stage pieces are already placed.
    if (session.demo != nullptr) return false;
    if (session.probe.format == Format::Scm) return true;
    return std::any_of(session.children.begin(), session.children.end(),
                       [](const ChildResource& c) { return stage_child(c, 1U); });
}

}  // namespace dmcresource::stage_room
