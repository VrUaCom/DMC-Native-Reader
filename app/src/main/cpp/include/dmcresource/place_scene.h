#pragma once

// The places of a stage (stage_markers.h) as a scene of their own: a stNNNcfg.pac
// or one of its files (POS, EVE, CAM, ITM, STE) opens in space, over a floor
// with the stage's coordinates and beside the lights the archive holds. The
// Places button, the held place's card and the words are decided here.

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "dmcresource/mesh.h"
#include "dmcresource/scene_grid.h"
#include "dmcresource/stage_markers.h"

namespace dmcresource {
struct Session;
}

namespace dmcresource::place_scene {

inline constexpr int kAll = -1, kHidden = -2;  // else a stage_config::Kind

// What a session keeps of its places; without a config it has none of its own.
struct State final {
    std::shared_ptr<const stage_markers::StageConfig> config;
    int view{kAll};
    int selected{-1};  // index in config->markers
    bool about{};      // the view turns about the selected one
};

// The box around the places a stage is walked in; a place far outside the
// others does not stretch it. None: nothing is placed.
struct Extent final {
    Vec3 low, high;
    float floor{};  // the lowest spawn point or item
};
[[nodiscard]] std::optional<Extent> extent(const stage_markers::StageConfig& config);
[[nodiscard]] Mesh floor_mesh(const Extent& extent);

[[nodiscard]] bool shows(const State& state, const stage_markers::Marker& marker) noexcept;
// "8 spawn points", "1 event zone".
[[nodiscard]] std::string counted(stage_config::Kind kind, std::size_t count);
// How a kind is drawn: "green posts; the arrow is the way they face".
[[nodiscard]] std::string_view drawn_as(stage_config::Kind kind) noexcept;
[[nodiscard]] std::size_t count(const stage_markers::StageConfig& config, stage_config::Kind kind) noexcept;

// The button: all of them, each kind there is in turn, hidden; the line to show.
[[nodiscard]] std::string next_view(Session* session);
// The places drawn now; `grid`: with the floor's own lines (no light draws them).
[[nodiscard]] stage_markers::Overlay overlay(const State& state, bool grid);
// Where a place is, for turning about it.
[[nodiscard]] Vec3 centre(const stage_markers::Marker& marker) noexcept;

// A held place's marker number, apart from the lights' and an overlaid
// configuration's.
inline constexpr int kFirstMarker = 1 << 21;
void hold(const Session& session, int index);
[[nodiscard]] std::shared_ptr<const stage_markers::StageConfig> held() noexcept;
void release() noexcept;                          // its card is closed
[[nodiscard]] std::string turn_about();           // the held place; the line to show

}  // namespace dmcresource::place_scene
