#pragma once

// Bare hands before a camera as the controllers: a VR view on a phone, a
// headset, a program that loads the core (DMC Rengine). Whatever finds the
// hands only hands over 21 points of each; where the hand is, what it does and
// what that means is decided here, the same for every shell.
//
//   pinch, let go    selects what the hand is at
//   pinch and move   takes the model along
//   two pinches      apart and together: size; one round the other: turns it
//   index finger     points: a bone, a hit shape, a button
//   open palm        turned to your own face for half a second: the menu
//   fist             for a third of a second: the motion stops, or goes on
//
// One camera sees well in which direction a hand is and badly how far away, so
// what is aimed at lies on the line from the eye through the finger: that needs
// no distance.

#include <array>
#include <cstdint>
#include <optional>
#include <span>

#include "dmcresource/mesh.h"

namespace dmcresource::spider::hands {

inline constexpr std::size_t kJoints = 21U;  // wrist; thumb 1-4, index 5-8, middle 9-12, ring 13-16, little 17-20

// A hand as it was found in the camera's picture.
struct Seen final {
    bool right{};
    float score{1.0F};
    // In the picture: 0..1 to the right and down.
    std::array<std::array<float, 2>, kJoints> picture{};
    // Its shape, metres, about any point of its own: right, down, away.
    std::array<Vec3, kJoints> shape{};
};

struct Camera final {
    float half_width{0.6F}, half_height{0.45F};  // tangents of half its angles
    // Where it is: 16 numbers by columns, right, up, back, eye; metres.
    std::array<float, 16> place{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

enum class Pose : int { none = 0, open = 1, palm = 2, point = 3, pinch = 4, fist = 5 };

struct Hand final {
    bool there{};
    Pose pose{};
    float pinch{};                        // 0 apart .. 1 closed
    std::array<Vec3, kJoints> joints{};   // metres, in the space of Camera::place
};

struct Ray final { Vec3 from{}, along{}; };

struct Frame final {
    std::array<Hand, 2> hands{};          // left, right
    // This step's work; nothing happened: all as below.
    std::optional<Ray> aim;               // a finger points, or a pinch holds
    bool selects{};                       // a short pinch was let go: at `aim`
    int holds{};                          // hands that hold the model: 0, 1, 2
    Vec3 move{};                          // metres since the last step
    float scale{1.0F}, turn{};            // two hands: times, and radians about the upright axis, counter-clockwise from above
    Vec3 centre{};                        // about which
    bool menu{}, pause{};
};

class Recogniser final {
public:
    // With every picture looked at, also when no hand was found in it.
    Frame step(double seconds, std::span<const Seen> seen, const Camera& camera);
    void reset() { *this = {}; }

private:
    struct Track final {
        bool there{};
        double last{};
        std::array<Vec3, kJoints> joints{}, speed{};
        std::array<bool, 4> straight{};       // index .. little
        bool pinched{}, travelled{};
        double pinched_at{};
        Vec3 pinch_from{};
        Pose pose{}, held{};
        double held_since{};
        bool said{};                          // the held pose did its work
    };
    std::array<Track, 2> tracks_{};
    double last_{-1.0};
    int held_{};
    Vec3 grip_{};
    float span_{}, heading_{};
};

[[nodiscard]] Recogniser& shared();

}  // namespace dmcresource::spider::hands
