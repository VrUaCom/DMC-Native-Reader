#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dmcresource/resource_session.h"

// Spider session actions for the stage configuration over a stage, the view's
// long press, sounds and PNG export. The core decides every step and writes
// every line the user reads; a platform shell forwards the event, carries out
// the one platform step it is told to (open the file picker, play PCM, show
// a card) and shows the typed result. It never reads meaning out of a string.
namespace dmcresource::spider::actions {

// The one thing left for the shell after an action.
enum class ShellStep : std::uint8_t {
    None = 0,             // show `message` if any; nothing else
    PickStageConfig = 1,  // open the platform file picker for a stage config
    ShowMarkerCard = 2,   // show the card of `marker` (marker_card)
    StartScrub = 3,       // start scrubbing the motion under the finger
    OpenSession = 4,      // navigate to the session handed back
    LeaveFly = 5,         // leave the shell's fly mode (the core drives the camera again)
    PickCutsceneSound = 6,  // open the platform file picker for a cutscene's .ogg
    ResetView = 7,          // put the view back at its start (stage_start_view)
};

struct ActionOutcome final {
    bool ok{};
    ShellStep step{ShellStep::None};
    std::string message;  // written by the core; empty when there is nothing to say
    int marker{-1};
    std::string title;    // OpenSession: the title of the opened session
};

// A menu or a card's buttons: stable ids the shell sends back, labels it shows.
struct MenuItem final {
    int id{};
    std::string label;
    std::string icon;  // a glyph for square shortcuts; empty for rows
};
struct Menu final {
    std::string title;
    std::string message;
    std::vector<MenuItem> items;
};

// ---- stage configuration -------------------------------------------------

// Reads a stNNNcfg.pac or one member and makes it the configuration drawn
// over the stage. Crusader plan: read members -> place markers -> publish.
[[nodiscard]] ActionOutcome load_stage_config(std::string_view name, const std::uint8_t* bytes,
                                              std::size_t size) noexcept;
// The stage-config tool tapped: with no configuration, pick one; with one,
// show or hide its markers.
[[nodiscard]] ActionOutcome stage_config_tool() noexcept;
// The tool's long press: what the configuration holds and what can be done.
[[nodiscard]] Menu stage_config_menu();
[[nodiscard]] ActionOutcome run_stage_config_menu(int id) noexcept;

// ---- where a stage starts ------------------------------------------------

// A stage session's start view. With the current configuration this
// stage's (st006cfg.pac over st006.pac): the game's camera (CAM) for its
// first spawn point, its field of view as the zoom; a spawn point no CAM
// zone holds is seen from behind (stage_room::start_view). Without one, the
// middle of the stage's floor. Reframes the session on it and hands back
// the view's yaw, pitch and zoom; nothing for any other session, a
// cutscene's scene included (the shell keeps its own start).
[[nodiscard]] std::optional<std::array<float, 3>> stage_start_view(Session* session) noexcept;

// The base room's spawn point the model stands on (stage_markers::
// spawn_points of the base set), or -1 for the room's own floor spot. While
// one is chosen, stage_start_view of a model drawn in the base room is the
// game's camera (the base configuration's CAM) for where the model stands;
// the room unturned, as the view's reset leaves it. False when there is no
// such point or no room.
bool choose_base_spawn(int index) noexcept;
[[nodiscard]] int base_spawn() noexcept;

// The game's camera of the opened stage, one spawn point after another: the
// current configuration's spawn points (POS) that a CAM camera covers, in
// record order. Each call steps to the next and resets the view to that
// camera (stage_start_view).
[[nodiscard]] int game_camera_count() noexcept;
[[nodiscard]] ActionOutcome next_game_camera() noexcept;

// "Next spot" of the base room: the next spawn point of its configuration
// (choose_base_spawn, so the view's reset is the game's camera there) when
// it has any, otherwise the room's next floor spot.
struct NextSpot final {
    bool spawn{};        // a configuration's spawn point, not a floor spot
    int index{-1};       // 0-based
    int count{};
    std::string title;   // "Spawn point 3" / "Floor spot 2"
};
[[nodiscard]] NextSpot next_base_spot() noexcept;
// How many places "Next spot" steps through (spawn points, else floor spots).
[[nodiscard]] int base_spot_count() noexcept;

// A new base room was loaded. Its own stage's effect bank and configuration
// stay with it; another stage's go, and the missing ones of its own stage
// are looked for in the game folder (empty names: nothing to look for).
struct RoomChange final {
    bool keep_effects{};
    bool keep_config{};
    std::string find_effects;
    std::string find_config;
};
[[nodiscard]] RoomChange after_new_room(std::string_view room, std::string_view effects,
                                        std::string_view config);
// What a base room preset square shows under its number: the stage of the
// room it holds ("st001"), empty when it holds none.
[[nodiscard]] std::string preset_label(std::string_view room);

// ---- the view's long press -----------------------------------------------

// A held stage-config marker comes first (it is selected and its card is
// shown), then the joint under the finger, then motion scrubbing. `joints`
// and `scrub` are the user's gesture settings.
[[nodiscard]] ActionOutcome hold_view(const Session* session, int width, int height, float yaw, float pitch,
                                      float zoom, std::uint32_t render_flags, const ViewControls& controls,
                                      float x, float y, bool joints, bool scrub) noexcept;

// The card of a marker of the current configuration: title, rows and buttons.
struct MarkerCard final {
    std::string title;
    std::vector<std::pair<std::string, std::string>> rows;
    std::vector<MenuItem> actions;
};
[[nodiscard]] MarkerCard marker_card(int marker);
// A card button. "Open file" hands the marker's file back through `opened`
// with ShellStep::OpenSession; "Close" (and the card going away) clears the
// selection.
[[nodiscard]] ActionOutcome run_marker_card_action(int marker, int id, std::unique_ptr<Session>* opened) noexcept;

// ---- effects ---------------------------------------------------------------

// Every effect the view can play (effect_choices), one row each with what
// the game's code that starts it is (effect_spawn_sites.h); "Stop" first while
// one plays. Ids: the choice's index; -1 stops.
[[nodiscard]] Menu effect_menu(const Session* session);
// Every action of the archive's scripts: its number, length, the motion it
// plays and the effects it starts; one whose motion is in a file that is not
// loaded says which. play_action starts the row and answers like
// load_scripted_motion.
[[nodiscard]] Menu action_menu(const Session* session);
[[nodiscard]] std::string play_action(Session* session, int id) noexcept;
// Plays the picked one at the model's feet, again and again (or stops).
[[nodiscard]] ActionOutcome play_effect(Session* session, int id) noexcept;

// ---- sounds ----------------------------------------------------------------

// The sounds of a session to choose from (empty items when it has none).
[[nodiscard]] Menu sound_menu(const Session* session);
// One sound as 16-bit mono PCM for the platform player, and the line to show.
struct SoundPcm final {
    std::uint32_t sample_rate{};
    std::vector<std::int16_t> samples;
    std::string message;
};
[[nodiscard]] SoundPcm sound_pcm(const Session* session, int index) noexcept;

// ---- PNG export --------------------------------------------------------------

// The picture a session exports and its size: an opened UV map at its
// texture's resolution and proportions, anything else its active preview.
[[nodiscard]] std::pair<int, int> export_image_size(const Session* session) noexcept;
[[nodiscard]] RgbaImage render_export_image(const Session* session) noexcept;

}  // namespace dmcresource::spider::actions
