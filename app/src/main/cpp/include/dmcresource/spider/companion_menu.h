#pragma once

#include <vector>

#include "dmcresource/resource_session.h"
#include "dmcresource/spider/stage_actions.h"

// The ⋮ menu, decided by the core: which shortcuts and rows the opened
// session offers and what they are called. The shell passes the few facts
// only it holds (navigation, retained source documents, the stored room
// preference), shows the items, and sends the picked id back: to the core
// (run_companion_action) or to the platform step the id names.
namespace dmcresource::spider::actions {

// Ids are stable: the shell switches on them.
enum class Companion : int {
    // shortcuts
    Settings = 100,
    Gestures = 101,
    RoomToggle = 102,
    NextRoomSpot = 103,
    // rows
    OpenFile = 1,
    TextureFormat = 2,
    SaveFile = 3,
    AddPac = 4,
    BrowseAssembledPac = 5,
    BrowseStagePac = 6,
    StageEffects = 7,
    AddModParts = 8,
    CompositeParts = 9,
    PlaceModPart = 10,
    ResetModPlacement = 11,
    AttachPtx = 12,
    StageMotion = 13,
    StageTexture = 14,
    StagePhysics = 15,
    StageCloth = 16,
    StageOther = 17,
    StageConfigLoad = 18,
    StageConfigToggle = 19,
    StageConfigRemove = 20,
    Diagnostics = 21,
    CutsceneCamera = 22,
    CutsceneSound = 23,
    CutsceneMovie = 24,
    CutsceneSubtitles = 25,
    // shortcuts: capture what the view shows
    Photo = 26,
    Video = 27,
    CameraSettings = 28,
    // rows: a cutscene archive's own files
    BrowseCutscenePac = 29,
    // rows: play any effect of the loaded banks (stage_actions.h effect_menu)
    Effects = 30,
    // Stage Ops: the archives a full stage is built from (the effect bank and
    // the configuration rows are StageEffects and StageConfigLoad)
    StageOpsRoom = 31,
    StageOpsSound = 32,
    // Stage Ops of an opened stage: the game's camera at its next spawn point
    StageGameCamera = 33,
    // rows: what can be said of the file before the game takes it (preflight.h)
    Preflight = 34,
    // The other files of its archive a file belongs with (file_links.h).
    BelongsWith = 35,
    // rows: a phone moves the view (phone_camera.h)
    PhoneCamera = 36,
    // rows: what is open, in Blender (blender.h)
    Blender = 37,
    // rows: the open file and another copy of it (preflight.h compare)
    Compare = 40,
    // rows: the bytes of the open file and what each of them is (file_map.h)
    Bytes = 41,
    // rows: a phone in a headset with lenses (headset.h)
    Headset = 39,
    // rows: every action of the archive's scripts (stage_actions.h action_menu)
    Actions = 38,
};

// What only the shell knows.
struct ShellFacts final {
    bool root_scene{};             // nothing navigated into
    bool assembled_pac_source{};   // the assembled PAC's document is retained
    bool stage_source{};           // the stage archive's document is retained
    bool room_loaded{};
    bool room_shown{};
    bool recording{};              // a video of the view is being recorded
    bool stage_sounds{};           // the shell can pick a stage's sound bank (snd_rNNN.pac)
    bool headset{};                // the shell is on a phone that can be worn (headset.h)
    bool files_button{};           // the shell has a button for the archive's files (☰): no menu row
};

// Where an item goes:
// - shortcuts: quick switches and a cutscene's media, a square with a glyph;
// - rows: first the ones every file has (Open, Diagnostics), then the ones
//   that fit what is on the screen;
// - more: what can be done but does not fit it (a model's tools in a
//   cutscene, the stage tools while the room is hidden), under a folded
//   "Other actions" row: nothing that can be done leaves the menu.
// - stage ops: the four archives a full stage is built from (room, effect
//   bank, configuration, sounds), each a row with its emoji, the file it
//   is or should be, and whether it is loaded; framed under the squares.
struct CompanionMenu final {
    std::vector<MenuItem> shortcuts;
    std::vector<MenuItem> rows;
    std::vector<MenuItem> more;
    std::vector<MenuItem> stage_ops;
    // A shortcut drawn dimmed (the room while hidden): ids listed here.
    std::vector<int> dimmed;
    // The stage ops rows whose archive is loaded.
    std::vector<int> stage_ops_ready;
    // Rows whose archive is of another stage than the room (orange).
    std::vector<int> stage_ops_warn;
};

[[nodiscard]] CompanionMenu companion_menu(const Session* session, const ShellFacts& facts);

// The base room of Settings (the room every model stands in) as Stage Ops:
// the same four archives, of the room loaded there rather than of the
// opened file. Only stage_ops and stage_ops_ready are filled.
[[nodiscard]] CompanionMenu base_room_menu(const ShellFacts& facts);

// The items the core carries out itself (the stage configuration ones);
// every other id answers with ShellStep::None and an empty message, and the
// shell runs its platform step for it.
[[nodiscard]] ActionOutcome run_companion_action(int id) noexcept;
// The same with the opened session, for the items that act on it (the
// cutscene camera).
[[nodiscard]] ActionOutcome run_companion_action(Session* session, int id) noexcept;
// The same, for the items that open a session (a cutscene's files): it is
// handed back through `opened` with ShellStep::OpenSession.
[[nodiscard]] ActionOutcome run_companion_action(Session* session, int id, std::unique_ptr<Session>* opened) noexcept;

// The picked file of a cutscene: a sound (Ogg Vorbis) plays along the
// timeline (demo_session.h attach_audio), a movie (.wmv) becomes its movie
// part (attach_movie), a message table (`*_msg_<lang>.txt`) its subtitles
// (attach_subtitles); the line says from which frame or how many.
[[nodiscard]] ActionOutcome load_cutscene_sound(Session* session, std::string_view name, const std::uint8_t* bytes,
                                                std::size_t size) noexcept;

}  // namespace dmcresource::spider::actions
