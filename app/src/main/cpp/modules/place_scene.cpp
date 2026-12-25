#include "dmcresource/place_scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <mutex>
#include <vector>

#include "dmcresource/resource_session.h"

namespace dmcresource::place_scene {
namespace {

using stage_config::Kind;
using stage_markers::Marker;
using stage_markers::Shape;

constexpr std::array kKinds{Kind::Pos, Kind::Eve, Kind::Cam, Kind::Itm, Kind::Ste};

std::mutex g_mutex;
std::weak_ptr<State> g_held;

bool finite(const Vec3& p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }

}  // namespace

std::size_t count(const stage_markers::StageConfig& config, Kind kind) noexcept {
    return static_cast<std::size_t>(std::ranges::count(config.markers, kind, &Marker::source));
}

std::string counted(Kind kind, std::size_t n) {
    const auto [one, many] = [kind]() -> std::pair<const char*, const char*> {
        switch (kind) {
            case Kind::Pos: return {"spawn point", "spawn points"};
            case Kind::Eve: return {"event zone", "event zones"};
            case Kind::Cam: return {"camera zone or path", "camera zones and paths"};
            case Kind::Itm: return {"item", "items"};
            case Kind::Ste: return {"placed effect", "placed effects"};
            default: return {"record", "records"};
        }
    }();
    return std::to_string(n) + " " + (n == 1U ? one : many);
}

std::string_view drawn_as(Kind kind) noexcept {
    switch (kind) {
        case Kind::Pos: return "green posts; the arrow is the way the character faces";
        case Kind::Eve: return "orange boxes, where something happens when you step in";
        case Kind::Cam: return "blue boxes, each the area a camera is used in; blue lines, the way the camera or its aim moves";
        case Kind::Itm: return "yellow posts";
        case Kind::Ste: return "violet posts, with the effect's number";
        default: return {};
    }
}

std::optional<Extent> extent(const stage_markers::StageConfig& config) {
    std::vector<Vec3> at;
    float floor = std::numeric_limits<float>::max();
    for (const auto& marker : config.markers)
        for (const auto& p : marker.points) {
            const Vec3 v{p.x, p.y, p.z};
            if (!finite(v)) continue;
            at.push_back(v);
            if (marker.source == Kind::Pos || marker.source == Kind::Itm) floor = std::min(floor, v.y);
        }
    if (at.empty()) return std::nullopt;
    if (floor == std::numeric_limits<float>::max()) floor = std::ranges::min(at, {}, &Vec3::y).y;
    // Half of the points lie within `usual` of the middle one: what is many
    // times farther is a place put out of the way.
    const auto median = [](std::vector<float> v) {
        const auto half = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2U);
        std::ranges::nth_element(v, half);
        return *half;
    };
    std::vector<float> xs, zs, away;
    for (const auto& p : at) xs.push_back(p.x), zs.push_back(p.z);
    const float mx = median(xs), mz = median(zs);
    for (const auto& p : at) away.push_back(std::hypot(p.x - mx, p.z - mz));
    const float limit = std::max(6000.0F, 6.0F * median(away));
    constexpr float kFar = std::numeric_limits<float>::max();
    Extent out{{kFar, kFar, kFar}, {-kFar, -kFar, -kFar}, floor};
    for (const auto& p : at) {
        if (std::hypot(p.x - mx, p.z - mz) > limit) continue;
        out.low = {std::min(out.low.x, p.x), std::min(out.low.y, p.y), std::min(out.low.z, p.z)};
        out.high = {std::max(out.high.x, p.x), std::max(out.high.y, p.y), std::max(out.high.z, p.z)};
    }
    if (out.low.x > out.high.x) return std::nullopt;
    // A single place still gets a floor around it.
    const float room = std::max(300.0F, 0.08F * std::max(out.high.x - out.low.x, out.high.z - out.low.z));
    out.low.x -= room, out.low.z -= room, out.high.x += room, out.high.z += room;
    return out;
}

Mesh floor_mesh(const Extent& e) {
    const auto grid = grid_around(e.low, e.high, e.floor);
    Mesh mesh;
    for (const auto& [x, z] : {std::pair{grid.x0, grid.z0}, {grid.x1, grid.z0}, {grid.x0, grid.z1}, {grid.x1, grid.z1}}) {
        mesh.vertices.push_back({x, grid.floor, z});
        mesh.normal0.push_back({0.0F, 1.0F, 0.0F});
        mesh.uv0.push_back({0.5F, 0.5F});
        mesh.color0.push_back({20U, 21U, 26U, 128U});
    }
    mesh.indices = {0U, 2U, 1U, 1U, 2U, 3U};
    return mesh;
}

bool shows(const State& state, const Marker& marker) noexcept {
    return state.view == kAll || (state.view != kHidden && state.view == static_cast<int>(marker.source));
}

std::string next_view(Session* session) {
    if (session == nullptr || session->places->config == nullptr) return "This file places nothing";
    auto& state = *session->places;
    std::vector<int> order{kAll};
    std::string all;
    for (const auto kind : kKinds)
        if (const auto n = count(*state.config, kind); n > 0U) {
            order.push_back(static_cast<int>(kind));
            all += (all.empty() ? "" : ", ") + counted(kind, n);
        }
    if (order.size() == 2U) order.pop_back();  // one kind: all of them
    order.push_back(kHidden);
    const auto now = std::ranges::find(order, state.view);
    state.view = now == order.end() || now + 1 == order.end() ? order.front() : *(now + 1);
    if (state.selected >= 0 && !shows(state, state.config->markers[static_cast<std::size_t>(state.selected)])) state.selected = -1, state.about = false;
    if (state.view == kHidden) return "Places hidden";
    if (state.view == kAll) return "All places: " + all;
    const auto kind = static_cast<Kind>(state.view);
    return counted(kind, count(*state.config, kind)) + ": " + std::string{drawn_as(kind)};
}

stage_markers::Overlay overlay(const State& state, bool grid) {
    stage_markers::Overlay out;
    if (state.config == nullptr) return out;
    if (state.view != kHidden && state.view != kAll) {
        out = stage_markers::build_overlay(*state.config, state.selected, state.view);
        for (auto& label : out.labels) label.moves = out.labels.size() <= 40U;
    } else if (state.view == kAll) {
        // Together: the many camera zones lie darker behind the rest, and a
        // name without room for it is left out (one kind at a time has all).
        const bool few = state.config->markers.size() <= 10U;
        for (const auto kind : {Kind::Cam, Kind::Ste, Kind::Eve, Kind::Itm, Kind::Pos}) {
            auto one = stage_markers::build_overlay(*state.config, state.selected, static_cast<int>(kind));
            if (kind == Kind::Cam && !few)
                for (auto& line : one.lines)
                    if (line.width == 1U)
                        for (auto& c : line.color) c = static_cast<std::uint8_t>(c / 2U);
            for (auto& label : one.labels) label.moves = few;
            out.lines.insert(out.lines.end(), one.lines.begin(), one.lines.end());
            out.labels.insert(out.labels.begin(), one.labels.begin(), one.labels.end());
        }
        if (state.selected >= 0) {
            const auto& name = state.config->markers[static_cast<std::size_t>(state.selected)].label;
            const auto held_label = std::ranges::find(out.labels, name, &OverlayLabel::text);
            if (held_label != out.labels.end()) held_label->moves = true, std::rotate(out.labels.begin(), held_label, held_label + 1);
        }
    }
    if (grid)
        if (const auto around = extent(*state.config)) draw_grid(grid_around(around->low, around->high, around->floor), out.lines, out.labels);
    return out;
}

Vec3 centre(const Marker& marker) noexcept {
    Vec3 out{};
    if (marker.points.empty()) return out;
    const float n = static_cast<float>(marker.points.size());
    for (const auto& p : marker.points) out = {out.x + p.x / n, out.y + p.y / n, out.z + p.z / n};
    if (marker.shape == Shape::Area) out.y += std::max(marker.height, 0.0F) / 2.0F;
    return out;
}

void hold(const Session& session, int index) {
    session.places->selected = index;
    const std::lock_guard lock{g_mutex};
    g_held = session.places;
}

std::shared_ptr<const stage_markers::StageConfig> held() noexcept {
    const std::lock_guard lock{g_mutex};
    const auto state = g_held.lock();
    return state != nullptr ? state->config : nullptr;
}

void release() noexcept {
    const std::lock_guard lock{g_mutex};
    if (const auto state = g_held.lock(); state != nullptr && !state->about) state->selected = -1;
}

std::string turn_about() {
    const std::lock_guard lock{g_mutex};
    const auto state = g_held.lock();
    if (state == nullptr || state->selected < 0) return {};
    state->about = true;
    return "The view turns about: " + state->config->markers[static_cast<std::size_t>(state->selected)].title;
}

}  // namespace dmcresource::place_scene
