#include "dmcresource/flat_view.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

#include "dmcresource/demo_session.h"
#include "dmcresource/environment_collision.h"
#include "dmcresource/light_scene.h"
#include "dmcresource/raster_card.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/stage_markers.h"
#include "dmcresource/stage_room.h"

namespace dmcresource::flat_view {
namespace {

constexpr int kSide = 1080;

// The lamps as places of their own, for the plan.
std::vector<stage_markers::Marker> lamps(const game_lights::LightTable& table) {
    std::vector<stage_markers::Marker> out;
    for (const auto& light : table.records) {
        if (!light.active) continue;
        stage_markers::Marker m;
        m.meaning = "lights";
        m.record = light.index;
        const Vec3 at = light_scene::drawn_at(table, light);
        m.points = {{at.x, at.y, at.z}};
        const int top = std::max({1, static_cast<int>(light.rgb[0]), static_cast<int>(light.rgb[1]), static_cast<int>(light.rgb[2])});
        const auto part = [top](int v) { return static_cast<std::uint8_t>(90 + v * 165 / top); };
        m.color = {part(light.rgb[0]), part(light.rgb[1]), part(light.rgb[2])};
        m.label = "Light " + std::to_string(light.index);
        out.push_back(std::move(m));
    }
    return out;
}

// The surfaces that face up, seen from above: the higher, the lighter. Faces
// that look down (ceilings) and walls are left out. `around`: the part of the
// stage to show; the scenery far outside it is cut off.
struct Area final {
    float x0, x1, z0, z1;
};
ImagePreview floors(const Mesh& mesh, std::string_view title, const Area* around = nullptr) {
    raster::Canvas canvas(kSide, kSide);
    canvas.fill(0, 0, kSide, kSide, raster::kBackground);
    canvas.text(16, 12, title, raster::kLabel, 2);
    struct Face final {
        Vec3 a, b, c;
        float shade;
    };
    std::vector<Face> faces;
    constexpr float kFar = std::numeric_limits<float>::max();
    Vec3 low{kFar, kFar, kFar}, high{-kFar, -kFar, -kFar};
    for (std::size_t i = 0; i + 2U < mesh.indices.size(); i += 3U) {
        const std::size_t ia = mesh.indices[i], ib = mesh.indices[i + 1U], ic = mesh.indices[i + 2U];
        if (std::max({ia, ib, ic}) >= mesh.vertices.size()) continue;
        const Vec3 a = mesh.vertices[ia], b = mesh.vertices[ib], c = mesh.vertices[ic];
        const Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z}, v{c.x - a.x, c.y - a.y, c.z - a.z};
        const Vec3 n{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
        const float length = std::hypot(n.x, n.y, n.z);
        if (!(length > 0.0F) || !std::isfinite(length)) continue;
        const float up = std::fabs(n.y) / length;
        const bool down = mesh.has_normal0() && mesh.normal0[ia].y + mesh.normal0[ib].y + mesh.normal0[ic].y < 0.0F;
        if (up < 0.35F || down) continue;
        if (around != nullptr && (std::max({a.x, b.x, c.x}) < around->x0 || std::min({a.x, b.x, c.x}) > around->x1 || std::max({a.z, b.z, c.z}) < around->z0 ||
                                  std::min({a.z, b.z, c.z}) > around->z1))
            continue;
        faces.push_back({a, b, c, 0.55F + 0.45F * up});
        for (const auto& p : {a, b, c}) {
            low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
    }
    if (faces.empty()) {
        canvas.text(16, 48, "No floor in this file.", raster::kDim, 2);
        return canvas.take();
    }
    if (around != nullptr) low.x = around->x0, high.x = around->x1, low.z = around->z0, high.z = around->z1;
    const int top = 40;
    const float side = static_cast<float>(kSide - top - 24);
    const float span = std::max({high.x - low.x, high.z - low.z, 1.0F}) * 1.05F, k = side / span;
    const float cx = (low.x + high.x) / 2.0F, cz = (low.z + high.z) / 2.0F;
    const auto px = [&](float x) { return kSide / 2.0F + (x - cx) * k; };
    const auto py = [&](float z) { return static_cast<float>(top) + side / 2.0F + (z - cz) * k; };
    std::vector<float> depth(static_cast<std::size_t>(kSide) * kSide, -kFar);
    const float tall = std::max(high.y - low.y, 1.0F);
    for (const auto& f : faces) {
        const float ax = px(f.a.x), ay = py(f.a.z), bx = px(f.b.x), by = py(f.b.z), qx = px(f.c.x), qy = py(f.c.z);
        const float area = (bx - ax) * (qy - ay) - (by - ay) * (qx - ax);
        if (std::fabs(area) < 1.0e-6F) continue;
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({ax, bx, qx})))), x1 = std::min(kSide - 1, static_cast<int>(std::ceil(std::max({ax, bx, qx}))));
        const int y0 = std::max(top, static_cast<int>(std::floor(std::min({ay, by, qy})))), y1 = std::min(kSide - 1, static_cast<int>(std::ceil(std::max({ay, by, qy}))));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float X = static_cast<float>(x) + 0.5F, Y = static_cast<float>(y) + 0.5F;
                const float wb = ((X - ax) * (qy - ay) - (Y - ay) * (qx - ax)) / area, wc = ((bx - ax) * (Y - ay) - (by - ay) * (X - ax)) / area;
                if (wb < 0.0F || wc < 0.0F || wb + wc > 1.0F) continue;
                const float h = f.a.y + wb * (f.b.y - f.a.y) + wc * (f.c.y - f.a.y);
                auto& held = depth[static_cast<std::size_t>(y) * kSide + static_cast<std::size_t>(x)];
                if (h <= held) continue;
                held = h;
                const float t = (h - low.y) / tall;
                const auto mix = [&](float a, float b) { return static_cast<std::uint8_t>((a + (b - a) * t) * f.shade); };
                canvas.put(x, y, {mix(48.0F, 236.0F), mix(78.0F, 226.0F), mix(112.0F, 190.0F)});
            }
    }
    float step = 100.0F;
    for (int i = 0; span / step > 12.0F && i < 30; ++i) step *= i % 2 == 0 ? 5.0F : 2.0F;
    char text[64];
    for (float x = std::ceil((cx - span / 2.0F) / step) * step; x <= cx + span / 2.0F; x += step) {
        canvas.line(static_cast<int>(px(x)), top, static_cast<int>(px(x)), top + static_cast<int>(side), raster::kGrid);
        std::snprintf(text, sizeof text, "%.0f", static_cast<double>(x));
        canvas.text(static_cast<int>(px(x)) + 3, top + 3, text, raster::kDim, 1);
    }
    for (float z = std::ceil((cz - span / 2.0F) / step) * step; z <= cz + span / 2.0F; z += step) {
        canvas.line(static_cast<int>(kSide / 2.0F - side / 2.0F), static_cast<int>(py(z)), static_cast<int>(kSide / 2.0F + side / 2.0F), static_cast<int>(py(z)), raster::kGrid);
        std::snprintf(text, sizeof text, "%.0f", static_cast<double>(z));
        canvas.text(4, static_cast<int>(py(z)) + 3, text, raster::kDim, 1);
    }
    std::snprintf(text, sizeof text, "X right, Z down. Height %.0f (dark) to %.0f (light)", static_cast<double>(low.y), static_cast<double>(high.y));
    canvas.text(16, kSide - 20, text, raster::kLabel, 2);
    return canvas.take();
}

Mesh surface(const environment_collision::Source& source) {
    Mesh mesh;
    for (const auto& t : source.triangles)
        for (const auto& p : {t.point_a, t.point_b, t.point_c}) {
            mesh.indices.push_back(static_cast<std::uint32_t>(mesh.vertices.size()));
            mesh.vertices.push_back(p);
            mesh.normal0.push_back(t.normal);
        }
    return mesh;
}

ImagePreview plan(const Session& session) {
    if (session.plan_scene()) {
        std::vector<stage_markers::Marker> marks;
        if (session.places->config != nullptr) marks = session.places->config->markers;
        if (session.lights->file != nullptr)
            for (auto& lamp : lamps(*session.lights->file)) marks.push_back(std::move(lamp));
        return stage_markers::render_plan(marks, session.places->config != nullptr ? "Places from above" : "Lights from above");
    }
    if (session.stage != nullptr) {
        // Where the game has collision is where it is played.
        constexpr float kFar = std::numeric_limits<float>::max();
        Area played{kFar, -kFar, kFar, -kFar};
        for (const auto& source : session.stage->collision_sources) {
            played = {std::min(played.x0, source.bounds_min.x), std::max(played.x1, source.bounds_max.x), std::min(played.z0, source.bounds_min.z),
                      std::max(played.z1, source.bounds_max.z)};
        }
        const bool known = played.x0 < played.x1 && played.z0 < played.z1;
        const float margin = known ? 0.1F * std::max(played.x1 - played.x0, played.z1 - played.z0) : 0.0F;
        played = {played.x0 - margin, played.x1 + margin, played.z0 - margin, played.z1 + margin};
        return floors(session.stage->mesh, "Stage from above: its surfaces that face up", known ? &played : nullptr);
    }
    if (session.hits != nullptr) return floors(surface(*session.hits), "Collision from above: floors");
    return {};
}

}  // namespace

bool on(const Session* session) noexcept { return session != nullptr && session->flat; }

bool available(const Session* session) noexcept {
    if (session == nullptr) return false;
    if (session->flat) return true;
    return session->renderable && !demo::is_demo(session) && (session->plan_scene() || session->stage != nullptr || session->hits != nullptr);
}

std::string toggle(Session* session) {
    if (!available(session)) return "This file has one view";
    if (session->flat) {
        session->flat = false;
        session->image_preview = {};
        session->renderable = true;
        return "In space";
    }
    auto picture = plan(*session);
    if (!picture.available()) return "This file has one view";
    session->image_preview = std::move(picture);
    session->renderable = false;
    session->flat = true;
    return "Flat: from above, X to the right, Z down";
}

}  // namespace dmcresource::flat_view
