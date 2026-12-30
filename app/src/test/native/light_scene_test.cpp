// A light file as a scene of its lamps: what it shows, the bar's light
// buttons, the held lamp's card.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "dmcresource/scene_grid.h"
#include "dmcresource/inspection_format.h"
#include "dmcresource/light_scene.h"
#include "dmcresource/stage_markers.h"
#include "dmcresource/stage_room.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/session_inspection.h"
#include "dmcresource/spider/black_widow.h"
#include "dmcresource/spider/stage_actions.h"
#include "dmcresource/spider/tool_bar.h"
#include "dmcresource/view_gpu.h"
#include "dmcresource/view_renderer.h"

#undef NDEBUG
#include <cassert>

using namespace dmcresource;

namespace {

void put(std::vector<std::uint8_t>& b, int index, std::uint8_t flags, std::uint8_t type, float x, float y, float z, float falloff,
         std::uint16_t r, std::uint16_t g, std::uint16_t blue) {
    auto* at = b.data() + 0x20 + index * 0x30;
    at[0] = flags;
    at[2] = type;
    const float floats[]{x, y, z, 0.0F, falloff};
    std::memcpy(at + 0x10, floats, sizeof floats);
    const std::uint16_t rgb[]{r, g, blue};
    std::memcpy(at + 0x24, rgb, sizeof rgb);
}

std::string info(const Session* session) { return format_inspection_tree(inspect_session(session, InspectionTopic::Lights)); }

// The stage's colours under its lights: each object by the lights its own node
// chooses, a dark one below the ambient, a model by the directional ones.
void stage_colours() {
    auto table = std::make_shared<game_lights::LightTable>();
    table->static_light_count = 3;
    table->ambient = {100.0F, 100.0F, 100.0F};
    table->ambient_mask2 = {32.0F, 32.0F, 32.0F};
    const auto light = [&](std::uint8_t i, std::uint8_t flags, std::uint8_t dark, std::uint8_t type, float x, float y, std::array<std::uint16_t, 3> rgb) {
        auto& l = table->records[i];
        l = {.index = i, .active = true, .flags = flags, .colour_modifier = dark, .type = type, .position = {x, y, 0.0F}, .aux_w = 0.0F, .falloff = 1.0e-4F, .rgb = rgb};
    };
    light(0, 3, 0, 0, 0.0F, 50.0F, {255, 0, 0});     // red over the first object, chosen within 100
    light(1, 3, 1, 0, 1000.0F, 50.0F, {255, 255, 255});  // dark over the second
    light(2, 2, 0, 1, 0.0F, 500.0F, {0, 200, 0});    // the sun, for models
    stage_room::Room room;
    const auto object = [&](float x, bool model) {
        room.lit_objects.push_back({room.mesh.vertices.size(), 1U, {x, 0.0F, 0.0F}, model});
        room.mesh.vertices.push_back({x, 0.0F, 0.0F});
        room.mesh.normal0.push_back({0.0F, 1.0F, 0.0F});
        room.mesh.color0.push_back({128, 128, 128, 77});
    };
    object(0.0F, false);
    object(1000.0F, false);
    object(5000.0F, false);
    object(0.0F, true);
    const auto lit = stage_room::lit_colours(room, table);
    assert(lit && lit->rgba.size() == 4U && stage_room::lit_colours(room, table) == lit);
    // 256 * (128 / 255) * light / 255; the red one adds 50 units of facing.
    assert(lit->rgba[0][0] == 76 && lit->rgba[0][1] == 50 && lit->rgba[0][3] == 77);
    assert(lit->rgba[1][0] == 25 && lit->rgba[1][2] == 25);
    assert(lit->rgba[2][0] == 50);
    assert(lit->rgba[3][0] == 32 && lit->rgba[3][1] == 232);
    assert(!stage_room::lit_colours(room, nullptr) && room.mesh.color0[0][0] == 128);
}

// A model takes its lights where its node stands (ViewState::light_query),
// not at its middle: a lamp that reaches only the one lights it only from there.
void model_point() {
    auto table = std::make_shared<game_lights::LightTable>();
    auto& lamp = table->records[0];
    lamp.index = 0;
    lamp.active = true;
    lamp.flags = 2U;
    lamp.rgb = {255U, 0U, 0U};
    lamp.position = {0.0F, 900.0F, 0.0F};
    lamp.falloff = 1.0e-4F;  // chosen within 100
    Mesh mesh;
    mesh.vertices = {{-50.0F, 0.0F, 0.0F}, {50.0F, 0.0F, 0.0F}, {0.0F, 100.0F, 0.0F}};
    mesh.normal0.assign(3U, {0.0F, 0.0F, 1.0F});
    mesh.uv0.assign(3U, {0.5F, 0.5F});
    mesh.indices = {0U, 1U, 2U, 0U, 2U, 1U};
    const std::vector<ImagePreview> textures{light_scene::white()};
    const std::vector<std::uint32_t> slots{0U, 0U};
    const auto draw = [&](std::optional<Vec3> query) {
        ViewState view;
        view.stage_lights = table;
        view.light_query = query;
        return render_view(mesh, 160, 120, view, nullptr, &slots, &textures).pixels;
    };
    const bool before = game_lights_enabled();
    set_game_lights_enabled(true);
    const auto middle = draw(std::nullopt);
    assert(draw(Vec3{0.0F, 50.0F, 0.0F}) == middle && draw(Vec3{0.0F, 850.0F, -40.0F}) != middle);
    set_game_lights_enabled(before);
}

}  // namespace

int main() {
    {
        // A damaged item table: an item 1e36 away. The grid has to end.
        std::vector<std::uint8_t> items(64);
        const float places[2][3]{{-620.0F, 220.0F, -430.0F}, {668.0F, 130.0F, 2.0768e36F}};
        std::memcpy(items.data(), "ITM\0\1\0\2\0", 8);
        for (std::size_t i = 0; i < 2U; ++i) {
            items[16U + i * 20U] = static_cast<std::uint8_t>(3U + i * 8U);
            std::memcpy(items.data() + 20U + i * 20U, places[i], sizeof places[i]);
        }
        const auto far = open_session("items.itm", items.data(), items.size());
        assert(far != nullptr);
        std::vector<OverlayLine> lines;
        std::vector<OverlayLabel> numbers;
        for (const Vec3 high : {Vec3{1.0F, 0.0F, 2.0e36F}, Vec3{3.0e38F, 0.0F, 1.0F}, Vec3{1.0e9F, 0.0F, 1.0e9F}}) {
            const Vec3 low{high.x > 1.0e8F ? high.x - 1.0F : 0.0F, 0.0F, high.z > 1.0e8F ? high.z * 0.999999F : 0.0F};
            draw_grid(grid_around(low, high, 0.0F), lines, numbers);
        }
        assert(lines.size() < 400U);
        assert(grid_lines(1.0e9F, 1.0e9F + 500.0F, 10.0F).size() <= 64U && grid_lines(-10.0F, 10.0F, 5.0F).size() == 5U);
    }
    stage_colours();
    std::vector<std::uint8_t> file(0x920);
    std::memcpy(file.data(), "LIG2", 4);
    put(file, 0, 2, 1, 10000.0F, 5000.0F, 1000.0F, 0.0F, 240, 144, 104);
    put(file, 3, 3, 0, 350.0F, 350.0F, 3000.0F, 1.0e-6F, 29, 19, 0);
    put(file, 7, 1, 0, 3000.0F, 400.0F, 2000.0F, 4.0e-6F, 84, 76, 67);

    const auto session = open_session("slot1.lig", file.data(), file.size());
    assert(session && session->renderable && session->lights->file);
    const auto table = light_scene::lights(session.get());
    const auto& records = table->records;
    assert(std::lround(light_scene::reach(records[3])) == 1000 && std::lround(light_scene::reach(records[7])) == 500);
    assert(light_scene::reach(records[0]) == 0.0F);
    // Point lights stand in their own place; the far directional one is drawn nearer, on its side.
    const Vec3 lamp = light_scene::drawn_at(*table, records[7]), sun = light_scene::drawn_at(*table, records[0]);
    assert(lamp.x == 3000.0F && lamp.y == 400.0F && lamp.z == 2000.0F && sun.x > 3000.0F && sun.x < 9000.0F && sun.y > 400.0F);

    // The bar: three buttons, and no others that make no sense here.
    using spider::Tool;
    const auto button = [&](Tool id) -> const spider::ToolButton* {
        static std::vector<spider::ToolButton> bar;
        bar = spider::tool_bar(session.get(), {});
        for (const auto& b : bar) if (b.id == id) return &b;
        return nullptr;
    };
    assert(button(Tool::lights) && button(Tool::lights)->on && button(Tool::light_before) && button(Tool::light_next));
    assert(button(Tool::reset) && button(Tool::fly) && button(Tool::info) && !button(Tool::export_png) && !button(Tool::break_room));

    const auto draw = [&] { return render_session(session.get(), 480, 360, 0.4F, 0.3F, 1.0F, 0U).pixels; };
    const auto everything = draw();
    // Through the lights by record order, past the last back to all of them.
    assert(light_scene::step(session.get(), 1).starts_with("Light 0 (1 of 3): directional at 10000, 5000, 1000"));
    assert(light_scene::step(session.get(), 1) == "Light 3 (2 of 3): point at 350, 350, 3000, reach 1000, RGB 29 19 0");
    assert(session->lights->selected == 3 && draw() != everything && info(session.get()).find("Light 3 (chosen)") != std::string::npos);
    assert(light_scene::step(session.get(), 1).starts_with("Light 7 (3 of 3)"));
    assert(light_scene::step(session.get(), 1).starts_with("All lights") && session->lights->selected == -1 && draw() == everything);
    assert(light_scene::step(session.get(), -1).starts_with("Light 7") && light_scene::step(session.get(), -1).starts_with("Light 3"));

    // The chosen lamp is in the middle of the view: a finger there holds it.
    const auto held = spider::actions::hold_view(session.get(), 480, 360, 0.4F, 0.3F, 1.0F, 0U, {}, 240.0F, 180.0F, false, false);
    assert(held.step == spider::actions::ShellStep::ShowMarkerCard && held.marker == light_scene::kFirstMarker + 3);
    const auto card = spider::actions::marker_card(held.marker);
    assert(card.title == "Light 3" && card.rows.size() >= 6U && card.rows[3].second == "350, 350, 3000" && card.actions.size() == 2U);
    (void)light_scene::step(session.get(), 1);
    assert(spider::actions::run_marker_card_action(held.marker, card.actions.front().id, nullptr).ok && session->lights->selected == 3);
    // Chosen from its card it lights the scene alone, as with the buttons.
    const auto from_card = draw();
    (void)light_scene::step(session.get(), 1);
    assert(light_scene::step(session.get(), -1).starts_with("Light 3") && draw() == from_card);
    assert(spider::actions::marker_card(light_scene::kFirstMarker + 5).title.empty());

    // Lamps with their reach, alone, hidden.
    assert(light_scene::view(session.get()) == light_scene::View::reach);
    // Those of the stage (flags 1, 3), then of the characters (1, 2): the
    // buttons and the finger go through the shown ones only.
    assert(light_scene::next_view(session.get()) == "Lights of the stage: 2 of 3" && session->lights->selected == 3);
    // The scene keeps a texture slot for each triangle in every view.
    assert(session->render_triangle_texture_slots.size() == session->render_mesh.indices.size() / 3U);
    assert(light_scene::step(session.get(), 1).starts_with("Light 7") && light_scene::step(session.get(), 1).starts_with("All lights"));
    assert(light_scene::step(session.get(), 1).starts_with("Light 3"));
    assert(light_scene::next_view(session.get()) == "Lights of the characters: 2 of 3" && session->lights->selected == -1);
    assert(light_scene::step(session.get(), 1).starts_with("Light 0") && light_scene::step(session.get(), 1).starts_with("Light 7"));
    assert(light_scene::next_view(session.get()) == "Lights" && button(Tool::lights)->on);
    assert(light_scene::next_view(session.get()) == "Lights hidden" && !button(Tool::lights)->on && session->lights->selected == -1);
    assert(light_scene::next_view(session.get()).starts_with("Lights and how far"));
    assert(info(session.get()).find("Position (x, y, z): 350, 350, 3000") != std::string::npos);

    // In an archive without a model: the same scene, its files still there; the
    // card leads to the file itself.
    const auto pac = [](const std::vector<std::vector<std::uint8_t>>& files) {
        std::vector<std::uint8_t> out(0x40);
        std::memcpy(out.data(), "PAC\0", 4);
        const auto word = [&out](std::size_t at, std::size_t v) { const auto u = static_cast<std::uint32_t>(v); std::memcpy(out.data() + at, &u, 4); };
        word(4, files.size());
        for (std::size_t i = 0; i < files.size(); ++i) {
            word(8U + i * 4U, out.size());
            out.insert(out.end(), files[i].begin(), files[i].end());
        }
        return out;
    };
    const auto archive = pac({file});
    const auto config = open_session("st001cfg.pac", archive.data(), archive.size());
    assert(config && config->renderable && !config->children.empty() && light_scene::lights(config.get()));
    assert(light_scene::step(config.get(), -1).starts_with("Light 7"));
    const auto lamp7 = spider::actions::hold_view(config.get(), 480, 360, 0.4F, 0.3F, 1.0F, 0U, {}, 240.0F, 180.0F, false, false);
    const auto lamp7_card = spider::actions::marker_card(lamp7.marker);
    assert(lamp7.marker == light_scene::kFirstMarker + 7 && lamp7_card.actions.size() == 3U && lamp7_card.actions[1].label == "Open file");
    std::unique_ptr<Session> opened;
    assert(spider::actions::run_marker_card_action(lamp7.marker, lamp7_card.actions[1].id, &opened).step == spider::actions::ShellStep::OpenSession);
    assert(opened && opened->lights->file && opened->lights->selected == 7 && opened->children.empty());
    const auto lit = render_session(opened.get(), 480, 360, 0.4F, 0.3F, 1.0F, 0U).pixels;
    (void)light_scene::step(opened.get(), -1);
    assert(light_scene::step(opened.get(), 1).starts_with("Light 7") && render_session(opened.get(), 480, 360, 0.4F, 0.3F, 1.0F, 0U).pixels == lit);
    // Two tables: neither is the archive's.
    const auto both = pac({file, file});
    const auto two = open_session("two.pac", both.data(), both.size());
    assert(two && !two->renderable && !light_scene::lights(two.get()));

    // No light on: the scene shows the ambient light alone.
    std::vector<std::uint8_t> dark(0x920);
    std::memcpy(dark.data(), "LIG2", 4);
    const auto none = open_session("dark.lig", dark.data(), dark.size());
    assert(none && none->renderable && light_scene::step(none.get(), 1).starts_with("No lamps"));
    assert(!light_scene::overlay(*light_scene::lights(none.get()), light_scene::View::reach, -1, true).labels.empty());

    // A lamp far outside the others is drawn at their edge and leaves the
    // floor to them; two lamps far apart are both a stage's own.
    game_lights::LightTable spread;
    for (int i = 0; i < 5; ++i) {
        game_lights::LightRecord r{};
        r.index = i;
        r.active = true;
        r.flags = 3U;
        r.rgb = {200U, 100U, 50U};
        r.position = {static_cast<float>(i) * 500.0F, 300.0F, 0.0F};
        spread.records[static_cast<std::size_t>(i)] = r;
    }
    spread.records[4].position = {-200000.0F, 49500.0F, -200000.0F};
    const Vec3 edge = light_scene::drawn_at(spread, spread.records[4]);
    assert(edge.x < 750.0F && edge.x > -5000.0F && edge.z < 0.0F && edge.z > -5000.0F);
    assert(light_scene::drawn_at(spread, spread.records[3]).x == 1500.0F);
    for (const auto& v : light_scene::lamps(spread, -1).vertices) assert(std::fabs(v.x) < 8000.0F && std::fabs(v.z) < 8000.0F);
    game_lights::LightTable pair;
    pair.records[0] = spread.records[0];
    pair.records[1] = spread.records[4];
    pair.records[1].index = 1;
    assert(light_scene::drawn_at(pair, pair.records[1]).x == -200000.0F);
    assert(light_scene::step(nullptr, 1) == "This file has no lights");
    model_point();

    std::cout << "light scene: ok\n";
}
