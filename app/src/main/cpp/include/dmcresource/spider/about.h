#pragma once

// What an opened file is, in plain words: for a person who knows the game and
// not its formats. The same in every shell. Info opens with it, and its first
// line shows as soon as a file is open. Only what is known is said; where the
// meaning of a file's numbers is still open, it says that.

#include <string>
#include <string_view>

#include "dmcresource/dmc_resource.h"

namespace dmcresource {
struct Session;
}

namespace dmcresource::spider {

// A format in words: "3D model", and a sentence on what the game keeps in it.
struct FormatWords final {
    std::string_view what;      // one of them
    std::string_view many;      // several
    std::string_view sentence;
};
[[nodiscard]] FormatWords format_words(Format format) noexcept;

// The format of a technical name ("PTX"); Unknown when no format has it.
[[nodiscard]] Format format_of(std::string_view kind) noexcept;
// A technical name with its words in front: "Texture set (PTX)".
[[nodiscard]] std::string labelled(Format format, std::string_view kind);
[[nodiscard]] std::string labelled(std::string_view kind);

// One line: "Character: 2 parts, 5 798 triangles, 98 motions".
[[nodiscard]] std::string about_line(const Session* session, std::string_view name);
// WHAT THIS IS / INSIDE / ON THE SCREEN / YOU CAN; empty without a session.
[[nodiscard]] std::string about_text(const Session* session, std::string_view name);

}  // namespace dmcresource::spider
