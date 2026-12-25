// What an opened file is, in plain words: every kind has them, and they say
// what is in the file.
#include <cstdint>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "dmcresource/inspection_format.h"
#include "dmcresource/native_module.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/spider/about.h"
#include "dmcresource/spider/app_info.h"
#include "dmcresource/spider/glossary.h"
#include "dmcresource/spider/session_actions.h"

#undef NDEBUG
#include <cassert>

using namespace dmcresource;

int main() {
    // No format the Reader reads is without its words.
    for (const auto& module : NativeModuleRegistry::modules()) {
        const auto words = spider::format_words(module.format);
        assert(words.what != "unknown file" && !words.many.empty());
        assert(words.sentence.size() > 20U && words.sentence.ends_with('.'));
    }
    assert(spider::format_words(Format::Unknown).what == "unknown file");
    assert(spider::about_line(nullptr, "x").empty() && spider::about_text(nullptr, "x").empty());

    std::vector<std::uint8_t> light(0x920);
    std::memcpy(light.data(), "LIG2", 4);
    // Two light files in an archive.
    std::vector<std::uint8_t> pac(32);
    std::memcpy(pac.data(), "PAC\0", 4);
    pac[4] = 2;
    pac[8] = 32;
    const std::uint32_t second = 32U + 0x920U;
    std::memcpy(pac.data() + 12, &second, 4);
    pac.insert(pac.end(), light.begin(), light.end());
    pac.insert(pac.end(), light.begin(), light.end());
    const auto opened = spider::actions::open_resource("lamps.pac", pac.data(), pac.size());
    assert(opened.session);
    const auto text = spider::about_text(opened.session.get(), "lamps.pac");
    assert(text.starts_with("WHAT THIS IS\n") && text.find("- 2 light files\n") != std::string::npos);
    assert(text.find("ON THE SCREEN\n") != std::string::npos && text.find("open every file inside") != std::string::npos);
    // Info: the plain part first, the exact one below.
    const auto info = spider::actions::session_info_text(opened.session.get(), {.title = "lamps.pac"});
    assert(info.find("WHAT THIS IS") < info.find("FULL DESCRIPTION") && info.find("FULL DESCRIPTION") < info.find("\nSTRUCTURE\n"));

    // The full description: every line of the tree is there as it was; words only
    // follow a line, once for a name.
    const auto tree = format_inspection_tree(opened.session->inspection);
    std::size_t at = info.find("\nSTRUCTURE\n");
    std::istringstream lines{tree};
    for (std::string line; std::getline(lines, line);) {
        at = info.find("\n" + line, at);
        assert(at != std::string::npos);
        ++at;
    }
    assert(spider::explained("  Width: 256  [X]\n  Width: 8\nBone 3\nno such\n") ==
           "  Width: 256  [X]  \xE2\x80\x94 in pixels\n  Width: 8\nBone 3  \xE2\x80\x94 one bone\nno such\n");
    assert(spider::field_words("  Family: PTX  [DATA_CONFIRMED]") == spider::format_words(Format::Ptx).sentence);
    assert(spider::field_words("Header+0x1C: 0") == spider::field_words("Header+0x08") && !spider::field_words("Header+0x08").empty());

    // A light file with one lamp that is there.
    auto one = light;
    one[0x20] = 1;
    const auto lamp = spider::actions::open_resource("lamp.lig", one.data(), one.size());
    assert(lamp.session && spider::about_line(lamp.session.get(), "lamp.lig") == "1 light");

    // Bytes of no known kind: said so, nothing made up.
    const std::vector<std::uint8_t> noise(64, 0x81);
    const auto raw = spider::actions::open_resource("x.bin", noise.data(), noise.size());
    assert(raw.session && spider::about_line(raw.session.get(), "x.bin") == "File of a kind the Reader does not know");
    std::cout << "about: ok\n";
}
