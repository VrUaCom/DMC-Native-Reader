// C API v4: decoded payloads for an engine (dmc_reader.h, "Decoded payloads
// for an engine"). The host passes bytes it sliced itself; these calls run the
// canonical parsers (dds_bcn, texture_reencode framing, effect_bank) and hand
// back caller-owned copies. Nothing here touches a session or the session lock.

#include "dmc_reader.h"

#include <algorithm>
#include <array>
#include <memory>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "dmcresource/dds_bcn.h"
#include "dmcresource/effect_bank.h"
#include "dmcresource/texture_reencode.h"

namespace bcn = dmcresource::dds_bcn;
namespace fx = dmcresource::effect_bank;

struct dmc_effect_bank {
    // The bank's own copy: every Record span points into it, so it is filled
    // once before parsing and never resized afterwards.
    std::vector<std::uint8_t> bytes;
    fx::Bank bank;
};

namespace {

constexpr std::size_t kWrappedDescriptor = 0x70U;

void set_error(char** error, std::string_view text) noexcept {
    if (error == nullptr) return;
    *error = nullptr;
    auto* out = static_cast<char*>(std::malloc(text.size() + 1U));
    if (out == nullptr) return;
    std::memcpy(out, text.data(), text.size());
    out[text.size()] = '\0';
    *error = out;
}

[[nodiscard]] constexpr std::size_t align_up(std::size_t value, std::size_t alignment) noexcept {
    return (value + alignment - 1U) / alignment * alignment;
}

[[nodiscard]] dmc_pixel_format pixel_format(bcn::Format format) noexcept {
    switch (format) {
    case bcn::Format::bc1: return DMC_PIXELS_BC1;
    case bcn::Format::bc2: return DMC_PIXELS_BC2;
    case bcn::Format::bc3: return DMC_PIXELS_BC3;
    case bcn::Format::bc4_unorm: return DMC_PIXELS_BC4_UNORM;
    case bcn::Format::bc4_snorm: return DMC_PIXELS_BC4_SNORM;
    case bcn::Format::bc5_unorm: return DMC_PIXELS_BC5_UNORM;
    case bcn::Format::bc5_snorm: return DMC_PIXELS_BC5_SNORM;
    case bcn::Format::bc6h_uf16: return DMC_PIXELS_BC6H_UF16;
    case bcn::Format::bc6h_sf16: return DMC_PIXELS_BC6H_SF16;
    case bcn::Format::bc7: return DMC_PIXELS_BC7;
    }
    return 0U;
}

// One allocation: the struct, its level table, then the block bytes. The
// DDS span must already be validated by bcn::parse (whole chain in bounds).
dmc_texture* make_texture(std::span<const std::uint8_t> dds, const bcn::Document& doc, bool wrapped,
                          char** error) noexcept {
    const auto format = pixel_format(doc.format);
    const std::uint32_t block = bcn::block_bytes(doc.format);
    if (format == 0U || block == 0U || doc.mip_count == 0U ||
        std::uint64_t{doc.header_size} + doc.payload_size > dds.size()) {
        set_error(error, "texture payload is outside the DDS");
        return nullptr;
    }
    const std::size_t levels_at = align_up(sizeof(dmc_texture), alignof(dmc_texture_level));
    const std::size_t bytes_at = levels_at + sizeof(dmc_texture_level) * doc.mip_count;
    const std::size_t total = bytes_at + doc.payload_size;
    auto* raw = static_cast<std::uint8_t*>(std::calloc(1U, total));
    if (raw == nullptr) {
        set_error(error, "out of memory");
        return nullptr;
    }
    auto* texture = reinterpret_cast<dmc_texture*>(raw);
    auto* levels = reinterpret_cast<dmc_texture_level*>(raw + levels_at);
    std::memcpy(raw + bytes_at, dds.data() + doc.header_size, doc.payload_size);

    std::uint64_t offset = 0U;
    for (std::uint32_t i = 0U; i < doc.mip_count; ++i) {
        const std::uint32_t w = std::max<std::uint32_t>(1U, doc.width >> i);
        const std::uint32_t h = std::max<std::uint32_t>(1U, doc.height >> i);
        const std::uint32_t blocks_wide = (w + 3U) / 4U;
        const std::uint32_t blocks_high = (h + 3U) / 4U;
        std::uint64_t size = 0U;
        if (!bcn::level_size(w, h, doc.format, &size) ||
            size != std::uint64_t{blocks_wide} * blocks_high * block || offset + size > doc.payload_size) {
            std::free(raw);
            set_error(error, "texture level table does not match the DDS mip chain");
            return nullptr;
        }
        levels[i] = dmc_texture_level{
            .width = w,
            .height = h,
            .row_bytes = blocks_wide * block,
            .block_rows = blocks_high,
            .offset = offset,
            .size = size,
        };
        offset += size;
    }
    if (offset != doc.payload_size) {
        std::free(raw);
        set_error(error, "texture levels do not cover the DDS payload");
        return nullptr;
    }

    texture->width = doc.width;
    texture->height = doc.height;
    texture->mip_count = doc.mip_count;
    texture->format = format;
    texture->block_bytes = block;
    texture->srgb = doc.srgb ? 1U : 0U;
    texture->premultiplied = doc.premultiplied ? 1U : 0U;
    texture->wrapped = wrapped ? 1U : 0U;
    texture->levels = levels;
    texture->bytes = raw + bytes_at;
    texture->size = doc.payload_size;
    return texture;
}

[[nodiscard]] std::span<const std::byte> as_bytes(std::span<const std::uint8_t> s) noexcept {
    return std::as_bytes(s);
}

dmc_texture* texture_from_dds(std::span<const std::uint8_t> dds, bool wrapped, char** error) noexcept {
    const auto parsed = bcn::parse(as_bytes(dds));
    if (!parsed.ok()) {
        set_error(error, parsed.detail.empty() ? bcn::to_string(parsed.status) : parsed.detail);
        return nullptr;
    }
    return make_texture(dds, parsed.document, wrapped, error);
}

[[nodiscard]] const fx::Record* record_at(const dmc_effect_bank* bank, size_t index) noexcept {
    if (bank == nullptr || index >= bank->bank.records.size()) return nullptr;
    return &bank->bank.records[index];
}

[[nodiscard]] std::uint64_t offset_in(const dmc_effect_bank& bank, std::span<const std::uint8_t> part) noexcept {
    if (part.empty()) return 0U;
    return static_cast<std::uint64_t>(part.data() - bank.bytes.data());
}

void copy3(float (&out)[3], const std::array<float, 3>& in) noexcept {
    out[0] = in[0];
    out[1] = in[1];
    out[2] = in[2];
}

// A struct followed by `count` items of T in one allocation.
template <class Head, class Item>
Head* with_items(std::size_t count, Item** items) noexcept {
    const std::size_t at = align_up(sizeof(Head), alignof(Item));
    auto* raw = static_cast<std::uint8_t*>(std::calloc(1U, at + sizeof(Item) * std::max<std::size_t>(count, 1U)));
    if (raw == nullptr) return nullptr;
    *items = reinterpret_cast<Item*>(raw + at);
    return reinterpret_cast<Head*>(raw);
}

}  // namespace

extern "C" {

dmc_texture* dmc_texture_decode(const uint8_t* bytes, size_t size, char** error) {
    if (error != nullptr) *error = nullptr;
    try {
        if (bytes == nullptr || size == 0U) {
            set_error(error, "no bytes");
            return nullptr;
        }
        const std::span<const std::uint8_t> input{bytes, size};
        if (size >= 4U && std::memcmp(bytes, "DDS ", 4U) == 0) return texture_from_dds(input, false, error);
        // A wrapped texture: the same framing the archive reader uses to type
        // a TEX slot (descriptor checks and an exact declared DDS size).
        if (dmcresource::texture_reencode::is_wrapped_texture(as_bytes(input))) {
            return texture_from_dds(input.subspan(kWrappedDescriptor), true, error);
        }
        set_error(error, "neither a DDS file nor a wrapped texture (0x70-byte descriptor + DDS)");
        return nullptr;
    } catch (...) {
        set_error(error, "texture decode failed");
        return nullptr;
    }
}

void dmc_texture_free(dmc_texture* texture) { std::free(texture); }

dmc_effect_bank* dmc_effect_bank_parse(const uint8_t* bytes, size_t size, char** error) {
    if (error != nullptr) *error = nullptr;
    try {
        if (bytes == nullptr || size == 0U) {
            set_error(error, "no bytes");
            return nullptr;
        }
        auto out = std::make_unique<dmc_effect_bank>();
        out->bytes.assign(bytes, bytes + size);
        if (!fx::looks_like_bank(out->bytes)) {
            set_error(error, "not an effect bank (PNST with a <kind> <id> manifest and a record PNST)");
            return nullptr;
        }
        auto parsed = fx::parse_bank(out->bytes);
        if (!parsed) {
            set_error(error, "effect bank manifest and records do not match");
            return nullptr;
        }
        out->bank = std::move(*parsed);
        return out.release();
    } catch (...) {
        set_error(error, "effect bank parse failed");
        return nullptr;
    }
}

void dmc_effect_bank_free(dmc_effect_bank* bank) { delete bank; }

size_t dmc_effect_bank_count(const dmc_effect_bank* bank) {
    return bank == nullptr ? 0U : bank->bank.records.size();
}

bool dmc_effect_bank_record(const dmc_effect_bank* bank, size_t index, dmc_effect_record* out) {
    if (out == nullptr) return false;
    *out = dmc_effect_record{};
    const auto* record = record_at(bank, index);
    if (record == nullptr) return false;
    out->kind = record->kind;
    out->id = record->id;
    out->slot = record->slot;
    out->offset = offset_in(*bank, record->bytes);
    out->length = record->bytes.size();
    out->companion_offset = offset_in(*bank, record->companion);
    out->companion_length = record->companion.size();
    out->registered = fx::registrar(record->kind) != 0U ? 1U : 0U;
    return true;
}

bool dmc_effect_bank_find(const dmc_effect_bank* bank, char kind, uint16_t id, size_t* index) {
    if (bank == nullptr) return false;
    const auto& records = bank->bank.records;
    for (std::size_t i = 0U; i < records.size(); ++i) {
        if (records[i].kind == kind && records[i].id == id) {
            if (index != nullptr) *index = i;
            return true;
        }
    }
    return false;
}

dmc_texture* dmc_effect_texture(const dmc_effect_bank* bank, size_t index, char** error) {
    if (error != nullptr) *error = nullptr;
    try {
        const auto* record = record_at(bank, index);
        if (record == nullptr || record->kind != 'T') {
            set_error(error, "not a T record");
            return nullptr;
        }
        const auto dds = fx::texture_dds(*record);
        if (dds.empty()) {
            set_error(error, "T record has no DDS after its 0x70-byte descriptor");
            return nullptr;
        }
        return texture_from_dds(dds, true, error);
    } catch (...) {
        set_error(error, "texture decode failed");
        return nullptr;
    }
}

dmc_effect_sprite* dmc_effect_sprite_get(const dmc_effect_bank* bank, size_t index) {
    try {
        const auto* record = record_at(bank, index);
        if (record == nullptr) return nullptr;
        const auto view = fx::sprite_animation(*record);
        if (!view) return nullptr;
        dmc_sprite_frame* frames = nullptr;
        auto* out = with_items<dmc_effect_sprite>(view->frames.size(), &frames);
        if (out == nullptr) return nullptr;
        for (std::size_t i = 0U; i < view->frames.size(); ++i) {
            const auto& f = view->frames[i];
            frames[i] = dmc_sprite_frame{f.x, f.y, f.w, f.h};
        }
        out->texture = view->texture;
        out->frame_time = view->frame_time;
        out->loop = view->loop ? 1U : 0U;
        out->loop_frame = view->loop_frame;
        out->frame_count = view->frames.size();
        out->frames = frames;
        return out;
    } catch (...) { return nullptr; }
}

void dmc_effect_sprite_free(dmc_effect_sprite* sprite) { std::free(sprite); }

bool dmc_effect_sprite_desc_get(const dmc_effect_bank* bank, size_t index, dmc_effect_sprite_desc* out) {
    if (out == nullptr) return false;
    *out = dmc_effect_sprite_desc{};
    try {
        const auto* record = record_at(bank, index);
        if (record == nullptr) return false;
        const auto view = fx::effect_descriptor(*record);
        if (!view) return false;
        out->mode = view->mode;
        out->animation_gate = view->animation_gate;
        out->texture = view->texture;
        out->animation = view->animation;
        out->rectangle = dmc_sprite_frame{view->rectangle.x, view->rectangle.y, view->rectangle.w, view->rectangle.h};
        out->lifetime_ticks = view->lifetime_ticks;
        out->lifetime_known = view->lifetime_known ? 1U : 0U;
        out->held_by_parent = view->held_by_parent ? 1U : 0U;
        out->geometry_known = view->geometry_known ? 1U : 0U;
        out->colour_known = view->colour_known ? 1U : 0U;
        copy3(out->size, view->size);
        copy3(out->pivot, view->pivot);
        copy3(out->scale, view->scale);
        copy3(out->rotation_degrees, view->rotation_degrees);
        out->orientation = view->orientation;
        out->blend = view->blend;
        return true;
    } catch (...) {
        *out = dmc_effect_sprite_desc{};
        return false;
    }
}

dmc_effect_composite* dmc_effect_composite_get(const dmc_effect_bank* bank, size_t index) {
    try {
        const auto* record = record_at(bank, index);
        if (record == nullptr) return nullptr;
        const auto view = fx::composite_record(*record);
        if (!view) return nullptr;
        dmc_effect_child* children = nullptr;
        auto* out = with_items<dmc_effect_composite>(view->entries.size(), &children);
        if (out == nullptr) return nullptr;
        for (std::size_t i = 0U; i < view->entries.size(); ++i) {
            const auto& e = view->entries[i];
            auto& c = children[i];
            c.kind = e.dispatch_kind;
            c.id = e.id;
            c.activation_offset = e.activation_offset;
            copy3(c.translation, e.translation);
            copy3(c.rotation_degrees, e.rotation_degrees);
            copy3(c.scale, e.scale);
        }
        out->count = view->entries.size();
        out->children = children;
        return out;
    } catch (...) { return nullptr; }
}

void dmc_effect_composite_free(dmc_effect_composite* composite) { std::free(composite); }

bool dmc_effect_generator_get(const dmc_effect_bank* bank, size_t index, dmc_effect_generator* out) {
    if (out == nullptr) return false;
    *out = dmc_effect_generator{};
    try {
        const auto* record = record_at(bank, index);
        if (record == nullptr) return false;
        const auto view = fx::g_runtime_view(*record);
        if (!view) return false;
        out->mode = view->mode;
        out->mode_30 = view->mode_30;
        out->value_59 = view->value_59;
        out->c_id = view->c_id;
        out->steps_40 = view->steps_40;
        out->value_18 = view->value_18;
        out->value_20 = view->value_20;
        out->value_38 = view->value_38;
        out->value_3c = view->value_3c;
        out->value_50 = view->value_50;
        out->value_54 = view->value_54;
        return true;
    } catch (...) {
        *out = dmc_effect_generator{};
        return false;
    }
}

dmc_effect_particles* dmc_effect_particles_get(const dmc_effect_bank* bank, size_t index) {
    try {
        const auto* record = record_at(bank, index);
        if (record == nullptr) return nullptr;
        const auto view = fx::p_runtime_view(*record);
        if (!view) return nullptr;
        std::uint32_t* targets = nullptr;
        auto* out = with_items<dmc_effect_particles>(view->target_offsets.size(), &targets);
        if (out == nullptr) return nullptr;
        std::copy(view->target_offsets.begin(), view->target_offsets.end(), targets);
        out->version = view->version;
        out->subtype = view->subtype;
        out->root_offset = view->root_offset;
        out->list_offset = view->list_offset;
        out->target_count = view->target_offsets.size();
        out->target_offsets = targets;
        return out;
    } catch (...) { return nullptr; }
}

void dmc_effect_particles_free(dmc_effect_particles* particles) { std::free(particles); }

}  // extern "C"
