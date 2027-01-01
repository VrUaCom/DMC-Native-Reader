// The graphics-chip renderers against each other: one made scene, with every
// pass of GpuViewFrame in it, drawn by this platform's backend (OpenGL ES 3
// on Linux, the one of Android; Direct3D 11 on
// Windows, Metal on macOS) and compared with the
// same reference, the mean colours of a grid of cells (gpu_view_reference.inl).
//   gpu_view_test            compares
//   gpu_view_test --write F  writes the reference (from OpenGL ES 3)
//   gpu_view_test --pictures D  writes the pictures into a folder
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "dmcresource/camera_post.h"
#include "dmcresource/spider/headset.h"
#include "dmcresource/view_gpu.h"
#if defined(__APPLE__)
extern "C" void dmc_install_metal_view_backend();
namespace dmc_desktop {
static bool install_gpu() {
    dmc_install_metal_view_backend();
    auto* backend = dmcresource::gpu_view_backend();
    return backend != nullptr && !backend->describe().empty();
}
}  // namespace dmc_desktop
#else
#include "gpu.h"
#endif

using namespace dmcresource;

namespace {

constexpr int kWidth = 320, kHeight = 240, kColumns = 16, kRows = 12;

struct Reference final {
    const char* scene;
    const char* cells;  // rgb hex, row by row
};
constexpr Reference kReference[] = {
#include "gpu_view_reference.inl"
};

ImagePreview checker(std::uint32_t side, std::array<std::uint8_t, 4> a, std::array<std::uint8_t, 4> b) {
    ImagePreview out;
    out.width = out.height = side;
    out.rgba8.resize(static_cast<std::size_t>(side) * side * 4U);
    for (std::uint32_t y = 0; y < side; ++y)
        for (std::uint32_t x = 0; x < side; ++x) {
            const auto& c = ((x * 4U / side) + (y * 4U / side)) % 2U == 0U ? a : b;
            std::copy(c.begin(), c.end(), out.rgba8.begin() + static_cast<std::ptrdiff_t>((y * side + x) * 4U));
        }
    return out;
}

// Two triangles facing the camera, with a tilt: x0,y0 is the top left.
void quad(GpuGeometry& to, float x0, float y0, float x1, float y1, float z, float tilt, std::array<std::uint8_t, 4> colour) {
    const float n = std::sqrt(1.0F + tilt * tilt);
    const auto corner = [&](float x, float y, float u, float v) {
        return GpuVertex{x, y, z + tilt * (x - x0), u, v, colour, tilt / n, 0.0F, -1.0F / n, 0.35F + 0.5F * u};
    };
    const GpuVertex a = corner(x0, y0, 0, 0), b = corner(x1, y0, 1, 0), c = corner(x1, y1, 1, 1), d = corner(x0, y1, 0, 1);
    for (const auto& v : {a, b, c, a, c, d}) to.vertices.push_back(v);
}

GpuBatch batch(const GpuGeometry& g, const ImagePreview* texture, GpuBatchKind kind) {
    GpuBatch b;
    b.texture = texture;
    b.count = 6U;
    b.first = static_cast<std::uint32_t>(g.vertices.size()) - 6U;
    b.kind = kind;
    b.colored = true;
    b.light_base = 0.4F;
    b.light_gain = 0.6F;
    return b;
}

struct Scene final {
    ImagePreview solid = checker(32, {220, 60, 40, 255}, {40, 90, 220, 255});
    ImagePreview holes = checker(32, {240, 220, 80, 255}, {0, 0, 0, 0});
    ImagePreview soft = checker(32, {90, 220, 120, 128}, {90, 220, 120, 40});
    ImagePreview wall = checker(32, {150, 140, 120, 255}, {90, 80, 70, 255});
    CameraPost post{};
    GpuViewFrame frame;

    Scene() {
        frame.width = kWidth;
        frame.height = kHeight;
        frame.background = {22, 24, 30};
        std::array<float, 16> view{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 6, 1};
        frame.model_view = view;
        frame.room_view = view;
        frame.near_z = 0.5F;
        frame.far_z = 40.0F;
        const float n = frame.near_z, f = frame.far_z;
        frame.projection = {1.35F, 1.8F, (f + n) / (f - n), -2.0F * f * n / (f - n)};
        frame.camera_distance = 6.0F;
        frame.radius = 2.0F;
        frame.smooth_model = true;
        frame.options.msaa_samples = 0;
        frame.options.anisotropy = 1;

        auto& m = frame.model;
        quad(m, -2.6F, -1.6F, -0.9F, 0.2F, 0.0F, 0.2F, {128, 128, 128, 128});
        m.batches.push_back(batch(m, &solid, GpuBatchKind::model));
        quad(m, -0.6F, -1.6F, 0.6F, 0.0F, -0.4F, 0.0F, {128, 110, 90, 128});
        m.batches.push_back(batch(m, &holes, GpuBatchKind::model));
        quad(m, 0.9F, -1.6F, 2.6F, 0.2F, 0.2F, -0.3F, {128, 128, 128, 128});
        m.batches.push_back(batch(m, nullptr, GpuBatchKind::model));
        m.batches.back().colored = false;
        quad(m, -1.4F, -1.0F, 0.2F, 0.6F, -0.8F, 0.0F, {90, 60, 128, 128});
        m.batches.push_back(batch(m, &soft, GpuBatchKind::model_additive));
        quad(m, 0.3F, -1.2F, 1.6F, -0.2F, -0.9F, 0.0F, {60, 90, 60, 128});
        m.batches.push_back(batch(m, &soft, GpuBatchKind::model_subtractive));

        frame.room = true;
        frame.room_key.revision = 1U;
        frame.build_room = [this] {
            GpuGeometry g;
            quad(g, -7.0F, -4.0F, 7.0F, 1.6F, 5.0F, 0.0F, {128, 128, 128, 128});
            g.batches.push_back(batch(g, &wall, GpuBatchKind::room));
            quad(g, 1.6F, -0.4F, 3.0F, 1.4F, 1.0F, 0.0F, {128, 128, 128, 128});
            g.batches.push_back(batch(g, &soft, GpuBatchKind::room));
            g.batches.back().translucent = true;
            g.batches.back().scroll_slot = 3U;
            quad(g, -3.2F, 0.3F, -1.8F, 1.6F, 1.0F, 0.0F, {128, 100, 60, 90});
            g.batches.push_back(batch(g, &soft, GpuBatchKind::room_additive));
            g.radius = 9.0F;
            return g;
        };
        frame.room_scrolls = {{3U, 0.25F, 0.1F}};
        const auto plane = [](float x, float z0, float z1, float y) {
            return std::vector<Vec3>{{-x, y, z0}, {x, y, z0}, {x, y, z1}, {-x, y, z0}, {x, y, z1}, {-x, y, z1}};
        };
        frame.floor = plane(3.0F, -3.0F, 4.0F, 1.7F);
        frame.shadow = plane(1.1F, -1.0F, 1.2F, 1.7F);
        const auto again = plane(0.8F, -0.8F, 1.0F, 1.7F);  // over itself: darkens once
        frame.shadow.insert(frame.shadow.end(), again.begin(), again.end());
        frame.fog = {true, 5.0F, 14.0F, {0.3F, 0.35F, 0.5F, 0.0F}, {0.3F, 0.35F, 0.5F, 0.6F}};

        GpuScreenQuad effect;
        effect.vertices = {{{20, 190, -3, 0, 0, {255, 200, 120, 200}}, {70, 180, -3, 1, 0, {255, 200, 120, 200}},
                            {80, 230, -3, 1, 1, {255, 200, 120, 200}}, {15, 225, -3, 0, 1, {255, 200, 120, 200}}}};
        effect.texture = &soft;
        effect.additive = true;
        frame.effects.push_back(effect);
        effect.vertices = {{{250, 185, -3, 0, 0, {90, 160, 255, 150}}, {300, 185, -3, 1, 0, {90, 160, 255, 150}},
                            {300, 225, -3, 1, 1, {90, 160, 255, 150}}, {250, 225, -3, 0, 1, {90, 160, 255, 150}}}};
        effect.texture = nullptr;
        effect.additive = false;
        frame.effects.push_back(effect);

        const std::array<float, 4> green{0, 255, 0, 255};
        for (const auto& [x, y] : {std::pair{120.0F, 10.0F}, {200.0F, 10.0F}, {200.0F, 18.0F}, {120.0F, 10.0F}, {200.0F, 18.0F}, {120.0F, 18.0F}})
            frame.overlay.triangles.push_back({x, y, 0, 0, 0, green});
        frame.overlay.labels.push_back({280.0F, 6.0F, checker(24, {255, 255, 255, 255}, {200, 0, 0, 255})});
        frame.fade = {0, 0, 0, 0.1F};
    }

    void nr() {
        frame.nr.enabled = true;
        frame.nr.fog = true;
        frame.nr.fog_colour = {0.3F, 0.35F, 0.5F};
        frame.nr.fog_coeffs = {0.2F, 4.0F};
        frame.nr.model_fog = 0.85F;
        frame.nr.light_direction = {0.3F, -0.4F, -0.8660254F};
        auto& batches = frame.model.batches;
        batches[1].punch_through = true;
        batches[0].sheen = {1.6F, 2.0F};
    }

    void develop() {
        post.enabled = true;
        post.depth_of_field = true;
        post.auto_focus_half = 30.0F;
        post.focus_mm = 0.0F;
        post.focal_mm = 50.0F;
        post.unit_mm = 400.0F;
        post.coc_k = 900.0F;
        post.px_per_mm = 9.0F;
        post.max_radius = 7.0F;
        post.taps = 48;
        for (std::size_t i = 0; i < 128U; ++i) {
            const float r = std::sqrt((static_cast<float>(i) + 0.5F) / 48.0F), a = 2.3999632F * static_cast<float>(i);
            post.tap_xy[i * 2U] = std::min(r, 1.0F) * std::cos(a);
            post.tap_xy[i * 2U + 1U] = std::min(r, 1.0F) * std::sin(a);
        }
        for (std::size_t v = 0; v < 256U; ++v) {
            post.curves[v] = static_cast<std::uint8_t>(std::min<std::size_t>(255U, v + 20U));
            post.curves[256U + v] = static_cast<std::uint8_t>(v);
            post.curves[512U + v] = static_cast<std::uint8_t>(v * 9U / 10U);
        }
        post.tint = {1.0F, 0.95F, 0.9F};
        post.saturation = 0.2F;
        post.vignette = 0.4F;
        post.distortion_k = -0.05F;
        post.fringe = 0.002F;
        post.polarizer = true;
        post.polarizer_strength = 0.6F;
        post.polarizer_ring = 0.8F;
        post.noise_sigma = 3.0F;
        post.grain = 2;
        post.chroma_noise = true;
        post.seed = 77U;
        post.sharpen = 0.5F;
        frame.post = &post;
    }
};

std::vector<int> cells(const RgbaImage& image) {
    std::vector<int> out;
    const int w = kWidth / kColumns, h = kHeight / kRows;
    for (int row = 0; row < kRows; ++row)
        for (int column = 0; column < kColumns; ++column)
            for (int channel = 0; channel < 3; ++channel) {
                int sum = 0;
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                        sum += image.pixels[static_cast<std::size_t>(((row * h + y) * kWidth + column * w + x) * 4 + channel)];
                out.push_back((sum + w * h / 2) / (w * h));
            }
    return out;
}

std::vector<int> cells(std::string_view hex) {
    std::vector<int> out;
    for (std::size_t i = 0; i + 1U < hex.size(); i += 2U) out.push_back(std::stoi(std::string{hex.substr(i, 2U)}, nullptr, 16));
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    if (!dmc_desktop::install_gpu()) {
        std::cout << "gpu view: no graphics chip here, skipped\n";
        return 77;
    }
    auto* backend = gpu_view_backend();
    std::cout << backend->describe() << '\n';
    std::ofstream reference;
    if (argc > 2 && std::string_view{argv[1]} == "--write") reference.open(argv[2], std::ios::binary);

    int bad = 0;
    for (const std::string_view name : {"reader", "nr", "msaa", "developed", "enhanced"}) {
        Scene scene;
        if (name != "reader") scene.nr();
        if (name == "msaa" || name == "developed") scene.frame.options.msaa_samples = 4;
        if (name == "developed") scene.develop();
        if (name == "enhanced") scene.frame.options.shading = 1;
        RgbaImage image;
        bool drawn = backend->draw(scene.frame, image);
        // GitHub's virtual Macs now and then lose the draws of the first
        // multisampled pass: only the clear colour comes back, with no error.
        // One more try there, said aloud; a real device gets none.
        if (drawn && backend->describe().find("Paravirtual") != std::string::npos) {
            const auto first = cells(image);
            if (std::ranges::all_of(first, [&](int v) { return std::abs(v - first.front()) < 16; })) {
                std::cout << name << ": the virtual device lost the first frame, drawn again\n";
                drawn = backend->draw(scene.frame, image);
            }
        }
        if (!drawn || image.pixels.size() != static_cast<std::size_t>(kWidth) * kHeight * 4U) {
            std::cout << name << ": refused; " << gpu_shader_stats().first_failure << '\n';
            ++bad;
            continue;
        }
        if (const char* folder = argc > 2 && std::string_view{argv[1]} == "--pictures" ? argv[2] : nullptr) {
            std::ofstream out{std::string{folder} + "/" + std::string{name} + ".ppm", std::ios::binary};
            out << "P6 " << kWidth << ' ' << kHeight << " 255\n";
            for (std::size_t i = 0; i < image.pixels.size(); i += 4U)
                out.write(reinterpret_cast<const char*>(image.pixels.data() + i), 3);
            continue;
        }
        const auto made = cells(image);
        if (name == "enhanced") {
            // Per pixel or per corner is the backend's choice: only that it draws.
            assert(*std::ranges::max_element(made) > 60);
            continue;
        }
        if (name == "developed") {
            assert(scene.post.applied);
            std::cout << "auto focus: " << scene.post.focus_found << '\n';
            bad += std::abs(scene.post.focus_found - 11.0F) > 0.4F ? 1 : 0;
        }
        if (reference.is_open()) {
            reference << "{\"" << name << "\",\n";
            for (std::size_t row = 0; row < kRows; ++row) {
                reference << " \"";
                for (std::size_t i = 0; i < kColumns * 3U; ++i) {
                    char two[3];
                    std::snprintf(two, sizeof two, "%02x", made[row * kColumns * 3U + i]);
                    reference << two;
                }
                reference << "\"\n";
            }
            reference << "},\n";
            continue;
        }
        for (const Reference& entry : kReference) {
            if (name != entry.scene) continue;
            const auto wanted = cells(std::string_view{entry.cells});
            assert(wanted.size() == made.size());
            int worst = 0, where = 0, total = 0;
            for (std::size_t i = 0; i < made.size(); ++i) {
                const int off = std::abs(made[i] - wanted[i]);
                total += off;
                if (off > worst) { worst = off; where = static_cast<int>(i); }
            }
            const double mean = static_cast<double>(total) / static_cast<double>(made.size());
            std::cout << name << ": mean difference " << mean << ", worst " << worst << " in column " << where / 3 % kColumns << ", row "
                      << where / 3 / kColumns << '\n';
            if (mean > 1.5 || worst > 12) {
                ++bad;
                for (std::size_t i = 0; i < made.size(); ++i) std::printf("%02x%s", made[i], (i + 1U) % (kColumns * 3U) == 0U ? "\n" : "");
            }
        }
    }
    {
        // A headset's screen out of two eyes' pictures: the chip's against the CPU's.
        namespace headset = spider::headset;
        Scene left, right;
        right.frame.fade = {200, 30, 60, 0.5F};
        RgbaImage eyes[2];
        bool drawn = backend->draw(left.frame, eyes[0]) && backend->draw(right.frame, eyes[1]);
        auto warp = headset::bend({480, 240, 4.0F, 4.0F}, {60.0F, 40.0F, 0.0F, 0.34F, 0.55F, 0.9F}, 4096);
        warp.turn = headset::between({0.3F, 0.1F, 0.0F}, {0.27F, 0.13F, 0.05F});
        auto other = warp;
        other.eye = 1;
        left.frame.warp = &warp;
        right.frame.warp = &other;
        RgbaImage none, screen;
        drawn = drawn && backend->draw(left.frame, none) && backend->draw(right.frame, screen);
        if (!warp.kept || !other.kept) {
            std::cout << "headset: this backend leaves it to the CPU\n";
        } else {
            const auto wanted = headset::through_lenses(warp, eyes[0], eyes[1], warp.turn);
            long total = 0;
            int off = 0;
            drawn = drawn && screen.pixels.size() == wanted.pixels.size();
            for (std::size_t i = 0; drawn && i < wanted.pixels.size(); ++i) {
                const int d = std::abs(int{screen.pixels[i]} - int{wanted.pixels[i]});
                total += d;
                off += d > 24 ? 1 : 0;
            }
            const double mean = static_cast<double>(total) / static_cast<double>(wanted.pixels.size());
            std::cout << "headset: mean difference " << mean << ", " << off << " of " << wanted.pixels.size() << " far off\n";
            if (!drawn || mean > 0.6 || off > static_cast<int>(wanted.pixels.size() / 200U)) ++bad;
        }
    }
    const auto stats = gpu_shader_stats();
    std::cout << nr_shader_report() << '\n';
    if (stats.failed != 0) ++bad;
    std::cout << (bad == 0 ? "gpu view: ok\n" : "gpu view: FAILED\n");
    return bad == 0 ? 0 : 1;
}
