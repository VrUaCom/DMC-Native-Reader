#include "dmcresource/motion/enemy_effects.h"
#include "dmcresource/motion/action_effects.h"
#include "dmcresource/spider/stage_actions.h"

#include <algorithm>
#include <cctype>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <utility>

#include "dmcresource/demo_session.h"
#include "dmcresource/stage_slot.h"
#include "dmcresource/effect_spawn_sites.h"
#include "dmcresource/motion/motion_player.h"
#include "dmcresource/spider/cpp23_language.h"
#include "dmcresource/stage_markers.h"
#include "dmcresource/stage_room.h"

namespace dmcresource::spider::actions {
namespace {

namespace crusader = dmcresource::spider::crusader;
namespace spider_cpp = dmcresource::spider::cpp23;

// ---- load: read members -> place markers -> publish ----------------------

constexpr crusader::OperationId kReadMembers = 1U;
constexpr crusader::OperationId kPublish = 2U;

struct LoadState final {
    std::string_view name;
    std::span<const std::uint8_t> bytes;
    std::shared_ptr<const stage_markers::StageConfig> config;
};

bool read_members(LoadState& s, std::uint32_t) noexcept {
    try {
        // Members found in the archive (or the one member) and every marker
        // they place, in stage space.
        s.config = stage_markers::load_stage_config(s.name, s.bytes);
        return s.config != nullptr;
    } catch (...) {
        return false;
    }
}

bool publish(LoadState& s, std::uint32_t) noexcept {
    if (s.config == nullptr) return false;
    stage_markers::set_current(s.config);
    stage_markers::set_visible(true);
    return true;
}

const crusader::Builder& load_plan() {
    static const crusader::Builder plan = [] {
        crusader::Builder b;
        const auto read = b.add(kReadMembers, 0U, crusader::Domain::cpu, {}, "read members");
        b.add(kPublish, 0U, crusader::Domain::cpu, {read}, "publish");
        return b;
    }();
    return plan;
}

constexpr std::array k_load_bindings{
    spider_cpp::bind<LoadState, &read_members>(kReadMembers),
    spider_cpp::bind<LoadState, &publish>(kPublish),
};

// Every outcome through one constructor, so no field is left to chance.
[[nodiscard]] ActionOutcome outcome(bool ok, ShellStep step = ShellStep::None, std::string message = {},
                                    int marker = -1, std::string title = {}) {
    ActionOutcome out;
    out.ok = ok;
    out.step = step;
    out.message = std::move(message);
    out.marker = marker;
    out.title = std::move(title);
    return out;
}

[[nodiscard]] SoundPcm no_samples() {
    SoundPcm out;
    out.message = "This sound holds no samples";
    return out;
}

// Menu and card ids the shell sends back.
constexpr int kMenuLoad = 1;
constexpr int kMenuToggle = 2;
constexpr int kMenuRemove = 3;
constexpr int kCardOpenFile = 1;
constexpr int kCardClose = 2;
constexpr int kCardGameCamera = 3;
constexpr int kCardGoTo = 4;
// The files of a "Belongs with" card: this and the file's number in its group.
constexpr int kLinkFirst = 1000;

// The spawn point (POS record) the stage's view starts at; -1 the first.
std::atomic<int> g_start_spawn{-1};
// The base room's chosen spawn point (choose_base_spawn); -1 none.
std::atomic<int> g_base_spawn{-1};

[[nodiscard]] ActionOutcome toggle_markers() {
    const bool show = !stage_markers::visible();
    stage_markers::set_visible(show);
    return outcome(true, ShellStep::None,
                   show ? "Stage config shown: " + stage_config_summary() : std::string{"Stage config hidden"});
}

}  // namespace

ActionOutcome load_stage_config(std::string_view name, const std::uint8_t* bytes, std::size_t size) noexcept {
    try {
        LoadState state{.name = name,
                        .bytes = std::span<const std::uint8_t>{bytes, bytes == nullptr ? 0U : size},
                        .config = nullptr};
        const auto report = spider_cpp::execute(load_plan().build(), k_load_bindings, state);
        if (!report.ok()) {
            // How much arrived tells a failed read (0 bytes) from a file of
            // another kind.
            // Its first bytes tell what it is instead (a stage configuration
            // archive starts "PAC").
            std::string start;
            for (std::size_t i = 0; bytes != nullptr && i < size && i < 8U; ++i) {
                char hex[4]{};
                std::snprintf(hex, sizeof hex, "%02X ", bytes[i]);
                start += hex;
            }
            std::string text;
            for (std::size_t i = 0; bytes != nullptr && i < size && i < 4U; ++i) {
                text += bytes[i] >= 0x20U && bytes[i] < 0x7FU ? static_cast<char>(bytes[i]) : '.';
            }
            // The Reader's own diagnostics log, written over a file picked for
            // stage effects by v72-v134 (both pickers had one request code).
            const std::string_view head{reinterpret_cast<const char*>(bytes == nullptr ? nullptr : bytes),
                                        bytes == nullptr ? 0U : std::min<std::size_t>(size, 256U)};
            if (head.starts_with("[20") && head.find(" build=") != std::string_view::npos &&
                head.find(" route=") != std::string_view::npos) {
                return outcome(false, ShellStep::None,
                               std::string{name} +
                                   " holds the Reader's diagnostics log, not the stage file: an earlier "
                                   "version wrote it over a file picked for stage effects. Copy the "
                                   "original from the game again.");
            }
            return outcome(false, ShellStep::None,
                           "No stage configuration in " + std::string{name} + " (" +
                               std::to_string(bytes == nullptr ? 0U : size) + " bytes read" +
                               (start.empty() ? std::string{} : ", starts " + start + "\"" + text + "\"") +
                               "; a stNNNcfg.pac or a POS / EVE / CAM / ITM / STE / EST / SEF file)");
        }
        // The base room shows no markers: its configuration brings light,
        // fog and effects, and its spawn points are a list in Settings.
        if (active_slot() == StageSlot::base) {
            return outcome(true, ShellStep::None,
                           "Base room config: " + stage_config_summary() +
                               ". Its light, fog and effects are in the room; Settings \u2192 Base room \u2192 "
                               "Spawn point puts the model on one.");
        }
        // The view starts again at the configuration's first spawn point.
        g_start_spawn.store(-1);
        return outcome(true, ShellStep::ResetView,
                       "Stage config: " + stage_config_summary() + ". Hold a marker to see it.");
    } catch (...) {
        return {};
    }
}

ActionOutcome stage_config_tool() noexcept {
    try {
        if (stage_markers::current() == nullptr) return outcome(true, ShellStep::PickStageConfig);
        return toggle_markers();
    } catch (...) {
        return {};
    }
}

Menu stage_config_menu() {
    Menu menu;
    menu.title = "Stage config";
    if (stage_markers::current() == nullptr) {
        menu.message = "Spawn points, event and camera zones, items and stage elements of a stNNNcfg.pac, "
                       "drawn over the stage.";
        menu.items = {{kMenuLoad, "Load a stage config"}};
        return menu;
    }
    menu.message = stage_config_summary();
    menu.items = {{kMenuLoad, "Load another"},
                  {kMenuToggle, stage_markers::visible() ? "Hide" : "Show"},
                  {kMenuRemove, "Remove"}};
    return menu;
}

ActionOutcome run_stage_config_menu(int id) noexcept {
    try {
        switch (id) {
        case kMenuLoad: return outcome(true, ShellStep::PickStageConfig);
        case kMenuToggle:
            if (stage_markers::current() == nullptr) return {};
            return toggle_markers();
        case kMenuRemove:
            stage_markers::set_current(nullptr);
            return outcome(true, ShellStep::None, "Stage config removed");
        default: return {};
        }
    } catch (...) {
        return {};
    }
}

ActionOutcome hold_view(const Session* session, int width, int height, float yaw, float pitch, float zoom,
                        std::uint32_t render_flags, const ViewControls& controls, float x, float y, bool joints,
                        bool scrub) noexcept {
    try {
        if (session == nullptr) return {};
        const auto pick = pick_session(session, width, height, yaw, pitch, zoom, render_flags, controls, x, y);
        if (pick.marker >= 0) {
            if (pick.marker < light_scene::kFirstMarker) stage_markers::set_selected(pick.marker);
            return outcome(true, ShellStep::ShowMarkerCard, {}, pick.marker);
        }
        auto out = outcome(true);
        if (joints && !pick.joint_name.empty()) out.message = "\xF0\x9F\xA6\xB4 " + pick.joint_name;
        if (scrub && motion::has_motion(session)) {
            out.step = ShellStep::StartScrub;
            out.message = out.message.empty() ? std::string{"Scrub: drag sideways"} : out.message + " \xC2\xB7 drag to scrub";
        }
        return out;
    } catch (...) {
        return {};
    }
}

MarkerCard marker_card(int marker) {
    MarkerCard card;
    if (marker >= file_links::kMarker) {
        auto list = file_links::card();
        card.title = std::move(list.title);
        for (auto& [file, label] : list.files) card.actions.push_back({kLinkFirst + file, std::move(label)});
        return card;
    }
    if (marker >= place_scene::kFirstMarker) {
        const auto config = place_scene::held();
        const auto index = static_cast<std::size_t>(marker - place_scene::kFirstMarker);
        if (config == nullptr || index >= config->markers.size()) return card;
        const auto& m = config->markers[index];
        card.title = m.title;
        card.rows = m.fields;
        if (m.member < config->members.size()) card.rows.emplace_back("File", config->members[m.member].name);
        card.actions = {{kCardGoTo, "Turn about it"}};
        if (config->members.size() > 1U) card.actions.push_back({kCardOpenFile, "Open file"});
        card.actions.push_back({kCardClose, "Close"});
        return card;
    }
    if (marker >= light_scene::kFirstMarker) {
        auto light = light_scene::card(marker);
        if (light.title.empty()) return card;
        card.title = std::move(light.title);
        card.rows = std::move(light.rows);
        card.actions = {{kCardGoTo, "Turn about it"}};
        if (light.file) card.actions.push_back({kCardOpenFile, "Open file"});
        card.actions.push_back({kCardClose, "Close"});
        return card;
    }
    const auto config = stage_markers::current();
    if (config == nullptr || marker < 0 || static_cast<std::size_t>(marker) >= config->markers.size()) return card;
    const auto& m = config->markers[static_cast<std::size_t>(marker)];
    card.title = m.title;
    card.rows = m.fields;
    if (m.member < config->members.size()) card.rows.emplace_back("File", config->members[m.member].name);
    card.actions = {{kCardOpenFile, "Open file"}, {kCardClose, "Close"}};
    // A spawn point: the view the game's camera has of it.
    if (m.source == stage_config::Kind::Pos && !m.points.empty()) {
        card.actions.insert(card.actions.begin(), {kCardGameCamera, "Game camera"});
    }
    return card;
}

ActionOutcome run_marker_card_action(int marker, int id, std::unique_ptr<Session>* opened) noexcept {
    try {
        if (marker >= file_links::kMarker) {
            if (id < kLinkFirst) return outcome(true);
            std::string title;
            auto file = file_links::open(id - kLinkFirst, &title);
            if (file == nullptr || opened == nullptr) return outcome(false, ShellStep::None, "Could not open the file");
            *opened = std::move(file);
            return outcome(true, ShellStep::OpenSession, {}, -1, std::move(title));
        }
        if (marker >= place_scene::kFirstMarker && id != kCardOpenFile) {
            const auto text = id == kCardGoTo ? place_scene::turn_about() : std::string{};
            if (id != kCardGoTo) place_scene::release();
            return outcome(true, ShellStep::None, text);
        }
        if (marker >= light_scene::kFirstMarker && marker < place_scene::kFirstMarker) {
            if (id == kCardOpenFile) {
                auto file = light_scene::open_file(marker);
                if (file == nullptr || opened == nullptr) return outcome(false, ShellStep::None, "Could not open the file");
                *opened = std::move(file);
                return outcome(true, ShellStep::OpenSession, {}, -1, "Lights \xC2\xB7 file");
            }
            return outcome(true, ShellStep::None, id == kCardGoTo ? light_scene::choose(marker) : std::string{});
        }
        if (id == kCardGameCamera) {
            const auto config = stage_markers::current();
            stage_markers::set_selected(-1);
            if (config == nullptr || marker < 0 || static_cast<std::size_t>(marker) >= config->markers.size()) {
                return outcome(false);
            }
            const auto& m = config->markers[static_cast<std::size_t>(marker)];
            g_start_spawn.store(static_cast<int>(m.record));
            return outcome(true, ShellStep::ResetView, m.title + ": the game's camera");
        }
        if (id == kCardOpenFile) {
            const auto card = marker_card(marker);
            auto file = open_stage_marker_file(marker);
            if (marker >= place_scene::kFirstMarker) place_scene::release();
            else stage_markers::set_selected(-1);
            if (file == nullptr || opened == nullptr) return outcome(false, ShellStep::None, "Could not open the file");
            *opened = std::move(file);
            return outcome(true, ShellStep::OpenSession, {}, -1, card.title + " \xC2\xB7 file");
        }
        // Close, or the card dismissed.
        stage_markers::set_selected(-1);
        return outcome(true);
    } catch (...) {
        return {};
    }
}

namespace {

// "V 488 · 6 parts · 1.6 s · stage bank · in the game: CEm034Shl04"
std::string effect_title(const EffectChoice& choice) {
    std::string title(1, choice.kind);
    title += " " + std::to_string(choice.id);
    if (choice.parts > 0) title += " \xC2\xB7 " + std::to_string(choice.parts) + (choice.parts == 1 ? " part" : " parts");
    char seconds[32];
    std::snprintf(seconds, sizeof(seconds), " \xC2\xB7 %.1f s", static_cast<double>(choice.frames) / 60.0);
    title += seconds;
    // A bank that did not come with the file itself: which one.
    if (choice.source != EffectChoice::Source::own) {
        title += " \xC2\xB7 " + (choice.bank.empty() ? std::string(choice.source == EffectChoice::Source::stage    ? "stage bank"
                                                                     : choice.source == EffectChoice::Source::common ? "common bank"
                                                                                                                     : "cutscene bank")
                                                       : choice.bank);
    }
    const auto owners = effect_sites::owners(choice.kind, choice.id);
    if (!owners.empty()) {
        title += " \xC2\xB7 in the game: ";
        for (std::size_t i = 0U; i < owners.size() && i < 3U; ++i) {
            if (i != 0U) title += ", ";
            title += owners[i];
        }
        if (owners.size() > 3U) title += " +" + std::to_string(owners.size() - 3U);
    }
    return title;
}

}  // namespace

Menu effect_menu(const Session* session) {
    Menu menu;
    const auto choices = effect_choices(session);
    // A list cannot carry a message: the title says where it plays, and
    // "in the game" on a row names the classes whose code starts it.
    menu.title = "Play an effect (" + std::to_string(choices.size()) + "): at the feet, looping";
    if (session != nullptr && session->launched_effect) {
        const auto& playing = *session->launched_effect;
        menu.items.push_back({-1, "\xE2\x96\xA0 Stop " + std::string(1, playing.kind) + " " + std::to_string(playing.id)});
    }
    for (std::size_t i = 0U; i < choices.size(); ++i) {
        menu.items.push_back({static_cast<int>(i), effect_title(choices[i])});
    }
    return menu;
}

namespace {

// "V 764 / V 765, E 621": what an action starts, those the game picks from
// joined with a stroke.
std::string started_effects(const Session& session, const motion::ScriptActionEntry& entry) {
    std::vector<std::string> names;
    const auto add = [&names](char kind, std::uint16_t id, bool another) {
        const std::string name = std::string(1, kind) + " " + std::to_string(id);
        for (const auto& known : names) if (known.find(name) != std::string::npos) return;
        if (another && !names.empty()) names.back() += " / " + name;
        else names.push_back(name);
    };
    for (const auto& row : motion::action_effects_of(session.archive_name)) {
        if (row.script_slot != entry.script_slot || row.bank != entry.bank || row.action != entry.action) continue;
        if (!session.enemy_class.empty() && session.enemy_class != row.owner) continue;
        add(row.kind, row.id, row.choices > 1U && row.choice > 0U);
    }
    for (const auto& event : motion::em000_command_events(session.enemy_class)) {
        if (event.bank != entry.bank || event.action != entry.action) continue;
        for (const auto& spawn : motion::em000_event_spawns())
            if (spawn.code == event.code) add(spawn.kind, spawn.id, false);
    }
    std::string out;
    for (std::size_t i = 0U; i < names.size() && i < 6U; ++i) out += (i == 0U ? "" : ", ") + names[i];
    if (names.size() > 6U) out += " +" + std::to_string(names.size() - 6U);
    return out;
}

}  // namespace

Menu action_menu(const Session* session) {
    Menu menu;
    const auto list = motion::script_action_list(session);
    menu.title = "Actions (" + std::to_string(list.size()) + "): what the scripts can play";
    bool several = false;
    for (const auto& entry : list) several = several || entry.script_index != list.front().script_index;
    for (std::size_t i = 0U; i < list.size(); ++i) {
        const auto& entry = list[i];
        std::string label = several ? "S" + std::to_string(entry.script_slot) + " \xC2\xB7 " : std::string{};
        label += std::to_string(entry.bank) + "/" + std::to_string(entry.action);
        if (!entry.motion_index) {
            label += " \xC2\xB7 motion " + std::to_string(entry.motion_id) + " is not loaded";
            menu.items.push_back({static_cast<int>(i), std::move(label)});
            continue;
        }
        if (const float frames = motion::motion_frames(session->motion_library[*entry.motion_index].bytes); frames > 0.0F) {
            char seconds[32];
            std::snprintf(seconds, sizeof(seconds), " \xC2\xB7 %.1f s", static_cast<double>(frames) / 60.0);
            label += seconds;
        }
        if (entry.loops) label += " \xC2\xB7 loops";
        label += " \xC2\xB7 motion " + std::to_string(entry.motion_id);
        if (const auto effects = started_effects(*session, entry); !effects.empty()) label += " \xC2\xB7 \xE2\x9C\xA8 " + effects;
        menu.items.push_back({static_cast<int>(i), std::move(label)});
    }
    return menu;
}

std::string play_action(Session* session, int id) noexcept {
    try {
        const auto list = motion::script_action_list(session);
        if (id < 0 || static_cast<std::size_t>(id) >= list.size()) return "That action is not loaded any more";
        const auto& entry = list[static_cast<std::size_t>(id)];
        const auto report = motion::load_script_action(session, entry.script_index, entry.bank, entry.action);
        session->chosen_motion = report.ok ? Session::ChosenMotion{1, id, -1} : Session::ChosenMotion{};
        return report.detail;
    } catch (...) {
        return {};
    }
}

ActionOutcome play_effect(Session* session, int id) noexcept {
    try {
        ActionOutcome out;
        if (id < 0) {
            stop_launched_effect(session);
            out.ok = true;
            out.message = "Effect stopped";
            return out;
        }
        const auto choices = effect_choices(session);
        const auto i = static_cast<std::size_t>(id);
        if (i >= choices.size() || !launch_effect(session, choices[i])) {
            out.message = "That effect is not loaded any more";
            return out;
        }
        out.ok = true;
        out.message = "\xE2\x96\xB6 " + effect_title(choices[i]);
        return out;
    } catch (...) {
        return {};
    }
}

Menu sound_menu(const Session* session) {
    Menu menu;
    menu.title = "Play which sound";
    const auto count = session_sound_count(session);
    for (std::size_t i = 0; i < count; ++i) {
        menu.items.push_back({static_cast<int>(i), session_sound_title(session, i)});
    }
    return menu;
}

SoundPcm sound_pcm(const Session* session, int index) noexcept {
    try {
        if (index < 0) return no_samples();
        SoundPcm out;
        const auto i = static_cast<std::size_t>(index);
        out.samples = session_sound_samples(session, i);
        out.sample_rate = session_sound_rate(session, i);
        if (out.samples.empty() || out.sample_rate == 0U) return no_samples();
        out.message = "\xE2\x96\xB6 " + session_sound_title(session, i);
        return out;
    } catch (...) {
        return no_samples();
    }
}

std::pair<int, int> export_image_size(const Session* session) noexcept {
    try {
        const auto uv = uv_map_export_size(session);
        if (uv.first > 0 && uv.second > 0) return uv;
        const auto* preview = session_active_preview(session);
        if (preview == nullptr) return {0, 0};
        return {static_cast<int>(preview->width), static_cast<int>(preview->height)};
    } catch (...) {
        return {0, 0};
    }
}

RgbaImage render_export_image(const Session* session) noexcept {
    try {
        if (uv_map_export_size(session).first > 0) return render_uv_map_export(session);
        const auto* preview = session_active_preview(session);
        if (preview == nullptr) return {};
        RgbaImage image;
        image.width = static_cast<int>(preview->width);
        image.height = static_cast<int>(preview->height);
        image.pixels = preview->rgba8;
        return image;
    } catch (...) {
        return {};
    }
}

namespace {

// The current configuration if it belongs to the stage `stage_name` (or
// either name says no stage).
[[nodiscard]] std::shared_ptr<const stage_markers::StageConfig> config_of(std::string_view stage_name) {
    auto config = stage_markers::current();
    if (config == nullptr) return nullptr;
    const int ours = stage_markers::stage_number(stage_name), theirs = stage_markers::stage_number(config->name);
    if (ours >= 0 && theirs >= 0 && ours != theirs) return nullptr;
    return config;
}

// The spawn point the view starts at: the one picked on its card, else the
// first.
[[nodiscard]] std::optional<stage_room::Spawn> config_spawn(const stage_markers::StageConfig& config) {
    const int picked = g_start_spawn.load();
    const stage_markers::Marker* first = nullptr;
    for (const auto& marker : config.markers) {
        if (marker.source != stage_config::Kind::Pos || marker.points.empty()) continue;
        if (picked >= 0 && marker.record == static_cast<std::size_t>(picked)) {
            first = &marker;
            break;
        }
        if (first == nullptr || marker.record < first->record) first = &marker;
    }
    if (first == nullptr) return std::nullopt;
    const auto& p = first->points.front();
    stage_room::Spawn spawn{.position = {p.x, p.y, p.z}};
    if (std::isfinite(first->heading_degrees)) {
        spawn.heading_degrees = first->heading_degrees;
        spawn.has_heading = true;
    }
    return spawn;
}

// The game's camera (CAM) for a player standing at `player`.
[[nodiscard]] std::optional<stage_config::CamView> config_camera(const stage_markers::StageConfig& config,
                                                                 const stage_config::Vec3& player) {
    for (const auto& member : config.members) {
        if (member.kind != stage_config::Kind::Cam || member.bytes == nullptr) continue;
        if (auto view = stage_config::cam_view_at(stage_config::read_cam_shots(*member.bytes), player)) return view;
    }
    return std::nullopt;
}

}  // namespace

namespace {

// A model in the base room, standing on a chosen spawn point: the view the
// game's camera has of it, as yaw, pitch and the zoom that gives the model
// the size it has in the game's frame (the viewer orbits at its own framing
// distance with a 0.5 rad half field of view).
std::optional<std::array<float, 3>> base_room_game_view(Session* session) {
    if (g_base_spawn.load() < 0) return std::nullopt;
    const auto config = stage_markers::current(StageSlot::base);
    if (config == nullptr || stage_room::current() == nullptr) return std::nullopt;
    const auto at = stage_room::spot_position();
    const auto cam = config_camera(*config, {at.x, at.y, at.z});
    if (!cam) return std::nullopt;
    const float dx = cam->target.x - cam->eye.x, dy = cam->target.y - cam->eye.y, dz = cam->target.z - cam->eye.z;
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    const float framing = session_camera_distance(session);
    if (!(distance > 1.0F) || !(framing > 0.0F)) return std::nullopt;
    const float flat = std::hypot(dx, dz);
    const float zoom = std::clamp(framing * std::tan(0.5F) / (distance * std::tan(cam->fov_radians * 0.5F)), 0.15F, 8.0F);
    return std::array<float, 3>{flat > 1.0e-4F ? std::atan2(dx, dz) : 0.0F, std::atan2(dy, std::max(flat, 1.0e-4F)),
                                zoom};
}

}  // namespace

bool choose_base_spawn(int index) noexcept {
    try {
        if (index < 0) {
            g_base_spawn.store(-1);
            stage_room::set_spot(stage_room::spot());
            return stage_room::current() != nullptr;
        }
        const auto points = stage_markers::spawn_points(StageSlot::base);
        if (static_cast<std::size_t>(index) >= points.size() || stage_room::current() == nullptr) return false;
        const auto& p = points[static_cast<std::size_t>(index)].position;
        stage_room::place_at({p.x, p.y, p.z});
        g_base_spawn.store(index);
        return true;
    } catch (...) {
        return false;
    }
}

int base_spawn() noexcept { return g_base_spawn.load(); }

namespace {

// The spawn points of the current configuration with a game camera, by record.
std::vector<const stage_markers::Marker*> camera_spawns(const stage_markers::StageConfig& config) {
    std::vector<const stage_markers::Marker*> out;
    for (const auto& marker : config.markers) {
        if (marker.source != stage_config::Kind::Pos || marker.points.empty()) continue;
        if (config_camera(config, marker.points.front())) out.push_back(&marker);
    }
    std::sort(out.begin(), out.end(), [](const auto* a, const auto* b) { return a->record < b->record; });
    return out;
}

}  // namespace

int game_camera_count() noexcept {
    try {
        const auto config = stage_markers::current();
        return config != nullptr ? static_cast<int>(camera_spawns(*config).size()) : 0;
    } catch (...) {
        return 0;
    }
}

ActionOutcome next_game_camera() noexcept {
    try {
        const auto config = stage_markers::current();
        if (config == nullptr) return outcome(false, ShellStep::None, "No stage configuration: no game camera");
        const auto spawns = camera_spawns(*config);
        if (spawns.empty()) return outcome(false, ShellStep::None, "This configuration has no game camera");
        // The one after the spawn point shown now (the first when none is).
        const int current = g_start_spawn.load();
        std::size_t next = 0U;
        for (std::size_t i = 0U; i < spawns.size(); ++i) {
            if (current >= 0 && spawns[i]->record == static_cast<std::size_t>(current)) {
                next = (i + 1U) % spawns.size();
                break;
            }
        }
        stage_markers::set_selected(-1);
        g_start_spawn.store(static_cast<int>(spawns[next]->record));
        return outcome(true, ShellStep::ResetView,
                       spawns[next]->title + " (" + std::to_string(next + 1U) + " / " +
                           std::to_string(spawns.size()) + "): the game's camera");
    } catch (...) {
        return outcome(false);
    }
}

namespace {
[[nodiscard]] bool same_name(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}
}  // namespace

RoomChange after_new_room(std::string_view room, std::string_view effects, std::string_view config) {
    RoomChange change;
    const auto own = stage_markers::stage_archives(room);
    if (!own) return change;
    change.keep_effects = same_name(own->effects, effects);
    change.keep_config = same_name(own->config, config);
    if (!change.keep_effects) change.find_effects = own->effects;
    if (!change.keep_config) change.find_config = own->config;
    return change;
}

std::string preset_label(std::string_view room) {
    const auto own = stage_markers::stage_archives(room);
    if (!own) return {};
    constexpr std::string_view suffix = "cfg.pac";
    const std::string& config = own->config;
    return config.size() > suffix.size() ? config.substr(0, config.size() - suffix.size()) : std::string{};
}

int base_spot_count() noexcept {
    try {
        const auto spawns = stage_markers::spawn_points(StageSlot::base);
        if (!spawns.empty()) return static_cast<int>(spawns.size());
        const auto room = stage_room::current();
        return room != nullptr ? static_cast<int>(room->spots.size()) : 0;
    } catch (...) {
        return 0;
    }
}

NextSpot next_base_spot() noexcept {
    NextSpot next;
    try {
        const auto spawns = stage_markers::spawn_points(StageSlot::base);
        if (!spawns.empty() && stage_room::current() != nullptr) {
            const int count = static_cast<int>(spawns.size());
            const int index = (g_base_spawn.load() + 1) % count;
            if (!choose_base_spawn(index)) return next;
            return {.spawn = true, .index = index, .count = count,
                    .title = spawns[static_cast<std::size_t>(index)].title};
        }
        const auto room = stage_room::current();
        if (room == nullptr || room->spots.empty()) return next;
        g_base_spawn.store(-1);
        stage_room::set_spot(stage_room::spot() + 1U);
        const int index = static_cast<int>(stage_room::spot());
        return {.spawn = false, .index = index, .count = static_cast<int>(room->spots.size()),
                .title = "Floor spot " + std::to_string(index + 1)};
    } catch (...) {
        return {};
    }
}

std::optional<std::array<float, 3>> stage_start_view(Session* session) noexcept {
    try {
        // A model in the base room: the game's camera at its spawn point.
        if (session != nullptr && session->stage == nullptr && !demo::is_demo(session)) {
            return base_room_game_view(session);
        }
        // A cutscene's scene holds its stage too; its camera is the cutscene's.
        if (session == nullptr || session->stage == nullptr || demo::is_demo(session)) return std::nullopt;
        const auto config = config_of(session->archive_name);
        const auto spawn = config != nullptr ? config_spawn(*config) : std::nullopt;
        // The game's own camera for the spawn point when the CAM has one.
        if (spawn) {
            const auto& p = spawn->position;
            if (const auto cam = config_camera(*config, {p.x, p.y, p.z})) {
                const stage_room::StartView view{.target = {cam->target.x, cam->target.y, cam->target.z},
                                                 .eye = {cam->eye.x, cam->eye.y, cam->eye.z},
                                                 .from_spawn = true};
                if (const auto angles = stage_room::frame_start(session, view)) {
                    // The viewer's zoom 1 is a 0.5 rad half field of view.
                    const float zoom = std::tan(0.5F) / std::tan(cam->fov_radians * 0.5F);
                    return std::array<float, 3>{(*angles)[0], (*angles)[1], zoom};
                }
            }
        }
        const auto view = stage_room::start_view(*session->stage, spawn);
        if (!view) return std::nullopt;
        const auto angles = stage_room::frame_start(session, *view);
        if (!angles) return std::nullopt;
        return std::array<float, 3>{(*angles)[0], (*angles)[1], 1.0F};
    } catch (...) {
        return std::nullopt;
    }
}

}  // namespace dmcresource::spider::actions
