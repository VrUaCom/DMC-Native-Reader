// The Direct3D 11 view backend (Windows): draws render_view's GpuViewFrame on
// the graphics chip and reads the pixels back, with the passes, blending,
// depth and stencil rules of the Metal backend (apple/metal_view_backend.mm)
// and of the OpenGL ES 3 one (android/gles_view_backend.cpp). What a batch
// looks like is the core's (view_gpu.h, nr_draw); the constants and their
// rules are shared with Metal (gpu_native.h).
//
// d3d11.dll and the shader compiler are loaded when the backend starts: the
// Reader opens without them and draws in software.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include "d3d11_view_backend.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../gpu_native.h"
#include "d3d11_shaders.h"
#include "dmcresource/view_gpu.h"

namespace dmcviewer {
namespace {

using namespace dmcresource::gpu_native;
using dmcresource::GpuBatch;
using dmcresource::GpuBatchKind;
using dmcresource::GpuScreenVertex;
using dmcresource::GpuVertex;
using dmcresource::GpuViewFrame;
using dmcresource::ImagePreview;
using dmcresource::RgbaImage;

// A COM reference.
template <typename T>
class Ref final {
public:
    Ref() = default;
    Ref(const Ref& other) : p_(other.p_) { if (p_ != nullptr) p_->AddRef(); }
    Ref(Ref&& other) noexcept : p_(std::exchange(other.p_, nullptr)) {}
    Ref& operator=(Ref other) noexcept { std::swap(p_, other.p_); return *this; }
    ~Ref() { reset(); }
    void reset() { if (T* old = std::exchange(p_, nullptr)) old->Release(); }
    // For a function that returns a new reference through a pointer.
    T** put() { reset(); return &p_; }
    [[nodiscard]] T* get() const noexcept { return p_; }
    T* operator->() const noexcept { return p_; }
    explicit operator bool() const noexcept { return p_ != nullptr; }

private:
    T* p_{};
};

struct Layout final {
    const D3D11_INPUT_ELEMENT_DESC* elements{};
    UINT count{};
    UINT stride{};
};

constexpr UINT at(std::size_t offset) { return static_cast<UINT>(offset); }

constexpr D3D11_INPUT_ELEMENT_DESC kMeshElements[] = {
    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, at(offsetof(GpuVertex, x)), D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, at(offsetof(GpuVertex, u)), D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, at(offsetof(GpuVertex, rgba)), D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, at(offsetof(GpuVertex, nx)), D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, at(offsetof(GpuVertex, light)), D3D11_INPUT_PER_VERTEX_DATA, 0},
};
constexpr D3D11_INPUT_ELEMENT_DESC kScreenElements[] = {
    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, at(offsetof(GpuScreenVertex, x)), D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, at(offsetof(GpuScreenVertex, u)), D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, at(offsetof(GpuScreenVertex, rgba)), D3D11_INPUT_PER_VERTEX_DATA, 0},
};
constexpr Layout kMeshLayout{kMeshElements, 5U, sizeof(GpuVertex)};
constexpr Layout kNrLayout{kMeshElements, 4U, sizeof(GpuVertex)};
constexpr Layout kScreenLayout{kScreenElements, 3U, sizeof(GpuScreenVertex)};

constexpr DXGI_FORMAT kColour = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr UINT kRenderAndRead = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

struct Target final {
    Ref<ID3D11Texture2D> texture;
    Ref<ID3D11RenderTargetView> draw;
    Ref<ID3D11ShaderResourceView> read;
    explicit operator bool() const noexcept { return static_cast<bool>(texture); }
};

class D3d11ViewBackend final : public dmcresource::GpuViewBackend {
public:
    void allow_emulated(bool allowed) { emulated_ = allowed; }

    bool draw(const GpuViewFrame& frame, RgbaImage& image) override {
        const std::lock_guard lock{mutex_};
        if (frame.width <= 0 || frame.height <= 0 || !initialize()) return false;
        const bool ok = draw_frame(frame, image);
        if (!ok && ++failures_ >= 8U) failed_ = true;
        if (ok) failures_ = 0U;
        return ok;
    }

    std::string describe() override {
        const std::lock_guard lock{mutex_};
        return initialize() ? "Direct3D 11 / " + chip_ : std::string{};
    }

    dmcresource::GpuCapabilities capabilities() override {
        const std::lock_guard lock{mutex_};
        if (!initialize()) return {};
        return {static_cast<int>(samples_for(8)), 16.0F};
    }

private:
    struct Texture final {
        Ref<ID3D11ShaderResourceView> view;
        const void* data{};
        std::uint64_t signature{};
        std::uint64_t last_frame{};
        std::size_t bytes{};
    };
    struct VertexShader final {
        Ref<ID3D11VertexShader> shader;
        Ref<ID3D11InputLayout> layout;
    };

    // ---- The device --------------------------------------------------------------

    bool initialize() {
        if (failed_) return false;
        if (device_) return true;
        failed_ = !start();
        if (failed_) {
            context_.reset();
            device_.reset();
        }
        return !failed_;
    }

    bool start() {
        const HMODULE d3d = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const HMODULE compiler = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (d3d == nullptr || compiler == nullptr) return false;
        const auto create = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(
            reinterpret_cast<void*>(GetProcAddress(d3d, "D3D11CreateDevice")));
        compile_ = reinterpret_cast<pD3DCompile>(reinterpret_cast<void*>(GetProcAddress(compiler, "D3DCompile")));
        if (create == nullptr || compile_ == nullptr) return false;
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        const auto open = [&](D3D_DRIVER_TYPE type) {
            return SUCCEEDED(create(nullptr, type, nullptr, 0U, &level, 1U, D3D11_SDK_VERSION, device_.put(), nullptr,
                                    context_.put()));
        };
        if (!open(D3D_DRIVER_TYPE_HARDWARE) && (!emulated_ || !open(D3D_DRIVER_TYPE_WARP))) return false;
        if (!name_chip()) return false;

        for (const auto& [vertex, layout] : {std::pair{"mesh_vertex", &kMeshLayout}, std::pair{"screen_vertex", &kScreenLayout}})
            if (vertex_shader(vertex, *layout) == nullptr) return false;
        if (vertex_shader("full_vertex", Layout{}) == nullptr || pixel_shader("mesh_fragment") == nullptr ||
            pixel_shader("screen_fragment") == nullptr) return false;
        // The NR pairs, now: a shader the driver refuses is named in Info.
        for (const char* vertex : {"model_lit", "model_lit_sheen", "effect_model_lit", "effect_model_vertex_alpha",
                                   "effect_model_lit_sheen", "effect_model_vertex_alpha_sheen", "stage_lit", "stage_lit_fog"})
            (void)vertex_shader(vertex, kNrLayout);
        for (const char* pixel : {"nr_texture", "nr_texture_fog"}) (void)pixel_shader(pixel);
        if (emulated_) {  // tests: every other one too
            for (const char* vertex : {"model_lit_px", "stage_lit_px", "stage_lit_fog_px"}) (void)vertex_shader(vertex, kNrLayout);
            for (const char* pixel : {"nr_texture_px", "nr_texture_fog_px", "depth_copy", "depth_copy_ms", "focus_fragment",
                                      "dof_fragment", "look_fragment", "sharpen_fragment"}) (void)pixel_shader(pixel);
        }

        D3D11_RASTERIZER_DESC r{};
        r.FillMode = D3D11_FILL_SOLID;
        r.CullMode = D3D11_CULL_NONE;
        r.DepthClipEnable = TRUE;
        r.MultisampleEnable = TRUE;
        if (FAILED(device_->CreateRasterizerState(&r, raster_.put()))) return false;

        // A 1x1 white texture for draws without one (the shaders ignore it).
        const std::uint32_t white = 0xFFFFFFFFU;
        D3D11_TEXTURE2D_DESC d = texture_desc(1U, 1U, kColour, 1U, D3D11_BIND_SHADER_RESOURCE);
        const D3D11_SUBRESOURCE_DATA texel{&white, 4U, 0U};
        Ref<ID3D11Texture2D> blank;
        return SUCCEEDED(device_->CreateTexture2D(&d, &texel, blank.put())) &&
               SUCCEEDED(device_->CreateShaderResourceView(blank.get(), nullptr, blank_.put()));
    }

    // The chip's name; false for Microsoft's software one unless it was asked for.
    bool name_chip() {
        Ref<IDXGIDevice> dxgi;
        Ref<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC desc{};
        if (FAILED(device_->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(dxgi.put()))) ||
            FAILED(dxgi->GetAdapter(adapter.put())) || FAILED(adapter->GetDesc(&desc))) return false;
        char name[256]{};
        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof name - 1, nullptr, nullptr);
        chip_ = name;
        constexpr UINT microsoft = 0x1414U, basic_render = 0x8CU;
        return emulated_ || desc.VendorId != microsoft || desc.DeviceId != basic_render;
    }

    Ref<ID3DBlob> compile(const char* entry, const char* target) {
        const std::string name{entry};
        const bool nr = name.starts_with("nr_") || name.starts_with("model_") || name.starts_with("effect_") || name.starts_with("stage_");
        const bool post = name == "focus_fragment" || name == "dof_fragment" || name == "look_fragment" || name == "sharpen_fragment";
        const char* source = nr ? d3d11::kNrShaders : post ? d3d11::kPostShaders : d3d11::kSceneShaders;
        Ref<ID3DBlob> code, log;
        const HRESULT made = compile_(source, std::strlen(source), entry, nullptr, nullptr, entry, target,
                                      D3DCOMPILE_OPTIMIZATION_LEVEL2, 0U, code.put(), log.put());
        if (SUCCEEDED(made)) {
            ++compiled_;
            return code;
        }
        ++refused_;
        if (first_refusal_.empty()) {
            first_refusal_ = name + ": ";
            if (log) first_refusal_.append(static_cast<const char*>(log->GetBufferPointer()), log->GetBufferSize());
            while (!first_refusal_.empty() && (first_refusal_.back() == '\0' || first_refusal_.back() == '\n')) first_refusal_.pop_back();
        }
        return {};
    }

    const VertexShader* vertex_shader(const char* name, const Layout& layout) {
        const auto [slot, fresh] = vertex_shaders_.try_emplace(name);
        VertexShader& made = slot->second;
        if (fresh) {
            const auto code = compile(name, "vs_5_0");
            if (code && SUCCEEDED(device_->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, made.shader.put())) &&
                layout.count > 0U &&
                FAILED(device_->CreateInputLayout(layout.elements, layout.count, code->GetBufferPointer(), code->GetBufferSize(),
                                                  made.layout.put())))
                made.shader.reset();
        }
        return made.shader ? &made : nullptr;
    }

    ID3D11PixelShader* pixel_shader(const char* name) {
        const auto [slot, fresh] = pixel_shaders_.try_emplace(name);
        if (fresh) {
            if (const auto code = compile(name, "ps_5_0"))
                (void)device_->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, slot->second.put());
        }
        return slot->second.get();
    }

    // ---- States -------------------------------------------------------------------

    void set_blend(Blend blend, bool write_alpha = false) {
        auto& slot = blends_[static_cast<int>(blend) | (write_alpha ? 16 : 0)];
        if (!slot) {
            D3D11_BLEND_DESC d{};
            auto& t = d.RenderTarget[0];
            // The cleared alpha (1) stays: the pixels come back opaque.
            t.RenderTargetWriteMask = write_alpha ? D3D11_COLOR_WRITE_ENABLE_ALL
                                                  : D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
            t.BlendEnable = blend != Blend::none;
            t.SrcBlend = D3D11_BLEND_ONE;
            t.DestBlend = D3D11_BLEND_ONE;
            t.BlendOp = D3D11_BLEND_OP_ADD;
            t.SrcBlendAlpha = D3D11_BLEND_ONE;
            t.DestBlendAlpha = D3D11_BLEND_ZERO;
            t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            switch (blend) {
                case Blend::none: t.DestBlend = D3D11_BLEND_ZERO; break;
                case Blend::alpha:
                    t.SrcBlend = D3D11_BLEND_SRC_ALPHA;
                    t.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
                    break;
                case Blend::sub_src_alpha: t.BlendOp = D3D11_BLEND_OP_REV_SUBTRACT; [[fallthrough]];
                case Blend::add_src_alpha: t.SrcBlend = D3D11_BLEND_SRC_ALPHA; break;
                case Blend::sub_one: t.BlendOp = D3D11_BLEND_OP_REV_SUBTRACT; break;
                case Blend::add_one: break;
                case Blend::multiply:
                    t.SrcBlend = D3D11_BLEND_ZERO;
                    t.DestBlend = D3D11_BLEND_SRC_COLOR;
                    break;
            }
            (void)device_->CreateBlendState(&d, slot.put());
        }
        const float factor[4]{};
        context_->OMSetBlendState(slot.get(), factor, 0xFFFFFFFFU);
    }

    // depth: 0 off, 1 less, 2 less-equal; stencil: the shadow's once-per-pixel count.
    void set_depth(int depth, bool write, bool stencil) {
        auto& slot = depths_[depth | (write ? 4 : 0) | (stencil ? 8 : 0)];
        if (!slot) {
            D3D11_DEPTH_STENCIL_DESC d{};
            d.DepthEnable = depth != 0;
            d.DepthFunc = depth == 1 ? D3D11_COMPARISON_LESS : D3D11_COMPARISON_LESS_EQUAL;
            d.DepthWriteMask = write ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
            d.StencilEnable = stencil;
            d.StencilReadMask = 0xFFU;
            d.StencilWriteMask = 0xFFU;
            d.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_INCR_SAT, D3D11_COMPARISON_EQUAL};
            d.BackFace = d.FrontFace;
            (void)device_->CreateDepthStencilState(&d, slot.put());
        }
        context_->OMSetDepthStencilState(slot.get(), 0U);
    }

    void set_sampler(bool smooth, const dmcresource::GpuViewOptions& options, bool clamped = false) {
        const int anisotropy = smooth && !clamped ? std::clamp(options.anisotropy, 1, 16) : 1;
        auto& slot = samplers_[(smooth ? 1 : 0) | (options.mipmaps ? 2 : 0) | (anisotropy << 2) | (clamped ? 256 : 0)];
        if (!slot) {
            D3D11_SAMPLER_DESC d{};
            d.Filter = anisotropy > 1 ? D3D11_FILTER_ANISOTROPIC
                       : smooth       ? D3D11_FILTER_MIN_MAG_MIP_LINEAR
                                      : D3D11_FILTER_MIN_MAG_MIP_POINT;
            d.AddressU = d.AddressV = d.AddressW = clamped ? D3D11_TEXTURE_ADDRESS_CLAMP : D3D11_TEXTURE_ADDRESS_WRAP;
            d.MaxAnisotropy = static_cast<UINT>(anisotropy);
            d.ComparisonFunc = D3D11_COMPARISON_NEVER;
            d.MaxLOD = options.mipmaps && !clamped ? D3D11_FLOAT32_MAX : 0.0F;
            (void)device_->CreateSamplerState(&d, slot.put());
        }
        ID3D11SamplerState* const samplers[] = {slot.get()};
        context_->PSSetSamplers(0U, 1U, samplers);
    }

    // ---- Resources ----------------------------------------------------------------

    static D3D11_TEXTURE2D_DESC texture_desc(UINT width, UINT height, DXGI_FORMAT format, UINT samples, UINT bind) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = width;
        d.Height = height;
        d.MipLevels = 1U;
        d.ArraySize = 1U;
        d.Format = format;
        d.SampleDesc.Count = samples;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = bind;
        return d;
    }

    Target target(int width, int height, DXGI_FORMAT format, UINT samples = 1U) {
        Target made;
        const auto d = texture_desc(static_cast<UINT>(width), static_cast<UINT>(height), format, samples, kRenderAndRead);
        if (FAILED(device_->CreateTexture2D(&d, nullptr, made.texture.put())) ||
            FAILED(device_->CreateRenderTargetView(made.texture.get(), nullptr, made.draw.put())) ||
            FAILED(device_->CreateShaderResourceView(made.texture.get(), nullptr, made.read.put()))) return {};
        return made;
    }

    Ref<ID3D11Texture2D> staging(int width, int height) {
        auto d = texture_desc(static_cast<UINT>(width), static_cast<UINT>(height), kColour, 1U, 0U);
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Ref<ID3D11Texture2D> made;
        (void)device_->CreateTexture2D(&d, nullptr, made.put());
        return made;
    }

    UINT samples_for(int wanted) const {
        for (const int n : {std::min(wanted, 8), 4, 2}) {
            UINT colour = 0U, depth = 0U;
            const UINT count = static_cast<UINT>(n);
            if (n > 1 && n <= wanted && SUCCEEDED(device_->CheckMultisampleQualityLevels(kColour, count, &colour)) && colour > 0U &&
                SUCCEEDED(device_->CheckMultisampleQualityLevels(DXGI_FORMAT_D32_FLOAT_S8X24_UINT, count, &depth)) && depth > 0U)
                return count;
        }
        return 1U;
    }

    bool ensure_target(int width, int height, int msaa) {
        const UINT samples = samples_for(msaa);
        if (color_ && width_ == width && height_ == height && samples_ == samples) return true;
        color_ = resolve_ = ping_ = pong_ = depth_single_ = {};
        depth_.reset();
        depth_draw_.reset();
        depth_read_.reset();
        readback_.reset();
        width_ = width;
        height_ = height;
        samples_ = samples;
        color_ = target(width, height, kColour, samples);
        if (samples > 1U) resolve_ = target(width, height, kColour);
        const auto d = texture_desc(static_cast<UINT>(width), static_cast<UINT>(height), DXGI_FORMAT_R32G8X24_TYPELESS, samples,
                                    D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE);
        D3D11_DEPTH_STENCIL_VIEW_DESC dsv{};
        dsv.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        dsv.ViewDimension = samples > 1U ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        srv.ViewDimension = samples > 1U ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
        if (samples == 1U) srv.Texture2D.MipLevels = 1U;
        readback_ = staging(width, height);
        const bool ok = color_ && (samples == 1U || resolve_) && readback_ &&
                        SUCCEEDED(device_->CreateTexture2D(&d, nullptr, depth_.put())) &&
                        SUCCEEDED(device_->CreateDepthStencilView(depth_.get(), &dsv, depth_draw_.put())) &&
                        SUCCEEDED(device_->CreateShaderResourceView(depth_.get(), &srv, depth_read_.put()));
        if (!ok) color_ = {};
        return ok;
    }

    ID3D11ShaderResourceView* texture(const ImagePreview* image) {
        if (image == nullptr || !image->available() || image->width > 16384U || image->height > 16384U) return nullptr;
        Texture& entry = textures_[image];
        const auto signature = texel_signature(*image);
        if (!entry.view || entry.data != image->rgba8.data() || entry.signature != signature) {
            entry.view.reset();
            auto d = texture_desc(image->width, image->height, kColour, 1U, kRenderAndRead);
            d.MipLevels = 0U;
            d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
            Ref<ID3D11Texture2D> made;
            if (FAILED(device_->CreateTexture2D(&d, nullptr, made.put()))) return nullptr;
            context_->UpdateSubresource(made.get(), 0U, nullptr, image->rgba8.data(), image->width * 4U, 0U);
            if (FAILED(device_->CreateShaderResourceView(made.get(), nullptr, entry.view.put()))) return nullptr;
            context_->GenerateMips(entry.view.get());
            texture_bytes_ -= entry.bytes;
            entry.bytes = image->rgba8.size() * 4U / 3U;
            texture_bytes_ += entry.bytes;
            entry.data = image->rgba8.data();
            entry.signature = signature;
        }
        entry.last_frame = frame_number_;
        return entry.view.get();
    }

    void trim_textures() {
        constexpr std::size_t budget = 1024U * 1024U * 1024U;
        for (auto it = textures_.begin(); it != textures_.end();) {
            const bool stale = frame_number_ - it->second.last_frame > 900U;
            const bool over = texture_bytes_ > budget && it->second.last_frame != frame_number_;
            if (stale || over) {
                texture_bytes_ -= it->second.bytes;
                it = textures_.erase(it);
            } else {
                ++it;
            }
        }
    }

    // Vertices of this frame, in one buffer that grows.
    bool set_vertices(const void* data, std::size_t bytes, UINT stride) {
        if (!vertices_ || vertices_size_ < bytes) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = static_cast<UINT>(std::max<std::size_t>(bytes + bytes / 2U, 65536U));
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(device_->CreateBuffer(&d, nullptr, vertices_.put()))) return false;
            vertices_size_ = d.ByteWidth;
        }
        D3D11_MAPPED_SUBRESOURCE to{};
        if (FAILED(context_->Map(vertices_.get(), 0U, D3D11_MAP_WRITE_DISCARD, 0U, &to))) return false;
        std::memcpy(to.pData, data, bytes);
        context_->Unmap(vertices_.get(), 0U);
        bind_vertices(vertices_.get(), stride);
        return true;
    }

    void bind_vertices(ID3D11Buffer* buffer, UINT stride) {
        const UINT offset = 0U;
        context_->IASetVertexBuffers(0U, 1U, &buffer, &stride, &offset);
    }

    // A constant buffer with `value`; `which` keeps the ones bound together apart.
    template <typename T>
    ID3D11Buffer* constants(int which, const T& value) {
        constexpr std::size_t size = (sizeof(T) + 15U) / 16U * 16U;
        auto& slot = constants_[{which, size}];
        std::array<std::byte, size> bytes{};
        std::memcpy(bytes.data(), &value, sizeof(T));
        if (!slot) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = static_cast<UINT>(size);
            d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            (void)device_->CreateBuffer(&d, nullptr, slot.put());
        }
        if (slot) context_->UpdateSubresource(slot.get(), 0U, nullptr, bytes.data(), 0U, 0U);
        return slot.get();
    }

    void vertex_constants(ID3D11Buffer* buffer) { context_->VSSetConstantBuffers(0U, 1U, &buffer); }
    void pixel_constants(UINT slot, ID3D11Buffer* buffer) { context_->PSSetConstantBuffers(slot, 1U, &buffer); }

    void set_shaders(const VertexShader& vertex, ID3D11PixelShader* pixel) {
        context_->IASetInputLayout(vertex.layout.get());
        context_->VSSetShader(vertex.shader.get(), nullptr, 0U);
        context_->PSSetShader(pixel, nullptr, 0U);
    }

    void set_texture(ID3D11ShaderResourceView* view) {
        ID3D11ShaderResourceView* const views[] = {view != nullptr ? view : blank_.get()};
        context_->PSSetShaderResources(0U, 1U, views);
    }

    void set_viewport(int width, int height) {
        const D3D11_VIEWPORT v{0.0F, 0.0F, static_cast<float>(width), static_cast<float>(height), 0.0F, 1.0F};
        context_->RSSetViewports(1U, &v);
    }

    // ---- Drawing ------------------------------------------------------------------

    bool draw_nr(const GpuBatch& batch, dmcresource::GpuPass pass, bool smooth, Blend blend, const GpuViewFrame& frame,
                 const std::array<float, 16>& view) {
        const auto d = dmcresource::nr_draw(batch, pass, frame);
        if (!d.drawn()) return false;
        const bool enhanced = frame.options.shading != 0;
        const char* vertex_name = enhanced ? nr_enhanced_function(d.vertex) : nr_function(d.vertex);
        const char* pixel_name = enhanced ? nr_enhanced_function(d.fragment) : nr_function(d.fragment);
        if (vertex_name == nullptr || pixel_name == nullptr) return false;
        const VertexShader* vertex = vertex_shader(vertex_name, kNrLayout);
        ID3D11PixelShader* pixel = pixel_shader(pixel_name);
        if (vertex == nullptr || pixel == nullptr) return false;
        ID3D11Buffer* u = constants(0, nr_uniforms(d, batch, frame, view, blend));
        set_shaders(*vertex, pixel);
        vertex_constants(u);
        pixel_constants(0U, u);
        set_blend(blend);
        set_texture(texture(batch.texture));
        set_sampler(smooth && !batch.nearest, frame.options);
        context_->Draw(batch.count, batch.first);
        ++nr_batches_;
        for (const auto shader : {d.vertex, d.fragment})
            if (std::ranges::find(used_, shader) == used_.end()) used_.push_back(shader);
        return true;
    }

    void draw_mesh(const MeshVertexUniforms& vu, const MeshFragmentUniforms& fu, Blend blend, ID3D11ShaderResourceView* image,
                   bool smooth, const GpuViewFrame& frame, UINT first, UINT count) {
        set_shaders(*vertex_shader("mesh_vertex", kMeshLayout), pixel_shader("mesh_fragment"));
        vertex_constants(constants(0, vu));
        pixel_constants(1U, constants(1, fu));
        set_blend(blend);
        set_texture(image);
        set_sampler(smooth, frame.options);
        context_->Draw(count, first);
    }

    void draw_batch(const GpuBatch& batch, int mode, bool smooth, Blend blend, const GpuViewFrame& frame, MeshVertexUniforms& vu,
                    MeshFragmentUniforms& fu, dmcresource::GpuPass pass) {
        if (draw_nr(batch, pass, smooth, blend, frame, vu.view)) return;
        ++reader_batches_;
        ID3D11ShaderResourceView* image = texture(batch.texture);
        fu.textured = image != nullptr ? 1 : 0;
        fu.mode = mode;
        fu.colored = batch.colored ? 1 : 0;
        fu.translucent = batch.translucent ? 1 : 0;
        vu.light = {batch.light_base, batch.light_gain};
        vu.scroll = scroll_of(batch, frame);
        draw_mesh(vu, fu, blend, image, smooth && !batch.nearest, frame, batch.first, batch.count);
    }

    static std::vector<GpuVertex> plain(const std::vector<dmcresource::Vec3>& points) {
        std::vector<GpuVertex> out(points.size());
        for (std::size_t i = 0U; i < points.size(); ++i) {
            out[i].x = points[i].x;
            out[i].y = points[i].y;
            out[i].z = points[i].z;
        }
        return out;
    }

    void draw_screen(const GpuScreenVertex* vertices, std::size_t count, const ImagePreview* image, Blend blend,
                     const GpuViewFrame& frame) {
        if (count == 0U || !set_vertices(vertices, count * sizeof(GpuScreenVertex), sizeof(GpuScreenVertex))) return;
        ID3D11ShaderResourceView* view = texture(image);
        ScreenUniforms su{};
        su.size = {static_cast<float>(frame.width), static_cast<float>(frame.height)};
        su.depth = {frame.projection[2], frame.projection[3], frame.camera_distance, 0.0F};
        su.textured = view != nullptr ? 1 : 0;
        ID3D11Buffer* u = constants(0, su);
        set_shaders(*vertex_shader("screen_vertex", kScreenLayout), pixel_shader("screen_fragment"));
        vertex_constants(u);
        pixel_constants(1U, u);
        set_blend(blend);
        set_texture(view);
        set_sampler(true, frame.options);
        context_->Draw(static_cast<UINT>(count), 0U);
    }

    static std::array<GpuScreenVertex, 6> rectangle(float x0, float y0, float x1, float y1, float z, const std::array<float, 4>& colour) {
        const GpuScreenVertex a{x0, y0, z, 0.0F, 0.0F, colour}, b{x1, y0, z, 1.0F, 0.0F, colour}, c{x1, y1, z, 1.0F, 1.0F, colour},
            d{x0, y1, z, 0.0F, 1.0F, colour};
        return {a, b, c, a, c, d};
    }

    // The lines, crosses and labels (no depth test).
    void draw_overlay(const GpuViewFrame& frame, float z) {
        std::vector<GpuScreenVertex> lines = frame.overlay.triangles;
        for (auto& v : lines) v.z = z;
        draw_screen(lines.data(), lines.size(), nullptr, Blend::alpha, frame);
        for (const auto& label : frame.overlay.labels) {
            const auto quad = rectangle(label.x, label.y, label.x + static_cast<float>(label.image.width),
                                        label.y + static_cast<float>(label.image.height), z, {255.0F, 255.0F, 255.0F, 255.0F});
            draw_screen(quad.data(), quad.size(), &label.image, Blend::alpha, frame);
        }
    }

    bool room_ready(const GpuViewFrame& frame) {
        if (!room_cached_ || !(room_key_ == frame.room_key)) {
            const auto geometry = frame.build_room();
            room_buffer_.reset();
            if (!geometry.vertices.empty()) {
                D3D11_BUFFER_DESC d{};
                d.ByteWidth = static_cast<UINT>(geometry.vertices.size() * sizeof(GpuVertex));
                d.Usage = D3D11_USAGE_IMMUTABLE;
                d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                const D3D11_SUBRESOURCE_DATA data{geometry.vertices.data(), 0U, 0U};
                if (FAILED(device_->CreateBuffer(&d, &data, room_buffer_.put()))) return false;
            }
            room_batches_ = geometry.batches;
            room_key_ = frame.room_key;
            room_cached_ = true;
        }
        return true;
    }

    bool draw_frame(const GpuViewFrame& frame, RgbaImage& image) {
        ++frame_number_;
        nr_batches_ = 0U;
        reader_batches_ = 0U;
        used_.clear();
        if (!ensure_target(frame.width, frame.height, frame.options.msaa_samples)) return false;
        if (frame.room && !room_ready(frame)) return false;

        unbind_textures();
        ID3D11RenderTargetView* const targets[] = {color_.draw.get()};
        context_->OMSetRenderTargets(1U, targets, depth_draw_.get());
        const float clear[4]{static_cast<float>(frame.background[0]) / 255.0F, static_cast<float>(frame.background[1]) / 255.0F,
                             static_cast<float>(frame.background[2]) / 255.0F, 1.0F};
        context_->ClearRenderTargetView(color_.draw.get(), clear);
        context_->ClearDepthStencilView(depth_draw_.get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0F, 0U);
        context_->RSSetState(raster_.get());
        set_viewport(frame.width, frame.height);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        MeshVertexUniforms vu{};
        vu.proj = frame.projection;
        vu.cd = frame.camera_distance;
        MeshFragmentUniforms fu{};
        fu.radius = std::max(frame.radius, 1.0e-4F);
        fu.cd = frame.camera_distance;
        fu.fog = {frame.fog.enabled ? 1.0F : 0.0F, frame.fog.start, frame.fog.end, 0.0F};
        fu.fog_near = frame.fog.near_colour;
        fu.fog_far = frame.fog.far_colour;
        const bool room = frame.room && room_buffer_;

        // 1. Opaque room texels.
        if (room) {
            bind_vertices(room_buffer_.get(), sizeof(GpuVertex));
            set_depth(1, true, false);
            vu.view = frame.room_view;
            vu.room = 1;
            for (const auto& batch : room_batches_)
                if (batch.kind == GpuBatchKind::room)
                    draw_batch(batch, 2, frame.smooth_room, Blend::none, frame, vu, fu, dmcresource::GpuPass::room_opaque);
        }

        // 2. Plain floor.
        vu.view = frame.model_view;
        vu.room = 0;
        vu.light = {1.0F, 0.0F};
        vu.scroll = {0.0F, 0.0F};
        if (!frame.floor.empty()) {
            const auto floor = plain(frame.floor);
            if (!set_vertices(floor.data(), floor.size() * sizeof(GpuVertex), sizeof(GpuVertex))) return false;
            set_depth(1, true, false);
            fu.mode = 5;
            fu.textured = 0;
            fu.solid = {static_cast<float>(frame.floor_rgb[0]) / 255.0F, static_cast<float>(frame.floor_rgb[1]) / 255.0F,
                        static_cast<float>(frame.floor_rgb[2]) / 255.0F, 1.0F};
            draw_mesh(vu, fu, Blend::none, nullptr, true, frame, 0U, static_cast<UINT>(floor.size()));
        }

        // 3. The model: blended-over batches writing depth, then the added /
        // subtracted ones on top without it.
        if (!frame.model.vertices.empty()) {
            if (!set_vertices(frame.model.vertices.data(), frame.model.vertices.size() * sizeof(GpuVertex), sizeof(GpuVertex))) return false;
            vu.view = frame.model_view;
            vu.room = 0;
            for (const auto& batch : frame.model.batches) {
                const bool layered = batch.kind != GpuBatchKind::model;
                set_depth(1, !layered, false);
                draw_batch(batch, layered ? 1 : 0, frame.smooth_model, blend_for(batch.kind, !layered), frame, vu, fu,
                           dmcresource::GpuPass::model);
            }
        }

        // 4. Soft room texels, then light shafts.
        if (room) {
            bind_vertices(room_buffer_.get(), sizeof(GpuVertex));
            set_depth(1, false, false);
            vu.view = frame.room_view;
            vu.room = 1;
            for (const auto& batch : room_batches_)
                if (batch.kind == GpuBatchKind::room && batch.translucent)
                    draw_batch(batch, 3, frame.smooth_room, blend_for(batch.kind, true), frame, vu, fu, dmcresource::GpuPass::room_soft);
            for (const auto& batch : room_batches_)
                if (batch.kind != GpuBatchKind::room)
                    draw_batch(batch, 4, frame.smooth_room, blend_for(batch.kind, true), frame, vu, fu, dmcresource::GpuPass::room_layered);
        }

        // 5. Shadow footprint: darkens what is visible there once per pixel.
        if (!frame.shadow.empty()) {
            const auto shadow = plain(frame.shadow);
            if (!set_vertices(shadow.data(), shadow.size() * sizeof(GpuVertex), sizeof(GpuVertex))) return false;
            vu.view = frame.model_view;
            vu.room = 0;
            vu.light = {1.0F, 0.0F};
            vu.scroll = {0.0F, 0.0F};
            vu.depth_bias = frame.radius * 0.01F;
            fu.mode = 6;
            fu.textured = 0;
            set_depth(2, false, true);
            draw_mesh(vu, fu, Blend::multiply, nullptr, true, frame, 0U, static_cast<UINT>(shadow.size()));
        }

        // 6. Effect quads (image space).
        set_depth(1, false, false);
        for (const auto& quad : frame.effects) {
            std::array<GpuScreenVertex, 6> corners{};
            std::size_t n = 0U;
            for (const std::size_t k : {0U, 1U, 2U, 0U, 2U, 3U}) corners[n++] = quad.vertices[k];
            draw_screen(corners.data(), corners.size(), quad.texture, quad.additive ? Blend::add_src_alpha : Blend::alpha, frame);
        }

        // 7. A cutscene's fade, then 8. the overlays (no depth test).
        const float z = 0.5F * (frame.near_z + frame.far_z) - frame.camera_distance;
        set_depth(0, false, false);
        if (frame.fade[3] > 0.0F) {
            const auto quad = rectangle(0.0F, 0.0F, static_cast<float>(frame.width), static_cast<float>(frame.height), z,
                                        {frame.fade[0], frame.fade[1], frame.fade[2], std::clamp(frame.fade[3], 0.0F, 1.0F) * 255.0F});
            draw_screen(quad.data(), quad.size(), nullptr, Blend::alpha, frame);
        }
        const bool developing = frame.post != nullptr && frame.post->enabled &&
                                static_cast<long long>(frame.width) * frame.height <= 4096LL * 4096LL && post_targets_ready();
        if (!developing) draw_overlay(frame, z);

        context_->OMSetRenderTargets(0U, nullptr, nullptr);
        if (samples_ > 1U) context_->ResolveSubresource(resolve_.texture.get(), 0U, color_.texture.get(), 0U, kColour);
        const Target* finished = samples_ > 1U ? &resolve_ : &color_;

        // The photo camera's development on the frame and its depth, then the
        // overlays over the developed frame.
        if (developing) {
            const Target* developed = develop(frame, *frame.post, *finished);
            frame.post->applied = developed != nullptr;
            if (developed != nullptr) finished = developed;
            if (!frame.overlay.empty()) {
                unbind_textures();
                ID3D11RenderTargetView* const over[] = {finished->draw.get()};
                context_->OMSetRenderTargets(1U, over, nullptr);
                set_viewport(frame.width, frame.height);
                set_depth(0, false, false);
                draw_overlay(frame, z);
                context_->OMSetRenderTargets(0U, nullptr, nullptr);
            }
        }

        publish_stats();
        const bool ok = read_back(finished->texture.get(), readback_.get(), frame.width, frame.height, image);
        trim_textures();
        return ok;
    }

    // Row 0 of the target is image row 0, as RgbaImage stores them.
    bool read_back(ID3D11Texture2D* from, ID3D11Texture2D* through, int width, int height, RgbaImage& image) {
        context_->CopyResource(through, from);
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(context_->Map(through, 0U, D3D11_MAP_READ, 0U, &map))) return false;
        const std::size_t row = static_cast<std::size_t>(width) * 4U;
        image.width = width;
        image.height = height;
        image.pixels.resize(row * static_cast<std::size_t>(height));
        for (std::size_t y = 0U; y < static_cast<std::size_t>(height); ++y)
            std::memcpy(image.pixels.data() + y * row, static_cast<const std::byte*>(map.pData) + y * map.RowPitch, row);
        context_->Unmap(through, 0U);
        return SUCCEEDED(device_->GetDeviceRemovedReason());
    }

    void publish_stats() {
        dmcresource::GpuShaderStats stats;
        stats.compiled = compiled_;
        stats.failed = refused_;
        stats.first_failure = first_refusal_;
        stats.nr_batches = nr_batches_;
        stats.reader_batches = reader_batches_;
        stats.used = used_;
        dmcresource::set_gpu_shader_stats(std::move(stats));
    }

    // ---- The development ----------------------------------------------------------

    bool post_targets_ready() {
        if (!ping_) {
            ping_ = target(width_, height_, kColour);
            pong_ = target(width_, height_, kColour);
            depth_single_ = target(width_, height_, DXGI_FORMAT_R32_FLOAT);
        }
        if (!focus_) {
            focus_ = target(16, 16, kColour);
            focus_readback_ = staging(16, 16);
        }
        return ping_ && pong_ && depth_single_ && focus_ && focus_readback_;
    }

    void unbind_textures() {
        ID3D11ShaderResourceView* const none[2]{};
        context_->PSSetShaderResources(0U, 2U, none);
    }

    // One full-screen pass of `pixel` into `to`; its constants are bound before.
    bool full_pass(const Target& to, int width, int height, const char* pixel, ID3D11ShaderResourceView* first,
                   ID3D11ShaderResourceView* second = nullptr) {
        ID3D11PixelShader* shader = pixel_shader(pixel);
        if (shader == nullptr) return false;
        unbind_textures();
        ID3D11RenderTargetView* const targets[] = {to.draw.get()};
        context_->OMSetRenderTargets(1U, targets, nullptr);
        ID3D11ShaderResourceView* const views[] = {first, second};
        context_->PSSetShaderResources(0U, 2U, views);
        set_viewport(width, height);
        set_shaders(*vertex_shader("full_vertex", Layout{}), shader);
        set_blend(Blend::none, true);
        set_depth(0, false, false);
        context_->Draw(3U, 0U);
        context_->OMSetRenderTargets(0U, nullptr, nullptr);
        return true;
    }

    // The auto focus when asked for, the depth of field, the lens / polarizer /
    // look, sharpening. The developed frame, or null.
    const Target* develop(const GpuViewFrame& frame, const dmcresource::CameraPost& post, const Target& drawn) {
        const int w = frame.width, h = frame.height;
        const std::array<float, 2> proj{frame.projection[2], frame.projection[3]};
        const Target* source = &drawn;
        if (post.depth_of_field) {
            if (!full_pass(depth_single_, w, h, samples_ > 1U ? "depth_copy_ms" : "depth_copy", depth_read_.get())) return nullptr;
            float focus_mm = post.focus_mm;
            if (focus_mm == 0.0F) {
                // The auto focus: the median distance in the middle.
                pixel_constants(0U, constants(2, FocusUniforms{{w, h}, proj, post.auto_focus_half}));
                RgbaImage grid;
                if (!full_pass(focus_, 16, 16, "focus_fragment", depth_single_.read.get()) ||
                    !read_back(focus_.texture.get(), focus_readback_.get(), 16, 16, grid)) return nullptr;
                std::vector<float> near_ones;
                for (std::size_t i = 0U; i + 3U < grid.pixels.size(); i += 4U) {
                    const auto byte = [&](std::size_t k) { return static_cast<std::uint32_t>(grid.pixels[i + k]); };
                    const std::uint32_t v = byte(0U) | (byte(1U) << 8U) | (byte(2U) << 16U) | (byte(3U) << 24U);
                    if (v != 0U) near_ones.push_back(static_cast<float>(v) / 16.0F);
                }
                if (near_ones.empty()) {
                    post.focus_found = 0.0F;  // the sky: infinity
                    focus_mm = -1.0F;
                } else {
                    const auto middle = near_ones.begin() + static_cast<std::ptrdiff_t>(near_ones.size() / 2U);
                    std::nth_element(near_ones.begin(), middle, near_ones.end());
                    post.focus_found = *middle;
                    focus_mm = post.focus_found * post.unit_mm;
                }
            } else {
                post.focus_found = focus_mm > 0.0F ? focus_mm / post.unit_mm : 0.0F;
            }
            DofUniforms du{};
            du.size = {w, h};
            du.proj = proj;
            du.focus_mm = focus_mm;
            du.f = post.focal_mm;
            du.k = post.coc_k;
            du.unit = post.unit_mm;
            du.px_per_mm = post.px_per_mm;
            du.max_r = post.max_radius;
            du.taps = std::clamp(post.taps, 1, 128);
            du.bright = post.bright_bokeh ? 1 : 0;
            du.tap = post.tap_xy;
            pixel_constants(0U, constants(2, du));
            if (!full_pass(ping_, w, h, "dof_fragment", source->read.get(), depth_single_.read.get())) return nullptr;
            source = &ping_;
        }

        // The lens, the polarizer and the look.
        std::array<std::uint32_t, 256U> curves{};
        for (std::size_t v = 0U; v < 256U; ++v)
            curves[v] = static_cast<std::uint32_t>(post.curves[v]) | (static_cast<std::uint32_t>(post.curves[256U + v]) << 8U) |
                        (static_cast<std::uint32_t>(post.curves[512U + v]) << 16U);
        LookUniforms lu{};
        lu.size = {w, h};
        lu.k = post.distortion_k;
        lu.fringe = post.fringe;
        lu.pol = post.polarizer ? 1 : 0;
        lu.pol_strength = post.polarizer_strength;
        lu.ring = post.polarizer_ring;
        lu.sat = post.saturation;
        lu.tint = {post.tint[0], post.tint[1], post.tint[2], 0.0F};
        lu.cinema = post.cinema ? 1 : 0;
        lu.vignette = post.vignette;
        lu.sigma = post.noise_sigma;
        lu.grain = std::max(1, post.grain);
        lu.chroma = post.chroma_noise ? 1 : 0;
        lu.seed = post.seed;
        pixel_constants(0U, constants(2, lu));
        pixel_constants(1U, constants(3, curves));
        set_sampler(true, {}, true);
        const Target* result = source == &ping_ ? &pong_ : &ping_;
        if (!full_pass(*result, w, h, "look_fragment", source->read.get())) return nullptr;

        if (post.sharpen > 0.0F) {
            pixel_constants(0U, constants(2, SharpenUniforms{{w, h}, post.sharpen}));
            const Target* sharpened = result == &ping_ ? &pong_ : &ping_;
            if (!full_pass(*sharpened, w, h, "sharpen_fragment", result->read.get())) return nullptr;
            result = sharpened;
        }
        return result;
    }

    std::mutex mutex_;
    bool emulated_{};
    bool failed_{};
    unsigned failures_{};
    std::uint64_t frame_number_{};
    std::string chip_;
    pD3DCompile compile_{};
    int compiled_{}, refused_{};
    std::string first_refusal_;
    Ref<ID3D11Device> device_;
    Ref<ID3D11DeviceContext> context_;
    Ref<ID3D11RasterizerState> raster_;
    Ref<ID3D11ShaderResourceView> blank_;
    std::map<std::string, VertexShader> vertex_shaders_;
    std::map<std::string, Ref<ID3D11PixelShader>> pixel_shaders_;
    std::map<int, Ref<ID3D11BlendState>> blends_;
    std::map<int, Ref<ID3D11DepthStencilState>> depths_;
    std::map<int, Ref<ID3D11SamplerState>> samplers_;
    std::map<std::pair<int, std::size_t>, Ref<ID3D11Buffer>> constants_;
    Ref<ID3D11Buffer> vertices_;
    std::size_t vertices_size_{};
    Target color_, resolve_, ping_, pong_, depth_single_, focus_;
    Ref<ID3D11Texture2D> depth_, readback_, focus_readback_;
    Ref<ID3D11DepthStencilView> depth_draw_;
    Ref<ID3D11ShaderResourceView> depth_read_;
    int width_{}, height_{};
    UINT samples_{1U};
    std::unordered_map<const ImagePreview*, Texture> textures_;
    std::size_t texture_bytes_{};
    Ref<ID3D11Buffer> room_buffer_;
    std::vector<GpuBatch> room_batches_;
    dmcresource::GpuRoomKey room_key_{};
    bool room_cached_{};
    std::uint32_t nr_batches_{}, reader_batches_{};
    std::vector<dmcresource::nr::Shader> used_;
};

}  // namespace

void install_d3d11_view_backend(bool emulated) {
    // Kept for the process: windows may still draw while statics go.
    static auto* const backend = new D3d11ViewBackend;
    backend->allow_emulated(emulated);
    dmcresource::set_gpu_view_backend(backend);
}

}  // namespace dmcviewer
