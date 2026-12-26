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
    std::cout << "preflight: ok\n";
}
