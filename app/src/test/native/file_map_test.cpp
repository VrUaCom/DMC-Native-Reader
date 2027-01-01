// What every byte of a file is (file_map.h), on files made here; with the
// user's own archives as arguments also on those.
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <random>
#include <vector>

#include "dmcresource/file_map.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/spider/session_actions.h"

using namespace dmcresource;

namespace {

void put(std::vector<std::uint8_t>& b, std::size_t at, std::uint64_t value, int size) {
    for (int i = 0; i < size; ++i) b[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(value >> (8 * i));
}
void put_f(std::vector<std::uint8_t>& b, std::size_t at, float value) { std::memcpy(b.data() + at, &value, 4); }

// One bone, one triangle, as in desktop_shell_test.cpp.
std::vector<std::uint8_t> make_mod() {
    std::vector<std::uint8_t> b(0x240);
    std::memcpy(b.data(), "MOD ", 4);
    put_f(b, 0x04, 1.01F);
    b[0x10] = b[0x11] = 1;
    put(b, 0x20, 0x200, 8);
    b[0x40] = 1;
    put(b, 0x42, 3, 2);
    put(b, 0x48, 0x80, 8);
    put(b, 0x80, 3, 2);
    put(b, 0x90, 0xD0, 8);
    put(b, 0x98, 0x100, 8);
    put(b, 0xA0, 0x130, 8);
    put(b, 0xA8, 0x140, 8);
    put(b, 0xB0, 0x150, 8);
    put(b, 0xC0, 0xE0, 8);
    put_f(b, 0xDC, 1.0F);
    put_f(b, 0xEC, 1.0F);
    for (std::size_t i = 0; i < 3; ++i) put_f(b, 0x100 + i * 12 + 8, 1.0F);
    put(b, 0x134, 4096, 2);
    put(b, 0x13A, 4096, 2);
    for (std::size_t i = 0; i < 3; ++i) put(b, 0x150 + i * 2, 0x1F, 2);
    put(b, 0x200, 0x10, 4);
    put(b, 0x204, 0x20, 4);
    put(b, 0x208, 0x30, 4);
    b[0x210] = 0xFF;
    return b;
}

// Every byte once: the parts of a part cover it from end to end.
void whole(const file_map::Map& map) {
    assert(map.known + map.kept + map.zeros + map.unknown == map.size);
    for (std::size_t i = 0; i < map.parts.size(); ++i) {
        const auto& p = map.parts[i];
        assert(p.at + p.size <= map.size);
        std::uint64_t at = p.at;
        for (const int c : p.inside) {
            const auto& q = map.parts[static_cast<std::size_t>(c)];
            assert(q.parent == static_cast<int>(i) && q.at >= p.at && q.at + q.size <= p.at + p.size && q.at <= at);
            at = std::max(at, q.at + q.size);
        }
        assert(p.inside.empty() || at == p.at + p.size);
    }
}

std::string names(const file_map::Map& map, std::uint64_t at) { return map.parts[static_cast<std::size_t>(map.part_at(at))].name; }

}  // namespace

int main(int argc, char** argv) {
    const auto mod = make_mod();
    const auto map = file_map::make(Format::Mod, mod, "MOD");
    whole(map);
    assert(names(map, 0x10) == "Objects" && names(map, 0x42) == "Vertices" && names(map, 0x82) == "Texture");
    assert(names(map, 0xD4).ends_with("points") && names(map, 0x131).ends_with("texture coordinates") && names(map, 0x08) == "Kept as it is");
    // The third point, 1 along z... of the normals: read as a row of three.
    assert(file_map::at_words(map, mod, 0x118 + 8).find("Number 2: 0, 0, 1") != std::string::npos);
    assert(map.known > mod.size() / 2);

    // Looking for things.
    assert(file_map::find(mod, "0x1A0", 0).at == 0x1A0 && file_map::find(mod, "@416", 0).at == 416 && !file_map::find(mod, "0x240", 0).found);
    assert(file_map::find(mod, "4D 4F 44", 0).at == 0 && !file_map::find(mod, "4D 4F 44", 1).found);
    assert(file_map::find(mod, "1.01f", 0).at == 4 && file_map::find(mod, "512i", 0).at == 0x20 && file_map::find(mod, "4096w", 0).at == 0x134);
    assert(file_map::find(mod, "mod", 0).at == 0 && !file_map::find(mod, "", 0).found);
    assert(file_map::dump(mod, 0, 1, 8) == "00000000  4D 4F 44 20 AE 47 81 3F  MOD .G.?\n");

    // A page: the parts of the file, then into one and up again.
    const auto first = file_map::page(map, mod, 0, 0, 16, 8);
    assert(first.part == 0 && first.up == -1 && !first.lines.empty() && first.next == 128 && first.back == 0);
    const auto head = file_map::page(map, mod, first.lines[0].at, first.lines[0].part, 16, 8);
    assert(head.title == "Head" && head.up == 0 && head.lines.size() >= 10U);
    assert(file_map::page(map, mod, 0, -2 - head.part, 16, 8).part == head.part);
    assert(file_map::page(map, mod, ~std::uint64_t{0}, -1, 16, 8).at == mod.size() - 1U);

    // Through a session, as the shells ask; an archive's file has its own bytes.
    std::vector<std::uint8_t> pac(0x40);
    std::memcpy(pac.data(), "PAC\0", 4);
    put(pac, 4, 2, 4);
    put(pac, 8, 0x40, 4);
    put(pac, 12, 0x40 + mod.size(), 4);
    pac.insert(pac.end(), mod.begin(), mod.end());
    pac.insert(pac.end(), 64U, std::uint8_t{'x'});
    auto opened = spider::actions::open_resource("two.pac", pac.data(), pac.size());
    assert(opened.session != nullptr && file_map::bytes_of(*opened.session).size() == pac.size());
    whole(file_map::make(*opened.session));
    auto child = open_session_child(opened.session.get(), 0);
    assert(child != nullptr && std::ranges::equal(file_map::bytes_of(*child), mod));
    opened.session.reset();  // the child keeps them
    const auto words = file_map::page_words(child.get(), 0, 0, 16, 8);
    assert(words.size() > 9U && (words.size() - 9U) % 4U == 0U && words[3] == std::to_string(mod.size()));
    assert(file_map::find_words(child.get(), "1.01f", 5)[1] == "4");  // from the start again
    assert(file_map::find_words(child.get(), "nowhere", 0)[1].empty() && file_map::page_words(nullptr, 0, 0, 1, 8).empty());

    // Damaged files of every kind: nothing is read outside, every byte is counted.
    std::mt19937 random{7};
    const char* const tags[] = {"MOD ", "EFM ", "SCM ", "SHW ", "HITS", "DDS ", "PAC", "PNST", "LIG2", "POS", "EVE", "CAM", "ITM", "STE", "EST", "SEF", "DCA", "dbsT", "Head"};
    for (int round = 0; round < 40000; ++round) {
        auto b = mod;
        b.resize(random() % 0x400U);
        for (auto& v : b) if (random() % 3U == 0U) v = static_cast<std::uint8_t>(random() % 4U == 0U ? 255U : random() % 64U);
        const char* tag = tags[random() % std::size(tags)];
        if (b.size() >= 4U) std::memcpy(b.data(), tag, std::strlen(tag) + (std::strlen(tag) < 4U ? 1U : 0U));
        const auto made = file_map::make(static_cast<Format>(random() % (static_cast<unsigned>(Format::PlayerTuning) + 1U)), b, "damaged");
        whole(made);
        if (!b.empty()) (void)file_map::page(made, b, random() % b.size(), -1, 16, 8);
    }

    for (int i = 1; i < argc; ++i) {
        std::ifstream file(argv[i], std::ios::binary);
        const std::vector<std::uint8_t> b((std::istreambuf_iterator<char>(file)), {});
        const auto walk = [](const auto& self, const Session* s, int depth) -> void {
            whole(file_map::make(*s));
            for (std::size_t c = 0; depth < 3 && c < s->children.size(); ++c)
                if (const auto inside = open_session_child(s, static_cast<int>(c))) self(self, inside.get(), depth + 1);
        };
        if (const auto s = spider::actions::open_resource(std::filesystem::path(argv[i]).filename().string(), b.data(), b.size()); s.session) walk(walk, s.session.get(), 0);
    }
    std::puts("file map: ok");
}
