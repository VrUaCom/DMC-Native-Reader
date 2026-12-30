// The steps every shell takes the same way: the motion's clock, the view's
// switches, the pictures of a self-timer and a burst.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "dmcresource/spider/picture_run.h"
#include "dmcresource/spider/playback.h"
#include "dmcresource/spider/view_switches.h"

#undef NDEBUG
#include <cassert>

using namespace dmcresource;
namespace play = spider::playback;
namespace picture = spider::picture;

namespace {

void put_u32(std::uint8_t* bytes, std::size_t at, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) bytes[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
}
void put_u16(std::uint8_t* bytes, std::size_t at, std::uint16_t value) {
    bytes[at] = static_cast<std::uint8_t>(value);
    bytes[at + 1] = static_cast<std::uint8_t>(value >> 8);
}
void put_f32(std::uint8_t* bytes, std::size_t at, float value) {
    std::uint32_t raw;
    std::memcpy(&raw, &value, sizeof raw);
    put_u32(bytes, at, raw);
}
void put_u64(std::uint8_t* bytes, std::size_t at, std::uint64_t value) {
    put_u32(bytes, at, static_cast<std::uint32_t>(value));
    put_u32(bytes, at + 4, static_cast<std::uint32_t>(value >> 32));
}

// The same textureless triangle MOD as c_api_test.c.
std::vector<std::uint8_t> make_mod() {
    std::vector<std::uint8_t> bytes(0x240, 0);
    std::memcpy(bytes.data(), "MOD ", 4);
    auto* b = bytes.data();
    put_f32(b, 0x04, 1.01F);
    b[0x10] = 1;
    b[0x11] = 1;
    put_u64(b, 0x20, 0x200);
    b[0x40] = 1;
    put_u16(b, 0x42, 3);
    put_u64(b, 0x48, 0x80);
    put_u16(b, 0x80, 3);
    put_u16(b, 0x82, 5);
    put_u16(b, 0x84, 1);
    put_u16(b, 0x86, 2);
    put_u16(b, 0x88, 3);
    put_u16(b, 0x8A, 4);
    put_u64(b, 0x90, 0xD0);
    put_u64(b, 0x98, 0x100);
    put_u64(b, 0xA0, 0x130);
    put_u64(b, 0xA8, 0x140);
    put_u64(b, 0xB0, 0x150);
    put_u64(b, 0xC0, 0xE0);
    put_f32(b, 0xDC, 1.0F);
    put_f32(b, 0xEC, 1.0F);
    for (std::size_t i = 0; i < 3; ++i) put_f32(b, 0x100 + i * 12 + 8, 1.0F);
    put_u16(b, 0x134, 4096);
    put_u16(b, 0x13A, 4096);
    put_u16(b, 0x150, 0x001F);
    put_u16(b, 0x152, 0x001F);
    put_u16(b, 0x154, 0x001F);
    put_u32(b, 0x200, 0x10);
    put_u32(b, 0x204, 0x20);
    put_u32(b, 0x208, 0x30);
    b[0x210] = 0xFF;
    return bytes;
}

bool near(float a, float b) { return std::fabs(a - b) < 0.01F; }

void clocks() {
    // No motion: nothing starts, nothing moves.
    play::Clock none = play::bind(nullptr);
    assert(!play::bound(none) && !play::start(&none) && !play::advance(&none, 1.0F, 1.0F, false).ended && !none.playing);

    // A loop of 20..100: 60 frames a second, at the settings' speed.
    play::Clock walk{100.0F, 20.0F, 0.0F, false, false};
    (void)play::advance(&walk, 0.1F, 1.0F, false);
    assert(walk.frame == 0.0F && play::start(&walk));
    (void)play::advance(&walk, 0.1F, 1.0F, false);
    assert(near(walk.frame, 6.0F));
    (void)play::advance(&walk, 0.1F, 2.0F, false);
    assert(near(walk.frame, 18.0F));
    // A window that stood still for a minute moves it a second.
    (void)play::advance(&walk, 60.0F, 1.0F, false);
    assert(near(walk.frame, 78.0F));
    walk.frame = 97.0F;
    auto step = play::advance(&walk, 0.1F, 1.0F, false);
    assert(near(walk.frame, 23.0F) && walk.playing && !step.ended && !step.sound_again);
    play::stop(&walk);
    (void)play::advance(&walk, 0.1F, 1.0F, false);
    assert(near(walk.frame, 23.0F) && play::start(&walk) && near(walk.frame, 23.0F));
    play::seek(&walk, 500.0F);
    assert(walk.frame == 100.0F);
    play::seek(&walk, -5.0F);
    assert(walk.frame == 0.0F);

    // A cutscene: once, stopped on its last frame, and from the start again.
    // Its sound keeps the game's speed where the shell cannot stretch it, and
    // a long wait is not cut, because the sound went on.
    play::Clock scene{300.0F, 300.0F, 0.0F, false, true};
    assert(play::start(&scene));
    (void)play::advance(&scene, 1.0F, 2.0F, false);
    assert(near(scene.frame, 60.0F));
    (void)play::advance(&scene, 1.0F, 2.0F, true);
    assert(near(scene.frame, 180.0F));
    step = play::advance(&scene, 10.0F, 1.0F, false);
    assert(step.ended && !step.sound_again && scene.frame == 300.0F && !scene.playing);
    step = play::advance(&scene, 1.0F, 1.0F, false);
    assert(!step.ended && scene.frame == 300.0F);
    assert(play::start(&scene) && scene.frame == 0.0F);

    // One that loops with a sound starts it again.
    play::Clock song{60.0F, 0.0F, 59.0F, true, true};
    assert(play::advance(&song, 0.1F, 1.0F, false).sound_again && near(song.frame, 5.0F));
    // No known end: it runs on.
    play::Clock open{0.0F, 0.0F, 10000.0F, true, false};
    assert(!play::advance(&open, 0.1F, 1.0F, false).ended && near(open.frame, 10006.0F));
}

void switches() {
    // A light file: no wireframe, no bones; its bar says so.
    std::vector<std::uint8_t> file(0x920);
    std::memcpy(file.data(), "LIG2", 4);
    const auto light = open_session("a.lig", file.data(), file.size());
    assert(light);
    RenderFlags flags = render_flag(RenderFlag::Room);
    assert(spider::press_switch(light.get(), spider::Tool::wireframe, &flags).empty() && flags == render_flag(RenderFlag::Room));
    assert(spider::press_switch(light.get(), spider::Tool::fly, &flags).empty() && flags == render_flag(RenderFlag::Room));
    assert(spider::press_switch(nullptr, spider::Tool::bones, &flags).empty());

    // A model: on, off, and the other flags stay.
    const auto bytes = make_mod();
    const auto opened = open_session("a.mod", bytes.data(), bytes.size());
    assert(opened && opened->renderable);
    const Session& model = *opened;
    const auto bar = spider::tool_bar(&model, {.wireframe = true});
    // Bounds and normals come with the wireframe.
    assert(spider::tool_bar(&model, {}).size() + 2U == bar.size());
    int pressed = 0;
    for (const auto& button : bar) {
        const auto flag = spider::switched_flag(button.id);
        if (flag == 0U) continue;
        ++pressed;
        const std::string on = spider::press_switch(&model, button.id, &flags);
        assert(!on.empty() && flags == (render_flag(RenderFlag::Room) | flag));
        const std::string off = spider::press_switch(&model, button.id, &flags);
        assert(!off.empty() && off != on && flags == render_flag(RenderFlag::Room));
    }
    assert(pressed >= 3);  // wireframe, bounds, normals at the least
}

void pictures() {
    const auto one = picture::begin(640, 480, false);
    assert(one.shots == 1 && one.wait == 0.0F && picture::extension(one.format) == ".png");
    assert(picture::extension(picture::begin(640, 480, true).format) == ".dng" && picture::extension(4) == ".dng" && picture::extension(1) == ".jpg" && picture::extension(2) == ".webp");

    // Two seconds, then three pictures a quarter second apart.
    picture::Run run{1, 90, 3, 0, 2.0F};
    assert(picture::advance(&run, 0.0F).line == "Picture in 2");
    assert(picture::advance(&run, 0.5F).line.empty());
    assert(picture::advance(&run, 0.6F).line == "Picture in 1");
    auto step = picture::advance(&run, 1.0F);
    assert(step.take && run.taken == 1 && picture::running(run) && picture::line(run, "Saved a.jpg.") == "1 of 3: Saved a.jpg.");
    step = picture::advance(&run, 0.1F);
    assert(!step.take && step.line.empty());
    assert(picture::advance(&run, 0.2F).take && picture::advance(&run, 0.3F).take && run.taken == 3 && !picture::running(run));
    assert(!picture::advance(&run, 9.0F).take && run.taken == 3);
    assert(picture::line({0, 0, 1, 1, 0.0F}, "Saved.") == "Saved.");

    assert(picture::file_name("a/b.c/shot.jpg", 1) == "a/b.c/shot.jpg" && picture::file_name("a/b.c/shot.jpg", 2) == "a/b.c/shot-2.jpg");
    assert(picture::file_name("a/b.c/shot", 3) == "a/b.c/shot-3" && picture::file_name(".hidden", 2) == ".hidden-2");
}

}  // namespace

int main() {
    clocks();
    switches();
    pictures();
    std::cout << "shell steps: ok\n";
}
