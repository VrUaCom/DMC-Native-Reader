// Spider Orb Weaver: what is put on around a character is what stands on the screen.
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <iostream>
#include <string>

#include "dmcresource/spider/orb_weaver.h"

using namespace dmcresource::spider;

namespace {

std::string row_of(const std::vector<KitRow>& kit, bool dt, bool start) {
    for (const auto& row : kit) if (row.dt == dt && row.pac.start == start && !row.pac.handle.empty()) return row.pac.file;
    assert(false);
    return {};
}
bool on(OrbWeaver& web, const GameLibrary& library, const std::string& file) {
    for (const auto& row : web.offer(library, "")) if (row.pac.file == file) return row.on;
    return false;
}

}  // namespace

int main() {
    GameLibrary bare;
    bare.add("pl000.pac", "g", "g/pl000.pac");
    GameLibrary all = bare;
    for (const auto& row : bare.kit("pl000.pac", "", "")) assert(all.add(row.pac.file, "g", "g/" + row.pac.file));

    OrbWeaver web;
    assert(web.pacs().empty() && web.title().empty() && !web.start() && !web.whole() && !web.look(0) && !web.step_look(1));
    assert(!web.add("a.pac", "a") && !web.says().empty());

    // Nothing of its kit beside it: nothing to assemble, and it says what is missing.
    web.open("pl000.pac", "g/pl000.pac");
    assert(web.pacs().size() == 1U && web.title() == "pl000.pac");
    assert(!web.offer(bare, "").empty() && !web.start() && web.says().starts_with("Not found: "));
    assert(!web.toggle(row_of(all.kit("pl000.pac", "", ""), false, true)) && web.says().find("neither beside") != std::string::npos);

    // What it starts with is on only when the scene stands.
    const auto kit = web.offer(all, "");
    const std::string first = row_of(kit, false, true), dt = row_of(kit, true, false);
    assert(web.start() && web.says().starts_with("Added with it: ") && web.pacs().size() > 1U);
    assert(!on(web, all, first));
    web.refuse(first);
    assert(web.pacs().size() == 1U && !on(web, all, first) && web.says().starts_with(first));
    assert(web.start());
    web.settle();
    const auto started = web.pacs();
    assert(started.size() > 1U && started.front().name == "pl000.pac" && on(web, all, first));
    assert(!web.start());  // only once

    // Off, refused: still on. Off, settled: off. In any case of letters.
    std::string upper = first;
    std::ranges::transform(upper, upper.begin(), [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; });
    assert(web.toggle(upper) && web.pacs().size() == started.size() - 1U);
    web.refuse();
    assert(on(web, all, first) && web.pacs().size() == started.size());
    assert(web.toggle(first));
    web.settle();
    assert(!on(web, all, first));

    // A Devil Trigger body stands in the character's place; the character's kit stays its own.
    assert(web.toggle(dt) && web.pacs().front().name == dt);
    web.settle();
    assert(on(web, all, dt) && web.title().starts_with(dt) && web.toggle(first));
    web.settle();
    assert(web.pacs().front().name == dt && web.toggle(dt) && web.pacs().front().name == "pl000.pac");
    web.settle();

    // The whole kit once, with no Devil Trigger body; a second time there is nothing to do.
    assert(web.whole());
    web.settle();
    for (const auto& row : web.offer(all, "")) assert(row.on == !row.dt);
    assert(!web.whole() && !web.says().empty());

    // By hand: several make one set, the same file only once, and all of them go when it is refused.
    const auto before = web.pacs().size();
    assert(web.add("one.pac", "1") && web.add("two.pac", "2") && web.add("ONE.pac", "3") && web.pacs().size() == before + 2U);
    web.refuse("two.pac");
    assert(web.pacs().size() == before && !web.add(first, "x"));

    // Looks, round and round; a character with one look has none to step to.
    assert(!web.toggle("nothing.pac"));
    web.open("em000.pac", "g/em000.pac");
    const auto looks = web.looks();
    assert(looks.size() > 1U && web.look() == 0 && !web.look(0) && !web.look(-1) && !web.look(static_cast<int>(looks.size())));
    assert(web.step_look(-1) && web.look() == static_cast<int>(looks.size()) - 1 && web.title().ends_with(looks.back()));
    web.refuse();
    assert(web.look() == 0);
    assert(web.look(1));
    web.settle();
    assert(web.look() == 1 && web.pacs().size() == 1U);

    // Another file: nothing of the old one stays, and an offer for it that comes late is dropped.
    web.open("", "");
    assert(web.pacs().empty() && web.looks().empty() && web.look() == 0 && web.offer(all, "").empty());
    std::cout << "orb weaver: ok\n";
}
