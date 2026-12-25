#pragma once

// Taking pictures as the photo camera's settings say: the self-timer's count,
// a burst a quarter second apart, the files' endings and names, and the lines
// to show. A shell says how much time has passed and takes the picture.

#include <string>
#include <string_view>

#include "dmcresource/spider/camera.h"

namespace dmcresource::spider::picture {

struct Run final {
    int format{};   // camera::PhotoFormat
    int quality{};
    int shots{};    // of the burst; 0: nothing to take
    int taken{};
    float wait{};   // seconds to the next one
};

// `raw`: a RAW picture whatever the settings' format is.
[[nodiscard]] Run begin(int view_width, int view_height, bool raw) noexcept;
[[nodiscard]] bool running(const Run& run) noexcept;

struct Step final {
    bool take{};       // now, as picture number run.taken
    std::string line;  // the timer's count, when it changes
};
[[nodiscard]] Step advance(Run* run, float seconds);

// ".png", ".jpg", ".webp" or ".dng" (RAW + JPEG has its .jpg beside it).
[[nodiscard]] std::string_view extension(int format) noexcept;
// The file of picture `number`: the first keeps the name, then name-2, name-3.
[[nodiscard]] std::string file_name(std::string_view name, int number);
// The shell's line of a saved picture, with its place in the burst.
[[nodiscard]] std::string line(const Run& run, std::string_view saved);

}  // namespace dmcresource::spider::picture
