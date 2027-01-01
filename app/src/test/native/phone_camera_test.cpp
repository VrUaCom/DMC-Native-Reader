// The phone camera: the code, the way from a scan to moving the view, and who
// may not. A plain socket stands for the phone's browser.

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <string_view>
#include <thread>

#if defined(_WIN32)
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
using Socket = SOCKET;
static void shut(Socket s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using Socket = int;
static void shut(Socket s) { close(s); }
#endif

#include "dmcresource/spider/phone_camera.h"
#include "dmcresource/spider/qr_code.h"

namespace phone = dmcresource::spider::phone;
namespace qr = dmcresource::spider::qr;
namespace touch = dmcresource::spider::touch;
using namespace std::chrono_literals;

namespace {

int g_port = 0;

Socket connect_here(int port = g_port) {
    const Socket s = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_port = htons(static_cast<unsigned short>(port));
    inet_pton(AF_INET, "127.0.0.1", &at.sin_addr);
    if (connect(s, reinterpret_cast<const sockaddr*>(&at), sizeof at) != 0) {
        shut(s);
        return static_cast<Socket>(-1);
    }
    return s;
}

// One request on its own connection: the code and the body; 0 when closed.
struct Answer { int code{}; std::string head, body; };
Answer raw(const std::string& request) {
    const Socket s = connect_here();
    if (s == static_cast<Socket>(-1)) return {};
    // In two pieces, as a network may bring it.
    const auto half = request.size() / 2;
    send(s, request.data(), static_cast<int>(half), 0);
    std::this_thread::sleep_for(5ms);
    send(s, request.data() + half, static_cast<int>(request.size() - half), 0);
    std::string all;
    char block[2048];
    for (;;) {
        const auto got = recv(s, block, sizeof block, 0);
        if (got <= 0) break;
        all.append(block, static_cast<std::size_t>(got));
    }
    shut(s);
    const auto end = all.find("\r\n\r\n");
    if (end == std::string::npos) return {};
    return {std::stoi(all.substr(9, 3)), all.substr(0, end), all.substr(end + 4)};
}
Answer ask(std::string_view method, const std::string& path, const std::string& body = {}) {
    return raw(std::string{method} + " " + path + " HTTP/1.1\r\nHost: x\r\nConnection: close\r\ncontent-LENGTH: " + std::to_string(body.size()) +
               "\r\n\r\n" + body);
}

bool soon(const std::function<bool()>& done) {
    for (int i = 0; i < 200; ++i) {
        if (done()) return true;
        std::this_thread::sleep_for(10ms);
    }
    return false;
}

std::string start(phone::Camera& camera, const phone::Limits& limits = {}) {
    assert(camera.start(0, limits, "127.0.0.1"));
    const auto s = camera.status();
    assert(s.state == phone::State::waiting && s.seconds_left <= 120);
    const std::string before = "http://127.0.0.1:";
    assert(s.address.starts_with(before));
    g_port = std::stoi(s.address.substr(before.size()));
    const std::string path = s.address.substr(s.address.find("/k/"));
    assert(path.size() == 3 + 32);
    return path;
}

void test_code() {
    assert(qr::encode("x").side == 21);
    assert(qr::encode(std::string(106, 'a')).side == 41 && qr::encode(std::string(107, 'a')).side == 0);
    const auto code = qr::encode("http://192.168.100.200:65535/k/0123456789abcdef0123456789abcdef");
    assert(code.side == 37);
    // The three finders, and the timing between them.
    for (const auto [x, y] : {std::pair{0, 0}, std::pair{code.side - 7, 0}, std::pair{0, code.side - 7}})
        for (int i = 0; i < 7; ++i) assert(code.at(x + i, y) && code.at(x, y + i) && code.at(x + 3, y + 3) && !code.at(x + 1, y + 1));
    for (int i = 8; i < code.side - 8; ++i) assert(code.at(i, 6) == (i % 2 == 0));
    int pixels = 0;
    const auto picture = qr::picture(code, 4, &pixels);
    assert(pixels == (37 + 8) * 4 && picture.size() == static_cast<std::size_t>(pixels * pixels * 4) && picture[0] == 255);
    assert(picture[static_cast<std::size_t>((16 * pixels + 16) * 4)] == 0);
}

void test_way() {
    phone::Camera camera;
    const std::string path = start(camera);
    touch::View view;
    double clock = 100.0;
    const auto tick = [&] { clock += 0.016; return camera.tick(clock, false, {}, &view); };

    assert(ask("GET", "/").code == 404 && ask("GET", "/k/" + std::string(32, '0')).code == 404);
    assert(ask("POST", "/s/").code == 403 && ask("POST", "/s/" + std::string(32, '0'), "10 10\n").code == 403);
    const auto page = ask("GET", path);
    assert(page.code == 200 && page.body.find("</html>") != std::string::npos && page.head.find("no-store") != std::string::npos);
    assert(camera.status().state == phone::State::waiting);  // looking at the page takes nothing

    const auto joined = ask("POST", path + "/join");
    assert(joined.code == 200 && joined.body.size() == 32);
    const std::string mine = "/s/" + joined.body;
    auto s = camera.status();
    assert(s.state == phone::State::asking && s.phone == "127.0.0.1" && s.address.empty());
    assert(ask("POST", path + "/join").code == 410);  // a second phone

    // Before it is allowed, fingers do nothing.
    const std::string down = "300 500\n0 0 1000 0 1000 2500\n", move = "300 500\n1 0 1050 0 1400 2500\n1 0 1080 0 1900 2500\n";
    assert(ask("POST", mine, down + "1 0 1050 0 1900 2500\n").body == "asking" && !tick());
    const float before = view.orbit.yaw;
    camera.answer(true);
    assert(camera.status().state == phone::State::connected && !tick() && view.orbit.yaw == before);
    assert(ask("POST", mine, down).body == "on" && ask("POST", mine, move).body == "on");
    assert(tick() && view.orbit.yaw != before);

    // Not understood: refused whole, the session goes on.
    for (const char* bad : {"", "0 10\n", "300 500\n7 0 1 0 1 1", "300 500\n1 0 1 0 1", "300 500\nxyz", "300 500\n0 0 99999999999999999999 0 1 1"})
        assert(ask("POST", mine, bad).code == 400);
    assert(raw("GET\r\n\r\n").code == 0);
    assert(raw("POST " + mine + " HTTP/1.1\r\nContent-Length: 99999999\r\n\r\n").code == 0);
    assert(raw("POST " + mine + " HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n").code == 0);
    assert(ask("PUT", mine).code == 405);
    assert(camera.status().state == phone::State::connected);

    assert(ask("POST", mine, "300 500\n2 0 1100 0 1900 2500\nr").code == 200 && tick());
    const auto usual = dmcresource::view_gesture::default_orbit();
    assert(view.orbit.yaw == usual.yaw && view.orbit.zoom == usual.zoom);

    // A heap of messages nobody drew is dropped, not replayed.
    std::string heap = "300 500\n";
    for (int i = 0; i < 700; ++i) heap += "1 0 9 0 1 1\n";
    assert(ask("POST", mine, heap).code == 200 && ask("POST", mine, heap).code == 200);
    (void)tick();

    assert(ask("POST", mine, "300 500\ne").body == "ended");
    assert(camera.status().state == phone::State::ended && !tick());
    assert(ask("POST", mine, down).code == 403 && ask("GET", path).code == 404);
    // Nothing listens any more.
    std::this_thread::sleep_for(3300ms);
    const Socket after = connect_here();
    assert(after == static_cast<Socket>(-1));
}

void test_refused_and_late() {
    phone::Camera camera;
    std::string path = start(camera);
    const auto joined = ask("POST", path + "/join");
    camera.answer(false);
    assert(camera.status().state == phone::State::ended && ask("POST", "/s/" + joined.body, "9 9\n").code == 403);

    // A new code: the old one is worth nothing.
    const std::string fresh = start(camera);
    assert(fresh != path && ask("GET", path).code == 404 && ask("GET", fresh).code == 200);
    camera.answer(true);  // nobody asked
    assert(camera.status().state == phone::State::waiting);
    camera.stop();
    assert(camera.status().state == phone::State::ended);

    phone::Limits quick;
    quick.waiting = 150ms;
    path = start(camera, quick);
    assert(soon([&] { return camera.status().state == phone::State::ended; }));
    assert(ask("POST", path + "/join").code == 404);

    // Silence lets the view go; the same phone comes back; then it is lost.
    quick = {};
    quick.silence = 200ms;
    quick.lost = 900ms;
    path = start(camera, quick);
    const std::string mine = "/s/" + ask("POST", path + "/join").body;
    camera.answer(true);
    assert(ask("POST", mine, "9 9\n").body == "on");
    assert(soon([&] { return camera.status().state == phone::State::silent; }));
    assert(ask("POST", mine, "9 9\n").body == "on" && camera.status().state == phone::State::connected);
    assert(soon([&] { return camera.status().state == phone::State::ended; }));

    quick = {};
    quick.session = 200ms;
    path = start(camera, quick);
    (void)ask("POST", path + "/join");
    camera.answer(true);
    assert(soon([&] { return camera.status().state == phone::State::ended; }));
}

// The Reader on the phone in place of its browser.
void test_reader() {
    phone::Invitation in;
    const std::string key(32, 'a');
    assert(phone::read_invitation("dmcreader://join/192.168.1.20:5000/k/" + key, &in) && in.host == "192.168.1.20" && in.port == 5000 && in.path == "/k/" + key);
    assert(phone::read_invitation("http://10.0.0.2:80/s/" + key, &in));
    for (const std::string bad : {"dmcreader://join/8.8.8.8:80/k/" + key, "dmcreader://join/192.168.1.20/k/" + key, "dmcreader://join/192.168.1.20:0/k/" + key,
                                  "dmcreader://join/example.com:80/k/" + key, "https://192.168.1.20:80/k/" + key, "dmcreader://join/192.168.1.20:80/x/" + key,
                                  "dmcreader://join/192.168.1.20:80/k/" + key + "/join", "dmcreader://join/192.168.1.20:80/k/" + std::string(32, 'G'), std::string{}})
        assert(!phone::read_invitation(bad, &in));

    phone::Camera camera;
    phone::Guest guest;
    const auto has = [](const dmcresource::spider::actions::Menu& menu, phone::Button id) {
        for (const auto& item : menu.items) if (item.id == static_cast<int>(id)) return true;
        return false;
    };
    touch::View view;
    dmcresource::spider::playback::Clock clock;
    phone::Here here;
    here.view = &view;
    here.clock = &clock;
    double time = 1.0;
    const auto both_on = [&] {
        return soon([&] {
            (void)phone::sync(time += 0.02, here, camera, guest);
            return camera.status().state == phone::State::connected && guest.status().state == phone::State::connected;
        });
    };

    std::string path = start(camera);
    assert(!guest.join("dmcreader://join/127.0.0.1:" + std::to_string(g_port) + path, true));  // no private network
    assert(guest.join("dmcreader://join/127.0.0.1:" + std::to_string(g_port) + path, true, {}, true));
    assert(soon([&] { return camera.status().state == phone::State::asking && guest.status().state == phone::State::asking; }));
    camera.answer(true);
    assert(both_on());
    assert(has(guest.menu(), phone::Button::hand) && !has(guest.menu(), phone::Button::fingers));
    guest.press(static_cast<int>(phone::Button::hand));
    assert(!has(guest.menu(), phone::Button::hand) && has(guest.menu(), phone::Button::fingers));
    // It looks through the camera there and needs no file, unless its user wants the scene here.
    assert(guest.looks_through() && has(guest.menu(), phone::Button::own) && !has(guest.menu(), phone::Button::through));
    guest.press(static_cast<int>(phone::Button::own));
    assert(!guest.looks_through() && has(guest.menu(), phone::Button::through));
    guest.leave();
    assert(soon([&] { return camera.status().state == phone::State::ended; }));

    // Refused; then the browser's session handed on, asked for anew.
    path = start(camera);
    assert(guest.join("http://127.0.0.1:" + std::to_string(g_port) + path, false, {}, true));
    assert(soon([&] { return camera.status().state == phone::State::asking; }));
    camera.answer(false);
    assert(soon([&] { return guest.status().state == phone::State::ended; }));

    path = start(camera);
    const std::string mine = "/s/" + ask("POST", path + "/join").body;
    camera.answer(true);
    assert(ask("POST", mine, "9 9\np\nn").body == "on" && camera.presses() == "pn" && camera.presses().empty());
    assert(guest.join("dmcreader://join/127.0.0.1:" + std::to_string(g_port) + mine, true, {}, true));
    assert(soon([&] { return camera.status().state == phone::State::asking; }));
    assert(ask("POST", mine, "9 9\n").body == "moved");
    camera.answer(true);
    assert(both_on() && !guest.menu().message.empty());
    camera.stop();
    assert(soon([&] { return guest.status().state == phone::State::ended; }));
    // Nobody there.
    assert(guest.join("dmcreader://join/127.0.0.1:1/k/" + key, true, {}, true));
    assert(soon([&] { return guest.status().state == phone::State::ended; }));
}

bool is_about(float a, float b, float by = 0.01F) { return std::abs(a - b) <= by * std::max(1.0F, std::abs(b)); }

void test_places() {
    // Blender's own camera, new in a scene, looks straight down; one on the ground looks along +Y.
    phone::Scene s;
    float m[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 2, 1}, back[16];
    phone::place_of(m, 1.0F, &s);
    assert(is_about(s.eye.y, 200.0F) && s.pitch < -1.5F);
    const float level[16]{1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 3, -4, 1.5F, 1};
    phone::place_of(level, 1.0F, &s);
    assert(is_about(s.eye.x, 300.0F) && is_about(s.eye.y, 150.0F) && is_about(s.eye.z, 400.0F) && is_about(s.pitch, 0.0F) && is_about(s.roll, 0.0F));
    phone::matrix_of(s, 1.0F, back);
    for (int i = 0; i < 16; ++i) assert(is_about(back[i], level[i]));
    // Every way it can look comes back the same.
    for (float yaw = -3.0F; yaw < 3.1F; yaw += 0.37F)
        for (float pitch = -1.4F; pitch < 1.5F; pitch += 0.31F)
            for (float roll = -3.0F; roll < 3.1F; roll += 0.43F) {
                phone::Scene from, to;
                from.eye = {10.0F, -20.0F, 30.0F};
                from.yaw = yaw;
                from.pitch = pitch;
                from.roll = roll;
                phone::matrix_of(from, 2.5F, m);
                phone::place_of(m, 2.5F, &to);
                phone::matrix_of(to, 2.5F, back);
                for (int i = 0; i < 16; ++i) assert(is_about(back[i], m[i], 0.002F));
            }
    assert(is_about(phone::zoom_of(phone::lens_of(1.7F)), 1.7F));
}

// Another program's scene, and a phone in the hand that has no file.
void test_hand() {
    phone::Camera camera;
    phone::Guest guest;
    phone::Scene scene;
    scene.name = "Blender";
    scene.eye = {0.0F, 150.0F, 0.0F};
    double time = 1.0;
    unsigned said = 0U;
    const auto step = [&] {
        const unsigned now = phone::sync_scene(time += 0.02, scene, camera);
        said |= now;
        if (const int side = camera.wants_picture(); side > 0) {
            assert(side == 1280);
            camera.show(std::vector<std::uint8_t>(96U * 64U * 4U, 200U), 96, 64);
        }
    };
    const std::string path = start(camera);
    assert(guest.join("dmcreader://join/127.0.0.1:" + std::to_string(g_port) + path, true, {}, true));
    assert(soon([&] { return camera.status().state == phone::State::asking; }));
    assert(camera.wants_picture() == 0);  // nothing is shown before it is allowed
    camera.answer(true);
    std::int64_t number = 0;
    std::vector<std::uint8_t> picture;
    assert(soon([&] { step(); picture = guest.picture(&number); return !picture.empty(); }));
    assert(picture.size() > 100U && picture[0] == 0xFFU && picture[1] == 0xD8U && number > 0);
    // The first reading only says how it is held; then right and up.
    said = 0U;
    guest.turn(1.0F, 0.0F, 0.0F);
    guest.turn(1.5F, 0.25F, 0.1F);
    assert(soon([&] { step(); return (said & phone::kCamera) != 0U; }));
    assert(is_about(scene.yaw, -0.5F) && is_about(scene.pitch, 0.25F) && is_about(scene.roll, 0.1F) && is_about(scene.eye.y, 150.0F));
    // Two metres ahead over the ground, as it faces.
    said = 0U;
    guest.step(2.0F, 0.0F, 0.0F);
    assert(soon([&] { step(); return (said & phone::kCamera) != 0U; }));
    assert(is_about(scene.eye.x, 200.0F * std::sin(-0.5F)) && is_about(scene.eye.z, 200.0F * std::cos(-0.5F)) && is_about(scene.eye.y, 150.0F));
    // Two fingers apart: ahead, too. One: the camera turns against it.
    const touch::Finger close[]{{0, 40.0F, 50.0F}, {1, 60.0F, 50.0F}}, wide[]{{0, 20.0F, 50.0F}, {1, 80.0F, 50.0F}}, one[]{{0, 20.0F, 50.0F}}, right[]{{0, 40.0F, 50.0F}};
    const float z = scene.eye.z;
    said = 0U;
    guest.touch(close, 100.0F, 200.0F);
    guest.touch(wide, 100.0F, 200.0F);
    guest.touch({}, 100.0F, 200.0F);
    assert(soon([&] { step(); return (said & phone::kCamera) != 0U; }) && scene.eye.z > z + 50.0F);
    const float yaw = scene.yaw;
    said = 0U;
    guest.touch(one, 100.0F, 200.0F);
    guest.touch(right, 100.0F, 200.0F);
    guest.touch({}, 100.0F, 200.0F);
    assert(soon([&] { step(); return (said & phone::kCamera) != 0U; }) && scene.yaw > yaw + 0.1F);
    // The program's user moves it: the phone goes on from there.
    scene.eye.x = 5000.0F;
    for (int i = 0; i < 40; ++i) { step(); std::this_thread::sleep_for(3ms); }
    said = 0U;
    guest.step(0.0F, 0.0F, 1.0F);
    assert(soon([&] { step(); return (said & phone::kCamera) != 0U; }) && is_about(scene.eye.x, 5000.0F));
    // This side's own buttons are not the other's.
    said = 0U;
    const auto label = [&](std::size_t i) { return guest.tools().items[i].icon; };
    const std::size_t last = guest.tools().items.size() - 1U;
    assert(label(last).starts_with("1"));
    for (const auto& t : guest.tools().items) if (t.id > 127) guest.tool(t.id);
    for (int i = 0; i < 20; ++i) { step(); std::this_thread::sleep_for(3ms); }
    assert(label(last).starts_with("2") && (said & 62U) == 0U);
    // The buttons; the photo comes back once.
    said = 0U;
    for (const char c : {'p', 'n', 'b', 'v', 'f', 'x'}) guest.tool(c);
    assert(soon([&] { step(); return (said & 62U) == 62U; }) && label(last).starts_with("2"));
    scene.recording = scene.playing = true;
    camera.show_photo(std::vector<std::uint8_t>(80U * 80U * 4U, 90U), 80, 80);
    assert(soon([&] { step(); picture = guest.photo(); return !picture.empty(); }) && picture[0] == 0xFFU && guest.photo().empty());
    assert(soon([&] { step(); for (const auto& t : guest.tools().items) if (t.id == 'v') return t.label.starts_with("Stop"); return false; }));
    camera.stop();
    assert(soon([&] { return guest.status().state == phone::State::ended && !guest.looks_through(); }));

    // One session's last picture, and at once another session: it does not wait for the first one's.
    for (int i = 0; i < 4; ++i) {
        const std::string quick = "/s/" + ask("POST", start(camera) + "/join").body;
        camera.answer(true);
        phone::Scene plain;
        (void)phone::sync_scene(time += 0.02, plain, camera);
        assert(ask("POST", quick, "P1\n0 640").body.starts_with("0 0 0\n") && camera.wants_picture() == 640);
        camera.show(std::vector<std::uint8_t>(64U * 64U * 4U, 10U), 64, 64);
        camera.stop();
        // A phone that goes on asking wakes the old server, so that it is gone in no time.
        std::thread([port = g_port] {
            for (int k = 0; k < 10; ++k) {
                if (const Socket s = connect_here(port); s != static_cast<Socket>(-1)) shut(s);
                std::this_thread::sleep_for(1ms);
            }
        }).detach();
    }

    // The browser's fingers turn it about what it looks at, and its page gets the picture.
    phone::Scene still;
    still.reach = 400.0F;
    const std::string mine = "/s/" + ask("POST", start(camera) + "/join").body;
    camera.answer(true);
    (void)phone::sync_scene(time += 0.02, still, camera);
    assert(ask("POST", mine, "P1\n0 640").body.starts_with("0 0 0\n") && camera.wants_picture() == 640);
    camera.show(std::vector<std::uint8_t>(64U * 64U * 4U, 10U), 64, 64);
    const auto got = ask("POST", mine, "P1\n0 640").body;
    assert(got.starts_with("1 0 0\n\xFF\xD8") && ask("POST", mine, "P1\n1 640").body == "1 0 0\n");
    assert(ask("POST", mine, "P1\nx").code == 400 && ask("POST", "/s/" + std::string(32, 'b'), "P1\n0 640").code == 403);
    (void)ask("POST", mine, "400 800\n0 1 1000 1 2000 4000\n");
    for (int i = 1; i < 12; ++i) (void)ask("POST", mine, "400 800\n1 1 " + std::to_string(1000 + i * 16) + " 1 " + std::to_string(2000 + i * 100) + " 4000\n");
    bool moved = false;
    for (int i = 0; i < 20; ++i) moved = (phone::sync_scene(time += 0.02, still, camera) & phone::kCamera) != 0U || moved;
    assert(moved && std::abs(still.yaw) > 0.05F);
    const float x = still.eye.x + std::sin(still.yaw) * std::cos(still.pitch) * 400.0F, ahead = still.eye.z + std::cos(still.yaw) * std::cos(still.pitch) * 400.0F;
    assert(std::abs(x) < 4.0F && is_about(ahead, 400.0F));
    camera.stop();
}

void test_addresses() {
    for (const auto& one : phone::local_addresses())
        assert(one.starts_with("192.168.") || one.starts_with("10.") || one.starts_with("172."));
}

}  // namespace

int main() {
    test_code();
    test_addresses();  // starts the network on Windows
    test_way();
    test_refused_and_late();
    test_reader();
    test_places();
    test_hand();
    std::puts("phone camera ok");
}
