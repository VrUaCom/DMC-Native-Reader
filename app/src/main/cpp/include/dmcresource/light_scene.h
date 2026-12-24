#pragma once

// The lights of a stage (LIG2, game_lights.h) in space: a light file opened
// on its own is a scene of its lamps, and a stage shows the lamps of its
// configuration where they stand. The bar's three light buttons, the held
// lamp's card are decided here for every shell.

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dmcresource/game_lights.h"
#include "dmcresource/mesh.h"
#include "dmcresource/stage_markers.h"

namespace dmcresource {
struct Session;
}

namespace dmcresource::light_scene {

enum class View : std::uint8_t { hidden, lamps, reach };  // reach: with the sphere each lights

// What a session keeps of its lights view.
struct State final {
    std::shared_ptr<const game_lights::LightTable> file;  // a light file's own table
    std::optional<View> view;  // none: a light file its reach, a stage its lamps, a cutscene nothing
    int selected{-1};          // the record's index; -1: all
};

// The lights a session has: its own file's, or those its stage's configuration
// holds. Null: none.
[[nodiscard]] std::shared_ptr<const game_lights::LightTable> lights(const Session* session);
[[nodiscard]] View view(const Session* session) noexcept;

// How far a point light shines, 1 / sqrt(falloff) (the distance where its
// score is 0); 0 for the others and for one without falloff.
[[nodiscard]] float reach(const game_lights::LightRecord& light) noexcept;
[[nodiscard]] std::string type_name(const game_lights::LightRecord& light);
// What a light is, for its card and Info: type, place, reach,
// colour, what it lights.
[[nodiscard]] std::vector<std::pair<std::string, std::string>> fields(const game_lights::LightRecord& light);

// Where a lamp is drawn: its own place, but a directional light far outside
// the point lights is drawn at their edge on the same side.
[[nodiscard]] Vec3 drawn_at(const game_lights::LightTable& table, const game_lights::LightRecord& light) noexcept;
// A light file's scene: a ball for each lamp, in its colour.
[[nodiscard]] Mesh lamps(const game_lights::LightTable& table);
// The lamps' lines and names. `alone`: a light file, with a floor grid that
// shows the coordinates and each lamp's height above it.
[[nodiscard]] stage_markers::Overlay overlay(const game_lights::LightTable& table, View view, int selected, bool alone);

// The buttons' steps, with the line to show. Lamps with their reach, lamps
// alone, hidden:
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
};
[[nodiscard]] Card card(int marker);
// Chooses the held lamp; the line to show.
[[nodiscard]] std::string choose(int marker);

}  // namespace dmcresource::light_scene
