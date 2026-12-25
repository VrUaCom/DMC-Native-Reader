#include "dmcresource/scene_grid.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

namespace dmcresource {
namespace {
std::string number(double v) {
    char text[32];
    std::snprintf(text, sizeof text, "%.6g", std::fabs(v) < 1.0e-9 ? 0.0 : v);
    return text;
}
}  // namespace

SceneGrid grid_around(const Vec3& low, const Vec3& high, float floor) noexcept {
    SceneGrid out;
    out.floor = floor;
    for (int i = 0; std::max(high.x - low.x, high.z - low.z) / out.step > 14.0F && i < 40; ++i) out.step *= i % 2 == 0 ? 5.0F : 2.0F;
    out.x0 = std::floor(low.x / out.step) * out.step;
    out.x1 = std::ceil(high.x / out.step) * out.step;
    out.z0 = std::floor(low.z / out.step) * out.step;
    out.z1 = std::ceil(high.z / out.step) * out.step;
    return out;
}

void draw_grid(const SceneGrid& grid, std::vector<OverlayLine>& lines, std::vector<OverlayLabel>& numbers) {
    constexpr std::array<std::uint8_t, 3> kGrid{70U, 74U, 88U}, kText{150U, 156U, 170U};
    const float step = grid.step, x0 = grid.x0, x1 = grid.x1, z0 = grid.z0, z1 = grid.z1, floor = grid.floor;
    // Every second number where there are many, and one at the corner.
    const int every = std::max(x1 - x0, z1 - z0) / step > 7.5F ? 2 : 1;
    int at = 0;
    for (float x = x0; x <= x1 + step * 0.5F; x += step, ++at) {
        lines.push_back({{x, floor, z0}, {x, floor, z1}, kGrid, 1U});
        if (at % every == 0) numbers.push_back({{x, floor, z1}, (x == x0 ? "X " : "") + number(static_cast<double>(x)), kText, false});
    }
    at = 0;
    for (float z = z0; z <= z1 + step * 0.5F; z += step, ++at) {
        lines.push_back({{x0, floor, z}, {x1, floor, z}, kGrid, 1U});
        if (at % every == 0 && z < z1 - step * 0.5F) numbers.push_back({{x0, floor, z}, (z == z0 ? "Z " : "") + number(static_cast<double>(z)), kText, false});
    }
}

}  // namespace dmcresource
