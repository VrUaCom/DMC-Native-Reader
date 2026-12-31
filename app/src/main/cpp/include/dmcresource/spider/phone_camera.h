#pragma once

// A phone as the camera of what is open here (v2.0 V2-05). The Reader shows a
// QR code; a phone in the same local network scans it with its own camera and
// gets one page to put fingers on; the fingers move this view through the same
// recogniser a touch screen uses (touch.h). Nothing is installed on the phone.
//
// What the browser can do: fingers, reset, the motion's play and step, end. It
// sees the view, too.
//
// The same code opens the Reader on the phone, too: the phone in the hand,
// walking and turning, is the camera (shared_scene.h). It needs no file: it shows
// the picture this side draws, and can take a photo or start the recording. Or,
// when the user there wants it, it draws the same scene itself from its own copy
// of the file; what is picked on either then plays on both. No file is ever sent:
// pictures of the view, the open file's name and numbers of its motion are.
//
// The side with the scene need not be a Reader's view: a program with a scene
// of its own (Blender) hands its camera to sync_scene() and its pictures to
// show().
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
// local network's traffic could see the pictures, read the key and move the
// camera, no more.

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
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
                          hand = 6, fingers = 7,    // on the phone's Reader; the shell turns its sensors on or off
                          own = 8, through = 9 };   // there: the scene from its own file, or the other side's picture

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
struct Scene;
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

    // The phone's buttons since the last call: 'p' play or stop, 'n' and 'b' the
    // next motion and the one before, 'f' take a photo, 'v' record or stop.
    [[nodiscard]] std::string presses();

    // Pictures for the phone, RGBA. The longest side it wants of a new one now;
    // 0: none (nobody looks, or the last one is still on its way).
    [[nodiscard]] int wants_picture(double seconds);
    void show(std::vector<std::uint8_t> rgba, int width, int height);
    // The photo it asked for.
    void show_photo(std::span<const std::uint8_t> rgba, int width, int height);
    void tell(bool playing, bool recording);
    struct Impl;

private:
    friend Changed sync(double, Here&, Camera&, Guest&);
    friend unsigned sync_scene(double, Scene&, Camera&);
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

    // Looking through the other side's camera: its picture fills the screen, and
    // the sensors and fingers of this device move that camera.
    [[nodiscard]] bool looks_through();
    // The newest picture as JPEG when it is newer than `*number`, else empty.
    [[nodiscard]] std::vector<std::uint8_t> picture(std::int64_t* number);
    // A photo taken over there, once.
    [[nodiscard]] std::vector<std::uint8_t> photo();
    // The device's heading (to the right), elevation and roll, radians; from the
    // second reading on it turns the camera.
    void turn(float heading, float elevation, float roll);
    void rest();                                         // the sensors stopped: the next reading is a first one
    void step(float forward, float right, float up);     // metres walked, as the device faces
    // Every finger on the glass now (none: lifted), on a surface of that size.
    // One turns the camera, two move it; apart and together: ahead and back.
    void touch(std::span<const touch::Finger> fingers, float width, float height);
    // The buttons over the picture, and one pressed.
    [[nodiscard]] actions::Menu tools();
    void tool(int id);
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
    bool recording{};
    playback::Clock* clock{};
    touch::View* view{};
    touch::Host host;
};
struct Changed final {
    bool view{};                      // draw it
    bool flying{};                    // the camera stands at its own eye now (camera_control.h)
    bool motion{};                    // another motion was loaded: the clock is its
    bool clock{};                     // the clock stands elsewhere, or plays, or stopped
    bool record{};                    // the phone's button: start the recording, or end it
    std::string open;                 // find this file and open it
    int look{-1};                     // show this look
    std::string say;                  // a line for the user
};
// With every frame from the start of a session to its end; no session lock held.
[[nodiscard]] Changed sync(double seconds, Here& here, Camera& host = shared(), Guest& guest = phone::guest());

// ---- A program with a scene of its own ---------------------------------------

// Its camera in the Reader's terms: right-handed, Y up, a unit is a centimetre;
// yaw 0 looks along +Z, the lens is as the Reader's (zoom_of, lens_of).
struct Scene final {
    std::string name;                 // what the phone reads
    Vec3 eye{};
    float yaw{}, pitch{}, roll{}, zoom{1.0F};
    float reach{300.0F};              // how far away what it looks at is: fingers turn about it
    bool playing{}, recording{};
};
enum Moved : unsigned { kCamera = 1U, kPlay = 2U, kNext = 4U, kBefore = 8U, kPhoto = 16U, kRecord = 32U };
// With every step of the program: the phone's moves onto `scene`, its buttons
// as bits. Without a phone nothing changes.
[[nodiscard]] unsigned sync_scene(double seconds, Scene& scene, Camera& host = shared());

// Tangent of half the angle over the picture's shorter side, and back.
[[nodiscard]] float lens_of(float zoom) noexcept;
[[nodiscard]] float zoom_of(float half_tangent) noexcept;
// The camera's place as 16 numbers, columns: right, up, back, eye (Blender's
// own axes: Z up, metres, times `scale`), and back again.
void matrix_of(const Scene& scene, float scale, std::span<float, 16> out) noexcept;
void place_of(std::span<const float, 16> matrix, float scale, Scene* scene) noexcept;

// The archive's motions, remembered as chosen (Session::chosen_motion).
motion::MotionLoadReport load_motion(Session* session, std::size_t index) noexcept;
motion::MotionLoadReport load_scripted(Session* session, std::size_t script, std::size_t index) noexcept;

}  // namespace dmcresource::spider::phone
