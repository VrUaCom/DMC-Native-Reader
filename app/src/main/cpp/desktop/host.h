// What the shared desktop shell (app.cpp) needs from a platform: a window it
// can put pixels in, input, file dialogs, sound output and a folder for its
// settings. X11 (Linux) and Win32 implement it; the headless host drives the
// same shell in tests. Nothing here knows a DMC format.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace dmc_desktop {

namespace fs = std::filesystem;

// A letter or digit is its lower-case ASCII code; the rest are named.
enum Key : int {
    kKeyNone = 0,
    kKeyBackspace = 8,
    kKeyTab = 9,
    kKeyEnter = 13,
    kKeyEscape = 27,
    kKeySpace = 32,
    kKeyLeft = 256,
    kKeyRight,
    kKeyUp,
    kKeyDown,
    kKeyPageUp,
    kKeyPageDown,
    kKeyF11,
};

enum class MouseButton { Left, Middle, Right };

// Fills up to `frames` interleaved 16-bit frames; returns the frames written,
// 0 at the end. Called on the host's sound thread.
using AudioSource = std::function<std::size_t(std::int16_t* out, std::size_t frames)>;

enum class DialogResult { Chosen, Cancelled, Unavailable };

class Host {
public:
    virtual ~Host() = default;

    virtual void set_title(const std::string& utf8) = 0;
    // width * height pixels, 0x00RRGGBB, rows top down.
    virtual void present(const std::uint32_t* pixels, int width, int height) = 0;
    virtual void toggle_fullscreen() = 0;
    virtual void quit() = 0;

    // Unavailable: the platform has no dialog here, the shell shows its own list.
    virtual DialogResult open_files(const std::string& title, bool many, std::vector<fs::path>* out) = 0;
    virtual DialogResult save_file(const std::string& title, const std::string& name, fs::path* out) = 0;
    virtual DialogResult pick_folder(const std::string& title, fs::path* out) = 0;

    // Replaces whatever plays. False when the machine has no way to play it.
    virtual bool play(std::uint32_t rate, std::uint32_t channels, AudioSource source) = 0;
    // Returns only once `source` is no longer called.
    virtual void stop_audio() = 0;

    virtual fs::path config_dir() = 0;    // settings
    virtual fs::path data_dir() = 0;      // the crash note
    virtual fs::path pictures_dir() = 0;  // where a picture goes without a dialog
    virtual const char* platform_name() const = 0;
    // The view may be drawn on a thread of its own: this window goes on
    // calling App::tick, and a frame that took long comes with a later one.
    virtual bool draws_aside() const { return false; }
};

inline std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}
inline fs::path from_utf8(const std::string& text) {
    return fs::path{std::u8string{reinterpret_cast<const char8_t*>(text.data()), text.size()}};
}

}  // namespace dmc_desktop
