// One scene on two devices: both end at the same file, action, frame and
// camera whoever changed it, and neither fights the other.

#include <cassert>
#include <cmath>
#include <cstdio>
#include <string>

#include "dmcresource/spider/shared_scene.h"

namespace ss = dmcresource::spider::shared_scene;

namespace {

struct Device final {
    explicit Device(bool host) : sync(host) {}
    ss::Sync sync;
    ss::Here here;
    int opened = 0, seeks = 0;
    bool has_file = true, by_itself = false;

    void motion(ss::Playing kind, int a, int b, float frame, bool playing) {
        here.shown.playing = kind;
        here.shown.a = a;
        here.shown.b = b;
        here.moment = ss::Moment{frame, playing};
        here.end = 100.0F;
    }
    void turn(float yaw) { here.camera->yaw += yaw; here.input[0] += yaw; }
    void open(const std::string& file) {
        here.shown = {};
        here.shown.file = file;
        here.moment.reset();
        here.camera = ss::Pose{{9.0F, 9.0F, 9.0F}, 3.0F, -0.4F, 1.0F, 0.0F};
        here.input[0] = 3.0F;
        here.input[1] = static_cast<float>(++opened);
    }
    void step(double t, float dt, float speed = 1.0F) {
        if (here.moment && here.moment->playing) {
            here.moment->frame += dt * 60.0F * speed;
            if (here.moment->frame >= here.end) here.moment->frame -= here.end;
        }
        const auto change = sync.step(t, here);
        if (!change.open.empty() && has_file) open(change.open);
        if (change.look) {
            const auto file = here.shown.file;
            open(file);
            here.shown.look = *change.look;
        }
        if (change.play) motion(change.play->playing, change.play->a, change.play->b, 0.0F, false);
        if (change.moment) { here.moment = *change.moment; ++seeks; }
        if (change.camera) {
            here.camera = *change.camera;
            here.input[0] = change.camera->yaw;
            here.input[1] = change.camera->eye.x;
            sync.settled(here.input);
        }
    }
};

double g_time = 5.0;
void run(Device* a, Device* b, int ticks, float hand = 0.0F, float speed = 1.0F) {
    for (int i = 0; i < ticks; ++i) {
        g_time += 1.0 / 60.0;
        if (hand != 0.0F && b->here.camera) b->turn(hand);
        a->step(g_time, 1.0F / 60.0F);
        b->step(g_time, 1.0F / 60.0F, speed);
        assert(b->sync.hear(a->sync.say()));
        assert(a->sync.hear(b->sync.say()));
    }
}
bool near(float a, float b, float by = 0.01F) { return std::abs(a - b) < by; }

}  // namespace

int main() {
    Device mac(true), phone(false);
    mac.open("em034.pac");
    mac.here.shown.look = 1;
    mac.motion(ss::Playing::action, 42, -1, 10.0F, true);
    mac.here.camera = ss::Pose{{100.0F, 50.0F, -300.0F}, 1.0F, -0.2F, 2.0F, 0.5F};
    phone.open("pl000.pac");

    // The phone comes to what the computer shows: file, look, action, frame, camera.
    run(&mac, &phone, 30);
    assert(phone.here.shown == mac.here.shown && phone.here.shown.a == 42 && phone.here.shown.look == 1);
    assert(phone.here.moment->playing && near(phone.here.moment->frame, mac.here.moment->frame, 6.0F));
    assert(near(phone.here.camera->eye.z, -300.0F) && near(phone.here.camera->yaw, 1.0F) && near(phone.here.camera->zoom, 2.0F));
    assert(mac.opened == 1);

    // The phone in the hand moves the computer's camera; its loop is no change.
    const float before = mac.here.camera->yaw;
    const int seeks = mac.seeks + phone.seeks;
    run(&mac, &phone, 300, 0.001F);
    assert(near(mac.here.camera->yaw, before + 0.3F, 0.02F));
    assert(mac.seeks + phone.seeks <= seeks + 2);

    // The user at the computer takes the camera: the hand yields, then goes on from there.
    for (int i = 0; i < 60; ++i) { mac.turn(0.02F); run(&mac, &phone, 1, 0.001F); }
    const float held = mac.here.camera->yaw;
    if (!(held > before + 1.4F && near(phone.here.camera->yaw, held, 0.05F))) std::printf("before %f held %f phone %f\n", before, held, phone.here.camera->yaw), std::fflush(stdout);
    assert(held > before + 1.4F && near(phone.here.camera->yaw, held, 0.05F));
    run(&mac, &phone, 100, 0.001F);
    assert(mac.here.camera->yaw > held + 0.05F && mac.here.camera->yaw < held + 0.11F);

    // Either side pauses, scrubs, plays.
    mac.here.moment->playing = false;
    run(&mac, &phone, 5);
    assert(!phone.here.moment->playing && near(phone.here.moment->frame, mac.here.moment->frame));
    phone.here.moment->frame = 77.0F;
    run(&mac, &phone, 5);
    assert(near(mac.here.moment->frame, 77.0F) && !mac.here.moment->playing);
    phone.here.moment->playing = true;
    run(&mac, &phone, 5);
    assert(mac.here.moment->playing);
    // A phone that plays slower follows the one that was started last.
    mac.here.moment->playing = false;
    run(&mac, &phone, 3);
    mac.here.moment->playing = true;
    run(&mac, &phone, 200, 0.0F, 0.25F);
    const float apart = std::abs(phone.here.moment->frame - mac.here.moment->frame);
    assert(std::min(apart, 100.0F - apart) < 7.0F);

    // Either side picks another action, another look, another file.
    phone.motion(ss::Playing::motion, 7, -1, 0.0F, true);
    run(&mac, &phone, 5);
    assert(mac.here.shown.playing == ss::Playing::motion && mac.here.shown.a == 7);
    mac.open("em035.pac");
    run(&mac, &phone, 10);
    assert(phone.here.shown.file == "em035.pac" && mac.here.shown.file == "em035.pac");
    assert(near(phone.here.camera->yaw, mac.here.camera->yaw));

    // A file this device has not: it is named, nothing else changes, and when it is opened by hand the two meet.
    phone.has_file = false;
    mac.open("em028.pac");
    mac.motion(ss::Playing::scripted, 1, 3, 20.0F, false);
    run(&mac, &phone, 30, 0.01F);
    assert(phone.here.shown.file == "em035.pac" && phone.sync.waits_for() == "em028.pac" && mac.here.shown.file == "em028.pac");
    phone.open("EM028.pac");
    run(&mac, &phone, 10);
    assert(phone.here.shown.a == 1 && phone.here.shown.b == 3 && near(phone.here.moment->frame, 20.0F) && phone.sync.waits_for().empty());

    // Nothing but names and numbers is taken.
    ss::Sync odd(true);
    for (const char* bad : {"S 1 1 0 1 2 3 ../x.pac\n", "S 1 1 0 1 2 3 C:x\n", "S 1 1 0 9 2 3 a\n", "C 1 1 0 nan 0 0 0 0 1 0 0\n", "C 1 1 0 1 2\n",
                            "C 1 1 0 0 0 0 0 0 0 0 0\n", "T 1 1 1e99 1\n", "T x\n", "Q 1 1\n", "\x01"})
        assert(!odd.hear(bad));
    assert(odd.hear("C 1 1 0 -1.5e2 0.25 3 0 0 1 0 0\nT 1 1 12.5 0\n"));
    std::puts("shared scene: ok");
}
