#pragma once

// The clock of a playing motion or cutscene, the same in every shell: 60 game
// frames a second, how it loops, where it ends, when the sound starts again.
// A shell keeps the clock, says how much time has passed and draws its frame.

#include <limits>

#include "dmcresource/resource_session.h"

namespace dmcresource::spider::playback {

inline constexpr float kFramesPerSecond = 60.0F;

struct Clock final {
    float end{};         // 0: no known end, it runs on
    float loop_start{};  // at `end` or past it: the motion plays once
    float frame{std::numeric_limits<float>::quiet_NaN()};  // not a number: no motion
    bool playing{};
    bool sound{};        // it has a sound of its own (a cutscene), which cannot wait for the picture
};

// The clock of the motion the session has now, at its first frame, standing.
[[nodiscard]] Clock bind(const Session* session);
[[nodiscard]] bool bound(const Clock& clock) noexcept;

// Plays on from where it stands; one that has played to its end plays again
// from the start. False: no motion.
bool start(Clock* clock) noexcept;
void stop(Clock* clock) noexcept;
// To a frame within the motion (scrubbing, stepping).
void seek(Clock* clock, float frame) noexcept;

struct Step final {
    bool sound_again{};  // it looped: the sound starts again from its frame
    bool ended{};        // it played once and stands on its last frame, stopped
};
// `speed`: the settings' playback speed. `stretches_sound`: the shell can play
// a sound faster or slower; else a cutscene keeps the game's speed.
Step advance(Clock* clock, float seconds, float speed, bool stretches_sound) noexcept;

}  // namespace dmcresource::spider::playback
