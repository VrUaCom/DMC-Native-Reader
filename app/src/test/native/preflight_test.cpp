// The file check: exact bytes, every slot's route, companions, and
// verdicts that never promise more than was looked at.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "dmcresource/preflight.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/spider/session_actions.h"
#include "dmcresource/stage_room.h"

#undef NDEBUG
#include <cassert>

using namespace dmcresource;
using preflight::SlotRoute;
using preflight::Status;
using Bytes = std::vector<std::uint8_t>;

namespace {

void put(Bytes& out, std::size_t at, std::uint32_t v) {
    if (out.size() < at + 4U) out.resize(at + 4U);
    for (int i = 0; i < 4; ++i) out[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
}

Bytes light() {
    Bytes b(0x920);
    std::memcpy(b.data(), "LIG2", 4);
    return b;
}

// An archive; an empty file is an empty slot.
Bytes pac(const std::vector<Bytes>& files) {
    Bytes out;
    put(out, 0, 0x00434150U);
    put(out, 4, static_cast<std::uint32_t>(files.size()));
    out.resize((8U + files.size() * 4U + 15U) / 16U * 16U);
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (files[i].empty()) continue;
        put(out, 8U + i * 4U, static_cast<std::uint32_t>(out.size()));
        out.insert(out.end(), files[i].begin(), files[i].end());
        out.resize((out.size() + 15U) / 16U * 16U);
    }
    return out;
}

const SlotRoute& at(const preflight::Receipt& file, std::string_view path) {
    const auto found = std::ranges::find(file.slots, path, &SlotRoute::path);
    assert(found != file.slots.end());
    return *found;
}

bool says(const std::vector<std::string>& reasons, std::string_view part) {
    return std::ranges::any_of(reasons, [part](const auto& r) { return r.find(part) != std::string::npos; });
}

}  // namespace

int main() {
    // SHA-256 of nothing and of "abc" (FIPS 180-4).
    const std::uint8_t abc[] = {'a', 'b', 'c'};
    assert(preflight::receive("file", "x.bin", abc)->sha256 == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    assert(preflight::receive("file", "x.bin", {})->sha256 == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

    // Empty, repeated, nested and nameless slots, each with its reason.
    Bytes mixed = pac({light(), {}, pac({light(), light()}), Bytes(64, 0x81)});
    put(mixed, 4, 5);  // a fifth slot (the header has room): the same file as slot 0
    std::uint32_t first = 0;
    std::memcpy(&first, mixed.data() + 8, 4);
    assert(first >= 8U + 5U * 4U);
    put(mixed, 8U + 4U * 4U, first);
    const auto file = preflight::receive("file", "a/mixed.pac", mixed);
    assert(file->route == "PAC" && file->slots.size() == 7U);
    assert(at(*file, "0").state == SlotRoute::State::routed && !at(*file, "0").route.empty());
    assert(at(*file, "1").state == SlotRoute::State::empty);
    assert(at(*file, "2").route == "PAC" && at(*file, "2/1").route == at(*file, "0").route);
    assert(at(*file, "3").state == SlotRoute::State::unknown);
    assert(at(*file, "4").state == SlotRoute::State::alias && at(*file, "4").reason.ends_with("slot 0"));
    // The same place in two archives goes by its contents, not by its number.
    assert(preflight::receive("file", "b.pac", pac({pac({light()})}))->slots.front().route == "PAC");

    // A cutscene's effect bank stands open: its list, then the records, which
    // have nothing in them that would say what they are. Only right after it.
    const std::string_view list = "G 164\r\nV 298\r\n# End\r\n";
    const Bytes ids(list.begin(), list.end());
    const Bytes records = pac({Bytes(96, 0x81), Bytes(368, 0x81)});
    const auto open_bank = preflight::receive("file", "m.pac", pac({ids, records, records}));
    assert(at(*open_bank, "1/0").route == "effect record" && at(*open_bank, "1/1").route == "effect record");
    assert(at(*open_bank, "2/0").state == SlotRoute::State::unknown);

    // All read: the structure passes; the engine and the game stay unknown.
    const Bytes good = pac({light(), light()});
    auto opened = spider::actions::open_resource("good.pac", good.data(), good.size());
    assert(opened.session);
    auto report = preflight::check(opened.session.get());
    assert(report.structure.status == Status::pass && report.structure.reasons.empty());
    assert(report.engine.status == Status::unknown && report.original_game.status == Status::unknown);
    assert(report.files.size() == 1U && report.files.front()->sha256 == preflight::receive("file", "good.pac", good)->sha256);
    // The same bytes make the same report; nothing changed.
    const auto again = preflight::check(opened.session.get());
    assert(again.key == report.key && again.changed.empty() && again.key.size() == 64U);
    // Another file beside it: another report, and what differs.
    const Bytes textures(32, 7);
    spider::actions::receive_textures(opened.session.get(), -1, "one.ptx", textures.data(), textures.size());
    auto next = preflight::check(opened.session.get());
    assert(next.key != report.key && next.changed == "one.ptx was added" && next.files.size() == 2U);
    const Bytes others(32, 8);
    spider::actions::receive_textures(opened.session.get(), -1, "one.ptx", others.data(), others.size());
    next = preflight::check(opened.session.get());
    assert(next.changed == "one.ptx has other bytes" && next.files.size() == 2U);
    assert(preflight::text(next).find("no longer counts") != std::string::npos && preflight::text(next).find("Original game") == std::string::npos);

    // A slot nobody reads: unknown, never a pass.
    opened = spider::actions::open_resource("mixed.pac", mixed.data(), mixed.size());
    report = preflight::check(opened.session.get());
    assert(report.structure.status == Status::unknown && says(report.structure.reasons, "[S3 route]") && says(report.structure.reasons, ": 3"));

    // Cut short: fails, and the game is not promised.
    Bytes cut = pac({light(), light(), light()});
    cut.resize(cut.size() / 2U);
    const auto broken = preflight::receive("file", "cut.pac", cut);
    assert(at(*broken, "2").state == SlotRoute::State::broken);
    Session made;
    made.receipts.push_back(broken);
    report = preflight::check(&made);
    assert(report.structure.status == Status::fail && report.original_game.status == Status::unknown && says(report.original_game.reasons, "[G2"));
    // A table larger than its file, and an archive inside itself by depth.
    Bytes huge;
    put(huge, 0, 0x00434150U);
    put(huge, 4, 0xFFFFFFFFU);
    assert(preflight::receive("file", "huge.pac", huge)->slots.front().state == SlotRoute::State::broken);
    Bytes deep = pac({light()});
    for (int i = 0; i < 8; ++i) deep = pac({deep});
    assert(preflight::receive("file", "deep.pac", deep)->slots_cut);

    // Nothing open, and a part of a file: said so.
    assert(preflight::check(nullptr).structure.status == Status::unknown);
    Session part;
    assert(says(preflight::check(&part).structure.reasons, "check the file it came from"));

    // JSON: one line per report, quotes escaped.
    Session named;
    named.receipts.push_back(preflight::receive("file", "a\"b.pac", good));
    const auto json = preflight::json(preflight::check(&named));
    assert(json.starts_with("{\"schema\":\"dmc.preflight/1\"") && json.find("a\\\"b.pac") != std::string::npos && json.ends_with("]}\n"));

    // Two copies of a file: what differs, by place, and in what.
    Bytes model(0x200), larger(0x240);
    for (Bytes* m : {&model, &larger}) {
        std::memcpy(m->data(), "MOD ", 4);
        (*m)[0x10] = 1;
        (*m)[0x11] = 3;
        (*m)[0x40] = 2;
        (*m)[0x42] = 100;
    }
    larger[0x42] = 44;
    larger[0x43] = 1;  // 300
    auto other_light = light();
    other_light[0x30] = 7;
    const auto read = [](std::string_view name, const Bytes& bytes) { return preflight::receive("file", name, bytes); };
    const auto was = read("game.pac", pac({light(), light(), pac({light(), other_light}), {}}));
    const auto now = read("mod.pac", pac({light(), other_light, pac({light(), light()}), other_light}));
    const auto same = preflight::compare(*was, *read("copy.pac", pac({light(), light(), pac({light(), other_light}), {}})));
    assert(same.same_bytes && same.text.find("byte for byte") != std::string::npos);
    const auto found = preflight::compare(*was, *now);
    std::cout << found.text;
    // 1, 2/1 differ and 3 is new; the archive 2 is told by its slots.
    assert(!found.same_bytes && found.same == 2U && found.changed == 2U && found.only_first == 0U && found.only_second == 1U);
    assert(found.text.find("\n2/1  ") != std::string::npos && found.text.find("\n2  ") == std::string::npos);
    const auto less = preflight::compare(*now, *was);
    assert(less.only_first == 1U && less.text.find("ONLY IN mod.pac") != std::string::npos);
    // Files of one kind by what they count; of two kinds, said.
    const auto models = preflight::compare(*read("a.mod", model), *read("a.mod", larger));
    std::cout << models.text;
    assert(models.text.find("Vertices: 100 \xE2\x86\x92 300") != std::string::npos && models.text.find("Bones") == std::string::npos);
    assert(models.text.find("the other a.mod") != std::string::npos);
    assert(preflight::compare(*read("a.mod", model), *was).text.find("two kinds") != std::string::npos);
    // Only laid out in another way.
    auto padded = pac({light(), other_light});
    padded.resize(padded.size() + 64U);
    const auto loose = preflight::compare(*read("a.pac", pac({other_light, light()})), *read("b.pac", pac({light(), other_light})));
    assert(loose.changed == 2U);
    assert(preflight::compare_with(nullptr, "x", {}).find("open the file itself") != std::string::npos);

    // What a file holds, and what in it is worth a look.
    const auto dds = [](std::uint32_t side, std::uint32_t levels, std::size_t payload) {
        Bytes b(128U + payload);
        const auto put = [&b](std::size_t at, std::uint32_t v) { std::memcpy(b.data() + at, &v, 4); };
        std::memcpy(b.data(), "DDS ", 4);
        put(4, 124); put(8, 0x1007); put(12, side); put(16, side); put(28, levels); put(76, 32); put(80, 0x41); put(88, 32);
        return b;
    };
    using preflight::contents_of;
    const auto whole = contents_of(Format::Dds, dds(64, 7, 64 * 64 * 4));
    assert(whole.remarks.empty() && whole.facts.size() == 1U && whole.facts[0].value == "64 \xC3\x97 64, 32 bits a pixel");
    const auto flat = contents_of(Format::Dds, dds(64, 1, 64 * 64 * 4));
    assert(flat.remarks.size() == 1U && !flat.remarks[0].broken && flat.remarks[0].text.find("mip levels") != std::string::npos);
    const auto torn = contents_of(Format::Dds, dds(64, 7, 100));
    assert(torn.remarks.size() == 1U && torn.remarks[0].broken && torn.remarks[0].text.find("cut short") != std::string::npos);
    assert(contents_of(Format::Dds, Bytes(64, 1)).facts.empty() && contents_of(Format::Shw, Bytes(8, 1)).remarks.at(0).broken);
    assert(contents_of(Format::Mod, {}).facts.empty());
    assert(preflight::in_short({{"Vertices", "1"}, {"Meshes", "1"}, {"Bones", "24"}, {"Size", "1 x 2"}, {"Texture 0", "a", 5}}) == "1 vertex, 1 mesh, 24 bones, 1 x 2");
    assert(preflight::digest_of({}) != 0U && preflight::digest_of(light()) != preflight::digest_of(other_light));
    // A broken thing inside an archive is the archive's failure, named by its slot; a mere look is not.
    for (const bool damaged : {true, false}) {
        const auto held = read("held.pac", pac({light(), damaged ? dds(64, 7, 100) : dds(64, 1, 64 * 64 * 4)}));
        assert(held->remarks.size() == 1U && held->remarks[0].text.starts_with("1  Picture"));
        Session session;
        session.receipts.push_back(held);
        const auto report = preflight::check(&session);
        const auto said = preflight::text(report);
        assert((report.structure.status == preflight::Status::fail) == damaged);
        assert((said.find("WORTH A LOOK") == std::string::npos) == damaged && said.find("\nIN IT\n") != std::string::npos);
        assert(preflight::json(report).find("\"remarks\":[{\"broken\":") != std::string::npos);
    }
    std::cout << "preflight: ok\n";
}
