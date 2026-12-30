// The phone camera: the code, the way from a scan to moving the view, and who
// may not. A plain socket stands for the phone's browser.

#include <cassert>
#include <chrono>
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

Socket connect_here() {
    const Socket s = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_port = htons(static_cast<unsigned short>(g_port));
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
    std::puts("phone camera ok");
}
