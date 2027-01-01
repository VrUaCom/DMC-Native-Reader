#include "dmcresource/native_module.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "dmcresource/decode_pipeline.h"
#include "dmcresource/known_fields.h"
#include "dmcresource/module_support.h"
#include "dmcresource/raster_card.h"
#include "dmcresource/script_words.h"
#include "dmcresource/stage_config.h"
#include "dmcresource/stage_markers.h"

// The stage configuration members (stNNNcfg.pac): POS, EVE, CAM, ITM, STE,
// EST and SEF. Each opens with its Info (every record, read from the bytes)
// and its own picture: a top-view map of what it places, the difficulty
// table of EST programs, or the section layout of SEF.
namespace dmcresource {
namespace {

using namespace stage_config;

[[nodiscard]] std::string hex(std::uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof text, "0x%llX", static_cast<unsigned long long>(value));
    return text;
}

[[nodiscard]] Kind kind_of(Format format) noexcept {
    switch (format) {
    case Format::StagePos: return Kind::Pos;
    case Format::StageEve: return Kind::Eve;
    case Format::StageCam: return Kind::Cam;
    case Format::StageItm: return Kind::Itm;
    case Format::StageSte: return Kind::Ste;
    case Format::StageEst: return Kind::Est;
    default: return Kind::Sef;
    }
}

void property(InspectionNode& node, std::string key, std::string value,
              EvidenceLevel evidence = EvidenceLevel::DataConfirmed) {
    node.properties.push_back({std::move(key), std::move(value), evidence});
}

template <typename Document>
void add_notes(InspectionNode& root, const Result<Document>& read) {
    if (read.notes.empty()) return;
    InspectionNode notes;
    notes.id = "notes";
    notes.title = "Reader notes";
    notes.kind = InspectionKind::Diagnostic;
    for (const auto& note : read.notes) {
        const char* level = note.severity == Severity::Error ? "error"
                            : note.severity == Severity::Warning ? "warning" : "note";
        property(notes, std::string{level} + " at " + hex(note.offset), note.message,
                 EvidenceLevel::StructuralConfirmed);
    }
    root.children.push_back(std::move(notes));
}

[[nodiscard]] std::string shorter(float v) {
    char text[32];
    std::snprintf(text, sizeof text, "%.5g", static_cast<double>(v));
    return text;
}
[[nodiscard]] std::string place(const stage_config::Vec3& v) { return shorter(v.x) + ", " + shorter(v.y) + ", " + shorter(v.z); }

// One camera of CAM in words (stage_config.h has the places of it all).
void add_camera(InspectionNode& root, std::size_t index, const CamShot& c) {
    constexpr auto kExe = EvidenceLevel::ExeConfirmed;
    constexpr float kDegrees = 57.29578F;
    InspectionNode node;
    node.id = "camera-" + std::to_string(index);
    const char* const names[] = {"fixed", "on a rail", "on a wide rail (the game does not work it)", "carried by the player",
                                 "free, turned anew", "free"};
    node.title = "Camera " + std::to_string(index) + ": " + names[static_cast<std::size_t>(c.kind)];
    node.kind = InspectionKind::Object;
    node.source_span = SourceSpan{c.offset, c.size};
    property(node, "Zones", std::to_string(c.zones.size()), kExe);
    property(node, "Priority", std::to_string(c.priority) + (c.priority == 0U ? " (first)" : ""), kExe);
    if (c.air_raid_only) property(node, "Only", "while the player flies in Devil Trigger (Air Raid)", kExe);
    if (c.shadows != 0U) {
        const char* const modes[] = {"none", "full shadows", "a round spot", "off for good"};
        property(node, "Shadows", c.shadows <= 4U ? modes[c.shadows - 1U] : std::to_string(c.shadows), kExe);
    }
    if (c.effect_group != 0U) property(node, "Screen effect group", std::to_string(c.effect_group), kExe);
    std::string blends;
    for (const auto& [before, frames] : c.blends)
        blends += (blends.empty() ? "" : ", ") + std::string{"from "} + std::to_string(before) + " in " + std::to_string(frames) + " frames";
    property(node, "Glides over", blends.empty() ? "never: it cuts" : blends, kExe);
    if (!c.eye.empty()) {
        for (std::size_t p = 0U; p < c.eye.size(); ++p) {
            const std::string which = c.eye.size() > 1U ? " " + std::to_string(p) : "";
            property(node, "Eye" + which, place(c.eye[p]) + (c.kind == CamKind::Carried ? " from the player" : "") + "  view " + shorter(c.fov[p] * kDegrees) +
                                              " degrees" + (c.roll[p] == 0.0F ? "" : "  roll " + shorter(c.roll[p] * kDegrees)), kExe);
            if (c.aim == 0U || c.lock != 0U || c.eye.size() > 1U) property(node, (c.eye.size() > 1U ? "Aim rail" : "Aim place") + which, place(c.target[p]), kExe);
        }
        property(node, "Looks at", c.aim == 0U ? (c.eye.size() > 1U ? "the aim rail" : "the aim place")
                                   : c.aim == 1U ? "the player, with " + place(c.own_aim) + " added along the player's own axes"
                                                 : "the player, with " + place(c.beside) + " added", kExe);
        if (c.lock != 0U) property(node, "Aim held", c.lock == 1U ? "its height" : "all but its height", kExe);
        if (c.by_distance[2] != 0.0F && c.by_distance[3] != 0.0F)
            property(node, c.zoom_moves_eye ? "Distance changes the eye's place" : "Distance changes the view",
                     "times " + shorter(c.by_distance[2]) + " up to " + shorter(c.by_distance[0]) + " units, times " + shorter(c.by_distance[3]) + " from " + shorter(c.by_distance[1]), kExe);
        if (c.jump != 0U) property(node, "While the player jumps", c.jump == 1U ? "the eye goes with the aim" : c.jump == 2U ? "the aim waits for the landing" : "both", kExe);
        if (c.fight_angle != 0.0F) property(node, "View in a fight", "times " + shorter(c.fight_angle), kExe);
    }
    root.children.push_back(std::move(node));
}

// Every marker as an Info child: its title, then its description lines.
void add_markers(InspectionNode& root, const std::vector<stage_markers::Marker>& markers) {
    for (const auto& marker : markers) {
        InspectionNode node;
        node.id = marker.label;
        node.title = marker.title;
        node.kind = InspectionKind::Object;
        node.source_span = SourceSpan{marker.offset, 0U};
        for (const auto& [name, value] : marker.fields) property(node, name, value);
        root.children.push_back(std::move(node));
    }
}

// EST: rows of programs by difficulty, each cell the program it runs.
ImagePreview render_est(const EstDocument& doc) {
    raster::Canvas canvas(1080, 1080);
    canvas.fill(0, 0, 1080, 1080, raster::kBackground);
    const int scale = 2;
    canvas.text(16, 12, "EST  enemy set programs by difficulty", raster::kLabel, 3);
    const int top = 60, row_h = 26, col0 = 16, col_w = 200;
    canvas.text(col0, top, "ROW", raster::kDim, scale);
    for (std::size_t mode = 0; mode < kEstModes; ++mode) {
        canvas.text(col0 + 80 + static_cast<int>(mode) * col_w * 9 / 10, top, kEstModeNames[mode], raster::kDim,
                    scale);
    }
    int y = top + row_h;
    for (std::size_t row = 0; row < doc.rows.size() && y + row_h < 1080; ++row, y += row_h) {
        canvas.text(col0, y, std::to_string(row), raster::kLabel, scale);
        for (std::size_t mode = 0; mode < kEstModes; ++mode) {
            const auto index = doc.rows[row][mode];
            std::string cell = "-";
            if (index >= 0 && static_cast<std::size_t>(index) < doc.programs.size()) {
                cell = "P" + std::to_string(index) + " " +
                       std::to_string(doc.programs[static_cast<std::size_t>(index)].commands.size()) + " cmd";
            }
            canvas.text(col0 + 80 + static_cast<int>(mode) * col_w * 9 / 10, y, cell,
                        index >= 0 ? raster::kAccent : raster::kDim, scale);
        }
    }
    return canvas.take();
}

// SEF: the sections laid out as bars over the file.
ImagePreview render_sef(const SefDocument& doc, std::size_t size) {
    raster::Canvas canvas(1080, 720);
    canvas.fill(0, 0, 1080, 720, raster::kBackground);
    canvas.text(16, 12, "SEF  screen effects of the stage", raster::kLabel, 3);
    const int left = 16, right = 1064, top = 70;
    const auto to_x = [&](std::uint64_t at) {
        return left + static_cast<int>(static_cast<double>(at) / static_cast<double>(std::max<std::size_t>(size, 1U)) *
                                       (right - left));
    };
    canvas.fill(left, top, right, top + 30, raster::kPanel);
    for (std::size_t i = 0; i < doc.sections.size(); ++i) {
        const auto& s = doc.sections[i];
        const raster::Rgb color = i % 2U == 0U ? raster::Rgb{80, 200, 240} : raster::Rgb{250, 160, 60};
        canvas.fill(to_x(s.offset), top, std::max(to_x(s.offset + s.size), to_x(s.offset) + 1), top + 30, color);
        const int y = top + 50 + static_cast<int>(i) * 24;
        if (y > 700) break;
        canvas.text(left, y,
                    "SECTION " + std::to_string(i) + "  AT " + hex(s.offset) + "  " + std::to_string(s.size) +
                        " BYTES  VALUE " + std::to_string(s.value),
                    color, 2);
    }
    return canvas.take();
}

PipelineResult run_stage_config(const NativeModule& module, std::string_view, const std::uint8_t* bytes,
                                std::size_t size, const ProbeResult& probe) noexcept {
    try {
        const Bytes data{bytes, size};
        const auto kind = kind_of(module.format);
        PipelineResult out;
        out.accepted = true;
        out.renderable = false;
        out.probe = probe;
        out.modules.push_back({"identity-probe", true});
        out.modules.push_back({"bounded-read-guard", true});
        out.modules.push_back({module.id, true});
        auto& root = out.inspection.root;
        out.inspection.format = kind_name(kind);
        root.id = kind_name(kind);
        root.kind = InspectionKind::Document;
        root.source_span = SourceSpan{0U, size};
        root.title = std::string{kind_name(kind)} + " - " + stage_markers::kind_meaning(kind);

        const auto header_props = [&](const Header& header, std::size_t records) {
            property(root, "Version", std::to_string(header.version), EvidenceLevel::StructuralConfirmed);
            property(root, "Records declared", std::to_string(header.count), EvidenceLevel::StructuralConfirmed);
            property(root, "Records read", std::to_string(records));
        };
        const auto plan = [&](const std::vector<stage_markers::Marker>& markers) {
            add_markers(root, markers);
            out.image_preview = stage_markers::render_plan(
                markers, std::string{kind_name(kind)} + "  " + stage_markers::kind_meaning(kind));
        };
        std::string reject;
        std::size_t count = 0U;

        switch (kind) {
        case Kind::Pos: {
            const auto read = read_pos(data);
            if (!read.ok()) { reject = read.notes.empty() ? "" : read.notes.back().message; break; }
            header_props(read.document.header, read.document.records.size());
            property(root, "Room in the file", std::to_string(read.document.capacity) + " records");
            plan(stage_markers::read_markers(kind, data));
            add_notes(root, read);
            count = read.document.records.size();
            break;
        }
        case Kind::Eve: {
            const auto read = read_eve(data);
            if (!read.ok()) { reject = read.notes.empty() ? "" : read.notes.back().message; break; }
            header_props(read.document.header, read.document.records.size());
            plan(stage_markers::read_markers(kind, data));
            add_notes(root, read);
            count = read.document.records.size();
            break;
        }
        case Kind::Cam: {
            const auto read = read_cam(data);
            if (!read.ok()) { reject = read.notes.empty() ? "" : read.notes.back().message; break; }
            const auto& doc = read.document;
            const auto shots = read_cam_shots(data);
            header_props(doc.header, shots.size());
            property(root, "Zones", std::to_string(doc.areas.size()));
            property(root, "Rails", std::to_string(doc.paths.size() / 2U));
            for (std::size_t i = 0; i < shots.size(); ++i) add_camera(root, i, shots[i]);
            plan(stage_markers::read_markers(kind, data));
            add_notes(root, read);
            count = doc.areas.size() + doc.paths.size();
            break;
        }
        case Kind::Itm: {
            const auto read = read_itm(data);
            if (!read.ok()) { reject = read.notes.empty() ? "" : read.notes.back().message; break; }
            header_props(read.document.header, read.document.records.size());
            plan(stage_markers::read_markers(kind, data));
            add_notes(root, read);
            count = read.document.records.size();
            break;
        }
        case Kind::Ste: {
            const auto read = read_ste(data);
            if (!read.ok()) { reject = read.notes.empty() ? "" : read.notes.back().message; break; }
            header_props(read.document.header, read.document.records.size());
            plan(stage_markers::read_markers(kind, data));
            add_notes(root, read);
            count = read.document.records.size();
            break;
        }
        case Kind::Est: {
            const auto read = read_est(data);
            if (!read.ok()) { reject = read.notes.empty() ? "" : read.notes.back().message; break; }
            const auto& doc = read.document;
            header_props(doc.header, doc.rows.size());
            property(root, "Table at", hex(doc.table_offset), EvidenceLevel::StructuralConfirmed);
            property(root, "Programs", std::to_string(doc.programs.size()));
            property(root, "An enemy's kind", "each enemy has its own use: a Blood-goyle with a kind starts as a fragment, Cerberus and Nevan choose "
                                              "the version of the fight; for the Sins no code was found that reads it", EvidenceLevel::ExeConfirmed);
            property(root, "Extra values", "the Sins: value 1 set to 1, gone once the player is 1000 units above; Greed: value 2, whom it calls; "
                                           "Vergil: value 0, which of his fights", EvidenceLevel::ExeConfirmed);
            for (std::size_t row = 0; row < doc.rows.size(); ++row) {
                InspectionNode node;
                node.id = "row-" + std::to_string(row);
                node.title = "Row " + std::to_string(row);
                node.kind = InspectionKind::Object;
                for (std::size_t mode = 0; mode < kEstModes; ++mode) {
                    const auto index = doc.rows[row][mode];
                    property(node, kEstModeNames[mode], index < 0 ? "none" : "program " + std::to_string(index));
                }
                root.children.push_back(std::move(node));
            }
            for (std::size_t p = 0; p < doc.programs.size(); ++p) {
                const auto& program = doc.programs[p];
                InspectionNode node;
                node.id = "program-" + std::to_string(p);
                node.title = "Program " + std::to_string(p) + " at " + hex(program.offset);
                node.kind = InspectionKind::Object;
                node.source_span = SourceSpan{program.offset, 0U};
                for (const auto& command : program.commands) {
                    const auto word = script_words::wave(command.code);
                    auto args = script_words::arguments(word, command.arguments);
                    // Waiting has two forms: by time, or until few enough are left.
                    if (const auto& a = command.arguments; command.code == 9U && a.size() >= 2U) {
                        args = a[0] == 1 ? std::to_string(a[1]) + " frames"
                                         : "until " + std::to_string(a[1]) + " or fewer enemies are left" +
                                               (a.size() > 2U && a[2] > 0 ? ", then " + std::to_string(a[2]) + " frames" : "");
                    }
                    if (!word.meaning.empty()) args += (args.empty() ? "" : "  ") + std::string{"("} + std::string{word.meaning} + ")";
                    property(node, word.name.empty() ? "Command " + std::to_string(command.code) : std::string{word.name}, args.empty() ? "-" : args, EvidenceLevel::ExeConfirmed);
                }
                if (!program.terminated) property(node, "End", "no zero word before the table");
                root.children.push_back(std::move(node));
            }
            add_notes(root, read);
            out.image_preview = render_est(doc);
            count = doc.rows.size();
            break;
        }
        case Kind::Sef: {
            const auto read = read_sef(data);
            if (!read.ok()) { reject = read.notes.empty() ? "" : read.notes.back().message; break; }
            const auto& doc = read.document;
            property(root, "Effects", std::to_string(doc.sections_declared), EvidenceLevel::StructuralConfirmed);
            property(root, "Valid mark", std::to_string(doc.field6) + (doc.field6 == 1U ? "" : " (1 in the game's files)"), EvidenceLevel::DataConfirmed);
            for (std::size_t i = 0; i < doc.sections.size(); ++i) {
                const auto& s = doc.sections[i];
                InspectionNode node;
                node.id = "section-" + std::to_string(i);
                const auto effect = known_fields::screen_effect(s.value);
                node.title = effect.name.empty() ? "Section " + std::to_string(i) : std::string{effect.name};
                node.kind = InspectionKind::Object;
                node.source_span = SourceSpan{s.offset, s.size};
                property(node, "Offset", hex(s.offset));
                property(node, "Size", std::to_string(s.size) + " bytes");
                property(node, "Kind", std::to_string(s.value) + (effect.name.empty() ? " (the game has no such effect)" : ": " + std::string{effect.meaning}),
                         EvidenceLevel::ExeConfirmed);
                const auto body = data.subspan(static_cast<std::size_t>(s.offset), static_cast<std::size_t>(s.size));
                known_fields::add(node, body, effect.fields);
                if (effect.least != 0U && body.size() >= effect.least) {
                    property(node, "Drawn in group", std::to_string(body[effect.least - 1U]), EvidenceLevel::ExeConfirmed);
                } else if (effect.least != 0U) {
                    property(node, "Too short", std::to_string(effect.least) + " bytes are needed", EvidenceLevel::ExeConfirmed);
                }
                root.children.push_back(std::move(node));
            }
            add_notes(root, read);
            out.image_preview = render_sef(doc, size);
            count = doc.sections.size();
            break;
        }
        }
        if (!reject.empty() || out.inspection.root.properties.empty()) {
            return module_support::reject(probe, module.id,
                                          std::string{"not a "} + kind_name(kind) + " member: " + reject);
        }
        out.detail = std::string{kind_name(kind)} + " | " + stage_markers::kind_meaning(kind) + " | " +
                     std::to_string(count) + " read";
        return out;
    } catch (...) {
        return module_support::reject(probe, module.id, "stage config module failed");
    }
}

[[nodiscard]] NativeModule make(const char* id, const char* family, Format format) noexcept {
    return {id, family, format, ModuleKind::Structural, false, run_stage_config,
            capability(ResourceCapability::Inspection) | ResourceCapability::ImagePreview};
}

}  // namespace

std::vector<NativeModule> stage_config_modules() noexcept {
    return {
        make("formats.stage-cfg.pos", "POS", Format::StagePos),
        make("formats.stage-cfg.eve", "EVE", Format::StageEve),
        make("formats.stage-cfg.cam", "CAM", Format::StageCam),
        make("formats.stage-cfg.itm", "ITM", Format::StageItm),
        make("formats.stage-cfg.ste", "STE", Format::StageSte),
        make("formats.stage-cfg.est", "EST", Format::StageEst),
        make("formats.stage-cfg.sef", "SEF", Format::StageSef),
    };
}

}  // namespace dmcresource
