// The MCP server over files made here: the handshake, every tool, and bad lines.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include "../../main/cpp/mcp_server.h"

namespace fs = std::filesystem;

int main(int argc, char** argv) {
    const fs::path folder = fs::temp_directory_path() / "dmc-mcp-test";
    fs::remove_all(folder);
    fs::create_directories(folder / "GData");
    std::vector<char> note{'o', 'n', 'e', '\r', '\n', 't', 'w', 'o', ' ', '"', 'x', '"', '\r', '\n'};
    note.resize(64);
    std::vector<char> pac(0x40);
    std::memcpy(pac.data(), "PAC\0", 4);
    pac[4] = 1;
    pac[8] = 0x40;
    pac.insert(pac.end(), note.begin(), note.end());
    std::ofstream(folder / "GData/two.pac", std::ios::binary).write(pac.data(), static_cast<std::streamsize>(pac.size()));
    pac[0x41] = 'N';
    std::ofstream(folder / "GData/two_mod.pac", std::ios::binary).write(pac.data(), static_cast<std::streamsize>(pac.size()));
    std::ofstream(folder.parent_path() / "outside.pac", std::ios::binary).write(pac.data(), static_cast<std::streamsize>(pac.size()));

    dmc_mcp::Server server{argc > 1 ? fs::path{argv[1]} : folder};
    const auto ask = [&server](const std::string& line) { return server.answer(line).value(); };
    const auto has = [](const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; };
    const auto call = [&ask](const std::string& tool, const std::string& arguments) {
        return ask(R"({"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":")" + tool + R"(","arguments":)" + arguments + "}}");
    };
    assert(has(ask(R"({"jsonrpc":"2.0","id":0,"method":"initialize","params":{"protocolVersion":"2024-11-05","capabilities":{}}})"), R"("id":0,"result":{"protocolVersion":"2024-11-05")"));
    assert(has(ask(R"({"jsonrpc":"2.0","id":"a\"b","method":"initialize","params":{"protocolVersion":"1999"}})"), R"("id":"a\"b","result":{"protocolVersion":"2025-06-18")"));
    assert(!server.answer(R"({"jsonrpc":"2.0","method":"notifications/initialized"})"));
    assert(ask(R"({"jsonrpc":"2.0","id":1,"method":"ping"})") == R"({"jsonrpc":"2.0","id":1,"result":{}})");
    const auto list = ask(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");
    for (const char* name : {"find_files", "open_file", "file_details", "file_bytes", "find_bytes", "check_file", "compare_files", "picture"}) assert(has(list, std::string{"\"name\":\""} + name));
    if (argc > 1) {  // the user's own folder: what an AI would ask of a character
        for (const auto& [tool, arguments] : {std::pair{"find_files", R"({"words":"pl000"})"}, {"open_file", R"({"file":"pl000.pac"})"}, {"file_bytes", R"({"file":"pl000.pac","inside":[1],"at":1400})"},
                                              {"find_bytes", R"({"file":"pl000.pac","wanted":"SHW"})"}, {"picture", R"({"file":"pl000.pac","motion":3,"frame":20})"}})
            std::printf("%s\n", call(tool, arguments).substr(0, 1500).c_str());
        return 0;
    }
    assert(has(call("find_files", "{}"), "2 files") && !has(call("find_files", "{}"), folder.string()));
    assert(has(call("open_file", R"({"file":"two.pac"})"), "Files inside (1)"));
    assert(has(call("file_details", R"({"file":"two.pac","inside":[0]})"), R"(two \"x\")"));
    assert(has(call("file_bytes", R"({"file":"two.pac","at":65})"), "00000041") && has(call("file_bytes", R"({"file":"two.pac","part":1})"), "This is part 1"));
    assert(has(call("find_bytes", R"({"file":"two.pac","wanted":"TWO"})"), "0x45"));
    assert(has(call("check_file", R"({"file":"two.pac"})"), "SHA-256"));
    assert(has(call("compare_files", R"({"first":"two.pac","second":"two_mod.pac"})"), "\"isError\":false"));
    assert(has(call("picture", R"({"file":"two.pac","inside":[0]})"), R"("type":"image","data":"iVBORw0KGgo)"));
    // What is not there, and what is outside the folder.
    for (const char* name : {"none.pac", "../outside.pac", "outside.pac", "/etc/passwd", ""}) assert(has(call("open_file", std::string{R"({"file":")"} + name + "\"}"), "\"isError\":true"));
    assert(has(call("open_file", R"({"file":"two.pac","inside":[5]})"), "There is no file 5"));
    assert(has(call("delete_file", "{}"), "-32602") && has(ask(R"({"jsonrpc":"2.0","id":3,"method":"resources/list"})"), "-32601"));
    for (const char* line : {"", "{", "[]", "nul", R"({"id":1})", R"({"id":1,"method":"\ud800"})", R"({"id":{},"method":"ping"})", "{\"id\":1,\"method\":\"ping\"} x"}) assert(has(ask(line), "\"error\""));
    std::mt19937 random{3};
    const std::string good = R"({"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"file_bytes","arguments":{"file":"two.pac","inside":[0],"at":12,"rows":4}}})";
    for (int i = 0; i < 20000; ++i) {
        auto bad = good;
        for (unsigned k = random() % 4U + 1U; k != 0U; --k) bad[random() % bad.size()] = static_cast<char>(random() % 256U);
        (void)server.answer(bad);
    }
    assert(has(ask(std::string(100000, '[')), "-32700"));
    fs::remove_all(folder);
    fs::remove(folder.parent_path() / "outside.pac");
    std::puts("mcp: ok");
}
