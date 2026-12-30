#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "dmc_rengine/formats/mot/ir.hpp"
#include "dmc_rengine/formats/mot/parser.hpp"
#include "dmcresource/motion/animated_local.h"
#include "dmcresource/motion/skeleton_rig.h"

namespace dmcresource::motion {

// The parser, and one thing the game allows and the parser does not: keys that
// step back in time (one of 1729 motions, em026.pac 11/87). The game walks the
// keys one by one and plays such a file; its keys stay as they are.
[[nodiscard]] dmc::rengine::formats::mot::ParseResult parse_motion(std::span<const std::byte> bytes);

enum class ClipError : std::uint8_t {
    ParseRejected,
    NoSkeleton,
    NodeCountMismatch,
    BindingRejected,
    AllocationFailed,
};

[[nodiscard]] constexpr const char* to_string(ClipError error) noexcept {
    switch (error) {
        case ClipError::ParseRejected: return "mot-parse-rejected";
        case ClipError::NoSkeleton: return "model-has-no-spatial-skeleton";
        case ClipError::NodeCountMismatch: return "mot-channel-domain-differs-from-model-nodes";
        case ClipError::BindingRejected: return "mot-channel-binding-rejected";
        case ClipError::AllocationFailed: return "allocation-failed";
    }
    return "unknown";
}

struct ClipStats final {
    std::size_t tracks{};
    std::size_t compression2_tracks{};
    std::size_t compression3_tracks{};
    std::size_t raw_tracks{};  // compression 0 / 1 (float keys)
    std::size_t unsupported_tracks{};
};

// One MOT bound to one MOD skeleton through the EXE-confirmed normal channel
// binding (0x140310A61). Read-only: the MOT bytes and the MOD rest records are
// never modified.
class MotionClip final {
public:
    // `leading_joints`: a MOT whose channel domain is longer than the
    // model's joints drives the leading joints (0x140310A80 walks the model's
    // joint count and consumes one mask per joint; the rest is never read).
    // Cutscenes play body MOTs on their lighter body variants this way.
    [[nodiscard]] static std::expected<MotionClip, ClipError> bind(
        std::span<const std::byte> mot_bytes,
        const SkeletonRig& rig,
        std::string* parse_message = nullptr,
        bool leading_joints = false);

    // Header +0x0C: end frame of the timeline (corpus-confirmed mirror of +0x14).
    [[nodiscard]] float end_frame() const noexcept { return end_frame_; }
    // Header +0x10: bounded secondary scalar, read as loop-start frame when
    // non-zero and smaller than the end frame (community reading; not promoted).
    [[nodiscard]] float loop_start_frame() const noexcept { return loop_start_frame_; }
    [[nodiscard]] std::size_t node_count() const noexcept { return defaults_.size(); }
    [[nodiscard]] const ClipStats& stats() const noexcept { return stats_; }

    // Evaluate every node's nine channels at `frame` and build the animated
    // local matrices (node-indexed). Track caches are updated in place so
    // sequential playback stays O(1) per track, like the runtime cache.
    [[nodiscard]] bool evaluate_locals(float frame, std::span<Matrix4f> out_locals) noexcept;
    // The channels themselves (translation, rotation xyz, scale per node), for
    // nodes whose local matrix another format builds (SCM scene nodes).
    [[nodiscard]] bool evaluate_channels(float frame, std::span<JointChannels> out) noexcept;

    [[nodiscard]] bool any_non_unit_scale() const noexcept { return saw_non_unit_scale_; }
    // Whether the motion scales any bone: evaluates `samples` frames spread
    // over the timeline (and records it for any_non_unit_scale).
    [[nodiscard]] bool scales_bones(int samples = 16) noexcept;

private:
    struct ChannelTrack final {
        std::size_t node{};
        std::uint8_t channel{};   // 0..8, normal channel order
        std::size_t track{};
    };

    std::shared_ptr<const dmc::rengine::formats::mot::Document> document_;
    std::vector<JointChannels> defaults_;
    std::vector<ChannelTrack> bound_;
    std::vector<std::int32_t> caches_;
    std::vector<JointChannels> scratch_;
    float end_frame_{};
    float loop_start_frame_{};
    ClipStats stats_{};
    bool saw_non_unit_scale_{false};
};

// C++23 port of dmc-rengine-cpp evaluate_compression2_track (reverse authority).
// Compression-2 evaluator (0x1402E9170 case 2): same cached key search as
// compression 3 (0x1402E8FB0 differs from 0x1402E8C80 only in key stride),
// value = u16 * q1 / 65535 + q0, strictly linear between keys.
[[nodiscard]] bool evaluate_compression2_track(
    const dmc::rengine::formats::mot::TrackRecord& track,
    float frame,
    std::int32_t* cached_index,
    float* out_value) noexcept;

// Compression 0 / 1, float keys (0x1402E9650 cases 0 and 1; the vendored
// parser keeps their bytes undecoded): an 8-byte track prefix (u16 span, u16
// key count, u16 compression, i16 time offset), then keys of 8 bytes (u16
// time | bit 15 mode, u16, f32 value) or 16 (and f32 incoming, outgoing
// slope). Time = (key & 0x7FFF) + offset. Between keys: linear, or with bit
// 15 set on the left key the compression-3 Hermite with the keys' slopes
// (zero for compression 0); held before the first and after the last key.
// m01_v00's pl101 MOTs are all compression 0.
[[nodiscard]] bool evaluate_raw_track(
    const dmc::rengine::formats::mot::TrackRecord& track,
    float frame,
    std::int32_t* cached_index,
    float* out_value) noexcept;

}  // namespace dmcresource::motion
