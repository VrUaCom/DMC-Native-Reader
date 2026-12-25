#include "dmcresource/spider/playback.h"

#include <algorithm>
#include <cmath>

#include "dmcresource/demo_session.h"
#include "dmcresource/motion/motion_player.h"

namespace dmcresource::spider::playback {
namespace {

// A window that stood still (a dialog, a sleeping computer) does not jump a
// motion ahead; a cutscene goes on, because its sound did.
constexpr float kLongestStep = 1.0F;

bool plays_once(const Clock& clock) noexcept { return clock.end > 0.0F && clock.loop_start >= clock.end; }

}  // namespace

Clock bind(const Session* session) {
    Clock out;
    if (session == nullptr || !motion::has_motion(session)) return out;
    out.end = motion::motion_end_frame(session);
    out.loop_start = motion::motion_loop_start_frame(session);
    out.frame = 0.0F;
    out.sound = demo::audio_format(session).has_value();
    return out;
}

bool bound(const Clock& clock) noexcept { return std::isfinite(clock.frame); }

bool start(Clock* clock) noexcept {
    if (clock == nullptr || !bound(*clock)) return false;
    if (plays_once(*clock) && clock->frame >= clock->end) clock->frame = 0.0F;
    clock->playing = true;
    return true;
}

void stop(Clock* clock) noexcept {
    if (clock != nullptr) clock->playing = false;
}

void seek(Clock* clock, float frame) noexcept {
    if (clock == nullptr || !bound(*clock) || !std::isfinite(frame)) return;
    clock->frame = std::max(0.0F, clock->end > 0.0F ? std::min(frame, clock->end) : frame);
}

Step advance(Clock* clock, float seconds, float speed, bool stretches_sound) noexcept {
    Step out;
    if (clock == nullptr || !clock->playing || !bound(*clock) || !(seconds > 0.0F)) return out;
    if (!clock->sound) seconds = std::min(seconds, kLongestStep);
    if (!(speed > 0.0F) || !std::isfinite(speed) || (clock->sound && !stretches_sound)) speed = 1.0F;
    const float next = clock->frame + seconds * kFramesPerSecond * speed;
    if (clock->end <= 0.0F || next < clock->end || (next == clock->end && !plays_once(*clock))) {
        clock->frame = next;
        return out;
    }
    if (plays_once(*clock)) {
        clock->frame = clock->end;
        clock->playing = false;
        out.ended = true;
        return out;
    }
    clock->frame = clock->loop_start + std::fmod(next - clock->end, clock->end - clock->loop_start);
    out.sound_again = clock->sound;
    return out;
}

}  // namespace dmcresource::spider::playback
