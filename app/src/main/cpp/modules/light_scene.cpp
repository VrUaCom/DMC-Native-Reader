#include "dmcresource/light_scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <numbers>

#include "dmcresource/demo_session.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/stage_room.h"
#include "dmcresource/texture_reencode.h"

namespace dmcresource::light_scene {
namespace {

using game_lights::LightRecord;
using game_lights::LightTable;
using Colour = std::array<std::uint8_t, 3>;

std::string number(double v) {
    char text[32];
    std::snprintf(text, sizeof text, "%.6g", std::fabs(v) < 1.0e-9 ? 0.0 : v);
    return text;
}

// Its colour is taken away instead of added (game_lights.h).
bool is_dark(const LightRecord& light) noexcept { return light.colour_modifier != 0U; }
// No list of the game takes a light with no flags (4 alone only on request).
bool is_off(const LightRecord& light) noexcept { return (light.flags & ~4U) == 0U; }

float chosen_within(const LightRecord& light) noexcept {
    return light.type == 0U && light.falloff > 0.0F ? 1.0F / std::sqrt(light.falloff) : 0.0F;
}

Colour bytes(const std::array<float, 3>& light, float scale) {
    Colour out{};
    for (std::size_t c = 0; c < 3U; ++c) out[c] = static_cast<std::uint8_t>(std::clamp(light[c] * scale, 0.0F, 255.0F));
    return out;
}

// The table with the chosen light only; all of them when none is chosen.
LightTable alone(LightTable table, int selected) {
    if (selected >= 0)
        for (auto& light : table.records)
            if (light.index != selected) light = LightRecord{.index = light.index};
    return table;
}

std::string place(const LightRecord& light) {
    return number(light.position[0]) + ", " + number(light.position[1]) + ", " + number(light.position[2]);
}

std::string name(const LightRecord& light) { return "Light " + std::to_string(light.index); }

// A light's hue as bright as it can be drawn; a black one is grey.
Colour hue(const LightRecord& light) {
    const int top = std::max({static_cast<int>(light.rgb[0]), static_cast<int>(light.rgb[1]), static_cast<int>(light.rgb[2])});
    if (top == 0) return {110U, 110U, 120U};
    const auto part = [top](std::uint16_t v) { return static_cast<std::uint8_t>(v * 255 / top); };
    return {part(light.rgb[0]), part(light.rgb[1]), part(light.rgb[2])};
}

Vec3 own(const LightRecord& light) { return {light.position[0], light.position[1], light.position[2]}; }

// A stage can hold a point light far outside itself (st413: 200000 away from
// lamps that stand within 6000): the others are what the view shows.
struct Crowd final {
    Vec3 middle{};
    float limit{std::numeric_limits<float>::max()};
};
Crowd crowd_of(const LightTable& table) {
    std::vector<Vec3> at;
    for (const auto& light : table.records)
        if (light.active && light.type == 0U) at.push_back(own(light));
    if (at.size() < 3U) return {};
    const auto median = [](std::vector<float> v) {
        const auto half = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2U);
        std::ranges::nth_element(v, half);
        return *half;
    };
    std::vector<float> x, y, z, away;
    for (const auto& p : at) x.push_back(p.x), y.push_back(p.y), z.push_back(p.z);
    Crowd out{{median(x), median(y), median(z)}, 0.0F};
    for (const auto& p : at) away.push_back(std::hypot(p.x - out.middle.x, p.y - out.middle.y, p.z - out.middle.z));
    out.limit = std::max(6000.0F, 5.0F * median(away));
    return out;
}
bool is_far(const Crowd& crowd, const LightRecord& light) noexcept {
    return light.type == 0U && std::hypot(light.position[0] - crowd.middle.x, light.position[1] - crowd.middle.y, light.position[2] - crowd.middle.z) > crowd.limit;
}

// The space the point lights take, their reach within reason.
struct Space final {
    Vec3 low{}, high{}, middle{};
    float radius{1000.0F};
};

Space space(const LightTable& table) {
    constexpr float kFar = std::numeric_limits<float>::max();
    Space out{{kFar, kFar, kFar}, {-kFar, -kFar, -kFar}, {}, 1000.0F};
    bool any = false;
    const auto crowd = crowd_of(table);
    for (const auto& light : table.records) {
        if (!light.active || light.type != 0U || is_far(crowd, light)) continue;
        any = true;
        const Vec3 at = own(light);
        const float r = std::min(reach(light), 1500.0F);
        out.low = {std::min(out.low.x, at.x - r), std::min(out.low.y, at.y - r), std::min(out.low.z, at.z - r)};
        out.high = {std::max(out.high.x, at.x + r), std::max(out.high.y, at.y + r), std::max(out.high.z, at.z + r)};
    }
    if (!any) return {{-1000.0F, -1000.0F, -1000.0F}, {1000.0F, 1000.0F, 1000.0F}, {}, 1000.0F};
    out.middle = {(out.low.x + out.high.x) / 2.0F, (out.low.y + out.high.y) / 2.0F, (out.low.z + out.high.z) / 2.0F};
    out.radius = std::max({out.high.x - out.low.x, out.high.y - out.low.y, out.high.z - out.low.z, 200.0F}) / 2.0F;
    return out;
}

// The floor under the lights: round steps around their space, at the lowest
// lamp or at 0, whichever is lower.
struct Grid final {
    float x0{}, x1{}, z0{}, z1{}, floor{}, step{100.0F};
};
Grid grid_of(const LightTable& table) {
    const auto s = space(table);
    Grid out;
    const auto crowd = crowd_of(table);
    for (const auto& light : table.records)
        if (light.active && light.type == 0U && !is_far(crowd, light)) out.floor = std::min(out.floor, light.position[1]);
    for (int i = 0; std::max(s.high.x - s.low.x, s.high.z - s.low.z) / out.step > 14.0F; ++i) out.step *= i % 2 == 0 ? 5.0F : 2.0F;
    out.x0 = std::floor(s.low.x / out.step) * out.step;
    out.x1 = std::ceil(s.high.x / out.step) * out.step;
    out.z0 = std::floor(s.low.z / out.step) * out.step;
    out.z1 = std::ceil(s.high.z / out.step) * out.step;
    return out;
}
float ball_radius(const LightTable& table) { return std::clamp(space(table).radius * 0.11F, 20.0F, 400.0F); }
// Where the ball lit as a character stands: beside the chosen point light, or
// the most central one, that lights characters; without one the place hardly
// matters and it keeps to the corner.
Vec3 model_ball(const LightTable& table, int selected) {
    const auto g = grid_of(table);
    const auto s = space(table);
    const auto crowd = crowd_of(table);
    const float r = ball_radius(table);
    const LightRecord* near = nullptr;
    float best = std::numeric_limits<float>::max();
    for (const auto& light : table.records) {
        const unsigned who = light.flags & 3U;
        if (!light.active || light.type != 0U || is_far(crowd, light) || (who != 1U && who != 2U)) continue;
        const float away = light.index == selected ? -1.0F : std::hypot(light.position[0] - s.middle.x, light.position[2] - s.middle.z);
        if (away < best) best = away, near = &light;
    }
    if (near == nullptr) return {g.x0 + r * 1.6F, g.floor + r, g.z0 + r * 1.6F};
    return {near->position[0] + r * 1.8F, std::max(g.floor + r, near->position[1] - r * 1.8F), near->position[2]};
}

const LightRecord* record(const LightTable& table, int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= table.records.size()) return nullptr;
    const auto& light = table.records[static_cast<std::size_t>(index)];
    return light.active ? &light : nullptr;
}

std::string line(const LightTable& table, const LightRecord& light) {
    int at = 0, count = 0;
    for (const auto& r : table.records) {
        if (!r.active) continue;
        ++count;
        if (r.index <= light.index) at = count;
    }
    std::string text = name(light) + " (" + std::to_string(at) + " of " + std::to_string(count) + "): " + type_name(light) + " at " + place(light);
    if (const float r = reach(light); r > 0.0F) text += ", reach " + number(std::round(static_cast<double>(r)));
    return text + ", RGB " + std::to_string(light.rgb[0]) + " " + std::to_string(light.rgb[1]) + " " + std::to_string(light.rgb[2]);
}

int shown_count(const LightTable& table, View view) {
    return static_cast<int>(std::ranges::count_if(table.records, [view](const LightRecord& r) { return r.active && shows(view, r); }));
}

constexpr const char* kNoLamps = "No lamps: only the table's ambient light";

std::mutex g_mutex;
std::shared_ptr<const LightTable> g_held;
std::weak_ptr<State> g_held_state;
std::string g_held_name;
std::shared_ptr<const std::vector<std::uint8_t>> g_held_bytes;

// The configuration whose lights a session without its own shows.
std::shared_ptr<const stage_markers::StageConfig> config_of(const Session& session) {
    const auto config = stage_markers::current(slot_for(&session));
    if (config == nullptr || config->lights == nullptr) return nullptr;
    std::string stage;
    if (session.stage != nullptr) {
        stage = session.stage->name;
    } else {
        // A model in the base room; a file that is a room itself stands in none.
        const auto room = stage_room::current();
        if (room == nullptr || !session.renderable || session.hits != nullptr || stage_room::is_stage_session(session)) return nullptr;
        stage = room->name;
    }
    const int ours = stage_markers::stage_number(stage), theirs = stage_markers::stage_number(config->name);
    if (ours >= 0 && theirs >= 0 && ours != theirs) return nullptr;
    return std::ranges::any_of(config->lights->records, &LightRecord::active) ? config : nullptr;
}

void collect(const std::string& name, std::span<const std::uint8_t> bytes, int depth, std::vector<Member>& out) {
    if (bytes.size() >= 4U && std::memcmp(bytes.data(), "LIG2", 4U) == 0) {
        if (const auto table = game_lights::read_light_table(bytes))
            out.push_back({name, std::make_shared<const std::vector<std::uint8_t>>(bytes.begin(), bytes.end()), std::make_shared<const LightTable>(*table)});
        return;
    }
    if (depth >= 3) return;
    const auto slots = texture_reencode::read_pac_slots(std::as_bytes(bytes));
    if (!slots) return;
    for (std::size_t slot = 0; slot < slots->size() && out.size() < 2U; ++slot) {
        const auto& extent = (*slots)[slot];
        if (extent.offset == 0U || extent.size == 0U) continue;
        collect(name + " / slot " + std::to_string(slot), bytes.subspan(static_cast<std::size_t>(extent.offset), static_cast<std::size_t>(extent.size)), depth + 1, out);
    }
}

}  // namespace

std::optional<Member> find_member(std::string_view name, std::span<const std::uint8_t> archive) {
    std::vector<Member> found;
    collect(std::string{name}, archive, 0, found);
    if (found.size() != 1U) return std::nullopt;
    return std::move(found.front());
}

std::shared_ptr<const LightTable> lights(const Session* session) {
    if (session == nullptr) return nullptr;
    if (session->lights->file != nullptr) return session->lights->file;
    const auto config = config_of(*session);
    return config != nullptr ? config->lights : nullptr;
}

View view(const Session* session) noexcept {
    if (session == nullptr) return View::hidden;
    if (session->lights->view) return *session->lights->view;
    if (session->lights->file != nullptr) return View::reach;
    return demo::is_demo(session) || session->stage == nullptr ? View::hidden : View::lamps;
}

bool shows(View view, const LightRecord& light) noexcept {
    const unsigned who = light.flags & 3U;
    return view == View::stage ? who == 1U || who == 3U : view == View::models ? who == 1U || who == 2U : view != View::hidden;
}

float reach(const LightRecord& light) noexcept {
    // Without fading it ends where the game no longer chooses it.
    const float lit = game_lights::lit_reach(light);
    return lit > 0.0F ? lit : chosen_within(light);
}

std::string type_name(const LightRecord& light) {
    const std::string type = light.type == 0U ? "point" : light.type == 1U ? "directional" : "type " + std::to_string(light.type);
    return (is_off(light) ? "unused " : is_dark(light) ? "dark " : "") + type;
}

std::vector<std::pair<std::string, std::string>> fields(const LightRecord& light) {
    std::vector<std::pair<std::string, std::string>> out;
    const bool point = light.type == 0U;
    out.emplace_back("Type", point             ? "Point: shines all round, weaker with distance"
                             : light.type == 1U ? "Directional: the same strength everywhere, like the sun"
                                                : "Type " + std::to_string(light.type) + " (not known)");
    out.emplace_back("Effect", is_off(light)    ? "None: the game does not light with it"
                               : is_dark(light) ? "Darkens: its colour is taken away from the light"
                                                : "Lights: its colour is added");
    // By the flags and the masks the game's stage objects (1) and models (2)
    // ask with; the type does not decide it.
    const unsigned who = light.flags & ~4U;
    out.emplace_back("Falls on", who == 1U   ? "The stage and the characters"
                                 : who == 2U ? "Characters and other models"
                                 : who == 3U ? "The stage"
                                             : "Nothing");
    out.emplace_back(light.type == 1U ? "Shines from (x, y, z)" : "Position (x, y, z)", place(light));
    if (point) {
        const float lit = game_lights::lit_reach(light), within = chosen_within(light);
        out.emplace_back("Fades out at (the sphere)", lit > 0.0F ? number(std::round(static_cast<double>(lit))) : "never: does not weaken");
        out.emplace_back("Chosen for objects within", within > 0.0F ? number(std::round(static_cast<double>(within))) : "any distance");
    }
    out.emplace_back("Colour (R, G, B)", std::to_string(light.rgb[0]) + ", " + std::to_string(light.rgb[1]) + ", " + std::to_string(light.rgb[2]) +
                                             (light.rgb == std::array<std::uint16_t, 3>{} ? " (black)" : ""));
    out.emplace_back("Flags", std::to_string(light.flags));
    out.emplace_back("Colour modifier (+0x01)", std::to_string(light.colour_modifier));
    if (point) {
        out.emplace_back("Fading (+0x1C)", number(static_cast<double>(light.aux_w)));
        out.emplace_back("Ranking (+0x20)", number(static_cast<double>(light.falloff)));
    }
    return out;
}

Vec3 drawn_at(const LightTable& table, const LightRecord& light) noexcept {
    const Vec3 at = own(light);
    if (light.type == 0U && !is_far(crowd_of(table), light)) return at;
    const auto s = space(table);
    const Vec3 off{at.x - s.middle.x, at.y - s.middle.y, at.z - s.middle.z};
    const float length = std::hypot(off.x, off.y, off.z), most = s.radius * 0.95F;
    if (length <= most) return at;
    const float k = most / length;
    return {s.middle.x + off.x * k, s.middle.y + off.y * k, s.middle.z + off.z * k};
}

Mesh lamps(const LightTable& table, int selected, View view) {
    Mesh mesh;
    const auto s = space(table);
    // 128 is a texel as it is (the scene's one texture is white).
    const auto vertex = [&mesh](Vec3 at, Vec3 normal, Colour c) {
        mesh.vertices.push_back(at);
        mesh.normal0.push_back(normal);
        mesh.uv0.push_back({0.5F, 0.5F});
        mesh.color0.push_back({c[0], c[1], c[2], 128U});
    };
    const auto ball = [&](Vec3 at, float radius, int around, int up, auto&& colour) {
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        for (int u = 0; u <= up; ++u)
            for (int a = 0; a <= around; ++a) {
                const float v = std::numbers::pi_v<float> * static_cast<float>(u) / static_cast<float>(up);
                const float w = 2.0F * std::numbers::pi_v<float> * static_cast<float>(a) / static_cast<float>(around);
                const Vec3 n{std::sin(v) * std::cos(w), std::cos(v), std::sin(v) * std::sin(w)};
                vertex({at.x + n.x * radius, at.y + n.y * radius, at.z + n.z * radius}, n, colour(n));
            }
        const auto row = static_cast<std::uint32_t>(around) + 1U;
        for (std::uint32_t u = 0; u < static_cast<std::uint32_t>(up); ++u)
            for (std::uint32_t a = 0; a + 1U < row; ++a) {
                const std::uint32_t p = base + u * row + a, q = p + row;
                mesh.indices.insert(mesh.indices.end(), {p, p + 1U, q, p + 1U, q + 1U, q});
            }
    };
    const float radius = std::clamp(s.radius * 0.018F, 4.0F, 60.0F);
    for (const auto& light : table.records) {
        if (!light.active) continue;
        auto colour = is_dark(light) ? Colour{12U, 12U, 16U} : hue(light);
        for (auto& c : colour) c = static_cast<std::uint8_t>(c / 2U + (is_dark(light) ? 0U : 1U));
        // One not shown is a point: the scene's triangles stay as many as its
        // texture slots.
        ball(drawn_at(table, light), shows(view, light) ? radius : 0.0F, 14, 8, [&](Vec3) { return colour; });
    }

    // What the lights do, by the game's own rule: a floor of a stage's plain
    // colour, and a white ball lit as a character is. Neither is in the file.
    const LightTable shown = alone(table, selected);
    const auto grid = grid_of(table);
    constexpr int kCells = 72;
    const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
    for (int z = 0; z <= kCells; ++z)
        for (int x = 0; x <= kCells; ++x) {
            const Vec3 at{grid.x0 + (grid.x1 - grid.x0) * static_cast<float>(x) / kCells, grid.floor, grid.z0 + (grid.z1 - grid.z0) * static_cast<float>(z) / kCells};
            const std::array q{at.x, at.y, at.z};
            const auto chosen = game_lights::select_lights(shown, q, 1U | 4U);
            const auto light = game_lights::stage_light(game_lights::stage_rig(shown, chosen, q, 1U, shown.static_light_count), q, {0.0F, 1.0F, 0.0F});
            // A stage colour of 0x80: light x 128 / 255 / 255 of the texel, twice.
            vertex(at, {0.0F, 1.0F, 0.0F}, bytes(light, 256.0F * 128.0F / (255.0F * 255.0F)));
        }
    for (std::uint32_t z = 0; z < kCells; ++z)
        for (std::uint32_t x = 0; x < kCells; ++x) {
            const std::uint32_t p = base + z * (kCells + 1U) + x, q = p + kCells + 1U;
            mesh.indices.insert(mesh.indices.end(), {p, q, p + 1U, p + 1U, q, q + 1U});
        }
    const Vec3 stand = model_ball(table, selected);
    const auto chosen = game_lights::select_lights(shown, {stand.x, stand.y, stand.z}, 2U | 4U | 8U);
    const auto rig = game_lights::model_rig(shown, chosen, 2U);
    ball(stand, ball_radius(table), 40, 24, [&](Vec3 n) { return bytes(game_lights::model_light(rig, {n.x, n.y, n.z}), 1.0F); });
    return mesh;
}

RenderScene scene(const LightTable& table) {
    RenderScene out;
    MeshPrimitive primitive;
    primitive.name = "Lights";
    primitive.mesh = lamps(table, -1);
    out.meshes.push_back(std::move(primitive));
    return out;
}

ImagePreview white() {
    ImagePreview out;
    out.width = out.height = 4U;
    out.rgba8.assign(4U * 4U * 4U, 255U);
    return out;
}

stage_markers::Overlay overlay(const LightTable& table, View shown, int selected, bool own_file) {
    const bool alone = own_file;
    stage_markers::Overlay out;
    if (shown == View::hidden) return out;
    const auto s = space(table);
    const auto add = [&out](Vec3 a, Vec3 b, Colour c, std::uint8_t width) { out.lines.push_back({a, b, c, width}); };
    const auto dim = [](Colour c, int percent) {
        for (auto& v : c) v = static_cast<std::uint8_t>(v * percent / 100);
        return c;
    };
    // The three great circles of a sphere.
    const auto sphere = [&](Vec3 at, float r, Colour c, std::uint8_t width, int steps, bool dashed = false) {
        for (int i = 0; i < steps; i += dashed ? 2 : 1) {
            const float a = 2.0F * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(steps);
            const float b = 2.0F * std::numbers::pi_v<float> * static_cast<float>(i + 1) / static_cast<float>(steps);
            const float ca = std::cos(a) * r, sa = std::sin(a) * r, cb = std::cos(b) * r, sb = std::sin(b) * r;
            add({at.x + ca, at.y, at.z + sa}, {at.x + cb, at.y, at.z + sb}, c, width);
            add({at.x + ca, at.y + sa, at.z}, {at.x + cb, at.y + sb, at.z}, c, width);
            add({at.x, at.y + ca, at.z + sa}, {at.x, at.y + cb, at.z + sb}, c, width);
        }
    };
    const float lamp = std::clamp(s.radius * 0.02F, 5.0F, 70.0F);
    const auto grid = grid_of(table);
    const float floor = grid.floor;
    // The grid's numbers give way to the lamps' names: they come last.
    std::vector<OverlayLabel> numbers;
    if (alone) {
        // The stage's own coordinates: a grid of round steps, X and Z written
        // along its edges.
        constexpr Colour kGrid{70U, 74U, 88U}, kText{150U, 156U, 170U};
        const float step = grid.step, x0 = grid.x0, x1 = grid.x1, z0 = grid.z0, z1 = grid.z1;
        // Every second number where there are many, and one at the corner.
        const int every = std::max(x1 - x0, z1 - z0) / step > 7.5F ? 2 : 1;
        int at = 0;
        for (float x = x0; x <= x1 + step * 0.5F; x += step, ++at) {
            add({x, floor, z0}, {x, floor, z1}, kGrid, 1U);
            if (at % every == 0) numbers.push_back({{x, floor, z1}, (x == x0 ? "X " : "") + number(static_cast<double>(x)), kText, false});
        }
        at = 0;
        for (float z = z0; z <= z1 + step * 0.5F; z += step, ++at) {
            add({x0, floor, z}, {x1, floor, z}, kGrid, 1U);
            if (at % every == 0 && z < z1 - step * 0.5F) numbers.push_back({{x0, floor, z}, (z == z0 ? "Z " : "") + number(static_cast<double>(z)), kText, false});
        }
    }
    if (alone) {
        const Vec3 ball = model_ball(table, selected);
        out.labels.push_back({{ball.x, ball.y + ball_radius(table) * 1.15F, ball.z}, "a character's light", {200U, 204U, 214U}});
        if (std::ranges::none_of(table.records, &LightRecord::active))
            out.labels.push_back({{s.middle.x, s.middle.y + s.radius * 0.6F, s.middle.z}, kNoLamps, {200U, 204U, 214U}});
    }
    const bool one = record(table, selected) != nullptr;
    const auto crowd = crowd_of(table);
    for (const auto& light : table.records) {
        if (!light.active || !shows(shown, light)) continue;
        const bool chosen = light.index == selected;
        const Vec3 at = drawn_at(table, light);
        const bool far = is_far(crowd, light);
        // Among the others the chosen one stands out: they go dark.
        const Colour colour = one && !chosen ? dim(hue(light), 45) : hue(light);
        const std::uint8_t width = chosen ? 2U : 1U;
        if (!alone || chosen) sphere(at, chosen ? lamp * 1.6F : lamp, chosen ? Colour{255U, 255U, 255U} : colour, 2U, chosen ? 32 : 16);
        if (light.type == 1U) {
            // Its light goes the same way everywhere: an arrow to the middle.
            const Vec3 to{s.middle.x - at.x, s.middle.y - at.y, s.middle.z - at.z};
            const float length = std::max(1.0F, std::hypot(to.x, to.y, to.z)), k = s.radius * 0.35F / length;
            const Vec3 tip{at.x + to.x * k, at.y + to.y * k, at.z + to.z * k};
            add(at, tip, colour, 2U);
            const Vec3 back{tip.x - to.x * k * 0.25F, tip.y - to.y * k * 0.25F, tip.z - to.z * k * 0.25F};
            const float w = s.radius * 0.035F;
            for (const Vec3 side : {Vec3{w, 0, 0}, Vec3{-w, 0, 0}, Vec3{0, w, 0}, Vec3{0, -w, 0}, Vec3{0, 0, w}, Vec3{0, 0, -w}})
                add(tip, {back.x + side.x, back.y + side.y, back.z + side.z}, colour, 2U);
        } else {
            if (const float r = reach(light); r > 0.0F && !far && !is_off(light) && (shown != View::lamps || chosen) && (!one || chosen))
                sphere(at, r, chosen ? colour : dim(colour, 70), width, 64, is_dark(light));
            if (alone) add(at, {at.x, floor, at.z}, dim(colour, 40), 1U);
        }
        // A pure blue name does not read on the dark ground: half way to white.
        Colour name_colour = hue(light);
        for (auto& v : name_colour) v = static_cast<std::uint8_t>((v + 255) / 2);
        if (one) name_colour = dim(name_colour, 60);
        std::string text = std::to_string(light.index) + " " + type_name(light) + (far ? ", far away" : "");
        if (chosen) text = name(light) + "  " + place(light);
        OverlayLabel label{{at.x, at.y + lamp * 1.5F, at.z}, std::move(text), chosen ? Colour{255U, 255U, 255U} : name_colour};
        // The chosen one's name has its place before the others'.
        out.labels.insert(chosen ? out.labels.begin() : out.labels.end(), std::move(label));
    }
    out.labels.insert(out.labels.end(), std::make_move_iterator(numbers.begin()), std::make_move_iterator(numbers.end()));
    return out;
}

// The scene of a light file under all its lights, or the chosen one alone.
void relight(State& state, View shown) {
    if (state.file != nullptr && state.scene != nullptr) *state.scene = lamps(*state.file, state.selected, shown);
}
void relight(Session* session) { relight(*session->lights, view(session)); }

std::string next_view(Session* session) {
    const auto table = lights(session);
    if (table == nullptr) return "This file has no lights";
    constexpr std::array kOrder{View::reach, View::stage, View::models, View::lamps, View::hidden};
    const int all = shown_count(*table, View::reach);
    std::size_t at = static_cast<std::size_t>(std::ranges::find(kOrder, view(session)) - kOrder.begin());
    View next{};
    int count = 0;
    do {
        at = (at + 1U) % kOrder.size();
        next = kOrder[at];
        count = shown_count(*table, next);
        // Those for the stage or the characters only where that is some of them.
    } while ((next == View::stage || next == View::models) && (count == 0 || count == all));
    auto& state = *session->lights;
    state.view = next;
    if (const auto* chosen = record(*table, state.selected); chosen == nullptr || !shows(next, *chosen)) state.selected = -1;
    relight(session);
    const std::string some = std::to_string(count) + " of " + std::to_string(all);
    switch (next) {
        case View::reach: return "Lights and how far each shines";
        case View::stage: return "Lights of the stage: " + some;
        case View::models: return "Lights of the characters: " + some;
        case View::lamps: return "Lights";
        default: return "Lights hidden";
    }
}

std::string step(Session* session, int way) {
    const auto table = lights(session);
    if (table == nullptr) return "This file has no lights";
    if (std::ranges::none_of(table->records, &LightRecord::active)) return kNoLamps;
    auto& state = *session->lights;
    if (view(session) == View::hidden) state.view = View::lamps;
    const int count = static_cast<int>(table->records.size());
    int next = state.selected < 0 ? (way < 0 ? count : -1) : state.selected;
    do next += way < 0 ? -1 : 1;
    while (next >= 0 && next < count && (record(*table, next) == nullptr || !shows(view(session), *record(*table, next))));
    state.selected = next < 0 || next >= count ? -1 : next;
    relight(session);
    const auto* light = record(*table, state.selected);
    return light != nullptr ? line(*table, *light) : "All lights: " + game_lights::describe(*table);
}

void hold(const Session& session) {
    const auto table = lights(&session);
    const auto config = session.lights->file == nullptr ? config_of(session) : nullptr;
    const std::lock_guard lock{g_mutex};
    g_held = table;
    g_held_name = config != nullptr ? config->light_member : session.lights->member;
    g_held_bytes = config != nullptr ? config->light_bytes : session.lights->bytes;
    g_held_state = session.lights;
}

Card card(int marker) {
    const std::lock_guard lock{g_mutex};
    const auto* light = g_held == nullptr || marker < kFirstMarker ? nullptr : record(*g_held, marker - kFirstMarker);
    if (light == nullptr) return {};
    return {name(*light), fields(*light), g_held_bytes != nullptr};
}

std::unique_ptr<Session> open_file(int marker) {
    std::string member;
    std::shared_ptr<const std::vector<std::uint8_t>> bytes;
    {
        const std::lock_guard lock{g_mutex};
        member = g_held_name;
        bytes = g_held_bytes;
    }
    if (bytes == nullptr) return nullptr;
    auto session = open_session(member, bytes->data(), bytes->size());
    // The lamp held is the one chosen there.
    if (session != nullptr && session->lights->file != nullptr && record(*session->lights->file, marker - kFirstMarker) != nullptr) {
        session->lights->selected = marker - kFirstMarker;
        relight(session.get());
    }
    return session;
}

std::string choose(int marker) {
    const std::lock_guard lock{g_mutex};
    const auto state = g_held_state.lock();
    const auto* light = g_held == nullptr || marker < kFirstMarker ? nullptr : record(*g_held, marker - kFirstMarker);
    if (state == nullptr || light == nullptr) return {};
    state->selected = light->index;
    relight(*state, state->view.value_or(View::reach));
    return line(*g_held, *light);
}

}  // namespace dmcresource::light_scene
