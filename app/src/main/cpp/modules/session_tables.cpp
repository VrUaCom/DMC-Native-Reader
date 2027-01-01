#include "dmcresource/session_tables.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <span>
#include <vector>

#include "dmcresource/file_links.h"
#include "dmcresource/motion/action_effects.h"
#include "dmcresource/motion/enemy_effects.h"
#include "dmcresource/motion/motion_player.h"
#include "dmcresource/motion/motion_script.h"
#include "dmcresource/resource_session.h"

namespace dmcresource::session_tables {
namespace {

std::string fixed(float v) {
    if (!std::isfinite(v)) return "?";
    char text[48];
    std::snprintf(text, sizeof text, "%.2f", static_cast<double>(v));
    return std::string{text} == "-0.00" ? "0.00" : text;
}
std::string lower(std::string_view s) {
    std::string out{s};
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// The turn of a matrix without its scale; false when it has none to give.
bool turn_rows(const Matrix4& m, float (&rows)[3][3], float (&scale)[3]) {
    for (int r = 0; r < 3; ++r) {
        const auto at = static_cast<std::size_t>(r) * 4U;
        scale[r] = std::sqrt(m.values[at] * m.values[at] + m.values[at + 1U] * m.values[at + 1U] + m.values[at + 2U] * m.values[at + 2U]);
        if (!(scale[r] > 1.0e-8F)) return false;
        for (int c = 0; c < 3; ++c) rows[r][c] = m.values[at + static_cast<std::size_t>(c)] / scale[r];
    }
    return true;
}
std::string text_of(const Turns& t) { return fixed(t.x) + " " + fixed(t.y) + " " + fixed(t.z); }

struct Event final {
    float frame{};
    std::string words;
};

std::string script_state(const std::array<std::uint8_t, 5>& c) {
    std::string out;
    for (const auto byte : c) out += (out.empty() ? "" : " ") + std::to_string(byte);
    return out;
}

}  // namespace

Turns turns_of(const float (&m)[3][3]) noexcept {
    constexpr float kDegrees = 57.29577951308232F;
    const float level = std::hypot(m[1][2], m[2][2]);
    const float y = std::atan2(-m[0][2], level);
    // Straight up or down the turns about X and Z are one and the same.
    if (level < 1.0e-4F) return {0.0F, y * kDegrees, std::atan2(-m[1][0], m[1][1]) * kDegrees};
    return {std::atan2(m[1][2], m[2][2]) * kDegrees, y * kDegrees, std::atan2(m[0][1], m[0][0]) * kDegrees};
}

std::string joints(const Session& session, std::string_view words, std::size_t most) {
    const auto& nodes = session.scene.nodes;
    if (nodes.empty()) return {};
    std::vector<std::string> wanted;
    for (std::size_t at = 0U; at < words.size();) {
        const auto end = std::min(words.find(' ', at), words.size());
        if (end > at) wanted.push_back(lower(words.substr(at, end - at)));
        at = end + 1U;
    }
    std::string out;
    std::size_t shown = 0U, fit = 0U;
    for (std::size_t i = 0U; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        const auto name = lower(node.name);
        const bool take = wanted.empty() || std::ranges::any_of(wanted, [&](const std::string& w) {
            const bool number = std::ranges::all_of(w, [](unsigned char c) { return std::isdigit(c) != 0; });
            return number ? w == std::to_string(i) : name.find(w) != std::string::npos;
        });
        if (!take) continue;
        ++fit;
        if (shown >= most) continue;
        ++shown;
        out += std::to_string(i) + "  " + node.name + "  parent " + (node.parent >= 0 ? std::to_string(node.parent) : "none") +
               "  place " + fixed(node.world.values[12]) + " " + fixed(node.world.values[13]) + " " + fixed(node.world.values[14]);
        float own[3][3], scale[3];
        if (turn_rows(node.world, own, scale)) {
            out += "  turn " + text_of(turns_of(own));
            float parent[3][3], ignored[3];
            if (node.parent >= 0 && static_cast<std::size_t>(node.parent) < nodes.size() &&
                turn_rows(nodes[static_cast<std::size_t>(node.parent)].world, parent, ignored)) {
                float to[3][3];
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 3; ++c) to[r][c] = own[r][0] * parent[c][0] + own[r][1] * parent[c][1] + own[r][2] * parent[c][2];
                out += "  to parent " + text_of(turns_of(to));
            }
            if (std::ranges::any_of(scale, [](float s) { return std::fabs(s - 1.0F) > 0.005F; }))
                out += "  scale " + fixed(scale[0]) + " " + fixed(scale[1]) + " " + fixed(scale[2]);
        }
        out += "\n";
    }
    if (fit == 0U) return "No joint is named so; there are " + std::to_string(nodes.size()) + ", numbers 0 to " + std::to_string(nodes.size() - 1U) + ".\n";
    if (fit > shown) out += "and " + std::to_string(fit - shown) + " more: name the ones you want\n";
    return out;
}

std::string motion_events(const Session& session, std::size_t number) {
    if (number >= session.motion_library.size()) return {};
    const auto& file = session.motion_library[number];
    const float end = motion::motion_frames(file.bytes);
    std::string out = file.name + "\nLast frame " + fixed(end) + ", 60 frames a second\n";
    std::size_t actions = 0U;
    bool player = false;
    for (const auto& entry : motion::script_action_list(&session)) {
        if (entry.motion_index != number) continue;
        if (++actions > 24U) continue;
        const auto& bound = session.motion_scripts[entry.script_index];
        player = player || bound.script->nested();
        out += "\nAction " + std::to_string(entry.action) + " of bank " + std::to_string(entry.bank) + ", script of file " + std::to_string(entry.script_slot) +
               (bound.archive != 0U ? " of an added archive" : "") + (entry.loops ? ", goes round and round" : "") + "\n";
        std::vector<Event> events;
        std::string then;
        const auto add = [&events](float frame, std::string words) { events.push_back({frame, std::move(words)}); };
        if (const auto summary = bound.script->summarize(entry.bank, entry.action)) {
            if (summary->play_start != 0x7FFFU && summary->play_start != 0U) add(summary->play_start, "the script starts the motion here");
            // A state holds after the frame it waited for: from the next one on.
            for (const auto& key : summary->signals) add(std::max(0.0F, key.after_frame), "state bytes " + script_state(key.channels) + (key.after_frame >= 0.0F ? " (after this frame)" : ""));
            for (const auto& key : summary->second_signals) add(std::max(0.0F, key.after_frame), "second state bytes " + script_state(key.channels) + (key.after_frame >= 0.0F ? " (after this frame)" : ""));
            if (summary->hands_over || summary->goes_on)
                then = "goes on with row " + std::to_string(summary->next_index) + " of bank " + std::to_string(summary->next_bank) +
                       (summary->hands_over ? " before the motion ends" : " at the motion's end");
        }
        const auto here = [&entry](std::uint32_t slot, std::size_t bank, std::size_t action) {
            return slot == entry.script_slot && bank == entry.bank && action == entry.action;
        };
        if (bound.archive == 0U) {
            if (const auto start = motion::action_start_frame(session.archive_name, entry.script_slot, entry.bank, entry.action); start != 0U)
                add(start, "the class starts the motion here");
            const auto rows = motion::action_effects_of(session.archive_name);
            for (const auto& row : rows) {
                if (!here(row.script_slot, row.bank, row.action)) continue;
                std::string words = std::string{"effect "} + row.kind + std::to_string(row.id);
                if (row.part_slot == motion::kWhereItStands) words += " where it stands";
                else words += " on joint " + std::to_string(row.joint) + " of " + (row.file.empty() ? "file " : std::string{row.file} + ", file ") + std::to_string(row.part_slot);
                if (row.follows) words += ", stays with it";
                if (row.every != 0U) words += ", again every " + std::to_string(row.every) + " frames up to " + std::to_string(row.until);
                if (row.choices > 1U) words += ", one of " + std::to_string(row.choices) + " the game picks from";
                add(row.frame, words + "  (" + std::string{row.owner} + ")");
            }
            if (!rows.empty())
                for (const auto& shot : motion::shot_effects())
                    if (shot.stem == rows.front().stem && here(shot.script_slot, shot.bank, shot.action))
                        add(shot.frame, std::string{"effect "} + shot.kind + std::to_string(shot.id) + " of a shot" +
                                            (shot.length != 0U ? ", flies " + std::to_string(shot.length) + " frames" : "") + "  (" + std::string{shot.owner} + ")");
            if (entry.script_slot == motion::kEm000ScriptSlot && !session.enemy_class.empty())
                for (const auto& event : motion::em000_command_events(session.enemy_class)) {
                    if (event.bank != entry.bank || event.action != entry.action) continue;
                    std::string words = "event " + std::to_string(event.code) + " of " + session.enemy_class;
                    for (const auto& spawn : motion::em000_event_spawns())
                        if (spawn.code == event.code) words += std::string{", effect "} + spawn.kind + std::to_string(spawn.id);
                    add(event.frame, words);
                }
        }
        std::ranges::stable_sort(events, {}, &Event::frame);
        events.erase(std::unique(events.begin(), events.end(), [](const Event& a, const Event& b) { return a.frame == b.frame && a.words == b.words; }), events.end());
        for (const auto& event : events) out += "  frame " + fixed(event.frame) + ": " + event.words + "\n";
        if (events.empty()) out += "  nothing is known to happen along it\n";
        if (!then.empty()) out += "  " + then + "\n";
    }
    if (actions > 24U) out += "\nand " + std::to_string(actions - 24U) + " more actions\n";
    if (actions == 0U) out += "\nNo action script of this archive plays it.\n";
    if (actions != 0U && player) out += "\nOf the five state bytes the second says where the weapon is (its low six bits), the third how the hands are, the fourth which state the coat is in.\n";
    if (session.archive_name.starts_with("em034")) out += "\nLady's own effects follow her state, not a frame of a motion: they are not listed.\n";
    out += std::string{"\nThe frames of blows and of sounds are not in the game's files and not listed: its code sets them"} +
           (motion::sin_family_bridge(&session) || !motion::action_effects_of(session.archive_name).empty() ? ". The effects were noted from the running class code; one that is not here may still exist.\n"
                                                                                                          : ". No effects are known for this archive's actions.\n");
    return out;
}

std::string related_files(const Session& session) {
    std::string out;
    for (const auto& r : file_links::related(&session)) out += r.title + ": " + r.words + "\n";
    return out.empty() ? file_links::archive_text(&session) : out;
}

}  // namespace dmcresource::session_tables
