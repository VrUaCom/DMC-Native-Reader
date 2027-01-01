#include "dmcresource/spider/about.h"
#include "dmcresource/preflight.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

#include "dmc_rengine/core/sha256.hpp"
#include "dmcresource/demo_session.h"
#include "dmc_rengine/formats/model_texture_companion.hpp"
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

bool holds_pictures(std::span<const std::uint8_t> b) {
    const auto set = dmc::rengine::formats::model_family::parse_texture_companion(std::as_bytes(b));
    return set.ok() && !set.entries.empty();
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
    int most_textures = -1;                        // in the largest set of this archive
    std::vector<std::pair<std::string, int>> asked;  // models, and the highest texture each asks for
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
        slot.digest = digest_of(file);
        const auto look = [&](Format format) {
            auto contents = contents_of(format, file);
            slot.facts = std::move(contents.facts);
            for (auto& remark : contents.remarks) out->remarks.push_back({remark.broken, slot.path + "  " + remark.text});
            most_textures = std::max(most_textures, contents.textures);
            if (contents.highest_texture >= 0) asked.emplace_back(slot.path, contents.highest_texture);
        };
        if (found.recognized && found.content_confirmed && !is_archive(file)) look(found.format);
        if (found.recognized && found.content_confirmed) {
            slot.route = format_name(found.format);
            slot.reason = "its contents";
        } else if (std::ranges::all_of(file, [](std::uint8_t v) { return v == 0U; })) {
            slot.digest = 0U;
            slot.state = SlotRoute::State::empty;
            slot.reason = "only zero bytes";
        } else if (bank) {
            slot.route = "effect record";
            slot.reason = "the effect bank around it";
        } else if (holds_pictures(file)) {
            // A texture set a tool rewrote: the game's own descriptors are not in it.
            slot.route = format_name(Format::Ptx);
            slot.reason = "the pictures in it, written by another tool than the game's";
            look(Format::Ptx);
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
    for (const auto& [model, highest] : asked) {
        if (most_textures < 0 || highest < most_textures) continue;
        out->remarks.push_back({false, model + "  the model asks for texture number " + std::to_string(highest) + " (from 0), but the largest set beside it has " +
                                           std::to_string(most_textures)});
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
    for (const auto& remark : file.remarks) {
        if (!remark.broken) continue;
        worse(Status::fail);
        out->reasons.push_back("[S6 contents] " + who + remark.text);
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
        if (found.recognized && !is_archive(bytes)) {
            auto contents = contents_of(found.format, bytes);
            out->facts = std::move(contents.facts);
            out->remarks = std::move(contents.remarks);
        }
        out->health = file_health::check(name, bytes, found.recognized);
        if (is_archive(bytes)) walk(bytes, {}, 0, found.format == Format::EffectBank, out.get());
        return out;
    } catch (...) {
        return nullptr;
    }
}

namespace {

// "Vertices: 5212 -> 6040" for each fact that is another one.
std::string other_facts(const std::vector<Fact>& first, const std::vector<Fact>& second, const std::string& indent) {
    std::string out;
    std::size_t told = 0;
    const auto line = [&](const std::string& text) {
        if (told++ < 24U) out += indent + text + "\n";
    };
    const auto find = [](const std::vector<Fact>& in, const std::string& name) {
        const auto at = std::ranges::find(in, name, &Fact::name);
        return at == in.end() ? nullptr : &*at;
    };
    for (const auto& a : first) {
        const auto* b = find(second, a.name);
        if (b == nullptr) line(a.name + ": " + a.value + " \xE2\x86\x92 gone");
        else if (a.value != b->value) line(a.name + ": " + a.value + " \xE2\x86\x92 " + b->value);
        else if (a.digest != b->digest) line(a.name + ": other contents, still " + a.value);
    }
    for (const auto& b : second)
        if (find(first, b.name) == nullptr) line(b.name + ": new, " + b.value);
    if (told > 24U) out += indent + "and " + std::to_string(told - 24U) + " more\n";
    return out;
}

std::string sizes(std::uint64_t first, std::uint64_t second) {
    return first == second ? std::to_string(first) + " bytes, as many"
                           : std::to_string(first) + " \xE2\x86\x92 " + std::to_string(second) + " bytes";
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> out;
    for (std::size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        if (end > at) out.push_back(text.substr(at, end - at));
        at = end + 1U;
    }
    return out;
}

std::string kind_of(const SlotRoute& slot) {
    return slot.route.empty() ? std::string{"no known kind"} : spider::labelled(slot.route);
}

}  // namespace

Difference compare(const Receipt& first, const Receipt& second) {
    Difference out;
    const std::string a = bare(first.name), b = bare(second.name) == a ? "the other " + a : bare(second.name);
    out.same_bytes = first.sha256 == second.sha256;
    out.text = "COMPARISON\n" + a + " (open) \xE2\x86\x92 " + b + "\n";
    if (out.same_bytes) {
        out.text += "\nThe same file, byte for byte.\n";
        return out;
    }
    const auto wrong = [&] {
        std::string said;
        for (const auto& finding : second.health.findings)
            if (finding.level == file_health::Level::problem) said += "\xE2\x80\xA2 " + finding.title + ". " + finding.detail + "\n";
        for (const auto& slot : second.slots)
            if (slot.state == SlotRoute::State::broken) said += "\xE2\x80\xA2 " + slot.path + ": " + slot.reason + "\n";
        return said.empty() ? said : "\nWRONG IN " + b + "\n" + said;
    }();
    if (first.route != second.route) {
        out.changed = 1U;
        const auto what = [](const Receipt& file) { return file.route.empty() ? std::string{"no known kind"} : spider::labelled(file.route); };
        out.brief = "files of two kinds: " + what(first) + " and " + what(second);
        out.text += "\nFiles of two kinds: " + what(first) + " and " + what(second) + ".\n" + wrong;
        return out;
    }
    if (first.slots.empty() || second.slots.empty()) {
        out.changed = 1U;
        const auto facts = other_facts(first.facts, second.facts, "");
        out.brief = sizes(first.size, second.size);
        for (const auto& line : split_lines(facts)) out.brief += "; " + line;
        out.text += "\nSize: " + sizes(first.size, second.size) + "\n" +
                    (facts.empty() ? "What the Reader counts in them is alike; the contents are not.\n" : facts) + wrong;
        return out;
    }

    // By place. A file inside a file stands for it: the archive around it is
    // named only where its own slots say nothing.
    using Slots = std::map<std::string, const SlotRoute*, std::less<>>;
    const auto by_place = [](const Receipt& file) {
        Slots slots;
        for (const auto& slot : file.slots)
            if (slot.state != SlotRoute::State::empty) slots.emplace(slot.path, &slot);
        return slots;
    };
    const Slots was = by_place(first), now = by_place(second);
    const auto inside = [](const Slots& slots, const std::string& path) {
        const auto next = slots.lower_bound(path + "/");
        return next != slots.end() && next->first.starts_with(path + "/");
    };
    const auto elsewhere = [](const Slots& slots, const Slots& not_in, std::uint64_t digest) {
        for (const auto& [path, slot] : slots)
            if (slot->digest == digest && digest != 0U && !not_in.contains(path)) return path;
        return std::string{};
    };
    std::string changed, gone, fresh;
    for (const auto& slot : first.slots) {
        if (slot.state == SlotRoute::State::empty) continue;
        const auto other = now.find(slot.path);
        if (other == now.end()) {
            ++out.only_first;
            const auto moved = elsewhere(now, was, slot.digest);
            gone += slot.path + "  " + kind_of(slot) + ", " + std::to_string(slot.size) + " bytes" +
                    (moved.empty() ? "" : "; the same file is " + moved + " there") + "\n";
            continue;
        }
        const auto& there = *other->second;
        // An alias shares another slot's bytes: as long as it points to the same one.
        if (slot.state == there.state && slot.digest == there.digest && (slot.state != SlotRoute::State::alias || slot.reason == there.reason)) {
            ++out.same;
            continue;
        }
        if (inside(was, slot.path) && inside(now, slot.path)) continue;
        ++out.changed;
        changed += slot.path + "  " + kind_of(slot) + (slot.route == there.route ? "" : " \xE2\x86\x92 " + kind_of(there)) + ", " +
                   sizes(slot.size, there.size) + "\n";
        if (slot.state == SlotRoute::State::alias || there.state == SlotRoute::State::alias) changed += "    " + slot.reason + " \xE2\x86\x92 " + there.reason + "\n";
        else if (slot.route == there.route) changed += other_facts(slot.facts, there.facts, "    ");
    }
    for (const auto& slot : second.slots) {
        if (slot.state == SlotRoute::State::empty || was.contains(slot.path)) continue;
        ++out.only_second;
        fresh += slot.path + "  " + kind_of(slot) + ", " + std::to_string(slot.size) + " bytes\n";
        for (const auto& fact : slot.facts)
            if (fact.digest == 0U) fresh += "    " + fact.name + ": " + fact.value + "\n";
    }
    {
        std::string where;
        std::size_t named = 0;
        for (const auto& line : split_lines(changed + gone + fresh)) {
            if (line.starts_with(' ')) continue;
            if (named++ < 8U) where += (where.empty() ? "" : ", ") + line.substr(0, line.find(' '));
        }
        if (named > 8U) where += ", ...";
        out.brief = number(out.changed, "file inside differs", "files inside differ") + ", " + std::to_string(out.only_first) + " gone, " + std::to_string(out.only_second) + " new" +
                    (where.empty() ? "" : " (slots " + where + ")");
    }
    out.text += "\n" + number(out.same, "file is", "files are") + " the same, " + number(out.changed, "differs", "differ") + ", " +
                std::to_string(out.only_first) + " only in " + a + ", " + std::to_string(out.only_second) + " only in " + b + ".\n";
    if (out.changed + out.only_first + out.only_second == 0U) {
        out.text += "Every file inside is the same; only how they are laid out or packed is not (" + sizes(first.size, second.size) + ").\n";
    }
    if (!changed.empty()) out.text += "\nDIFFER\n" + changed;
    if (!gone.empty()) out.text += "\nONLY IN " + a + "\n" + gone;
    if (!fresh.empty()) out.text += "\nONLY IN " + b + "\n" + fresh;
    if (first.slots_cut || second.slots_cut) out.text += "\nMore slots or deeper archives than were looked at.\n";
    out.text += wrong;
    return out;
}

std::string compare_with(const Session* session, std::string_view name, std::span<const std::uint8_t> bytes) {
    if (session == nullptr || session->receipts.empty()) {
        return "COMPARISON\n\nThis is a part of another file or was put together here: open the file itself, then compare it.\n";
    }
    const auto other = receive("file", name, bytes);
    return other == nullptr ? std::string{"COMPARISON\n\nThe other file could not be read.\n"} : compare(*session->receipts.front(), *other).text;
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

namespace {

// What is readable and still worth a look; the unreadable is said above.
std::string looks(const Report& report) {
    std::string out;
    std::size_t said = 0;
    for (const auto& file : report.files) {
        const std::string who = report.files.size() > 1U ? bare(file->name) + "  " : std::string{};
        for (const auto& remark : file->remarks)
            if (!remark.broken && said++ < 40U) out += "\xE2\x80\xA2 " + who + remark.text + "\n";
    }
    if (said > 40U) out += "and " + std::to_string(said - 40U) + " more\n";
    return out.empty() ? out : "\nWORTH A LOOK\n" + out;
}

// Everything in the files, counted by kind.
std::string holds(const Report& report) {
    struct Kind final { std::size_t files{}; std::uint64_t vertices{}, textures{}, frames{}; };
    std::map<std::string, Kind> kinds;
    std::uint64_t unpacked = 0;
    const auto count = [&](const std::string& route, const std::vector<Fact>& facts) {
        auto& kind = kinds[route];
        ++kind.files;
        for (const auto& fact : facts) {
            if (fact.digest != 0U) continue;
            const std::uint64_t n = std::strtoull(fact.value.c_str(), nullptr, 10);
            if (fact.name == "Vertices") kind.vertices += n;
            else if (fact.name == "Textures") kind.textures += n;
            else if (fact.name == "Frames") kind.frames += n;
        }
    };
    for (const auto& file : report.files) {
        for (const auto& slot : file->slots) {
            if (slot.state != SlotRoute::State::routed || slot.route.empty()) continue;
            count(slot.route, slot.facts);
            unpacked += slot.compressed ? 1U : 0U;
        }
    }
    if (kinds.empty()) return {};
    std::string out = "\nIN IT\n";
    for (const auto& [route, kind] : kinds) {
        out += spider::labelled(route) + ": " + std::to_string(kind.files);
        if (kind.vertices > 0U) out += ", " + std::to_string(kind.vertices) + " vertices";
        if (kind.textures > 0U) out += ", " + number(kind.textures, "texture", "textures");
        if (kind.frames > 0U) out += ", " + std::to_string(kind.frames) + " frames";
        out += "\n";
    }
    if (unpacked > 0U) out += number(unpacked, "file is", "files are") + " compressed\n";
    return out;
}

}  // namespace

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
    out += looks(report);
    out += holds(report);
    out += "\nFILES\n";
    for (const auto& file : report.files) {
        out += bare(file->name) + " (" + file->role + "), " + std::to_string(file->size) + " bytes" +
               (file->route.empty() ? "" : ", " + file->route) + "\n  SHA-256 " + file->sha256 + "\n";
        for (const auto& fact : file->facts) out += "  " + fact.name + ": " + fact.value + "\n";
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
            if (const auto facts = in_short(slot.facts); !facts.empty()) out += "    " + facts + "\n";
        }
        if (empty > 0U) out += number(empty, "slot is", "slots are") + " empty\n";
    }
    out += "\nReport " + report.key + "\nRules " + std::string{kRules} + ", profile " + std::string{kProfile} + "\n";
    return out;
}

std::string json(const Report& report) {
    const auto facts_json = [](const std::vector<Fact>& facts) {
        std::string out = "{";
        for (const auto& fact : facts) out += std::string{out.size() == 1U ? "" : ","} + json_text(fact.name) + ":" + json_text(fact.value);
        return out + "}";
    };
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
               std::to_string(f.size) + ",\"sha256\":" + json_text(f.sha256) + ",\"route\":" + json_text(f.route) + ",\"facts\":" + facts_json(f.facts) + ",\"remarks\":[";
        for (std::size_t k = 0; k < f.remarks.size(); ++k) {
            out += std::string{k == 0U ? "" : ","} + "{\"broken\":" + (f.remarks[k].broken ? "true" : "false") + ",\"text\":" + json_text(f.remarks[k].text) + "}";
        }
        out += "],\"slots\":[";
        for (std::size_t k = 0; k < f.slots.size(); ++k) {
            const auto& s = f.slots[k];
            out += std::string{k == 0U ? "" : ","} + "{\"path\":" + json_text(s.path) + ",\"state\":" + json_text(state_name(s.state)) + ",\"offset\":" +
                   std::to_string(s.offset) + ",\"size\":" + std::to_string(s.size) + ",\"compressed\":" + (s.compressed ? "true" : "false") +
                   ",\"route\":" + json_text(s.route) + ",\"reason\":" + json_text(s.reason) + ",\"facts\":" + facts_json(s.facts) + "}";
        }
        out += "]}";
    }
    out += "],\"missing\":[";
    for (std::size_t i = 0; i < report.missing.size(); ++i) out += (i == 0U ? "" : ",") + json_text(report.missing[i]);
    return out + "]}\n";
}

}  // namespace dmcresource::preflight
