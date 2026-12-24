#include "dmcresource/spider/film_sound.h"

#include <algorithm>
#include <cmath>

#include "dmcresource/demo_session.h"

namespace dmcresource::spider {
namespace {

std::int16_t mixed(std::int16_t under, double over) noexcept {
    return static_cast<std::int16_t>(std::clamp(std::lround(static_cast<double>(under) + over), -32768L, 32767L));
}

}  // namespace

void FilmSound::play(std::span<const std::int16_t> samples, std::uint32_t sample_rate) {
    one_.assign(samples.begin(), sample_rate == 0U ? samples.begin() : samples.end());
    one_at_ = 0.0;
    one_step_ = static_cast<double>(sample_rate) / rate;
}

void FilmSound::read(const Session* session, float frame, bool playing, std::span<std::int16_t> out) {
    std::ranges::fill(out, std::int16_t{0});
    const std::size_t count = out.size() / channels;
    if (count == 0U) return;

    const auto format = playing && std::isfinite(frame) ? demo::audio_format(session) : std::nullopt;
    if (format && format->sample_rate != 0U && format->channels != 0U) {
        // The stream runs on by itself, without clicks; only a jump of the
        // picture (another cut, a loop, a slow computer) moves it.
        const double source = format->sample_rate, step = source / rate;
        const double target = static_cast<double>(demo::audio_position(session, frame));
        if (!running_ || std::abs(cursor_ - target) > source * 0.12) cursor_ = std::max(0.0, target);
        running_ = true;
        const auto first = static_cast<std::int64_t>(cursor_);
        const auto wanted = static_cast<std::size_t>(cursor_ - static_cast<double>(first) + static_cast<double>(count) * step) + 2U;
        const auto samples = demo::audio_read(session, first, wanted);
        const std::size_t wide = format->channels, have = samples.size() / wide;
        for (std::size_t i = 0; i < count; ++i) {
            const double at = cursor_ - static_cast<double>(first) + static_cast<double>(i) * step;
            const auto k = static_cast<std::size_t>(at);
            if (k >= have) break;
            for (std::size_t c = 0; c < channels; ++c) {
                const std::size_t from = std::min(c, wide - 1U);
                const double a = samples[k * wide + from], b = k + 1U < have ? samples[(k + 1U) * wide + from] : 0.0;
                out[i * channels + c] = mixed(0, a + (b - a) * (at - static_cast<double>(k)));
            }
        }
        cursor_ += static_cast<double>(count) * step;
    } else {
        running_ = false;
    }

    for (std::size_t i = 0; i < count && !one_.empty(); ++i, one_at_ += one_step_) {
        const auto k = static_cast<std::size_t>(one_at_);
        if (k >= one_.size()) {
            one_.clear();
            break;
        }
        const double a = one_[k], b = k + 1U < one_.size() ? one_[k + 1U] : 0.0;
        const double value = a + (b - a) * (one_at_ - static_cast<double>(k));
        for (std::size_t c = 0; c < channels; ++c) out[i * channels + c] = mixed(out[i * channels + c], value);
    }
}

}  // namespace dmcresource::spider
