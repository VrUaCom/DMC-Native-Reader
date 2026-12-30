#pragma once

// The floor of a scene that has no floor of its own (a light file, a stage's
// places): round steps around what stands on it, with its coordinates.

#include <vector>

#include "dmcresource/mesh.h"
#include "dmcresource/view_renderer.h"

namespace dmcresource {

struct SceneGrid final {
    float x0{}, x1{}, z0{}, z1{}, floor{}, step{100.0F};
};
[[nodiscard]] SceneGrid grid_around(const Vec3& low, const Vec3& high, float floor) noexcept;
// Its lines, and X and Z written along two edges.
// The multiples of `step` from `low` to `high`, at most 64: whatever a damaged
// file says, they end.
[[nodiscard]] std::vector<float> grid_lines(float low, float high, float step);
void draw_grid(const SceneGrid& grid, std::vector<OverlayLine>& lines, std::vector<OverlayLabel>& numbers);

}  // namespace dmcresource
