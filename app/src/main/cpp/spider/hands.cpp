#include "dmcresource/spider/hands.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace dmcresource::spider::hands {

namespace {

constexpr int kWrist = 0, kThumbTip = 4, kIndexBase = 5, kIndexTip = 8, kMiddleBase = 9, kLittleBase = 17;
constexpr double kLost = 0.2;             // seconds a hand may be out of sight and still be the same
constexpr double kLongestStep = 0.1;
// Of the palm's length: the thumb's tip to the index finger's.
constexpr float kPinchCloses = 0.25F, kPinchOpens = 0.45F;
// How a finger's end goes on from its first bone: cosine.
constexpr float kStraight = 0.75F, kBent = 0.45F, kCurled = -0.1F;
constexpr float kFacing = 0.6F;           // the palm to the eye: cosine
constexpr double kPalmTime = 0.5, kFistTime = 0.33, kTapTime = 0.4;
constexpr float kTapTravel = 0.025F;      // metres
constexpr float kSameHand = 0.15F;        // metres between two pictures
constexpr float kLeastSpan = 0.03F;
// Smoothing: a still hand is held still, a quick one is followed at once.
constexpr float kStillHz = 1.5F, kHzPerSpeed = 12.0F, kSpeedHz = 2.0F;

Vec3 operator+(Vec3 a, Vec3 b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator-(Vec3 a, Vec3 b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator*(Vec3 a, float k) noexcept { return {a.x * k, a.y * k, a.z * k}; }
float dot(Vec3 a, Vec3 b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) noexcept { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float length(Vec3 a) noexcept { return std::sqrt(dot(a, a)); }
Vec3 unit(Vec3 a) noexcept { return a * (1.0F / std::max(length(a), 1.0e-6F)); }
bool finite(Vec3 a) noexcept { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

// How much of the way to a new value one step goes, for a cut-off in hertz.
float share(float hertz, float step) noexcept {
    const float tau = 1.0F / (2.0F * std::numbers::pi_v<float> * hertz);
    return step / (step + tau);
}

// Where the hand must be for its shape to lie on its points in the picture:
// the least squares of (shape + place).x = u (shape + place).z, and of y.
std::optional<std::array<Vec3, kJoints>> placed(const Seen& seen, const Camera& camera) {
    float mean_u = 0, mean_v = 0, mean_a = 0, mean_b = 0;
    std::array<float, kJoints> u{}, v{}, a{}, b{};
    for (std::size_t i = 0; i < kJoints; ++i) {
        u[i] = (2.0F * seen.picture[i][0] - 1.0F) * camera.half_width;
        v[i] = (2.0F * seen.picture[i][1] - 1.0F) * camera.half_height;
        if (!std::isfinite(u[i]) || !std::isfinite(v[i]) || !finite(seen.shape[i])) return std::nullopt;
        a[i] = u[i] * seen.shape[i].z - seen.shape[i].x;
        b[i] = v[i] * seen.shape[i].z - seen.shape[i].y;
        mean_u += u[i] / kJoints;
        mean_v += v[i] / kJoints;
        mean_a += a[i] / kJoints;
        mean_b += b[i] / kJoints;
    }
    float both = 0, square = 0;
    for (std::size_t i = 0; i < kJoints; ++i) {
        both += (u[i] - mean_u) * (a[i] - mean_a) + (v[i] - mean_v) * (b[i] - mean_b);
        square += (u[i] - mean_u) * (u[i] - mean_u) + (v[i] - mean_v) * (v[i] - mean_v);
    }
    if (square < 1.0e-8F) return std::nullopt;
    const float away = -both / square;
    if (!(away > 0.05F) || away > 3.0F) return std::nullopt;  // no arm reaches there
    const Vec3 place{mean_a + away * mean_u, mean_b + away * mean_v, away};
    std::array<Vec3, kJoints> out{};
    const auto& m = camera.place;
    for (std::size_t i = 0; i < kJoints; ++i) {
        const Vec3 p = seen.shape[i] + place;
        const float x = p.x, y = -p.y, z = -p.z;
        out[i] = {m[0] * x + m[4] * y + m[8] * z + m[12], m[1] * x + m[5] * y + m[9] * z + m[13], m[2] * x + m[6] * y + m[10] * z + m[14]};
        if (!finite(out[i])) return std::nullopt;
    }
    return out;
}

Vec3 gripped(const std::array<Vec3, kJoints>& j) noexcept { return (j[kThumbTip] + j[kIndexTip]) * 0.5F; }

float turned(float from, float to) noexcept { return std::remainder(to - from, 2.0F * std::numbers::pi_v<float>); }

}  // namespace

Frame Recogniser::step(double seconds, std::span<const Seen> seen, const Camera& camera) {
    Frame out;
    const float passed = last_ < 0.0 ? 0.0F : static_cast<float>(std::clamp(seconds - last_, 0.0, kLongestStep));
    last_ = seconds;
    const Vec3 eye{camera.place[12], camera.place[13], camera.place[14]};

    // ---- Which hand is which: the side it was called, unless it stands where
    // the other one was a moment ago.
    std::array<std::optional<std::array<Vec3, kJoints>>, 2> found;
    std::array<float, 2> score{};
    for (const Seen& one : seen) {
        const auto at = placed(one, camera);
        if (!at) continue;
        std::size_t side = one.right ? 1U : 0U;
        const auto near_track = [&](std::size_t i) { return tracks_[i].there && length(tracks_[i].joints[kWrist] - (*at)[kWrist]) < kSameHand; };
        if ((!near_track(side) && near_track(1U - side)) || (found[side] && !found[1U - side])) side = 1U - side;
        if (found[side] && score[side] >= one.score) continue;
        found[side] = at;
        score[side] = one.score;
    }

    int gripping = 0;
    std::array<Vec3, 2> grips{};
    for (std::size_t side = 0; side < 2U; ++side) {
        Track& t = tracks_[side];
        if (!found[side]) {
            if (t.there && seconds - t.last > kLost) t = {};
            // Out of sight for a moment: it keeps what it holds, and does nothing.
            if (t.there) {
                out.hands[side] = {true, t.pose, t.pinched ? 1.0F : 0.0F, t.joints};
                if (t.pinched) grips[static_cast<std::size_t>(gripping++)] = gripped(t.joints);
            }
            continue;
        }
        const auto& now = *found[side];
        if (!t.there) {
            t = {};
            t.there = true;
            t.joints = now;
            t.held_since = seconds;
        } else if (passed > 0.0F) {
            const float slow = share(kSpeedHz, passed);
            for (std::size_t i = 0; i < kJoints; ++i) {
                const Vec3 speed = (now[i] - t.joints[i]) * (1.0F / passed);
                t.speed[i] = t.speed[i] + (speed - t.speed[i]) * slow;
                t.joints[i] = t.joints[i] + (now[i] - t.joints[i]) * share(kStillHz + kHzPerSpeed * length(t.speed[i]), passed);
            }
        }
        t.last = seconds;
        // The shape is read as it was seen, not smoothed: a pinch must not come late.
        const float palm = std::max(length(now[kMiddleBase] - now[kWrist]), 0.02F);
        std::array<float, 4> bend{};
        int straight = 0, curled = 0;
        for (std::size_t f = 0; f < 4U; ++f) {
            const std::size_t base = 5U + f * 4U;
            bend[f] = dot(unit(now[base + 1U] - now[base]), unit(now[base + 3U] - now[base + 1U]));
            t.straight[f] = bend[f] > (t.straight[f] ? kBent : kStraight);
            straight += t.straight[f] ? 1 : 0;
            curled += bend[f] < kCurled ? 1 : 0;
        }
        const float gap = length(now[kThumbTip] - now[kIndexTip]) / palm;
        const bool fist = curled == 4;
        const bool was = t.pinched;
        // In a fist the thumb lies on the index finger, too.
        t.pinched = !fist && bend[0] > kCurled && gap < (was ? kPinchOpens : kPinchCloses);
        Vec3 normal = cross(now[kIndexBase] - now[kWrist], now[kLittleBase] - now[kWrist]);
        if (side == 0U) normal = normal * -1.0F;
        const bool faces = dot(unit(normal), unit(eye - now[kMiddleBase])) > kFacing;
        const Pose pose = t.pinched ? Pose::pinch
                          : fist    ? Pose::fist
                          : t.straight[0] && straight == 1 ? Pose::point
                          : straight == 4 ? (faces ? Pose::palm : Pose::open) : Pose::none;
        t.pose = pose;
        if (pose != t.held) {
            t.held = pose;
            t.held_since = seconds;
            t.said = false;
        }
        const double held = seconds - t.held_since;
        if (!t.said && pose == Pose::palm && held >= kPalmTime) t.said = out.menu = true;
        if (!t.said && pose == Pose::fist && held >= kFistTime) t.said = out.pause = true;

        const Vec3 grip = gripped(t.joints);
        const Ray through{eye, unit((t.pinched || was ? gripped(now) : now[kIndexTip]) - eye)};
        if (t.pinched && !was) {
            t.pinched_at = seconds;
            t.pinch_from = grip;
            t.travelled = false;
        }
        if (t.pinched && length(grip - t.pinch_from) > kTapTravel) t.travelled = true;
        if (was && !t.pinched && !t.travelled && !fist && seconds - t.pinched_at <= kTapTime) {
            out.selects = true;
            out.aim = through;
        }
        if (t.pinched) grips[static_cast<std::size_t>(gripping++)] = grip;
        // The right hand's finger goes before the left one's.
        if (!out.selects && (pose == Pose::point || t.pinched)) out.aim = through;
        out.hands[side] = {true, pose, std::clamp((kPinchOpens - gap) / (kPinchOpens - kPinchCloses), 0.0F, 1.0F), t.joints};
    }

    // ---- What the pinches do with the model
    const Vec3 middle = gripping == 2 ? (grips[0] + grips[1]) * 0.5F : grips[0];
    const Vec3 between = grips[1] - grips[0];
    const float span = length(between), heading = std::atan2(-between.z, between.x);
    out.holds = gripping;
    out.centre = middle;
    // Another hand came or went: it starts from here, nothing jumps.
    if (gripping > 0 && gripping == held_) {
        out.move = middle - grip_;
        if (gripping == 2 && span > kLeastSpan && span_ > kLeastSpan) {
            out.scale = span / span_;
            // Hands one above the other say nothing about a turn.
            if (std::hypot(between.x, between.z) > kLeastSpan) out.turn = turned(heading_, heading);
        }
    }
    held_ = gripping;
    grip_ = middle;
    span_ = span;
    heading_ = heading;
    return out;
}

Recogniser& shared() {
    static Recogniser one;
    return one;
}

}  // namespace dmcresource::spider::hands
