// Hands before the camera (spider/hands.h): a hand of bones, seen by a made-up
// camera, with a tremble as the finder of hands has it.
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

#include "dmcresource/spider/hands.h"

namespace hands = dmcresource::spider::hands;
using dmcresource::Vec3;
using hands::Pose;

namespace {

struct Made final {
    bool right{true};
    Vec3 wrist{0.0F, 0.0F, 0.4F};          // before the camera: right, down, away
    std::array<float, 4> curl{};           // of a finger's joints, radians
    float gap{0.07F};                      // thumb to index finger, metres
    bool back{};                           // its back to the eye
};

int g_seed = 1;
float tremble(float by) {
    g_seed = (g_seed * 1103515 + 12345) & 0x7FFFFFFF;
    return by * (static_cast<float>(g_seed % 2001) / 1000.0F - 1.0F);
}

hands::Seen see(const Made& made, const hands::Camera& camera, float noise = 0.0F) {
    hands::Seen out;
    out.right = made.right;
    // Fingers up, the palm to the eye: a right hand has its thumb on the right.
    const float side = (made.right ? 1.0F : -1.0F) * (made.back ? -1.0F : 1.0F), toward = made.back ? 1.0F : -1.0F;
    std::array<Vec3, 21> j{};
    for (int f = 0; f < 4; ++f) {
        Vec3 at{side * (0.027F - 0.018F * static_cast<float>(f)), -0.09F, 0.0F};
        float angle = 0.0F;
        const std::size_t base = 5U + static_cast<std::size_t>(f) * 4U;
        j[base] = at;
        const float bones[]{0.045F, 0.027F, 0.022F};
        for (int b = 0; b < 3; ++b) {
            if (b > 0) angle += made.curl[static_cast<std::size_t>(f)];
            at.y -= bones[b] * std::cos(angle);
            at.z += toward * bones[b] * std::sin(angle);
            j[base + static_cast<std::size_t>(b) + 1U] = at;
        }
    }
    j[4] = {j[8].x + side * made.gap, j[8].y, j[8].z};
    for (int i = 1; i < 4; ++i) j[static_cast<std::size_t>(i)] = {j[4].x * static_cast<float>(i) / 4.0F, j[4].y * static_cast<float>(i) / 4.0F, j[4].z * static_cast<float>(i) / 4.0F};
    for (std::size_t i = 0; i < 21U; ++i) {
        const Vec3 p{j[i].x + made.wrist.x, j[i].y + made.wrist.y, j[i].z + made.wrist.z};
        out.picture[i] = {(p.x / p.z / camera.half_width + 1.0F) / 2.0F + tremble(noise * 0.3F), (p.y / p.z / camera.half_height + 1.0F) / 2.0F + tremble(noise * 0.3F)};
        out.shape[i] = {j[i].x + 0.3F + tremble(noise), j[i].y - 0.2F + tremble(noise), j[i].z + 0.1F + tremble(noise)};
    }
    return out;
}

bool about(float a, float b, float by) { return std::abs(a - b) <= by; }

struct Watch final {
    hands::Recogniser recogniser;
    hands::Camera camera;
    double time{10.0};
    float noise{};
    int selects{}, menus{}, pauses{};
    Vec3 moved{};
    float scale{1.0F}, turn{};
    hands::Frame last;

    const hands::Frame& look(std::vector<Made> all) {
        std::vector<hands::Seen> seen;
        for (const Made& one : all) seen.push_back(see(one, camera, noise));
        last = recogniser.step(time += 1.0 / 30.0, seen, camera);
        selects += last.selects;
        menus += last.menu;
        pauses += last.pause;
        moved = {moved.x + last.move.x, moved.y + last.move.y, moved.z + last.move.z};
        scale *= last.scale;
        turn += last.turn;
        return last;
    }
    void hold(const std::vector<Made>& all, int pictures) { for (int i = 0; i < pictures; ++i) look(all); }
    void forget() { const float kept = noise; *this = {}; noise = kept; }
};

const std::array<float, 4> kFist{1.7F, 1.7F, 1.7F, 1.7F}, kPoint{0.0F, 1.7F, 1.7F, 1.7F}, kPinch{0.6F, 0.2F, 0.2F, 0.2F};

void run(float noise) {
    Watch w;
    w.noise = noise;

    // Where it is: the place comes out of the picture and the hand's own size.
    w.hold({{.wrist = {0.1F, 0.05F, 0.45F}, .back = true}}, 20);
    const Vec3 wrist = w.last.hands[1].joints[0];
    assert(w.last.hands[1].there && !w.last.hands[0].there && w.last.hands[1].pose == Pose::open);
    assert(about(wrist.x, 0.1F, 0.02F) && about(wrist.y, -0.05F, 0.02F) && about(wrist.z, -0.45F, 0.05F));

    // The palm opens the menu once, of either hand; its back never does.
    assert(w.menus == 0);
    for (const bool right : {true, false}) {
        w.forget();
        w.hold({{.right = right}}, 60);
        assert(w.last.hands[right ? 1U : 0U].pose == Pose::palm && w.menus == 1 && w.pauses == 0 && w.selects == 0);
        w.hold({{.right = right, .curl = kFist}}, 40);
        assert(w.last.hands[right ? 1U : 0U].pose == Pose::fist && w.pauses == 1 && w.menus == 1 && w.selects == 0);
        assert(w.last.holds == 0 && !w.last.aim);
    }

    // A finger points along the line from the eye through its tip.
    w.forget();
    w.hold({{.wrist = {0.08F, 0.1F, 0.5F}, .curl = kPoint}}, 10);
    assert(w.last.hands[1].pose == Pose::point && w.last.aim);
    const float tip_x = 0.08F + 0.027F, tip_y = 0.1F - 0.184F;
    assert(about(w.last.aim->along.x / -w.last.aim->along.z, tip_x / 0.5F, 0.03F) && about(w.last.aim->along.y / -w.last.aim->along.z, -tip_y / 0.5F, 0.03F));

    // A short pinch selects; one held, or carried away, does not.
    w.forget();
    w.hold({{.curl = kPinch}}, 10);
    w.hold({{.curl = kPinch, .gap = 0.01F}}, 6);
    assert(w.last.holds == 1 && w.last.aim && w.last.hands[1].pinch > 0.9F && w.selects == 0);
    w.hold({{.curl = kPinch}}, 5);
    assert(w.selects == 1 && w.last.holds == 0);
    w.hold({{.curl = kPinch, .gap = 0.01F}}, 30);
    w.hold({{.curl = kPinch}}, 5);
    assert(w.selects == 1);
    // Between closing and opening nothing flickers.
    w.hold({{.curl = kPinch, .gap = 0.01F}}, 3);
    for (int i = 0; i < 20; ++i) assert(w.look({{.curl = kPinch, .gap = 0.031F}}).holds == 1);

    // Carried 20 cm to the right, with the hand out of sight for a moment on the way.
    w.forget();
    w.hold({{.curl = kPinch, .gap = 0.01F}}, 15);
    w.moved = {};
    for (int i = 0; i < 30; ++i) {
        if (i == 14 || i == 15) assert(w.look({}).holds == 1);
        else w.look({{.wrist = {static_cast<float>(i + 1) * 0.2F / 30.0F, 0.0F, 0.4F}, .curl = kPinch, .gap = 0.01F}});
    }
    w.hold({{.wrist = {0.2F, 0.0F, 0.4F}, .curl = kPinch, .gap = 0.01F}}, 20);
    assert(about(w.moved.x, 0.2F, 0.02F) && about(w.moved.y, 0.0F, 0.02F) && about(w.moved.z, 0.0F, 0.05F));
    // Gone for long: it lets go, and selects nothing.
    w.hold({}, 10);
    assert(!w.last.hands[1].there && w.last.holds == 0 && w.selects == 0);

    // Two hands twice as far apart: twice the size, no turn; then a quarter round.
    w.forget();
    const auto two = [](float half, float angle) {
        const float x = half * std::cos(angle), z = half * std::sin(angle);
        return std::vector<Made>{{.right = false, .wrist = {-x, 0.0F, 0.6F + z}, .curl = kPinch, .gap = 0.01F}, {.wrist = {x, 0.0F, 0.6F - z}, .curl = kPinch, .gap = 0.01F}};
    };
    w.hold(two(0.10F, 0.0F), 20);
    assert(w.last.holds == 2);
    w.scale = 1.0F;
    w.turn = 0.0F;
    const auto spread = [](const hands::Frame& f) {
        const auto& l = f.hands[0].joints;
        const auto& r = f.hands[1].joints;
        return std::hypot((r[4].x + r[8].x - l[4].x - l[8].x) / 2.0F, (r[4].z + r[8].z - l[4].z - l[8].z) / 2.0F);
    };
    const float before = spread(w.last);
    for (int i = 0; i <= 30; ++i) w.look(two(0.10F + 0.10F * static_cast<float>(i) / 30.0F, 0.0F));
    w.hold(two(0.20F, 0.0F), 20);
    assert(w.scale > 1.5F && about(w.scale, spread(w.last) / before, 0.05F) && about(w.turn, 0.0F, 0.08F));
    for (int i = 0; i <= 30; ++i) w.look(two(0.20F, 0.8F * static_cast<float>(i) / 30.0F));
    w.hold(two(0.20F, 0.8F), 20);
    assert(w.turn < -0.55F && w.turn > -1.05F);  // the right hand came nearer: clockwise from above
    // One lets go: the other goes on from where it is.
    w.moved = {};
    auto one = two(0.20F, 0.8F);
    one[0].gap = 0.07F;
    w.hold(one, 10);
    assert(w.last.holds == 1 && std::hypot(w.moved.x, w.moved.y, w.moved.z) < 0.02F);
}

void test_head() {
    // The head turns to the left and the hand stays in the room: it has not moved.
    Watch w;
    w.hold({{.curl = kPinch, .gap = 0.01F}}, 15);
    w.moved = {};
    for (int i = 1; i <= 30; ++i) {
        const float a = 0.4F * static_cast<float>(i) / 30.0F, c = std::cos(a), s = std::sin(a);
        w.camera.place = {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1};
        // The whole hand as the turned camera sees it.
        hands::Camera still;
        auto seen = see({.curl = kPinch, .gap = 0.01F}, still);
        for (std::size_t j = 0; j < 21U; ++j) {
            const float x = (2.0F * seen.picture[j][0] - 1.0F) * still.half_width, y = (2.0F * seen.picture[j][1] - 1.0F) * still.half_height;
            const float across = x * c + s, ahead = c - x * s;
            seen.picture[j] = {(across / ahead / still.half_width + 1.0F) / 2.0F, (y / ahead / still.half_height + 1.0F) / 2.0F};
            const Vec3 p = seen.shape[j];
            seen.shape[j] = {p.x * c + p.z * s, p.y, p.z * c - p.x * s};
        }
        w.last = w.recogniser.step(w.time += 1.0 / 30.0, std::span{&seen, 1U}, w.camera);
        w.moved = {w.moved.x + w.last.move.x, w.moved.y + w.last.move.y, w.moved.z + w.last.move.z};
    }
    assert(w.last.holds == 1 && std::hypot(w.moved.x, w.moved.y, w.moved.z) < 0.01F);
}

void test_wrong() {
    Watch w;
    // Two hands both called the right one; then one called by the other's name for a moment.
    std::vector<Made> both{{.wrist = {0.15F, 0.0F, 0.5F}, .curl = kPinch, .gap = 0.01F}, {.wrist = {-0.15F, 0.0F, 0.5F}, .curl = kPinch, .gap = 0.01F}};
    w.hold(both, 5);
    assert(w.last.holds == 2);
    w.forget();
    w.hold({{.curl = kPinch, .gap = 0.01F}}, 5);
    for (int i = 0; i < 3; ++i) assert(w.look({{.right = false, .curl = kPinch, .gap = 0.01F}}).hands[1].there && !w.last.hands[0].there && w.last.holds == 1);
    // Numbers that are none, a hand behind the camera, all points in one place.
    hands::Seen bad = see({}, w.camera);
    bad.shape[3].x = std::nanf("");
    assert(!hands::Recogniser{}.step(1.0, std::span{&bad, 1U}, w.camera).hands[1].there);
    bad = {};
    assert(!hands::Recogniser{}.step(1.0, std::span{&bad, 1U}, w.camera).hands[0].there);
    // Time that stands still or goes back.
    w.hold({{}}, 3);
    const auto seen = see({}, w.camera);
    for (const double t : {w.time, w.time - 5.0, w.time + 100.0}) assert(std::isfinite(w.recogniser.step(t, std::span{&seen, 1U}, w.camera).hands[1].joints[8].x));
}

}  // namespace

int main() {
    run(0.0F);
    for (int i = 0; i < 25; ++i) run(0.002F);
    test_head();
    test_wrong();
    std::cout << "hands: ok\n";
}
