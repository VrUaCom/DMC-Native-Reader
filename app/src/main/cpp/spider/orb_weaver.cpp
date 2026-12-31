#include "dmcresource/spider/orb_weaver.h"

#include <algorithm>
#include <utility>

#include "dmcresource/motion/part_attachment.h"

namespace dmcresource::spider {
namespace {

char low(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool same(std::string_view a, std::string_view b) noexcept { return std::ranges::equal(a, b, {}, low, low); }
void list(std::string& out, std::string_view name) { (out += out.empty() ? "" : ", ") += name; }

}  // namespace

bool OrbWeaver::has(const Set& set, std::string_view file) noexcept {
    return std::ranges::any_of(set.added, [&](const Pac& pac) { return same(pac.name, file); });
}

bool OrbWeaver::propose(Set set) {
    next_ = std::move(set);
    proposed_ = true;
    return true;
}

bool OrbWeaver::nothing(std::string why) {
    says_ = std::move(why);
    proposed_ = false;
    return false;
}

void OrbWeaver::open(std::string_view name, std::string_view handle) {
    std::vector<std::string> looks;
    if (!name.empty())
        for (const auto& variant : motion::archive_variants(name)) looks.push_back(variant.label);
    const std::lock_guard guard{lock_};
    character_ = {std::string(name), std::string(handle)};
    looks_ = std::move(looks);
    kit_.clear();
    now_ = next_ = {};
    proposed_ = false;
    says_.clear();
}

std::vector<KitRow> OrbWeaver::offer(const GameLibrary& library, std::string_view near) {
    std::string name, loaded;
    {
        const std::lock_guard guard{lock_};
        name = character_.name;
        loaded = now_.body.name;
        for (const Pac& pac : now_.added) (loaded += '\n') += pac.name;
    }
    if (name.empty()) return {};
    auto rows = library.kit(name, near, loaded);
    const std::lock_guard guard{lock_};
    if (character_.name != name) return {};  // another file was opened meanwhile
    kit_ = rows;
    return rows;
}

bool OrbWeaver::start() {
    const std::lock_guard guard{lock_};
    if (proposed_ || !now_.added.empty() || !now_.body.name.empty()) return nothing({});
    Set set = now_;
    std::string with, missing;
    for (const KitRow& row : kit_) {
        if (!row.pac.start || row.dt) continue;
        if (row.pac.handle.empty()) {
            list(missing, row.pac.file);
        } else if (!has(set, row.pac.file)) {
            set.added.push_back({row.pac.file, row.pac.handle});
            list(with, row.pac.file);
        }
    }
    if (!missing.empty()) missing = "Not found: " + missing;
    if (with.empty()) return nothing(std::move(missing));
    says_ = "Added with it: " + with + (missing.empty() ? "" : "\n" + missing);
    return propose(std::move(set));
}

bool OrbWeaver::whole() {
    const std::lock_guard guard{lock_};
    Set set = now_;
    std::string missing;
    for (const KitRow& row : kit_) {
        if (row.dt || has(set, row.pac.file)) continue;
        if (row.pac.handle.empty()) list(missing, row.pac.file);
        else set.added.push_back({row.pac.file, row.pac.handle});
    }
    if (!missing.empty()) missing = "Not found: " + missing;
    if (set.added.size() == now_.added.size()) return nothing(missing.empty() ? "The whole kit is on already" : std::move(missing));
    says_ = std::move(missing);
    return propose(std::move(set));
}

bool OrbWeaver::toggle(std::string_view file) {
    const std::lock_guard guard{lock_};
    const auto row = std::ranges::find_if(kit_, [&](const KitRow& r) { return same(r.pac.file, file); });
    if (row == kit_.end()) return nothing(std::string(file) + " is not of this character's kit");
    Set set = now_;
    const bool on = row->dt ? same(set.body.name, file) : has(set, file);
    if (!on && row->pac.handle.empty()) return nothing(row->pac.file + " is neither beside the opened file nor in the game folder");
    says_.clear();
    const Pac pac{row->pac.file, row->pac.handle};
    if (row->dt) set.body = on ? Pac{} : pac;
    else if (on) std::erase_if(set.added, [&](const Pac& p) { return same(p.name, file); });
    else set.added.push_back(pac);
    return propose(std::move(set));
}

bool OrbWeaver::add(std::string_view name, std::string_view handle) {
    const std::lock_guard guard{lock_};
    if (character_.name.empty()) return nothing("Open a character's PAC first");
    if (has(shown(), name)) {
        says_ = std::string(name) + " is on already";
        return proposed_;
    }
    Set set = shown();
    set.added.push_back({std::string(name), std::string(handle)});
    says_.clear();
    return propose(std::move(set));
}

bool OrbWeaver::look(int index) {
    const std::lock_guard guard{lock_};
    if (index < 0 || static_cast<std::size_t>(index) >= looks_.size() || index == now_.look) return nothing({});
    Set set = now_;
    set.look = index;
    says_ = looks_[static_cast<std::size_t>(index)];
    return propose(std::move(set));
}

bool OrbWeaver::step_look(int by) {
    int next = 0;
    {
        const std::lock_guard guard{lock_};
        const int count = static_cast<int>(looks_.size());
        if (count < 2) return nothing("No other positions here");
        next = ((now_.look + by % count) % count + count) % count;
    }
    return look(next);
}

void OrbWeaver::settle() {
    const std::lock_guard guard{lock_};
    if (proposed_) now_ = std::exchange(next_, {});
    proposed_ = false;
}

void OrbWeaver::refuse(std::string_view unreadable) {
    const std::lock_guard guard{lock_};
    next_ = {};
    proposed_ = false;
    says_ = unreadable.empty() ? std::string{"These archives could not be put together; nothing was changed"}
                               : std::string(unreadable) + " is not an archive the Reader reads; nothing was changed";
}

std::vector<OrbWeaver::Pac> OrbWeaver::pacs() const {
    const std::lock_guard guard{lock_};
    if (character_.name.empty()) return {};
    const Set& set = shown();
    std::vector<Pac> out{set.body.name.empty() ? character_ : set.body};
    out.insert(out.end(), set.added.begin(), set.added.end());
    return out;
}

int OrbWeaver::look() const {
    const std::lock_guard guard{lock_};
    return shown().look;
}

std::string OrbWeaver::title() const {
    std::string out;
    for (const Pac& pac : pacs()) (out += out.empty() ? "" : " + ") += pac.name;
    const std::lock_guard guard{lock_};
    if (const auto at = static_cast<std::size_t>(shown().look); at < looks_.size() && looks_.size() > 1U) (out += " \xC2\xB7 ") += looks_[at];
    return out;
}

std::string OrbWeaver::says() const {
    const std::lock_guard guard{lock_};
    return says_;
}

std::vector<std::string> OrbWeaver::looks() const {
    const std::lock_guard guard{lock_};
    return looks_;
}

}  // namespace dmcresource::spider
