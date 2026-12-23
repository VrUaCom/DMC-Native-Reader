#pragma once

// The shaders of the Direct3D 11 backend: the Reader's own and the NR ones it
// draws with, the same formulas as in apple/metal_view_backend.mm, in HLSL
// (shader model 5.0). The constants' layout is gpu_native.h's.
// Two pieces: MSVC takes no string literal over 16 KB.

namespace dmcviewer::d3d11 {

inline constexpr const char* kSceneShaders = R"hlsl(
Texture2D<float4> tex : register(t0);
SamplerState smp : register(s0);

float4 to_clip(float4 p) {
    p.y = -p.y;
    p.z = 0.5 * (p.z + p.w);
    return p;
}

// ---- Models, rooms, floor and shadow (the Reader's mesh shader) -----------

struct MeshVertex {
    float4x4 view;
    float4 proj;
    float cd;
    int room;
    float2 light;
    float2 scroll;
    float depth_bias;
    float pad;
};
cbuffer MeshVertexConstants : register(b0) { MeshVertex mv; };

struct MeshPixel {
    int textured;
    int mode;  // 0 model, 1 model added, 2 room opaque, 3 room soft, 4 room added, 5 solid, 6 shadow
    int colored;
    int translucent;
    float radius;
    float cd;
    float2 pad;
    float4 solid;
    float4 fog;  // x on, y start, z end
    float4 fog_near;
    float4 fog_far;
};
cbuffer MeshPixelConstants : register(b1) { MeshPixel mp; };

struct MeshIn {
    float3 pos : POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    float3 normal : NORMAL;
    float light : TEXCOORD1;
};

struct MeshOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    float light : TEXCOORD1;
    float z : TEXCOORD2;
};

MeshOut mesh_vertex(MeshIn v) {
    float3 c = mul(mv.view, float4(v.pos, 1.0)).xyz;
    float term = v.light;
    if (mv.room == 1) {
        float3 n = mul((float3x3)mv.view, v.normal);
        float nl = length(n);
        float pl = length(c);
        term = (nl > 0.0 && pl > 0.0) ? abs(dot(n, c)) / (nl * pl) : 1.0;
    }
    MeshOut o;
    o.light = mv.light.x + mv.light.y * term;
    o.uv = v.uv + mv.scroll;
    o.color = v.color * (255.0 / 128.0);
    o.z = c.z - mv.cd;
    float4 p = float4(mv.proj.x * c.x, mv.proj.y * c.y, mv.proj.z * c.z + mv.proj.w, c.z);
    if (mv.depth_bias != 0.0) {
        float zb = max(c.z - mv.depth_bias, 1.0e-4);
        p.z = (mv.proj.z + mv.proj.w / zb) * c.z;
    }
    o.pos = to_clip(p);
    return o;
}

float4 fog_at(float vz) {
    if (mp.fog.x < 0.5) return float4(0.0, 0.0, 0.0, 0.0);
    float z = vz + mp.cd;
    float span = mp.fog.z - mp.fog.y;
    float t = span > 1.0e-3 ? saturate((z - mp.fog.y) / max(span, 1.0e-3)) : (z >= mp.fog.z ? 1.0 : 0.0);
    return float4(lerp(mp.fog_near.rgb, mp.fog_far.rgb, t), saturate(lerp(mp.fog_near.a, mp.fog_far.a, t)));
}

float4 mesh_fragment(MeshOut v) : SV_Target {
    float4 fog = fog_at(v.z);
    float4 t = tex.Sample(smp, v.uv);
    if (mp.mode == 5) return mp.solid;
    if (mp.mode == 6) return float4(0.45, 0.45, 0.45, 1.0);
    if (mp.mode <= 1) {
        if (mp.textured == 0) {
            float zn = 0.5 + 0.5 * tanh(clamp(-v.z / mp.radius, -20.0, 20.0));
            float s = floor(145.0 + 80.0 * zn) / 255.0;
            return float4(s, s, min(1.0, s + 10.0 / 255.0), 1.0);
        }
        if (mp.colored == 1) t = min(t * v.color, 1.0);
        t.rgb = min(t.rgb * v.light, 1.0);
        if (t.a < 0.5 / 255.0) discard;
        t.rgb = mp.mode == 1 ? t.rgb * (1.0 - fog.a) : lerp(t.rgb, fog.rgb, fog.a);
        return t;
    }
    if (mp.textured != 1) t = float4(128.0 / 255.0, 128.0 / 255.0, 128.0 / 255.0, 1.0);
    if (t.a < 7.5 / 255.0) discard;
    bool opaque = (mp.mode == 2 || mp.mode == 3) ? (t.a >= 239.5 / 255.0 || mp.translucent == 0) : false;
    if (mp.mode == 2) {
        if (!opaque) discard;
        if (mp.translucent == 0 && t.a < 31.5 / 255.0) discard;
    } else if (opaque) {
        discard;
    }
    float3 c = t.rgb;
    if (mp.colored == 1) c *= v.color.rgb;
    c *= v.light;
    if (mp.mode == 4) {
        float k = t.a;
        if (mp.colored == 1) k *= min(1.0, v.color.a);
        return float4(c * k * (1.0 - fog.a), 1.0);
    }
    return float4(lerp(min(c, 1.0), fog.rgb, fog.a), mp.mode == 3 ? t.a : 1.0);
}

// ---- Effect quads, the fade and the overlays (image space) ----------------

struct ScreenConstants {
    float2 size;
    float2 pad;
    float4 depth;  // x proj z, y proj w, z camera distance
    int textured;
    int3 pad2;
};
cbuffer ScreenVertexConstants : register(b0) { ScreenConstants sv; };
cbuffer ScreenPixelConstants : register(b1) { ScreenConstants sp; };

struct ScreenIn {
    float3 pos : POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

struct ScreenOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

ScreenOut screen_vertex(ScreenIn v) {
    float cz = v.pos.z + sv.depth.z;
    ScreenOut o;
    o.pos = to_clip(float4(v.pos.x * 2.0 / sv.size.x - 1.0, v.pos.y * 2.0 / sv.size.y - 1.0,
                           sv.depth.x + sv.depth.y / cz, 1.0));
    o.uv = v.uv;
    o.color = v.color / 255.0;
    return o;
}

float4 screen_fragment(ScreenOut v) : SV_Target {
    float4 t = tex.Sample(smp, v.uv);
    if (sp.textured != 1) t = float4(1.0, 1.0, 1.0, 1.0);
    bool tinted = any(v.color < 254.5 / 255.0);
    if (tinted) t *= v.color;
    if (t.a < (tinted ? 1.5 : 7.5) / 255.0) discard;
    return t;
}

// ---- The full-screen triangle, and the depth for the development ----------

struct FullOut {
    float4 pos : SV_Position;
};

FullOut full_vertex(uint id : SV_VertexID) {
    FullOut o;
    float2 p = float2((float)((id << 1) & 2), (float)(id & 2));
    o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

Texture2D<float> depth_one : register(t0);
Texture2DMS<float> depth_many : register(t0);

float depth_copy(FullOut v) : SV_Target { return depth_one.Load(int3((int2)v.pos.xy, 0)); }
float depth_copy_ms(FullOut v) : SV_Target { return depth_many.Load((int2)v.pos.xy, 0); }
)hlsl";

inline constexpr const char* kNrShaders = R"hlsl(
Texture2D<float4> tex : register(t0);
SamplerState smp : register(s0);

struct NrConstants {
    float4x4 view_projection;
    float4x4 light_directions;
    float4x4 light_colours;
    float4 part_colour;      // rgb part colour, w the part's fog amount
    float4 part_alpha;       // x
    float4 light_x;
    float4 light_y;
    float4 light_z;
    float4 light_falloff;
    float4 light_colour[4];
    float4 ambient;
    float4 fog_colour;
    float4 fog_scroll;       // xy fog coefficients, zw uv scroll
    int4 alpha;              // x test, y function
    float4 alpha_ref;        // x
    float4 camera;           // the camera in the batch's coordinates (enhanced shading)
    int4 enhanced;           // x lighting: 0 model_lit, 1 effect models, 2 stage_lit; y specular on; z vertex alpha
    int4 texfn;              // x texture function, y cut-out alpha
    float4 recolour_low;
    float4 recolour_high;
    float4 sheen;            // xyz direction, w strength
    float4 sheen_power;      // x
};
cbuffer NrBuffer : register(b0) { NrConstants u; };

struct NrIn {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
    float4 colour : COLOR0;
};

struct NrOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 colour : COLOR0;
    float4 fog : COLOR1;
};

float4 to_clip(float4 p) {
    p.y = -p.y;
    p.z = 0.5 * (p.z + p.w);
    return p;
}

float4 clip_of(NrIn v) { return mul(u.view_projection, float4(v.position, 1.0)); }

// The vertex's place, uv and part fog; the colour is the caller's.
NrOut nr_start(NrIn v) {
    NrOut o;
    o.pos = to_clip(clip_of(v));
    o.uv = v.uv + u.fog_scroll.zw;
    o.colour = float4(0.0, 0.0, 0.0, 0.0);
    o.fog = saturate(float4(u.fog_colour.rgb, u.part_colour.w));
    return o;
}

float sheen_factor(float3 n) {
    float s = abs(dot(n, u.sheen.xyz)) * u.sheen.w;
    float f = s;
    int power = (int)ceil(clamp(u.sheen_power.x, 0.0, 128.0));
    [loop] for (int i = 0; i < power; ++i) f *= s;
    return f;
}

NrOut model_lit(NrIn v) {
    NrOut o = nr_start(v);
    float4 intensity = max(mul(u.light_directions, float4(v.normal, 1.0)), 0.0);
    float4 light = mul(u.light_colours, intensity) / 128.0;
    o.colour = saturate(float4(light.rgb * u.part_colour.rgb, u.part_alpha.x));
    return o;
}

NrOut model_lit_sheen(NrIn v) {
    NrOut o = nr_start(v);
    float4 intensity = saturate(mul(u.light_directions, float4(v.normal, 1.0)));
    float4 light = mul(u.light_colours, intensity) / 128.0;
    light.rgb *= sheen_factor(v.normal);
    o.colour = saturate(float4(light.rgb * u.part_colour.rgb, u.part_alpha.x));
    return o;
}

NrOut effect_model(NrIn v, float shine, float alpha) {
    NrOut o = nr_start(v);
    float4 intensity = saturate(mul(u.light_directions, float4(v.normal, 1.0)));
    float3 light = mul(u.light_colours, intensity).rgb * shine;
    o.colour = saturate(float4(light * u.part_colour.rgb * v.colour.rgb * (255.0 / 128.0), alpha));
    return o;
}

NrOut effect_model_lit(NrIn v) { return effect_model(v, 1.0, u.part_alpha.x); }
NrOut effect_model_vertex_alpha(NrIn v) { return effect_model(v, 1.0, v.colour.a * 255.0); }
NrOut effect_model_lit_sheen(NrIn v) { return effect_model(v, sheen_factor(v.normal), u.part_alpha.x); }
NrOut effect_model_vertex_alpha_sheen(NrIn v) { return effect_model(v, sheen_factor(v.normal), v.colour.a * 255.0); }

struct PointLights {
    float4 dx, dy, dz, atten, weight;
};

PointLights point_lights(float3 p, float3 n) {
    PointLights l;
    l.dx = u.light_x - p.x;
    l.dy = u.light_y - p.y;
    l.dz = u.light_z - p.z;
    l.atten = saturate(1.0 - (l.dx * l.dx + l.dy * l.dy + l.dz * l.dz) * u.light_falloff);
    l.weight = max((l.dx * n.x + l.dy * n.y + l.dz * n.z) * l.atten, 0.0);
    return l;
}

float4 stage_light(PointLights l, float4 colour) {
    float4 light = u.light_colour[0] * l.weight.x + u.light_colour[1] * l.weight.y + u.light_colour[2] * l.weight.z +
                   u.light_colour[3] * l.weight.w;
    return saturate(float4((light.rgb + u.ambient.rgb) * colour.rgb, u.part_alpha.x));
}

float4 distance_fog(NrIn v) {
    return saturate(float4(u.fog_colour.rgb, u.fog_scroll.x + u.fog_scroll.y / max(abs(clip_of(v).w), 1.0e-6)));
}

NrOut stage_lit(NrIn v) {
    NrOut o = nr_start(v);
    o.colour = stage_light(point_lights(v.position, v.normal), v.colour);
    o.fog = float4(0.0, 0.0, 0.0, 1.0);
    return o;
}

NrOut stage_lit_fog(NrIn v) {
    NrOut o = nr_start(v);
    o.colour = stage_light(point_lights(v.position, v.normal), v.colour);
    o.fog = distance_fog(v);
    return o;
}

bool alpha_passes(float a) {
    float r = u.alpha_ref.x;
    int func = u.alpha.x != 0 ? u.alpha.y : 0;
    if (func == 1) return false;
    if (func == 2) return a < r;
    if (func == 3) return a == r;
    if (func == 4) return a <= r;
    if (func == 5) return a > r;
    if (func == 6) return a != r;
    if (func == 7) return a >= r;
    return true;
}

// The PS2 texture functions (texfn.x), as in the Metal backend.
float4 texture_function(float4 t, float4 colour) {
    float4 c = t * colour * 2.0;
    int fn = u.texfn.x;
    if (fn == 1) c = t;
    else if (fn == 2) c = c + colour.a;
    else if (fn == 3) c = float4(c.rgb + colour.a, t.a);
    else if (fn == 4) {
        float4 rate = lerp(u.recolour_low, u.recolour_high, (t.r + t.g + t.b) * 0.66666666);
        c = float4(lerp(t.rgb, rate.rgb, rate.a), t.a) * colour * 2.0;
    } else if (fn == 5) c = float4(t.rgb, 1.0);
    if (u.texfn.y != 0) c.a = c.a >= 0.95 ? 1.0 : 0.0;
    return c;
}

float4 nr_texture(NrOut v) : SV_Target {
    float4 c = texture_function(tex.Sample(smp, v.uv), v.colour);
    if (!alpha_passes(c.a)) discard;
    return c;
}

float4 nr_texture_fog(NrOut v) : SV_Target {
    float4 c = texture_function(tex.Sample(smp, v.uv), v.colour);
    c.rgb = lerp(v.fog.rgb, c.rgb, v.fog.a);
    if (!alpha_passes(c.a)) discard;
    return c;
}

// ---- Enhanced shading: the same lights for every pixel, with highlights ---

struct NrPxOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 colour : COLOR0;
    float4 fog : COLOR1;
    float3 p : TEXCOORD1;
    float3 n : TEXCOORD2;
};

NrPxOut px_start(NrIn v, float4 fog) {
    NrPxOut o;
    o.pos = to_clip(clip_of(v));
    o.uv = v.uv + u.fog_scroll.zw;
    o.colour = v.colour;
    o.fog = fog;
    o.p = v.position;
    o.n = v.normal;
    return o;
}

NrPxOut model_lit_px(NrIn v) { return px_start(v, saturate(float4(u.fog_colour.rgb, u.part_colour.w))); }
NrPxOut stage_lit_px(NrIn v) { return px_start(v, float4(0.0, 0.0, 0.0, 1.0)); }
NrPxOut stage_lit_fog_px(NrIn v) { return px_start(v, distance_fog(v)); }

float4 px_light(NrPxOut v, out float3 spec) {
    spec = float3(0.0, 0.0, 0.0);
    float len = length(v.n);
    float3 n = len > 1.0e-6 ? v.n / max(len, 1.0e-6) : float3(0.0, 0.0, 1.0);
    float3 eye = normalize(u.camera.xyz - v.p);
    if (u.enhanced.x == 2) {
        PointLights l = point_lights(v.p, n);
        if (u.enhanced.y != 0) {
            [unroll] for (int i = 0; i < 4; ++i) {
                float3 to = float3(l.dx[i], l.dy[i], l.dz[i]);
                float d = length(to);
                to /= max(d, 1.0e-4);
                float h = max(dot(n, normalize(to + eye)), 1.0e-6);
                bool lit = d >= 1.0e-4 && l.atten[i] > 0.0 && dot(n, to) > 0.0;
                spec += lit ? u.light_colour[i].rgb * min(d, 64.0) * l.atten[i] * pow(h, 24.0) * 0.12 : 0.0;
            }
        }
        return stage_light(l, v.colour);
    }
    float4 lit = mul(u.light_directions, float4(n, 1.0));
    float sheen = u.sheen.w != 0.0 ? sheen_factor(n) : 1.0;
    bool effect = u.enhanced.x == 1;
    float unit = effect ? 1.0 : 1.0 / 128.0;
    float4 intensity = effect ? saturate(lit) : max(lit, 0.0);
    float3 light = mul(u.light_colours, intensity).rgb * unit * sheen;
    float4 colour = float4(light * u.part_colour.rgb, u.part_alpha.x);
    if (effect) {
        colour.rgb *= v.colour.rgb * (255.0 / 128.0);
        if (u.enhanced.z != 0) colour.a = v.colour.a * 255.0;
    }
    if (u.enhanced.y != 0) {
        [unroll] for (int i = 0; i < 3; ++i) {
            float3 to = u.light_directions[i].xyz;
            float d = length(to);
            to /= max(d, 1.0e-4);
            float h = max(dot(n, normalize(to + eye)), 1.0e-6);
            float3 of_light = float3(u.light_colours[0][i], u.light_colours[1][i], u.light_colours[2][i]);
            spec += d >= 1.0e-4 && lit[i] > 0.0 ? of_light * unit * d * pow(h, 32.0) * 0.4 : 0.0;
        }
        float rim = 1.0 - saturate(dot(n, eye));
        spec += colour.rgb * rim * rim * rim * 0.25;
    }
    return saturate(colour);
}

float4 px_shade(NrPxOut v, bool fog) {
    float3 spec;
    float4 lit = px_light(v, spec);
    float4 t = tex.Sample(smp, v.uv);
    float4 c = texture_function(t, lit);
    c.rgb += spec * t.a;
    if (fog) c.rgb = lerp(v.fog.rgb, c.rgb, v.fog.a);
    c = saturate(c);
    if (!alpha_passes(c.a)) discard;
    return c;
}

float4 nr_texture_px(NrPxOut v) : SV_Target { return px_shade(v, false); }
float4 nr_texture_fog_px(NrPxOut v) : SV_Target { return px_shade(v, true); }
)hlsl";

// The photo camera's development (CameraPost), from the OpenGL ES backend's
// passes. Pixel (x, y) is image column x, row y.
inline constexpr const char* kPostShaders = R"hlsl(
Texture2D<float4> src : register(t0);
Texture2D<float> depth_first : register(t0);
Texture2D<float> depth_second : register(t1);
SamplerState lin : register(s0);

struct FullOut {
    float4 pos : SV_Position;
};

float distance_of(float d, float2 proj) { return d >= 0.999999 ? -1.0 : proj.y / ((2.0 * d - 1.0) - proj.x); }

struct Focus {
    int2 size;
    float2 proj;
    float half_side;
};
cbuffer FocusConstants : register(b0) { Focus fc; };

float4 focus_fragment(FullOut v) : SV_Target {
    float2 cell = floor(v.pos.xy);
    float2 p = (float2)fc.size * 0.5 + (cell - 7.5) / 7.5 * fc.half_side;
    int2 at = (int2)clamp(p, 0.0, (float2)fc.size - 1.0);
    float z = distance_of(depth_first.Load(int3(at, 0)), fc.proj);
    uint n = z < 0.0 ? 0u : (uint)clamp(z * 16.0, 1.0, 4.0e9);
    return float4((float)(n & 255u), (float)((n >> 8) & 255u), (float)((n >> 16) & 255u), (float)(n >> 24)) / 255.0;
}

struct Dof {
    int2 size;
    float2 proj;
    float focus_mm;  // > 0 that distance, < 0 infinity
    float f;
    float k;
    float unit_mm;
    float px_per_mm;
    float max_r;
    int taps;
    int bright;
    float4 tap[64];  // two taps each
};
cbuffer DofConstants : register(b0) { Dof df; };

float dof_mm(float z) { return z < 0.0 ? -1.0 : max(z * df.unit_mm, df.f * 1.05); }

float dof_radius(float zmm) {
    float coc;
    if (df.focus_mm > 0.0) {
        float s = max(df.focus_mm, df.f * 1.05);
        coc = zmm < 0.0 ? df.k / (s - df.f) : df.k / (s - df.f) * abs(zmm - s) / zmm;
    } else {
        coc = zmm < 0.0 ? 0.0 : df.k / zmm;
    }
    return min(df.max_r, 0.5 * coc * df.px_per_mm);
}

float4 dof_fragment(FullOut v) : SV_Target {
    int2 p = (int2)v.pos.xy;
    float3 c0 = src.Load(int3(p, 0)).rgb;
    float zp = dof_mm(distance_of(depth_second.Load(int3(p, 0)), df.proj));
    float r = dof_radius(zp);
    if (r < 0.5) return float4(c0, 1.0);
    int n = clamp((int)(r * r * 1.5) + 4, 4, df.taps);
    float3 sum = float3(0.0, 0.0, 0.0);
    float weights = 0.0;
    [loop] for (int t = 0; t < n; ++t) {
        float4 pair = df.tap[t / 2];
        float2 d = ((t & 1) == 0 ? pair.xy : pair.zw) * r;
        int2 q = clamp(p + (int2)round(d), int2(0, 0), df.size - 1);
        float zq = dof_mm(distance_of(depth_second.Load(int3(q, 0)), df.proj));
        float rq = dof_radius(zq);
        // A nearer pixel reaches over this one; a farther one no further than this one's own circle.
        bool nearer = zq >= 0.0 && (zp < 0.0 || zq < zp);
        float reach = nearer ? rq : min(rq, r);
        if (reach + 0.5 >= length(d)) {
            float3 c = src.Load(int3(q, 0)).rgb;
            float w = 1.0;
            if (df.bright == 1) w += 8.0 * max(0.0, dot(c, float3(0.2126, 0.7152, 0.0722)) - 0.75);
            sum += w * c;
            weights += w;
        }
    }
    return float4(weights > 0.0 ? sum / max(weights, 1.0e-6) : c0, 1.0);
}

struct Look {
    int2 size;
    float k;
    float fringe;
    int pol;
    float pol_strength;
    float ring;
    float sat;
    float4 tint;
    int cinema;
    float vignette;
    float sigma;
    int grain;
    int chroma;
    uint seed;
    uint2 pad;
};
cbuffer LookConstants : register(b0) { Look lk; };
cbuffer Curves : register(b1) { uint4 curves[64]; };  // 256 entries, rgb in the low bytes

float curve(int i, uint shift) { return (float)((curves[i / 4][i % 4] >> shift) & 255u); }
float s2l(float v) { return v <= 0.04045 ? v / 12.92 : pow(max((v + 0.055) / 1.055, 0.0), 2.4); }
float l2s(float v) {
    v = saturate(v);
    return v <= 0.0031308 ? v * 12.92 : 1.055 * pow(max(v, 1.0e-9), 1.0 / 2.4) - 0.055;
}
uint hash_of(uint x, uint y, uint seed) {
    uint h = (x * 0x8DA6B343u) ^ (y * 0xD8163841u) ^ (seed * 0xCB1AB31Fu);
    h ^= h >> 13;
    h *= 0x5BD1E995u;
    h ^= h >> 15;
    return h;
}
float noise_of(uint h) { return ((float)(h & 0xFFFFu) + (float)(h >> 16)) / 65535.0 - 1.0; }

float4 look_fragment(FullOut v) : SV_Target {
    float2 xy = floor(v.pos.xy);
    float2 size = (float2)lk.size;
    float2 c = size * 0.5;
    float hd = length(c);
    float2 d = (xy + 0.5 - c) / hd;
    float3 col;
    if (lk.k == 0.0 && lk.fringe == 0.0) {
        col = src.Load(int3((int2)xy, 0)).rgb;
    } else {
        float scale = (1.0 + lk.k * dot(d, d)) / (1.0 + lk.k);
        col.g = src.SampleLevel(lin, (c + d * scale * hd) / size, 0.0).g;
        col.r = src.SampleLevel(lin, (c + d * scale * (1.0 + lk.fringe) * hd) / size, 0.0).r;
        col.b = src.SampleLevel(lin, (c + d * scale * (1.0 - lk.fringe) * hd) / size, 0.0).b;
    }
    const float3 weights = float3(0.2126, 0.7152, 0.0722);
    if (lk.pol == 1) {
        float hi = max(col.r, max(col.g, col.b));
        float lo = min(col.r, min(col.g, col.b));
        float saturation = hi > 1.0e-3 ? (hi - lo) / max(hi, 1.0e-3) : 0.0;
        float glare = smoothstep(0.55, 0.95, dot(col, weights)) * (1.0 - saturation);
        float sky = saturate((col.b - max(col.r, col.g)) / max(col.b, 1.0e-3)) * smoothstep(0.25, 0.7, col.b);
        float polarized = clamp(0.15 + 0.85 * glare + 0.6 * sky, 0.0, 0.95);
        float light = 0.5 * (xy.x / size.x - 0.5) + 0.3 * (xy.y / size.y - 0.5);
        float s = sin(lk.ring - light);
        float held = lk.pol_strength * polarized * s * s;
        float3 linear_rgb = float3(s2l(col.r), s2l(col.g), s2l(col.b)) * (1.0 - held);
        float l = dot(linear_rgb, weights);
        linear_rgb = l + (linear_rgb - l) * (1.0 + 0.8 * held);
        col = float3(l2s(linear_rgb.r), l2s(linear_rgb.g), l2s(linear_rgb.b));
    }
    int3 i = (int3)clamp(col * 255.0 + 0.5, 0.0, 255.0);
    float3 w = float3(curve(i.r, 0u), curve(i.g, 8u), curve(i.b, 16u));
    float luma = dot(w, weights);
    if (lk.sat != 0.0) w = luma + (w - luma) * (1.0 + lk.sat);
    if (lk.cinema == 1) {
        float t = luma / 255.0;
        w.r *= 0.92 + 0.16 * t;
        w.b *= 1.08 - 0.18 * t;
    } else {
        w *= lk.tint.rgb;
    }
    if (lk.vignette > 0.0) {
        float2 off = xy - c;
        float rr = dot(off, off) / dot(c, c);
        w *= 1.0 - lk.vignette * rr * sqrt(rr);
    }
    if (lk.sigma > 0.0) {
        float shade = 1.3 - 0.7 * saturate(luma / 255.0);
        uint gx = (uint)xy.x / (uint)lk.grain;
        uint gy = (uint)xy.y / (uint)lk.grain;
        w += noise_of(hash_of(gx, gy, lk.seed)) * lk.sigma * shade;
        if (lk.chroma == 1) {
            w.r += noise_of(hash_of(gx, gy, lk.seed ^ 0x9E3779B9u)) * lk.sigma * 0.6 * shade;
            w.b += noise_of(hash_of(gx, gy, lk.seed ^ 0x7F4A7C15u)) * lk.sigma * 0.6 * shade;
        }
    }
    return float4(saturate((w + 0.5) / 255.0), 1.0);
}

struct Sharpen {
    int2 size;
    float amount;
};
cbuffer SharpenConstants : register(b0) { Sharpen sh; };

float4 sharpen_fragment(FullOut v) : SV_Target {
    int2 p = (int2)v.pos.xy;
    float3 c = src.Load(int3(p, 0)).rgb;
    if (p.x == 0 || p.y == 0 || p.x == sh.size.x - 1 || p.y == sh.size.y - 1) return float4(c, 1.0);
    float3 around = src.Load(int3(p + int2(1, 0), 0)).rgb + src.Load(int3(p - int2(1, 0), 0)).rgb +
                    src.Load(int3(p + int2(0, 1), 0)).rgb + src.Load(int3(p - int2(0, 1), 0)).rgb;
    return float4(saturate(c + sh.amount * (c - around * 0.25)), 1.0);
}
)hlsl";

}  // namespace dmcviewer::d3d11
