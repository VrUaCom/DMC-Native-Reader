#pragma once

// A QR code (ISO/IEC 18004, model 2) of a short text: byte mode, error
// correction M, versions 1..6 (up to 106 bytes), which is what a local
// address with its key needs.

#include <cstdint>
#include <string_view>
#include <vector>

namespace dmcresource::spider::qr {

struct Code final {
    int side{};                          // modules; 0: the text does not fit
    std::vector<std::uint8_t> dark;      // side * side, 1 dark
    [[nodiscard]] bool at(int x, int y) const noexcept {
        return x >= 0 && y >= 0 && x < side && y < side && dark[static_cast<std::size_t>(y * side + x)] != 0U;
    }
};

[[nodiscard]] Code encode(std::string_view text);

// RGBA, dark on white, `scale` pixels per module, with the quiet zone of four
// modules a camera needs: (side + 8) * scale pixels each way.
[[nodiscard]] std::vector<std::uint8_t> picture(const Code& code, int scale, int* pixels);

}  // namespace dmcresource::spider::qr
