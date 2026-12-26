#pragma once

// The same file flat or in space. A stage, its collision, its lights and its
// places have a plan: seen straight from above, X to the right and Z down,
// with a grid of the stage's units. The button switches between the two.

#include <string>

namespace dmcresource {
struct Session;
}

namespace dmcresource::flat_view {

[[nodiscard]] bool available(const Session* session) noexcept;
// Flat now.
[[nodiscard]] bool on(const Session* session) noexcept;
// Switches; the line to show. The shell then shows the session anew: flat it
// is a picture, in space a scene.
[[nodiscard]] std::string toggle(Session* session);

}  // namespace dmcresource::flat_view
