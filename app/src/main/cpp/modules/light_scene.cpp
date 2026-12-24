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

// The space the point lights take, their reach within reason.
struct Space final {
    Vec3 low{}, high{}, middle{};
    float radius{1000.0F};
};

Space space(const LightTable& table) {
    constexpr float kFar = std::numeric_limits<float>::max();
    Space out{{kFar, kFar, kFar}, {-kFar, -kFar, -kFar}, {}, 1000.0F};
    bool any = false;
    for (const auto& light : table.records) {
        if (!light.active || light.type != 0U) continue;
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

float reach(const LightRecord& light) noexcept {
    return light.type == 0U && light.falloff > 0.0F ? 1.0F / std::sqrt(light.falloff) : 0.0F;
}

std::string type_name(const LightRecord& light) {
    return light.type == 0U ? "point" : light.type == 1U ? "directional" : "type " + std::to_string(light.type);
}

std::vector<std::pair<std::string, std::string>> fields(const LightRecord& light) {
    std::vector<std::pair<std::string, std::string>> out;
    out.emplace_back("Type", light.type == 0U   ? "Point: shines all round, weaker with distance"
                             : light.type == 1U ? "Directional: the same strength everywhere"
                                                : "Type " + std::to_string(light.type) + " (not known)");
    out.emplace_back(light.type == 1U ? "Shines from (x, y, z)" : "Position (x, y, z)", place(light));
    if (const float r = reach(light); r > 0.0F) out.emplace_back("Reach (the sphere's radius)", number(static_cast<double>(r)));
    else if (light.type == 0U) out.emplace_back("Reach", "no falloff: no end");
    out.emplace_back("Colour (R, G, B)", std::to_string(light.rgb[0]) + ", " + std::to_string(light.rgb[1]) + ", " + std::to_string(light.rgb[2]) +
                                             (light.rgb == std::array<std::uint16_t, 3>{} ? " (black)" : ""));
    // The candidate rules of game_lights.h: 1 stage objects, 2 models.
    const unsigned who = light.flags & ~4U;
    std::string whom = who == 1U ? "Stage objects and models" : who == 2U ? "Models" : who == 3U ? "Stage objects" : "Neither, by its flags";
    if (light.colour_modifier != 0U) whom += "; its colour has a modifier the Reader does not run, so it lights nothing here";
    out.emplace_back("Lights", whom);
    out.emplace_back("Flags", std::to_string(light.flags));
    if (light.colour_modifier != 0U) out.emplace_back("Colour modifier", std::to_string(light.colour_modifier));
    out.emplace_back("Falloff (+0x20)", number(static_cast<double>(light.falloff)));
    out.emplace_back("Word +0x1C", number(static_cast<double>(light.aux_w)));
    return out;
}

Vec3 drawn_at(const LightTable& table, const LightRecord& light) noexcept {
    const Vec3 at = own(light);
    if (light.type == 0U) return at;
    const auto s = space(table);
    const Vec3 off{at.x - s.middle.x, at.y - s.middle.y, at.z - s.middle.z};
    const float length = std::hypot(off.x, off.y, off.z), most = s.radius * 0.95F;
    if (length <= most) return at;
    const float k = most / length;
    return {s.middle.x + off.x * k, s.middle.y + off.y * k, s.middle.z + off.z * k};
}

Mesh lamps(const LightTable& table) {
    Mesh mesh;
    const float radius = std::clamp(space(table).radius * 0.018F, 4.0F, 60.0F);
    constexpr int kAround = 14, kUp = 8;
    for (const auto& light : table.records) {
        if (!light.active) continue;
        const Vec3 at = drawn_at(table, light);
        const auto colour = hue(light);
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        for (int u = 0; u <= kUp; ++u)
            for (int a = 0; a <= kAround; ++a) {
                const float v = std::numbers::pi_v<float> * static_cast<float>(u) / kUp, w = 2.0F * std::numbers::pi_v<float> * static_cast<float>(a) / kAround;
                const Vec3 n{std::sin(v) * std::cos(w), std::cos(v), std::sin(v) * std::sin(w)};
                mesh.vertices.push_back({at.x + n.x * radius, at.y + n.y * radius, at.z + n.z * radius});
                mesh.normal0.push_back(n);
                mesh.color0.push_back({colour[0], colour[1], colour[2], 128U});
            }
        for (std::uint32_t u = 0; u < kUp; ++u)
            for (std::uint32_t a = 0; a < kAround; ++a) {
                const std::uint32_t p = base + u * (kAround + 1U) + a, q = p + kAround + 1U;
                mesh.indices.insert(mesh.indices.end(), {p, p + 1U, q, p + 1U, q + 1U, q});
            }
    }
    return mesh;
}

stage_markers::Overlay overlay(const LightTable& table, View shown, int selected, bool alone) {
    stage_markers::Overlay out;
    if (shown == View::hidden) return out;
    const auto s = space(table);
    const auto add = [&out](Vec3 a, Vec3 b, Colour c, std::uint8_t width) { out.lines.push_back({a, b, c, width}); };
    const auto dim = [](Colour c, int percent) {
        for (auto& v : c) v = static_cast<std::uint8_t>(v * percent / 100);
        return c;
    };
    // The three great circles of a sphere.
    const auto sphere = [&](Vec3 at, float r, Colour c, std::uint8_t width, int steps) {
        for (int i = 0; i < steps; ++i) {
            const float a = 2.0F * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(steps);
            const float b = 2.0F * std::numbers::pi_v<float> * static_cast<float>(i + 1) / static_cast<float>(steps);
            const float ca = std::cos(a) * r, sa = std::sin(a) * r, cb = std::cos(b) * r, sb = std::sin(b) * r;
            add({at.x + ca, at.y, at.z + sa}, {at.x + cb, at.y, at.z + sb}, c, width);
            add({at.x + ca, at.y + sa, at.z}, {at.x + cb, at.y + sb, at.z}, c, width);
            add({at.x, at.y + ca, at.z + sa}, {at.x, at.y + cb, at.z + sb}, c, width);
        }
    };
    const float lamp = std::clamp(s.radius * 0.02F, 5.0F, 70.0F);
    float floor = std::numeric_limits<float>::max();
    for (const auto& light : table.records)
        if (light.active && light.type == 0U) floor = std::min(floor, light.position[1]);
    if (floor > 1.0e30F) floor = 0.0F;
    floor = std::min(floor, 0.0F);
    if (alone) {
        // The stage's own coordinates: a grid of round steps, X and Z written
        // along its edges.
        constexpr Colour kGrid{58U, 62U, 74U}, kText{150U, 156U, 170U};
        float step = 100.0F;
        for (int i = 0; std::max(s.high.x - s.low.x, s.high.z - s.low.z) / step > 14.0F; ++i) step *= i % 2 == 0 ? 5.0F : 2.0F;
        const float x0 = std::floor(s.low.x / step) * step, x1 = std::ceil(s.high.x / step) * step;
        const float z0 = std::floor(s.low.z / step) * step, z1 = std::ceil(s.high.z / step) * step;
        // Every second number where there are many, and one at the corner.
        const int every = std::max(x1 - x0, z1 - z0) / step > 7.5F ? 2 : 1;
        int at = 0;
        for (float x = x0; x <= x1 + step * 0.5F; x += step, ++at) {
            add({x, floor, z0}, {x, floor, z1}, kGrid, 1U);
            if (at % every == 0) out.labels.push_back({{x, floor, z1}, (x == x0 ? "X " : "") + number(static_cast<double>(x)), kText});
        }
        at = 0;
        for (float z = z0; z <= z1 + step * 0.5F; z += step, ++at) {
            add({x0, floor, z}, {x1, floor, z}, kGrid, 1U);
            if (at % every == 0 && z < z1 - step * 0.5F) out.labels.push_back({{x0, floor, z}, (z == z0 ? "Z " : "") + number(static_cast<double>(z)), kText});
        }
    }
    const bool one = record(table, selected) != nullptr;
    for (const auto& light : table.records) {
        if (!light.active) continue;
        const bool chosen = light.index == selected;
        const Vec3 at = drawn_at(table, light);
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
            if (const float r = reach(light); r > 0.0F && (shown == View::reach || chosen) && (!one || chosen))
                sphere(at, r, chosen ? colour : dim(colour, 70), width, 64);
            if (alone) add(at, {at.x, floor, at.z}, dim(colour, 40), 1U);
        }
        std::string text = std::to_string(light.index) + (light.type == 0U ? " point" : light.type == 1U ? " directional" : " type " + std::to_string(light.type));
        if (chosen) text = name(light) + "  " + place(light);
        out.labels.push_back({{at.x, at.y + lamp * 1.5F, at.z}, text, chosen ? Colour{255U, 255U, 255U} : colour});
    }
    return out;
}

std::string next_view(Session* session) {
    if (lights(session) == nullptr) return "This file has no lights";
    const View now = view(session);
    const View next = now == View::reach ? View::lamps : now == View::lamps ? View::hidden : View::reach;
    session->lights->view = next;
    if (next == View::hidden) session->lights->selected = -1;
    return next == View::reach ? "Lights and how far each shines" : next == View::lamps ? "Lights" : "Lights hidden";
}

std::string step(Session* session, int way) {
    const auto table = lights(session);
    if (table == nullptr) return "This file has no lights";
    auto& state = *session->lights;
    if (view(session) == View::hidden) state.view = View::lamps;
    const int count = static_cast<int>(table->records.size());
    int next = state.selected < 0 ? (way < 0 ? count : -1) : state.selected;
    do next += way < 0 ? -1 : 1;
    while (next >= 0 && next < count && record(*table, next) == nullptr);
    state.selected = next < 0 || next >= count ? -1 : next;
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
    if (session != nullptr && session->lights->file != nullptr && record(*session->lights->file, marker - kFirstMarker) != nullptr)
        session->lights->selected = marker - kFirstMarker;
    return session;
}

std::string choose(int marker) {
    const std::lock_guard lock{g_mutex};
    const auto state = g_held_state.lock();
    const auto* light = g_held == nullptr || marker < kFirstMarker ? nullptr : record(*g_held, marker - kFirstMarker);
    if (state == nullptr || light == nullptr) return {};
    state->selected = light->index;
    return line(*g_held, *light);
}

}  // namespace dmcresource::light_scene
