#include "dmcresource/view_renderer.h"
#include "dmcresource/frame_profile.h"
#include "dmcresource/game_material.h"
#include "dmcresource/matrix_ops.h"
#include "dmcresource/view_gpu.h"
#include "dmcresource/work_pool.h"
#include "dmcresource/raster_card.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <memory>
#include <type_traits>
#include <mutex>
#include <unordered_map>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <new>
#include <vector>

namespace dmcresource {
namespace {

struct P3 { float x, y, z; };
struct P2 { float x, y, z; };

float edge(const P2& a, const P2& b, float x, float y) {
    return (x - a.x) * (b.y - a.y) - (y - a.y) * (b.x - a.x);
}

// World to camera orientation. DMC3 data are right-handed (the right hand,
// body joint 9 of the sword state-2 record, is on -X of a model facing +Z)
// while this camera looks down +Z with +X to the right, so X is mirrored
// first; without it every model and stage showed as its mirror image.
// A view turns thousands of points by the same two angles.
struct Turn final {
    float cy, sy, cp, sp;
    Turn(float yaw, float pitch) noexcept
        : cy(std::cos(yaw)), sy(std::sin(yaw)), cp(std::cos(pitch)), sp(std::sin(pitch)) {}
};
P3 rotate(const Vec3& world, const Turn& turn) {
    const Vec3 v{-world.x, world.y, world.z};
    const float cy = turn.cy, sy = turn.sy, cp = turn.cp, sp = turn.sp;
    const float x1 = cy * v.x + sy * v.z;
    const float z1 = -sy * v.x + cy * v.z;
    return {x1, cp * v.y - sp * z1, sp * v.y + cp * z1};
}
P3 rotate(const Vec3& world, float yaw, float pitch) { return rotate(world, Turn{yaw, pitch}); }

// Mesh-centered pinhole camera framing, factored out of render_view so
// project_hierarchy_points() can reproduce the exact same screen position for
// a hierarchy joint marker that render_view itself drew -- any drift between
// two independent copies of this math would silently break hover hit-testing
// against what's actually on screen.
struct CameraFrame {
    Vec3 center{};
    float radius{1.0e-4F};
    float camera_distance{};
    float focal_px{};
    float pan_x{};  // camera-plane shift in world units
    float pan_y{};
    // Screen offset of the projection centre from the image centre (pixels):
    // a tile of a picture larger than one render (ViewState::tile).
    float principal_x{};
    float principal_y{};
    // The camera turned about its own axis (ViewState::roll_radians).
    float roll_cos{1.0F};
    float roll_sin{0.0F};
};

// Camera space of a point already turned and panned: the camera's roll
// about its axis (positive: the camera turns clockwise, the picture the
// other way).
[[nodiscard]] inline Vec3 roll_camera(const CameraFrame& frame, float x, float y, float z) noexcept {
    return {x * frame.roll_cos - y * frame.roll_sin, x * frame.roll_sin + y * frame.roll_cos, z};
}

constexpr float kHalfFovRadians = 0.5F;  // ~29 deg half-FOV; moderate, not fisheye.

CameraFrame compute_camera_frame(std::span<const Vec3> vertices, int width, int height) {
    CameraFrame frame;
    if (vertices.empty()) return frame;

    for (const auto& v : vertices) {
        frame.center.x += v.x;
        frame.center.y += v.y;
        frame.center.z += v.z;
    }
    const float inv_n = 1.0F / static_cast<float>(vertices.size());
    frame.center.x *= inv_n;
    frame.center.y *= inv_n;
    frame.center.z *= inv_n;

    for (const auto& v : vertices) {
        const float dx = v.x - frame.center.x;
        const float dy = v.y - frame.center.y;
        const float dz = v.z - frame.center.z;
        frame.radius = std::max(frame.radius, std::sqrt(dx * dx + dy * dy + dz * dz));
    }

    // Pinhole perspective camera, framed so the model's bounding sphere fills
    // most of the shorter image axis at zoom == 1 (see render_view for the
    // perspective-divide rationale).
    frame.camera_distance = 1.3F * frame.radius / std::sin(kHalfFovRadians);
    frame.focal_px = 0.5F *
        static_cast<float>(std::min(width, height)) / std::tan(kHalfFovRadians);
    return frame;
}

P2 project_in_frame(const CameraFrame& frame, const Vec3& world, const Turn& turn,
                    float zoom, int width, int height) {
    const Vec3 local{
        world.x - frame.center.x, world.y - frame.center.y, world.z - frame.center.z};
    const auto r = rotate(local, turn);
    const float z_cam = r.z + frame.camera_distance;
    const float inv_z = 1.0F / std::max(z_cam, 1.0e-3F);
    const Vec3 c = roll_camera(frame, r.x - frame.pan_x, r.y - frame.pan_y, r.z);
    return {static_cast<float>(width) * 0.5F + frame.principal_x + zoom * frame.focal_px * c.x * inv_z,
           static_cast<float>(height) * 0.5F + frame.principal_y - zoom * frame.focal_px * c.y * inv_z,
           r.z};
}
P2 project_in_frame(const CameraFrame& frame, const Vec3& world, float yaw, float pitch,
                    float zoom, int width, int height) {
    return project_in_frame(frame, world, Turn{yaw, pitch}, zoom, width, height);
}
// Fewer points than this are not worth another thread.
constexpr std::size_t kLeastVertices = 2048U;

// The camera of a view: framed on the rest pose (or the mesh), then moved by
// the follow shift and the gesture pan. A fly camera keeps the framing's
// distance and focal length but stands at its own eye: the orbit centre is
// put that distance in front of it.
CameraFrame view_frame(const Mesh& mesh, const ViewState& view, int width, int height) {
    auto frame = compute_camera_frame(
        view.framing_vertices.empty() ? std::span<const Vec3>{mesh.vertices} : view.framing_vertices,
        width, height);
    if (view.roll_radians != 0.0F && std::isfinite(view.roll_radians)) {
        frame.roll_cos = std::cos(view.roll_radians);
        frame.roll_sin = std::sin(view.roll_radians);
    }
    if (view.tile.on) {
        // One tile of a larger picture: that picture's focal length, its
        // centre where it falls in this tile.
        frame.focal_px = 0.5F * view.tile.focal_side / std::tan(kHalfFovRadians);
        frame.principal_x = view.tile.principal_x;
        frame.principal_y = view.tile.principal_y;
    }
    if (view.fly && std::isfinite(view.fly_eye.x) && std::isfinite(view.fly_eye.y) &&
        std::isfinite(view.fly_eye.z)) {
        const auto basis = camera_basis(view.yaw_radians, view.pitch_radians);
        const float cd = frame.camera_distance;
        // Pan and dolly move the eye as the orbit's would move it about
        // content at the focus distance: across the picture in framing radii
        // scaled to that distance (what is under the fingers follows them),
        // along the view axis by the dolly's share of it.
        const float focus = std::isfinite(view.fly_focus) && view.fly_focus > 0.0F ? view.fly_focus : cd;
        const float ahead = std::isfinite(view.dolly) ? view.dolly * focus : 0.0F;
        const float across = std::isfinite(view.pan_x) ? view.pan_x * frame.radius * focus / cd : 0.0F;
        const float rise = std::isfinite(view.pan_y) ? view.pan_y * frame.radius * focus / cd : 0.0F;
        const Vec3 eye{view.fly_eye.x + basis.forward.x * ahead + basis.right.x * across + basis.up.x * rise,
                       view.fly_eye.y + basis.forward.y * ahead + basis.right.y * across + basis.up.y * rise,
                       view.fly_eye.z + basis.forward.z * ahead + basis.right.z * across + basis.up.z * rise};
        frame.center = {eye.x + basis.forward.x * cd, eye.y + basis.forward.y * cd, eye.z + basis.forward.z * cd};
        return frame;
    }
    if (view.has_orbit_pivot && std::isfinite(view.orbit_pivot.x) && std::isfinite(view.orbit_pivot.y) &&
        std::isfinite(view.orbit_pivot.z)) {
        frame.center = view.orbit_pivot;
    } else {
        frame.center.x += view.frame_shift.x;
        frame.center.y += view.frame_shift.y;
        frame.center.z += view.frame_shift.z;
    }
    frame.pan_x = view.pan_x * frame.radius;
    frame.pan_y = view.pan_y * frame.radius;
    // Dolly: a camera move along the view axis.
    if (std::isfinite(view.dolly)) frame.camera_distance *= 1.0F - view.dolly;
    return frame;
}

// The near plane in camera space, shared by the room, model, GPU and pick
// passes. An orbit view keeps it at 5% of the framing radius. A camera
// inside the scene (fly, a cutscene shot) stands among the models of a
// framing that spans the whole set: 5% of m01_s00's radius is 56 units, a
// third of Dante, so its plane sits at 0.2% (2 units). Kept in front of the
// framing centre when the camera dollies in.
float near_plane(const ViewState& view, const CameraFrame& frame) noexcept {
    const float base = view.fly ? std::max(0.5F, frame.radius * 0.002F) : std::max(1.0F, frame.radius * 0.05F);
    return std::max(1.0e-4F, std::min(base, 0.5F * frame.camera_distance));
}

// Room vertex / normal placement: turned by room_yaw about room_pivot, then
// moved by room_offset.
Vec3 room_place(const ViewState& view, const Vec3& v) {
    const float c = std::cos(view.room_yaw), s = std::sin(view.room_yaw);
    const float x = v.x - view.room_pivot.x, z = v.z - view.room_pivot.z;
    return {c * x + s * z + view.room_pivot.x + view.room_offset.x, v.y + view.room_offset.y,
            -s * x + c * z + view.room_pivot.z + view.room_offset.z};
}

Vec3 room_turn(const ViewState& view, const Vec3& n) {
    const float c = std::cos(view.room_yaw), s = std::sin(view.room_yaw);
    return {c * n.x + s * n.z, n.y, -s * n.x + c * n.z};
}

void put_pixel(RgbaImage& image, int x, int y, std::uint8_t shade) {
    if (x < 0 || y < 0 || x >= image.width || y >= image.height) return;
    const auto o = static_cast<std::size_t>(y * image.width + x) * 4U;
    image.pixels[o + 0U] = shade;
    image.pixels[o + 1U] = shade;
    image.pixels[o + 2U] = static_cast<std::uint8_t>(std::min(255, shade + 10));
    image.pixels[o + 3U] = 255U;
}

void put_rgba(RgbaImage& image, int x, int y,
              std::uint8_t r, std::uint8_t g,
              std::uint8_t b, std::uint8_t a) {
    if (x < 0 || y < 0 || x >= image.width || y >= image.height || a == 0U) return;
    const auto o = static_cast<std::size_t>(y * image.width + x) * 4U;
    if (a == 255U) {
        image.pixels[o + 0U] = r;
        image.pixels[o + 1U] = g;
        image.pixels[o + 2U] = b;
        image.pixels[o + 3U] = 255U;
        return;
    }
    const std::uint32_t alpha = a;
    const std::uint32_t inverse = 255U - alpha;
    image.pixels[o + 0U] = static_cast<std::uint8_t>(
        (static_cast<std::uint32_t>(r) * alpha +
         static_cast<std::uint32_t>(image.pixels[o + 0U]) * inverse) / 255U);
    image.pixels[o + 1U] = static_cast<std::uint8_t>(
        (static_cast<std::uint32_t>(g) * alpha +
         static_cast<std::uint32_t>(image.pixels[o + 1U]) * inverse) / 255U);
    image.pixels[o + 2U] = static_cast<std::uint8_t>(
        (static_cast<std::uint32_t>(b) * alpha +
         static_cast<std::uint32_t>(image.pixels[o + 2U]) * inverse) / 255U);
    image.pixels[o + 3U] = 255U;
}

// GS ALPHA modes from the object flags (table 0x1405D0550): 2 adds the
// source weighted by its alpha, 3 subtracts it; others blend normally.
void blend_rgba(RgbaImage& image, int x, int y, std::uint8_t r, std::uint8_t g,
                std::uint8_t b, std::uint8_t a, std::uint8_t mode) {
    if (mode != 2U && mode != 3U) {
        put_rgba(image, x, y, r, g, b, a);
        return;
    }
    if (x < 0 || y < 0 || x >= image.width || y >= image.height || a == 0U) return;
    const auto o = static_cast<std::size_t>(y * image.width + x) * 4U;
    const std::uint8_t src[3] = {r, g, b};
    for (std::size_t k = 0U; k < 3U; ++k) {
        const int weighted = static_cast<int>(src[k]) * static_cast<int>(a) / 255;
        const int value = mode == 2U ? image.pixels[o + k] + weighted
                                     : image.pixels[o + k] - weighted;
        image.pixels[o + k] = static_cast<std::uint8_t>(std::clamp(value, 0, 255));
    }
}

void line(RgbaImage& image, P2 a, P2 b, std::uint8_t shade = 235) {
    int x0 = static_cast<int>(std::lround(a.x));
    int y0 = static_cast<int>(std::lround(a.y));
    const int x1 = static_cast<int>(std::lround(b.x));
    const int y1 = static_cast<int>(std::lround(b.y));
    const int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    const int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        put_pixel(image, x0, y0, shade);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void line_rgba(RgbaImage& image, P2 a, P2 b, std::uint8_t r, std::uint8_t g, std::uint8_t bl) {
    const float limit = 4.0F * static_cast<float>(std::max(image.width, image.height));
    if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y) ||
        std::fabs(a.x) > limit || std::fabs(a.y) > limit || std::fabs(b.x) > limit || std::fabs(b.y) > limit) {
        return;
    }
    int x0 = static_cast<int>(std::lround(a.x));
    int y0 = static_cast<int>(std::lround(a.y));
    const int x1 = static_cast<int>(std::lround(b.x));
    const int y1 = static_cast<int>(std::lround(b.y));
    const int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    const int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        put_rgba(image, x0, y0, r, g, bl, 255U);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

// Translucent line pixel that never gets stronger than one layer of the line:
// crossing lines keep the same tone instead of piling up to solid colour.
void put_rgba_capped(RgbaImage& image, int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b,
                     std::uint8_t a, const std::uint8_t* background) {
    if (x < 0 || y < 0 || x >= image.width || y >= image.height || a == 0U) return;
    const auto o = static_cast<std::size_t>(y * image.width + x) * 4U;
    const std::uint8_t color[3] = {r, g, b};
    for (std::size_t k = 0U; k < 3U; ++k) {
        const int target = background[k] + (static_cast<int>(color[k]) - background[k]) * a / 255;
        const int old = image.pixels[o + k];
        // Toward the line colour only: a brighter line lightens, a darker darkens.
        const bool lighter = color[k] >= background[k];
        image.pixels[o + k] = static_cast<std::uint8_t>(lighter ? std::max(old, target) : std::min(old, target));
    }
    image.pixels[o + 3U] = 255U;
}

// Fills a convex quad by scanlines: every covered pixel is written once, so a
// translucent thick line does not darken where its parts overlap.
void fill_convex_quad(RgbaImage& image, const P2 (&v)[4], std::uint8_t r, std::uint8_t g, std::uint8_t bl,
                      std::uint8_t alpha, const std::uint8_t* cap_background = nullptr) {
    float y_min = v[0].y, y_max = v[0].y;
    for (const auto& p : v) {
        y_min = std::min(y_min, p.y);
        y_max = std::max(y_max, p.y);
    }
    const int y0 = std::max(0, static_cast<int>(std::ceil(y_min - 0.5F)));
    const int y1 = std::min(image.height - 1, static_cast<int>(std::floor(y_max - 0.5F)));
    for (int y = y0; y <= y1; ++y) {
        const float yc = static_cast<float>(y) + 0.5F;
        float x_left = std::numeric_limits<float>::infinity();
        float x_right = -std::numeric_limits<float>::infinity();
        for (int i = 0; i < 4; ++i) {
            const P2& p = v[i];
            const P2& q = v[(i + 1) % 4];
            if ((p.y <= yc && q.y > yc) || (q.y <= yc && p.y > yc)) {
                const float x = p.x + (yc - p.y) / (q.y - p.y) * (q.x - p.x);
                x_left = std::min(x_left, x);
                x_right = std::max(x_right, x);
            }
        }
        if (!(x_left <= x_right)) continue;
        const int x0 = std::max(0, static_cast<int>(std::ceil(x_left - 0.5F)));
        const int x1 = std::min(image.width - 1, static_cast<int>(std::floor(x_right - 0.5F)));
        for (int x = x0; x <= x1; ++x) {
            if (cap_background != nullptr) put_rgba_capped(image, x, y, r, g, bl, alpha, cap_background);
            else put_rgba(image, x, y, r, g, bl, alpha);
        }
    }
}

// Screen-clipped line (Liang-Barsky) of `width` image pixels with optional
// alpha: a segment may have one end far outside the image after the
// near-plane clip. Width 1 is a Bresenham line; wider ones are a rectangle.
// The part of segment a-b inside a width x height image (a margin for a
// wide line); false when none is.
bool clip_segment(int image_width, int image_height, P2 a, P2 b, int width, P2* out0, P2* out1) {
    if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y)) return false;
    const float half = 0.5F * static_cast<float>(std::max(1, width));
    const float margin = width > 1 ? half + 1.0F : 0.0F;
    const float dx = b.x - a.x, dy = b.y - a.y;
    float t0 = 0.0F, t1 = 1.0F;
    const auto clip = [&](float p, float q) {
        if (p == 0.0F) return q >= 0.0F;
        const float t = q / p;
        if (p < 0.0F) {
            if (t > t1) return false;
            t0 = std::max(t0, t);
        } else {
            if (t < t0) return false;
            t1 = std::min(t1, t);
        }
        return true;
    };
    const float max_x = static_cast<float>(image_width - 1) + margin;
    const float max_y = static_cast<float>(image_height - 1) + margin;
    if (!clip(-dx, a.x + margin) || !clip(dx, max_x - a.x) || !clip(-dy, a.y + margin) || !clip(dy, max_y - a.y)) {
        return false;
    }
    *out0 = P2{a.x + dx * t0, a.y + dy * t0, 0.0F};
    *out1 = P2{a.x + dx * t1, a.y + dy * t1, 0.0F};
    return true;
}

void line_clip(RgbaImage& image, P2 a, P2 b, std::uint8_t r, std::uint8_t g, std::uint8_t bl,
               std::uint8_t alpha = 255U, int width = 1, const std::uint8_t* cap_background = nullptr) {
    if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y)) return;
    const float half = 0.5F * static_cast<float>(std::max(1, width));
    const float margin = width > 1 ? half + 1.0F : 0.0F;
    const float dx = b.x - a.x, dy = b.y - a.y;
    float t0 = 0.0F, t1 = 1.0F;
    const auto clip = [&](float p, float q) {
        if (p == 0.0F) return q >= 0.0F;
        const float t = q / p;
        if (p < 0.0F) {
            if (t > t1) return false;
            t0 = std::max(t0, t);
        } else {
            if (t < t0) return false;
            t1 = std::min(t1, t);
        }
        return true;
    };
    const float max_x = static_cast<float>(image.width - 1) + margin;
    const float max_y = static_cast<float>(image.height - 1) + margin;
    if (!clip(-dx, a.x + margin) || !clip(dx, max_x - a.x) || !clip(-dy, a.y + margin) || !clip(dy, max_y - a.y)) return;
    const P2 p0{a.x + dx * t0, a.y + dy * t0, 0.0F};
    const P2 p1{a.x + dx * t1, a.y + dy * t1, 0.0F};
    if (width > 1) {
        const float len = std::hypot(p1.x - p0.x, p1.y - p0.y);
        float ux = 1.0F, uy = 0.0F;
        if (len > 1.0e-4F) {
            ux = (p1.x - p0.x) / len;
            uy = (p1.y - p0.y) / len;
        }
        // Square caps, so joints between edges stay closed.
        const P2 s{p0.x - ux * half, p0.y - uy * half, 0.0F};
        const P2 e{p1.x + ux * half, p1.y + uy * half, 0.0F};
        const float nx = -uy * half, ny = ux * half;
        const P2 quad[4] = {{s.x + nx, s.y + ny, 0.0F}, {e.x + nx, e.y + ny, 0.0F},
                            {e.x - nx, e.y - ny, 0.0F}, {s.x - nx, s.y - ny, 0.0F}};
        fill_convex_quad(image, quad, r, g, bl, alpha, cap_background);
        return;
    }
    int x0 = static_cast<int>(std::lround(p0.x));
    int y0 = static_cast<int>(std::lround(p0.y));
    const int x1 = static_cast<int>(std::lround(p1.x));
    const int y1 = static_cast<int>(std::lround(p1.y));
    const int ex = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    const int ey = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = ex + ey;
    for (;;) {
        if (cap_background != nullptr) put_rgba_capped(image, x0, y0, r, g, bl, alpha, cap_background);
        else put_rgba(image, x0, y0, r, g, bl, alpha);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= ey) { err += ey; x0 += sx; }
        if (e2 <= ex) { err += ex; y0 += sy; }
    }
}

void marker(RgbaImage& image, P2 point, std::uint8_t shade, int width = 1) {
    const int x = static_cast<int>(std::lround(point.x));
    const int y = static_cast<int>(std::lround(point.y));
    // A cross of arms 2 + width pixels, `width` thick.
    const int reach = 1 + std::max(1, width);
    const int low = -(std::max(1, width) - 1) / 2;
    const int high = low + std::max(1, width) - 1;
    for (int d = -reach; d <= reach; ++d) {
        for (int k = low; k <= high; ++k) {
            put_pixel(image, x + d, y + k, shade);
            put_pixel(image, x + k, y + d, shade);
        }
    }
}

[[nodiscard]] float repeat_unit(float value) noexcept {
    if (!std::isfinite(value)) return 0.0F;
    const float repeated = value - std::floor(value);
    return repeated < 0.0F ? repeated + 1.0F : repeated;
}

[[nodiscard]] bool sample_texture(const ImagePreview& texture,
                                  float u, float v,
                                  std::uint8_t* r,
                                  std::uint8_t* g,
                                  std::uint8_t* b,
                                  std::uint8_t* a) noexcept {
    if (!texture.available() || r == nullptr || g == nullptr ||
        b == nullptr || a == nullptr) return false;

    const float uu = repeat_unit(u);
    const float vv = repeat_unit(v);
    const auto x = std::min<std::uint32_t>(
        texture.width - 1U,
        static_cast<std::uint32_t>(uu * static_cast<float>(texture.width)));
    const auto y = std::min<std::uint32_t>(
        texture.height - 1U,
        static_cast<std::uint32_t>(vv * static_cast<float>(texture.height)));
    const auto offset =
        (static_cast<std::size_t>(y) * texture.width + x) * 4U;
    if (offset > texture.rgba8.size() || texture.rgba8.size() - offset < 4U) {
        return false;
    }
    *r = texture.rgba8[offset + 0U];
    *g = texture.rgba8[offset + 1U];
    *b = texture.rgba8[offset + 2U];
    *a = texture.rgba8[offset + 3U];
    return true;
}

// UV space is the texture's rectangle: u across its width, v down its height
// (sample_texture reads row v * height from the top), so a layout is drawn in
// texels of the texture it was painted for. `texture_width/height` 0 means the
// texture is unknown and the rectangle is drawn square.
// View framing fits the layout's extent with a margin; export framing maps the
// 0..1 rectangle onto the whole image, so the PNG lies over the texture.
void draw_uv_layout(std::span<const Vec2> coordinates,
                    std::span<const std::uint32_t> indices,
                    const ViewState& view, RgbaImage* image,
                    std::uint32_t texture_width = 0U,
                    std::uint32_t texture_height = 0U,
                    bool export_frame = false) {
    if (image == nullptr || coordinates.empty() || indices.size() < 3U) return;

    const bool known = texture_width != 0U && texture_height != 0U;
    const float aspect_u = known ? static_cast<float>(texture_width) : 1.0F;
    const float aspect_v = known ? static_cast<float>(texture_height) : 1.0F;

    float min_u = 0.0F;
    float min_v = 0.0F;
    float max_u = 1.0F;
    float max_v = 1.0F;
    for (const auto index : indices) {
        if (index >= coordinates.size()) return;
        const auto& uv = coordinates[index];
        if (!std::isfinite(uv.u) || !std::isfinite(uv.v)) return;
        min_u = std::min(min_u, uv.u);
        min_v = std::min(min_v, uv.v);
        max_u = std::max(max_u, uv.u);
        max_v = std::max(max_v, uv.v);
    }

    // x = origin_x + u * scale_x, y = origin_y + v * scale_y.
    float origin_x = 0.0F;
    float origin_y = 0.0F;
    float scale_x = static_cast<float>(image->width);
    float scale_y = static_cast<float>(image->height);
    if (!export_frame) {
        // Extent in texel units, so one uniform scale keeps the proportions.
        const float span_x = std::max(1.0e-5F, (max_u - min_u) * aspect_u);
        const float span_y = std::max(1.0e-5F, (max_v - min_v) * aspect_v);
        const float padding = 0.08F * static_cast<float>(
            std::min(image->width, image->height));
        const float usable_w = std::max(
            1.0F, static_cast<float>(image->width) - 2.0F * padding);
        const float usable_h = std::max(
            1.0F, static_cast<float>(image->height) - 2.0F * padding);
        const float zoom = std::clamp(view.zoom, 0.15F, 8.0F);
        const float scale = std::min(usable_w / span_x, usable_h / span_y) * zoom;
        scale_x = aspect_u * scale;
        scale_y = aspect_v * scale;
        origin_x = static_cast<float>(image->width) * 0.5F - (min_u + max_u) * 0.5F * scale_x;
        origin_y = static_cast<float>(image->height) * 0.5F - (min_v + max_v) * 0.5F * scale_y;
        // Moved like a model under two fingers (view_gesture::pan).
        const float pixels = zoom * static_cast<float>(std::min(image->width, image->height)) / 2.96F;
        if (std::isfinite(view.pan_x) && std::isfinite(view.pan_y)) {
            origin_x -= std::clamp(view.pan_x * pixels, -1.0e5F, 1.0e5F);
            origin_y += std::clamp(view.pan_y * pixels, -1.0e5F, 1.0e5F);
        }
    }
    const auto map_uv = [&](float u, float v) -> P2 {
        return {origin_x + u * scale_x, origin_y + v * scale_y, 0.0F};
    };

    // The texture's rectangle; in an export it is the image border.
    const P2 uv00 = export_frame ? P2{0.0F, 0.0F, 0.0F} : map_uv(0.0F, 0.0F);
    const P2 uv11 = export_frame
        ? P2{static_cast<float>(image->width - 1), static_cast<float>(image->height - 1), 0.0F}
        : map_uv(1.0F, 1.0F);
    const P2 uv10{uv11.x, uv00.y, 0.0F};
    const P2 uv01{uv00.x, uv11.y, 0.0F};
    line(*image, uv00, uv10, 80);
    line(*image, uv10, uv11, 80);
    line(*image, uv11, uv01, 80);
    line(*image, uv01, uv00, 80);

    for (std::size_t t = 0U; t + 2U < indices.size(); t += 3U) {
        const auto a = coordinates[indices[t]];
        const auto b = coordinates[indices[t + 1U]];
        const auto c = coordinates[indices[t + 2U]];
        const auto pa = map_uv(a.u, a.v);
        const auto pb = map_uv(b.u, b.v);
        const auto pc = map_uv(c.u, c.v);
        line(*image, pa, pb);
        line(*image, pb, pc);
        line(*image, pc, pa);
    }
}

RgbaImage make_canvas(int width, int height, std::uint8_t background = 0U) {
    // Dark (default), grey, light, black.
    static constexpr std::uint8_t kBackgrounds[4][3] = {{18U, 18U, 22U}, {72U, 74U, 80U}, {196U, 198U, 204U}, {0U, 0U, 0U}};
    const auto& bg = kBackgrounds[background & 3U];
    RgbaImage image;
    image.width = std::clamp(width, 1, 8192);
    image.height = std::clamp(height, 1, 8192);
    image.pixels.assign(
        static_cast<std::size_t>(image.width * image.height * 4), 0U);
    for (std::size_t i = 0U; i < image.pixels.size(); i += 4U) {
        image.pixels[i + 0U] = bg[0];
        image.pixels[i + 1U] = bg[1];
        image.pixels[i + 2U] = bg[2];
        image.pixels[i + 3U] = 255U;
    }
    return image;
}

// Smooth per-vertex light for the current (posed) positions. Face normals are
// accumulated per vertex (area weighted, oriented by the source normals when
// the mesh has them) and shared between coincident vertices whose source
// normals agree, so strip seams are smooth and authored hard edges stay hard.
// Unit normals in model coordinates; zero where a vertex has none.
[[nodiscard]] std::vector<Vec3> make_vertex_normals(const Mesh& mesh, float radius) {
    const std::size_t n = mesh.vertices.size();
    std::vector<Vec3> acc(n);
    const bool source = mesh.has_normal0();
    for (std::size_t t = 0U; t + 2U < mesh.indices.size(); t += 3U) {
        const auto ia = mesh.indices[t], ib = mesh.indices[t + 1U], ic = mesh.indices[t + 2U];
        if (ia >= n || ib >= n || ic >= n) continue;
        const auto& a = mesh.vertices[ia];
        const auto& b = mesh.vertices[ib];
        const auto& c = mesh.vertices[ic];
        const Vec3 e1{b.x - a.x, b.y - a.y, b.z - a.z};
        const Vec3 e2{c.x - a.x, c.y - a.y, c.z - a.z};
        Vec3 f{e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x};
        if (source) {
            const auto& na = mesh.normal0[ia];
            const auto& nb = mesh.normal0[ib];
            const auto& nc = mesh.normal0[ic];
            const float d = f.x * (na.x + nb.x + nc.x) + f.y * (na.y + nb.y + nc.y) + f.z * (na.z + nb.z + nc.z);
            if (d < 0.0F) f = {-f.x, -f.y, -f.z};
        }
        for (const auto v : {ia, ib, ic}) {
            acc[v].x += f.x;
            acc[v].y += f.y;
            acc[v].z += f.z;
        }
    }
    std::vector<std::uint32_t> group(n);
    for (std::size_t v = 0U; v < n; ++v) group[v] = static_cast<std::uint32_t>(v);
    if (source && radius > 0.0F) {
        const float pq = 1.0e4F / radius;
        // The first vertex of every key: an open table at most half full, kept
        // by the thread that draws.
        struct Place final { std::uint64_t key; std::uint32_t vertex; };
        constexpr std::uint32_t kFree = 0xFFFFFFFFU;
        static thread_local std::vector<Place> places;
        const std::size_t size = std::bit_ceil(std::max<std::size_t>(n * 2U, 16U));
        places.assign(size, {0U, kFree});
        const int shift = 64 - std::countr_zero(size);
        // std::lround's rounding: halves go away from zero.
        const auto q = [](float x, float scale) {
            const float value = x * scale;
            if (!(std::fabs(value) < 9.0e15F)) return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(value)) & 0xFFFFF);
            auto whole = static_cast<std::int64_t>(value);
            const float rest = value - static_cast<float>(whole);
            whole += rest >= 0.5F ? 1 : rest <= -0.5F ? -1 : 0;
            return static_cast<std::uint64_t>(whole & 0xFFFFF);
        };
        for (std::size_t v = 0U; v < n; ++v) {
            const auto& nm = mesh.normal0[v];
            if (nm.x == 0.0F && nm.y == 0.0F && nm.z == 0.0F) continue;
            const auto& p = mesh.vertices[v];
            std::uint64_t key = q(p.x, pq) | (q(p.y, pq) << 20U) | (q(p.z, pq) << 40U);
            key ^= (q(nm.x, 16.0F) * 0x9E3779B97F4A7C15ULL) ^ (q(nm.y, 16.0F) * 0xC2B2AE3D27D4EB4FULL) ^
                   (q(nm.z, 16.0F) * 0x165667B19E3779F9ULL);
            auto at = static_cast<std::size_t>(((key ^ (key >> 32U)) * 0x9E3779B97F4A7C15ULL) >> shift);
            while (places[at].vertex != kFree && places[at].key != key) at = (at + 1U) & (size - 1U);
            if (places[at].vertex == kFree) {
                places[at] = {key, static_cast<std::uint32_t>(v)};
            } else {
                const auto g = places[at].vertex;
                group[v] = g;
                acc[g].x += acc[v].x;
                acc[g].y += acc[v].y;
                acc[g].z += acc[v].z;
            }
        }
    }
    std::vector<Vec3> out(n);
    for (std::size_t v = 0U; v < n; ++v) {
        const auto& a = acc[group[v]];
        const float len = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
        if (len > 1.0e-20F) out[v] = {a.x / len, a.y / len, a.z / len};
    }
    return out;
}

template <class T>
[[nodiscard]] bool same_bytes(const std::vector<T>& a, const std::vector<T>& b) noexcept {
    static_assert(std::is_trivially_copyable_v<T>);
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}

// The normals of the pose drawn last are kept: while only the camera moves
// they are the same ones. What they are made of is compared, not a pointer
// or a counter, so a change of any kind makes them anew.
[[nodiscard]] std::shared_ptr<const std::vector<Vec3>> vertex_normals(const Mesh& mesh, float radius) {
    struct Kept final {
        std::vector<Vec3> vertices, sources;
        std::vector<std::uint32_t> indices;
        float radius{};
        std::shared_ptr<const std::vector<Vec3>> normals;
    };
    static std::mutex lock;
    static Kept kept;
    {
        const std::lock_guard guard{lock};
        if (kept.normals != nullptr && kept.radius == radius && same_bytes(kept.vertices, mesh.vertices) &&
            same_bytes(kept.sources, mesh.normal0) && same_bytes(kept.indices, mesh.indices)) {
            return kept.normals;
        }
    }
    auto made = std::make_shared<const std::vector<Vec3>>(make_vertex_normals(mesh, radius));
    const std::lock_guard guard{lock};
    kept.vertices = mesh.vertices;
    if (!same_bytes(kept.sources, mesh.normal0)) kept.sources = mesh.normal0;
    if (!same_bytes(kept.indices, mesh.indices)) kept.indices = mesh.indices;
    kept.radius = radius;
    kept.normals = made;
    return made;
}

// The camera light: up-left, in camera coordinates.
constexpr float kLightX = -0.30F, kLightY = 0.45F, kLightZ = -0.84F;
// The light of a vertex without a normal.
constexpr float kNormalLessLight = 0.9F;

// rotate()'s inverse (it is orthogonal): camera to model coordinates.
[[nodiscard]] Vec3 unrotate(const P3& camera, float yaw, float pitch) noexcept {
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float y = cp * camera.y + sp * camera.z;
    const float z1 = -sp * camera.y + cp * camera.z;
    const float x = cy * camera.x - sy * z1;
    const float z = sy * camera.x + cy * z1;
    return {-x, y, z};
}

// The camera light's direction in model coordinates.
[[nodiscard]] Vec3 model_light_direction(float yaw, float pitch) noexcept {
    return unrotate({kLightX, kLightY, kLightZ}, yaw, pitch);
}

// Light: two-sided, from the camera, up-left.
[[nodiscard]] std::vector<float> vertex_light(const std::vector<Vec3>& normals, float yaw, float pitch) {
    std::vector<float> out(normals.size(), kNormalLessLight);
    const Turn turn{yaw, pitch};
    work::ranges(normals.size(), kLeastVertices, [&](std::size_t begin, std::size_t end) {
        for (std::size_t v = begin; v < end; ++v) {
            const auto& a = normals[v];
            if (a.x == 0.0F && a.y == 0.0F && a.z == 0.0F) continue;
            const auto r = rotate(a, turn);
            out[v] = std::fabs(r.x * kLightX + r.y * kLightY + r.z * kLightZ);
        }
    });
    return out;
}

[[nodiscard]] std::vector<float> vertex_light(const Mesh& mesh, float yaw, float pitch, float radius) {
    return vertex_light(*vertex_normals(mesh, radius), yaw, pitch);
}

}  // namespace

// Rows of rotate(): r0 = camera x (screen right), r1 = camera y (screen up),
// r2 = camera z (into the screen), in world coordinates.
CameraBasis camera_basis(float yaw, float pitch) noexcept {
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    return {{cp * sy, sp, cp * cy}, {-cy, 0.0F, sy}, {-sp * sy, cp, -sp * cy}};
}

Vec3 fly_move(const Vec3& eye, float yaw, float pitch, float forward, float strafe, float rise) noexcept {
    const auto b = camera_basis(yaw, pitch);
    return {eye.x + b.forward.x * forward + b.right.x * strafe,
            eye.y + b.forward.y * forward + b.right.y * strafe + rise,
            eye.z + b.forward.z * forward + b.right.z * strafe};
}

namespace {
constexpr std::array<std::uint16_t, 4> kKnownCategories{0x1000U, 0x1800U, 0x1806U, 0x186EU};
}  // namespace

std::uint8_t collision_color_class(std::uint32_t flags) noexcept {
    const auto category = static_cast<std::uint16_t>(flags >> 16U);
    if (category == 0U) return static_cast<std::uint8_t>(std::min<std::uint32_t>(flags & 0xFFU, 15U));
    for (std::size_t i = 0; i < kKnownCategories.size(); ++i) {
        if (kKnownCategories[i] == category) return static_cast<std::uint8_t>(16U + i);
    }
    // Any other category: a fixed hash, the same in every file.
    return static_cast<std::uint8_t>(20U + (category * 2654435761U >> 29U) % 8U);
}

std::array<std::uint8_t, 3> collision_class_color(std::uint8_t color_class) noexcept {
    static constexpr std::array<std::array<std::uint8_t, 3>, kCollisionClassCount> kPalette{{
        // type bytes 0x00 .. 0x0F
        {200, 200, 210}, {90, 190, 255}, {255, 170, 60}, {120, 230, 120},
        {255, 100, 140}, {190, 140, 255}, {255, 230, 90}, {80, 230, 210},
        {255, 130, 80}, {170, 200, 90}, {130, 150, 255}, {240, 110, 220},
        {110, 255, 180}, {255, 200, 150}, {175, 130, 95}, {150, 150, 150},
        // categories 0x1000, 0x1800, 0x1806, 0x186E
        {255, 60, 60}, {255, 0, 180}, {255, 255, 255}, {0, 255, 255},
        // other categories
        {255, 140, 0}, {140, 255, 0}, {0, 140, 255}, {200, 0, 255},
        {255, 255, 0}, {0, 255, 120}, {255, 80, 200}, {120, 120, 255},
    }};
    return kPalette[color_class < kPalette.size() ? color_class : 15U];
}

std::string collision_class_name(std::uint8_t color_class) {
    char text[64];
    if (color_class < 15U) {
        std::snprintf(text, sizeof text, "type 0x%02X", color_class);
    } else if (color_class == 15U) {
        std::snprintf(text, sizeof text, "type 0x0F and above");
    } else if (color_class < 20U) {
        std::snprintf(text, sizeof text, "category 0x%04X", kKnownCategories[color_class - 16U]);
    } else {
        std::snprintf(text, sizeof text, "other category (colour %u)", color_class - 19U);
    }
    return text;
}

float framing_camera_distance(std::span<const Vec3> vertices) noexcept {
    return compute_camera_frame(vertices, 1, 1).camera_distance;
}

namespace {

// ---- Room pass (stage_room.h) -------------------------------------------
//
// The game hands every SCM object to the GPU and only sorts them by view
// depth (0x1402F9680 quantises the view z into 126 buckets, 0x140300740).
// On the CPU the same idea pays off: the room is prepared once per frame
// (each vertex moved into camera space once, triangles clipped at a near
// plane, faces turned away from the camera dropped, projected) and sorted
// front to back, so the depth test rejects hidden pixels before any texture
// is sampled. Rasterisation then runs per row band on several cores.

struct RoomSv {
    float x, y, iz, uz, vz, rz, gz, bz, az;
};

struct RoomTri {
    RoomSv a, b, c;
    const ImagePreview* texture{};
    float light{1.0F};
    float nearest{};  // smallest camera z, for the sort
    bool translucent{};
    bool colored{};
    std::uint8_t blend{};  // 2 additive, 3 subtractive (vertex blend channel); 0 alpha / opaque
    bool solid{};  // no texel of it lets anything through
};

struct RoomFrame {
    std::vector<RoomTri> opaque;       // front to back
    std::vector<RoomTri> translucent;  // back to front
};

// std::floor without the call it is on the oldest processors of a platform.
[[nodiscard]] inline float floor_of(float x) noexcept {
    if (!(std::fabs(x) < 8388608.0F)) return std::floor(x);  // whole already
    const auto whole = static_cast<float>(static_cast<std::int32_t>(x));
    return whole > x ? whole - 1.0F : whole;
}

// Integer bilinear sample (8-bit weights, wrapping); rgba out 0..255.
[[nodiscard]] inline bool sample_bilinear_fast(const ImagePreview& texture, float u, float v,
                                               int* rgba) noexcept {
    if (!std::isfinite(u) || !std::isfinite(v)) return false;
    const int w = static_cast<int>(texture.width);
    const int h = static_cast<int>(texture.height);
    const float fx = (u - floor_of(u)) * static_cast<float>(w) - 0.5F;
    const float fy = (v - floor_of(v)) * static_cast<float>(h) - 0.5F;
    const float flx = floor_of(fx), fly = floor_of(fy);
    const int wx = static_cast<int>((fx - flx) * 256.0F);
    const int wy = static_cast<int>((fy - fly) * 256.0F);
    int x0 = static_cast<int>(flx), y0 = static_cast<int>(fly);
    if (x0 < 0) x0 += w;
    if (y0 < 0) y0 += h;
    if (x0 >= w) x0 -= w;
    if (y0 >= h) y0 -= h;
    const int x1 = x0 + 1 == w ? 0 : x0 + 1;
    const int y1 = y0 + 1 == h ? 0 : y0 + 1;
    const std::uint8_t* base = texture.rgba8.data();
    const std::uint8_t* p00 = base + (static_cast<std::size_t>(y0) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x0)) * 4U;
    const std::uint8_t* p10 = base + (static_cast<std::size_t>(y0) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x1)) * 4U;
    const std::uint8_t* p01 = base + (static_cast<std::size_t>(y1) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x0)) * 4U;
    const std::uint8_t* p11 = base + (static_cast<std::size_t>(y1) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x1)) * 4U;
    for (int k = 0; k < 4; ++k) {
        const int top = p00[k] * 256 + (p10[k] - p00[k]) * wx;
        const int bottom = p01[k] * 256 + (p11[k] - p01[k]) * wx;
        rgba[k] = (top * 256 + (bottom - top) * wy) >> 16;
    }
    return true;
}

std::atomic<bool> g_game_lights{true};

// A point of the frame (model space) in room coordinates: room_place undone.
[[nodiscard]] Vec3 room_unplace(const ViewState& view, const Vec3& p) {
    const float c = std::cos(view.room_yaw), s = std::sin(view.room_yaw);
    const float x = p.x - view.room_offset.x - view.room_pivot.x;
    const float z = p.z - view.room_offset.z - view.room_pivot.z;
    return {c * x - s * z + view.room_pivot.x, p.y - view.room_offset.y, s * x + c * z + view.room_pivot.z};
}

// The stage's lights on the model, chosen where the game chooses them: at the
// model's node of MOD header +0x13 (ViewState::light_query), or its centre
// when it has no nodes. Models ask with mask 2, for the table's list and the
// run-time one (4 | 8). The directions are turned into model space. The stage
// itself carries its light in its vertex colours (room_colours).
[[nodiscard]] std::optional<game_lights::ModelRig> stage_model_rig(const ViewState& view, const Vec3& model_centre) {
    if (!g_game_lights.load() || view.stage_lights == nullptr || view.unlit) return std::nullopt;
    constexpr unsigned kModelObjectMask = 2U;
    const Vec3 m = room_unplace(view, view.light_query.value_or(model_centre));
    const auto chosen = game_lights::select_lights(*view.stage_lights, {m.x, m.y, m.z}, kModelObjectMask | 4U | 8U);
    auto rig = game_lights::model_rig(*view.stage_lights, chosen, kModelObjectMask);
    for (int i = 0; i < rig.count; ++i) {
        auto& g = rig.direction[static_cast<std::size_t>(i)];
        const Vec3 d = room_turn(view, {g[0], g[1], g[2]});
        g = {d.x, d.y, d.z};
    }
    return rig;
}

// The room's vertex colours: under the stage's lights when they are on.
[[nodiscard]] const std::vector<std::array<std::uint8_t, 4>>& room_colours(const ViewState& view) noexcept {
    const auto& own = view.room_mesh->color0;
    return view.room_colours != nullptr && view.room_colours->size() == own.size() ? *view.room_colours : own;
}

GpuRoomKey room_key(const ViewState& view);

// The alpha from which a texel of a soft texture hides what is behind it, and
// the one below which a texel of any other is a hole.
constexpr int kOpaqueTexel = 240, kCutTexel = 32;

// The lowest alpha in each of the room's textures; kept while the room is the
// same one (room_key, as the GPU backends know it).
[[nodiscard]] std::shared_ptr<const std::vector<std::uint8_t>> lowest_alphas(const ViewState& view) {
    static std::mutex lock;
    static GpuRoomKey known;
    static std::shared_ptr<const std::vector<std::uint8_t>> kept;
    auto key = room_key(view);
    key.colours = {};  // a light is no texture
    const std::lock_guard guard{lock};
    if (kept != nullptr && known == key) return kept;
    auto made = std::make_shared<std::vector<std::uint8_t>>(key.texture_count, std::uint8_t{0U});
    work::ranges(key.texture_count, 1U, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            const auto& texture = (*view.room_textures)[i];
            std::uint8_t lowest = texture.available() ? 255U : 0U;
            for (std::size_t at = 3U; lowest != 0U && at < texture.rgba8.size(); at += 4U) lowest = std::min(lowest, texture.rgba8[at]);
            (*made)[i] = lowest;
        }
    });
    known = key;
    kept = made;
    return made;
}

[[nodiscard]] RoomFrame prepare_room(const ViewState& view, const CameraFrame& frame, float zoom, int width,
                                     int height) {
    RoomFrame out;
    const Mesh& rm = *view.room_mesh;
    const bool uv = rm.has_uv0();
    const bool colored = rm.has_color0();
    const auto& colours = room_colours(view);
    const bool normals = rm.has_normal0();
    const bool textured = uv && view.room_textures != nullptr && view.room_texture_slots != nullptr &&
        view.room_texture_slots->size() == rm.indices.size() / 3U;
    const auto* soft = view.room_translucent_triangles != nullptr &&
            view.room_translucent_triangles->size() == rm.indices.size() / 3U
        ? view.room_translucent_triangles
        : nullptr;
    const float near_z = near_plane(view, frame);
    const float focal = zoom * frame.focal_px;
    const float hw = static_cast<float>(width) * 0.5F;
    const float hh = static_cast<float>(height) * 0.5F;
    // The projection centre on the image (off the middle for a tile).
    const float cx = hw + frame.principal_x;
    const float cy = hh + frame.principal_y;
    const float cd = frame.camera_distance;

    struct Cv {
        float x, y, z, u, v, r, g, b, a;
    };
    // Every room vertex into camera space once.
    std::vector<Cv> cam(rm.vertices.size());
    const Turn turn{view.yaw_radians, view.pitch_radians};
    work::ranges(rm.vertices.size(), kLeastVertices, [&](std::size_t begin, std::size_t end) {
    for (std::size_t i = begin; i < end; ++i) {
        const auto w = room_place(view, rm.vertices[i]);
        const auto r = rotate({w.x - frame.center.x, w.y - frame.center.y, w.z - frame.center.z}, turn);
        const Vec3 rc = roll_camera(frame, r.x - frame.pan_x, r.y - frame.pan_y, r.z + cd);
        Cv c{rc.x, rc.y, rc.z, 0.0F, 0.0F, 128.0F, 128.0F, 128.0F, 128.0F};
        if (uv) {
            c.u = rm.uv0[i].u;
            c.v = rm.uv0[i].v;
        }
        if (colored) {
            c.r = colours[i][0];
            c.g = colours[i][1];
            c.b = colours[i][2];
            c.a = colours[i][3];
        }
        cam[i] = c;
    }
    });
    const auto mix = [](const Cv& a, const Cv& b, float t) {
        const auto l = [t](float p, float q) { return p + (q - p) * t; };
        return Cv{l(a.x, b.x), l(a.y, b.y), l(a.z, b.z), l(a.u, b.u), l(a.v, b.v),
                  l(a.r, b.r), l(a.g, b.g), l(a.b, b.b), l(a.a, b.a)};
    };

    out.opaque.reserve(rm.indices.size() / 3U);
    const auto lowest = lowest_alphas(view);
    const auto finite_uv = [](const RoomTri& tri) {
        return std::isfinite(tri.a.uz + tri.b.uz + tri.c.uz) && std::isfinite(tri.a.vz + tri.b.vz + tri.c.vz);
    };
    Cv clipped[4];
    for (std::size_t t = 0U; t + 2U < rm.indices.size(); t += 3U) {
        const std::uint32_t idx[3] = {rm.indices[t], rm.indices[t + 1U], rm.indices[t + 2U]};
        if (idx[0] >= cam.size() || idx[1] >= cam.size() || idx[2] >= cam.size()) continue;
        const Cv poly[3] = {cam[idx[0]], cam[idx[1]], cam[idx[2]]};
        if (poly[0].z < near_z && poly[1].z < near_z && poly[2].z < near_z) continue;
        // Whole triangle beside the view: skip before any more work.
        const float margin_x = hw * 0.2F;
        const float margin_y = hh * 0.2F;
        const auto outside = [&](auto&& test) { return test(poly[0]) && test(poly[1]) && test(poly[2]); };
        const bool in_front = poly[0].z >= near_z && poly[1].z >= near_z && poly[2].z >= near_z;
        if (in_front && (outside([&](const Cv& c) { return c.x * focal > (2.0F * hw - cx + margin_x) * c.z; }) ||
            outside([&](const Cv& c) { return -c.x * focal > (cx + margin_x) * c.z; }) ||
            outside([&](const Cv& c) { return c.y * focal > (cy + margin_y) * c.z; }) ||
            outside([&](const Cv& c) { return -c.y * focal > (2.0F * hh - cy + margin_y) * c.z; }))) {
            continue;
        }

        float facing = 1.0F;
        if (normals) {
            const Vec3 n{rm.normal0[idx[0]].x + rm.normal0[idx[1]].x + rm.normal0[idx[2]].x,
                         rm.normal0[idx[0]].y + rm.normal0[idx[1]].y + rm.normal0[idx[2]].y,
                         rm.normal0[idx[0]].z + rm.normal0[idx[1]].z + rm.normal0[idx[2]].z};
            const auto nr = rotate(room_turn(view, n), turn);
            const float nl = std::sqrt(nr.x * nr.x + nr.y * nr.y + nr.z * nr.z);
            const float pl = std::sqrt(poly[0].x * poly[0].x + poly[0].y * poly[0].y + poly[0].z * poly[0].z);
            if (nl > 0.0F && pl > 0.0F) {
                const float d = (nr.x * poly[0].x + nr.y * poly[0].y + nr.z * poly[0].z) / (nl * pl);
                // No back-face cull: stage normals are not reliable (whole
                // buildings far away face "away" by them) and the depth
                // buffer already hides what is behind. Only the light uses it.
                facing = std::fabs(d);
            }
        }

        int count = 0;
        for (int i = 0; i < 3; ++i) {
            const auto& a = poly[i];
            const auto& b = poly[(i + 1) % 3];
            const bool ina = a.z >= near_z;
            const bool inb = b.z >= near_z;
            if (ina) clipped[count++] = a;
            if (ina != inb) clipped[count++] = mix(a, b, (near_z - a.z) / (b.z - a.z));
        }
        if (count < 3) continue;

        const ImagePreview* texture = nullptr;
        if (textured) {
            const auto slot = (*view.room_texture_slots)[t / 3U];
            if (slot != kNoTextureSlot && slot < view.room_textures->size() &&
                (*view.room_textures)[slot].available()) {
                texture = &(*view.room_textures)[slot];
            }
        }
        const bool neutral = texture == nullptr && view.fallback_texture != nullptr &&
            view.fallback_texture->available();
        if (neutral) texture = view.fallback_texture;
        // Stages are prelit (COLOR0); a soft head light keeps unlit ones readable.
        const float light = colored && !neutral ? 1.0F : (neutral ? 0.45F + 0.55F * facing : 0.7F + 0.3F * facing);
        const bool translucent = soft != nullptr && (*soft)[t / 3U] != 0U && !neutral;
        // Additive / subtractive geometry (light shafts): the vertex blend channel.
        const std::uint8_t blend_mode = rm.has_blend0() && !neutral ? game_material::material_blend(rm.blend0[idx[0]]) : 0U;
        const bool blended = blend_mode == 2U || blend_mode == 3U;
        // Scrolling textures (the sky's clouds): an offset by the room clock.
        float scroll_u = 0.0F, scroll_v = 0.0F;
        if (view.room_time != 0.0F && textured) {
            const auto slot = (*view.room_texture_slots)[t / 3U];
            for (const auto& scroll : view.room_scrolls) {
                if (scroll.texture != slot) continue;
                scroll_u = std::fmod(scroll.u_per_frame * view.room_time, 1.0F);
                scroll_v = std::fmod(scroll.v_per_frame * view.room_time, 1.0F);
                break;
            }
        }

        RoomSv s[4];
        float nearest = std::numeric_limits<float>::max();
        for (int i = 0; i < count; ++i) {
            const auto& c = clipped[i];
            const float iz = 1.0F / c.z;
            s[i] = {cx + focal * c.x * iz, cy - focal * c.y * iz, iz, (c.u + scroll_u) * iz, (c.v + scroll_v) * iz,
                    c.r * iz, c.g * iz, c.b * iz, c.a * iz};
            nearest = std::min(nearest, c.z);
        }
        for (int k = 1; k + 1 < count; ++k) {
            RoomTri tri{s[0], s[k], s[k + 1], texture, light, nearest, translucent || blended,
                        colored && !neutral, static_cast<std::uint8_t>(blended ? blend_mode : 0U), false};
            tri.solid = !blended && finite_uv(tri) &&
                (texture == nullptr || (!neutral && (*lowest)[(*view.room_texture_slots)[t / 3U]] >= (translucent ? kOpaqueTexel : kCutTexel)));
            if (blended) {
                // Light shafts add to what is behind them and never hide it.
                out.translucent.push_back(tri);
                continue;
            }
            // A soft-alpha texture also holds fully opaque texels (walls of a
            // distant tower, the solid part of a window): those belong to the
            // opaque pass; only its soft texels blend afterwards.
            out.opaque.push_back(tri);
            if (translucent) out.translucent.push_back(tri);
        }
    }
    std::sort(out.opaque.begin(), out.opaque.end(),
              [](const RoomTri& a, const RoomTri& b) { return a.nearest < b.nearest; });
    std::sort(out.translucent.begin(), out.translucent.end(),
              [](const RoomTri& a, const RoomTri& b) { return a.nearest > b.nearest; });
    return out;
}

// One room triangle inside rows [row_begin, row_end). Opaque triangles write
// depth; translucent ones blend their soft texels without writing it.
// The farthest depth in kCell pixels of a row: a triangle that is all behind
// it is not looked at pixel by pixel. Counted anew only after a change.
constexpr int kCell = 16;
struct RoomCell final {
    float farthest{std::numeric_limits<float>::infinity()};
    bool changed{true};
};

// The solid triangle in front at each pixel of a band, and where in it: what
// is hidden later is never textured or lit, only what stays is.
struct RoomFront final {
    static constexpr std::uint32_t kNone = 0xFFFFFFFFU;
    struct Place final { float w0, w1, w2; };
    std::vector<std::uint32_t> triangle;
    std::vector<Place> place;
    std::size_t first{};  // the band's first pixel in the picture
};

void raster_room(const RoomTri& tri, bool translucent_pass, bool smooth, float cd, int row_begin, int row_end,
                 RgbaImage& image, std::vector<float>& depth, std::vector<RoomCell>& cells,
                 RoomFront* front = nullptr, std::uint32_t number = 0U) {
    const RoomSv& a = tri.a;
    const RoomSv& b = tri.b;
    const RoomSv& c = tri.c;
    const P2 pa{a.x, a.y, 0.0F}, pb{b.x, b.y, 0.0F}, pc{c.x, c.y, 0.0F};
    const float area = edge(pa, pb, c.x, c.y);
    if (std::fabs(area) < 1.0e-6F) return;
    const int y0 = std::max(row_begin, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
    const int y1 = std::min(row_end - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
    if (y0 > y1) return;
    const int bx0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
    const int bx1 = std::min(image.width - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
    if (bx0 > bx1) return;
    const float inv_area = 1.0F / area;
    const float light = tri.light;
    // No point of it is nearer than its nearest corner; a little room for rounding.
    const float ahead = tri.nearest * 0.999F - cd;
    // The normalised barycentrics are linear in the pixel centre:
    // w_i(x, y) = ax_i * x + ay_i * y + k_i.
    const auto coeffs = [&](const P2& p, const P2& q, float* ax, float* ay, float* k) {
        // edge(p, q, x, y) = (x - p.x) * (q.y - p.y) - (y - p.y) * (q.x - p.x)
        *ax = (q.y - p.y) * inv_area;
        *ay = -(q.x - p.x) * inv_area;
        *k = (-p.x * (q.y - p.y) + p.y * (q.x - p.x)) * inv_area;
    };
    float ax0, ay0, k0, ax1, ay1, k1, ax2, ay2, k2;
    coeffs(pb, pc, &ax0, &ay0, &k0);
    coeffs(pc, pa, &ax1, &ay1, &k1);
    coeffs(pa, pb, &ax2, &ay2, &k2);
    for (int y = y0; y <= y1; ++y) {
        const float py = static_cast<float>(y) + 0.5F;
        // Span where every weight is >= 0 (pixel centres), one pixel of
        // margin each side; the per-pixel test below stays exact.
        float lo = static_cast<float>(bx0) + 0.5F;
        float hi = static_cast<float>(bx1) + 0.5F;
        const float row[3][2] = {{ax0, ay0 * py + k0}, {ax1, ay1 * py + k1}, {ax2, ay2 * py + k2}};
        bool empty = false;
        for (const auto& e : row) {
            if (e[0] > 1.0e-12F) {
                lo = std::max(lo, -e[1] / e[0]);
            } else if (e[0] < -1.0e-12F) {
                hi = std::min(hi, -e[1] / e[0]);
            } else if (e[1] < 0.0F) {
                empty = true;
            }
        }
        if (empty || lo > hi + 1.0F) continue;
        const int x0 = std::max(bx0, static_cast<int>(std::floor(lo - 0.5F)) - 1);
        const int x1 = std::min(bx1, static_cast<int>(std::ceil(hi - 0.5F)) + 1);
        float px = static_cast<float>(x0) + 0.5F;
        float w0 = row[0][0] * px + row[0][1];
        float w1 = row[1][0] * px + row[1][1];
        float w2 = row[2][0] * px + row[2][1];
        const auto rowbase = static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width);
        auto* const row_cells = cells.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>((image.width + kCell - 1) / kCell);
        for (int x = x0; x <= x1; ++x, w0 += ax0, w1 += ax1, w2 += ax2) {
            if (x % kCell == 0 || x == x0) {
                auto& cell = row_cells[x / kCell];
                if (cell.changed) {
                    const auto* const from = depth.data() + rowbase + static_cast<std::size_t>(x / kCell * kCell);
                    cell.farthest = *std::max_element(from, from + std::min(kCell, image.width - x / kCell * kCell));
                    cell.changed = false;
                }
                if (ahead >= cell.farthest) {
                    // All of it is behind: only the weights go on, added up as before.
                    const int last = std::min(x1, x / kCell * kCell + kCell - 1);
                    for (; x < last; ++x) {
                        w0 += ax0;
                        w1 += ax1;
                        w2 += ax2;
                    }
                    continue;
                }
            }
            if (w0 < 0.0F || w1 < 0.0F || w2 < 0.0F) continue;
            const float iz = w0 * a.iz + w1 * b.iz + w2 * c.iz;
            if (!(iz > 0.0F)) continue;
            const float zc = 1.0F / iz;
            const float dz = zc - cd;
            const auto pi = rowbase + static_cast<std::size_t>(x);
            if (dz >= depth[pi]) continue;
            if (front != nullptr) {
                if (tri.solid) {
                    front->triangle[pi - front->first] = number;
                    front->place[pi - front->first] = {w0, w1, w2};
                    depth[pi] = dz;
                    row_cells[x / kCell].changed = true;
                    continue;
                }
            }
            const auto at = [&](float p, float q, float r) { return (w0 * p + w1 * q + w2 * r) * zc; };
            int texel[4] = {128, 128, 128, 255};
            if (tri.texture != nullptr) {
                const float u = at(a.uz, b.uz, c.uz);
                const float v = at(a.vz, b.vz, c.vz);
                if (smooth) {
                    if (!sample_bilinear_fast(*tri.texture, u, v, texel)) continue;
                } else {
                    std::uint8_t tr = 0U, tg = 0U, tb = 0U, ta = 0U;
                    if (!sample_texture(*tri.texture, u, v, &tr, &tg, &tb, &ta)) continue;
                    texel[0] = tr;
                    texel[1] = tg;
                    texel[2] = tb;
                    texel[3] = ta;
                }
            }
            if (texel[3] < 8) continue;
            const bool opaque = tri.blend == 0U && (texel[3] >= kOpaqueTexel || !tri.translucent);
            if (opaque == translucent_pass) continue;
            if (!tri.translucent && texel[3] < kCutTexel) continue;  // alpha-tested cut-outs
            float cr = static_cast<float>(texel[0]), cg = static_cast<float>(texel[1]), cb = static_cast<float>(texel[2]);
            if (tri.colored) {
                // PS2 modulate: texel x vertex colour / 0x80.
                cr *= at(a.rz, b.rz, c.rz) * (1.0F / 128.0F);
                cg *= at(a.gz, b.gz, c.gz) * (1.0F / 128.0F);
                cb *= at(a.bz, b.bz, c.bz) * (1.0F / 128.0F);
            }
            const auto o = pi * 4U;
            if (!opaque && tri.blend != 0U) {
                // Additive / subtractive: texel x vertex colour, scaled by the
                // texel and vertex alpha (0x80 = 1), on top of the picture.
                float k = static_cast<float>(texel[3]) * (1.0F / 255.0F);
                if (tri.colored) k *= std::min(1.0F, at(a.az, b.az, c.az) * (1.0F / 128.0F));
                const float sign = tri.blend == 3U ? -1.0F : 1.0F;
                const auto add = [&](std::size_t ch, float value) {
                    const float d = image.pixels[o + ch];
                    image.pixels[o + ch] = static_cast<std::uint8_t>(
                        std::clamp(static_cast<int>(d + sign * value * light * k), 0, 255));
                };
                add(0U, cr);
                add(1U, cg);
                add(2U, cb);
                continue;
            }
            if (!opaque) {
                const float k = static_cast<float>(texel[3]) * (1.0F / 255.0F);
                const auto mixc = [&](std::size_t ch, float value) {
                    const float d = image.pixels[o + ch];
                    image.pixels[o + ch] = static_cast<std::uint8_t>(
                        std::clamp(static_cast<int>(d + (value * light - d) * k), 0, 255));
                };
                mixc(0U, cr);
                mixc(1U, cg);
                mixc(2U, cb);
                continue;
            }
            depth[pi] = dz;
            row_cells[x / kCell].changed = true;
            if (front != nullptr) front->triangle[pi - front->first] = RoomFront::kNone;
            image.pixels[o + 0U] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(cr * light), 0, 255));
            image.pixels[o + 1U] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(cg * light), 0, 255));
            image.pixels[o + 2U] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(cb * light), 0, 255));
            image.pixels[o + 3U] = 255U;
        }
    }
}

// The texture and light of the solid pixels that stayed in front, as raster_room has them.
void paint_front(const RoomFront& front, const std::vector<RoomTri>& triangles, bool smooth, RgbaImage& image) {
    for (std::size_t i = 0U; i < front.triangle.size(); ++i) {
        if (front.triangle[i] == RoomFront::kNone) continue;
        const RoomTri& tri = triangles[front.triangle[i]];
        const auto& [w0, w1, w2] = front.place[i];
        const RoomSv& a = tri.a;
        const RoomSv& b = tri.b;
        const RoomSv& c = tri.c;
        const float zc = 1.0F / (w0 * a.iz + w1 * b.iz + w2 * c.iz);
        const auto at = [&](float p, float q, float r) { return (w0 * p + w1 * q + w2 * r) * zc; };
        int texel[4] = {128, 128, 128, 255};
        if (tri.texture != nullptr) {
            const float u = at(a.uz, b.uz, c.uz), v = at(a.vz, b.vz, c.vz);
            if (smooth) {
                (void)sample_bilinear_fast(*tri.texture, u, v, texel);
            } else {
                std::uint8_t t[4] = {128U, 128U, 128U, 255U};
                (void)sample_texture(*tri.texture, u, v, &t[0], &t[1], &t[2], &t[3]);
                for (int k = 0; k < 3; ++k) texel[k] = t[k];
            }
        }
        float colour[3] = {static_cast<float>(texel[0]), static_cast<float>(texel[1]), static_cast<float>(texel[2])};
        if (tri.colored) {
            colour[0] *= at(a.rz, b.rz, c.rz) * (1.0F / 128.0F);
            colour[1] *= at(a.gz, b.gz, c.gz) * (1.0F / 128.0F);
            colour[2] *= at(a.bz, b.bz, c.bz) * (1.0F / 128.0F);
        }
        auto* const out = &image.pixels[(front.first + i) * 4U];
        for (int k = 0; k < 3; ++k) out[k] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(colour[k] * tri.light), 0, 255));
        out[3] = 255U;
    }
}

struct EffectSv final {
    float x{}, y{}, z{};
    float u{}, v{};
    float r{255.0F}, g{255.0F}, b{255.0F}, a{255.0F};  // vertex colour (0..255)
};

// E records are resource-backed alpha sprites. Their EXE mode paths enter the
// camera-aware downstream presentation boundary; the portable pass therefore
// keeps the exact world anchor/atlas rectangle and rasterises an explicit
// camera-facing quad. No semantic effect name or MOT-derived position is used.
void raster_effect_triangle(const EffectSv& a, const EffectSv& b, const EffectSv& c,
                            const ImagePreview* texture, bool smooth,
                            bool additive,
                            int row_begin, int row_end, RgbaImage& image,
                            const std::vector<float>& depth) {
    const P2 pa{a.x, a.y, a.z};
    const P2 pb{b.x, b.y, b.z};
    const P2 pc{c.x, c.y, c.z};
    const float area = edge(pa, pb, c.x, c.y);
    if (std::fabs(area) < 1.0e-6F) return;
    const int y0 = std::max(row_begin, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
    const int y1 = std::min(row_end - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
    const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
    const int x1 = std::min(image.width - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
    if (y0 > y1 || x0 > x1) return;

    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const float px = static_cast<float>(x) + 0.5F;
            const float py = static_cast<float>(y) + 0.5F;
            const float w0 = edge(pb, pc, px, py) / area;
            const float w1 = edge(pc, pa, px, py) / area;
            const float w2 = edge(pa, pb, px, py) / area;
            if (w0 < 0.0F || w1 < 0.0F || w2 < 0.0F) continue;
            const float z = w0 * a.z + w1 * b.z + w2 * c.z;
            if (!std::isfinite(z) || z >= depth[static_cast<std::size_t>(y * image.width + x)]) continue;
            const float u = w0 * a.u + w1 * b.u + w2 * c.u;
            const float v = w0 * a.v + w1 * b.v + w2 * c.v;
            std::uint8_t r = 0U, g = 0U, bl = 0U, alpha = 0U;
            bool sampled = false;
            if (texture == nullptr) {
                r = g = bl = alpha = 255U;
                sampled = true;
            } else if (smooth) {
                int rgba[4]{};
                if (sample_bilinear_fast(*texture, u, v, rgba)) {
                    r = static_cast<std::uint8_t>(std::clamp(rgba[0], 0, 255));
                    g = static_cast<std::uint8_t>(std::clamp(rgba[1], 0, 255));
                    bl = static_cast<std::uint8_t>(std::clamp(rgba[2], 0, 255));
                    alpha = static_cast<std::uint8_t>(std::clamp(rgba[3], 0, 255));
                    sampled = true;
                }
            } else {
                sampled = sample_texture(*texture, u, v, &r, &g, &bl, &alpha);
            }
            if (!sampled) continue;
            const float vr = w0 * a.r + w1 * b.r + w2 * c.r;
            const float vg = w0 * a.g + w1 * b.g + w2 * c.g;
            const float vb = w0 * a.b + w1 * b.b + w2 * c.b;
            const float va = w0 * a.a + w1 * b.a + w2 * c.a;
            const bool tinted = vr < 254.5F || vg < 254.5F || vb < 254.5F || va < 254.5F;
            if (tinted) {
                r = static_cast<std::uint8_t>(std::clamp(static_cast<float>(r) * vr / 255.0F, 0.0F, 255.0F));
                g = static_cast<std::uint8_t>(std::clamp(static_cast<float>(g) * vg / 255.0F, 0.0F, 255.0F));
                bl = static_cast<std::uint8_t>(std::clamp(static_cast<float>(bl) * vb / 255.0F, 0.0F, 255.0F));
                alpha = static_cast<std::uint8_t>(std::clamp(static_cast<float>(alpha) * va / 255.0F, 0.0F, 255.0F));
            }
            if (alpha < (tinted ? 2U : 8U)) continue;
            if (additive) {
                const auto o = static_cast<std::size_t>(y * image.width + x) * 4U;
                const unsigned add[3] = {r, g, bl};
                for (std::size_t k = 0U; k < 3U; ++k) {
                    image.pixels[o + k] = static_cast<std::uint8_t>(
                        std::min(255U, image.pixels[o + k] + add[k] * alpha / 255U));
                }
                continue;
            }
            // E's exact alpha/blend subtype is not promoted here. Normal alpha
            // composition is the evidence-safe portable presentation for the
            // decoded T/A rectangle and does not write a fake depth surface.
            put_rgba(image, x, y, r, g, bl, alpha);
        }
    }
}

// Depth fog over rows [row_begin, row_end): every drawn pixel (finite depth;
// depths are camera distances less `cd`) blends toward the fog colour.
void apply_fog(const ViewState::Fog& fog, float cd, const std::vector<float>& depth, int row_begin, int row_end,
               RgbaImage& image) {
    const float span = fog.end - fog.start;
    for (int y = row_begin; y < row_end; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const auto pi = static_cast<std::size_t>(y * image.width + x);
            const float z = depth[pi];
            if (!std::isfinite(z)) continue;
            const float t = span > 1.0e-3F ? std::clamp((z + cd - fog.start) / span, 0.0F, 1.0F)
                                           : (z + cd >= fog.end ? 1.0F : 0.0F);
            const float alpha = std::clamp(fog.near_alpha + (fog.far_alpha - fog.near_alpha) * t, 0.0F, 1.0F);
            if (!(alpha > 0.002F)) continue;
            const auto o = pi * 4U;
            for (std::size_t k = 0U; k < 3U; ++k) {
                const float colour = static_cast<float>(fog.near_colour[k]) +
                                     (static_cast<float>(fog.far_colour[k]) - static_cast<float>(fog.near_colour[k])) * t;
                const float mixed = static_cast<float>(image.pixels[o + k]) * (1.0F - alpha) + colour * alpha;
                image.pixels[o + k] = static_cast<std::uint8_t>(std::clamp(mixed + 0.5F, 0.0F, 255.0F));
            }
        }
    }
}

// Camera-facing / oriented / line quads of the effect sprites, projected
// into image space (the effect pass of render_view and the GPU frame).
struct EffectQuad final {
    std::array<EffectSv, 4> vertices{};
    const ImagePreview* texture{};
    bool additive{false};
};

template <class Project>
[[nodiscard]] std::vector<EffectQuad> build_effect_quads(const ViewState& view, Project&& project, int image_height) {
    std::vector<EffectQuad> effect_quads;
    if (view.effect_sprites.empty()) return effect_quads;
    const float cy = std::cos(view.yaw_radians);
    const float sy = std::sin(view.yaw_radians);
    const float cp = std::cos(view.pitch_radians);
    const float sp = std::sin(view.pitch_radians);
    // Inverse camera basis for the same mirrored DMC3 camera used by
    // project_in_frame(): camera-right, camera-up in world coordinates.
    const Vec3 right{-cy, 0.0F, -sy};
    const Vec3 up{0.0F, cp, -sp};
    for (const auto& sprite : view.effect_sprites) {
        if (!sprite.solid && (sprite.texture == nullptr || !sprite.texture->available())) continue;
        float uv[4][2] = {
            {sprite.u0, sprite.v1}, {sprite.u1, sprite.v1},
            {sprite.u1, sprite.v0}, {sprite.u0, sprite.v0},
        };
        for (std::size_t i = 0U; sprite.mapped && i < 4U; ++i) {
            uv[i][0] = sprite.corner_uv[i][0];
            uv[i][1] = sprite.corner_uv[i][1];
        }
        const auto emit_quad = [&](const Vec3 (&corners)[4]) {
            EffectQuad quad;
            quad.texture = sprite.texture;
            quad.additive = sprite.additive;
            for (std::size_t i = 0U; i < 4U; ++i) {
                const auto projected = project(corners[i]);
                if (!std::isfinite(projected.x) || !std::isfinite(projected.y) ||
                    !std::isfinite(projected.z)) {
                    return;
                }
                const auto& tint = sprite.per_vertex ? sprite.corner_tint[i] : sprite.tint;
                quad.vertices[i] = {projected.x, projected.y, projected.z, uv[i][0], uv[i][1],
                                    static_cast<float>(tint[0]), static_cast<float>(tint[1]),
                                    static_cast<float>(tint[2]), static_cast<float>(tint[3])};
            }
            effect_quads.push_back(quad);
        };
        if (sprite.line) {
            // Two projected end points, widened to a screen-space quad.
            const auto p0 = project(sprite.corners[0]);
            const auto p1 = project(sprite.corners[1]);
            if (std::isfinite(p0.x) && std::isfinite(p0.y) && std::isfinite(p0.z) && std::isfinite(p1.x) &&
                std::isfinite(p1.y) && std::isfinite(p1.z)) {
                float dx = p1.x - p0.x, dy = p1.y - p0.y;
                const float len = std::sqrt(dx * dx + dy * dy);
                const float half = std::max(0.75F, static_cast<float>(view.tile.on ? view.tile.full_height : image_height) /
                                                       720.0F);
                if (len > 1.0e-4F) {
                    dx = dx / len * half;
                    dy = dy / len * half;
                } else {
                    dx = half;
                    dy = 0.0F;
                }
                const float nx = -dy, ny = dx;
                const auto& t0 = sprite.per_vertex ? sprite.corner_tint[0] : sprite.tint;
                const auto& t1 = sprite.per_vertex ? sprite.corner_tint[1] : sprite.tint;
                const auto make = [](float x, float y, float z, const std::array<std::uint8_t, 4>& t) {
                    return EffectSv{x, y, z, 0.0F, 0.0F, static_cast<float>(t[0]), static_cast<float>(t[1]),
                                    static_cast<float>(t[2]), static_cast<float>(t[3])};
                };
                EffectQuad quad;
                quad.texture = nullptr;
                quad.additive = sprite.additive;
                quad.vertices[0] = make(p0.x + nx, p0.y + ny, p0.z, t0);
                quad.vertices[1] = make(p0.x - nx, p0.y - ny, p0.z, t0);
                quad.vertices[2] = make(p1.x - nx, p1.y - ny, p1.z, t1);
                quad.vertices[3] = make(p1.x + nx, p1.y + ny, p1.z, t1);
                effect_quads.push_back(quad);
            }
            continue;
        }
        if (sprite.oriented) {
            const Vec3 corners[4] = {sprite.corners[0], sprite.corners[1],
                                     sprite.corners[2], sprite.corners[3]};
            bool finite = true;
            for (const auto& c : corners) {
                finite = finite && std::isfinite(c.x) && std::isfinite(c.y) &&
                         std::isfinite(c.z);
            }
            if (finite) emit_quad(corners);
            continue;
        }
        if (sprite.extents) {
            Vec3 anchor;
            if (!matrix_ops::is_finite_affine(sprite.world) ||
                !matrix_ops::transform_point({0.0F, 0.0F, 0.0F}, sprite.world, &anchor)) {
                continue;
            }
            const auto at = [&](float x, float y) {
                return Vec3{anchor.x + right.x * x + up.x * y,
                            anchor.y + right.y * x + up.y * y,
                            anchor.z + right.z * x + up.z * y};
            };
            const Vec3 corners[4] = {
                at(sprite.left, sprite.bottom), at(sprite.right, sprite.bottom),
                at(sprite.right, sprite.top), at(sprite.left, sprite.top),
            };
            emit_quad(corners);
            continue;
        }
        if (!std::isfinite(sprite.width) || !std::isfinite(sprite.height) ||
            !(sprite.width > 0.0F) || !(sprite.height > 0.0F) ||
            !matrix_ops::is_finite_affine(sprite.world)) {
            continue;
        }
        Vec3 center;
        if (!matrix_ops::transform_point({0.0F, 0.0F, 0.0F}, sprite.world, &center)) continue;
        const auto axis_length = [](float x, float y, float z) {
            return std::sqrt(std::max(0.0F, x * x + y * y + z * z));
        };
        const float sx = axis_length(sprite.world.values[0], sprite.world.values[1], sprite.world.values[2]);
        const float sy_world = axis_length(sprite.world.values[4], sprite.world.values[5], sprite.world.values[6]);
        if (!(sx > 1.0e-6F) || !(sy_world > 1.0e-6F)) continue;
        const float hx = 0.5F * sprite.width * sx;
        const float hy = 0.5F * sprite.height * sy_world;
        const Vec3 corners[4] = {
            {center.x - right.x * hx - up.x * hy,
             center.y - right.y * hx - up.y * hy,
             center.z - right.z * hx - up.z * hy},
            {center.x + right.x * hx - up.x * hy,
             center.y + right.y * hx - up.y * hy,
             center.z + right.z * hx - up.z * hy},
            {center.x + right.x * hx + up.x * hy,
             center.y + right.y * hx + up.y * hy,
             center.z + right.z * hx + up.z * hy},
            {center.x - right.x * hx + up.x * hy,
             center.y - right.y * hx + up.y * hy,
             center.z - right.z * hx + up.z * hy},
        };
        emit_quad(corners);
    }
    return effect_quads;
}

// World -> camera space, and near-clipped 3D lines / points for overlays
// (a camera inside a stage has geometry behind it).
struct OverlayPen final {
    RgbaImage& image;
    const CameraFrame& frame;
    const ViewState& view;
    float zoom;
    float line_near;
    int mesh_px;
    int collision_px;
    // Set: the pen writes the GPU's overlay instead of pixels (image then
    // only gives the size).
    GpuViewFrame::Overlay* record{};

    OverlayPen(RgbaImage& target, const CameraFrame& camera, const ViewState& state)
        : image(target), frame(camera), view(state), zoom(std::clamp(state.zoom, 0.15F, 8.0F)),
          line_near(std::min(std::max(0.5F, camera.radius * 0.02F), near_plane(state, camera))), mesh_px(std::clamp(state.mesh_line_px, 1, 63)),
          collision_px(std::clamp(state.collision_line_px, 1, 63)) {}

    [[nodiscard]] Vec3 to_cam(const Vec3& world) const {
        const auto r = rotate({world.x - frame.center.x, world.y - frame.center.y, world.z - frame.center.z},
                              view.yaw_radians, view.pitch_radians);
        return roll_camera(frame, r.x - frame.pan_x, r.y - frame.pan_y, r.z + frame.camera_distance);
    }
    [[nodiscard]] P2 cam_point(const Vec3& c) const {
        const float inv = 1.0F / c.z;
        return P2{static_cast<float>(image.width) * 0.5F + frame.principal_x + zoom * frame.focal_px * c.x * inv,
                  static_cast<float>(image.height) * 0.5F + frame.principal_y - zoom * frame.focal_px * c.y * inv, c.z};
    }
    void line3(const Vec3& world_a, const Vec3& world_b, std::uint8_t r, std::uint8_t g, std::uint8_t bl,
               std::uint8_t alpha, int width, const std::uint8_t* cap_background = nullptr) const {
        Vec3 a = to_cam(world_a), b = to_cam(world_b);
        if (a.z < line_near && b.z < line_near) return;
        if (a.z < line_near) {
            const float t = (line_near - a.z) / (b.z - a.z);
            a = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, line_near};
        } else if (b.z < line_near) {
            const float t = (line_near - b.z) / (a.z - b.z);
            b = {b.x + (a.x - b.x) * t, b.y + (a.y - b.y) * t, line_near};
        }
        segment(cam_point(a), cam_point(b), r, g, bl, alpha, width, cap_background);
    }

    // An image-space line: pixels, or the GPU's quad covering the same ones
    // (square caps; a 1-pixel line's pixels are rounded, as Bresenham's).
    void segment(P2 a, P2 b, std::uint8_t r, std::uint8_t g, std::uint8_t bl, std::uint8_t alpha, int width,
                 const std::uint8_t* cap_background = nullptr) const {
        if (record == nullptr) {
            line_clip(image, a, b, r, g, bl, alpha, width, cap_background);
            return;
        }
        P2 p0, p1;
        if (!clip_segment(image.width, image.height, a, b, width, &p0, &p1)) return;
        const float shift = width > 1 ? 0.0F : 0.5F;
        const float half = 0.5F * static_cast<float>(std::max(1, width));
        const float len = std::hypot(p1.x - p0.x, p1.y - p0.y);
        float ux = 1.0F, uy = 0.0F;
        if (len > 1.0e-4F) {
            ux = (p1.x - p0.x) / len;
            uy = (p1.y - p0.y) / len;
        }
        const float sx = p0.x + shift - ux * half, sy = p0.y + shift - uy * half;
        const float ex = p1.x + shift + ux * half, ey = p1.y + shift + uy * half;
        const float nx = -uy * half, ny = ux * half;
        quad({{{sx + nx, sy + ny}, {ex + nx, ey + ny}, {ex - nx, ey - ny}, {sx - nx, sy - ny}}}, r, g, bl, alpha);
    }

    void quad(const std::array<std::array<float, 2>, 4>& corners, std::uint8_t r, std::uint8_t g, std::uint8_t bl,
              std::uint8_t alpha) const {
        const std::array<float, 4> colour{static_cast<float>(r), static_cast<float>(g), static_cast<float>(bl),
                                          static_cast<float>(alpha)};
        for (const int k : {0, 1, 2, 0, 2, 3}) {
            const auto& c = corners[static_cast<std::size_t>(k)];
            record->triangles.push_back({c[0], c[1], 0.0F, 0.0F, 0.0F, colour});
        }
    }

    // A bone's cross (marker()).
    void mark(P2 point, std::uint8_t shade, int width) const {
        if (record == nullptr) {
            marker(image, point, shade, width);
            return;
        }
        const float x = static_cast<float>(std::lround(point.x));
        const float y = static_cast<float>(std::lround(point.y));
        const int w = std::max(1, width);
        const float reach = static_cast<float>(1 + w);
        const float low = static_cast<float>(-(w - 1) / 2);
        const float high = low + static_cast<float>(w);
        const auto blue = static_cast<std::uint8_t>(std::min(255, shade + 10));
        quad({{{x - reach, y + low}, {x + reach + 1.0F, y + low}, {x + reach + 1.0F, y + high}, {x - reach, y + high}}},
             shade, shade, blue, 255U);
        quad({{{x + low, y - reach}, {x + high, y - reach}, {x + high, y + reach + 1.0F}, {x + low, y + reach + 1.0F}}},
             shade, shade, blue, 255U);
    }

    // A label: the 5x7 text with a dark rim one step around it.
    void label(int x, int y, const std::string& text, const std::array<std::uint8_t, 3>& color, int scale) const {
        static constexpr std::array<std::array<int, 2>, 4> kRim{{{-1, 0}, {1, 0}, {0, -1}, {0, 1}}};
        if (record == nullptr) {
            for (const auto& [dx, dy] : kRim) {
                raster::draw_text(image.pixels, image.width, image.height, x + dx * scale, y + dy * scale, text,
                                  raster::Rgb{10, 10, 12}, scale);
            }
            raster::draw_text(image.pixels, image.width, image.height, x, y, text,
                              raster::Rgb{color[0], color[1], color[2]}, scale);
            return;
        }
        GpuViewFrame::Overlay::Label out;
        const int w = raster::Canvas::text_width(text, scale) + 2 * scale;
        const int h = 9 * scale;
        if (w <= 2 * scale || x + w < -scale || y + h < -scale || x - scale > image.width || y - scale > image.height) {
            return;
        }
        out.x = static_cast<float>(x - scale);
        out.y = static_cast<float>(y - scale);
        out.image.width = static_cast<std::uint32_t>(w);
        out.image.height = static_cast<std::uint32_t>(h);
        out.image.rgba8.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U, 0U);
        for (const auto& [dx, dy] : kRim) {
            raster::draw_text(out.image.rgba8, w, h, scale + dx * scale, scale + dy * scale, text,
                              raster::Rgb{10, 10, 12}, scale);
        }
        raster::draw_text(out.image.rgba8, w, h, scale, scale, text, raster::Rgb{color[0], color[1], color[2]}, scale);
        record->labels.push_back(std::move(out));
    }
};

// Attack shapes, room HITS and the bone hierarchy over the finished picture
// (no depth test: they stay visible through the model).
void draw_overlays(const OverlayPen& pen, const HierarchyOverlay* hierarchy) {
    const frame_profile::Scope timed{frame_profile::Stage::Overlays};
    const ViewState& view = pen.view;
    const std::uint8_t overlay_alpha = view.overlay_lines_faint ? 96U : 255U;
    const int overlay_px = view.overlay_lines_faint ? std::max(1, pen.collision_px / 2) : pen.collision_px;
    for (std::size_t i = 0U; i + 1U < view.overlay_lines.size(); i += 2U) {
        pen.line3(view.overlay_lines[i], view.overlay_lines[i + 1U], kAttackCollisionColor[0], kAttackCollisionColor[1],
                  kAttackCollisionColor[2], overlay_alpha, overlay_px);
    }
    for (std::size_t i = 0U; i + 1U < view.room_collision_lines.size(); i += 2U) {
        const auto color_class = i / 2U < view.room_collision_kinds.size() ? view.room_collision_kinds[i / 2U] : 0U;
        const auto color = collision_class_color(color_class);
        pen.line3(room_place(view, view.room_collision_lines[i]), room_place(view, view.room_collision_lines[i + 1U]),
                  color[0], color[1], color[2], 255U, pen.collision_px);
    }

    // Stage configuration markers: lines, then labels with a dark rim so they
    // read over any texture.
    for (const auto& marker_line : view.marker_lines) {
        pen.line3(room_place(view, marker_line.a), room_place(view, marker_line.b), marker_line.color[0],
                  marker_line.color[1], marker_line.color[2], 255U,
                  std::clamp(pen.collision_px * static_cast<int>(marker_line.width), 1, 63));
    }
    if (!view.marker_labels.empty()) {
        const int scale = std::max(1, std::min(pen.image.width, pen.image.height) / 360);
        std::vector<std::array<int, 4>> placed;
        for (const auto& label : view.marker_labels) {
            const Vec3 c = pen.to_cam(room_place(view, label.at));
            if (c.z < pen.line_near) continue;
            const auto p = pen.cam_point(c);
            const int x = static_cast<int>(std::lround(p.x)) + 3 * scale;
            const int y = static_cast<int>(std::lround(p.y)) - 9 * scale;
            // Names that would stand over each other: the later one goes up or
            // down by lines to the nearest free place.
            const int w = raster::Canvas::text_width(label.text, scale), h = 9 * scale;
            const auto free = [&](int at) {
                return std::ranges::none_of(placed, [&](const std::array<int, 4>& r) { return x < r[2] + 4 * scale && x + w + 4 * scale > r[0] && at < r[3] && at + h > r[1]; });
            };
            int row = y;
            for (int k = 1; !free(row) && label.moves && k <= 30; ++k) row = y + (k % 2 != 0 ? -1 : 1) * ((k + 1) / 2) * h;
            if (!free(row)) {
                if (!label.moves) continue;
                row = y;
            }
            placed.push_back({x, row, x + w, row + h});
            pen.label(x, row, label.text, {label.color[0], label.color[1], label.color[2]}, scale);
        }
    }

    if (hierarchy != nullptr && hierarchy->available()) {
        for (const auto& edge_value : hierarchy->edges) {
            if (edge_value.parent >= hierarchy->points.size() || edge_value.child >= hierarchy->points.size()) continue;
            pen.line3(hierarchy->points[edge_value.parent], hierarchy->points[edge_value.child], 255U, 255U, 255U,
                      255U, pen.mesh_px);
        }
        for (const auto& point : hierarchy->points) {
            const Vec3 c = pen.to_cam(point);
            if (c.z >= pen.line_near) pen.mark(pen.cam_point(c), 255U, pen.mesh_px);
        }
    }
}

// Runs band(row_begin, row_end) over the image rows on the machine's cores
// (every pixel belongs to exactly one band, so the result is the same as a
// single-threaded pass).
constexpr int kBandRows = 32;
template <class Band>
void for_row_bands(int height, Band&& band) {
    work::each((height + kBandRows - 1) / kBandRows,
               [&](int chunk) { band(chunk * kBandRows, std::min(height, (chunk + 1) * kBandRows)); });
}

// visit(band) for each band that the rows [low, high] touch.
template <class Visit>
void bands_of(float low, float high, int height, Visit&& visit) {
    if (!(high >= 0.0F) || !(low < static_cast<float>(height))) return;
    const int last = static_cast<int>(std::min(high, static_cast<float>(height - 1))) / kBandRows;
    for (int band = static_cast<int>(std::max(low, 0.0F)) / kBandRows; band <= last; ++band) visit(static_cast<std::size_t>(band));
}

// The room's triangles by the band of rows they touch, in their own order: a
// band looks at its own and not at every triangle of the room.
[[nodiscard]] std::vector<std::vector<std::uint32_t>> by_band(const std::vector<RoomTri>& triangles, int height) {
    std::vector<std::vector<std::uint32_t>> out(static_cast<std::size_t>((height + kBandRows - 1) / kBandRows));
    for (std::size_t i = 0U; i < triangles.size(); ++i) {
        const auto& t = triangles[i];
        bands_of(std::floor(std::min({t.a.y, t.b.y, t.c.y})), std::ceil(std::max({t.a.y, t.b.y, t.c.y})), height,
                 [&](std::size_t band) { out[band].push_back(static_cast<std::uint32_t>(i)); });
    }
    return out;
}

}  // namespace

RgbaImage render_uv_map(std::span<const Vec2> coordinates,
    std::span<const std::uint32_t> indices, int width, int height, float zoom,
    std::uint32_t texture_width, std::uint32_t texture_height) {
    auto image = make_canvas(width, height);
    ViewState view;
    view.zoom = zoom;
    draw_uv_layout(coordinates, indices, view, &image, texture_width, texture_height);
    return image;
}

RgbaImage render_uv_map_export(std::span<const Vec2> coordinates,
    std::span<const std::uint32_t> indices, int width, int height,
    std::uint32_t texture_width, std::uint32_t texture_height) {
    auto image = make_canvas(width, height);
    draw_uv_layout(coordinates, indices, ViewState{}, &image, texture_width, texture_height, true);
    return image;
}

namespace {

RgbaImage render_view_software(const Mesh& mesh, int width, int height,
                               const ViewState& view,
                               const HierarchyOverlay* hierarchy,
                               const std::vector<std::uint32_t>* triangle_texture_slots,
                               const std::vector<ImagePreview>* textures) {
    auto image = make_canvas(width, height, view.background);
    if (mesh.vertices.empty() || mesh.indices.size() < 3U) return image;

    if (view.uv_layout) {
        if (mesh.has_uv0()) draw_uv_layout(mesh.uv0, mesh.indices, view, &image);
        return image;
    }

    // Previously this projected with a constant screen-space scale regardless
    // of depth (r.x * scale, no divide by z) -- a parallel/orthographic
    // projection, not perspective at all, which reads as flattened or
    // inverted-depth ("reverse perspective") compared to a normal camera.
    // compute_camera_frame's camera_distance pushes a real camera back from
    // the model center; project_in_frame's divide by z_cam is the actual
    // perspective divide that was missing.
    const auto frame = view_frame(mesh, view, image.width, image.height);
    const float zoom = std::clamp(view.zoom, 0.05F, 64.0F);
    const float radius = frame.radius;

    const Turn turn{view.yaw_radians, view.pitch_radians};
    const auto project = [&](const Vec3& world) -> P2 {
        return project_in_frame(frame, world, turn, zoom,
                                image.width, image.height);
    };

    OverlayPen pen{image, frame, view};
    const int mesh_px = pen.mesh_px;
    const auto line3 = [&pen](const Vec3& a, const Vec3& b, std::uint8_t r, std::uint8_t g, std::uint8_t bl,
                              std::uint8_t alpha, int line_px, const std::uint8_t* cap_background = nullptr) {
        pen.line3(a, b, r, g, bl, alpha, line_px, cap_background);
    };

    std::vector<P2> p(mesh.vertices.size());
    work::ranges(p.size(), kLeastVertices, [&](std::size_t begin, std::size_t end) {
        for (std::size_t v = begin; v < end; ++v) p[v] = project(mesh.vertices[v]);
    });

    const bool textured = textures != nullptr && triangle_texture_slots != nullptr &&
        mesh.has_uv0() && mesh.indices.size() % 3U == 0U &&
        triangle_texture_slots->size() == mesh.indices.size() / 3U;

    std::vector<float> depth(
        static_cast<std::size_t>(image.width * image.height),
        std::numeric_limits<float>::infinity());

    // Fills the rows [row_begin, row_end) of one projected triangle; `pixel`
    // gets (x, y, depth index, z).
    const auto fill = [&image](const P2& a, const P2& b, const P2& c, int row_begin, int row_end, auto&& pixel) {
        const float area = edge(a, b, c.x, c.y);
        if (std::fabs(area) < 1.0e-6F) return;
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
        const int y0 = std::max(row_begin, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
        const int x1 = std::min(image.width - 1,
                                static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
        const int y1 = std::min(row_end - 1,
                                static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const float px = static_cast<float>(x) + 0.5F;
                const float py = static_cast<float>(y) + 0.5F;
                const float w0 = edge(b, c, px, py) / area;
                const float w1 = edge(c, a, px, py) / area;
                const float w2 = edge(a, b, px, py) / area;
                if (w0 < 0.0F || w1 < 0.0F || w2 < 0.0F) continue;
                pixel(x, y, static_cast<std::size_t>(y * image.width + x),
                      w0 * a.z + w1 * b.z + w2 * c.z);
            }
        }
    };

    // Everything per frame is prepared once; the row bands only rasterise.
    const bool room = view.room_mesh != nullptr && !view.wireframe &&
        view.room_mesh->indices.size() >= 3U;
    RoomFrame room_frame;
    if (room) room_frame = prepare_room(view, frame, zoom, image.width, image.height);
    const bool smooth_room = !view.fast_preview;
    const float cd = frame.camera_distance;

    const bool floor = view.floor && !view.wireframe;
    P2 floor_quad[4]{};
    if (floor && !room) {
        const float half = radius * 1.4F;
        const Vec3 corners[4] = {
            {frame.center.x - half, view.floor_y, frame.center.z - half},
            {frame.center.x + half, view.floor_y, frame.center.z - half},
            {frame.center.x + half, view.floor_y, frame.center.z + half},
            {frame.center.x - half, view.floor_y, frame.center.z + half},
        };
        for (int k = 0; k < 4; ++k) floor_quad[k] = project(corners[k]);
    }
    const auto floor_pixel = [&](int x, int y, std::size_t pi, float z) {
        if (z >= depth[pi]) return;
        depth[pi] = z;
        put_rgba(image, x, y, 64U, 67U, 76U, 255U);
    };

    std::vector<P2> shadow;
    std::vector<std::uint8_t> shadowed;
    if (floor && view.floor_shadow.size() >= 3U) {
        shadow.reserve(view.floor_shadow.size());
        for (const auto& point : view.floor_shadow) shadow.push_back(project(point));
        shadowed.assign(depth.size(), 0U);
    }
    const float shadow_tolerance = radius * 0.01F;
    const auto shadow_pixel = [&](int, int, std::size_t pi, float z) {
        // Darken each floor pixel once where the footprint lands and the floor
        // is what the camera sees there (the model in front keeps its colour).
        if (shadowed[pi] != 0U || z > depth[pi] + shadow_tolerance) return;
        shadowed[pi] = 1U;
        const auto o = pi * 4U;
        for (std::size_t k = 0U; k < 3U; ++k) {
            image.pixels[o + k] = static_cast<std::uint8_t>(image.pixels[o + k] * 45U / 100U);
        }
    };

    const auto lights = view.wireframe || view.unlit ? std::vector<float>{}
                                       : vertex_light(mesh, view.yaw_radians, view.pitch_radians, radius);
    // The stage's lights instead of the camera's (128 = 1), where the GPU's
    // model shader uses them: textured surfaces that are lit at all.
    std::vector<std::array<float, 3>> stage_light;
    if (!lights.empty() && !mesh.vertices.empty()) {
        Vec3 lo = mesh.vertices[0], hi = lo;
        for (const auto& v : mesh.vertices) {
            lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
            hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
        }
        if (const auto rig = stage_model_rig(view, {(lo.x + hi.x) * 0.5F, (lo.y + hi.y) * 0.5F, (lo.z + hi.z) * 0.5F})) {
            const auto shared_normals = vertex_normals(mesh, radius);
            const auto& normals = *shared_normals;
            stage_light.reserve(normals.size());
            for (const auto& n : normals) {
                auto c = game_lights::model_light(*rig, {n.x, n.y, n.z});
                for (auto& v : c) v = std::clamp(v / 128.0F, 0.0F, 2.0F);
                stage_light.push_back(c);
            }
        }
    }
    const bool colored = mesh.has_color0();
    const bool smooth_model = view.smooth_textures && !view.fast_preview;

    std::vector<EffectQuad> effect_quads;
    if (!view.wireframe) effect_quads = build_effect_quads(view, project, image.height);

    // A camera inside the scene (a fly camera, a cutscene shot over a
    // shoulder) has model geometry at and behind it: triangles are clipped at
    // the near plane in camera space (the GPU pass clips at the same plane),
    // never projected through a clamped divide across the picture.
    const float model_near = near_plane(view, frame);
    const auto behind_near = [&](const P2& q) { return q.z + cd < model_near; };
    const float focal = zoom * frame.focal_px;
    const float half_w = static_cast<float>(image.width) * 0.5F + frame.principal_x;
    const float half_h = static_cast<float>(image.height) * 0.5F + frame.principal_y;

    // One vertex of a drawn triangle: camera space, screen, and what is
    // interpolated across it.
    struct ModelVertex {
        Vec3 cam{};
        P2 s{};
        float u{}, v{};
        std::array<float, 4> color{};
        float light{};
        std::array<float, 3> stage{};
    };
    const auto model_vertex = [&](std::uint32_t i) {
        ModelVertex out;
        const auto& w = mesh.vertices[i];
        const Vec3 local{w.x - frame.center.x, w.y - frame.center.y, w.z - frame.center.z};
        const auto r = rotate(local, turn);
        out.cam = roll_camera(frame, r.x - frame.pan_x, r.y - frame.pan_y, r.z + cd);
        out.s = p[i];
        if (mesh.has_uv0()) {
            out.u = mesh.uv0[i].u;
            out.v = mesh.uv0[i].v;
        }
        if (colored) {
            for (std::size_t k = 0; k < 4; ++k) out.color[k] = mesh.color0[i][k];
        }
        if (!lights.empty()) out.light = lights[i];
        if (!stage_light.empty()) out.stage = stage_light[i];
        return out;
    };
    const auto lerp_vertex = [&](const ModelVertex& a, const ModelVertex& b, float t) {
        ModelVertex out;
        out.cam = {a.cam.x + (b.cam.x - a.cam.x) * t, a.cam.y + (b.cam.y - a.cam.y) * t,
                   a.cam.z + (b.cam.z - a.cam.z) * t};
        const float iz = 1.0F / out.cam.z;
        out.s = {half_w + focal * out.cam.x * iz, half_h - focal * out.cam.y * iz, out.cam.z - cd};
        out.u = a.u + (b.u - a.u) * t;
        out.v = a.v + (b.v - a.v) * t;
        for (std::size_t k = 0; k < 4; ++k) out.color[k] = a.color[k] + (b.color[k] - a.color[k]) * t;
        out.light = a.light + (b.light - a.light) * t;
        for (std::size_t k = 0; k < 3; ++k) out.stage[k] = a.stage[k] + (b.stage[k] - a.stage[k]) * t;
        return out;
    };

    // The model's triangles inside rows [row_begin, row_end).
    // Every vertex once, and the triangles by the band of rows they touch.
    std::vector<ModelVertex> posed(view.wireframe ? 0U : mesh.vertices.size());
    work::ranges(posed.size(), kLeastVertices / 2U, [&](std::size_t begin, std::size_t end) {
        for (std::size_t v = begin; v < end; ++v) posed[v] = model_vertex(static_cast<std::uint32_t>(v));
    });
    std::vector<std::vector<std::uint32_t>> model_rows(static_cast<std::size_t>((image.height + kBandRows - 1) / kBandRows));
    for (std::size_t t = 0U; !view.wireframe && t + 2U < mesh.indices.size(); t += 3U) {
        const auto ia = mesh.indices[t], ib = mesh.indices[t + 1U], ic = mesh.indices[t + 2U];
        if (ia >= p.size() || ib >= p.size() || ic >= p.size()) continue;
        float low = 0.0F, high = static_cast<float>(image.height);
        // One that reaches the near plane is cut there: it can be in any row.
        if (!behind_near(p[ia]) && !behind_near(p[ib]) && !behind_near(p[ic])) {
            low = std::floor(std::min({p[ia].y, p[ib].y, p[ic].y}));
            high = std::ceil(std::max({p[ia].y, p[ib].y, p[ic].y}));
        }
        bands_of(low, high, image.height, [&](std::size_t band) { model_rows[band].push_back(static_cast<std::uint32_t>(t)); });
    }
    const auto model_band = [&](int row_begin, int row_end) {
        for (const std::size_t t : model_rows[static_cast<std::size_t>(row_begin / kBandRows)]) {
            const auto ia = mesh.indices[t + 0U];
            const auto ib = mesh.indices[t + 1U];
            const auto ic = mesh.indices[t + 2U];
            if (ia >= p.size() || ib >= p.size() || ic >= p.size()) continue;
            const bool ba = behind_near(p[ia]), bb = behind_near(p[ib]), bc = behind_near(p[ic]);
            if (ba && bb && bc) continue;
            {
                const P2 a = p[ia], b = p[ib], c = p[ic];
                if (!ba && !bb && !bc) {
                    const int y0 = std::max(row_begin, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
                    const int y1 = std::min(row_end - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
                    if (y0 > y1) continue;
                }
            }

            const std::uint8_t blend_mode = mesh.has_blend0() ? game_material::material_blend(mesh.blend0[ia]) : 0U;
            const ImagePreview* texture = nullptr;
            if (textured) {
                const auto slot = (*triangle_texture_slots)[t / 3U];
                if (slot != kNoTextureSlot && slot < textures->size() &&
                    (*textures)[slot].available()) {
                    texture = &(*textures)[slot];
                }
            }
            // No texture of its own: the neutral texture (neutral_texture.h).
            bool neutral = false;
            if (texture == nullptr && view.fallback_texture != nullptr && view.fallback_texture->available()) {
                texture = view.fallback_texture;
                neutral = true;
            }
            // Gouraud light: full range on the neutral texture, milder on real
            // textures (their shading is painted in); none on prelit COLOR0 or
            // additive / subtractive effects.
            // Vertex colours count only on effect models (as on the GPU).
            const bool tri_colored =
                colored && (!mesh.has_blend0() || game_material::material_effect_model(mesh.blend0[ia]));
            const bool lit = !lights.empty() && (neutral || (!tri_colored && blend_mode != 2U && blend_mode != 3U));
            const float lbase = neutral ? 0.45F : 0.72F;
            const float lgain = neutral ? 0.85F : 0.42F;

            // The triangle, clipped at the near plane when it reaches it.
            ModelVertex poly[4];
            int count = 0;
            {
                const ModelVertex in[3] = {posed[ia], posed[ib], posed[ic]};
                for (int k = 0; k < 3; ++k) {
                    const auto& a = in[k];
                    const auto& b = in[(k + 1) % 3];
                    const bool ina = a.cam.z >= model_near, inb = b.cam.z >= model_near;
                    if (ina) poly[count++] = a;
                    if (ina != inb && count < 4) {
                        poly[count++] = lerp_vertex(a, b, (model_near - a.cam.z) / (b.cam.z - a.cam.z));
                    }
                }
            }

            for (int fan = 1; fan + 1 < count; ++fan) {
                const ModelVertex& A = poly[0];
                const ModelVertex& B = poly[fan];
                const ModelVertex& C = poly[fan + 1];
                const P2 a = A.s, b = B.s, c = C.s;
                const int y0 = std::max(row_begin, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
                const int y1 = std::min(row_end - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
                if (y0 > y1) continue;
                const float area = edge(a, b, c.x, c.y);
                if (std::fabs(area) < 1.0e-6F) continue;
                const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
                const int x1 = std::min(image.width - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));

                // Where a row meets the triangle, with room to spare: the test
                // of each pixel below stays the exact one.
                const auto reach = [&](const P2& from, const P2& to, float py, float* lo, float* hi) {
                    const float rise = (to.y - from.y) / area;
                    if (std::fabs(rise) < 1.0e-6F) return;
                    const float at = from.x + (py - from.y) * ((to.x - from.x) / (to.y - from.y));
                    if (rise > 0.0F) *lo = std::max(*lo, at - 2.0F - std::fabs(at) * 1.0e-4F);
                    else *hi = std::min(*hi, at + 2.0F + std::fabs(at) * 1.0e-4F);
                };
                for (int y = y0; y <= y1; ++y) {
                    const float py = static_cast<float>(y) + 0.5F;
                    float lo = static_cast<float>(x0), hi = static_cast<float>(x1);
                    reach(b, c, py, &lo, &hi);
                    reach(c, a, py, &lo, &hi);
                    reach(a, b, py, &lo, &hi);
                    if (!(lo <= hi)) continue;
                    for (int x = static_cast<int>(lo), end = static_cast<int>(hi); x <= end; ++x) {
                        const float px = static_cast<float>(x) + 0.5F;
                        const float w0 = edge(b, c, px, py) / area;
                        const float w1 = edge(c, a, px, py) / area;
                        const float w2 = edge(a, b, px, py) / area;
                        if (w0 < 0.0F || w1 < 0.0F || w2 < 0.0F) continue;
                        const float z = w0 * a.z + w1 * b.z + w2 * c.z;
                        const auto pi = static_cast<std::size_t>(y * image.width + x);
                        if (z >= depth[pi]) continue;

                        if (texture != nullptr) {
                            const float u = w0 * A.u + w1 * B.u + w2 * C.u;
                            const float v = w0 * A.v + w1 * B.v + w2 * C.v;
                            std::uint8_t tr = 0U, tg = 0U, tb = 0U, ta = 0U;
                            bool sampled = false;
                            if (smooth_model) {
                                int texel[4];
                                if (sample_bilinear_fast(*texture, u, v, texel)) {
                                    tr = static_cast<std::uint8_t>(texel[0]);
                                    tg = static_cast<std::uint8_t>(texel[1]);
                                    tb = static_cast<std::uint8_t>(texel[2]);
                                    ta = static_cast<std::uint8_t>(texel[3]);
                                    sampled = true;
                                }
                            } else {
                                sampled = sample_texture(*texture, u, v, &tr, &tg, &tb, &ta);
                            }
                            if (sampled) {
                                if (tri_colored) {
                                    // PS2 modulate: texel x vertex colour / 0x80.
                                    const auto mod = [&](std::uint8_t t8, std::size_t k) {
                                        const float vc = w0 * A.color[k] + w1 * B.color[k] + w2 * C.color[k];
                                        return static_cast<std::uint8_t>(
                                            std::clamp(static_cast<int>(t8 * vc / 128.0F), 0, 255));
                                    };
                                    tr = mod(tr, 0U);
                                    tg = mod(tg, 1U);
                                    tb = mod(tb, 2U);
                                    ta = mod(ta, 3U);
                                }
                                if (!stage_light.empty() && !neutral && blend_mode != 2U && blend_mode != 3U) {
                                    const auto under = [&](std::uint8_t c8, std::size_t k) {
                                        const float light = w0 * A.stage[k] + w1 * B.stage[k] + w2 * C.stage[k];
                                        return static_cast<std::uint8_t>(std::clamp(static_cast<int>(static_cast<float>(c8) * light), 0, 255));
                                    };
                                    tr = under(tr, 0U);
                                    tg = under(tg, 1U);
                                    tb = under(tb, 2U);
                                } else if (lit) {
                                    const float light = lbase + lgain * (w0 * A.light + w1 * B.light + w2 * C.light);
                                    const auto shade = [light](std::uint8_t c8) {
                                        return static_cast<std::uint8_t>(
                                            std::clamp(static_cast<int>(static_cast<float>(c8) * light), 0, 255));
                                    };
                                    tr = shade(tr);
                                    tg = shade(tg);
                                    tb = shade(tb);
                                }
                                if (ta == 0U) continue;
                                if (blend_mode == 2U || blend_mode == 3U) {
                                    // Additive / subtractive effects do not occlude.
                                    blend_rgba(image, x, y, tr, tg, tb, ta, blend_mode);
                                    continue;
                                }
                                depth[pi] = z;
                                put_rgba(image, x, y, tr, tg, tb, ta);
                                continue;
                            }
                        }

                        depth[pi] = z;
                        const float zn = 0.5F + 0.5F * std::tanh(-z / radius);
                        const auto shade = static_cast<std::uint8_t>(145.0F + 80.0F * zn);
                        put_pixel(image, x, y, shade);
                    }
                }
            }
        }
    };

    if (view.wireframe) {
        // The room's meshes (a stage scene, or the room around a model).
        if (view.room_mesh != nullptr) {
            const Mesh& rm = *view.room_mesh;
            const bool main_view = mesh.indices.size() < 3U || view.room_wire_main;
            const std::uint8_t level = main_view ? 235U : 150U;
            // The room seen around a model: its own opacity setting (0 hides the lines).
            const float backdrop = std::clamp(view.room_wire_opacity, 0.0F, 1.0F);
            const std::uint8_t alpha = static_cast<std::uint8_t>(main_view ? 190.0F : 255.0F * backdrop);
            static constexpr std::uint8_t kBackdrops[4][3] = {{18U, 18U, 22U}, {72U, 74U, 80U}, {196U, 198U, 204U}, {0U, 0U, 0U}};
            const std::uint8_t* backdrop_rgb = main_view ? nullptr : kBackdrops[view.background & 3U];
            for (std::size_t t = 0U; alpha > 0U && t + 2U < rm.indices.size(); t += 3U) {
                const auto ia = rm.indices[t], ib = rm.indices[t + 1U], ic = rm.indices[t + 2U];
                if (ia >= rm.vertices.size() || ib >= rm.vertices.size() || ic >= rm.vertices.size()) continue;
                const Vec3 a = room_place(view, rm.vertices[ia]);
                const Vec3 b = room_place(view, rm.vertices[ib]);
                const Vec3 c = room_place(view, rm.vertices[ic]);
                line3(a, b, level, level, 255U, alpha, mesh_px, backdrop_rgb);
                line3(b, c, level, level, 255U, alpha, mesh_px, backdrop_rgb);
                line3(c, a, level, level, 255U, alpha, mesh_px, backdrop_rgb);
            }
        }
        for (std::size_t t = 0U; t + 2U < mesh.indices.size(); t += 3U) {
            const auto ia = mesh.indices[t + 0U];
            const auto ib = mesh.indices[t + 1U];
            const auto ic = mesh.indices[t + 2U];
            if (ia >= p.size() || ib >= p.size() || ic >= p.size()) continue;
            if (behind_near(p[ia]) || behind_near(p[ib]) || behind_near(p[ic])) continue;
            line_clip(image, p[ia], p[ib], 235U, 235U, 245U, 255U, mesh_px);
            line_clip(image, p[ib], p[ic], 235U, 235U, 245U, 255U, mesh_px);
            line_clip(image, p[ic], p[ia], 235U, 235U, 245U, 255U, mesh_px);
        }
    } else {
        // Per band: opaque room (front to back), floor, model, soft room
        // texels (back to front), then the shadow footprint.
        const auto opaque_rows = by_band(room_frame.opaque, image.height), soft_rows = by_band(room_frame.translucent, image.height);
        std::vector<RoomCell> cells(room ? static_cast<std::size_t>(image.height) * static_cast<std::size_t>((image.width + kCell - 1) / kCell) : 0U);
        for_row_bands(image.height, [&](int row_begin, int row_end) {
            const auto band = static_cast<std::size_t>(row_begin / kBandRows);
            if (!opaque_rows[band].empty()) {
                // Kept by the thread from band to band.
                static thread_local RoomFront kept;
                RoomFront& front = kept;
                const auto across = static_cast<std::size_t>(image.width);
                front.first = static_cast<std::size_t>(row_begin) * across;
                front.triangle.assign(static_cast<std::size_t>(row_end - row_begin) * across, RoomFront::kNone);
                front.place.resize(front.triangle.size());
                for (const auto i : opaque_rows[band]) {
                    raster_room(room_frame.opaque[i], false, smooth_room, cd, row_begin, row_end, image, depth, cells, &front, i);
                }
                paint_front(front, room_frame.opaque, smooth_room, image);
            }
            if (floor && !room) {
                fill(floor_quad[0], floor_quad[1], floor_quad[2], row_begin, row_end, floor_pixel);
                fill(floor_quad[0], floor_quad[2], floor_quad[3], row_begin, row_end, floor_pixel);
            }
            model_band(row_begin, row_end);
            // The model and the floor are in the depth now: the cells start anew.
            if (!soft_rows[band].empty()) {
                const auto across = static_cast<std::size_t>((image.width + kCell - 1) / kCell);
                std::fill(cells.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(row_begin) * across),
                          cells.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(row_end) * across), RoomCell{});
            }
            for (const auto i : soft_rows[band]) {
                raster_room(room_frame.translucent[i], true, smooth_room, cd, row_begin, row_end, image, depth, cells);
            }
            for (std::size_t t = 0U; t + 2U < shadow.size(); t += 3U) {
                fill(shadow[t], shadow[t + 1U], shadow[t + 2U], row_begin, row_end, shadow_pixel);
            }
            if (view.fog.enabled) apply_fog(view.fog, cd, depth, row_begin, row_end, image);
            for (const auto& quad : effect_quads) {
                raster_effect_triangle(quad.vertices[0], quad.vertices[1], quad.vertices[2],
                                       quad.texture, !view.fast_preview, quad.additive,
                                       row_begin, row_end, image, depth);
                raster_effect_triangle(quad.vertices[0], quad.vertices[2], quad.vertices[3],
                                       quad.texture, !view.fast_preview, quad.additive,
                                       row_begin, row_end, image, depth);
            }
        });
        if (view.depth_out != nullptr) {
            // Depths are camera distances less cd.
            *view.depth_out = depth;
            for (auto& z : *view.depth_out) {
                if (std::isfinite(z)) z += cd;
            }
        }
    }

    draw_overlays(pen, hierarchy);
    return image;
}

// ---- GPU frame (view_gpu.h) ------------------------------------------------
//
// The same decisions as render_view_software, written down for a GPU backend
// instead of rasterised here.

std::atomic<GpuViewBackend*> g_gpu_backend{nullptr};
std::atomic<bool> g_gpu_enabled{true};
std::atomic<bool> g_gpu_present{true};
std::atomic<bool> g_nr_shaders{true};

std::atomic<std::uint64_t> g_presented_frames{0U};
std::mutex g_shader_stats_mutex;
GpuShaderStats g_shader_stats;

// The NR shaders' fog and light for the frame (GpuViewFrame::Nr). Their
// fog has one colour: the far one when the near end has no fog (its colour
// then hardly shows); a fog that changes colour otherwise keeps the Reader's
// shaders.
GpuViewFrame::Nr nr_frame(const ViewState& view, float camera_distance, const Vec3& model_centre) {
    GpuViewFrame::Nr out;
    out.enabled = nr_shaders_enabled();
    const Vec3 l = model_light_direction(view.yaw_radians, view.pitch_radians);
    out.light_direction = {l.x, l.y, l.z};
    if (const auto rig = out.enabled ? stage_model_rig(view, model_centre) : std::nullopt) {
        for (int i = 0; i < rig->count; ++i)
            for (std::size_t c = 0U; c < 3U; ++c) {
                const auto k = static_cast<std::size_t>(i);
                out.model_light_directions[k * 3U + c] = rig->direction[k][c];
                out.model_light_colours[k * 3U + c] = rig->colour[k][c];
            }
        out.model_light_count = rig->count;
        out.model_light_ambient = rig->ambient;
        out.model_rig = true;
    }
    const auto& f = view.fog;
    if (!out.enabled || !f.enabled) return out;
    const float start = f.start, end = f.end;
    if ((f.near_colour != f.far_colour && f.near_alpha > 0.0F) || !(start > 1.0e-3F) || !(end - start > 1.0e-3F)) {
        out.enabled = false;
        return out;
    }
    // Through amount 1 - alpha at the start and at the end.
    const float at_start = 1.0F - std::clamp(f.near_alpha, 0.0F, 1.0F);
    const float at_end = 1.0F - std::clamp(f.far_alpha, 0.0F, 1.0F);
    const float y = (at_start - at_end) / (1.0F / start - 1.0F / end);
    out.fog = true;
    out.fog_colour = {f.far_colour[0] / 255.0F, f.far_colour[1] / 255.0F, f.far_colour[2] / 255.0F};
    out.fog_coeffs = {at_start - y / start, y};
    out.model_fog = std::clamp(out.fog_coeffs[0] + out.fog_coeffs[1] / std::max(camera_distance, 1.0e-3F), 0.0F, 1.0F);
    return out;
}

// A cutscene's fade laid over the picture (ViewState::fade).
void lay_fade(const ViewState& view, RgbaImage* image) {
    const float amount = view.fade[3];
    if (!(amount > 0.0F)) return;
    const float keep = 1.0F - amount;
    for (std::size_t i = 0; i + 3U < image->pixels.size(); i += 4U) {
        for (std::size_t c = 0; c < 3U; ++c) {
            image->pixels[i + c] = static_cast<std::uint8_t>(
                std::clamp(image->pixels[i + c] * keep + view.fade[c] * amount + 0.5F, 0.0F, 255.0F));
        }
    }
}

// The wireframe view on the GPU: the room's triangle edges (dimmer around a
// model, with its own opacity), then the model's, as the CPU draws them.
void draw_wireframe(const OverlayPen& pen, const Mesh& mesh, const ViewState& view) {
    if (view.room_mesh != nullptr) {
        const Mesh& rm = *view.room_mesh;
        const bool main_view = mesh.indices.size() < 3U || view.room_wire_main;
        const std::uint8_t level = main_view ? 235U : 150U;
        const float backdrop = std::clamp(view.room_wire_opacity, 0.0F, 1.0F);
        const auto alpha = static_cast<std::uint8_t>(main_view ? 190.0F : 255.0F * backdrop);
        for (std::size_t t = 0U; alpha > 0U && t + 2U < rm.indices.size(); t += 3U) {
            const auto ia = rm.indices[t], ib = rm.indices[t + 1U], ic = rm.indices[t + 2U];
            if (ia >= rm.vertices.size() || ib >= rm.vertices.size() || ic >= rm.vertices.size()) continue;
            const Vec3 a = room_place(view, rm.vertices[ia]);
            const Vec3 b = room_place(view, rm.vertices[ib]);
            const Vec3 c = room_place(view, rm.vertices[ic]);
            pen.line3(a, b, level, level, 255U, alpha, pen.mesh_px);
            pen.line3(b, c, level, level, 255U, alpha, pen.mesh_px);
            pen.line3(c, a, level, level, 255U, alpha, pen.mesh_px);
        }
    }
    const auto n = mesh.vertices.size();
    for (std::size_t t = 0U; t + 2U < mesh.indices.size(); t += 3U) {
        const auto ia = mesh.indices[t], ib = mesh.indices[t + 1U], ic = mesh.indices[t + 2U];
        if (ia >= n || ib >= n || ic >= n) continue;
        pen.line3(mesh.vertices[ia], mesh.vertices[ib], 235U, 235U, 245U, 255U, pen.mesh_px);
        pen.line3(mesh.vertices[ib], mesh.vertices[ic], 235U, 235U, 245U, 255U, pen.mesh_px);
        pen.line3(mesh.vertices[ic], mesh.vertices[ia], 235U, 235U, 245U, 255U, pen.mesh_px);
    }
}

// Whether anything is drawn over the frame (draw_overlays).
bool has_overlays(const ViewState& view, const HierarchyOverlay* hierarchy) {
    return view.overlay_lines.size() >= 2U || view.room_collision_lines.size() >= 2U || !view.marker_lines.empty() ||
           !view.marker_labels.empty() || (hierarchy != nullptr && hierarchy->available());
}
std::atomic<int> g_gpu_msaa{GpuViewOptions{}.msaa_samples};
std::atomic<bool> g_gpu_mipmaps{GpuViewOptions{}.mipmaps};
std::atomic<int> g_gpu_anisotropy{GpuViewOptions{}.anisotropy};
std::atomic<int> g_gpu_shading{GpuViewOptions{}.shading};
std::atomic<std::uint64_t> g_gpu_frames{0U};
std::atomic<std::uint64_t> g_cpu_frames{0U};
std::atomic<std::uint64_t> g_gpu_failures{0U};

// Camera rotation of rotate() as a matrix (rows), mirror included.
std::array<float, 9> camera_rotation(float yaw, float pitch) {
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    return {-cy, 0.0F, sy, -sp * sy, cp, -sp * cy, cp * sy, sp, cp * cy};
}

// Column-major world -> camera matrix: c = R * (L * p + l - centre) + (-pan, cd),
// with L / l the room placement (identity for the model).
std::array<float, 16> camera_matrix(const CameraFrame& frame, const ViewState& view, bool room) {
    const auto r = camera_rotation(view.yaw_radians, view.pitch_radians);
    std::array<float, 9> l{1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    Vec3 lt{};
    if (room) {
        const float c = std::cos(view.room_yaw), s = std::sin(view.room_yaw);
        l = {c, 0.0F, s, 0.0F, 1.0F, 0.0F, -s, 0.0F, c};
        const Vec3& pv = view.room_pivot;
        lt = {-(c * pv.x + s * pv.z) + pv.x + view.room_offset.x, view.room_offset.y,
              -(-s * pv.x + c * pv.z) + pv.z + view.room_offset.z};
    }
    std::array<float, 16> m{};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            float sum = 0.0F;
            for (int k = 0; k < 3; ++k) sum += r[row * 3 + k] * l[k * 3 + col];
            m[col * 4 + row] = sum;
        }
    }
    const Vec3 d{lt.x - frame.center.x, lt.y - frame.center.y, lt.z - frame.center.z};
    const float shift[3] = {-frame.pan_x, -frame.pan_y, frame.camera_distance};
    for (int row = 0; row < 3; ++row) {
        m[12 + row] = r[row * 3 + 0] * d.x + r[row * 3 + 1] * d.y + r[row * 3 + 2] * d.z + shift[row];
    }
    m[15] = 1.0F;
    // The roll turns camera x and y (rows 0 and 1 of every column).
    for (int col = 0; col < 4; ++col) {
        const float x = m[col * 4];
        const float y = m[col * 4 + 1];
        m[col * 4] = frame.roll_cos * x - frame.roll_sin * y;
        m[col * 4 + 1] = frame.roll_sin * x + frame.roll_cos * y;
    }
    return m;
}

[[nodiscard]] float camera_z(const std::array<float, 16>& m, const Vec3& p) noexcept {
    return m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14];
}

// The model's triangles grouped by texture and blend, one vertex per corner.
GpuGeometry build_model_geometry(const Mesh& mesh, const ViewState& view,
                                 const std::vector<std::uint32_t>* triangle_texture_slots,
                                 const std::vector<ImagePreview>* textures, float radius) {
    GpuGeometry out;
    const bool textured = textures != nullptr && triangle_texture_slots != nullptr && mesh.has_uv0() &&
        mesh.indices.size() % 3U == 0U && triangle_texture_slots->size() == mesh.indices.size() / 3U;
    // Normals for the NR model shaders, which light the vertices
    // themselves: a vertex without one gets the light's direction at the
    // length that gives it the same light.
    static const std::vector<Vec3> no_normals;
    const auto shared_normals = view.unlit ? nullptr : vertex_normals(mesh, radius);
    const auto& normals = shared_normals != nullptr ? *shared_normals : no_normals;
    const auto lights = view.unlit ? std::vector<float>{} : vertex_light(normals, view.yaw_radians, view.pitch_radians);
    const Vec3 light_direction = model_light_direction(view.yaw_radians, view.pitch_radians);
    const Vec3 normal_less{light_direction.x * kNormalLessLight, light_direction.y * kNormalLessLight,
                           light_direction.z * kNormalLessLight};
    const bool colored = mesh.has_color0();
    const bool uv = mesh.has_uv0();
    const auto n = mesh.vertices.size();

    struct Bucket final {
        GpuBatch batch;
        std::vector<std::uint32_t> triangles;  // first index of each triangle
    };
    std::vector<Bucket> buckets;
    std::size_t last = 0U;
    for (std::size_t t = 0U; t + 2U < mesh.indices.size(); t += 3U) {
        const auto ia = mesh.indices[t];
        if (ia >= n || mesh.indices[t + 1U] >= n || mesh.indices[t + 2U] >= n) continue;
        const std::uint8_t material = mesh.has_blend0() ? mesh.blend0[ia] : 0U;
        const std::uint8_t blend_mode = game_material::material_blend(material);
        const ImagePreview* texture = nullptr;
        if (textured) {
            const auto slot = (*triangle_texture_slots)[t / 3U];
            if (slot != kNoTextureSlot && slot < textures->size() && (*textures)[slot].available()) {
                texture = &(*textures)[slot];
            }
        }
        bool neutral = false;
        if (texture == nullptr && view.fallback_texture != nullptr && view.fallback_texture->available()) {
            texture = view.fallback_texture;
            neutral = true;
        }
        // Vertex colours count only on effect models (EFM); a MOD part of a
        // composite that has them elsewhere is drawn and lit as a model.
        const bool tri_colored =
            colored && (!mesh.has_blend0() || game_material::material_effect_model(material));
        const bool lit = !lights.empty() && (neutral || (!tri_colored && blend_mode != 2U && blend_mode != 3U));
        GpuBatch key;
        key.texture = texture;
        key.kind = texture == nullptr ? GpuBatchKind::model
            : blend_mode == 2U       ? GpuBatchKind::model_additive
            : blend_mode == 3U       ? GpuBatchKind::model_subtractive
                                     : GpuBatchKind::model;
        key.colored = tri_colored && texture != nullptr;
        key.light_base = lit ? (neutral ? 0.45F : 0.72F) : 1.0F;
        key.light_gain = lit ? (neutral ? 0.85F : 0.42F) : 0.0F;
        key.nearest = game_material::material_nearest(material);
        key.part_alpha = game_material::material_part_alpha(material);
        key.vertex_alpha = key.colored && game_material::material_vertex_alpha(material);
        if (mesh.has_sheen0()) key.sheen = mesh.sheen0[ia];
        // The vertex-alpha shaders have no A1 variant (0x140044310).
        key.punch_through = game_material::material_punch_through(material) && !key.vertex_alpha;
        const auto same = [&key](const GpuBatch& b) {
            return b.texture == key.texture && b.kind == key.kind && b.colored == key.colored &&
                   b.light_base == key.light_base && b.light_gain == key.light_gain && b.nearest == key.nearest &&
                   b.part_alpha == key.part_alpha && b.punch_through == key.punch_through &&
                   b.vertex_alpha == key.vertex_alpha && b.sheen == key.sheen;
        };
        if (buckets.empty() || !same(buckets[last].batch)) {
            last = buckets.size();
            for (std::size_t i = 0U; i < buckets.size(); ++i) {
                if (same(buckets[i].batch)) {
                    last = i;
                    break;
                }
            }
            if (last == buckets.size()) buckets.push_back({key, {}});
        }
        buckets[last].triangles.push_back(static_cast<std::uint32_t>(t));
    }
    // Opaque batches first, additive / subtractive ones after them (they
    // never hide anything, so drawing them last keeps them visible).
    std::stable_partition(buckets.begin(), buckets.end(),
                          [](const Bucket& b) { return b.batch.kind == GpuBatchKind::model; });
    std::size_t total = 0U;
    for (const auto& b : buckets) total += b.triangles.size() * 3U;
    out.vertices.resize(total);
    std::size_t first = 0U;
    for (auto& b : buckets) {
        b.batch.first = static_cast<std::uint32_t>(first);
        b.batch.count = static_cast<std::uint32_t>(b.triangles.size() * 3U);
        work::ranges(b.triangles.size(), kLeastVertices, [&](std::size_t begin, std::size_t end) {
            for (std::size_t n_th = begin; n_th < end; ++n_th) {
                for (std::size_t k = 0U; k < 3U; ++k) {
                    const auto i = mesh.indices[b.triangles[n_th] + k];
                    GpuVertex& v = out.vertices[first + n_th * 3U + k];
                    v.x = mesh.vertices[i].x;
                    v.y = mesh.vertices[i].y;
                    v.z = mesh.vertices[i].z;
                    if (uv) {
                        v.u = mesh.uv0[i].u;
                        v.v = mesh.uv0[i].v;
                    }
                    if (colored) v.rgba = mesh.color0[i];
                    v.light = lights.empty() ? 0.0F : lights[i];
                    if (!normals.empty()) {
                        const auto& nm = normals[i];
                        const bool none = nm.x == 0.0F && nm.y == 0.0F && nm.z == 0.0F;
                        v.nx = none ? normal_less.x : nm.x;
                        v.ny = none ? normal_less.y : nm.y;
                        v.nz = none ? normal_less.z : nm.z;
                    }
                }
            }
        });
        first += b.triangles.size() * 3U;
        out.batches.push_back(b.batch);
    }
    return out;
}

// The room's triangles grouped by texture, blend and pass (prepare_room's
// rules); built once per room and cached by the backend.
GpuGeometry build_room_geometry(const ViewState& view) {
    GpuGeometry out;
    const Mesh& rm = *view.room_mesh;
    const bool uv = rm.has_uv0();
    const bool colored = rm.has_color0();
    const auto& colours = room_colours(view);
    const bool normals = rm.has_normal0();
    const bool textured = uv && view.room_textures != nullptr && view.room_texture_slots != nullptr &&
        view.room_texture_slots->size() == rm.indices.size() / 3U;
    const auto* soft = view.room_translucent_triangles != nullptr &&
            view.room_translucent_triangles->size() == rm.indices.size() / 3U
        ? view.room_translucent_triangles
        : nullptr;
    const auto n = rm.vertices.size();

    struct Bucket final {
        GpuBatch batch;
        std::vector<std::uint32_t> triangles;
    };
    std::vector<Bucket> buckets;
    std::unordered_map<std::uint64_t, std::size_t> index;
    std::unordered_map<const ImagePreview*, std::uint32_t> texture_ids;
    for (std::size_t t = 0U; t + 2U < rm.indices.size(); t += 3U) {
        const auto i0 = rm.indices[t];
        if (i0 >= n || rm.indices[t + 1U] >= n || rm.indices[t + 2U] >= n) continue;
        const ImagePreview* texture = nullptr;
        std::uint32_t slot = kNoTextureSlot;
        if (textured) {
            slot = (*view.room_texture_slots)[t / 3U];
            if (slot != kNoTextureSlot && slot < view.room_textures->size() &&
                (*view.room_textures)[slot].available()) {
                texture = &(*view.room_textures)[slot];
            }
        }
        const bool neutral = texture == nullptr && view.fallback_texture != nullptr &&
            view.fallback_texture->available();
        if (neutral) texture = view.fallback_texture;
        GpuBatch key;
        key.texture = texture;
        key.colored = colored && !neutral;
        key.light_base = key.colored ? 1.0F : (neutral ? 0.45F : 0.7F);
        key.light_gain = key.colored ? 0.0F : (neutral ? 0.55F : 0.3F);
        key.translucent = soft != nullptr && (*soft)[t / 3U] != 0U && !neutral;
        const std::uint8_t material = rm.has_blend0() && !neutral ? rm.blend0[i0] : 0U;
        const std::uint8_t blend = game_material::material_blend(material);
        key.kind = blend == 2U ? GpuBatchKind::room_additive
            : blend == 3U      ? GpuBatchKind::room_subtractive
                               : GpuBatchKind::room;
        key.scroll_slot = textured ? slot : kNoTextureSlot;
        key.nearest = game_material::material_nearest(material);
        key.part_alpha = game_material::material_part_alpha(material);
        key.punch_through = game_material::material_punch_through(material);
        const auto [tex_it, tex_new] =
            texture_ids.try_emplace(texture, static_cast<std::uint32_t>(texture_ids.size()));
        (void)tex_new;
        const int light_class = key.colored ? 0 : (neutral ? 1 : 2);
        // Bits: texture 42.., material (nearest, alpha) 40..41, scroll slot
        // 8..39, kind 4..7, translucent 3, light class 0..1.
        const std::uint64_t k = (static_cast<std::uint64_t>(tex_it->second) << 42U) ^
            (static_cast<std::uint64_t>((material >> 4U) & 3U) << 40U) ^
            (static_cast<std::uint64_t>(key.scroll_slot) << 8U) ^
            (static_cast<std::uint64_t>(key.kind) << 4U) ^ (static_cast<std::uint64_t>(key.translucent) << 3U) ^
            static_cast<std::uint64_t>(light_class);
        const auto [it, inserted] = index.try_emplace(k, buckets.size());
        if (inserted) buckets.push_back({key, {}});
        buckets[it->second].triangles.push_back(static_cast<std::uint32_t>(t));
    }
    std::size_t total = 0U;
    for (const auto& b : buckets) total += b.triangles.size() * 3U;
    out.vertices.reserve(total);
    for (auto& b : buckets) {
        b.batch.first = static_cast<std::uint32_t>(out.vertices.size());
        for (const auto t : b.triangles) {
            Vec3 normal{};
            if (normals) {
                for (std::size_t k = 0U; k < 3U; ++k) {
                    const auto& nm = rm.normal0[rm.indices[t + k]];
                    normal.x += nm.x;
                    normal.y += nm.y;
                    normal.z += nm.z;
                }
                // Unit length, as the stage shader's facing expects (the
                // Reader's own shader normalises it anyway).
                const float length = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
                if (length > 0.0F) {
                    normal.x /= length;
                    normal.y /= length;
                    normal.z /= length;
                }
            }
            for (std::size_t k = 0U; k < 3U; ++k) {
                const auto i = rm.indices[t + k];
                GpuVertex v;
                v.x = rm.vertices[i].x;
                v.y = rm.vertices[i].y;
                v.z = rm.vertices[i].z;
                if (uv) {
                    v.u = rm.uv0[i].u;
                    v.v = rm.uv0[i].v;
                }
                if (colored) v.rgba = colours[i];
                v.nx = normal.x;
                v.ny = normal.y;
                v.nz = normal.z;
                out.vertices.push_back(v);
            }
        }
        b.batch.count = static_cast<std::uint32_t>(out.vertices.size()) - b.batch.first;
        out.batches.push_back(b.batch);
    }
    if (!rm.vertices.empty()) {
        Vec3 c{};
        for (const auto& v : rm.vertices) {
            c.x += v.x;
            c.y += v.y;
            c.z += v.z;
        }
        const float inv = 1.0F / static_cast<float>(rm.vertices.size());
        out.center = {c.x * inv, c.y * inv, c.z * inv};
        for (const auto& v : rm.vertices) {
            const float dx = v.x - out.center.x, dy = v.y - out.center.y, dz = v.z - out.center.z;
            out.radius = std::max(out.radius, std::sqrt(dx * dx + dy * dy + dz * dz));
        }
    }
    return out;
}

[[nodiscard]] std::uint64_t mix_hash(std::uint64_t h, const void* data, std::size_t bytes) noexcept {
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0U; i < bytes; ++i) {
        h ^= p[i];
        h *= 0x100000001B3ULL;
    }
    return h;
}

GpuRoomKey room_key(const ViewState& view) {
    const Mesh& rm = *view.room_mesh;
    GpuRoomKey key;
    key.mesh = &rm;
    key.vertices = rm.vertices.data();
    key.indices = rm.indices.data();
    key.slots = view.room_texture_slots;
    key.textures = view.room_textures != nullptr ? view.room_textures->data() : nullptr;
    key.texture_count = view.room_textures != nullptr ? view.room_textures->size() : 0U;
    key.translucent = view.room_translucent_triangles;
    key.fallback = view.fallback_texture;
    key.vertex_count = rm.vertices.size();
    key.index_count = rm.indices.size();
    // A few samples of the data, so a new room at a reused address differs.
    std::uint64_t h = 0xCBF29CE484222325ULL;
    for (std::size_t k = 0U; k < 8U && !rm.vertices.empty(); ++k) {
        h = mix_hash(h, &rm.vertices[k * (rm.vertices.size() - 1U) / 7U], sizeof(Vec3));
    }
    for (std::size_t k = 0U; k < 8U && !rm.indices.empty(); ++k) {
        h = mix_hash(h, &rm.indices[k * (rm.indices.size() - 1U) / 7U], sizeof(std::uint32_t));
    }
    key.content = h;
    key.revision = view.room_revision;
    key.colours = view.room_colours_id;
    return key;
}

GpuViewFrame build_gpu_frame(const Mesh& mesh, int width, int height, const ViewState& view,
                             const CameraFrame& frame, const std::vector<std::uint32_t>* triangle_texture_slots,
                             const std::vector<ImagePreview>* textures) {
    static constexpr std::uint8_t kBackgrounds[4][3] = {{18U, 18U, 22U}, {72U, 74U, 80U}, {196U, 198U, 204U}, {0U, 0U, 0U}};
    GpuViewFrame out;
    out.options = gpu_view_options();
    out.post = view.post;
    out.warp = view.warp;
    out.width = width;
    out.height = height;
    const auto& bg = kBackgrounds[view.background & 3U];
    out.background = {bg[0], bg[1], bg[2]};
    const float zoom = std::clamp(view.zoom, 0.05F, 64.0F);
    const float focal = zoom * frame.focal_px;
    out.model_view = camera_matrix(frame, view, false);
    out.camera_distance = frame.camera_distance;
    out.radius = frame.radius;
    out.smooth_model = view.smooth_textures;
    out.smooth_room = true;
    auto* share = view.eyes_share && view.warp != nullptr ? view.warp->share : nullptr;
    if (share != nullptr && share->held && view.warp->eye == 1) {
        out.model = std::move(share->model);
        out.model_again = true;
    } else {
        out.model = build_model_geometry(mesh, view, triangle_texture_slots, textures, frame.radius);
    }
    if (share != nullptr) share->held = false;
    Vec3 model_centre = frame.center;
    if (!mesh.vertices.empty()) {
        Vec3 sum{};
        for (const auto& v : mesh.vertices) {
            sum.x += v.x;
            sum.y += v.y;
            sum.z += v.z;
        }
        const float inv = 1.0F / static_cast<float>(mesh.vertices.size());
        model_centre = {sum.x * inv, sum.y * inv, sum.z * inv};
    }
    out.nr = nr_frame(view, frame.camera_distance, model_centre);
    if (view.fog.enabled) {
        const auto& f = view.fog;
        out.fog = {.enabled = true, .start = f.start, .end = f.end,
                   .near_colour = {f.near_colour[0] / 255.0F, f.near_colour[1] / 255.0F, f.near_colour[2] / 255.0F,
                                   f.near_alpha},
                   .far_colour = {f.far_colour[0] / 255.0F, f.far_colour[1] / 255.0F, f.far_colour[2] / 255.0F,
                                  f.far_alpha}};
    }

    float far_z = frame.camera_distance + frame.radius;
    const auto reach = [&far_z](const auto& matrix, const std::vector<Vec3>& vertices) {
        std::mutex lock;
        work::ranges(vertices.size(), kLeastVertices * 4U, [&](std::size_t begin, std::size_t end) {
            float farthest = -std::numeric_limits<float>::infinity();
            for (std::size_t v = begin; v < end; ++v) farthest = std::max(farthest, camera_z(matrix, vertices[v]));
            const std::lock_guard guard{lock};
            far_z = std::max(far_z, farthest);
        });
    };
    reach(out.model_view, mesh.vertices);

    out.room = view.room_mesh != nullptr && view.room_mesh->indices.size() >= 3U;
    if (out.room) {
        out.room_view = camera_matrix(frame, view, true);
        out.room_key = room_key(view);
        out.build_room = [&view] { return build_room_geometry(view); };
        reach(out.room_view, view.room_mesh->vertices);
        if (view.room_time != 0.0F) {
            for (const auto& scroll : view.room_scrolls) {
                bool seen = false;
                for (const auto& s : out.room_scrolls) seen = seen || s.slot == scroll.texture;
                if (seen) continue;
                out.room_scrolls.push_back({scroll.texture, std::fmod(scroll.u_per_frame * view.room_time, 1.0F),
                                            std::fmod(scroll.v_per_frame * view.room_time, 1.0F)});
            }
        }
    }

    if (view.floor) {
        if (!out.room) {
            const float half = frame.radius * 1.4F;
            const Vec3 c[4] = {
                {frame.center.x - half, view.floor_y, frame.center.z - half},
                {frame.center.x + half, view.floor_y, frame.center.z - half},
                {frame.center.x + half, view.floor_y, frame.center.z + half},
                {frame.center.x - half, view.floor_y, frame.center.z + half},
            };
            out.floor = {c[0], c[1], c[2], c[0], c[2], c[3]};
            for (const auto& v : c) far_z = std::max(far_z, camera_z(out.model_view, v));
        }
        if (view.floor_shadow.size() >= 3U) {
            out.shadow.assign(view.floor_shadow.begin(),
                              view.floor_shadow.begin() + static_cast<std::ptrdiff_t>(view.floor_shadow.size() / 3U * 3U));
        }
    }

    // Near plane: the room pass's own (prepare_room), kept in front of the
    // model when the camera dollies in.
    const float cd = frame.camera_distance;
    const float near_z = near_plane(view, frame);

    const auto project = [&](const Vec3& world) {
        return project_in_frame(frame, world, view.yaw_radians, view.pitch_radians, zoom, width, height);
    };
    for (const auto& quad : build_effect_quads(view, project, height)) {
        GpuScreenQuad q;
        q.texture = quad.texture;
        q.additive = quad.additive;
        bool visible = true;
        for (std::size_t i = 0U; i < 4U; ++i) {
            const auto& s = quad.vertices[i];
            visible = visible && s.z + cd > near_z;
            far_z = std::max(far_z, s.z + cd);
            q.vertices[i] = {s.x, s.y, s.z, s.u, s.v, {s.r, s.g, s.b, s.a}};
        }
        if (visible) out.effects.push_back(q);
    }

    far_z = std::max(far_z * 1.02F + 1.0F, near_z * 4.0F);
    out.near_z = near_z;
    out.far_z = far_z;
    out.projection = {2.0F * focal / static_cast<float>(width), -2.0F * focal / static_cast<float>(height),
                      (far_z + near_z) / (far_z - near_z), -2.0F * far_z * near_z / (far_z - near_z)};
    return out;
}

}  // namespace

void set_gpu_view_backend(GpuViewBackend* backend) noexcept { g_gpu_backend.store(backend); }
GpuViewBackend* gpu_view_backend() noexcept { return g_gpu_backend.load(); }
void set_gpu_view_enabled(bool enabled) noexcept { g_gpu_enabled.store(enabled); }
void set_gpu_present_enabled(bool enabled) noexcept { g_gpu_present.store(enabled); }
bool gpu_present_enabled() noexcept { return g_gpu_present.load(); }
bool gpu_view_enabled() noexcept { return g_gpu_enabled.load(); }
void set_nr_shaders_enabled(bool enabled) noexcept { g_nr_shaders.store(enabled); }
void set_game_lights_enabled(bool enabled) noexcept { g_game_lights.store(enabled); }
bool game_lights_enabled() noexcept { return g_game_lights.load(); }
bool nr_shaders_enabled() noexcept { return g_nr_shaders.load(); }

void set_gpu_shader_stats(GpuShaderStats stats) {
    const std::lock_guard lock{g_shader_stats_mutex};
    g_shader_stats = std::move(stats);
}

GpuShaderStats gpu_shader_stats() {
    const std::lock_guard lock{g_shader_stats_mutex};
    return g_shader_stats;
}

std::string nr_shader_report() {
    const auto stats = gpu_shader_stats();
    const auto total = nr::shaders().size();
    std::string text = "NR shaders: ";
    if (!nr_shaders_enabled()) text += "off; ";
    if (stats.compiled + stats.failed == 0) {
        text += std::to_string(total) + " in the library, not compiled yet (no GPU frame)";
        return text;
    }
    text += std::to_string(stats.compiled) + " of " + std::to_string(total) + " compiled";
    if (stats.failed != 0) text += " (first failure: " + stats.first_failure + ")";
    text += "; last frame: " + std::to_string(stats.nr_batches) + " batches with them";
    if (!stats.used.empty()) {
        text += " (";
        for (std::size_t i = 0U; i < stats.used.size(); ++i) {
            const auto* entry = nr::info(stats.used[i]);
            if (entry == nullptr) continue;
            if (i != 0U) text += ", ";
            text += std::string(entry->name) + " = " + entry->game_name;
        }
        text += ")";
    }
    text += ", " + std::to_string(stats.reader_batches) + " with the Reader's";
    return text;
}

// Which NR shaders draw which batch: one rule a pass, the place to change
// when a batch should be drawn with another of them (docs/SHADERS.md).
GpuNrDraw nr_draw(const GpuBatch& batch, GpuPass pass, const GpuViewFrame& frame) noexcept {
    using nr::AlphaFunc;
    using nr::Shader;
    GpuNrDraw out;
    const auto& d = frame.nr;
    // Untextured surfaces are the Reader's grey preview; the game has none.
    if (!d.enabled || batch.texture == nullptr) return out;
    // The object's part alpha (MDL_PARTS_COLOR_PKT alpha; game_material.h).
    out.part_alpha = batch.part_alpha;
    const bool layered = batch.kind == GpuBatchKind::model_additive || batch.kind == GpuBatchKind::model_subtractive;
    if (pass == GpuPass::model) {
        // Characters (dmc3_mod) and, with vertex colours, effect models
        // (dmc3_efm): one bone (the vertices come posed), the camera light
        // as their light rig, texel x colour x 2 (tex_col_mod2).
        // The game's pair (dmc3-shader-selection-exe.md): EFM objects the
        // effect-model shader, MOD objects the model one; MODULATE (model
        // textures never select another function); the punch-through (A1)
        // variant for objects with the alpha override; fog when the frame
        // has it.
        const bool sheen = batch.sheen[0] != 0.0F;
        if (!batch.colored) {
            out.vertex = sheen ? Shader::model_lit_sheen_vert : Shader::model_lit_vert;
        } else if (batch.vertex_alpha) {
            out.vertex = sheen ? Shader::effect_model_vertex_alpha_sheen_vert : Shader::effect_model_vertex_alpha_vert;
        } else {
            out.vertex = sheen ? Shader::effect_model_lit_sheen_vert : Shader::effect_model_lit_vert;
        }
        if (sheen) {
            // The game's direction is the camera's (eye - target, 0x140306560;
            // plus a scene axis the Reader has no counterpart for), in model
            // coordinates: the view's third row. The shaders take the facing
            // as |dot| (the Reader's normals have no reliable sign), so the
            // row's sign does not matter.
            const auto& m = frame.model_view;
            float x = m[2], y = m[6], z = m[10];
            const float len = std::sqrt(x * x + y * y + z * z);
            if (len > 1.0e-6F) {
                x /= len;
                y /= len;
                z /= len;
            }
            out.sheen = {x, y, z, batch.sheen[0]};
            out.sheen_power = batch.sheen[1];
        }
        if (batch.punch_through) {
            out.fragment = d.fog ? Shader::texture_modulate_fog_cutout_frag : Shader::texture_modulate_cutout_frag;
        } else {
            out.fragment = d.fog ? Shader::texture_modulate_fog_frag : Shader::texture_modulate_frag;
        }
        out.alpha_func = AlphaFunc::greater_equal;
        out.alpha_ref = 0.5F / 255.0F;
        if (!layered && d.fog) out.fog_colour = d.fog_colour;
        out.fog_amount = d.model_fog;
        // Two lights along the camera light, one each way (two-sided), and
        // the constant term; model_lit divides the colours by 128.
        const auto& l = d.light_direction;
        for (int k = 0; k < 3; ++k) {
            out.light_directions[static_cast<std::size_t>(k * 4)] = l[static_cast<std::size_t>(k)];
            out.light_directions[static_cast<std::size_t>(k * 4 + 1)] = -l[static_cast<std::size_t>(k)];
        }
        out.light_directions[15] = 1.0F;
        const float unit = batch.colored ? 1.0F : 128.0F;
        for (int k = 0; k < 3; ++k) {
            out.light_colours[static_cast<std::size_t>(k)] = batch.light_gain * unit;
            out.light_colours[static_cast<std::size_t>(4 + k)] = batch.light_gain * unit;
            out.light_colours[static_cast<std::size_t>(12 + k)] = batch.light_base * unit;
        }
        // Enhanced lighting (GpuViewOptions::shading): models whose vertex
        // colours are their whole light get the camera light on top, a key
        // along it, a weak one from behind and the rest constant, so their
        // shape reads; the backend works it out per pixel where it can.
        if (frame.options.shading != 0 && batch.colored && batch.light_gain == 0.0F && !layered && !d.model_rig) {
            out.light_directions = {};
            out.light_colours = {};
            for (int k = 0; k < 3; ++k) {
                out.light_directions[static_cast<std::size_t>(k * 4)] = l[static_cast<std::size_t>(k)];
                out.light_directions[static_cast<std::size_t>(k * 4 + 1)] = -l[static_cast<std::size_t>(k)];
                out.light_colours[static_cast<std::size_t>(k)] = 0.62F;
                out.light_colours[static_cast<std::size_t>(4 + k)] = 0.18F;
                out.light_colours[static_cast<std::size_t>(12 + k)] = 0.5F;
            }
            out.light_directions[15] = 1.0F;
        }
        // The stage's lights instead (all but added / subtracted surfaces):
        // a row and a colour column each, and the constant term.
        if (d.model_rig && !layered) {
            const float scale = unit / 128.0F;
            out.light_directions = {};
            out.light_colours = {};
            for (int i = 0; i < d.model_light_count; ++i) {
                for (int c = 0; c < 3; ++c) {
                    const auto at = static_cast<std::size_t>(i * 3 + c);
                    out.light_directions[static_cast<std::size_t>(c * 4 + i)] = d.model_light_directions[at];
                    out.light_colours[static_cast<std::size_t>(i * 4 + c)] = d.model_light_colours[at] * scale;
                }
            }
            out.light_directions[15] = 1.0F;
            for (std::size_t c = 0U; c < 3U; ++c) out.light_colours[12U + c] = d.model_light_ambient[c] * scale;
        }
        return out;
    }
    // The stage (dmc3_stg): its vertex colours carry the light, so only rooms
    // drawn with them and no Reader light; light shafts weight by the vertex
    // alpha, which the stage shader does not read, and stay the Reader's.
    if (pass == GpuPass::room_layered || !batch.colored || batch.light_base != 1.0F || batch.light_gain != 0.0F) {
        return out;
    }
    out.vertex = d.fog ? Shader::stage_lit_fog_vert : Shader::stage_lit_vert;
    // Stage objects with the alpha override draw punch-through (A1) as the
    // models do (0x140302F10 sets object +0x178 by the same rule).
    if (batch.punch_through) {
        out.fragment = d.fog ? Shader::texture_modulate_fog_cutout_frag : Shader::texture_modulate_cutout_frag;
    } else {
        out.fragment = d.fog ? Shader::texture_modulate_fog_frag : Shader::texture_modulate_frag;
    }
    if (d.fog) out.fog_colour = d.fog_colour;
    // 0x80 is 1: ambient x colour / 255 x 2 = colour / 128.
    out.ambient = {255.0F / 256.0F, 255.0F / 256.0F, 255.0F / 256.0F};
    if (pass == GpuPass::room_opaque) {
        out.alpha_func = AlphaFunc::greater_equal;
        out.alpha_ref = (batch.translucent ? 239.5F : 31.5F) / 255.0F;
    } else {
        out.alpha_func = AlphaFunc::less;
        out.alpha_ref = 239.5F / 255.0F;
    }
    return out;
}

void set_gpu_view_options(const GpuViewOptions& options) noexcept {
    g_gpu_msaa.store(std::clamp(options.msaa_samples, 0, 16));
    g_gpu_mipmaps.store(options.mipmaps);
    g_gpu_anisotropy.store(std::clamp(options.anisotropy, 1, 16));
    g_gpu_shading.store(std::clamp(options.shading, 0, 1));
}

GpuViewOptions gpu_view_options() noexcept {
    return {g_gpu_msaa.load(), g_gpu_mipmaps.load(), g_gpu_anisotropy.load(), g_gpu_shading.load()};
}

GpuViewStats gpu_view_stats() noexcept {
    return {g_gpu_frames.load(), g_cpu_frames.load(), g_gpu_failures.load(), g_presented_frames.load()};
}

std::string view_renderer_description() {
    auto* backend = gpu_view_backend();
    if (backend == nullptr) return "CPU (software)";
    const auto name = backend->describe();
    if (name.empty()) return "CPU (software; no GPU)";
    return gpu_view_enabled() ? "GPU: " + name : "CPU (software; GPU off: " + name + ")";
}

RgbaImage render_view(const Mesh& mesh, int width, int height,
                      const ViewState& view,
                      const HierarchyOverlay* hierarchy,
                      const std::vector<std::uint32_t>* triangle_texture_slots,
                      const std::vector<ImagePreview>* textures) {
    // A tile of a larger picture is drawn here: the GPU frame has no
    // off-centre projection (a focal length of its own it has).
    const bool off_centre = view.tile.on && (view.tile.principal_x != 0.0F || view.tile.principal_y != 0.0F);
    auto* backend = gpu_view_enabled() && !off_centre ? gpu_view_backend() : nullptr;
    if (backend != nullptr && !view.uv_layout &&
        ((!mesh.vertices.empty() && mesh.indices.size() >= 3U) || (view.wireframe && view.room_mesh != nullptr))) {
        RgbaImage image;
        image.width = std::clamp(width, 1, 8192);
        image.height = std::clamp(height, 1, 8192);
        const auto frame = view_frame(mesh, view, image.width, image.height);
        bool drawn = false;
        bool presented = false;
        try {
            auto gpu = [&] {
                const frame_profile::Scope timed{frame_profile::Stage::GpuBuild};
                return build_gpu_frame(mesh, image.width, image.height, view, frame,
                                              triangle_texture_slots, textures);
            }();
            gpu.fade = view.fade;
            // Wireframe: no surfaces, every triangle's edges as lines over
            // the background (the room's first, as on the CPU).
            if (view.wireframe) {
                gpu.model = {};
                gpu.room = false;
                gpu.floor.clear();
                gpu.shadow.clear();
                gpu.effects.clear();
                gpu.fog.enabled = false;
                gpu.post = nullptr;
                RgbaImage size_only;
                size_only.width = image.width;
                size_only.height = image.height;
                OverlayPen pen{size_only, frame, view};
                pen.record = &gpu.overlay;
                draw_wireframe(pen, mesh, view);
            }
            // The lines, crosses and labels go to the GPU too: it draws
            // them over the finished frame.
            if (has_overlays(view, hierarchy)) {
                RgbaImage size_only;
                size_only.width = image.width;
                size_only.height = image.height;
                OverlayPen pen{size_only, frame, view};
                pen.record = &gpu.overlay;
                draw_overlays(pen, hierarchy);
            }
            // Straight to the window when nothing is drawn after the GPU.
            gpu.present = view.present && gpu_present_enabled() && view.depth_out == nullptr;
            // A frame that may be shown needs no buffer unless it is read back.
            if (!gpu.present) {
                image.pixels.resize(static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4U);
            }
            drawn = backend->draw(gpu, image);
            if (drawn && view.eyes_share && view.warp != nullptr && view.warp->share != nullptr && view.warp->eye == 0 && !view.wireframe) {
                view.warp->share->model = std::move(gpu.model);
                view.warp->share->held = true;
            }
            presented = drawn && gpu.present && gpu.presented;
        } catch (...) {
            drawn = false;
        }
        if (presented) {
            image.pixels.clear();
            g_gpu_frames.fetch_add(1U);
            g_presented_frames.fetch_add(1U);
            return image;
        }
        if (drawn && view.warp != nullptr && view.warp->kept) {
            // The left eye stays with the chip; with the right one came the screen.
            g_gpu_frames.fetch_add(1U);
            return image;
        }
        if (drawn) {
            // The GPU keeps its depth: the software pass gives the same
            // frame's depth when the photo camera asks for it.
            if (view.depth_out != nullptr) {
                const frame_profile::Scope timed{frame_profile::Stage::CpuRaster};
                (void)render_view_software(mesh, image.width, image.height, view, nullptr,
                                           triangle_texture_slots, textures);
            }
            // The GPU drew the overlays over it.
            g_gpu_frames.fetch_add(1U);
            return image;
        }
        g_gpu_failures.fetch_add(1U);
    }
    g_cpu_frames.fetch_add(1U);
    const frame_profile::Scope timed{frame_profile::Stage::CpuRaster};  // overlays included
    auto image = render_view_software(mesh, width, height, view, hierarchy, triangle_texture_slots, textures);
    lay_fade(view, &image);
    return image;
}

Vec3 view_camera_eye(const Mesh& mesh, int width, int height, const ViewState& view) {
    const auto frame = view_frame(mesh, view, std::clamp(width, 1, 8192), std::clamp(height, 1, 8192));
    // c = R (w - centre) + (-pan, cd) is 0 at the eye.
    const auto b = camera_basis(view.yaw_radians, view.pitch_radians);
    const float cd = frame.camera_distance;
    return {frame.center.x + b.right.x * frame.pan_x + b.up.x * frame.pan_y - b.forward.x * cd,
            frame.center.y + b.right.y * frame.pan_x + b.up.y * frame.pan_y - b.forward.y * cd,
            frame.center.z + b.right.z * frame.pan_x + b.up.z * frame.pan_y - b.forward.z * cd};
}

std::vector<std::optional<HierarchyScreenPoint>> project_room_points(
    const Mesh& mesh, int width, int height, const ViewState& view, std::span<const Vec3> room_points) {
    std::vector<std::optional<HierarchyScreenPoint>> out(room_points.size());
    if (mesh.vertices.empty()) return out;
    RgbaImage frame_size;
    frame_size.width = std::clamp(width, 1, 8192);
    frame_size.height = std::clamp(height, 1, 8192);
    const auto frame = view_frame(mesh, view, frame_size.width, frame_size.height);
    const OverlayPen pen{frame_size, frame, view};
    for (std::size_t i = 0; i < room_points.size(); ++i) {
        const Vec3 c = pen.to_cam(room_place(view, room_points[i]));
        if (c.z < pen.line_near) continue;
        const auto p = pen.cam_point(c);
        out[i] = HierarchyScreenPoint{p.x, p.y};
    }
    return out;
}

ViewPick pick_view(const Mesh& mesh, int width, int height, const ViewState& view, float px, float py,
                   const HierarchyOverlay* hierarchy, float max_joint_px) {
    ViewPick out;
    if (mesh.vertices.empty()) return out;
    const int w = std::clamp(width, 1, 8192);
    const int h = std::clamp(height, 1, 8192);
    const auto frame = view_frame(mesh, view, w, h);
    const float zoom = std::clamp(view.zoom, 0.05F, 64.0F);
    const float focal = zoom * frame.focal_px;
    // Camera-space ray from the eye through the pixel centre.
    const Vec3 dir{(px + 0.5F - static_cast<float>(w) * 0.5F) / focal,
                   -(py + 0.5F - static_cast<float>(h) * 0.5F) / focal, 1.0F};
    const auto to_camera = [&](const Vec3& world) {
        const auto r = rotate({world.x - frame.center.x, world.y - frame.center.y, world.z - frame.center.z},
                              view.yaw_radians, view.pitch_radians);
        return roll_camera(frame, r.x - frame.pan_x, r.y - frame.pan_y, r.z + frame.camera_distance);
    };
    // Moller-Trumbore; t along dir (camera z), barycentrics u, v.
    const auto hit = [&](const Vec3& a, const Vec3& b, const Vec3& c, float* t, float* u, float* v) {
        const Vec3 e1{b.x - a.x, b.y - a.y, b.z - a.z};
        const Vec3 e2{c.x - a.x, c.y - a.y, c.z - a.z};
        const Vec3 p{dir.y * e2.z - dir.z * e2.y, dir.z * e2.x - dir.x * e2.z, dir.x * e2.y - dir.y * e2.x};
        const float det = e1.x * p.x + e1.y * p.y + e1.z * p.z;
        if (std::fabs(det) < 1.0e-9F) return false;
        const float inv = 1.0F / det;
        const Vec3 s{-a.x, -a.y, -a.z};
        *u = (s.x * p.x + s.y * p.y + s.z * p.z) * inv;
        if (*u < 0.0F || *u > 1.0F) return false;
        const Vec3 q{s.y * e1.z - s.z * e1.y, s.z * e1.x - s.x * e1.z, s.x * e1.y - s.y * e1.x};
        *v = (dir.x * q.x + dir.y * q.y + dir.z * q.z) * inv;
        if (*v < 0.0F || *u + *v > 1.0F) return false;
        *t = (e2.x * q.x + e2.y * q.y + e2.z * q.z) * inv;
        return *t > 1.0e-3F;
    };
    float best = std::numeric_limits<float>::infinity();
    for (std::size_t t = 0U; t + 2U < mesh.indices.size(); t += 3U) {
        const auto ia = mesh.indices[t], ib = mesh.indices[t + 1U], ic = mesh.indices[t + 2U];
        if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() || ic >= mesh.vertices.size()) continue;
        float d = 0.0F, u = 0.0F, v = 0.0F;
        if (hit(to_camera(mesh.vertices[ia]), to_camera(mesh.vertices[ib]), to_camera(mesh.vertices[ic]), &d, &u, &v) &&
            d < best) {
            best = d;
            out.model = true;
        }
    }
    if (view.room_mesh != nullptr) {
        const Mesh& rm = *view.room_mesh;
        const bool normals = rm.has_normal0();
        const float near_z = near_plane(view, frame);
        for (std::size_t t = 0U; t + 2U < rm.indices.size(); t += 3U) {
            const auto ia = rm.indices[t], ib = rm.indices[t + 1U], ic = rm.indices[t + 2U];
            if (ia >= rm.vertices.size() || ib >= rm.vertices.size() || ic >= rm.vertices.size()) continue;
            const auto a = to_camera(room_place(view, rm.vertices[ia]));
            const auto b = to_camera(room_place(view, rm.vertices[ib]));
            const auto c = to_camera(room_place(view, rm.vertices[ic]));
            if (normals) {
                // Faces the room pass skips (turned away) are not hit either.
                const Vec3 n{rm.normal0[ia].x + rm.normal0[ib].x + rm.normal0[ic].x,
                             rm.normal0[ia].y + rm.normal0[ib].y + rm.normal0[ic].y,
                             rm.normal0[ia].z + rm.normal0[ib].z + rm.normal0[ic].z};
                const auto nr = rotate(room_turn(view, n), view.yaw_radians, view.pitch_radians);
                if (nr.x * a.x + nr.y * a.y + nr.z * a.z > 0.0F) continue;
            }
            float d = 0.0F, u = 0.0F, v = 0.0F;
            if (!hit(a, b, c, &d, &u, &v) || d >= best || d < near_z) continue;
            best = d;
            out.model = false;
            out.room = true;
            const auto& ra = rm.vertices[ia];
            const auto& rb = rm.vertices[ib];
            const auto& rc = rm.vertices[ic];
            const float k = 1.0F - u - v;
            out.room_point = {k * ra.x + u * rb.x + v * rc.x, k * ra.y + u * rb.y + v * rc.y,
                              k * ra.z + u * rb.z + v * rc.z};
            // Upward surface: source normals when present, else the plane.
            Vec3 up{};
            if (normals) {
                up = {rm.normal0[ia].x + rm.normal0[ib].x + rm.normal0[ic].x,
                      rm.normal0[ia].y + rm.normal0[ib].y + rm.normal0[ic].y,
                      rm.normal0[ia].z + rm.normal0[ib].z + rm.normal0[ic].z};
            } else {
                const Vec3 e1{rb.x - ra.x, rb.y - ra.y, rb.z - ra.z};
                const Vec3 e2{rc.x - ra.x, rc.y - ra.y, rc.z - ra.z};
                up = {e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x};
                up.y = std::fabs(up.y);
            }
            const float ul = std::sqrt(up.x * up.x + up.y * up.y + up.z * up.z);
            out.room_floor = ul > 0.0F && up.y / ul > 0.7F;
        }
    }
    if (hierarchy != nullptr && hierarchy->available()) {
        float nearest = max_joint_px;
        for (std::size_t i = 0U; i < hierarchy->points.size(); ++i) {
            const auto p = project_in_frame(frame, hierarchy->points[i], view.yaw_radians, view.pitch_radians,
                                            zoom, w, h);
            const float d = std::hypot(p.x - px, p.y - py);
            if (d <= nearest) {
                nearest = d;
                out.joint = static_cast<int>(i);
                out.joint_px = d;
            }
        }
    }
    return out;
}

std::vector<HierarchyScreenPoint> project_hierarchy_points(const Mesh& mesh,
    const HierarchyOverlay& hierarchy, int width, int height, const ViewState& view) {
    std::vector<HierarchyScreenPoint> out;
    if (mesh.vertices.empty() || !hierarchy.available()) return out;

    const int clamped_width = std::clamp(width, 1, 8192);
    const int clamped_height = std::clamp(height, 1, 8192);
    const auto frame = view_frame(mesh, view, clamped_width, clamped_height);
    const float zoom = std::clamp(view.zoom, 0.05F, 64.0F);

    out.reserve(hierarchy.points.size());
    for (const auto& point : hierarchy.points) {
        const auto p = project_in_frame(frame, point, view.yaw_radians, view.pitch_radians, zoom,
                                        clamped_width, clamped_height);
        out.push_back({p.x, p.y});
    }
    return out;
}

}  // namespace dmcresource
