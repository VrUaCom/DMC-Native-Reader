#pragma once

// The files the photo camera writes where the system brings no encoder: a
// JPEG picture and a film of JPEG pictures (Motion JPEG in AVI, which every
// player and editor reads). Pictures are RGBA, 8 bits, tight rows.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <vector>

namespace dmcresource::spider {

// Baseline JPEG, quality 1..100; full colour resolution from 90 up, else
// halved both ways. Empty: no such picture.
[[nodiscard]] std::vector<std::uint8_t> encode_jpeg(std::span<const std::uint8_t> rgba, int width, int height, int quality);

class JpegFilm final {
public:
    // AVI counts its bytes in 32 bits, and old readers with a sign.
    static constexpr std::uint64_t max_bytes = 2'000'000'000U;

    bool begin(const std::filesystem::path& path, int width, int height, int fps);
    // False: it could not be written, or the file is full; finish() still
    // leaves a film of the frames before.
    bool add(std::span<const std::uint8_t> rgba, int quality);
    bool finish();
    [[nodiscard]] int frames() const noexcept { return static_cast<int>(index_.size()); }

private:
    struct Entry final { std::uint32_t offset{}, size{}; };
    void header();
    std::ofstream out_;
    std::vector<Entry> index_;
    std::uint64_t bytes_{};
    std::uint32_t largest_{};
    int width_{}, height_{}, fps_{};
};

}  // namespace dmcresource::spider
