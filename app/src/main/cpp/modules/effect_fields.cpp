#include "dmcresource/known_fields.h"

#include <cstdio>
#include <string>

#include "dmcresource/effect_bank.h"
#include "dmcresource/particle_sprt.h"

// What the numbers of an effect record mean. E: every place its class reads
// (0x1402E3AA0 to 0x1402E7C40, the record is kept at the effect's +0xF0).
// G: 0x1402EBC10 and 0x1402EBDC0. V: 0x140324680. P: 0x140312DC0.
namespace dmcresource::known_fields {
namespace {

constexpr auto kSeen = EvidenceLevel::DataConfirmed;

// Every picture or model effect.
constexpr Field kEffect[] = {
    {0x001, As::Byte, "Drawn as (0 to 2 picture, 5 model)", ""},
    {0x054, As::Byte, "Mirrored left and right (1: yes)", ""},
    {0x055, As::Byte, "Mirrored up and down (1: yes)", ""},
    {0x05C, As::Float, "Starts anywhere within, X", "units"},
    {0x060, As::Float, "Starts anywhere within, Y", "units"},
    {0x064, As::Float, "Starts anywhere within, Z", "units"},
    {0x068, As::Float, "Flies up at, from", "degrees"},
    {0x06C, As::Float, "Flies up at, to", "degrees"},
    {0x070, As::Float, "Flies round at, from", "degrees"},
    {0x074, As::Float, "Flies round at, to", "degrees"},
    {0x078, As::Float, "Speed", "units a frame"},
    {0x07C, As::Float, "Slows down by", "a frame, each frame"},
    {0x080, As::Whole, "Lives", "frames"},
    {0x084, As::Byte, "Lives as long as its owner (not 0: yes)", ""},
    {0x0A8, As::Float, "Scale X", "times"},
    {0x0AC, As::Float, "Scale Y", "times"},
    {0x0B0, As::Float, "Scale Z", "times"},
    {0x0E4, As::Byte, "Turning (0 steady, 1 by keys)", ""},
    {0x144, As::Float, "Turns steadily, X", "degrees a frame"},
    {0x148, As::Float, "Turns steadily, Y", "degrees a frame"},
    {0x14C, As::Float, "Turns steadily, Z", "degrees a frame"},
    {0x1C8, As::Byte, "Mixing (0 and 1 over, 2 adds, 3 takes away)", "", kSeen},
    {0x1CC, As::Byte, "Shown nearer (0 no, 1 towards the camera, 2 before the camera)", ""},
    {0x1D0, As::Float, "Shown nearer by", "units"},
    {0x1F5, As::Byte, "Turns its flat side to the view (0 no, 1 to 3 how)", "", kSeen},
    {0x1F8, As::Float, "Falls faster by", "a frame, each frame"},
    {0x200, As::Float, "Speed: up to this more at random", "units a frame"},
};
constexpr Field kPicture[] = {
    {0x004, As::Half, "Texture record", ""},
    {0x006, As::Byte, "Plays an animation record (1: yes)", ""},
    {0x008, As::Half, "Animation record (65535: none)", ""},
    {0x00C, As::Half, "Part of the texture: left", "pixels"},
    {0x00E, As::Half, "Part of the texture: top", "pixels"},
    {0x010, As::Half, "Part of the texture: width", "pixels"},
    {0x012, As::Half, "Part of the texture: height", "pixels"},
    {0x014, As::Byte, "One still frame, drawn at random (1: yes)", ""},
    {0x016, As::Half, "Still frame: from", ""},
    {0x018, As::Half, "Still frame: to", ""},
    {0x01C, As::Byte, "Texture slides sideways (1: yes)", ""},
    {0x01D, As::Byte, "Texture slides up and down (1: yes)", ""},
    {0x020, As::Float, "Slides sideways by", "pixels a frame"},
    {0x024, As::Float, "Slides up and down by", "pixels a frame"},
    {0x02C, As::Byte, "Size (0 given, 1 random on each axis, 2 random, one for all)", ""},
    {0x1FD, As::Byte, "Depth rule of the drawing", "", kSeen},
    {0x210, As::Byte, "Animation starts at a random frame of", ""},
};
constexpr Field kModel[] = {
    {0x028, As::Half, "Model record", ""},
    {0x056, As::Byte, "Model texture slides (1: yes)", ""},
    {0x057, As::Byte, "Model texture repeats, way", "", kSeen},
    {0x1DC, As::Float, "Model texture starts at, sideways", ""},
    {0x1E0, As::Float, "Model texture starts at, up and down", ""},
    {0x1E4, As::Float, "Model texture slides sideways by", "a frame"},
    {0x1E8, As::Float, "Model texture slides up and down by", "a frame"},
    {0x1F0, As::Byte, "Model see-through (0 by its colour, 1 off, 2 to 5 set here)", "", kSeen},
    {0x1F1, As::Byte, "Model see-through: first value", "", kSeen},
    {0x1F2, As::Byte, "Model see-through: second value", "", kSeen},
    {0x1F3, As::Byte, "Model takes the effect's colour (0: no)", "", kSeen},
    {0x211, As::Byte, "HD model in place of it (not 0: yes)", ""},
    {0x212, As::Half, "HD model record", ""},
};
constexpr Field kGenerator[] = {
    {0x00, As::Byte, "Children follow it (not 0: yes)", ""},
    {0x01, As::Byte, "Moves (0 drifts, 1 along a C record, 2 stands)", ""},
    {0x02, As::Half, "C record of its way", ""},
    {0x04, As::Float, "Drift speed", "units a frame"},
    {0x08, As::Float, "Drift slows down by", "a frame, each frame"},
    {0x10, As::Float, "Drifts round at", "degrees"},
    {0x14, As::Float, "Drifts up at", "degrees"},
    {0x18, As::Whole, "First child after", "frames"},
    {0x1C, As::Whole, "Next child after", "frames"},
    {0x20, As::Whole, "Lives", "frames"},
    {0x24, As::Byte, "Child kind (0 P, 1 E, 2 G, 3 V)", ""},
    {0x26, As::Half, "Child record", ""},
    {0x28, As::Float, "Child turned round by", "degrees"},
    {0x2C, As::Float, "Child tilted by", "degrees"},
    {0x30, As::Byte, "Never ends (not 0: yes)", ""},
    {0x34, As::Whole, "Random extra wait (mask)", "frames"},
    {0x38, As::Float, "Child size at the start", "times"},
    {0x3C, As::Float, "Child size at the end", "times"},
    {0x40, As::Half, "Size changes over (0: random size)", "frames"},
    {0x44, As::Float, "Child appears anywhere within, X", "units"},
    {0x48, As::Float, "Child appears anywhere within, Y", "units"},
    {0x4C, As::Float, "Child appears anywhere within, Z", "units"},
    {0x50, As::Float, "Random size: from", "times"},
    {0x54, As::Float, "Random size: to", "times"},
    {0x59, As::Byte, "Random turn of a child", "degrees"},
};

template <typename... Args>
[[nodiscard]] std::string text(const char* format, Args... args) {
    char out[192];
    std::snprintf(out, sizeof out, format, args...);
    return out;
}

void line(InspectionNode& node, std::string key, std::string value, EvidenceLevel evidence = EvidenceLevel::ExeConfirmed) {
    node.properties.push_back({std::move(key), std::move(value), evidence});
}

// What is set comes first; the names of what is zero follow in one line.
void add_set(InspectionNode& node, std::span<const std::uint8_t> bytes, std::span<const Field> fields, std::string& zero) {
    for (const auto& field : fields) {
        const std::size_t size = field.as == As::Byte ? 1U : field.as == As::Half ? 2U : 4U;
        if (field.at + size > bytes.size()) continue;
        bool set = false;
        for (std::size_t i = 0U; i < size; ++i) set = set || bytes[field.at + i] != 0U;
        if (set) {
            add(node, bytes, {&field, 1U});
        } else {
            zero += (zero.empty() ? "" : "; ") + std::string{field.name};
        }
    }
}

// A burst of particles; the classes that are read by particle_sprt.h.
void add_particles(InspectionNode& node, const effect_bank::Record& record) {
    const auto view = effect_bank::p_runtime_view(record);
    if (!view) return;
    static constexpr const char* kKinds[] = {"lines", "triangles", "polygons", "pictures", "streaks", "lines (third kind)"};
    line(node, "Particles", view->subtype < 6U ? kKinds[view->subtype] : "of class " + std::to_string(view->subtype),
         view->subtype == 0U || view->subtype == 2U || view->subtype == 5U ? kSeen : EvidenceLevel::ExeConfirmed);
    const auto def = particle::parse(record.bytes);
    if (!def) return;
    const auto v3 = [](const std::array<float, 3>& v) {
        return text("%.5g, %.5g, %.5g", static_cast<double>(v[0]), static_cast<double>(v[1]), static_cast<double>(v[2]));
    };
    if (!def->name.empty()) line(node, "Name", def->name, kSeen);
    line(node, "How many", std::to_string(def->count));
    line(node, "Lives", std::to_string(def->life) + " frames");
    line(node, "Mixing", def->blend == 0x48U ? "adds light" : def->blend == 0x44U ? "over the picture" : text("0x%02X", def->blend));
    if (def->animation != 0xFFFFU && def->cls == 3U)
        line(node, "Animation record", std::to_string(def->animation) + (def->random_frame ? ", one random frame each" : ""));
    line(node, "Start in a box of", v3(def->spread) + " units");
    line(node, "Empty middle of the box, half", v3(def->hollow) + " units");
    line(node, "Push outwards", v3(def->push));
    line(node, "Push one way", v3(def->bias));
    line(node, "Slowed by", v3(def->friction) + " a frame");
    line(node, "Falls faster by", text("%.5g a frame, each frame%s", static_cast<double>(def->gravity), def->world_gravity ? ", down in the world" : ""));
    if (def->cls == 3U)
        line(node, "Half size", text("%.5g x %.5g units", static_cast<double>(def->half_width), static_cast<double>(def->half_height)));
    if (!def->layers.empty()) line(node, "Drawn again as layers", std::to_string(def->layers.size()));
}

void add_parts(InspectionNode& node, const effect_bank::Record& record) {
    const auto view = effect_bank::v_runtime_view(record);
    const auto timed = effect_bank::composite_record(record);
    if (!view || !timed || timed->entries.size() != view->entries.size()) return;
    std::size_t number = 0U;
    for (const auto& part : view->entries) {
        const auto after = timed->entries[number].activation_offset;
        std::string what = text("%c%u after %d frames", part.dispatch < 4U ? "PEGV"[part.dispatch] : '?', static_cast<unsigned>(part.id), static_cast<int>(after));
        const auto add = [&what](const char* word, const std::array<float, 3>& v, float plain) {
            if (v[0] != plain || v[1] != plain || v[2] != plain)
                what += text(", %s %.5g, %.5g, %.5g", word, static_cast<double>(v[0]), static_cast<double>(v[1]), static_cast<double>(v[2]));
        };
        add("at", part.translation, 0.0F);
        add("turned", part.rotation_degrees, 0.0F);
        add("scaled", part.scale, 1.0F);
        line(node, "Part " + std::to_string(++number), std::move(what));
    }
}

}  // namespace

std::vector<std::span<const Field>> effect_record_fields(char kind, std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 2U) return {};
    if (kind == 'G') return {kGenerator};
    if (kind == 'E') return {kEffect, bytes[1U] == 5U ? std::span<const Field>{kModel} : std::span<const Field>{kPicture}};
    return {};
}

void add_effect_record(InspectionNode& node, const effect_bank::Record& record) {
    if (record.bytes.size() < 2U) return;
    std::string zero;
    switch (record.kind) {
    case 'E':
        add_set(node, record.bytes, kEffect, zero);
        if (record.bytes[1U] == 5U) {
            add_set(node, record.bytes, kModel, zero);
        } else {
            add_set(node, record.bytes, kPicture, zero);
        }
        break;
    case 'G': add_set(node, record.bytes, kGenerator, zero); break;
    case 'P': add_particles(node, record); break;
    case 'V': add_parts(node, record); break;
    default: break;
    }
    if (!zero.empty()) line(node, "Zero", std::move(zero));
}

}  // namespace dmcresource::known_fields
