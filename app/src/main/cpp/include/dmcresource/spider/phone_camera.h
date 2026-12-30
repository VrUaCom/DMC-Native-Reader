#pragma once

// A phone as the camera of what is open here (v2.0 V2-05). The Reader shows a
// QR code; a phone in the same local network scans it with its own camera and
// gets one page to put fingers on; the fingers move this view through the same
// recogniser a touch screen uses (touch.h). Nothing is installed on the phone.
//
// What the browser can do: fingers, reset, the motion's play and step, end. No
// file, no name of a file and no picture of the view is ever sent to it.
//
// The same code opens the Reader on the phone, too. Then the two show one scene
// (shared_scene.h): the phone in the hand, walking and turning, is the camera
// of both, and what is picked on either plays on both. For that the open file's
// name and numbers of its motion go to the phone's Reader; the file does not,
// each opens its own.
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
#include <string_view>
#include <vector>

#include "dmcresource/motion/motion_player.h"
#include "dmcresource/spider/playback.h"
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
enum class Button : int { new_code = 1, next_address = 2, allow = 3, refuse = 4, end = 5,
                          hand = 6, fingers = 7 };  // on the phone's Reader; the shell turns its sensors on or off

struct Limits final {
    std::chrono::milliseconds waiting{std::chrono::minutes{2}};
    std::chrono::milliseconds session{std::chrono::minutes{60}};
    std::chrono::milliseconds silence{std::chrono::seconds{3}};      // then the view is let go
    std::chrono::milliseconds lost{std::chrono::seconds{60}};        // then the session ends
};

// This device's addresses in private networks (10/8, 172.16/12, 192.168/16),
// the likeliest first.
[[nodiscard]] std::vector<std::string> local_addresses();

struct Here;
struct Changed;
class Guest;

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

    // The page's buttons since the last call: 'p' play or stop, 'n' and 'b' the
    // next motion and the one before.
    [[nodiscard]] std::string presses();
    struct Impl;

private:
    friend Changed sync(double, Here&, Camera&, Guest&);
    std::unique_ptr<Impl> impl_;
    int address_{};
};

// The one the shells share.
[[nodiscard]] Camera& shared();

// ---- The Reader on the phone -------------------------------------------------

// "dmcreader://join/192.168.1.20:5000/k/..." (the page's link) or the code's own
// address. A private network's address only, unless `anywhere` (tests).
struct Invitation final { std::string host; int port{}; std::string path; };
[[nodiscard]] bool read_invitation(std::string_view link, Invitation* out, bool anywhere = false);

class Guest final {
public:
    Guest();
    ~Guest();
    Guest(const Guest&) = delete;
    Guest& operator=(const Guest&) = delete;
    // `hand`: this device can follow its own steps and turns.
    bool join(std::string_view link, bool hand, const Limits& limits = {}, bool anywhere = false);
    void leave();
    void press(int id);
    [[nodiscard]] Status status();
    [[nodiscard]] actions::Menu menu();
    struct Impl;

private:
    friend Changed sync(double, Here&, Camera&, Guest&);
    std::unique_ptr<Impl> impl_;
};
[[nodiscard]] Guest& guest();

// ---- For the shells: whichever of the two is on ------------------------------

[[nodiscard]] Status state_now();
[[nodiscard]] actions::Menu menu_now();
void press_now(int id);

// What the shell shows; `clock` and `view` are changed.
struct Here final {
    Session* session{};
    std::string file;                 // the opened archive's name, "" while something inside it is shown
    int look{};
    int width{}, height{};
    std::uint32_t render_flags{};
    bool room_shown{};
    playback::Clock* clock{};
    touch::View* view{};
    touch::Host host;
};
struct Changed final {
    bool view{};                      // draw it
    bool flying{};                    // the camera stands at its own eye now (camera_control.h)
    bool motion{};                    // another motion was loaded: the clock is its
    bool clock{};                     // the clock stands elsewhere, or plays, or stopped
    std::string open;                 // find this file and open it
    int look{-1};                     // show this look
    std::string say;                  // a line for the user
};
// With every frame from the start of a session to its end; no session lock held.
[[nodiscard]] Changed sync(double seconds, Here& here, Camera& host = shared(), Guest& guest = phone::guest());

// The archive's motions, remembered as chosen (Session::chosen_motion).
motion::MotionLoadReport load_motion(Session* session, std::size_t index) noexcept;
motion::MotionLoadReport load_scripted(Session* session, std::size_t script, std::size_t index) noexcept;

}  // namespace dmcresource::spider::phone
