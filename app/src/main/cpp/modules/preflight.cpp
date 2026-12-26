#include "dmcresource/spider/about.h"
#include "dmcresource/preflight.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>

#include "dmc_rengine/core/sha256.hpp"
#include "dmcresource/demo_session.h"
#include "dmcresource/dmc_resource.h"
#include "dmcresource/resource_limits.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/slot_inflate.h"
#include "dmcresource/stage_markers.h"
#include "dmcresource/stage_room.h"

namespace dmcresource::preflight {
namespace {

constexpr std::size_t kMostSlots = 4096U;
constexpr int kDeepest = 4;

std::string sha256(std::span<const std::uint8_t> bytes) {
    return dmc::rengine::core::Sha256::compute(std::as_bytes(bytes)).hex();
}

std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t at) noexcept {
    return static_cast<std::uint32_t>(b[at]) | static_cast<std::uint32_t>(b[at + 1U]) << 8U |
           static_cast<std::uint32_t>(b[at + 2U]) << 16U | static_cast<std::uint32_t>(b[at + 3U]) << 24U;
}

bool is_archive(std::span<const std::uint8_t> b) noexcept {
    return b.size() >= 8U && (std::memcmp(b.data(), "PAC\0", 4U) == 0 || std::memcmp(b.data(), "PNST", 4U) == 0);
}

// Every slot of an archive, then of the archives in it.
// `bank`: inside an effect bank, whose list of ids says what its records are.
void walk(std::span<const std::uint8_t> b, const std::string& at, int depth, bool bank, Receipt* out) {
    const auto path_of = [&at](std::uint32_t slot) { return at.empty() ? std::to_string(slot) : at + "/" + std::to_string(slot); };
    const auto add = [out](SlotRoute slot) {
        if (out->slots.size() >= kMostSlots) {
            out->slots_cut = true;
            return false;
        }
        out->slots.push_back(std::move(slot));
        return true;
    };
    const std::uint32_t count = u32(b, 4U);
    const std::uint64_t table = 8U + std::uint64_t{count} * 4U;
    if (table > b.size()) {
        (void)add({.path = at.empty() ? "table" : at, .state = SlotRoute::State::broken,
                   .reason = "the slot table of " + std::to_string(count) + " slots does not fit in " + std::to_string(b.size()) + " bytes"});
        return;
    }
    std::vector<std::uint32_t> starts;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto offset = u32(b, 8U + std::size_t{i} * 4U);
        if (offset != 0U) starts.push_back(offset);
    }
    std::ranges::sort(starts);
    std::map<std::uint32_t, std::uint32_t> first;  // offset -> the slot that had it first
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto offset = u32(b, 8U + std::size_t{i} * 4U);
        SlotRoute slot{.path = path_of(i), .offset = offset};
        if (offset == 0U) {
            slot.state = SlotRoute::State::empty;
            slot.reason = "no file";
            if (!add(std::move(slot))) return;
            continue;
        }
        if (offset < table || offset >= b.size()) {
            slot.state = SlotRoute::State::broken;
            slot.reason = offset < table ? "starts inside the slot table" : "starts past the end of the archive";
            if (!add(std::move(slot))) return;
            continue;
        }
        const auto next = std::ranges::upper_bound(starts, offset);
        const std::size_t end = next == starts.end() ? b.size() : std::min<std::size_t>(*next, b.size());
        slot.size = end - offset;
        if (const auto [seen, fresh] = first.emplace(offset, i); !fresh) {
            slot.state = SlotRoute::State::alias;
            slot.reason = "the same bytes as slot " + path_of(seen->second);
            if (!add(std::move(slot))) return;
            continue;
        }
        auto file = b.subspan(offset, end - offset);
        std::vector<std::uint8_t> inflated;
        if (slot_inflate::looks_like_zlib(file)) {
            if (auto whole = slot_inflate::inflate_zlib(file, resource_limits::kMaxResourceBytes)) {
                inflated = std::move(*whole);
                file = inflated;
                slot.compressed = true;
            }
        }
        // By contents alone: a slot has no name that could speak for it.
        const auto found = probe("slot", file.data(), file.size());
        if (found.recognized && found.content_confirmed) {
            slot.route = format_name(found.format);
            slot.reason = "its contents";
        } else if (std::ranges::all_of(file, [](std::uint8_t v) { return v == 0U; })) {
            slot.state = SlotRoute::State::empty;
            slot.reason = "only zero bytes";
        } else if (bank) {
            slot.route = "effect record";
            slot.reason = "the effect bank around it";
        } else {
            slot.state = SlotRoute::State::unknown;
            slot.reason = "its contents are no format with an identity of its own";
        }
        const std::string path = slot.path;
        if (!add(std::move(slot))) return;
        if (is_archive(file)) {
            if (depth < kDeepest) walk(file, path, depth + 1, bank || found.format == Format::EffectBank, out);
            else out->slots_cut = true;
        }
    }
}

std::string number(std::size_t n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1U ? one : many); }

std::string bare(std::string_view name) { return std::string{name.substr(name.find_last_of("/\\") + 1U)}; }

// What the structure of one file says, worst first.
void judge(const Receipt& file, bool main, Verdict* out) {
    const std::string who = main ? std::string{} : bare(file.name) + ": ";
    const auto worse = [out](Status status) {
        if (status == Status::fail || out->status == Status::pass) out->status = status;
    };
    for (const auto& finding : file.health.findings) {
        const bool problem = finding.level == file_health::Level::problem;
        worse(problem ? Status::fail : Status::unknown);
        out->reasons.push_back(std::string{problem ? "[S1 file]" : "[S1 file, notice]"} + " " + who + finding.title + ". " + finding.detail);
    }
    std::size_t broken = 0, unknown = 0;
    std::string first_broken, first_unknown;
    for (const auto& slot : file.slots) {
        if (slot.state == SlotRoute::State::broken) {
            if (broken++ == 0U) first_broken = slot.path + ": " + slot.reason;
        } else if (slot.state == SlotRoute::State::unknown) {
            if (unknown++ < 8U) first_unknown += (first_unknown.empty() ? "" : ", ") + slot.path;
        }
    }
    if (broken > 0U) {
        worse(Status::fail);
        out->reasons.push_back("[S2 slot table] " + who + number(broken, "slot", "slots") + " cannot be read; slot " + first_broken);
    }
    if (unknown > 0U) {
        worse(Status::unknown);
        out->reasons.push_back("[S3 route] " + who + "no reader by contents for " + number(unknown, "slot", "slots") + ": " + first_unknown +
                               (unknown > 8U ? ", ..." : ""));
    }
    if (file.slots_cut) {
        worse(Status::unknown);
        out->reasons.push_back("[S2 slot table] " + who + "more slots or deeper archives than were looked at");
    }
}

// A stage's archives, which the game's stage table names by one number.
void stage_companions(const Session& session, Report* out) {
    if (session.stage == nullptr || demo::is_demo(&session)) return;
    const auto slot = slot_for(&session);
    const std::string stage = !out->files.empty() ? bare(out->files.front()->name) : session.archive_name;
    const int wanted_number = stage_markers::stage_number(stage);
    const auto wanted = stage_markers::stage_archives(stage);
    const auto one = [&](const std::shared_ptr<const Receipt>& file, int has_number, const std::string& expected) {
        if (file == nullptr) {
            if (!expected.empty()) {
                out->missing.push_back(expected);
                if (out->structure.status == Status::pass) out->structure.status = Status::unknown;
                out->structure.reasons.push_back("[S4 companion] not loaded: " + expected + " (the game's stage table names it with this stage)");
            }
            return;
        }
        out->files.push_back(file);
        judge(*file, false, &out->structure);
        if (wanted_number >= 0 && has_number >= 0 && has_number != wanted_number) {
            out->structure.status = Status::fail;
            out->structure.reasons.push_back("[S4 companion] " + bare(file->name) + " belongs to another stage than " + stage);
        }
    };
    const auto effects = stage_room::effect_host(slot);
    const auto config = stage_markers::current(slot);
    const auto sounds = stage_room::sound_host(slot);
    one(effects && !effects->receipts.empty() ? effects->receipts.front() : nullptr,
        effects ? stage_markers::stage_number(bare(effects->archive_name)) : -1, wanted ? wanted->effects : std::string{});
    one(config ? config->receipt : nullptr, config ? stage_markers::stage_number(bare(config->name)) : -1, wanted ? wanted->config : std::string{});
    one(sounds ? sounds->receipt : nullptr, sounds ? stage_markers::sound_bank_number(bare(sounds->archive_name)) : -1,
        wanted ? wanted->sounds : std::string{});
}

std::string changes(const std::vector<std::shared_ptr<const Receipt>>& before, const std::vector<std::shared_ptr<const Receipt>>& now) {
    std::string out;
    const auto say = [&out](const std::string& line) { out += (out.empty() ? "" : "; ") + line; };
    const auto same = [](const Receipt& a, const Receipt& b) { return a.role == b.role && bare(a.name) == bare(b.name); };
    for (const auto& file : now) {
        const auto was = std::ranges::find_if(before, [&](const auto& b) { return same(*b, *file); });
        if (was == before.end()) say(bare(file->name) + " was added");
        else if ((*was)->sha256 != file->sha256) say(bare(file->name) + " has other bytes");
    }
    for (const auto& file : before) {
        if (std::ranges::none_of(now, [&](const auto& n) { return same(*file, *n); })) say(bare(file->name) + " is gone");
    }
    return out;
}

std::string json_text(std::string_view value) {
    std::string out = "\"";
    for (const char c : value) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') (out += '\\') += c;
        else if (u < 0x20U) {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", u);
            out += code;
        } else out += c;
    }
    return out + '"';
}

std::string_view state_name(SlotRoute::State state) noexcept {
    switch (state) {
        case SlotRoute::State::routed: return "routed";
        case SlotRoute::State::unknown: return "unknown";
        case SlotRoute::State::empty: return "empty";
        case SlotRoute::State::alias: return "alias";
        default: return "broken";
    }
}

}  // namespace

std::string_view status_name(Status status) noexcept {
    return status == Status::pass ? "PASS" : status == Status::fail ? "FAIL" : "UNKNOWN";
}

std::shared_ptr<const Receipt> placed(std::shared_ptr<const Receipt> file, const Session& session) noexcept {
    try {
        if (file == nullptr) return file;
        std::shared_ptr<Receipt> out;
        for (std::size_t i = 0; i < file->slots.size(); ++i) {
            if (file->slots[i].state != SlotRoute::State::unknown) continue;
            const auto child = std::ranges::find(session.children, "slot-" + file->slots[i].path, &ChildResource::id);
            if (child == session.children.end() || !child->probe.recognized) continue;
            if (out == nullptr) out = std::make_shared<Receipt>(*file);
            out->slots[i].state = SlotRoute::State::routed;
            out->slots[i].route = format_name(child->probe.format);
            out->slots[i].reason = "its place in this archive";
        }
        return out != nullptr ? out : file;
    } catch (...) {
        return file;
    }
}

std::shared_ptr<const Receipt> receive(std::string_view role, std::string_view name, std::span<const std::uint8_t> bytes) noexcept {
    try {
        auto out = std::make_shared<Receipt>();
        out->role = role;
        out->name = name;
        out->size = bytes.size();
        out->sha256 = sha256(bytes);
        const auto found = probe(name, bytes.data(), bytes.size());
        out->recognized = found.recognized;
        if (found.recognized) out->route = format_name(found.format);
        out->health = file_health::check(name, bytes, found.recognized);
        if (is_archive(bytes)) walk(bytes, {}, 0, found.format == Format::EffectBank, out.get());
        return out;
    } catch (...) {
        return nullptr;
    }
}

Report check(Session* session) {
    Report out;
    out.structure.operation = "read the file and every slot table in it, find each slot's reader by its contents, look for the companions";
    out.engine.operation = "import and Play in DMC Rengine";
    out.original_game.operation = "load in the original game";
    out.engine.reasons.push_back("[E1 receipt] no recorded run of these bytes in the engine");
    out.original_game.reasons.push_back("[G1 receipt] no recorded run of these bytes in the original game");
    if (session == nullptr) {
        out.structure.reasons.push_back("[S0 file] nothing is open");
        return out;
    }
    out.files = session->receipts;
    if (out.files.empty() && session->authored && session->source_bytes != nullptr) {
        // The Reader's own rewrite (textures in another format): read again as a file.
        if (auto file = receive("file", session->source_name, *session->source_bytes)) out.files.push_back(std::move(file));
    }
    if (out.files.empty()) {
        out.structure.reasons.push_back("[S0 file] this is a part of another file or was put together here: check the file it came from");
        return out;
    }
    out.structure.status = Status::pass;
    for (std::size_t i = 0; i < out.files.size(); ++i) judge(*out.files[i], i == 0U, &out.structure);
    if (!out.files.front()->recognized) {
        if (out.structure.status == Status::pass) out.structure.status = Status::unknown;
        out.structure.reasons.push_back("[S3 route] no format of the game was recognised");
    }
    for (const auto& note : session->non_canonical_notes) {
        if (out.structure.status == Status::pass) out.structure.status = Status::unknown;
        out.structure.reasons.push_back("[S5 reading] " + note);
    }
    stage_companions(*session, &out);
    if (out.structure.status == Status::fail) {
        out.original_game.reasons.push_back("[G2 structure] the structure already fails: do not expect the game to load it");
    }
    std::string all = std::string{kRules} + "\n" + std::string{kProfile} + "\n";
    for (const auto& file : out.files) all += file->role + "\n" + bare(file->name) + "\n" + file->sha256 + "\n";
    for (const auto& name : out.missing) all += "missing\n" + name + "\n";
    out.key = sha256({reinterpret_cast<const std::uint8_t*>(all.data()), all.size()});
    if (!session->preflight_files.empty()) out.changed = changes(session->preflight_files, out.files);
    session->preflight_files = out.files;
    return out;
}

std::string text(const Report& report) {
    // The Reader inspects files: what it did not run (the engine, the game) is
    // in the JSON for the tools that do.
    std::string out = "FILE CHECK\n";
    if (!report.changed.empty()) out += "\nThe report before this one no longer counts: " + report.changed + ".\n";
    out += report.structure.status == Status::pass   ? "\nAll read: every file in it is whole and of a known kind.\n"
           : report.structure.status == Status::fail ? "\nDamaged or not what its name says:\n"
                                                     : "\nRead, with open points:\n";
    for (const auto& reason : report.structure.reasons) {
        // "[S3 route] ..." is a rule's number, for the JSON.
        const auto rule = reason.find("] ");
        out += "\xE2\x80\xA2 " + (reason.starts_with('[') && rule != std::string::npos ? reason.substr(rule + 2U) : reason) + "\n";
    }
    // A part of an archive: the archive is what is checked.
    if (report.files.empty()) return out;
    out += "\nFILES\n";
    for (const auto& file : report.files) {
        out += bare(file->name) + " (" + file->role + "), " + std::to_string(file->size) + " bytes" +
               (file->route.empty() ? "" : ", " + file->route) + "\n  SHA-256 " + file->sha256 + "\n";
    }
    for (const auto& name : report.missing) out += name + ": not loaded\n";
    for (const auto& file : report.files) {
        if (file->slots.empty()) continue;
        std::size_t empty = 0;
        out += "\nSLOTS OF " + bare(file->name) + "\n";
        for (const auto& slot : file->slots) {
            if (slot.state == SlotRoute::State::empty) {
                ++empty;
                continue;
            }
            out += slot.path + "  " + (slot.route.empty() ? std::string{state_name(slot.state)} : spider::labelled(slot.route)) + ", " + std::to_string(slot.size) +
                   " bytes" + (slot.compressed ? " (compressed)" : "") + (slot.reason == "its contents" ? ", known by its contents" : ": " + slot.reason) + "\n";
        }
        if (empty > 0U) out += number(empty, "slot is", "slots are") + " empty\n";
    }
    out += "\nReport " + report.key + "\nRules " + std::string{kRules} + ", profile " + std::string{kProfile} + "\n";
    return out;
}

std::string json(const Report& report) {
    const auto verdict = [](const Verdict& v) {
        std::string out = "{\"status\":" + json_text(status_name(v.status)) + ",\"operation\":" + json_text(v.operation) + ",\"reasons\":[";
        for (std::size_t i = 0; i < v.reasons.size(); ++i) out += (i == 0U ? "" : ",") + json_text(v.reasons[i]);
        return out + "]}";
    };
    std::string out = "{\"schema\":" + json_text(kSchema) + ",\"rules\":" + json_text(kRules) + ",\"profile\":" + json_text(kProfile) +
                      ",\"report\":" + json_text(report.key) + ",\"structure\":" + verdict(report.structure) + ",\"engine\":" + verdict(report.engine) +
                      ",\"original_game\":" + verdict(report.original_game) + ",\"files\":[";
    for (std::size_t i = 0; i < report.files.size(); ++i) {
        const auto& f = *report.files[i];
        out += std::string{i == 0U ? "" : ","} + "{\"role\":" + json_text(f.role) + ",\"name\":" + json_text(bare(f.name)) + ",\"size\":" +
               std::to_string(f.size) + ",\"sha256\":" + json_text(f.sha256) + ",\"route\":" + json_text(f.route) + ",\"slots\":[";
        for (std::size_t k = 0; k < f.slots.size(); ++k) {
            const auto& s = f.slots[k];
            out += std::string{k == 0U ? "" : ","} + "{\"path\":" + json_text(s.path) + ",\"state\":" + json_text(state_name(s.state)) + ",\"offset\":" +
                   std::to_string(s.offset) + ",\"size\":" + std::to_string(s.size) + ",\"compressed\":" + (s.compressed ? "true" : "false") +
                   ",\"route\":" + json_text(s.route) + ",\"reason\":" + json_text(s.reason) + "}";
        }
        out += "]}";
    }
    out += "],\"missing\":[";
    for (std::size_t i = 0; i < report.missing.size(); ++i) out += (i == 0U ? "" : ",") + json_text(report.missing[i]);
    return out + "]}\n";
}

}  // namespace dmcresource::preflight
