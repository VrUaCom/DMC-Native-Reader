#pragma once

// The files the photo camera writes where the system brings no encoder: a
// JPEG or WebP picture and a film of JPEG pictures (Motion JPEG in AVI with PCM sound,
// which every player and editor reads). Pictures are RGBA, 8 bits, tight rows.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <vector>

namespace dmcresource::spider {

// Baseline JPEG, quality 1..100; full colour resolution from 90 up, else
// halved both ways. Empty: no such picture.
[[nodiscard]] std::vector<std::uint8_t> encode_jpeg(std::span<const std::uint8_t> rgba, int width, int height, int quality);

// Lossless WebP (webp_file.cpp). Empty: no such picture, or a side over 16383.
[[nodiscard]] std::vector<std::uint8_t> encode_webp(std::span<const std::uint8_t> rgba, int width, int height);

class JpegFilm final {
public:
    // AVI counts its bytes in 32 bits, and old readers with a sign.
    static constexpr std::uint64_t max_bytes = 2'000'000'000U;

    // With sound: stereo, 48 kHz (film_sound.h), given to add_sound.
    bool begin(const std::filesystem::path& path, int width, int height, int fps, bool sound = false);
    // False: it could not be written, or the file is full; finish() still
    // leaves a film of the frames before.
    bool add(std::span<const std::uint8_t> rgba, int quality);
    bool add_sound(std::span<const std::int16_t> stereo);
    bool finish();
    [[nodiscard]] int frames() const noexcept { return frames_; }

private:
    struct Entry final { std::uint32_t offset{}, size{}; bool sound{}; };
    bool chunk(const char* name, std::span<const std::uint8_t> data, bool sound);
    void header();
    std::ofstream out_;
    std::vector<Entry> index_;
    std::uint64_t bytes_{};
    std::uint32_t largest_{};
    std::uint32_t sound_frames_{};
    int width_{}, height_{}, fps_{}, frames_{};
    bool sound_{};
};

}  // namespace dmcresource::spider
