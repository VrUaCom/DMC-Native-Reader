#include "dmcresource/stage_config.h"
#include "dmcresource/native_module.h"

#include <cmath>
#include <cstring>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <span>
#include <sstream>
#include <string>
#include <utility>

#include "dmc_rengine/formats/mot/parser.hpp"
#include "dmcresource/motion/motion_clip.h"
#include "dmc_rengine/formats/pac.hpp"
#include "dmc_rengine/formats/pnst.hpp"
#include "dmcresource/archive_entry.h"
#include "dmcresource/messages.h"
#include "dmcresource/module_support.h"
#include "dmcresource/plain_text.h"
#include "dmcresource/video.h"
#include "dmcresource/collision_shapes.h"
#include "dmcresource/motion/coat_states.h"
#include "dmcresource/demo.h"
#include "dmcresource/sound.h"
#include "dmcresource/effect_bank.h"
#include "dmcresource/motion/cloth_chain.h"
#include "dmcresource/motion/motion_chart.h"
#include "dmcresource/motion/uv_scroll.h"
#include "dmcresource/motion/motion_script.h"
#include "dmcresource/ptx_framing_compat.h"
#include "dmcresource/texture_reencode.h"
#include "dmcresource/resource_limits.h"

namespace dmcresource {
namespace archive {

namespace {

[[nodiscard]] bool magic_at(const std::uint8_t* bytes, std::size_t size, std::size_t offset,
                            const char (&magic)[5]) noexcept {
    if (bytes == nullptr || size < offset + 4U) return false;
    for (std::size_t i = 0U; i < 4U; ++i) {
        if (bytes[offset + i] != static_cast<std::uint8_t>(magic[i])) return false;
    }
    return true;
}

}  // namespace

EntryKind classify_payload(const std::uint8_t* bytes, std::size_t size) noexcept {
    if (magic_at(bytes, size, 0U, "MOD ")) return {Format::Mod, "MOD", "mod"};
    if (magic_at(bytes, size, 0U, "EFM ")) return {Format::Mod, "EFM", "efm"};
    if (magic_at(bytes, size, 0U, "SCM ")) return {Format::Scm, "SCM", "scm"};
    if (magic_at(bytes, size, 0U, "DDS ")) return {Format::Dds, "DDS", "dds"};
    if (magic_at(bytes, size, 0U, "PAC\0")) {
        if (demo::looks_like_demo(std::span<const std::uint8_t>{bytes, size})) return {Format::Demo, "DEMO", "pac"};
        return {Format::Pac, "PAC", "pac"};
    }
    if (magic_at(bytes, size, 0U, "PNST")) {
        if (effect_bank::looks_like_bank(std::span<const std::uint8_t>{bytes, size})) {
            return {Format::EffectBank, "FXBANK", "fxbank"};
        }
        return {Format::Pnst, "PNST", "pnst"};
    }
    if (magic_at(bytes, size, 0U, "EVT\0")) return {Format::Evt, "EventTbl", "bin"};
    if (magic_at(bytes, size, 0U, "HITS")) return {Format::Hits, "HITS", "hits"};
    if (magic_at(bytes, size, 4U, "MOT\0")) return {Format::Mot, "MOT", "mot"};
    if (magic_at(bytes, size, 0U, "SHW ")) {
        return {Format::Shw, "SHW", "shw", true};
    }
    // Stage configuration members and the tagged stage / sound families.
    if (stage_config::Kind kind{};
        bytes != nullptr && stage_config::identify(std::span<const std::uint8_t>{bytes, size}, &kind)) {
        static constexpr Format kFormat[] = {Format::StagePos, Format::StageEve, Format::StageCam,
                                             Format::StageItm, Format::StageSte, Format::StageEst,
                                             Format::StageSef};
        static constexpr const char* kExtension[] = {"pos", "eve", "cam", "itm", "ste", "est", "sef"};
        const auto index = static_cast<std::size_t>(kind);
        return {kFormat[index], stage_config::kind_name(kind), kExtension[index]};
    }
    if (magic_at(bytes, size, 0U, "LIG2")) return {Format::Lig2, "LIG2", "lig"};
    if (magic_at(bytes, size, 0U, "DCA\0")) return {Format::Dca, "DCA", "dca"};
    if (magic_at(bytes, size, 0U, "dbsT")) return {Format::SoundTable, "dbsT", "tsb"};
    if (magic_at(bytes, size, 0U, "ff&A")) return {Format::FloatTable, "ff&A", "ff"};
    if (magic_at(bytes, size, 0U, "VAGp")) return {Format::Vag, "VAG", "vag"};
    if (bytes != nullptr && sound::looks_like_ogg(std::span<const std::uint8_t>{bytes, size})) {
        return {Format::Ogg, "OGG", "ogg"};
    }
    if (magic_at(bytes, size, 0U, "SPUM") && magic_at(bytes, size, 4U, "APDT")) {
        return {Format::SpuMap, "SPUMAPDT", "bin"};
    }
    if (magic_at(bytes, size, 4U, "HID\0")) return {Format::Hid, "HID", "hid"};
    if (bytes != nullptr && demo::looks_like_cam(std::span<const std::uint8_t>{bytes, size})) {
        return {Format::DemoCamera, "DEMO-CAM", "cam"};
    }
    if (bytes != nullptr && size > 0U) {
        const std::string_view text{reinterpret_cast<const char*>(bytes), size};
        if (motion::looks_like_tsc(text)) return {Format::Tsc, "TSC", "tsc"};
        if (motion::looks_like_clt(text)) return {Format::Clt, "CLT", "clt"};
        if (demo::looks_like_clips(text)) return {Format::DemoClips, "CLIPS", "txt"};
        // A cutscene archive's script and the name list of its clip texts.
        if (demo::looks_like_script(text)) return {Format::Unknown, "SCRIPT", "txt"};
        if (demo::looks_like_name_list(text)) return {Format::Unknown, "NAMES", "txt"};
        if (demo::looks_like_effect_list(text)) return {Format::Unknown, "FX-IDS", "txt"};
        // A clip text with nothing in it (an unused track's Set file).
        if (const auto body = text.substr(0, text.find('\0'));
            body == "# End\r\n" || body == "# End\n" || body == "# End" ||
            // A text holding only its end mark ('$' ends the game's texts: st137, st215 slot 4).
            body == "$\r\n" || body == "$\n" || body == "$") {
            return {Format::Unknown, "EMPTY", "txt"};
        }
    }
    if (bytes != nullptr && size > 0U) {
        try {
            const auto parsed = ptx_compat::parse_texture_bundle(
                std::span<const std::byte>{reinterpret_cast<const std::byte*>(bytes), size});
            if (parsed.ok()) return {Format::Ptx, "PTX", "ptx"};
            // One gfxTexture + DDS without a bundle header (id5000.pac slot 23).
            if (texture_reencode::is_wrapped_texture(
                    std::span<const std::byte>{reinterpret_cast<const std::byte*>(bytes), size})) {
                return {Format::Dds, "TEX", "tm2"};
            }
        } catch (...) {
        }
        try {
            if (collision::looks_like_shape_table(std::span<const std::uint8_t>{bytes, size})) {
                return {Format::CollisionShapes, "COLSHAPE", "colshape"};
            }
            if (motion::MotionScriptFile::looks_like(std::span<const std::uint8_t>{bytes, size})) {
                return {Format::MotionScript, "MotionScript", "msc"};
            }
            if (size >= 0x24U && std::memcmp(bytes, "Head", 4U) == 0 && std::memcmp(bytes + 0x20U, "Prog", 4U) == 0) {
                return {Format::SoundHeader, "SNDHD", "hd"};
            }
            if (video::looks_like_ipu(std::span<const std::uint8_t>{bytes, size})) {
                return {Format::Ipu, "IPU", "ipu"};
            }
            // Text no module above claims: message tables, then plain text.
            if (messages::looks_like_table(std::span<const std::uint8_t>{bytes, size})) {
                return {Format::MessageTable, "MSG", "txt"};
            }
            if (plain_text::looks_like_text(std::span<const std::uint8_t>{bytes, size})) {
                return {Format::PlainText, "TEXT", "txt"};
            }
        } catch (...) {
        }
    }
    return {};
}

std::string slot_filename(std::uint32_t slot, const EntryKind& kind) {
    std::ostringstream out;
    out << "slot_" << std::setfill('0') << std::setw(4) << slot << '.' << kind.extension;
    return out.str();
}

}  // namespace archive

namespace {

[[nodiscard]] std::string size_text(std::uint64_t bytes) {
    std::ostringstream out;
    if (bytes >= 1024U * 1024U) {
        out << std::fixed << std::setprecision(1)
            << static_cast<double>(bytes) / (1024.0 * 1024.0) << " MiB";
    } else if (bytes >= 1024U) {
        out << std::fixed << std::setprecision(1) << static_cast<double>(bytes) / 1024.0 << " KiB";
    } else {
        out << bytes << " B";
    }
    return out.str();
}

PipelineResult run_pac_module(const NativeModule& module,
                              std::string_view,
                              const std::uint8_t* bytes,
                              std::size_t size,
                              const ProbeResult& probe) noexcept {
    try {
        const auto span = std::span<const std::byte>{
            reinterpret_cast<const std::byte*>(bytes), size};
        const bool pnst = module.format == Format::Pnst;
        const auto parsed = pnst ? dmc::rengine::formats::PnstParser::parse(span)
                                 : dmc::rengine::formats::PacParser::parse(span);
        const char* family = pnst ? "PNST" : "PAC";
        if (!parsed.ok()) {
            return module_support::reject(
                probe, module.id,
                std::string{family} + " rejected by canonical parser: " + parsed.message);
        }
        const auto& document = *parsed.document;

        PipelineResult out;
        out.accepted = true;
        out.renderable = false;
        out.probe = probe;
        out.modules.push_back({"identity-probe", true});
        out.modules.push_back({"bounded-read-guard", true});
        out.modules.push_back({pnst ? "canonical.pnst.relative-slot-container"
                                    : "canonical.pac.relative-slot-container", true});
        out.modules.push_back({module.id, true});

        out.inspection.format = family;
        out.inspection.root.id = pnst ? "pnst" : "pac";
        out.inspection.root.title = std::string{family} + " archive";
        out.inspection.root.kind = InspectionKind::Document;
        out.inspection.root.source_span = SourceSpan{0U, size};
        out.inspection.root.properties.push_back({
            "DeclaredSlots", std::to_string(document.declared_slot_count),
            EvidenceLevel::StructuralConfirmed});

        InspectionNode entries;
        entries.id = "entries";
        entries.title = "Entries";
        entries.kind = InspectionKind::Collection;

        std::size_t populated = 0U;
        std::size_t by_format[32]{};
        std::size_t shadows = 0U;
        // The names a name list slot gave the container after it.
        std::vector<std::string> listed_names;
        // The kind of the slot before (player slots 10 / 11 follow the ff&A table).
        Format previous_format = Format::Unknown;
        for (const auto& entry : document.entries) {
            if (!entry.populated || entry.size == 0U || !entry.valid(document.container_size)) {
                continue;
            }
            ++populated;
            const auto* payload = bytes + static_cast<std::size_t>(entry.offset);
            const auto payload_size = static_cast<std::size_t>(entry.size);
            auto kind = archive::classify_payload(payload, payload_size);
            // Attack index: the slot before a shape table whose entries all
            // name one of its shapes (0x14005C260 takes the pair together).
            if (kind.format == Format::Unknown && std::string_view{kind.family} == "BIN") {
                for (const auto& next : document.entries) {
                    if (next.slot_index <= entry.slot_index || !next.populated || next.size == 0U ||
                        !next.valid(document.container_size)) {
                        continue;
                    }
                    const std::span<const std::uint8_t> shapes{
                        bytes + static_cast<std::size_t>(next.offset), static_cast<std::size_t>(next.size)};
                    if (collision::looks_like_shape_table(shapes) &&
                        collision::looks_like_attack_index(
                            std::span<const std::uint8_t>{payload, payload_size},
                            shapes.size() / collision::kShapeRecordSize)) {
                        kind = {Format::AttackIndex, "COLINDEX", "colidx"};
                    }
                    break;
                }
            }
            // Player archives: the coat's motion states after the ff&A table,
            // then the player's tuning constants (0x140225D70 keeps slots 9,
            // 10 and 11 together; motion/coat_states.h).
            if (kind.format == Format::Unknown && std::string_view{kind.family} == "BIN") {
                if (previous_format == Format::FloatTable &&
                    motion::CoatStates::parse(std::span<const std::uint8_t>{payload, payload_size})) {
                    kind = {Format::CoatStates, "COATST", "coatst"};
                } else if (previous_format == Format::CoatStates) {
                    kind = {Format::PlayerTuning, "PLTUNE", "pltune"};
                }
            }
            previous_format = kind.format;
            const auto format_index = static_cast<std::size_t>(kind.format);
            if (format_index < std::size(by_format)) ++by_format[format_index];
            if (kind.shadow) ++shadows;

            ChildResource child;
            child.id = "slot-" + std::to_string(entry.slot_index);
            child.suggested_filename = archive::slot_filename(entry.slot_index, kind);
            child.title = "#" + std::to_string(entry.slot_index) + " · " + kind.family +
                          " · " + size_text(entry.size);
            // A name list names the files of the container after it.
            std::vector<std::string> names;
            const std::string_view payload_text{reinterpret_cast<const char*>(payload), payload_size};
            if (std::string_view{kind.family} == "NAMES") {
                names = demo::list_names(payload_text);
            } else if (std::string_view{kind.family} == "FX-IDS") {
                names = demo::effect_ids(payload_text);
            } else if (!listed_names.empty() && (kind.format == Format::Pac || kind.format == Format::Demo ||
                                                 kind.format == Format::Pnst)) {
                std::string joined;
                for (std::size_t i = 0; i < listed_names.size() && i < 3U; ++i) {
                    joined += (i == 0U ? "" : ", ") + listed_names[i];
                }
                if (listed_names.size() > 3U) joined += ", +" + std::to_string(listed_names.size() - 3U);
                child.title += " · " + joined;
                child.member_names = listed_names;
            }
            child.source_span = SourceSpan{entry.offset, entry.size};
            child.probe = dmcresource::probe(child.suggested_filename, payload, payload_size);
            child.capabilities = capability(ResourceCapability::Inspection);
            if (kind.format == Format::Hits) {
                child.capabilities = child.capabilities | ResourceCapability::Collision;
            }
            child.source_bytes.assign(payload, payload + payload_size);
            child.detail = std::string{kind.family} + " payload in " + family + " slot " +
                           std::to_string(entry.slot_index) + " (" + size_text(entry.size) + ")";
            if (!names.empty()) {
                child.detail += "\nNames the files of the next slot:";
                for (const auto& name : names) child.detail += "\n  " + name;
            }
            listed_names = std::move(names);
            child.trace = std::string{"[OK] canonical."} + (pnst ? "pnst" : "pac") +
                          ".relative-slot-container\n[OK] native.archive.classify";
            child.inspection.format = kind.family;
            child.inspection.root.id = child.id;
            child.inspection.root.title = child.title;
            child.inspection.root.kind = InspectionKind::Document;
            child.inspection.root.source_span = child.source_span;

            InspectionNode node;
            node.id = child.id;
            node.title = child.title;
            node.kind = InspectionKind::Object;
            node.source_span = child.source_span;
            node.properties.push_back({"Family", kind.family, EvidenceLevel::DataConfirmed});
            entries.children.push_back(std::move(node));
            out.children.push_back(std::move(child));
        }
        out.inspection.root.properties.push_back({
            "PopulatedSlots", std::to_string(populated), EvidenceLevel::StructuralConfirmed});
        out.inspection.root.children.push_back(std::move(entries));

        std::ostringstream detail;
        detail << family << " read-only archive | slots=" << document.declared_slot_count
               << " populated=" << populated
               << " MOD=" << by_format[static_cast<std::size_t>(Format::Mod)]
               << " PTX=" << by_format[static_cast<std::size_t>(Format::Ptx)]
               << " MOT=" << by_format[static_cast<std::size_t>(Format::Mot)]
               << " HITS=" << by_format[static_cast<std::size_t>(Format::Hits)]
               << " PAC=" << (by_format[static_cast<std::size_t>(Format::Pac)] +
                              by_format[static_cast<std::size_t>(Format::Pnst)])
               << " SHW=" << shadows;
        out.detail = detail.str();
        return out;
    } catch (...) {
        return module_support::reject_minimal(probe);
    }
}

PipelineResult run_mot_module(const NativeModule& module,
                              std::string_view,
                              const std::uint8_t* bytes,
                              std::size_t size,
                              const ProbeResult& probe) noexcept {
    try {
        const auto span = std::span<const std::byte>{
            reinterpret_cast<const std::byte*>(bytes), size};
        const auto parsed = motion::parse_motion(span);
        if (!parsed.ok()) {
            return module_support::reject(probe, module.id,
                                          "MOT rejected by canonical parser: " + parsed.message);
        }
        const auto& document = *parsed.document;
        std::size_t comp2 = 0U;
        std::size_t comp3 = 0U;
        std::size_t other = 0U;
        std::size_t keys = 0U;
        for (const auto& track : document.tracks) {
            keys += track.key_count;
            if (track.compression == 2U) ++comp2;
            else if (track.compression == 3U) ++comp3;
            else ++other;
        }

        PipelineResult out;
        out.accepted = true;
        out.renderable = false;
        out.probe = probe;
        out.modules.push_back({"identity-probe", true});
        out.modules.push_back({"bounded-read-guard", true});
        out.modules.push_back({"canonical.mot.parser", true});
        out.modules.push_back({module.id, true});
        out.inspection.format = "MOT";
        out.inspection.root.id = "mot";
        out.inspection.root.title = "MOT motion";
        out.inspection.root.kind = InspectionKind::Document;
        out.inspection.root.source_span = SourceSpan{0U, size};
        const auto add = [&out](const char* name, std::string value, EvidenceLevel level) {
            out.inspection.root.properties.push_back({name, std::move(value), level});
        };
        add("SkeletonNodes", std::to_string(document.channel_domain_count),
            EvidenceLevel::ExeConfirmed);
        add("Tracks", std::to_string(document.tracks.size()), EvidenceLevel::ExeConfirmed);
        add("Keys", std::to_string(keys), EvidenceLevel::StructuralConfirmed);
        add("Compression3Tracks", std::to_string(comp3), EvidenceLevel::ExeConfirmed);
        add("Compression2Tracks", std::to_string(comp2), EvidenceLevel::ExeConfirmed);
        add("OtherCompressionTracks", std::to_string(other), EvidenceLevel::Recognized);
        add("EndFrame(+0x0C)", std::to_string(document.raw_f32_0c), EvidenceLevel::DataConfirmed);
        const auto word = [&](std::size_t at) { float v = 0.0F; std::memcpy(&v, bytes + at, sizeof v); return v; };
        if (size >= 0x1AU) {
            add("Repeats", (bytes[0x18U] & 1U) == 0U ? "no" : "yes, from frame " + std::to_string(word(0x10U)) + " to " + std::to_string(word(0x14U)),
                EvidenceLevel::ExeConfirmed);
        }
        add("Playback", "stage this MOT on a MOD with the same node count",
            EvidenceLevel::Recognized);
        // A lone MOT has no mesh or hierarchy: show its curves instead.
        if (auto chart = motion::render_motion_chart(document, 1080, 1440)) {
            out.image_preview = std::move(*chart);
            add("View", "channel curves per node (rotation / translation / scale)",
                EvidenceLevel::DataConfirmed);
        }

        std::ostringstream detail;
        detail << "MOT canonical reader | nodes=" << document.channel_domain_count
               << " tracks=" << document.tracks.size() << " comp3=" << comp3
               << " comp2=" << comp2 << " other=" << other
               << " endFrame=" << document.raw_f32_0c;
        out.detail = detail.str();
        return out;
    } catch (...) {
        return module_support::reject_minimal(probe);
    }
}

}  // namespace

NativeModule pac_module() noexcept {
    return {
        "formats.pac.archive-reader",
        "PAC",
        Format::Pac,
        ModuleKind::Structural,
        false,
        run_pac_module,
        capability(ResourceCapability::Inspection) | ResourceCapability::ChildResources |
            ResourceCapability::Container,
    };
}

NativeModule pnst_module() noexcept {
    return {
        "formats.pnst.archive-reader",
        "PNST",
        Format::Pnst,
        ModuleKind::Structural,
        false,
        run_pac_module,
        capability(ResourceCapability::Inspection) | ResourceCapability::ChildResources |
            ResourceCapability::Container,
    };
}

NativeModule mot_module() noexcept {
    return {
        "formats.mot.motion-reader",
        "MOT",
        Format::Mot,
        ModuleKind::Structural,
        false,
        run_mot_module,
        capability(ResourceCapability::Inspection) | ResourceCapability::ImagePreview,
    };
}

}  // namespace dmcresource
