// The JPEG picture and the film the shells without an encoder write.
#include "dmcresource/spider/camera_files.h"

#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <iterator>
#include <string>

using namespace dmcresource::spider;

int main(int argc, char** argv) {
    const std::filesystem::path root = argc > 1 ? std::filesystem::path{argv[1]} : std::filesystem::temp_directory_path() / "dmc_camera_files_test";
    std::filesystem::create_directories(root);
    const auto picture = [](int w, int h, int shift) {
        std::vector<std::uint8_t> out;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                out.insert(out.end(), {static_cast<std::uint8_t>((x + shift) * 255 / (w + 10)), static_cast<std::uint8_t>(y * 255 / h),
                                       static_cast<std::uint8_t>((x / 16 + y / 16) % 2 * 200), 255});
        return out;
    };
    assert(encode_jpeg({}, 8, 8, 90).empty() && encode_jpeg(picture(8, 8, 0), 0, 8, 90).empty());
    std::size_t before = 0;
    for (const int quality : {30, 75, 89, 90, 100}) {
        // 101 x 67: sides that fill no block.
        const auto jpeg = encode_jpeg(picture(101, 67, 0), 101, 67, quality);
        assert(jpeg.size() > before && jpeg[0] == 0xFF && jpeg[1] == 0xD8 && jpeg[jpeg.size() - 2U] == 0xFF && jpeg.back() == 0xD9);
        before = jpeg.size();
        std::ofstream(root / ("q" + std::to_string(quality) + ".jpg"), std::ios::binary)
            .write(reinterpret_cast<const char*>(jpeg.data()), static_cast<std::streamsize>(jpeg.size()));
    }
    // Lossless WebP: a reader must give back the .rgba beside each file.
    assert(encode_webp({}, 8, 8).empty() && encode_webp(picture(8, 8, 0), 16384, 1).empty());
    for (const auto& [w, h] : {std::pair{1, 1}, {2, 3}, {101, 67}, {640, 360}}) {
        auto rgba = picture(w, h, 0);
        for (std::size_t i = 0; w == 101 && i < rgba.size(); ++i)  // noise, with holes in it
            rgba[i] = static_cast<std::uint8_t>(i * 2654435761U >> 13U ^ i >> 3U);
        const auto webp = encode_webp(rgba, w, h);
        std::uint32_t size = 0;
        std::memcpy(&size, webp.data() + 4, 4);
        assert(webp.size() % 2U == 0U && size + 8U == webp.size() && webp[20] == 0x2F);
        const std::string name = "w" + std::to_string(w);
        std::ofstream(root / (name + ".webp"), std::ios::binary).write(reinterpret_cast<const char*>(webp.data()), static_cast<std::streamsize>(webp.size()));
        std::ofstream(root / (name + ".rgba"), std::ios::binary).write(reinterpret_cast<const char*>(rgba.data()), static_cast<std::streamsize>(rgba.size()));
    }
    JpegFilm film;
    assert(!film.add(picture(8, 8, 0), 90) && !film.finish());
    assert(film.begin(root / "film.avi", 160, 90, 25));
    for (int i = 0; i < 10; ++i) assert(film.add(picture(160, 90, i), 85));
    assert(film.frames() == 10 && film.finish());
    std::ifstream in(root / "film.avi", std::ios::binary);
    const std::string all{std::istreambuf_iterator<char>(in), {}};
    std::uint32_t riff = 0, offset = 0;
    std::memcpy(&riff, all.data() + 4, 4);
    assert(all.starts_with("RIFF") && riff + 8U == all.size());
    const std::size_t index = all.rfind("idx1"), movi = all.find("movi");
    assert(index != std::string::npos && all.size() == index + 8U + 160U);
    for (std::size_t i = 0; i < 10; ++i) {  // each entry points at its frame
        std::memcpy(&offset, all.data() + index + 8U + i * 16U + 8U, 4);
        assert(all.compare(movi + offset, 4, "00dc") == 0 && static_cast<std::uint8_t>(all[movi + offset + 8U]) == 0xFF);
    }
    // With a second of a 440 Hz tone, a share a frame.
    assert(film.begin(root / "sound.avi", 160, 90, 25, true) && !film.add_sound({}));
    for (int i = 0; i < 25; ++i) {
        std::vector<std::int16_t> tone;
        for (int n = i * 1920; n < (i + 1) * 1920; ++n) tone.insert(tone.end(), 2U, static_cast<std::int16_t>(8000.0 * std::sin(n * 440.0 * 6.283185307 / 48000.0)));
        assert(film.add(picture(160, 90, i), 85) && film.add_sound(tone));
    }
    assert(film.frames() == 25 && film.finish());
    std::ifstream heard(root / "sound.avi", std::ios::binary);
    const std::string both{std::istreambuf_iterator<char>(heard), {}};
    std::memcpy(&riff, both.data() + 4, 4);
    assert(riff + 8U == both.size() && both.find("auds") != std::string::npos);

    std::cout << "camera files: ok\n";
}
