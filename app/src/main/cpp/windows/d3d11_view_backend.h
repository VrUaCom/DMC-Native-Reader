#pragma once

namespace dmcviewer {

// Registers the Direct3D 11 renderer for render_view (Windows). It starts on
// its first frame; where there is no Direct3D 11 the core draws in software.
// `emulated`: take Microsoft's software chip (WARP) too, for tests.
void install_d3d11_view_backend(bool emulated);

}  // namespace dmcviewer
