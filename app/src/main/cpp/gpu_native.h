#pragma once

// What the Metal and the Direct3D 11 backends of the view renderer share: the
// layout of the constants their shaders read (the same on both), which NR
// shader is which function, and how a batch blends. The numbers and rules are
// the core's (view_gpu.h, nr_draw); this only names them once.

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "dmcresource/view_gpu.h"

namespace dmcresource::gpu_native {

struct NrUniforms {
    std::array<float, 16> view_projection;
    std::array<float, 16> light_directions;
    std::array<float, 16> light_colours;
    std::array<float, 4> part_colour;
    std::array<float, 4> part_alpha;
    std::array<float, 4> light_x;
    std::array<float, 4> light_y;
    std::array<float, 4> light_z;
    std::array<float, 4> light_falloff;
    std::array<float, 16> light_colour;
    std::array<float, 4> ambient;
    std::array<float, 4> fog_colour;
    std::array<float, 4> fog_scroll;
    std::array<std::int32_t, 4> alpha;
    std::array<float, 4> alpha_ref;
    std::array<float, 4> camera;
    std::array<std::int32_t, 4> enhanced;
    std::array<std::int32_t, 4> texfn;
    std::array<float, 4> recolour_low;
    std::array<float, 4> recolour_high;
    std::array<float, 4> sheen;
    std::array<float, 4> sheen_power;
};

struct FocusUniforms {
    std::array<std::int32_t, 2> size;
    std::array<float, 2> proj;
    float half_side;
};

struct DofUniforms {
    std::array<std::int32_t, 2> size;
    std::array<float, 2> proj;
    float focus_mm, f, k, unit, px_per_mm, max_r;
    std::int32_t taps, bright;
    std::array<float, 256> tap;
};
static_assert(sizeof(DofUniforms) == 48 + 1024);

struct LookUniforms {
    std::array<std::int32_t, 2> size;
    float k, fringe;
    std::int32_t pol;
    float pol_strength, ring, sat;
    std::array<float, 4> tint;
    std::int32_t cinema;
    float vignette, sigma;
    std::int32_t grain, chroma;
    std::uint32_t seed;
    std::array<std::uint32_t, 2> pad;
};
static_assert(sizeof(LookUniforms) == 80);

struct SharpenUniforms {
    std::array<std::int32_t, 2> size;
    float amount;
};

// The NR shader's function in the library (null: not written for these backends;
// the Reader's own shader draws that batch).
// The texture function and cut-out of an NR texture fragment shader
// (-1: not one of them).
inline std::array<std::int32_t, 2> texture_function_of(dmcresource::nr::Shader shader) {
    using dmcresource::nr::Shader;
    switch (shader) {
        case Shader::texture_modulate_frag:
        case Shader::texture_modulate_fog_frag: return {0, 0};
        case Shader::texture_modulate_cutout_frag:
        case Shader::texture_modulate_fog_cutout_frag: return {0, 1};
        case Shader::texture_decal_frag:
        case Shader::texture_decal_fog_frag: return {1, 0};
        case Shader::texture_decal_cutout_frag:
        case Shader::texture_decal_fog_cutout_frag: return {1, 1};
        case Shader::texture_highlight_frag:
        case Shader::texture_highlight_fog_frag: return {2, 0};
        case Shader::texture_highlight2_frag:
        case Shader::texture_highlight2_fog_frag: return {3, 0};
        case Shader::texture_recolour_frag:
        case Shader::texture_recolour_fog_frag: return {4, 0};
        case Shader::texture_recolour_cutout_frag:
        case Shader::texture_recolour_fog_cutout_frag: return {4, 1};
        case Shader::texture_decal_opaque_frag: return {5, 0};
        default: return {-1, 0};
    }
}

inline bool fogged(dmcresource::nr::Shader shader) {
    using dmcresource::nr::Shader;
    switch (shader) {
        case Shader::texture_modulate_fog_frag:
        case Shader::texture_modulate_fog_cutout_frag:
        case Shader::texture_decal_fog_frag:
        case Shader::texture_decal_fog_cutout_frag:
        case Shader::texture_highlight_fog_frag:
        case Shader::texture_highlight2_fog_frag:
        case Shader::texture_recolour_fog_frag:
        case Shader::texture_recolour_fog_cutout_frag: return true;
        default: return false;
    }
}

// The NR shader's function in the library (null: not written for these backends;
// the Reader's own shader draws that batch).
inline const char* nr_function(dmcresource::nr::Shader shader) {
    using dmcresource::nr::Shader;
    if (texture_function_of(shader)[0] >= 0) return fogged(shader) ? "nr_texture_fog" : "nr_texture";
    switch (shader) {
        case Shader::model_lit_vert: return "model_lit";
        case Shader::effect_model_lit_vert: return "effect_model_lit";
        case Shader::effect_model_vertex_alpha_vert: return "effect_model_vertex_alpha";
        case Shader::model_lit_sheen_vert: return "model_lit_sheen";
        case Shader::effect_model_lit_sheen_vert: return "effect_model_lit_sheen";
        case Shader::effect_model_vertex_alpha_sheen_vert: return "effect_model_vertex_alpha_sheen";
        case Shader::stage_lit_vert: return "stage_lit";
        case Shader::stage_lit_fog_vert: return "stage_lit_fog";
        default: return nullptr;
    }
}

// The enhanced-shading function in place of an NR one (per-pixel light).
inline const char* nr_enhanced_function(dmcresource::nr::Shader shader) {
    using dmcresource::nr::Shader;
    if (texture_function_of(shader)[0] >= 0) return fogged(shader) ? "nr_texture_fog_px" : "nr_texture_px";
    switch (shader) {
        case Shader::model_lit_vert:
        case Shader::effect_model_lit_vert:
        case Shader::effect_model_vertex_alpha_vert:
        case Shader::model_lit_sheen_vert:
        case Shader::effect_model_lit_sheen_vert:
        case Shader::effect_model_vertex_alpha_sheen_vert: return "model_lit_px";
        case Shader::stage_lit_vert: return "stage_lit_px";
        case Shader::stage_lit_fog_vert: return "stage_lit_fog_px";
        default: return nullptr;
    }
}

// The camera in the coordinates `view` (column-major, rigid) maps to camera space.
inline std::array<float, 4> camera_position(const std::array<float, 16>& v) noexcept {
    std::array<float, 4> c{};
    for (std::size_t i = 0U; i < 3U; ++i) {
        c[i] = -(v[i * 4U + 0U] * v[12] + v[i * 4U + 1U] * v[13] + v[i * 4U + 2U] * v[14]);
    }
    return c;
}

// The NR shaders' u_view_projection: the core's projection after the view.
inline std::array<float, 16> view_projection(const std::array<float, 16>& view, const std::array<float, 4>& p) noexcept {
    std::array<float, 16> m{};
    for (std::size_t c = 0U; c < 4U; ++c) {
        m[c * 4U + 0U] = p[0] * view[c * 4U + 0U];
        m[c * 4U + 1U] = p[1] * view[c * 4U + 1U];
        m[c * 4U + 2U] = p[2] * view[c * 4U + 2U] + p[3] * view[c * 4U + 3U];
        m[c * 4U + 3U] = view[c * 4U + 2U];
    }
    return m;
}

struct MeshVertexUniforms {
    std::array<float, 16> view;
    std::array<float, 4> proj;
    float cd;
    std::int32_t room;
    std::array<float, 2> light;
    std::array<float, 2> scroll;
    float depth_bias;
    float pad;
};

struct MeshFragmentUniforms {
    std::int32_t textured;
    std::int32_t mode;
    std::int32_t colored;
    std::int32_t translucent;
    float radius;
    float cd;
    std::array<float, 2> pad;
    std::array<float, 4> solid;
    std::array<float, 4> fog;
    std::array<float, 4> fog_near;
    std::array<float, 4> fog_far;
};

struct ScreenUniforms {
    std::array<float, 2> size;
    std::array<float, 2> pad;
    std::array<float, 4> depth;
    std::int32_t textured;
    std::array<std::int32_t, 3> pad2;
};

enum class Blend : std::uint8_t { none, alpha, add_src_alpha, add_one, sub_src_alpha, sub_one, multiply };

inline std::uint64_t texel_signature(const ImagePreview& image) noexcept {
    std::uint64_t h = 0xCBF29CE484222325ULL;
    const auto n = image.rgba8.size();
    for (std::size_t k = 0U; k < 32U && n != 0U; ++k) {
        h ^= image.rgba8[k * (n - 1U) / 31U];
        h *= 0x100000001B3ULL;
    }
    return h ^ (static_cast<std::uint64_t>(image.width) << 32U) ^ image.height;
}

// The constants of a batch drawn with the NR pair `d`.
inline NrUniforms nr_uniforms(const GpuNrDraw& d, const GpuBatch& batch, const GpuViewFrame& frame,
                              const std::array<float, 16>& view, Blend blend) noexcept {
    const bool enhanced = frame.options.shading != 0;
    NrUniforms u{};
    u.view_projection = view_projection(view, frame.projection);
    u.light_directions = d.light_directions;
    u.light_colours = d.light_colours;
    u.part_colour = {d.part_colour, d.part_colour, d.part_colour, d.fog_amount};
    u.part_alpha = {d.part_alpha, 0.0F, 0.0F, 0.0F};
    u.light_x = d.light_x;
    u.light_y = d.light_y;
    u.light_z = d.light_z;
    u.light_falloff = d.light_falloff;
    u.light_colour = d.light_colour;
    u.ambient = {d.ambient[0], d.ambient[1], d.ambient[2], 0.0F};
    u.fog_colour = {d.fog_colour[0], d.fog_colour[1], d.fog_colour[2], 0.0F};
    u.fog_scroll = {frame.nr.fog_coeffs[0], frame.nr.fog_coeffs[1], 0.0F, 0.0F};
    if (batch.scroll_slot != dmcresource::kNoTextureSlot) {
        for (const auto& s : frame.room_scrolls) {
            if (s.slot == batch.scroll_slot) {
                u.fog_scroll[2] = s.u;
                u.fog_scroll[3] = s.v;
                break;
            }
        }
    }
    u.alpha = {d.alpha_func == dmcresource::nr::AlphaFunc::off ? 0 : 1, static_cast<std::int32_t>(d.alpha_func),
               0, 0};
    u.alpha_ref = {d.alpha_ref, 0.0F, 0.0F, 0.0F};
    const auto fn = texture_function_of(d.fragment);
    u.texfn = {fn[0], fn[1], 0, 0};
    u.recolour_low = d.recolour_low;
    u.recolour_high = d.recolour_high;
    u.sheen = d.sheen;
    u.sheen_power = {d.sheen_power, 0.0F, 0.0F, 0.0F};
    if (enhanced) {
        using dmcresource::nr::Shader;
        u.camera = camera_position(view);
        const bool effect = d.vertex == Shader::effect_model_lit_vert ||
                            d.vertex == Shader::effect_model_vertex_alpha_vert ||
                            d.vertex == Shader::effect_model_lit_sheen_vert ||
                            d.vertex == Shader::effect_model_vertex_alpha_sheen_vert;
        const int kind = effect ? 1 : d.vertex == Shader::model_lit_vert ? 0 : 2;
        // Highlights on the model's own surfaces and the opaque stage, not
        // on what is added or subtracted over the scene.
        const bool spec = kind == 2 ? blend == Blend::none : batch.kind == dmcresource::GpuBatchKind::model;
        const bool vertex_alpha = d.vertex == Shader::effect_model_vertex_alpha_vert ||
                                  d.vertex == Shader::effect_model_vertex_alpha_sheen_vert;
        u.enhanced = {kind, spec ? 1 : 0, vertex_alpha ? 1 : 0, 0};
    }
    return u;
}

// Where the batch's texture has scrolled to this frame.
inline std::array<float, 2> scroll_of(const GpuBatch& batch, const GpuViewFrame& frame) noexcept {
    if (batch.scroll_slot != kNoTextureSlot)
        for (const auto& s : frame.room_scrolls)
            if (s.slot == batch.scroll_slot) return {s.u, s.v};
    return {0.0F, 0.0F};
}

inline Blend blend_for(GpuBatchKind kind, bool soft_alpha) noexcept {
    switch (kind) {
        case GpuBatchKind::model_additive: return Blend::add_src_alpha;
        case GpuBatchKind::room_additive: return Blend::add_one;
        case GpuBatchKind::model_subtractive: return Blend::sub_src_alpha;
        case GpuBatchKind::room_subtractive: return Blend::sub_one;
        default: return soft_alpha ? Blend::alpha : Blend::none;
    }
}

}  // namespace dmcresource::gpu_native
