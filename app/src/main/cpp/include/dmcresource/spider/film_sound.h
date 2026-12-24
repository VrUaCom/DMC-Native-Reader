#pragma once

// The sound of a recorded film, as one stream every shell writes into its
// file: the cutscene's mix while it plays, in step with the picture, and over
// it the sound the user started (a file's or a room's). Silence otherwise.

#include <cstdint>
#include <span>
#include <vector>

namespace dmcresource {
struct Session;
}

namespace dmcresource::spider {

class FilmSound final {
public:
    static constexpr int rate = 48000;
    static constexpr int channels = 2;

    // A sound begins now in the film, in place of the one before. Mono, 16 bits.
    void play(std::span<const std::int16_t> samples, std::uint32_t sample_rate);
    void stop() { one_.clear(); }
    // The film's next `out.size() / 2` sample frames, interleaved. `frame`: the
    // motion frame on screen (60 a second), `playing`: it moves.
    void read(const Session* session, float frame, bool playing, std::span<std::int16_t> out);

private:
    std::vector<std::int16_t> one_;
    double one_at_{}, one_step_{};
    double cursor_{};
    bool running_{};
};

}  // namespace dmcresource::spider
