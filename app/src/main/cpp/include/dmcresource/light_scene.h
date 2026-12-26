#pragma once

// The lights of a stage (LIG2, game_lights.h) in space: a light file opened
// on its own is a scene of its lamps, and a stage shows the lamps of its
// configuration where they stand. The bar's three light buttons, the held
// lamp's card are decided here for every shell.

#include <cstddef>
#include <memory>
#include <span>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dmcresource/game_lights.h"
#include "dmcresource/image_preview.h"
#include "dmcresource/mesh.h"
#include "dmcresource/place_scene.h"
#include "dmcresource/render_scene.h"
#include "dmcresource/stage_markers.h"

namespace dmcresource {
struct Session;
}

namespace dmcresource::light_scene {

// reach: with the sphere each lights; stage, models: only those that light the
// stage's objects or the characters, with their spheres.
enum class View : std::uint8_t { hidden, lamps, reach, stage, models };

// What a session keeps of its lights view.
struct State final {
    std::shared_ptr<const game_lights::LightTable> file;  // a light file's own table
    // The table's own bytes and name when it is a member of an opened archive.
    std::string member;
    std::shared_ptr<const std::vector<std::uint8_t>> bytes;
    std::optional<View> view;  // none: a light file its reach, a stage its lamps, a cutscene or a model in its room nothing
    int selected{-1};          // the record's index; -1: all
    // The light file's drawn scene (its session's own mesh), lit again when a
    // lamp is chosen from its card.
    Mesh* scene{};
    // The places the archive also holds: the floor reaches under them.
    std::optional<place_scene::Extent> around;
};

// The one light table of an archive (nested PACs to depth 3) with its member's
// name; none when it holds none, or more than one.
struct Member final {
    std::string name;
    std::shared_ptr<const std::vector<std::uint8_t>> bytes;
    std::shared_ptr<const game_lights::LightTable> table;
};
[[nodiscard]] std::optional<Member> find_member(std::string_view name, std::span<const std::uint8_t> archive);

// The lights a session has: its own file's or archive's, those its stage's
// configuration holds, or those of the base room a model stands in. Null: none.
[[nodiscard]] std::shared_ptr<const game_lights::LightTable> lights(const Session* session);
[[nodiscard]] View view(const Session* session) noexcept;
// Whether the view shows this light (stage, models: those for them).
[[nodiscard]] bool shows(View view, const game_lights::LightRecord& light) noexcept;

// How far a point light shines: where it has faded to nothing
// (game_lights::lit_reach) or, when it does not fade, where the game no
// longer chooses it; 0 for the others.
[[nodiscard]] float reach(const game_lights::LightRecord& light) noexcept;
[[nodiscard]] std::string type_name(const game_lights::LightRecord& light);
// What a light is, for its card and Info: type, place, reach,
// colour, what it lights.
[[nodiscard]] std::vector<std::pair<std::string, std::string>> fields(const game_lights::LightRecord& light);

// Where a lamp is drawn: its own place, but a directional light far outside
// the point lights, or a point light far outside the others, is drawn at
// their edge on the same side (its label and card give the real place).
[[nodiscard]] Vec3 drawn_at(const game_lights::LightTable& table, const game_lights::LightRecord& light) noexcept;
// A light file's scene: a ball for each lamp, in its colour, and what the
// lights do by the game's rule: a floor of plain stage colour and a white ball
// lit as a character is (neither is in the file). A table without lamps shows
// what its ambient light alone gives. `selected`: that light alone.
[[nodiscard]] Mesh lamps(const game_lights::LightTable& table, int selected, View view = View::reach,
                         const place_scene::Extent* around = nullptr);
[[nodiscard]] RenderScene scene(const game_lights::LightTable& table, const place_scene::Extent* around = nullptr);
[[nodiscard]] ImagePreview white();  // the scene's one texture
// The lamps' lines and names. `alone`: a light file, with a floor grid that
// shows the coordinates and each lamp's height above it.
[[nodiscard]] stage_markers::Overlay overlay(const game_lights::LightTable& table, View view, int selected, bool alone,
                                             const place_scene::Extent* around = nullptr);

// The buttons' steps, with the line to show. Lamps with their reach, the
// stage's, the characters' (each only where it differs), lamps alone, hidden:
[[nodiscard]] std::string next_view(Session* session);
// The next light (way 1) or the one before (-1); past the last: all of them.
// The view turns about the chosen one.
[[nodiscard]] std::string step(Session* session, int way);

// A held lamp's marker number, apart from the configuration's markers.
inline constexpr int kFirstMarker = 1 << 20;
// The lights a finger held last (their card is asked for without a session).
void hold(const Session& session);
struct Card final {
    std::string title;
    std::vector<std::pair<std::string, std::string>> rows;
    bool file{};  // its light file can be opened (open_file)
};
[[nodiscard]] Card card(int marker);
// The held lamp's light file as a scene of its own; null: it is that file.
[[nodiscard]] std::unique_ptr<Session> open_file(int marker);
// Chooses the held lamp; the line to show.
[[nodiscard]] std::string choose(int marker);

}  // namespace dmcresource::light_scene
