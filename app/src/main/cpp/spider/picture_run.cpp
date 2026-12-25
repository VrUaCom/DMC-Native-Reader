#include "dmcresource/spider/picture_run.h"

#include <algorithm>
#include <cmath>

namespace dmcresource::spider::picture {
namespace {
constexpr float kBetween = 0.25F;
}

Run begin(int view_width, int view_height, bool raw) noexcept {
    const auto plan = camera::plan(camera::Kind::Photo, view_width, view_height);
    Run out;
    out.format = raw ? static_cast<int>(camera::PhotoFormat::Dng) : plan.format;
    out.quality = plan.quality;
    out.shots = std::max(1, plan.burst);
    out.wait = static_cast<float>(std::max(0, plan.timer_seconds));
    return out;
}

bool running(const Run& run) noexcept { return run.taken < run.shots; }

Step advance(Run* run, float seconds) {
    Step out;
    if (run == nullptr || !running(*run)) return out;
    const float before = run->wait;
    run->wait -= std::max(0.0F, seconds);
    if (run->wait <= 0.0F) {
        ++run->taken;
        run->wait = kBetween;
        out.take = true;
        return out;
    }
    // Said when a new second of the timer begins, and at its start.
    const auto left = static_cast<int>(std::ceil(run->wait));
    if (run->taken == 0 && (seconds <= 0.0F || left != static_cast<int>(std::ceil(before)))) out.line = "Picture in " + std::to_string(left);
    return out;
}

std::string_view extension(int format) noexcept {
    switch (static_cast<camera::PhotoFormat>(format)) {
        case camera::PhotoFormat::Jpeg: return ".jpg";
        case camera::PhotoFormat::Webp: return ".webp";
        case camera::PhotoFormat::Dng:
        case camera::PhotoFormat::DngJpeg: return ".dng";
        default: return ".png";
    }
}

std::string file_name(std::string_view name, int number) {
    std::string out{name};
    if (number <= 1) return out;
    const auto slash = out.find_last_of("/\\");
    const auto dot = out.rfind('.');
    const bool ends = dot != std::string::npos && dot > 0U && (slash == std::string::npos || dot > slash + 1U);
    out.insert(ends ? dot : out.size(), "-" + std::to_string(number));
    return out;
}

std::string line(const Run& run, std::string_view saved) {
    return run.shots > 1 ? std::to_string(run.taken) + " of " + std::to_string(run.shots) + ": " + std::string{saved} : std::string{saved};
}

}  // namespace dmcresource::spider::picture
