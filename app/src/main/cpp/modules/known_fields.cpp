#include "dmcresource/known_fields.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>

namespace dmcresource::known_fields {
namespace {

template <typename T>
[[nodiscard]] T read(std::span<const std::uint8_t> b, std::size_t at) noexcept {
    T v{};
    std::memcpy(&v, b.data() + at, sizeof v);
    return v;
}

template <typename... Args>
[[nodiscard]] std::string text(const char* format, Args... args) {
    char out[96];
    std::snprintf(out, sizeof out, format, args...);
    return out;
}

[[nodiscard]] constexpr std::size_t size_of(As as) noexcept {
    return as == As::Byte ? 1U : as == As::Half ? 2U : as == As::Objects ? 128U : 4U;
}

constexpr auto kSeen = EvidenceLevel::DataConfirmed;

// Flicker of thin lines taken away by mixing in the picture before.
constexpr Field kSmoothing[] = {
    {0x00, As::Whole, "Shift of the copy (1)", "small steps"},
    {0x04, As::Whole, "Shift of the copy (2)", "small steps"},
    {0x08, As::Whole, "Shift of the copy (3)", "small steps"},
    {0x0C, As::Whole, "Shift of the copy (4)", "small steps"},
    {0x10, As::Colour, "Colour and strength", ""},
};
constexpr Field kFarBlur[] = {
    {0x00, As::Float, "Sharp up to", "units"},
    {0x04, As::Float, "Fully blurred from", "units"},
    {0x08, As::Colour, "Colour and strength", ""},
    {0x0C, As::Whole, "Passes", ""},
};
constexpr Field kFocusBlur[] = {
    {0x00, As::Float, "Focus distance", "units"},
    {0x04, As::Float, "Behind it: blur begins after", "units"},
    {0x08, As::Float, "Behind it: full blur after", "units"},
    {0x0C, As::Float, "Before it: blur begins after", "units"},
    {0x10, As::Float, "Before it: full blur after", "units"},
    {0x14, As::Colour, "Colour and strength", ""},
    {0x18, As::Whole, "Passes", "", kSeen},
    {0x20, As::Whole, "Focus follows the player (not 0: yes)", ""},
};
constexpr Field kGradientFog[] = {
    {0x00, As::Whole, "Mixing (0 over, 1 add, 2 take away, 3 multiply)", ""},
    {0x04, As::Float, "Fog begins at", "units"},
    {0x08, As::Float, "Fog is full at", "units"},
    {0x0C, As::Colour, "Colour near", ""},
    {0x10, As::Colour, "Colour far", ""},
    {0x14, As::Byte, "Strength near (128 is full)", ""},
    {0x15, As::Byte, "Strength far (128 is full)", ""},
};
constexpr Field kRecolour[] = {
    {0x00, As::Whole, "Mixing", ""},
    {0x04, As::Objects, "Strength by object id", ""},
    {0x84, As::Colour, "Colour of the dark", ""},
    {0x88, As::Colour, "Colour of the light", ""},
    {0x8C, As::Byte, "Strength in the dark", ""},
    {0x8D, As::Byte, "Strength in the light", ""},
};
constexpr Field kStars[] = {
    {0x00, As::Colour, "Colour and strength", ""},
    {0x04, As::Byte, "Top of the brightness ramp", ""},
    {0x08, As::Whole, "Ray length", ""},
    {0x0C, As::Whole, "Rays", ""},
    {0x10, As::Whole, "First ray at", "degrees"},
    {0x14, As::Whole, "Quality (above 2: longer rays)", ""},
    {0x18, As::Float, "Fading along a ray", "times"},
    {0x1C, As::Whole, "Full height (1: yes)", ""},
    {0x20, As::Objects, "Glow by object id", ""},
};
constexpr Field kGlow[] = {
    {0x00, As::Colour, "Colour and strength", ""},
    {0x04, As::Byte, "Top of the brightness ramp", ""},
    {0x08, As::Whole, "Passes", ""},
    {0x10, As::Objects, "Glow by object id", ""},
};
constexpr Field kSideGlow[] = {
    {0x00, As::Whole, "Shift of the middle", "units"},
    {0x04, As::Whole, "Size", "units"},
    {0x08, As::Colour, "Colour", ""},
    {0x0C, As::Byte, "Top of the brightness ramp", ""},
    {0x0D, As::Byte, "Gain towards the light", ""},
    {0x0E, As::Byte, "Least brightness", ""},
    {0x10, As::Whole, "Smearing steps", ""},
    {0x14, As::Whole, "Work at a quarter of the size (not 0: yes)", ""},
    {0x18, As::Whole, "Light direction", "degrees"},
    {0x1C, As::Whole, "Light height", "degrees"},
    {0x20, As::Objects, "Glow by object id", ""},
};
constexpr Field kHaze[] = {
    {0x00, As::Float, "Haze begins at", "units"},
    {0x04, As::Float, "Haze is full at", "units"},
    {0x08, As::Colour, "Tint", ""},
    {0x0C, As::Whole, "Waves sideways", ""},
    {0x10, As::Whole, "Waves up and down", ""},
    {0x14, As::Whole, "Drift sideways", "1/16 pixel a frame"},
    {0x18, As::Whole, "Drift up and down", "1/16 pixel a frame"},
    {0x1C, As::Whole, "Cell width as a power of 2", ""},
    {0x20, As::Whole, "Cell height as a power of 2", ""},
    {0x24, As::Whole, "Full-size copy (not 0: yes)", ""},
};
constexpr Field kGrain[] = {
    {0x00, As::Whole, "Grain width", "% (above 200: 100)"},
    {0x04, As::Whole, "Grain height", "% (above 200: 100)"},
    {0x08, As::Colour, "Colour and strength", ""},
    {0x14, As::Whole, "Mixing (even: over, odd: take away; from 2: two colours)", ""},
    {0x18, As::Colour, "First colour (mixing from 2)", ""},
    {0x1C, As::Colour, "Second colour (mixing from 2)", ""},
};
// 0x1403196A0 draws it: noise of four sizes, coloured from the first colour to
// the second, drawn twice as two sheets that come nearer one after the other.
constexpr Field kMist[] = {
    {0x00, As::Whole, "Mixing (0 over, others add)", ""},
    {0x04, As::Whole, "Layers of noise (the HD game always takes 4)", "", kSeen},
    {0x08, As::Float, "Fineness sideways", ""},
    {0x0C, As::Float, "Fineness up and down", ""},
    {0x10, As::Float, "Shift with the camera", "times"},
    {0x14, As::Float, "A sheet grows on its way by", "times"},
    {0x18, As::Whole, "Wind blows to", "degrees"},
    {0x1C, As::Float, "Wind speed", ""},
    {0x20, As::Whole, "Start of the random noise", ""},
    {0x28, As::Colour, "First colour", ""},
    {0x2C, As::Colour, "Second colour", ""},
    {0x30, As::Byte, "Strength of the first", ""},
    {0x31, As::Byte, "Strength of the second", ""},
};

// 0x140318610: a line is drawn where two neighbours have different numbers.
constexpr Field kEdges[] = {
    {0x00, As::Whole, "Colour of the lines (0: black, others: as given)", ""},
    {0x04, As::Colour, "Colour and strength", ""},
    {0x08, As::Whole, "Line width sideways (the HD game: always one pixel)", "", kSeen},
    {0x0C, As::Whole, "Line width up and down (the HD game: always one pixel)", "", kSeen},
    {0x10, As::Objects, "Number by object id (equal: no line)", ""},
};
// 0x140318520: of the four values the HD game's drawing takes one.
constexpr Field kDrawing[] = {
    {0x08, As::Whole, "On (only 1 draws it)", ""},
};

}  // namespace

std::string value_text(std::span<const std::uint8_t> b, const Field& field) {
    if (field.at + size_of(field.as) > b.size()) return {};
    std::string out;
    switch (field.as) {
    case As::Float: out = text("%.5g", static_cast<double>(read<float>(b, field.at))); break;
    case As::Whole: out = std::to_string(read<std::int32_t>(b, field.at)); break;
    case As::Half: out = std::to_string(read<std::uint16_t>(b, field.at)); break;
    case As::Byte: out = std::to_string(b[field.at]); break;
    case As::Colour:
        out = text("%u, %u, %u, strength %u", b[field.at], b[field.at + 1U], b[field.at + 2U], b[field.at + 3U]);
        break;
    case As::Objects: {
        // Runs of equal values: "0x80 to 0x9F: 0, 0xA0: 255".
        const auto table = b.subspan(field.at, 128U);
        std::size_t shown = 0U;
        for (std::size_t i = 0U; i < table.size();) {
            std::size_t end = i + 1U;
            while (end < table.size() && table[end] == table[i]) ++end;
            if (table[i] != 0U) {
                if (++shown <= 24U) {
                    out += (out.empty() ? "" : ", ") + text("0x%02zX", i + 0x80U) +
                           (end - i > 1U ? text(" to 0x%02zX", end + 0x7FU) : std::string{}) + ": " + std::to_string(table[i]);
                }
            }
            i = end;
        }
        if (shown > 24U) out += ", and " + std::to_string(shown - 24U) + " more";
        if (out.empty()) out = "none";
        break;
    }
    }
    if (!field.unit.empty()) out += " " + std::string{field.unit};
    return out + text("  (+0x%X)", static_cast<unsigned>(field.at));
}

void add(InspectionNode& node, std::span<const std::uint8_t> bytes, std::span<const Field> fields) {
    for (const auto& field : fields) {
        if (auto value = value_text(bytes, field); !value.empty())
            node.properties.push_back({std::string{field.name}, std::move(value), field.evidence, field.at, static_cast<std::uint32_t>(size_of(field.as))});
    }
}

ScreenEffect screen_effect(std::uint32_t kind) noexcept {
    switch (kind) {
    case 1U: return {"Line smoothing", "thin lines stop flickering", 0x15U, kSmoothing};
    case 2U: return {"Far blur", "what is far away is not sharp", 0x11U, kFarBlur};
    case 3U: return {"Depth of field", "only what is near the focus is sharp", 0x25U, kFocusBlur};
    case 4U: return {"Gradient fog", "fog that grows with the distance", 0x17U, kGradientFog};
    case 5U: return {"Recolouring", "the dark and the light take a colour each", 0x8FU, kRecolour};
    case 6U: return {"Screen effect 6", "no stage of the game uses it, and the HD game draws nothing for it", 0x39U, {}};
    case 7U: return {"Star glare", "rays from bright points", 0xA1U, kStars};
    case 8U: return {"Glow", "bright parts shine over their edges", 0x91U, kGlow};
    case 9U: return {"Glow (second kind)", "bright parts shine over their edges", 0x91U, kGlow};
    case 10U: return {"Light from a side", "a glow along the light's direction", 0xA1U, kSideGlow};
    case 11U: return {"Heat haze", "the distance shimmers", 0x29U, kHaze};
    case 12U: return {"Film grain", "fine noise over the picture", 0x21U, kGrain};
    case 13U: return {"Drifting mist", "mist made of noise in two colours", 0x33U, kMist};
    case 14U: return {"Edges", "lines where one thing ends before another", 0x91U, kEdges};
    case 15U: return {"Line drawing", "the picture becomes dark outlines on white", 0x11U, kDrawing};
    default: return {};
    }
}

std::optional<std::vector<CameraPath>> camera_paths(std::span<const std::uint8_t> b) {
    constexpr std::size_t kHeader = 0x10U, kRecord = 0x410U, kMost = 32U;
    if (b.size() < kHeader || std::memcmp(b.data(), "DCA\0", 4U) != 0) return std::nullopt;
    const std::size_t count = read<std::uint16_t>(b, 6U);
    if (b.size() - kHeader < count * kRecord) return std::nullopt;
    std::vector<CameraPath> out;
    out.reserve(count);
    for (std::size_t r = 0U; r < count; ++r) {
        const auto one = b.subspan(kHeader + r * kRecord, kRecord);
        CameraPath path;
        const std::size_t points = one[0x400U];
        if (points > kMost) return std::nullopt;
        path.frames = read<std::int32_t>(one, 0x404U);
        for (std::size_t p = 0U; p < points; ++p) {
            path.eye.push_back(read<std::array<float, 3>>(one, p * 12U));
            path.target.push_back(read<std::array<float, 3>>(one, 0x180U + p * 12U));
            constexpr float kDegrees = 180.0F / std::numbers::pi_v<float>;
            path.view_degrees.push_back(read<float>(one, 0x300U + p * 4U) * kDegrees);
            path.roll_degrees.push_back(read<float>(one, 0x380U + p * 4U) * kDegrees);
        }
        out.push_back(std::move(path));
    }
    return out;
}

std::vector<std::array<std::uint32_t, kSoundRegions>> sound_memory_maps(std::span<const std::uint8_t> b) {
    constexpr std::size_t kHeader = 0x10U, kMap = kSoundRegions * 4U;
    if (b.size() < kHeader || std::memcmp(b.data(), "SPUMAPDT", 8U) != 0) return {};
    const std::size_t count = std::min<std::size_t>(read<std::uint32_t>(b, 8U), (b.size() - kHeader) / kMap);
    std::vector<std::array<std::uint32_t, kSoundRegions>> out(count);
    for (std::size_t m = 0U; m < count; ++m) out[m] = read<std::array<std::uint32_t, kSoundRegions>>(b, kHeader + m * kMap);
    return out;
}

}  // namespace dmcresource::known_fields
