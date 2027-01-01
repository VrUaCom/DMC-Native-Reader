#pragma once

// What a file of the game says of itself, for the file check and the
// comparison (preflight.h): counts, sizes, and what in it is worth a look.
// Only what its own bytes prove; no guess about who made it.

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "dmcresource/dmc_resource.h"

namespace dmcresource::preflight {

// Something a comparison can name: "Vertices", "5212"; `digest` of the bytes
// behind it, 0 where the value says it all.
struct Fact final {
    std::string name, value;
    std::uint64_t digest{};
};

struct Remark final {
    bool broken{};  // it cannot be read as what it is; else only worth a look
    std::string text;
};

struct Contents final {
    std::vector<Fact> facts;
    std::vector<Remark> remarks;
    int textures{-1};        // of a texture set
    int highest_texture{-1};  // a model asks for, from 0
};

[[nodiscard]] Contents contents_of(Format format, std::span<const std::uint8_t> bytes);

// Quick, and only for telling bytes apart; never 0.
[[nodiscard]] std::uint64_t digest_of(std::span<const std::uint8_t> bytes) noexcept;

// "3 objects, 5 meshes, 5212 vertices, 24 bones, 176 x 181 x 36": the facts
// on a line; pictures are counted, not listed.
[[nodiscard]] std::string in_short(const std::vector<Fact>& facts);

}  // namespace dmcresource::preflight
