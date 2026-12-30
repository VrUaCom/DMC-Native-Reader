#pragma once

// What is open, handed to Blender (v2.0 V2-06): a copy, never the game's file.
//
//   <name>.glb           the model as glTF 2.0: its objects, UV, normals,
//                        colours, textures (PNG), and the skeleton with its
//                        weights; with a motion on, that motion, every game
//                        frame (60 a second) as the view poses it
//   <name>.handoff.json  what it was made from: the files by SHA-256, the
//                        contract's version, what is in it and what is not
//   open_in_blender.py   what a Blender started by the Reader runs: imports
//                        the .glb into a new scene and writes blender_result.txt
//
// Blender reads glTF by itself, so no add-on is needed. The Reader starts a
// Blender of its own: one that is open already, with unsaved work, is not
// touched. Changes do not come back into the game's file (V2-07).
//
// DMC3 data are right-handed with Y up, as glTF; lengths go from the game's
// centimetres to metres on the root node.

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace dmcresource {
struct Session;
}

namespace dmcresource::spider::blender {

inline constexpr std::string_view kContract = "dmc.blender-handoff/1";

struct File final {
    std::string name;
    std::vector<std::uint8_t> bytes;
};

struct Handoff final {
    std::vector<File> files;   // the .glb first; empty: nothing to hand over
    std::string message;       // what is in it, or why not
    std::size_t objects{}, triangles{}, joints{}, textures{}, frames{};
    std::size_t fixed_parts{}; // parts whose bones could not be carried over exactly: in their pose now
};

// The model in the view. The motion that is on is walked through and left at
// `frame` again (NaN: no motion).
[[nodiscard]] Handoff make(Session* session, std::string_view name, float frame);

// Writes the files into `folder` (made, or used again: the last handoff's files
// are replaced, others stay). False: `error` says why.
[[nodiscard]] bool write(const Handoff& handoff, const std::filesystem::path& folder, std::string* error);

// A computer's Blender: `chosen` when it is one, else where Blender installs
// itself, the newest first; empty: not found. Phones have none.
[[nodiscard]] std::filesystem::path find(const std::filesystem::path& chosen);
// Starts it on a folder write() filled. False: `error` says why. Without a
// `window` it opens the copy, answers and ends (machines without a screen).
[[nodiscard]] bool open(const std::filesystem::path& program, const std::filesystem::path& folder, std::string* error, bool window = true);
// What that Blender said when it was done: one line, empty while it works.
[[nodiscard]] std::string result(const std::filesystem::path& folder);

// PNG, 8 bits RGBA.
[[nodiscard]] std::vector<std::uint8_t> encode_png(const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height);

}  // namespace dmcresource::spider::blender
