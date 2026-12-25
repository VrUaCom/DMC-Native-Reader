#pragma once

// The buttons that switch something of the view on and off (wireframe, bones,
// shadows, bounds, normals, the stage's collision): one step for every shell,
// with the line to show. What is on is in the render flags themselves.

#include <cstdint>
#include <string>

#include "dmcresource/spider/tool_bar.h"
#include "dmcresource/view_renderer.h"

namespace dmcresource::spider {

// The render flag a tool switches; 0: it is no such button.
[[nodiscard]] RenderFlags switched_flag(Tool tool) noexcept;
// Presses the button: `flags` changes and the line comes back. A button this
// file does not have changes nothing and says nothing. The base room's
// collision brings the room itself with it (RenderFlag::Room).
[[nodiscard]] std::string press_switch(const Session* session, Tool tool, RenderFlags* flags);

}  // namespace dmcresource::spider
