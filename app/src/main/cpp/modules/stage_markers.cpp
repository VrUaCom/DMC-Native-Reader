#include "dmcresource/stage_markers.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

#include "dmcresource/scene_grid.h"
#include "dmcresource/raster_card.h"
#include "dmcresource/texture_reencode.h"

namespace dmcresource::stage_markers {
namespace {

using stage_config::Kind;
using stage_config::Vec3;

[[nodiscard]] std::string number(float value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.2f", static_cast<double>(value));
    return text;
}

[[nodiscard]] std::string point_text(const Vec3& p) {
    return number(p.x) + ", " + number(p.y) + ", " + number(p.z);
}

[[nodiscard]] std::string hex(std::uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof text, "0x%llX", static_cast<unsigned long long>(value));
    return text;
}

[[nodiscard]] Marker make(Kind kind, std::size_t record, Shape shape, std::uint64_t offset) {
    Marker marker;
    marker.source = kind;
    marker.record = record;
    marker.shape = shape;
    marker.offset = offset;
    marker.color = kind_color(kind);
    const char* word = kind == Kind::Pos ? "Spawn" : kind == Kind::Eve ? "Event" : kind == Kind::Cam ? "Camera" : kind == Kind::Itm ? "Item" : "Effect";
    marker.label = std::string{word} + " " + std::to_string(record);
    return marker;
}

void area_fields(Marker& marker, const stage_config::Quad& quad, float extent) {
    marker.points.assign(quad.corners.begin(), quad.corners.end());
    marker.height = extent;
    marker.fields.emplace_back("Floor height", number(quad.corners[0].y));
    marker.fields.emplace_back("Reaches up", number(extent));
    for (std::size_t corner = 0U; corner < 4U; ++corner) {
        marker.fields.emplace_back("Corner " + std::to_string(corner + 1U), point_text(quad.corners[corner]));
    }
    if (!quad.level) marker.fields.emplace_back("Level", "the corners are not on one level");
}

void record_field(Marker& marker, std::uint64_t offset, std::string_view file) {
    marker.fields.emplace_back("Record", "at " + hex(offset) + " in the " + std::string{file} + " file");
}

}  // namespace

std::string Marker::description() const {
    std::string text;
    for (const auto& [name, value] : fields) {
        if (!text.empty()) text += '\n';
        text += name + ": " + value;
    }
    return text;
}

Rgb kind_color(Kind kind) noexcept {
    switch (kind) {
    case Kind::Pos: return {90, 220, 120};
    case Kind::Eve: return {250, 160, 60};
    case Kind::Cam: return {80, 200, 240};
    case Kind::Itm: return {245, 225, 80};
    case Kind::Ste: return {225, 110, 230};
    case Kind::Est: return {200, 202, 214};
    case Kind::Sef: return {200, 202, 214};
    }
    return {200, 202, 214};
}

const char* kind_meaning(Kind kind) noexcept {
    switch (kind) {
    case Kind::Pos: return "spawn points";
    case Kind::Eve: return "event zones";
    case Kind::Cam: return "camera zones and rails";
    case Kind::Itm: return "item placements";
    case Kind::Ste: return "stage elements";
    case Kind::Est: return "enemy set programs by difficulty";
    case Kind::Sef: return "screen effects";
    }
    return "";
}

std::vector<Marker> read_markers(Kind kind, std::span<const std::uint8_t> bytes) {
    std::vector<Marker> markers;
    switch (kind) {
    case Kind::Pos: {
        const auto read = stage_config::read_pos(bytes);
        if (!read.recognized) break;
        for (std::size_t i = 0; i < read.document.records.size(); ++i) {
            const auto& r = read.document.records[i];
            auto m = make(kind, i, Shape::Point, r.offset);
            m.points = {r.position};
            m.heading_degrees = r.heading_degrees;
            m.title = "Spawn point " + std::to_string(i);
            m.fields = {{"Tag", hex(r.tag)}, {"Position", point_text(r.position)},
                        {"Heading", number(r.heading_degrees) + " deg"}, {"Camera", number(r.camera_degrees) + " deg from the heading"}};
            record_field(m, r.offset, "POS");
            markers.push_back(std::move(m));
        }
        break;
    }
    case Kind::Eve: {
        const auto read = stage_config::read_eve(bytes);
        if (!read.recognized) break;
        for (std::size_t i = 0; i < read.document.records.size(); ++i) {
            const auto& r = read.document.records[i];
            auto m = make(kind, i, Shape::Area, r.offset);
            m.title = "Event zone " + std::to_string(i);
            m.fields = {{"Kind", std::to_string(r.kind) + ": " + stage_config::zone_meaning(r.kind)}, {"Number", std::to_string(r.field0)},
                        {"Argument", std::to_string(r.argument)}};
            if (r.kind == 2U) {
                const auto hidden = [](float clear) { return number(std::round((1.0F - std::clamp(clear / 255.0F, 0.0F, 1.0F)) * 100.0F)) + " %"; };
                m.fields.emplace_back("Fog", hidden(r.fog[0]) + " at " + number(r.fog[2]) + " units, " + hidden(r.fog[1]) + " at " + number(r.fog[3]));
                m.fields.emplace_back("Fog colour", std::to_string(r.fog_colour[0]) + ", " + std::to_string(r.fog_colour[1]) + ", " + std::to_string(r.fog_colour[2]));
            } else if (r.kind == 3U) {
                m.fields.emplace_back("Message", std::to_string(r.argument));
            } else if (r.kind == 4U) {
                m.fields.emplace_back("Comes down", std::to_string(r.argument >> 16U) + " of item " + std::to_string(r.argument >> 8U & 0xFFU) +
                                                        ((r.argument >> 8U & 0xFFU) == 0U ? " (red orbs)" : ""));
            } else if (r.kind == 7U) {
                m.fields.emplace_back("Secret mission", std::to_string(r.field0));
            }
            area_fields(m, r.area, r.extent);
            record_field(m, r.offset, "EVE");
            markers.push_back(std::move(m));
        }
        break;
    }
    case Kind::Cam: {
        const auto read = stage_config::read_cam(bytes);
        if (!read.recognized) break;
        const auto& doc = read.document;
        for (std::size_t i = 0; i < doc.areas.size(); ++i) {
            const auto& a = doc.areas[i];
            auto m = make(kind, i, Shape::Area, a.offset);
            m.title = "Camera zone " + std::to_string(i);
            m.fields.emplace_back("Camera", std::to_string(a.record));
            area_fields(m, a.quad, a.extent);
            record_field(m, a.offset, "CAM");
            markers.push_back(std::move(m));
        }
        for (std::size_t i = 0; i < doc.paths.size(); ++i) {
            const auto& p = doc.paths[i];
            auto m = make(kind, i, Shape::Path, p.offset);
            m.label = "Camera path " + std::to_string(i);
            m.title = (i % 2U == 0U ? "Camera rail " : "What camera rail ") + std::to_string(i / 2U) + (i % 2U == 0U ? "" : " looks at");
            m.points = p.points;
            m.fields = {{"Points", std::to_string(p.points.size())}, {"First", point_text(p.points.front())},
                        {"Last", point_text(p.points.back())}};
            record_field(m, p.offset, "CAM");
            markers.push_back(std::move(m));
        }
        break;
    }
    case Kind::Itm: {
        const auto read = stage_config::read_itm(bytes);
        if (!read.recognized) break;
        for (std::size_t i = 0; i < read.document.records.size(); ++i) {
            const auto& r = read.document.records[i];
            auto m = make(kind, i, Shape::Point, r.offset);
            m.points = {r.position};
            // The unit of the rotation is not settled; no arrow is drawn for it.
            m.title = "Item " + std::to_string(i);
            m.fields = {{"Item id", std::to_string(r.item_id)}, {"Position", point_text(r.position)},
                        {"Rotation about Y", number(r.rotation_y) + " (unit open)"}};
            record_field(m, r.offset, "ITM");
            markers.push_back(std::move(m));
        }
        break;
    }
    case Kind::Ste: {
        const auto read = stage_config::read_ste(bytes);
        if (!read.recognized) break;
        for (std::size_t i = 0; i < read.document.records.size(); ++i) {
            const auto& r = read.document.records[i];
            auto m = make(kind, i, Shape::Point, r.offset);
            m.points = {r.position};
            m.heading_degrees = r.rotation_degrees.y;
            m.title = "Placed effect " + std::to_string(i);
            // The kinds of the stage's effect bank (placed_effects).
            if (r.kind < 4U) {
                m.label = std::string{"Effect "} + "PEGV"[r.kind] + " " + std::to_string(r.number);
                m.fields.emplace_back("Effect", std::string{"PEGV"[r.kind]} + " " + std::to_string(r.number) + " of the stage's effect bank (stNNN_effect.pac)");
            }
            for (auto& field : std::vector<std::pair<std::string, std::string>>{
                     {"Kind", std::to_string(r.kind)}, {"Number", std::to_string(r.number)}, {"Position", point_text(r.position)},
                     {"Rotation", point_text(r.rotation_degrees) + " deg"}, {"Scale", point_text(r.scale)}})
                m.fields.push_back(std::move(field));
            record_field(m, r.offset, "STE");
            markers.push_back(std::move(m));
        }
        break;
    }
    case Kind::Est:
    case Kind::Sef: break;
    }
    return markers;
}

ImagePreview render_plan(std::span<const Marker> markers, std::string_view title, int width, int height) {
    using raster::Canvas;
    const auto rgb = [](Rgb c) { return raster::Rgb{c.r, c.g, c.b}; };
    Canvas canvas(width, height);
    canvas.fill(0, 0, width, height, raster::kBackground);
    const int scale = std::max(2, width / 400);
    const int header = 7 * scale + 7 * scale + 24;
    canvas.text(16, 12, title, raster::kLabel, scale);

    // Legend: one line per kind present.
    {
        int x = 16;
        const int y = 12 + 7 * scale + 8;
        struct Row final {
            std::string_view meaning;
            Rgb color;
            std::size_t count;
        };
        std::vector<Row> counts;
        for (const auto& m : markers) {
            const std::string_view meaning = m.meaning != nullptr ? m.meaning : kind_meaning(m.source);
            const auto it = std::ranges::find(counts, meaning, &Row::meaning);
            if (it == counts.end()) counts.push_back({meaning, m.meaning != nullptr ? m.color : kind_color(m.source), 1U});
            else ++it->count;
        }
        for (const auto& [meaning, color, count] : counts) {
            const auto text = std::to_string(count) + " " + std::string{meaning};
            canvas.fill(x, y, x + 5 * scale, y + 5 * scale, rgb(color));
            x = canvas.text(x + 7 * scale, y, text, raster::kDim, std::max(1, scale - 1)) + 6 * scale;
        }
    }
    if (markers.empty()) {
        canvas.text(16, header + 16, "Nothing placed in this file.", raster::kDim, scale);
        return canvas.take();
    }

    // Bounds over X and Z.
    float min_x = std::numeric_limits<float>::max(), max_x = std::numeric_limits<float>::lowest();
    float min_z = min_x, max_z = max_x;
    for (const auto& m : markers) {
        for (const auto& p : m.points) {
            if (!std::isfinite(p.x) || !std::isfinite(p.z)) continue;
            min_x = std::min(min_x, p.x); max_x = std::max(max_x, p.x);
            min_z = std::min(min_z, p.z); max_z = std::max(max_z, p.z);
        }
    }
    if (min_x > max_x) return canvas.take();
    const float span = std::max({max_x - min_x, max_z - min_z, 1.0F});
    const int left = 16, top = header + 8;
    const int side = std::min(width - 32, height - top - 16);
    const float world_to_px = static_cast<float>(side) / (span * 1.1F);
    const float cx = (min_x + max_x) * 0.5F, cz = (min_z + max_z) * 0.5F;
    const float ox = static_cast<float>(left) + static_cast<float>(width - 32) * 0.5F;
    const float oy = static_cast<float>(top) + static_cast<float>(side) * 0.5F;
    const auto to_px = [&](const Vec3& p) {
        return std::pair<int, int>{raster::whole(std::round(ox + (p.x - cx) * world_to_px)),
                                   raster::whole(std::round(oy + (p.z - cz) * world_to_px))};
    };

    // Grid: a 1-2-5 step giving about eight lines across.
    float step = std::pow(10.0F, std::floor(std::log10(span / 8.0F)));
    for (const float mult : {2.0F, 5.0F, 10.0F}) {
        if (span / step <= 10.0F) break;
        step = std::pow(10.0F, std::floor(std::log10(span / 8.0F))) * mult;
    }
    const float half_view = static_cast<float>(side) * 0.5F / world_to_px;
    for (const float gx : grid_lines(cx - half_view, cx + half_view, step)) {
        const auto [px, py] = to_px({gx, 0.0F, cz});
        static_cast<void>(py);
        canvas.line(px, top, px, top + side, raster::kGrid);
    }
    for (const float gz : grid_lines(cz - half_view, cz + half_view, step)) {
        const auto [px, py] = to_px({cx, 0.0F, gz});
        static_cast<void>(px);
        canvas.line(left, py, width - 16, py, raster::kGrid);
    }
    canvas.text(left + 4, top + side - 8 * std::max(1, scale - 1),
                "grid " + number(step) + " units  X right, Z down (top view)", raster::kDim, std::max(1, scale - 1));

    const int label_scale = scale;
    for (const auto& m : markers) {
        const auto color = rgb(m.color);
        switch (m.shape) {
        case Shape::Area: {
            for (std::size_t i = 0; i < m.points.size(); ++i) {
                const auto [ax, ay] = to_px(m.points[i]);
                const auto [bx, by] = to_px(m.points[(i + 1U) % m.points.size()]);
                canvas.line(ax, ay, bx, by, color);
                canvas.line(ax + 1, ay + 1, bx + 1, by + 1, color);  // still there in a smaller window
            }
            Vec3 centre{};
            for (const auto& p : m.points) { centre.x += p.x / 4.0F; centre.z += p.z / 4.0F; }
            const auto [tx, ty] = to_px(centre);
            canvas.text(tx - Canvas::text_width(std::to_string(m.record), label_scale) / 2, ty - 3 * label_scale,
                        std::to_string(m.record), color, label_scale);
            break;
        }
        case Shape::Path: {
            for (std::size_t i = 0; i + 1U < m.points.size(); ++i) {
                const auto [ax, ay] = to_px(m.points[i]);
                const auto [bx, by] = to_px(m.points[i + 1U]);
                canvas.line(ax, ay, bx, by, color);
            }
            for (const auto& p : m.points) {
                const auto [px, py] = to_px(p);
                canvas.circle(px, py, 2, color);
            }
            break;
        }
        case Shape::Point: {
            const auto [px, py] = to_px(m.points.front());
            canvas.circle(px, py, 4 * label_scale, color);
            if (std::isfinite(m.heading_degrees)) {
                // Heading about Y: 0 looks down +Z.
                const float radians = m.heading_degrees * 3.14159265F / 180.0F;
                const int length = 12 * label_scale;
                canvas.line(px, py, px + raster::whole(std::round(std::sin(radians) * length)),
                            py + raster::whole(std::round(std::cos(radians) * length)), color);
            }
            canvas.text(px + 6 * label_scale, py - 3 * label_scale, std::to_string(m.record), color, label_scale);
            break;
        }
        }
    }
    return canvas.take();
}

// ---- the viewer's stage configuration --------------------------------------

namespace {

using RoomPoint = dmcresource::Vec3;

std::mutex g_mutex;
std::array<std::shared_ptr<const StageConfig>, 2> g_current;
std::atomic<bool> g_visible{true};
std::atomic<int> g_selected{-1};

[[nodiscard]] RoomPoint room(const stage_config::Vec3& p) noexcept { return {p.x, p.y, p.z}; }

void collect(std::string_view name, std::span<const std::uint8_t> bytes, int depth, StageConfig& config) {
    if (config.lights == nullptr && bytes.size() >= 4U && std::memcmp(bytes.data(), "LIG2", 4U) == 0) {
        if (auto table = game_lights::read_light_table(bytes)) {
            config.lights = std::make_shared<const game_lights::LightTable>(*table);
            config.light_member = std::string{name};
            config.light_bytes = std::make_shared<const std::vector<std::uint8_t>>(bytes.begin(), bytes.end());
            return;
        }
    }
    Kind kind{};
    if (stage_config::identify(bytes, &kind)) {
        config.members.push_back({std::string{name} + " (" + stage_config::kind_name(kind) + ")", kind,
                                  std::make_shared<const std::vector<std::uint8_t>>(bytes.begin(), bytes.end())});
        return;
    }
    if (depth >= 3) return;
    const auto slots = texture_reencode::read_pac_slots(std::as_bytes(bytes));
    if (!slots) return;
    for (std::size_t slot = 0; slot < slots->size(); ++slot) {
        const auto& extent = (*slots)[slot];
        if (extent.offset == 0U || extent.size == 0U) continue;
        collect(std::string{name} + " / slot " + std::to_string(slot),
                bytes.subspan(static_cast<std::size_t>(extent.offset), static_cast<std::size_t>(extent.size)),
                depth + 1, config);
    }
}

[[nodiscard]] std::array<std::uint8_t, 3> rgb3(Rgb c) noexcept { return {c.r, c.g, c.b}; }

}  // namespace

std::shared_ptr<const StageConfig> load_stage_config(std::string_view name, std::span<const std::uint8_t> bytes) {
    auto config = std::make_shared<StageConfig>();
    config->name = std::string{name};
    collect(name, bytes, 0, *config);
    if (config->members.empty()) return nullptr;
    config->receipt = preflight::receive("stage configuration", name, bytes);
    for (std::size_t member = 0; member < config->members.size(); ++member) {
        const auto& m = config->members[member];
        auto markers = read_markers(m.kind, *m.bytes);
        for (auto& marker : markers) {
            marker.member = member;
            config->markers.push_back(std::move(marker));
        }
    }
    float min_x = std::numeric_limits<float>::max(), max_x = std::numeric_limits<float>::lowest();
    float min_z = min_x, max_z = max_x;
    for (const auto& marker : config->markers) {
        for (const auto& p : marker.points) {
            if (!std::isfinite(p.x) || !std::isfinite(p.z)) continue;
            min_x = std::min(min_x, p.x); max_x = std::max(max_x, p.x);
            min_z = std::min(min_z, p.z); max_z = std::max(max_z, p.z);
        }
    }
    if (min_x <= max_x) config->extent = std::max({max_x - min_x, max_z - min_z, 1.0F});
    return config;
}

void set_current(StageSlot slot, std::shared_ptr<const StageConfig> config) noexcept {
    const std::lock_guard lock{g_mutex};
    g_current[static_cast<std::size_t>(slot)] = std::move(config);
    g_selected.store(-1);
}

std::shared_ptr<const StageConfig> current(StageSlot slot) noexcept {
    const std::lock_guard lock{g_mutex};
    return g_current[static_cast<std::size_t>(slot)];
}

void set_current(std::shared_ptr<const StageConfig> config) noexcept { set_current(active_slot(), std::move(config)); }

std::shared_ptr<const StageConfig> current() noexcept { return current(active_slot()); }

void set_visible(bool visible) noexcept { g_visible.store(visible); }
bool visible() noexcept { return g_visible.load(); }
void set_selected(int marker) noexcept { g_selected.store(marker); }
int selected() noexcept { return g_selected.load(); }

Overlay build_overlay(const StageConfig& config, int selected_marker, int only) {
    Overlay out;
    // A post about as tall as a person on a stage of this span.
    const float post = std::clamp(config.extent * 0.04F, 10.0F, 400.0F);
    const float foot = post * 0.25F;
    for (std::size_t index = 0; index < config.markers.size(); ++index) {
        const auto& m = config.markers[index];
        if (m.points.empty() || (only >= 0 && only != static_cast<int>(m.source))) continue;
        const bool chosen = static_cast<int>(index) == selected_marker;
        const auto color = chosen ? std::array<std::uint8_t, 3>{255U, 255U, 255U} : rgb3(m.color);
        const std::uint8_t width = chosen ? 3U : 1U;
        const auto line = [&](const RoomPoint& a, const RoomPoint& b, std::uint8_t w) {
            out.lines.push_back({a, b, color, static_cast<std::uint8_t>(chosen ? 3U : w)});
        };
        switch (m.shape) {
        case Shape::Point: {
            const auto base = room(m.points.front());
            const RoomPoint top{base.x, base.y + post, base.z};
            line(base, top, 2U);
            line({base.x - foot, base.y, base.z}, {base.x + foot, base.y, base.z}, width);
            line({base.x, base.y, base.z - foot}, {base.x, base.y, base.z + foot}, width);
            if (std::isfinite(m.heading_degrees)) {
                const float radians = m.heading_degrees * 3.14159265F / 180.0F;
                const RoomPoint tip{base.x + std::sin(radians) * post * 0.6F, base.y + post * 0.1F,
                               base.z + std::cos(radians) * post * 0.6F};
                line({base.x, base.y + post * 0.1F, base.z}, tip, 2U);
            }
            out.labels.push_back({top, m.label, color});
            break;
        }
        case Shape::Area: {
            if (m.points.size() < 4U) break;
            RoomPoint centre{};
            for (std::size_t c = 0; c < 4U; ++c) {
                const auto a = room(m.points[c]);
                const auto b = room(m.points[(c + 1U) % 4U]);
                const RoomPoint a_top{a.x, a.y + m.height, a.z};
                const RoomPoint b_top{b.x, b.y + m.height, b.z};
                line(a, b, width);
                if (m.height > 0.0F) {
                    line(a_top, b_top, width);
                    line(a, a_top, width);
                }
                centre = {centre.x + a.x / 4.0F, centre.y + a.y / 4.0F, centre.z + a.z / 4.0F};
            }
            out.labels.push_back({{centre.x, centre.y + std::max(m.height, 0.0F), centre.z}, m.label, color});
            break;
        }
        case Shape::Path: {
            for (std::size_t p = 0; p + 1U < m.points.size(); ++p) line(room(m.points[p]), room(m.points[p + 1U]), 2U);
            out.labels.push_back({room(m.points.front()), m.label, color});
            break;
        }
        }
    }
    return out;
}

std::vector<RoomPoint> pick_anchors(const StageConfig& config, const Marker& marker) {
    std::vector<RoomPoint> anchors;
    if (marker.points.empty()) return anchors;
    const float post = std::clamp(config.extent * 0.04F, 10.0F, 400.0F);
    switch (marker.shape) {
    case Shape::Point: {
        const auto base = room(marker.points.front());
        anchors = {base, {base.x, base.y + post * 0.5F, base.z}, {base.x, base.y + post, base.z}};
        break;
    }
    case Shape::Area: {
        RoomPoint centre{};
        for (const auto& p : marker.points) {
            anchors.push_back(room(p));
            centre = {centre.x + p.x / 4.0F, centre.y + p.y / 4.0F, centre.z + p.z / 4.0F};
        }
        anchors.push_back(centre);
        anchors.push_back({centre.x, centre.y + std::max(marker.height, 0.0F), centre.z});
        break;
    }
    case Shape::Path:
        for (const auto& p : marker.points) anchors.push_back(room(p));
        break;
    }
    return anchors;
}

int nearest_marker(std::span<const std::optional<HierarchyScreenPoint>> anchors,
                   std::span<const std::size_t> anchor_marker, float x, float y, float max_px) {
    int best = -1;
    float best_distance = max_px * max_px;
    for (std::size_t i = 0; i < anchors.size() && i < anchor_marker.size(); ++i) {
        if (!anchors[i]) continue;
        const float dx = anchors[i]->x - x, dy = anchors[i]->y - y;
        const float distance = dx * dx + dy * dy;
        if (distance <= best_distance) {
            best_distance = distance;
            best = static_cast<int>(anchor_marker[i]);
        }
    }
    return best;
}

int stage_number(std::string_view name) noexcept {
    for (std::size_t i = 0; i + 5U <= name.size(); ++i) {
        if ((name[i] | 0x20) != 's' || (name[i + 1U] | 0x20) != 't') continue;
        int number = 0;
        std::size_t k = i + 2U;
        for (; k < i + 5U && name[k] >= '0' && name[k] <= '9'; ++k) number = number * 10 + (name[k] - '0');
        if (k == i + 5U) return number;
    }
    return -1;
}

std::optional<StageArchives> stage_archives(std::string_view name) {
    const int number = stage_number(name);
    if (number < 0) return std::nullopt;
    char stem[16]{};
    std::snprintf(stem, sizeof stem, "st%03d", number);
    char sounds[24]{};
    std::snprintf(sounds, sizeof sounds, "snd_r%03d.pac", number);
    return StageArchives{std::string{stem} + "_effect.pac", std::string{stem} + "cfg.pac", std::string{sounds}};
}

int sound_bank_number(std::string_view name) noexcept {
    for (std::size_t i = 0; i + 8U <= name.size(); ++i) {
        bool prefix = true;
        for (std::size_t k = 0; k < 5U; ++k) prefix = prefix && (name[i + k] | 0x20) == "snd_r"[k];
        if (!prefix) continue;
        int number = 0;
        std::size_t k = i + 5U;
        for (; k < i + 8U && name[k] >= '0' && name[k] <= '9'; ++k) number = number * 10 + (name[k] - '0');
        if (k == i + 8U) return number;
    }
    return -1;
}

std::vector<PlacedEffect> placed_effects(std::string_view stage_name) {
    std::vector<PlacedEffect> out;
    try {
        const auto config = current();
        if (config == nullptr) return out;
        const int ours = stage_number(stage_name), theirs = stage_number(config->name);
        if (ours >= 0 && theirs >= 0 && ours != theirs) return out;
        for (const auto& member : config->members) {
            if (member.kind != stage_config::Kind::Ste || member.bytes == nullptr) continue;
            const auto read = stage_config::read_ste(*member.bytes);
            for (const auto& record : read.document.records) {
                static constexpr std::array<char, 4> kKinds{'P', 'E', 'G', 'V'};
                if (record.kind >= kKinds.size()) continue;
                out.push_back({.kind = kKinds[record.kind], .id = record.number, .position = record.position,
                               .rotation_degrees = record.rotation_degrees, .scale = record.scale});
            }
        }
    } catch (...) {
        out.clear();
    }
    return out;
}

std::vector<SpawnPoint> spawn_points(StageSlot slot) {
    std::vector<SpawnPoint> out;
    const auto config = current(slot);
    if (config == nullptr) return out;
    for (const auto& marker : config->markers) {
        if (marker.source != Kind::Pos || marker.points.empty()) continue;
        out.push_back({marker.title, marker.points.front()});
    }
    return out;
}

bool current_matches(std::string_view stage_name) noexcept {
    try {
        const auto config = current();
        if (config == nullptr) return false;
        const int ours = stage_number(stage_name), theirs = stage_number(config->name);
        return ours < 0 || theirs < 0 || ours == theirs;
    } catch (...) {
        return false;
    }
}

std::shared_ptr<const game_lights::LightTable> stage_lights(std::string_view stage_name) {
    const auto config = current();
    if (config == nullptr) return nullptr;
    const int ours = stage_number(stage_name), theirs = stage_number(config->name);
    if (ours >= 0 && theirs >= 0 && ours != theirs) return nullptr;
    return config->lights;
}

std::optional<ViewState::Fog> stage_fog(std::string_view stage_name) {
    try {
        const auto config = current();
        if (config == nullptr) return std::nullopt;
        const int ours = stage_number(stage_name), theirs = stage_number(config->name);
        if (ours >= 0 && theirs >= 0 && ours != theirs) return std::nullopt;
        constexpr std::uint32_t kFogSection = 2U;
        for (const auto& member : config->members) {
            if (member.kind != stage_config::Kind::Sef || member.bytes == nullptr) continue;
            const auto& b = *member.bytes;
            const auto read = stage_config::read_sef(b);
            for (const auto& section : read.document.sections) {
                if (section.value != kFogSection || section.offset + 12U > b.size()) continue;
                const auto at = static_cast<std::size_t>(section.offset);
                float start = 0.0F, end = 0.0F;
                std::memcpy(&start, b.data() + at, 4U);
                std::memcpy(&end, b.data() + at + 4U, 4U);
                if (!std::isfinite(start) || !std::isfinite(end) || start == end) continue;
                // st001 writes the farther distance first (2100, 1680).
                if (start > end) std::swap(start, end);
                ViewState::Fog fog;
                fog.enabled = true;
                fog.start = start;
                fog.end = end;
                fog.near_colour = fog.far_colour = {b[at + 8U], b[at + 9U], b[at + 10U]};
                fog.near_alpha = 0.0F;
                fog.far_alpha = std::clamp(static_cast<float>(b[at + 11U]) / 128.0F, 0.0F, 1.0F);
                return fog;
            }
        }
    } catch (...) {
    }
    return std::nullopt;
}

}  // namespace dmcresource::stage_markers
