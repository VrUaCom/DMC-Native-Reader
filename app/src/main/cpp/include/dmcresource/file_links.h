#pragma once

// Which files of an archive belong to each other: a model and its textures,
// shadow, cloth settings, hit shapes, motions and actions, as the assembly
// (pac_assembly.h) paired them, not guessed anew. A file opened from its
// archive keeps the group and leads to the others.

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "dmcresource/child_resource.h"

namespace dmcresource {
struct Session;

struct FileLink final {
    int owner{};              // index in the archive's children
    int part{};
    const char* part_is{};    // the part to its owner: "its textures"
    const char* owner_is{};   // the owner to the part: "wears these textures"
};
struct FileGroup final {
    std::vector<ChildResource> files;  // the linked ones alone
    std::vector<FileLink> links;       // indices in `files`
};
}  // namespace dmcresource

namespace dmcresource::file_links {

// Pairs the assembly does not make: textures of a stage's geometry where the
// archive has one set, a sound bank and its settings.
void complete(Session* archive);
void add(std::vector<FileLink>& links, int owner, int part, const char* part_is, const char* owner_is);
// The child `index` of `parent`, opened as `child`, joins its group.
void join(const Session& parent, int index, Session* child);

struct Related final {
    int file{};         // in the group
    std::string title;  // "#0 · Texture set (PTX) · 162 KiB"
    std::string words;  // "its textures"
};
[[nodiscard]] std::vector<Related> related(const Session* session);
// "#1 3D model (MOD)" with what belongs to it, a line each; empty: no links.
[[nodiscard]] std::string archive_text(const Session* archive);

// The list as a card: held here, opened through the card's buttons.
inline constexpr int kMarker = 1 << 22;
void hold(const Session& session);
struct Card final {
    std::string title;
    std::vector<std::pair<int, std::string>> files;
};
[[nodiscard]] Card card();
[[nodiscard]] std::unique_ptr<Session> open(int file, std::string* title);

}  // namespace dmcresource::file_links
