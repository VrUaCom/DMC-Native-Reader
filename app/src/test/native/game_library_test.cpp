// The game folder every shell shares: what the files are, and what belongs together.
#include "dmcresource/spider/game_library.h"

#include <cassert>
#include <iostream>
#include <string>

using namespace dmcresource::spider;

int main() {
    assert(library_group("pl000.pac") == LibraryGroup::characters);
    assert(library_group("PL021.PAC") == LibraryGroup::characters);
    assert(library_group("pl000_00_3.pac") == LibraryGroup::other);
    assert(library_group("em028.pac") == LibraryGroup::enemies);
    assert(library_group("plwp_sword.pac") == LibraryGroup::weapons);
    assert(library_group("st001.pac") == LibraryGroup::stages);
    assert(library_group("st001cfg.pac") == LibraryGroup::other);
    assert(library_group("st001_effect.pac") == LibraryGroup::other);
    assert(library_group("m01_c02_movie.pac") == LibraryGroup::cutscenes);
    assert(library_group("m18_s00.pac") == LibraryGroup::cutscenes);
    assert(library_group("m18_c00.pac") == LibraryGroup::cutscenes);
    assert(library_group("m10_b01.pac") == LibraryGroup::cutscenes);
    assert(library_group("menu.pac") == LibraryGroup::other);
    assert(library_group("m_c1.pac") == LibraryGroup::other);
    assert(library_group(".pac") == LibraryGroup::other);
    assert(library_group(std::string(500, 'a') + ".pac") == LibraryGroup::other);

    GameLibrary library;
    assert(library.find("st001.pac") == nullptr && library.group(LibraryGroup::stages).empty());
    for (const char* name : {"st002.pac", "ST001.pac", "st001_effect.pac", "snd_r001.pac", "em000.pac", "pl000.pac", "readme.txt"})
        assert(library.add(name, "a", std::string("a/") + name));
    assert(library.add("st001_effect.pac", "b", "b/st001_effect.pac"));
    assert(library.add("static_effect.pac", "b", "b/static_effect.pac"));

    // Any case; the folder of the opened file first, else the first one added.
    assert(library.find("st001_EFFECT.pac")->handle == "a/st001_effect.pac");
    assert(library.find("st001_effect.pac", "b")->handle == "b/st001_effect.pac");
    assert(library.find("st001_effect.pac", "c")->handle == "a/st001_effect.pac");

    const auto stages = library.group(LibraryGroup::stages);
    assert(stages.size() == 2U && stages[0]->name == "ST001.pac" && stages[1]->label == "st002");
    for (const auto* file : library.group(LibraryGroup::other)) assert(file->name != "readme.txt");

    const auto stage = library.companions("st001.pac", "b");
    assert(stage.size() == 4U);
    assert(stage[0].role == "effects" && stage[0].handle == "b/st001_effect.pac");
    assert(stage[1].role == "config" && stage[1].file == "st001cfg.pac" && stage[1].handle.empty());
    assert(stage[2].role == "sounds" && stage[2].handle == "a/snd_r001.pac");
    assert(stage[3].role == "common" && stage[3].start);

    bool weapon = false;
    for (const auto& entry : library.companions("pl000.pac")) {
        if (entry.role == "dt") assert(!entry.start);
        weapon = weapon || (entry.role == "weapon" && entry.start);
        assert(entry.role != "effects");
    }
    assert(weapon);
    // The kit: in menu order, with what is put on whatever the case.
    const auto kit = library.kit("pl000.pac", "", "");
    assert(!kit.empty() && kit.front().title == "Weapons");
    const auto worn = library.kit("pl000.pac", "", "\n" + kit.front().pac.file + "\nnone.pac");
    assert(worn.size() == kit.size() && worn.front().on && !worn.back().on);
    for (const auto& row : kit) assert(!row.on && row.dt == (row.title == "Devil Trigger") && !(row.dt && row.pac.start));
    assert(library.kit("st001.pac", "", "").empty());
    // A companion of its own stage asks for nothing but the common effects.
    assert(library.companions("st001_effect.pac").size() == 1U);
    assert(library.companions("static_effect.pac").empty());
    // An enemy that takes effects from another one's archive.
    const auto abyss = library.companions("EM006.pac");
    assert(!abyss.empty() && abyss.front().role == "lender" && abyss.front().file == "em000.pac");
    assert(library.companions("em034.pac").size() == 1U);

    GameLibrary full;
    for (std::size_t i = 0; i + 1U < GameLibrary::max_files; ++i) assert(full.add("f" + std::to_string(i), "", ""));
    assert(!full.add("last", "", "") && full.size() == GameLibrary::max_files);
    assert(!full.add("over", "", "") && full.find("over") == nullptr);
    std::cout << "game library: ok\n";
}
