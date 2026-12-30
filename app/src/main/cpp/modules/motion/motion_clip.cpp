#include "dmcresource/motion/motion_clip.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <utility>

#include "dmc_rengine/analysis/mot/channel_binding.hpp"
#include "dmc_rengine/analysis/mot/key_decode.hpp"
#include "dmc_rengine/analysis/mot/track_evaluation.hpp"
#include "dmc_rengine/formats/mot/abi.hpp"
#include "dmc_rengine/formats/mot/parser.hpp"

namespace dmcresource::motion {
namespace {

namespace mot = dmc::rengine::formats::mot;
namespace mot_analysis = dmc::rengine::analysis::mot;

struct Selection final {
    std::size_t left{};
    std::size_t right{};
    bool segment{false};
    std::int32_t cache{};
};

[[nodiscard]] std::uint16_t read_u16(
    std::span<const std::byte> bytes,
    std::size_t offset) noexcept {
    return static_cast<std::uint16_t>(
        std::to_integer<std::uint16_t>(bytes[offset + 0U]) |
        static_cast<std::uint16_t>(
            std::to_integer<std::uint16_t>(bytes[offset + 1U]) << 8U));
}

// 0x1402E8FB0: identical control flow to the compression-3 search 0x1402E8C80
// with a 4-byte key stride. Times are the low 15 bits of the control word.
[[nodiscard]] bool select_cached_segment2(const mot::TrackRecord& track,
                                          float local_time,
                                          std::int32_t cached_index,
                                          Selection* out) noexcept {
    if (out == nullptr || track.key_count == 0U ||
        track.keys2.size() < static_cast<std::size_t>(track.key_count) ||
        !std::isfinite(local_time) || cached_index < 0 ||
        cached_index >= static_cast<std::int32_t>(track.key_count)) {
        return false;
    }
    const auto count = static_cast<std::size_t>(track.key_count);
    const auto key_time = [&track](std::size_t index) noexcept {
        return static_cast<float>(track.keys2[index].time_control & 0x7FFFU);
    };

    std::size_t index = static_cast<std::size_t>(cached_index);
    if (local_time >= key_time(index)) {
        while (index < count - 1U) {
            if (key_time(index + 1U) > local_time) {
                *out = {index, index + 1U, true, static_cast<std::int32_t>(index)};
                return true;
            }
            if (key_time(index) == local_time) {
                *out = {index, index, false, static_cast<std::int32_t>(index)};
                return true;
            }
            ++index;
        }
        *out = {index, index, false, static_cast<std::int32_t>(count - 1U)};
        return true;
    }
    while (index >= 1U) {
        const auto previous = index - 1U;
        if (local_time > key_time(previous)) {
            *out = {previous, index, true, static_cast<std::int32_t>(previous)};
            return true;
        }
        if (local_time == key_time(previous)) {
            *out = {previous, previous, false, static_cast<std::int32_t>(previous)};
            return true;
        }
        index = previous;
    }
    *out = {0U, 0U, false, 0};
    return true;
}

[[nodiscard]] float default_channel(const JointChannels& channels, std::uint8_t channel) noexcept {
    if (channel < 3U) return channels.translation[channel];
    if (channel < 6U) return channels.rotation[channel - 3U];
    return channels.scale[channel - 6U];
}

void set_channel(JointChannels* channels, std::uint8_t channel, float value) noexcept {
    if (channel < 3U) channels->translation[channel] = value;
    else if (channel < 6U) channels->rotation[channel - 3U] = value;
    else channels->scale[channel - 6U] = value;
}

}  // namespace

bool evaluate_compression2_track(const mot::TrackRecord& track,
                                 float frame,
                                 std::int32_t* cached_index,
                                 float* out_value) noexcept {
    if (cached_index == nullptr || out_value == nullptr || track.compression != 2U ||
        track.quantization_float_count != 2U || !std::isfinite(frame)) {
        return false;
    }
    const float local_time =
        frame - static_cast<float>(mot_analysis::signed_track_time_offset(track.start_time_raw));
    Selection selection;
    if (!select_cached_segment2(track, local_time, *cached_index, &selection)) return false;

    const auto left = mot_analysis::decode_key(track, selection.left);
    if (!left.has_value()) return false;
    float value = left->value;
    if (selection.segment) {
        const auto right = mot_analysis::decode_key(track, selection.right);
        if (!right.has_value()) return false;
        const float t0 = static_cast<float>(track.keys2[selection.left].time_control & 0x7FFFU);
        const float t1 = static_cast<float>(track.keys2[selection.right].time_control & 0x7FFFU);
        if (!(t1 > t0)) return false;
        const float u = (local_time - t0) / (t1 - t0);
        value = (1.0F - u) * left->value + u * right->value;
    }
    if (!std::isfinite(value)) return false;
    *cached_index = selection.cache;
    *out_value = value;
    return true;
}

bool evaluate_raw_track(const mot::TrackRecord& track,
                        float frame,
                        std::int32_t* cached_index,
                        float* out_value) noexcept {
    if (cached_index == nullptr || out_value == nullptr || track.compression > 1U || !std::isfinite(frame)) {
        return false;
    }
    const std::size_t stride = track.compression == 0U ? 8U : 16U;
    const std::size_t count = track.key_count;
    const auto& bytes = track.source_bytes;
    if (count == 0U || bytes.size() < 8U + count * stride) return false;
    const auto* base = reinterpret_cast<const unsigned char*>(bytes.data()) + 8U;
    const auto time_of = [&](std::size_t k) {
        std::uint16_t raw = 0;
        std::memcpy(&raw, base + k * stride, 2U);
        return raw;
    };
    const auto float_at = [&](std::size_t k, std::size_t offset) {
        float value = 0.0F;
        std::memcpy(&value, base + k * stride + offset, 4U);
        return value;
    };
    const float t = frame - static_cast<float>(mot_analysis::signed_track_time_offset(track.start_time_raw));
    // The key at or before t, from the cached one.
    auto i = static_cast<std::size_t>(std::clamp<std::int32_t>(*cached_index, 0, static_cast<std::int32_t>(count - 1U)));
    while (i > 0U && static_cast<float>(time_of(i) & 0x7FFFU) > t) --i;
    while (i + 1U < count && static_cast<float>(time_of(i + 1U) & 0x7FFFU) <= t) ++i;
    float value = float_at(i, 4U);
    const float t0 = static_cast<float>(time_of(i) & 0x7FFFU);
    if (i + 1U < count && t > t0) {
        const float t1 = static_cast<float>(time_of(i + 1U) & 0x7FFFU);
        const float v1 = float_at(i + 1U, 4U);
        if (t1 > t0) {
            const float d = t1 - t0, u = (t - t0) / d;
            if ((time_of(i) & 0x8000U) != 0U) {
                const float out0 = stride == 16U ? float_at(i, 12U) : 0.0F;
                const float in1 = stride == 16U ? float_at(i + 1U, 8U) : 0.0F;
                const float u2 = u * u, u3 = u2 * u;
                value = (2.0F * u3 - 3.0F * u2 + 1.0F) * value + (3.0F * u2 - 2.0F * u3) * v1 +
                        (u3 - 2.0F * u2 + u) * d * out0 + (u3 - u2) * d * in1;
            } else {
                value = (1.0F - u) * value + u * v1;
            }
        }
    }
    if (!std::isfinite(value)) return false;
    *cached_index = static_cast<std::int32_t>(i);
    *out_value = value;
    return true;
}

mot::ParseResult parse_motion(std::span<const std::byte> bytes) {
    auto parsed = mot::Parser::parse(bytes);
    if (parsed.ok() || parsed.error != mot::ParseError::non_monotonic_key_time) return parsed;
    using Abi = mot::TrackAbi;
    std::vector<std::byte> even{bytes.begin(), bytes.end()};
    const auto u16 = [&even](std::size_t o) {
        return static_cast<std::uint16_t>(std::to_integer<unsigned>(even[o]) | (std::to_integer<unsigned>(even[o + 1U]) << 8U));
    };
    // The sizes were checked by the parser up to the track it stopped at, not
    // behind it: every step looks at the end of the file.
    if (even.size() < 4U) return parsed;
    struct Step final {
        std::size_t track;
        std::size_t key;
        std::uint16_t control;
    };
    std::vector<Step> steps;
    std::size_t cursor = static_cast<std::size_t>(u16(0U)) + 4U;
    for (std::size_t index = 0U; cursor + 8U <= even.size(); ++index) {
        const std::size_t span = u16(cursor + Abi::span_field);
        const std::size_t count = u16(cursor + Abi::key_count_field);
        const auto kind = u16(cursor + Abi::compression_field);
        if (span < 8U || cursor + span > even.size()) break;
        const std::size_t first = kind == Abi::compression_2 ? Abi::compression_2_prefix_size : Abi::compression_3_prefix_size;
        const std::size_t stride = kind == Abi::compression_2 ? Abi::compression_2_key_size : Abi::compression_3_key_size;
        if ((kind == Abi::compression_2 || kind == Abi::compression_3) && first + count * stride <= span) {
            std::uint16_t latest = 0U;
            for (std::size_t key = 0U; key < count; ++key) {
                const std::size_t at = cursor + first + key * stride;
                const auto control = u16(at);
                const auto time = static_cast<std::uint16_t>(control & 0x7FFFU);
                if (time < latest) {
                    steps.push_back({index, key, control});
                    even[at] = static_cast<std::byte>(latest & 0xFFU);
                    even[at + 1U] = static_cast<std::byte>((latest >> 8U) | ((control >> 8U) & 0x80U));
                } else {
                    latest = time;
                }
            }
        }
        cursor += span;
    }
    auto again = mot::Parser::parse(even);
    if (!again.ok()) return parsed;
    for (const auto& step : steps) {
        if (step.track >= again.document->tracks.size()) continue;
        auto& track = again.document->tracks[step.track];
        if (step.key < track.keys2.size()) track.keys2[step.key].time_control = step.control;
        if (step.key < track.keys3.size()) track.keys3[step.key].time_control = step.control;
    }
    return again;
}

std::expected<MotionClip, ClipError> MotionClip::bind(
    std::span<const std::byte> mot_bytes,
    const SkeletonRig& rig,
    std::string* parse_message,
    bool leading_joints) {
    try {
        auto parsed = parse_motion(mot_bytes);
        if (parse_message != nullptr) *parse_message = parsed.message;
        if (!parsed.ok()) return std::unexpected(ClipError::ParseRejected);

        const auto node_count = rig.node_count();
        if (node_count == 0U) return std::unexpected(ClipError::NoSkeleton);
        // 0x140310A61 walks every CMotionJoint, consumes one channel mask per
        // joint and binds only joints whose motion group (+0xF8) is the one
        // being evaluated; joints of other groups skip their tracks. A MOT
        // whose domain covers the leading joints therefore drives a model
        // with the model's initialized joint count. The compatibility case
        // below is therefore based on the serialized mask padding, not on a
        // character-specific motion-group guess.
        const auto declared_domain = static_cast<std::size_t>(
            parsed.document->channel_domain_count);
        if (declared_domain == 0U || (declared_domain > node_count && !leading_joints)) {
            return std::unexpected(ClipError::NodeCountMismatch);
        }

        // The EXE binding loop at 0x140310A80 iterates the initialized
        // CMotion joint count, not the MOT's declared mask count. It advances
        // the mask pointer once per joint. For a shorter MOT domain, the
        // aligned header tail supplies zero masks for the remaining model
        // nodes; em034 slot11 MOTs are the canonical 2-mask/3-node example.
        // Accept that structural case only when the physical zero padding is
        // present. Never synthesize a missing mask outside the serialized
        // header or reinterpret non-zero padding.
        auto binding_document = *parsed.document;
        if (declared_domain > node_count) {
            // Leading joints only: their masks and the tracks those masks
            // consume (tracks are taken in mask order).
            if (binding_document.channel_masks.size() < node_count) {
                return std::unexpected(ClipError::NodeCountMismatch);
            }
            std::size_t leading_tracks = 0U;
            for (std::size_t node = 0U; node < node_count; ++node) {
                leading_tracks += static_cast<std::size_t>(std::popcount(
                    static_cast<unsigned>(binding_document.channel_masks[node] & 0x1FFU)));
            }
            if (leading_tracks > binding_document.tracks.size()) {
                return std::unexpected(ClipError::NodeCountMismatch);
            }
            binding_document.channel_masks.resize(node_count);
            binding_document.channel_domain_count = static_cast<std::uint16_t>(node_count);
            binding_document.tracks.resize(leading_tracks);
            binding_document.record_count = static_cast<decltype(binding_document.record_count)>(leading_tracks);
        } else if (declared_domain < node_count) {
            const auto required_mask_end =
                mot::HeaderAbi::channel_mask_table +
                node_count * sizeof(std::uint16_t);
            // A cutscene MOT drives its leading joints: m01_v00's wp105
            // MOTs declare 2 masks in a 0x30-byte header (room for 9) for the
            // 10-node Yamato; the joints past the header take no track.
            if (!leading_joints && (required_mask_end > binding_document.header_size ||
                                    required_mask_end > mot_bytes.size())) {
                return std::unexpected(ClipError::NodeCountMismatch);
            }
            binding_document.channel_domain_count =
                static_cast<std::uint16_t>(node_count);
            binding_document.channel_masks.reserve(node_count);
            for (std::size_t index = declared_domain;
                 index < node_count;
                 ++index) {
                const auto mask_offset = mot::HeaderAbi::channel_mask_table +
                    index * sizeof(std::uint16_t);
                const bool inside = mask_offset + sizeof(std::uint16_t) <= binding_document.header_size &&
                                    mask_offset + sizeof(std::uint16_t) <= mot_bytes.size();
                if (inside && read_u16(mot_bytes, mask_offset) != 0U) {
                    return std::unexpected(ClipError::NodeCountMismatch);
                }
                binding_document.channel_masks.push_back(0U);
            }
        }

        const auto binding = mot_analysis::project_normal_binding(
            binding_document, node_count);
        if (!binding.has_value()) return std::unexpected(ClipError::BindingRejected);

        MotionClip clip;
        clip.document_ = std::make_shared<const mot::Document>(std::move(*parsed.document));
        clip.defaults_.resize(node_count);
        for (std::size_t node = 0U; node < node_count; ++node) {
            // 0x14030F800: defaults are the MOD rest T/R records, scale 1.0.
            const auto& record = rig.domain.local_transform_records_by_node_index[node];
            auto& defaults = clip.defaults_[node];
            defaults.translation = {record.translation.x, record.translation.y,
                                    record.translation.z};
            defaults.rotation = {record.rotation_xyz_radians.x,
                                 record.rotation_xyz_radians.y,
                                 record.rotation_xyz_radians.z};
            defaults.scale = {1.0F, 1.0F, 1.0F};
        }

        clip.bound_.reserve(binding->tracks.size());
        for (const auto& bound : binding->tracks) {
            if (bound.node_index >= node_count ||
                bound.track_index >= clip.document_->tracks.size()) {
                return std::unexpected(ClipError::BindingRejected);
            }
            const auto& track = clip.document_->tracks[bound.track_index];
            ++clip.stats_.tracks;
            if (track.compression == 3U) ++clip.stats_.compression3_tracks;
            else if (track.compression == 2U) ++clip.stats_.compression2_tracks;
            else if (track.compression <= 1U) ++clip.stats_.raw_tracks;
            else ++clip.stats_.unsupported_tracks;
            clip.bound_.push_back({bound.node_index,
                                   static_cast<std::uint8_t>(std::to_underlying(bound.channel)),
                                   bound.track_index});
        }
        clip.caches_.assign(clip.document_->tracks.size(), 0);
        clip.scratch_ = clip.defaults_;

        const float end = clip.document_->raw_f32_0c;
        clip.end_frame_ = std::isfinite(end) && end > 0.0F ? end : 0.0F;
        const float loop = clip.document_->raw_f32_10;
        clip.loop_start_frame_ =
            std::isfinite(loop) && loop > 0.0F && loop < clip.end_frame_ ? loop : 0.0F;
        return clip;
    } catch (const std::bad_alloc&) {
        return std::unexpected(ClipError::AllocationFailed);
    } catch (...) {
        return std::unexpected(ClipError::ParseRejected);
    }
}

bool MotionClip::evaluate_locals(float frame, std::span<Matrix4f> out_locals) noexcept {
    if (out_locals.size() != defaults_.size() || !evaluate_channels(frame, scratch_)) return false;
    for (std::size_t node = 0U; node < defaults_.size(); ++node) {
        if (has_non_unit_scale(scratch_[node])) saw_non_unit_scale_ = true;
        out_locals[node] = build_animated_local_matrix(scratch_[node]);
    }
    return true;
}

bool MotionClip::scales_bones(int samples) noexcept {
    const int count = std::max(samples, 1);
    for (int i = 0; i < count && !saw_non_unit_scale_; ++i) {
        const float frame = count == 1 ? 0.0F : end_frame_ * static_cast<float>(i) / static_cast<float>(count - 1);
        if (!evaluate_channels(frame, scratch_)) break;
        for (const auto& channels : scratch_) {
            if (has_non_unit_scale(channels)) {
                saw_non_unit_scale_ = true;
                break;
            }
        }
    }
    return saw_non_unit_scale_;
}

bool MotionClip::evaluate_channels(float frame, std::span<JointChannels> out) noexcept {
    if (document_ == nullptr || out.size() != defaults_.size() || !std::isfinite(frame)) {
        return false;
    }
    for (std::size_t node = 0U; node < defaults_.size(); ++node) out[node] = defaults_[node];

    for (const auto& bound : bound_) {
        const auto& track = document_->tracks[bound.track];
        auto& cache = caches_[bound.track];
        float value = default_channel(defaults_[bound.node], bound.channel);
        if (track.compression == 3U) {
            const auto evaluated = mot_analysis::evaluate_compression3_track(track, frame, cache);
            if (evaluated.has_value() && std::isfinite(evaluated->value)) {
                value = evaluated->value;
                cache = evaluated->cached_index;
            }
        } else if (track.compression == 2U) {
            float evaluated = 0.0F;
            if (evaluate_compression2_track(track, frame, &cache, &evaluated)) value = evaluated;
        } else if (track.compression <= 1U) {
            float evaluated = 0.0F;
            if (evaluate_raw_track(track, frame, &cache, &evaluated)) value = evaluated;
        }
        set_channel(&out[bound.node], bound.channel, value);
    }
    return true;
}

}  // namespace dmcresource::motion
