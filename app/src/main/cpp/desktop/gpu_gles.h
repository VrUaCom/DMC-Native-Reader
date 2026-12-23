#pragma once

namespace dmc_desktop {

// Draws the view with the graphics chip, by the renderer Android uses
// (android/gles_view_backend.cpp, OpenGL ES 3 through EGL). Pictures come back
// as pixels, so the panels and overlays lie over them as before.
//
// Without OpenGL ES 3, or where it is itself emulated on the CPU (llvmpipe),
// nothing is installed and the core's software rasteriser goes on drawing.
// DMC_READER_GPU=0 keeps the rasteriser, DMC_READER_GPU=1 takes an emulated
// chip too (tests). True: the chip draws, unless Settings say otherwise.
bool install_gpu();

}  // namespace dmc_desktop
