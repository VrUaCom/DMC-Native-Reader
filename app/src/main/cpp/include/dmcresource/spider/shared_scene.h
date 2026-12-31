#pragma once

// One scene on two devices: two Readers show the same file, the same action at
// the same frame, through the same camera, and either of them may change it
// (spider/phone_camera.h carries the lines). No sockets and no session here:
// what this device shows goes in, what it has to change comes out.
//
// Three things are shared, each with a count of its changes: what is shown,
// where its motion stands, the camera. The higher count wins, the host on a
// tie, so both sides end at the same. A phone in the hand moves its camera all
// the time; while the other side's user holds the camera, the phone's yields.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "dmcresource/mesh.h"

namespace dmcresource::spider::shared_scene {

// What plays: an action of the scripts, a motion of the archive, a motion
// driven by a script. A motion of another file cannot be shared.
enum class Playing : int { nothing = 0, action = 1, motion = 2, scripted = 3 };

struct Shown final {
    std::string file;   // the archive's name; "": something inside it, or nothing
    int look{};         // dmc_variant_names' row
    Playing playing{Playing::nothing};
    int a{-1}, b{-1};   // the action's row; the motion; the script and the motion
    friend bool operator==(const Shown&, const Shown&) = default;
};

struct Pose final {
    Vec3 eye{};
    float yaw{}, pitch{}, zoom{1.0F}, room_yaw{}, roll{};
};

struct Moment final {
    float frame{};
    bool playing{};
};

// What this device shows now.
struct Here final {
    Shown shown;
    std::optional<Pose> camera;                 // none: a picture, a cutscene's own cuts
    float input[9]{};                           // what the user moves the camera by; compared, never sent
    std::optional<Moment> moment;               // none: no motion
    float end{}, loop_start{};                  // the motion's
};

// What it has to change.
struct Change final {
    std::string open;                           // this file, if it can be found here
    std::optional<int> look;
    std::optional<Shown> play;                  // load it, then `moment`
    std::optional<Moment> moment;
    std::optional<Pose> camera;
};

class Sync final {
public:
    // The host's scene is the one both start with.
    explicit Sync(bool host) : host_(host) {}

    [[nodiscard]] Change step(double seconds, const Here& here);
    // After `camera` was put there: the input as it is now, so that the next
    // difference is the user's.
    void settled(const float (&input)[9]) noexcept;
    // The lines for the other side, and its lines. False: not understood
    // (nothing was taken).
    [[nodiscard]] std::string say() const;
    bool hear(std::string_view lines);
    // A device that only looks through the other's camera shows no scene of its
    // own: instead of step(), the camera the other side has put there since the
    // last call, and the camera as moved here (it yields while the other side's
    // user holds it).
    [[nodiscard]] std::optional<Pose> take_camera();
    void put_camera(const Pose& pose);
    [[nodiscard]] std::string say_camera() const;
    // The other side shows a file this one has not opened: its name.
    [[nodiscard]] const std::string& waits_for() const noexcept { return waits_for_; }

private:
    void say_camera(std::string* out) const;
    struct Count final {
        std::int64_t changes{};
        bool hosts{};       // who made the last one
    };
    [[nodiscard]] bool newer(const Count& theirs, const Count& ours) const noexcept {
        return theirs.changes > ours.changes || (theirs.changes == ours.changes && theirs.hosts && !ours.hosts);
    }
    void mine(Count* count) const noexcept { ++count->changes; count->hosts = host_; }

    bool host_{};
    bool begun_{};
    Count shown_count_, moment_count_, camera_count_;
    Shown shown_;
    Moment moment_;
    Pose camera_;
    bool held_{}, they_hold_{};
    // Heard, not yet applied.
    struct Heard final { Count count; Shown shown; };
    std::optional<Heard> heard_shown_;
    std::optional<std::pair<Count, Moment>> heard_moment_;
    std::optional<std::pair<Count, Pose>> heard_camera_;
    // As this device last showed it.
    Shown last_shown_;
    std::optional<Moment> last_moment_;
    float last_input_[9]{};
    bool have_input_{};
    double last_{}, touched_{-1.0e9};
    // On the way to what the other side shows.
    bool going_{}, asked_{};
    double asked_look_{-1.0e9}, until_{};
    std::string waits_for_;
};

}  // namespace dmcresource::spider::shared_scene
