// Fingers on the view: what every gesture does, with made-up fingers.
#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "dmcresource/spider/camera.h"
#include "dmcresource/spider/touch.h"

#undef NDEBUG
#include <cassert>

using namespace dmcresource;
using namespace dmcresource::spider::touch;

namespace {

// A phone of 1080 x 2000 pixels, 2.5 pixels a dp, 16 a millimetre.
struct Phone {
    Recogniser recogniser;
    Surface surface{1080, 2000, 2.5F, 16.0F, kAllGestures, false, false};
    View view{view_gesture::default_orbit(), 0.0F, false};
    Host host{{}, [] { return std::pair{300.0F, 0.9F}; }};
    std::map<int, Finger> on;
    double now = 10.0;
    std::vector<Event> seen;

    void add(std::vector<Event> events) { for (auto& e : events) seen.push_back(std::move(e)); }
    std::vector<Finger> all() const {
        std::vector<Finger> out;
        for (const auto& [id, f] : on) out.push_back(f);
        return out;
    }
    void wait(double seconds) {
        for (double end = now + seconds; now < end;) {
            now += 0.01;
            if (recogniser.busy()) add(recogniser.tick(now, surface, &view));
        }
    }
    void down(int id, float x, float y) {
        on[id] = {id, x, y};
        add(recogniser.touch(Phase::down, id, all(), now, surface, host, &view));
    }
    // Every finger by its own way, in small steps.
    void move(const std::map<int, std::pair<float, float>>& by, int steps = 10) {
        for (int i = 0; i < steps; ++i) {
            for (const auto& [id, d] : by) {
                on[id].x += d.first / static_cast<float>(steps);
                on[id].y += d.second / static_cast<float>(steps);
            }
            wait(0.01);
            add(recogniser.touch(Phase::move, -1, all(), now, surface, host, &view));
        }
    }
    void up(int id) {
        add(recogniser.touch(Phase::up, id, all(), now, surface, host, &view));
        on.erase(id);
    }
    int count(Act act) const { return static_cast<int>(std::ranges::count(seen, act, &Event::act)); }
    const Event& last(Act act) const {
        for (auto e = seen.rbegin(); e != seen.rend(); ++e) if (e->act == act) return *e;
        assert(false);
        return seen.front();
    }
};

bool near(float a, float b, float by = 0.01F) { return std::fabs(a - b) < by; }

void one_finger() {
    Phone p;
    const View start = p.view;
    // A drag turns; a stop before the finger lifts leaves it still.
    p.down(1, 500, 1000);
    p.move({{1, {100, 50}}});
    p.wait(0.3);
    p.up(1);
    assert(near(p.view.orbit.yaw, start.orbit.yaw - 0.8F) && near(p.view.orbit.pitch, start.orbit.pitch - 0.4F));
    assert(!p.recogniser.busy() && !p.recogniser.moving() && p.count(Act::tap) == 0);
    // A flick goes on turning, slower and slower.
    p.down(1, 500, 1000);
    p.move({{1, {300, 0}}}, 5);
    p.up(1);
    const float at = p.view.orbit.yaw;
    assert(p.recogniser.moving());
    p.wait(6.0);
    assert(p.view.orbit.yaw < at - 0.5F && !p.recogniser.moving());

    // A tap, once it is sure to be alone; a double tap at the second touch.
    p.seen.clear();
    p.down(1, 500, 1000);
    p.wait(0.05);
    p.up(1);
    assert(p.count(Act::tap) == 0);
    p.wait(0.4);
    assert(p.count(Act::tap) == 1 && p.last(Act::tap).x == 500.0F);
    for (int i = 0; i < 2; ++i) {
        p.down(1, 500, 1000);
        p.wait(0.05);
        p.up(1);
        p.wait(0.05);
    }
    p.wait(1.0);
    assert(p.count(Act::tap) == 1 && p.count(Act::double_tap) == 1 && p.count(Act::hold) == 0);
    // Two taps far apart are two taps.
    p.down(1, 300, 500);
    p.up(1);
    p.wait(0.05);
    p.down(1, 700, 1500);
    p.up(1);
    p.wait(0.5);
    assert(p.count(Act::tap) == 3 && p.count(Act::double_tap) == 1);

    // A long press, answered with a scrub: 8 pixels a frame, the view stays.
    const float yaw = p.view.orbit.yaw;
    p.down(1, 500, 1000);
    p.wait(0.6);
    assert(p.count(Act::hold) == 1);
    p.recogniser.scrub();
    p.move({{1, {80, 0}}});
    p.up(1);
    float frames = 0.0F;
    for (const auto& e : p.seen) if (e.act == Act::scrub) frames += e.value;
    assert(near(frames, 10.0F) && p.count(Act::scrub_end) == 1 && p.view.orbit.yaw == yaw && !p.recogniser.busy());

    // From the edges: the motions and the bars; a wrong way turns the view.
    p.seen.clear();
    p.down(1, 20, 1000);
    p.move({{1, {300, 10}}});
    p.up(1);
    p.down(1, 1070, 1000);
    p.move({{1, {-300, 10}}});
    p.up(1);
    p.down(1, 500, 20);
    p.move({{1, {0, 300}}});
    p.up(1);
    assert(p.count(Act::step_motion) == 2 && p.last(Act::step_motion).value == 1.0F && p.count(Act::toggle_bars) == 1);
    assert(p.view.orbit.yaw == yaw && !p.recogniser.moving());
    p.down(1, 20, 1000);
    p.move({{1, {0, 300}}});
    p.wait(0.2);
    p.up(1);
    assert(p.count(Act::step_motion) == 2 && p.view.orbit.pitch != start.orbit.pitch);
    // Switched off, an edge is a place like any other.
    p.surface.allowed = kAllGestures & ~(kEdgeMotion | kFling);
    p.down(1, 20, 1000);
    p.move({{1, {300, 0}}});
    p.up(1);
    assert(p.count(Act::step_motion) == 2 && p.view.orbit.yaw < yaw && !p.recogniser.moving());
}

void two_fingers() {
    {   // Apart: the zoom, and nothing turned.
        Phone p;
        p.down(1, 400, 1000);
        p.down(2, 800, 1000);
        const auto was = p.view;
        p.move({{1, {-100, 0}}, {2, {100, 0}}}, 40);
        p.up(1);
        p.up(2);
        assert(p.view.orbit.zoom > 1.3F && p.view.orbit.zoom <= 1.55F && near(p.view.orbit.yaw, was.orbit.yaw));
        assert(p.count(Act::show_zoom) > 0 && p.last(Act::show_zoom).line.ends_with(" mm") && p.count(Act::fade_readout) == 1);
    }
    {   // Together: the content follows.
        Phone p;
        p.down(1, 300, 1000);
        p.down(2, 800, 1000);
        p.move({{1, {200, 0}}, {2, {200, 0}}}, 40);
        p.up(1);
        p.up(2);
        assert(p.view.orbit.pan_x < -0.3F && near(p.view.orbit.zoom, 1.0F) && p.view.dolly == 0.0F);
    }
    {   // Held close together: the same without a zoom, however they breathe.
        Phone p;
        p.surface.allowed = kAllGestures & ~kPan;
        p.down(1, 400, 1000);
        p.down(2, 600, 1000);
        p.move({{1, {200, 0}}, {2, {230, 0}}}, 40);
        assert(p.view.orbit.pan_x < -0.3F && p.view.orbit.zoom == 1.0F && p.count(Act::show_zoom) == 0);
    }
    {   // Twisted: the view, or the model in its room.
        Phone p;
        p.surface.allowed = kAllGestures & ~kPan;
        const auto was = p.view;
        const auto twist = [&p] {
            p.down(1, 200, 1000);
            p.down(2, 900, 1000);
            p.move({{1, {0, -150}}, {2, {0, 150}}}, 40);
            p.up(1);
            p.up(2);
        };
        twist();
        assert(p.view.orbit.yaw < was.orbit.yaw - 0.2F && p.view.orbit.room_yaw == 0.0F);
        const float yaw = p.view.orbit.yaw;
        p.surface.room_shown = true;
        twist();
        assert(near(p.view.orbit.yaw, yaw) && p.view.orbit.room_yaw < -0.2F);
    }
    {   // One held, the other up on the other half: the camera goes in.
        Phone p;
        p.down(1, 200, 1000);
        p.down(2, 900, 1500);
        p.move({{2, {0, -300}}}, 30);
        assert(p.view.dolly > 0.2F && p.view.dolly <= 0.9F && p.view.orbit.zoom == 1.0F && p.view.orbit.pan_x == 0.0F);
        const auto& shown = p.last(Act::show_dolly);
        assert(shown.x == 200.0F && shown.value2 == 1.0F && near(shown.value, 300.0F * (1.0F - p.view.dolly)) && shown.line.starts_with("Distance "));
        p.up(2);
        assert(p.count(Act::fade_readout) == 1);
    }
}

void more_fingers() {
    const auto three = [](Phone& p) { p.down(1, 300, 1000); p.down(2, 500, 900); p.down(3, 700, 1000); };
    const auto lift = [](Phone& p) { p.up(3); p.up(1); p.up(2); };
    {   // A tap takes a picture; a swipe the next position; four switch the follow.
        Phone p;
        three(p);
        p.wait(0.1);
        lift(p);
        assert(p.count(Act::take_picture) == 1 && p.count(Act::step_variant) == 0);
        three(p);
        p.move({{1, {-300, 0}}, {2, {-300, 0}}, {3, {-300, 0}}});
        lift(p);
        assert(p.count(Act::take_picture) == 1 && p.count(Act::step_variant) == 1 && p.last(Act::step_variant).value == 1.0F);
        three(p);
        p.down(4, 900, 1000);
        p.wait(0.1);
        p.up(4);
        lift(p);
        assert(p.view.follow && p.count(Act::follow) == 1 && p.count(Act::take_picture) == 1 && !p.last(Act::follow).line.empty());
        assert(near(p.view.orbit.yaw, view_gesture::default_orbit().yaw) && p.view.orbit.zoom == 1.0F);
    }
    {   // Two twisted round a held one turn the camera and take no picture.
        Phone p;
        const float yaw = p.view.orbit.yaw;
        p.down(1, 200, 1600);
        p.down(2, 600, 800);
        p.down(3, 900, 800);
        p.move({{2, {0, -150}}, {3, {0, 150}}}, 30);
        assert(p.view.orbit.yaw < yaw - 0.3F && p.last(Act::show_turn).value > 20.0F && p.last(Act::show_turn).x == 200.0F);
        lift(p);
        assert(p.count(Act::take_picture) == 0 && p.count(Act::step_variant) == 0);
    }
}

void others() {
    // A cutscene's camera is taken once a touch, before the view moves.
    Phone p;
    int asked = 0;
    p.host.take_camera = [&asked]() -> std::optional<view_gesture::Orbit> {
        if (++asked > 1) return std::nullopt;
        view_gesture::Orbit at;
        at.yaw = 1.0F;
        at.zoom = 2.0F;
        return at;
    };
    p.down(1, 500, 1000);
    p.move({{1, {100, 0}}}, 20);
    assert(asked == 1 && p.count(Act::camera_taken) == 1 && p.view.orbit.zoom == 2.0F && p.view.orbit.yaw < 1.0F && p.view.orbit.yaw > 0.0F);
    p.wait(0.2);
    p.up(1);
    // The UV layout: a canvas, it slides and does not turn.
    p.surface.flat = true;
    const float yaw = p.view.orbit.yaw;
    p.down(1, 500, 1000);
    p.move({{1, {300, 0}}});
    p.up(1);
    assert(p.view.orbit.yaw == yaw && p.view.orbit.pan_x < 0.0F);
    // The system took the touch away in the middle of a scrub.
    p.surface.flat = false;
    p.wait(1.0);
    p.seen.clear();
    p.down(1, 500, 1000);
    p.wait(0.6);
    p.recogniser.scrub();
    p.add(p.recogniser.touch(Phase::cancel, -1, {}, p.now, p.surface, p.host, &p.view));
    assert(p.count(Act::scrub_end) == 1 && !p.recogniser.moving() && !p.recogniser.busy());
}

}  // namespace

int main() {
    {
        // Every gesture that may be switched off is in the list, once.
        std::uint32_t all = 0;
        for (const auto& [bit, words] : dmcresource::spider::touch::gesture_list()) {
            assert((all & bit) == 0U && !words.empty());
            all |= bit;
        }
        assert(all == dmcresource::spider::touch::kAllGestures);
    }
    one_finger();
    two_fingers();
    more_fingers();
    others();
    std::cout << "touch: ok\n";
}
