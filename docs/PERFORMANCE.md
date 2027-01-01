# Performance: where a frame's time goes, and the plan

## What a frame does now (GPU renderer)

1. The render thread takes the session lock and poses the motion (cloth,
   cutscene).
2. `prepare_view`: the camera, the presentation mesh, effects, the room.
3. `build_gpu_frame`: the model's geometry is written down every frame (the
   room is cached on the GPU).
4. GLES draws into an offscreen framebuffer (MSAA resolved).
5. `glReadPixels` reads the whole frame back. The CPU waits for the GPU here.
6. The CPU draws the lines, markers and labels into the picture. In camera
   mode, the photo camera develops it (lens, polarizer, colour, noise).
7. The pixels are copied to a Java buffer, then into a Bitmap, and Android
   uploads that Bitmap to the GPU again to show it.

The picture goes GPU → CPU → GPU every frame.

## Measuring (v109)

The core's frame profile (`frame_profile.h`) times every stage: pose,
prepare, GPU build, GPU draw (submitting), read back (the GPU finishing plus
the read), CPU raster, overlays, camera, copy out. The benchmark
(Diagnostics → Benchmark) prints the average per frame under its numbers, and
it now measures the frame the view draws, the camera's included. Run it on
the phone and the stages say what to do first.

## Done in v109

- The photo camera's passes run on every core: the curves and colour pass,
  the lens pass, sharpening (the polarizer and the depth of field already
  did).
  - The lens pass shares its bilinear taps between channels (one sample a
    pixel without fringing).
  - Sharpening is fixed point.
  - The polarizer's sines come from row and column tables (the light's angle
    is a row part plus a column part).
  - On a 4-core desktop a 1080p frame with style, vignetting, noise at ISO
    12800, sharpening, distortion, fringing and the polarizer takes 69 ms
    instead of 212 ms.
- The GPU read back no longer makes a pass over every pixel to set alpha.
  Alpha is cleared to 1 and masked out of drawing.

## Done in v110: the photo camera on the GPU (step 4)

- The core writes the development as numbers (`camera_post.h`,
  `camera::make_post`): the look's curves as a 256-entry table per channel,
  saturation, tint or the cinema grade, vignetting, noise (the same hash),
  sharpening, distortion and fringing, the polarizer's ring and strength,
  and the depth of field's lens, focus and bokeh taps.
- The GLES backend runs it on the frame it drew, with no CPU pass and no
  second software render for the depth:
  1. The drawn frame and its depth are blitted (MSAA resolved) into
     textures.
  2. The auto focus reads a 16 × 16 grid of camera distances in the middle
     (packed into RGBA8, 1 KB back) and the CPU takes the median.
  3. The depth of field gathers up to 128 shaped taps per pixel from the
     colour and the depth texture, a nearer pixel reaching over a farther
     one.
  4. The lens (distortion, fringing), the polarizer and the look.
  5. Sharpening.
  6. The read back of the result.
- The CPU path stays for frames the GPU does not draw: the software
  renderer, a rolled camera (its picture is turned on the CPU), pictures
  past 4096 × 4096, tiles and RAW.
- Checked on the desktop with Mesa's llvmpipe (OpenGL ES 3.2 through EGL
  surfaceless; the app's own backend file). On st002 the GPU and the CPU
  differ by 3.9 on average with no development at all (two rasterisers). With
  the lens, the polarizer, sharpening and the depth of field the difference
  stays there (1.2–5.9). The auto focus agrees (870 against 873 units).

## Done in v113: frames straight to the screen (first part of step 5)

- A `SurfaceView` lies under the view. Its window goes to the GLES backend
  (`GpuViewBackend::set_window`, an `ANativeWindow`), which makes an EGL
  window surface for it from a configuration that draws into both
  pbuffers and windows.
- A view frame asks to be shown (`ViewControls::present`, set only by
  `renderToBuffer`). The core lets it when nothing is drawn on the CPU
  after the GPU: no lines, markers, labels or bones, no software depth, no
  development left to the CPU.
- The backend then blits the resolved (or developed) frame onto the window,
  scaled to it and turned upright, and swaps without waiting for the
  display. The frame comes back with its size and no pixels. JNI answers
  with status bit 4, and the view only draws what goes over it (HUD,
  subtitles, viewfinder) on a transparent background.
- Steps 5 to 7 of the frame are gone for these frames: no `glReadPixels`,
  no copy into Java, no Bitmap upload.
- A cutscene's fade is now part of the frame (`ViewState::fade`). The GPU
  lays it as a quad before the development, and the CPU lays it after its
  own raster, so both paths fade the scene before the camera develops it.
- Everything else still reads back: videos (the encoder takes Bitmaps),
  pictures, RAW, the benchmark, UV views, movies, frames with overlays, and
  any frame when the window is gone or refuses one.
- Settings → Graphics → Show frames switches it off.
- Checked with Mesa (a pbuffer stands in for the window, `PresentStandIn`):
  at the frame's own size the shown frame equals the read back one exactly,
  rows the right way up. Scaled to 1920 × 1080 and to 640 × 360 it differs
  only by the filtering. The GPU fade differs from the CPU fade by 0.15 on
  m03_b00 (the rasterisers alone: 0.58).
- Next: the overlays (lines, markers, labels, bones) as GPU passes, so
  those frames are shown directly too (done in v117).

## Done in v117: the overlays on the GPU (step 5 finished)

- `draw_overlays` writes through the `OverlayPen`. For a GPU frame the pen
  records instead of rasterising (`GpuViewFrame::overlay`):
  - lines as quads (square caps, the CPU's clip to the picture; a 1-pixel
    line is shifted half a pixel to cover the pixels Bresenham's rounding
    picks);
  - the bones' crosses as two rectangles;
  - labels as small pictures of the 5x7 text with its rim, drawn by the same
    `raster::draw_text` into a transparent image.
- The backend draws them over the finished frame (after the development,
  no depth test, alpha blended), into the frame it then shows or reads
  back. Label textures are a small pool reused every frame.
- Frames with hitboxes, room collision, stage markers and bones now go
  straight to the screen too. Only videos, pictures, UV views, movies, the
  benchmark and a refused window still read back.
- Checked with Mesa on st001 with its stage configuration and the room
  collision: the GPU and CPU pictures match line for line, labels included.
  The masks of changed pixels overlap by 0.72 (1-pixel lines pick
  neighbouring pixels on the two rasterisers). Shown straight on the window,
  the frame equals the read back one exactly.

## Opening a file (after 2.1.1)

Nobody had measured it. An effect bank drew two cards (1080 x 1440, about 6 MB each) for each of its records while the archive opened. Measured on a
4-core x86-64 machine, opening and assembling, one run:

| | Before | After |
| --- | --- | --- |
| `em000.pac` | 5.1 s, 1,827 MB | 0.04 s, 25 MB |
| `static_effect.pac` | 8.7 s, 2,958 MB | 0.003 s, 13 MB |
| 34 archives | 81 s | 0.8 s |

`LazyPicture` (`child_resource.h`) draws a record's picture when it is first shown and keeps it. All 1,225 pictures of ten archives, thumbnails and
info text included, are the same to the byte.

**Rule:** opening a file reads it. Whatever is only looked at (a card, a thumbnail, a chart) is made when it is looked at.

## The normals of a standing model

`GPU build` for Dante is 2.2 ms a frame there, 1.5 of them the smooth normals: vertices that share a place are looked for anew. They are kept while the
pose stands, so turning the camera costs a comparison. A faster table for a moving pose was tried and gave nothing measurable: the time is not in the
table. Next to try: sharing the search between frames of one motion.

## Testing GPU work off the phone

`android/gles_view_backend.cpp` builds on Linux with Mesa's EGL and GLES
(`libegl-dev libgles-dev`, `EGL_PLATFORM=surfaceless`). A probe installs it
and renders through `render_session` like the app, so the GPU passes are
checked picture by picture before they reach the phone. llvmpipe's timings
mean nothing; only the phone's benchmark counts.

## The plan, in order of gain

1. **Asynchronous read back** (pixel pack buffers with fences, two or three
   in turn). The CPU reads the frame before last while the GPU draws the
   next, so the stall at step 5 goes away. It costs one frame of latency.
   Medium work.
2. **Pipelining the CPU and the GPU.** `GpuViewFrame` is already a snapshot
   of everything the GPU needs. One thread poses and prepares frame N+1
   under the session lock while the GL thread draws frame N from its
   snapshot. Medium work.
3. **Skinning on the GPU.** The bone matrices go to the vertex shader, and
   the model's vertices stay on the GPU instead of being rebuilt and
   uploaded every frame (step 3). Medium-large work.
4. **The photo camera as a shader** (done in v110). The curves, colour, vignetting, noise,
   polarizer and lens run as a fragment pass on the GPU frame. The depth of
   field reads the GPU's depth texture instead of drawing the whole frame
   again in software for its depth, which today is the most expensive part
   of camera mode with the depth of field on. Large work.
5. **Showing the frame without a round trip** (done in v113 and v117;
   the overlays too). GLES draws straight into the
   view's window surface (SurfaceView or TextureView). The HUD, subtitles
   and viewfinder are drawn by a Canvas view on top, and the lines and
   labels move to the GPU. Steps 5 to 7 above disappear. Captures (photo,
   video, RAW) keep the offscreen path. The largest work and the largest
   gain, especially at 4K–8K view resolutions.

Each step is measured with the benchmark before and after, on the phone.

## Done after 2.2.0: the processor's cores

- `dmcresource/work_pool.h`: one set of threads (as many as the machine has
  cores, 16 at most) started once. `work::each` and `work::ranges` split a
  piece of work; the caller works too. One piece has the threads at a time;
  a second caller, and work inside work, run on their own thread.
- On it: the rows of the software picture, the photo camera's passes, posing
  the vertices, projecting and lighting them, the GPU's vertex list, the
  rows of blocks of a DDS picture, the three checks of an opened file.
- The software picture: triangles are sorted into bands of 32 rows, so a band
  does not go through the whole room; 16 pixels of a row share their farthest
  depth, so a hidden triangle is skipped 16 pixels at a time; a room triangle
  without see-through texels first only notes that it is in front, and is
  textured and lit once at the end.
- Windows and Linux: `desktop/painter.h` draws the view on its own thread. A
  frame done within 8 ms is shown in the same step; for a longer one the
  window goes on and does not ask the session anything meanwhile.
- Measured on 2 cores (Xeon, 2.3 GHz), 1920 x 1080, no graphics chip, ms a
  frame, before and after: st001 116 and 95, st108 73 and 60, m13_s00 80 and
  72, pl000 playing 14.8 and 12.5, m05_b00 11.9 and 9.8. On one core st001
  takes 178: the second one gives 1.9 times. More than 2 cores were not
  measured.
- 26 views of 13 files: the same pictures bit for bit. ThreadSanitizer finds
  nothing in the pool's test and the window's.
- Not worth splitting further: with a graphics chip the processor's part is
  1 to 3 ms (posing, preparing, writing the vertex list); opening a file
  takes 30 to 90 ms. What is left of a software stage is mostly waiting for
  texture memory: textures are read at full size.
