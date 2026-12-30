#pragma once

// A phone as the camera of what is open here (v2.0 V2-05). The Reader shows a
// QR code; a phone in the same local network scans it with its own camera and
// gets one page to put fingers on; the fingers move this view through the same
// recogniser a touch screen uses (touch.h). Nothing is installed on the phone.
//
// What the phone can do is all in `Command`: fingers, reset, end. No file, no
// name of a file and no picture of the view is ever sent to it.
//
//   waiting    the code is on the screen, for two minutes, for one phone
//   asking     a phone opened it: the user here allows it or not
//   connected  its fingers move the view
//   silent     nothing heard for some seconds: the view is let go, the same
//              phone may come back
//   ended      by either side, refused, too late; the line says which
//
// It listens on one address of a private network only, and only between
// start() and the end. The page travels as plain HTTP: whoever can read the
// local network's traffic could read the key and move the camera, no more.

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "dmcresource/spider/stage_actions.h"
#include "dmcresource/spider/touch.h"

namespace dmcresource::spider::phone {

enum class State : int { off = 0, waiting = 1, asking = 2, connected = 3, silent = 4, ended = 5 };

struct Status final {
    State state{State::off};
    std::string line;       // what is happening, for the window
    std::string address;    // what the code says, while it waits; never log it
    std::string phone;      // the phone's own address in the network
    int seconds_left{};     // of the waiting or of the session
    int addresses{};        // this device's addresses to choose from
};

// The window's buttons.
enum class Button : int { new_code = 1, next_address = 2, allow = 3, refuse = 4, end = 5 };

struct Limits final {
    std::chrono::milliseconds waiting{std::chrono::minutes{2}};
    std::chrono::milliseconds session{std::chrono::minutes{60}};
    std::chrono::milliseconds silence{std::chrono::seconds{3}};      // then the view is let go
    std::chrono::milliseconds lost{std::chrono::seconds{60}};        // then the session ends
};

// This device's addresses in private networks (10/8, 172.16/12, 192.168/16),
// the likeliest first.
[[nodiscard]] std::vector<std::string> local_addresses();

class Camera final {
public:
    Camera();
    ~Camera();
    Camera(const Camera&) = delete;
    Camera& operator=(const Camera&) = delete;

    // Listens on address `which` of local_addresses() (or on `only`, for
    // tests) and makes a new code. False: status() says why.
    bool start(int which = 0, const Limits& limits = {}, const std::string& only = {});
    void answer(bool allow);
    void stop();
    [[nodiscard]] Status status();

    // The window: what to say and the buttons that fit it now, asked for again
    // about twice a second while it is open; `code` is the picture above them
    // (RGBA, empty when there is none to show).
    [[nodiscard]] actions::Menu menu();
    void press(int id);
    [[nodiscard]] std::vector<std::uint8_t> code(int scale, int* pixels);

    // The phone's fingers since the last call onto `view`. True: draw it.
    // `seconds`: any clock that runs on.
    bool tick(double seconds, bool room_shown, const touch::Host& host, touch::View* view);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    int address_{};
};

// The one the shells share.
[[nodiscard]] Camera& shared();

}  // namespace dmcresource::spider::phone
