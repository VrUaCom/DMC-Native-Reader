#include "dmcresource/spider/base_rooms.h"

#include <algorithm>
#include <charconv>

#include "dmcresource/spider/stage_actions.h"
#include "dmcresource/stage_markers.h"
#include "dmcresource/stage_room.h"

namespace dmcresource::spider {
namespace {

constexpr std::array kParts{RoomPart::room, RoomPart::effects, RoomPart::config, RoomPart::sounds};
constexpr std::size_t at(RoomPart part) noexcept { return static_cast<std::size_t>(part); }

bool same(std::string_view a, std::string_view b) noexcept {
    const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return std::ranges::equal(a, b, {}, low, low);
}

void unload(RoomPart part) {
    switch (part) {
        case RoomPart::room: stage_room::set_current(nullptr); break;
        case RoomPart::effects: stage_room::set_effect_host(StageSlot::base, nullptr); break;
        case RoomPart::config: stage_markers::set_current(StageSlot::base, nullptr); break;
        case RoomPart::sounds: stage_room::set_sound_host(StageSlot::base, nullptr); break;
        case RoomPart::count: break;
    }
}

// A handle is one line of the text.
std::string escaped(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == '\n') out += "%0A";
        else if (c == '%') out += "%25";
        else out += c;
    }
    return out;
}
std::string unescaped(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.substr(i, 3) == "%0A") { out += '\n'; i += 2; }
        else if (text.substr(i, 3) == "%25") { out += '%'; i += 2; }
        else out += text[i];
    }
    return out;
}
int number_of(std::string_view text, int fallback) noexcept {
    int value = fallback;
    const auto done = std::from_chars(text.data(), text.data() + text.size(), value);
    return done.ec == std::errc{} && done.ptr == text.data() + text.size() ? value : fallback;
}

}  // namespace

std::string_view room_part_name(RoomPart part) noexcept {
    switch (part) {
        case RoomPart::room: return "room";
        case RoomPart::effects: return "effects";
        case RoomPart::config: return "config";
        case RoomPart::sounds: return "sounds";
        case RoomPart::count: break;
    }
    return {};
}

std::string loaded_room_part(RoomPart part) {
    switch (part) {
        case RoomPart::room: { const auto now = stage_room::current(); return now ? now->name : std::string{}; }
        case RoomPart::effects: { const auto now = stage_room::effect_host(StageSlot::base); return now ? now->archive_name : std::string{}; }
        case RoomPart::config: { const auto now = stage_markers::current(StageSlot::base); return now ? now->name : std::string{}; }
        case RoomPart::sounds: { const auto now = stage_room::sound_host(StageSlot::base); return now ? now->archive_name : std::string{}; }
        case RoomPart::count: break;
    }
    return {};
}

std::string BaseRooms::text() const {
    std::string out = "chosen\t" + std::to_string(chosen()) + "\n";
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        const std::string head = std::to_string(i + 1U) + "\t";
        for (const RoomPart part : kParts)
            if (const Kept& kept = slots_[i].parts[at(part)]; kept.set)
                out += head + std::string{room_part_name(part)} + "\t" + escaped(kept.handle) + "\n";
        if (slots_[i].spawn >= 0) out += head + "spawn\t" + std::to_string(slots_[i].spawn) + "\n";
    }
    return out;
}

void BaseRooms::restore(std::string_view text) {
    slots_ = {};
    chosen_ = 0;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1U);
        const std::size_t first = line.find('\t');
        if (first == std::string_view::npos) continue;
        const std::string_view head = line.substr(0, first), rest = line.substr(first + 1U);
        if (head == "chosen") {
            (void)choose(number_of(rest, 1));
            continue;
        }
        const int number = number_of(head, 0);
        const std::size_t second = rest.find('\t');
        if (number < 1 || number > count || second == std::string_view::npos) continue;
        Slot& slot = slots_[static_cast<std::size_t>(number - 1)];
        const std::string_view name = rest.substr(0, second), value = rest.substr(second + 1U);
        if (name == "spawn") slot.spawn = std::max(-1, number_of(value, -1));
        for (const RoomPart part : kParts)
            if (name == room_part_name(part) && (part != RoomPart::room || !value.empty())) slot.parts[at(part)] = {true, unescaped(value)};
    }
}

bool BaseRooms::choose(int number) noexcept {
    if (number < 1 || number > count) return false;
    const bool other = number != chosen();
    chosen_ = number - 1;
    return other;
}

const std::string& BaseRooms::room(int number) const noexcept {
    static const std::string none;
    return number < 1 || number > count ? none : slots_[static_cast<std::size_t>(number - 1)].parts[at(RoomPart::room)].handle;
}

std::vector<BaseRooms::Step> BaseRooms::start() {
    std::vector<Step> out;
    for (const RoomPart part : kParts) {
        unload(part);
        if (const Kept& kept = slots_[index_()].parts[at(part)]; !kept.handle.empty()) out.push_back({part, {}, kept.handle});
    }
    return out;
}

BaseRooms::Loaded BaseRooms::load(RoomPart part, std::string_view name, std::string_view handle, std::string_view folder,
                                  const std::uint8_t* bytes, std::size_t size, bool keep, const GameLibrary* library) {
    Loaded out;
    const std::string file{name};
    if (bytes == nullptr || size == 0U) {
        out.message = "Could not read " + file + ".";
        return out;
    }
    std::string detail;
    switch (part) {
        case RoomPart::room:
            if (auto room = stage_room::build_room(name, bytes, size)) {
                detail = room->detail;
                stage_room::set_current(std::move(room));
                out.ok = true;
            } else {
                out.message = file + " is not a room the core can draw.";
            }
            break;
        case RoomPart::effects: {
            auto host = stage_room::make_effect_host(name, bytes, size);
            if (host != nullptr && !host->effect_banks.empty()) {
                detail = std::to_string(host->effect_banks.front().bank.records.size()) + " effect records, " +
                         std::to_string(host->effect_banks.front().textures.size()) + " textures";
                stage_room::set_effect_host(StageSlot::base, std::move(host));
                out.ok = true;
            } else {
                out.message = file + " is not an effect bank.";
            }
            break;
        }
        case RoomPart::config: {
            set_active_slot(StageSlot::base);
            const auto outcome = actions::load_stage_config(name, bytes, size);
            out.ok = outcome.ok;
            detail = outcome.message;
            if (!out.ok) out.message = detail.empty() ? file + " is not a stage configuration." : detail;
            break;
        }
        case RoomPart::sounds:
            if (auto host = stage_room::make_sound_host(name, bytes, size)) {
                detail = std::to_string(host->count) + " sounds";
                stage_room::set_sound_host(StageSlot::base, std::move(host));
                out.ok = true;
            } else {
                out.message = file + " holds no sounds the Reader can play.";
            }
            break;
        case RoomPart::count: break;
    }
    if (!out.ok) return out;
    Slot& slot = slots_[index_()];
    if (part != RoomPart::room) {
        if (keep) slot.parts[at(part)] = {true, std::string{handle}};
        out.message = file + ": " + detail;
        return out;
    }
    out.message = "Base room " + std::to_string(chosen()) + ": " + file + " - " + detail;
    // Of the stage before, only what belongs to this one stays.
    const auto change = actions::after_new_room(name, loaded_room_part(RoomPart::effects), loaded_room_part(RoomPart::config));
    const auto archives = stage_markers::stage_archives(name);
    const bool own_sounds = archives && !archives->sounds.empty() && same(archives->sounds, loaded_room_part(RoomPart::sounds));
    const auto stays = [&](RoomPart p) {
        return p == RoomPart::effects ? change.keep_effects : p == RoomPart::config ? change.keep_config : own_sounds;
    };
    if (keep) {
        Slot fresh;
        fresh.parts[at(RoomPart::room)] = {true, std::string{handle}};
        for (const RoomPart p : {RoomPart::effects, RoomPart::config, RoomPart::sounds})
            if (stays(p) && !slot.parts[at(p)].handle.empty()) fresh.parts[at(p)] = slot.parts[at(p)];
        slot = std::move(fresh);
    }
    std::vector<LibraryCompanion> with;
    if (library != nullptr) with = library->companions(name, folder);
    for (const RoomPart p : {RoomPart::effects, RoomPart::config, RoomPart::sounds}) {
        if (stays(p)) continue;
        unload(p);
        if (slot.parts[at(p)].set) continue;
        for (const auto& entry : with)
            if (entry.role == room_part_name(p)) out.next.push_back({p, entry.file, entry.handle});
    }
    return out;
}

void BaseRooms::remove(RoomPart part) {
    if (part == RoomPart::count) return;
    unload(part);
    Slot& slot = slots_[index_()];
    if (part == RoomPart::room) {
        slot.parts[at(part)] = {};
        slot.spawn = -1;
    } else {
        slot.parts[at(part)] = {true, {}};
        if (part == RoomPart::config) slot.spawn = -1;  // the points were its own
    }
}

void BaseRooms::clear() {
    for (const RoomPart part : kParts) unload(part);
    slots_[index_()] = {};
}

void BaseRooms::stand() const {
    if (spawn() >= 0 && stage_room::current() != nullptr) (void)actions::choose_base_spawn(spawn());
}

}  // namespace dmcresource::spider
