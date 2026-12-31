// NBZ volumes read in place. The volumes are made here, of this test's own
// text; no game data.
#include "dmcresource/spider/game_library.h"
#include "dmcresource/spider/game_volume.h"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

using namespace dmcresource::spider;
namespace fs = std::filesystem;

namespace {

struct Entry final {
    std::string path, text;
    std::vector<std::uint8_t> packed{};  // method 8 when given
    bool damaged{}, encrypted{};
};

std::uint32_t crc_of(const std::string& text) {
    std::uint32_t c = ~0U;
    for (const char x : text) {
        c ^= static_cast<std::uint8_t>(x);
        for (int i = 0; i < 8; ++i) c = (c >> 1U) ^ ((c & 1U) != 0U ? 0xEDB88320U : 0U);
    }
    return ~c;
}
void put(std::string& out, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out += static_cast<char>((value >> (8 * i)) & 0xFFU);
}

std::string zip(const std::vector<Entry>& entries, const std::string& comment = "") {
    std::string out, directory;
    for (const Entry& e : entries) {
        const std::string stored = e.packed.empty() ? e.text : std::string(e.packed.begin(), e.packed.end());
        const std::uint32_t crc = crc_of(e.text) ^ (e.damaged ? 1U : 0U), at = static_cast<std::uint32_t>(out.size());
        const std::uint32_t flags = e.encrypted ? 1U : 0U, method = e.packed.empty() ? 0U : 8U;
        const auto common = [&](std::string& to) {
            put(to, 20U, 2); put(to, flags, 2); put(to, method, 2); put(to, 0U, 4); put(to, crc, 4);
            put(to, static_cast<std::uint32_t>(stored.size()), 4); put(to, static_cast<std::uint32_t>(e.text.size()), 4);
            put(to, static_cast<std::uint32_t>(e.path.size()), 2);
        };
        put(out, 0x04034B50U, 4); common(out); put(out, 3U, 2); out += e.path + "xyz" + stored;
        put(directory, 0x02014B50U, 4); put(directory, 20U, 2); common(directory);
        put(directory, 2U, 2); put(directory, 0U, 2); put(directory, 0U, 2); put(directory, 0U, 2); put(directory, 0U, 4); put(directory, at, 4);
        directory += e.path + "pq";
    }
    const auto start = static_cast<std::uint32_t>(out.size());
    out += directory;
    put(out, 0x06054B50U, 4); put(out, 0U, 4);
    put(out, static_cast<std::uint32_t>(entries.size()), 2); put(out, static_cast<std::uint32_t>(entries.size()), 2);
    put(out, static_cast<std::uint32_t>(directory.size()), 4);
    put(out, start + 99U, 4);  // wrong on purpose: the game counts back from the end record
    put(out, static_cast<std::uint32_t>(comment.size()), 2);
    return out + comment;
}

void write(const fs::path& path, const std::string& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << bytes;
}
std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}
std::string read(const std::string& path) {
    std::ifstream in(fs::path(std::u8string(path.begin(), path.end())), std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace

int main() {
    assert(volume::is_volume("DMC3-0.nbz") && volume::is_volume("x.NBZ") && !volume::is_volume(".nbz") && !volume::is_volume("st001.pac"));
    assert(volume::game_number("dmc3-0.nbz") == 0 && volume::game_number("DMC3-12.NBZ") == 12);
    for (const char* other : {"DMC3-.nbz", "DMC3-01.nbz", "DMC3-1a.nbz", "DMC3--1.nbz", "backup.nbz"}) assert(volume::game_number(other) == -1);

    const fs::path root = fs::temp_directory_path() / fs::path(u8"dmc том ") += std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const fs::path game = root / "game", cache = root / "cache";
    volume::set_cache(utf8(cache));

    // "abcabcabcabc" with fixed codes.
    const std::vector<std::uint8_t> packed{0x4b, 0x4c, 0x4a, 0x4e, 0x84, 0x21, 0x00};
    write(game / "DMC3-0.nbz", zip({{"GData.afs/st001.pac", "zero"}, {"GData.afs/st001cfg.pac", "abcabcabcabc", packed}, {"GData.afs/", ""},
                                     {"GData.afs/em000.pac", "enemy"}, {"../../up.pac", "up"}, {"GData.afs/EM000.pac", "twice"},
                                     {"Sound\\bgm:1.ogg", "song"}, {"GData.afs/bad.pac", "bad", {}, true}, {"GData.afs/shut.pac", "shut", {}, false, true}},
                                    "a note at the end"));
    write(game / "DMC3-1.nbz", zip({{"GData.afs/st001.pac", "one"}}));
    write(game / "DMC3-3.nbz", zip({{"GData.afs/st001.pac", "three"}, {"GData.afs/st003.pac", "only here"}}));
    write(game / "broken.nbz", "PK, but no directory at the end of it");
    write(game / "loose" / "st001.pac", "loose");
    write(game / "loose" / "em000.pac", "loose enemy");

    GameLibrary library;
    const auto add = [&](const fs::path& path) { assert(library.add(utf8(path.filename()), utf8(path.parent_path()), utf8(path))); };
    add(game / "loose" / "st001.pac");
    add(game / "loose" / "em000.pac");
    for (const char* name : {"broken.nbz", "DMC3-0.nbz", "DMC3-1.nbz", "DMC3-3.nbz", "DMC3-0.nbz"}) add(game / name);
    assert(library.volumes().size() == 4U && library.volumes()[1].files == 8U && !library.volumes()[0].error.empty());

    // Nothing is brought until it is asked for, then only that.
    const auto* stage = library.find("ST001.pac");
    assert(stage != nullptr && stage->inside == "GData.afs/st001.pac" && volume::is_inside(stage->handle) && read(stage->handle).empty());
    std::string why;
    assert(volume::fetch(stage->handle, &why) && why.empty() && read(stage->handle) == "one");  // DMC3-1 over DMC3-0; DMC3-3 is not reached
    const auto origin = volume::origin(stage->handle);
    assert(origin.volume == "DMC3-1.nbz" && origin.member == "GData.afs/st001.pac" && origin.folder == utf8(game));
    // The folder of the file opened still comes first.
    assert(library.find("st001.pac", utf8(game / "loose"))->volume < 0);

    assert(volume::home(stage->handle) == utf8(game) && volume::home(utf8(fs::path(stage->handle).parent_path())) == utf8(game) &&
           volume::home(utf8(game)).empty());
    assert(library.find("st001.pac", utf8(fs::path(stage->handle).parent_path()))->handle == stage->handle);

    const auto* config = library.find("st001cfg.pac");
    assert(config != nullptr && volume::fetch(config->handle, &why) && read(config->handle) == "abcabcabcabc");
    assert(library.companions("st001.pac", utf8(game))[1].handle == config->handle);

    // Names that would leave the cache, that a system refuses, or that are there twice.
    const auto* up = library.find("up.pac");
    assert(up != nullptr && up->handle.find("..") == std::string::npos && volume::fetch(up->handle, &why) && read(up->handle) == "up");
    const auto* song = library.find("bgm:1.ogg");
    assert(song != nullptr && song->inside == "Sound/bgm:1.ogg" && volume::fetch(song->handle, &why) && read(song->handle) == "song");
    std::size_t total = 0;
    const auto enemies = library.search("EM000", 100U, &total);
    assert(total == 3U && enemies.size() == 3U && enemies[0].handle != enemies[1].handle);

    // Damage is named, never shown.
    assert(!volume::fetch(library.find("bad.pac")->handle, &why) && why.find("checksum") != std::string::npos && read(library.find("bad.pac")->handle).empty());
    assert(!volume::fetch(library.find("shut.pac")->handle, &why) && why.find("encrypted") != std::string::npos);
    assert(volume::fetch(utf8(game / "loose" / "st001.pac"), &why));  // no volume's file: nothing to bring

    assert(volume::verify(song->handle, &why) && !volume::verify(library.find("bad.pac")->handle, &why));

    // What a list says.
    const auto stages = library.search("st001.pac", 100U, &total);
    assert(total == 4U);
    int hidden = 0;
    for (const auto& line : stages) hidden += line.detail.find("the game takes the one in DMC3-1.nbz") != std::string::npos ? 1 : 0;
    assert(hidden == 3 && library.search("st001 gdata.afs", 1U, &total).size() == 1U && total == 4U);
    const auto lines = library.volume_lines();
    assert(lines[0].detail.find("not an NBZ") != std::string::npos && lines[1].detail.starts_with("8 files") &&
           lines[3].detail.find("DMC3-2.nbz is missing") != std::string::npos);
    assert(library.group(LibraryGroup::stages).size() == 2U && library.group(LibraryGroup::stages)[0]->handle == stage->handle);

    // The cache's own files are not a second copy; the volume is read once.
    const std::size_t before = library.size();
    assert(library.add("st001.pac", "x", stage->handle) && library.size() == before);
    const auto again = volume::open(utf8(game / "DMC3-0.nbz"), "DMC3-0.nbz", utf8(game), nullptr);
    assert(again != nullptr && again == volume::open(utf8(game / "DMC3-0.nbz"), "DMC3-0.nbz", utf8(game), nullptr));

    // Another volume under the same name has files of its own.
    const std::string old = stage->handle;
    write(game / "DMC3-1.nbz", zip({{"GData.afs/st001.pac", "changed"}}));
    GameLibrary fresh;
    assert(fresh.add("DMC3-1.nbz", utf8(game), utf8(game / "DMC3-1.nbz")));
    const auto* changed = fresh.find("st001.pac");
    assert(changed->handle != old && volume::fetch(changed->handle, &why) && read(changed->handle) == "changed");

    // The files used longest ago leave when the cache is full.
    // (Set by hand: Windows gives files written within one tick the same time.)
    const fs::path oldest{std::u8string(old.begin(), old.end())};
    fs::last_write_time(oldest, fs::last_write_time(oldest) - std::chrono::hours(1));
    volume::set_budget(16U);
    assert(volume::fetch(library.find("st003.pac")->handle, &why) && read(library.find("st003.pac")->handle) == "only here" && read(old).empty());
    assert(volume::fetch(old, &why) || !why.empty());  // the volume changed under it: brought right or refused, never wrong
    assert(read(old).empty() || read(old) == "one");

#ifndef _WIN32
    // As Android gives it: a descriptor, closed right after.
    const int descriptor = ::open((game / "DMC3-3.nbz").c_str(), O_RDONLY);
    const auto document = volume::open_descriptor(descriptor, "DMC3-0.nbz", "primary:game", &why);
    ::close(descriptor);
    GameLibrary phone;
    assert(document != nullptr && phone.add("DMC3-0.nbz", "primary:game", "content://x/DMC3-0.nbz") &&
           phone.add_volume("DMC3-0.nbz", "primary:game", document.get(), {}));
    const auto* there = phone.find("st003.pac", "primary:game");
    assert(there != nullptr && volume::fetch(there->handle, &why) && read(there->handle) == "only here");
#endif
    fs::remove_all(root);
    std::cout << "game_volume_test: ok\n";
}
