#include "dmcresource/native_module.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dmc_rengine/formats/lig2.hpp"
#include "dmc_rengine/formats/so/graph.hpp"
#include "dmc_rengine/formats/stage_txt.hpp"
#include "dmcresource/demo.h"
#include "dmcresource/known_fields.h"
#include "dmcresource/decode_pipeline.h"
#include "dmcresource/format_views.h"
#include "dmcresource/game_lights.h"
#include "dmcresource/light_scene.h"
#include "dmcresource/messages.h"
#include "dmcresource/motion/coat_states.h"
#include "dmcresource/module_support.h"
#include "dmcresource/plain_text.h"
#include "dmcresource/raster_card.h"
#include "dmcresource/sound.h"
#include "dmcresource/video.h"

// The remaining stage and enemy families, each opening with its Info:
// LIG2 lighting tables, DCA records, stage text (#SET, DOOR, BOXIN,
// NEXTROOM), .index name lists, SO graphs, dbsT
// sound tables, the player's settings, HID clips, the SPUMAPDT map
// and VAGp sound. Readers from dmc-rengine-cpp where it has them (LIG2,
// DCA, stage text, SO); the rest from the stage corpus reverse notes. Field
// names are given only where they are settled; everything else is shown as
// the numbers it holds. The SO volume and link tables of dmc-rengine-cpp are
// not here: they are the collision shapes and attack indices (COLSHAPE,
// COLINDEX) the Reader already reads from the EXE.
namespace dmcresource {
namespace {

namespace rf = dmc::rengine::formats;

[[nodiscard]] std::string hex(std::uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof text, "0x%llX", static_cast<unsigned long long>(value));
    return text;
}

[[nodiscard]] std::string number(float value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.4g", static_cast<double>(value));
    return text;
}

[[nodiscard]] std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t at) noexcept {
    std::uint32_t v = 0U;
    std::memcpy(&v, b.data() + at, 4U);
    return v;
}

[[nodiscard]] float f32(std::span<const std::uint8_t> b, std::size_t at) noexcept {
    float v = 0.0F;
    std::memcpy(&v, b.data() + at, 4U);
    return v;
}

void property(InspectionNode& node, std::string key, std::string value,
              EvidenceLevel evidence = EvidenceLevel::DataConfirmed) {
    node.properties.push_back({std::move(key), std::move(value), evidence});
}

void add_diagnostics(InspectionNode& root, const std::vector<rf::ParseDiagnostic>& diagnostics) {
    if (diagnostics.empty()) return;
    InspectionNode notes;
    notes.id = "notes";
    notes.title = "Reader notes";
    notes.kind = InspectionKind::Diagnostic;
    for (const auto& d : diagnostics) {
        property(notes, std::string{rf::to_string(d.severity)} + " at " + hex(d.offset), d.message,
                 EvidenceLevel::StructuralConfirmed);
    }
    root.children.push_back(std::move(notes));
}

// One record as a row of floats (or u32 where a float would not be a number).
[[nodiscard]] std::string words_text(std::span<const std::uint8_t> b, std::size_t at, std::size_t words) {
    std::string text;
    for (std::size_t w = 0; w < words && at + w * 4U + 4U <= b.size(); ++w) {
        const float f = f32(b, at + w * 4U);
        const auto raw = u32(b, at + w * 4U);
        if (!text.empty()) text += "  ";
        const bool readable = std::isfinite(f) && (raw == 0U || (std::fabs(f) > 1.0e-6F && std::fabs(f) < 1.0e7F));
        text += readable ? number(f) : hex(raw);
    }
    return text;
}

void add_rows(InspectionNode& root, std::string_view title, std::span<const std::uint8_t> b, std::size_t first,
              std::size_t stride, std::size_t count, EvidenceLevel evidence = EvidenceLevel::PreservedUndecoded, std::size_t max_rows = 256U) {
    InspectionNode rows;
    rows.id = "records";
    rows.title = std::string{title};
    rows.kind = InspectionKind::Collection;
    for (std::size_t r = 0; r < count && r < max_rows; ++r) {
        property(rows, std::to_string(r) + " @" + hex(first + r * stride),
                 words_text(b, first + r * stride, stride / 4U), evidence);
    }
    if (count > max_rows) property(rows, "...", std::to_string(count - max_rows) + " more");
    root.children.push_back(std::move(rows));
}

// The words of a record as numbers; NaN where a word is no readable float.
[[nodiscard]] std::vector<float> floats_at(std::span<const std::uint8_t> b, std::size_t at, std::size_t words) {
    std::vector<float> out;
    for (std::size_t w = 0; w < words && at + w * 4U + 4U <= b.size(); ++w) {
        const float f = f32(b, at + w * 4U);
        const bool readable = std::isfinite(f) && (u32(b, at + w * 4U) == 0U || (std::fabs(f) > 1.0e-6F && std::fabs(f) < 1.0e7F));
        out.push_back(readable ? f : std::numeric_limits<float>::quiet_NaN());
    }
    return out;
}

void add_settings(InspectionNode& root, std::span<const std::uint8_t> b, std::span<const known_fields::Field> fields,
                  std::size_t numbers) {
    if (fields.empty()) return;
    if (numbers > fields.size())
        property(root, "Not used", "the game reads " + std::to_string(fields.size()) + " of the " + std::to_string(numbers) +
                     " numbers; no code was found that reads the other " + std::to_string(numbers - fields.size()),
                 EvidenceLevel::ExeConfirmed);
    InspectionNode node;
    node.id = "settings";
    node.title = "What is known";
    node.kind = InspectionKind::Collection;
    known_fields::add(node, b, fields);
    root.children.push_back(std::move(node));
}

[[nodiscard]] views::NumberTable number_table(std::span<const std::uint8_t> b, std::size_t rows, std::string title, std::string note) {
    views::NumberTable out{title + std::to_string(rows * 4U) + " VALUES", std::move(note), {"+0", "+4", "+8", "+C"}, {}};
    for (std::size_t r = 0; r < rows; ++r) out.rows.push_back(floats_at(b, r * 16U, 4U));
    return out;
}

PipelineResult start(const NativeModule& module, const ProbeResult& probe, std::size_t size, std::string title) {
    PipelineResult out;
    out.accepted = true;
    out.renderable = false;
    out.probe = probe;
    out.modules.push_back({"identity-probe", true});
    out.modules.push_back({"bounded-read-guard", true});
    out.modules.push_back({module.id, true});
    out.inspection.format = module.family;
    out.inspection.root.id = module.family;
    out.inspection.root.title = std::move(title);
    out.inspection.root.kind = InspectionKind::Document;
    out.inspection.root.source_span = SourceSpan{0U, size};
    return out;
}

PipelineResult run_family(const NativeModule& module, std::string_view filename, const std::uint8_t* bytes,
                          std::size_t size, const ProbeResult& probe) noexcept {
    try {
        const std::span<const std::uint8_t> data{bytes, size};
        const auto raw = std::as_bytes(data);
        switch (module.format) {
        case Format::Lig2: {
            const auto scan = rf::lig2::RecordScanner::scan(raw);
            if (!scan.ok() || size < 4U || std::memcmp(bytes, "LIG2", 4U) != 0) break;
            auto out = start(module, probe, size, "LIG2 - stage lighting table");
            auto& root = out.inspection.root;
            property(root, "Records", std::to_string(scan.records.size()) + " of 0x30 bytes after a 0x20-byte header",
                     EvidenceLevel::StructuralConfirmed);
            // The lights as the game reads them (game_lights.h: the header's
            // ambients and static-light count, each record's fields), and
            // which of them the stage's objects and a model would pick.
            const auto table = game_lights::read_light_table(data);
            if (table) {
                namespace gl = game_lights;
                const auto rgb = [](const std::array<float, 3>& c) {
                    return number(c[0]) + " " + number(c[1]) + " " + number(c[2]);
                };
                property(root, "Lights", gl::describe(*table), EvidenceLevel::DataConfirmed);
                property(root, "Ambient (stage objects)", rgb(table->ambient) + "  (header +0x0C, 0..255)",
                         EvidenceLevel::DataConfirmed);
                property(root, "Ambient (models)", rgb(table->ambient_mask2) + "  (header +0x06, mask 2)",
                         EvidenceLevel::DataConfirmed);
                property(root, "Static lights kept", std::to_string(table->static_light_count) + "  (header +0x04)",
                         EvidenceLevel::DataConfirmed);
                property(root, "Stage objects can pick",
                         std::to_string(gl::candidate_count(*table, 1U | 4U, gl::ListKind::main)) +
                             " lights (mask 1: flags 1 and 3)",
                         EvidenceLevel::DataConfirmed);
                property(root, "Models can pick",
                         std::to_string(gl::candidate_count(*table, 2U | 4U, gl::ListKind::main)) +
                             " lights (mask 2: flags 1 and 2)",
                         EvidenceLevel::DataConfirmed);
                InspectionNode lights;
                lights.id = "lights";
                lights.title = "Lights";
                lights.kind = InspectionKind::Collection;
                for (const auto& r : table->records) {
                    if (!r.active) continue;
                    InspectionNode light;
                    light.id = "light-" + std::to_string(r.index);
                    light.title = "Light " + std::to_string(r.index) + " (" + light_scene::type_name(r) + ")";
                    light.kind = InspectionKind::Collection;
                    for (auto& [key, value] : light_scene::fields(r)) property(light, key, std::move(value), EvidenceLevel::DataConfirmed);
                    lights.children.push_back(std::move(light));
                }
                root.children.push_back(std::move(lights));
            } else {
                property(root, "Fields", "each record shown as its twelve words", EvidenceLevel::PreservedUndecoded);
            }
            add_rows(root, "Records (raw words)", data, rf::lig2::header_size, rf::lig2::record_size,
                     scan.records.size(), table ? EvidenceLevel::StructuralConfirmed : EvidenceLevel::PreservedUndecoded);
            add_diagnostics(root, scan.diagnostics);
            // The lamps in space.
            if (table) {
                out.scene = light_scene::scene(*table);
                out.renderable = out.scene.has_geometry();
            }
            out.detail = table ? game_lights::describe(*table)
                               : "LIG2 | " + std::to_string(scan.records.size()) + " records";
            return out;
        }
        case Format::Dca: {
            const auto paths = known_fields::camera_paths(data);
            if (!paths) break;
            auto out = start(module, probe, size, "DCA - camera flights of the stage");
            auto& root = out.inspection.root;
            property(root, "Camera flights", std::to_string(paths->size()) + " of 0x410 bytes after a 0x10-byte header", EvidenceLevel::ExeConfirmed);
            property(root, "Use", "The stage's script starts one by its number: the camera flies through the points on a smooth curve.",
                     EvidenceLevel::ExeConfirmed);
            for (std::size_t i = 0; i < paths->size(); ++i) {
                const auto& path = (*paths)[i];
                InspectionNode node;
                node.id = "flight-" + std::to_string(i);
                node.title = "Camera flight " + std::to_string(i);
                node.kind = InspectionKind::Object;
                node.source_span = SourceSpan{0x10U + i * 0x410U, 0x410U};
                char seconds[32];
                std::snprintf(seconds, sizeof seconds, " (%.2f s)", path.frames / 60.0);
                property(node, "Length", std::to_string(path.frames) + " frames" + seconds, EvidenceLevel::ExeConfirmed);
                property(node, "Points", std::to_string(path.eye.size()), EvidenceLevel::ExeConfirmed);
                const auto place = [](const std::array<float, 3>& v) { return number(v[0]) + ", " + number(v[1]) + ", " + number(v[2]); };
                for (std::size_t p = 0; p < path.eye.size(); ++p) {
                    property(node, "Point " + std::to_string(p),
                             "from " + place(path.eye[p]) + "  to " + place(path.target[p]) + "  view " + number(path.view_degrees[p]) +
                                 " degrees" + (std::fabs(path.roll_degrees[p]) < 0.005F ? std::string{} : "  roll " + number(path.roll_degrees[p])),
                             EvidenceLevel::ExeConfirmed);
                }
                root.children.push_back(std::move(node));
            }
            out.image_preview = views::render_camera_paths(*paths);
            out.detail = "DCA | " + std::to_string(paths->size()) + " camera flights";
            return out;
        }
        case Format::StageText: {
            const auto lex = rf::stage_txt::Lexer::scan(raw);
            if (!lex.ok()) break;
            auto out = start(module, probe, size, "Stage text - room setup");
            auto& root = out.inspection.root;
            using rf::stage_txt::TokenKind;
            const auto count = [&](TokenKind kind) { return std::to_string(lex.by_kind(kind).size()); };
            property(root, "#SET", count(TokenKind::directive_set));
            property(root, "DOOR", count(TokenKind::door));
            property(root, "BOXIN", count(TokenKind::box_in));
            property(root, "NEXTROOM", count(TokenKind::next_room));
            property(root, "Stage-set values", count(TokenKind::stage_set_value));
            property(root, "Tokens", std::to_string(lex.tokens.size()));
            // Each directive line: the directive and what follows it on that line.
            InspectionNode lines;
            lines.id = "directives";
            lines.title = "Directives";
            lines.kind = InspectionKind::Collection;
            for (std::size_t i = 0; i < lex.tokens.size() && lines.properties.size() < 400U; ++i) {
                const auto& t = lex.tokens[i];
                if (t.kind != TokenKind::directive_set && t.kind != TokenKind::door && t.kind != TokenKind::box_in &&
                    t.kind != TokenKind::next_room) {
                    continue;
                }
                std::string rest;
                for (std::size_t j = i + 1U; j < lex.tokens.size() && lex.tokens[j].line == t.line; ++j) {
                    rest += (rest.empty() ? "" : " ") + lex.tokens[j].value;
                }
                property(lines, "line " + std::to_string(t.line) + " " + t.value, rest);
            }
            root.children.push_back(std::move(lines));
            add_diagnostics(root, lex.diagnostics);
            out.detail = "Stage text | " + count(TokenKind::door) + " doors";
            return out;
        }
        case Format::NameIndex: {
            auto out = start(module, probe, size, "Name index - container slot names");
            auto& root = out.inspection.root;
            InspectionNode names;
            names.id = "names";
            names.title = "Slots";
            names.kind = InspectionKind::Collection;
            std::size_t slot = 0U, at = 0U;
            bool marker = false;
            while (at < size) {
                auto end = std::find(data.begin() + static_cast<std::ptrdiff_t>(at), data.end(), '\n') - data.begin();
                std::string line(reinterpret_cast<const char*>(bytes + at), static_cast<std::size_t>(end) - at);
                while (!line.empty() && (line.back() == '\r' || line.back() == '\0')) line.pop_back();
                at = static_cast<std::size_t>(end) + 1U;
                if (line.empty()) continue;
                if (slot == 0U && !marker && line == "PNST") {
                    marker = true;
                    continue;
                }
                if (names.properties.size() < 1024U) property(names, "slot " + std::to_string(slot), line);
                ++slot;
            }
            property(root, "Names", std::to_string(slot));
            if (marker) property(root, "Marker line", "PNST");
            root.children.push_back(std::move(names));
            out.detail = "Name index | " + std::to_string(slot) + " names";
            return out;
        }
        case Format::SoundHeader: {
            // "Head": u32 0x20, u32 1, header size, body size, then the
            // offsets of "Prog", "Smpl", "Vagi". Each chunk: tag, size, the
            // last index, 0xFFFFFFFF, then its entries.
            if (size < 0x20U) break;
            const auto chunk_at = [&](std::size_t field) { return static_cast<std::size_t>(u32(data, field)); };
            const std::size_t prog = chunk_at(0x14U), smpl = chunk_at(0x18U), vagi = chunk_at(0x1CU);
            const auto chunk_ok = [&](std::size_t at, const char* tag) {
                return at + 16U <= size && std::memcmp(bytes + at, tag, 4U) == 0;
            };
            if (!chunk_ok(prog, "Prog") || !chunk_ok(smpl, "Smpl") || !chunk_ok(vagi, "Vagi")) break;
            auto out = start(module, probe, size, "Sound bank header (Head / Prog / Smpl / Vagi)");
            auto& root = out.inspection.root;
            property(root, "Header bytes", std::to_string(u32(data, 0x0CU)));
            property(root, "Sound body bytes (the VAG beside it)", std::to_string(u32(data, 0x10U)));
            const auto entries = [&](std::size_t at) { return static_cast<std::size_t>(u32(data, at + 8U)) + 1U; };
            property(root, "Programs (Prog)", std::to_string(entries(prog)));
            property(root, "Samples (Smpl)", std::to_string(entries(smpl)));
            property(root, "Sounds (Vagi)", std::to_string(entries(vagi)));
            // Vagi: 16-byte entries from +0x10: body offset, bytes, a word, rate.
            std::vector<views::SoundSpan> spans;
            InspectionNode sounds;
            sounds.id = "vagi";
            sounds.title = "Sounds in the body (Vagi)";
            sounds.kind = InspectionKind::Collection;
            const std::size_t vagi_end = std::min(size, vagi + static_cast<std::size_t>(u32(data, vagi + 4U)));
            for (std::size_t i = 0, at = vagi + 0x10U; i < entries(vagi) && at + 16U <= vagi_end; ++i, at += 16U) {
                spans.push_back({u32(data, at), u32(data, at + 4U), u32(data, at + 12U)});
                property(sounds, "sound " + std::to_string(i),
                         "at " + hex(u32(data, at)) + ", " + std::to_string(u32(data, at + 4U)) + " bytes, " +
                             std::to_string(u32(data, at + 12U)) + " Hz, word " + hex(u32(data, at + 8U)));
            }
            root.children.push_back(std::move(sounds));
            if (!spans.empty()) out.image_preview = views::render_sound_bank_view(spans);
            out.detail = "Sound header | " + std::to_string(entries(vagi)) + " sounds, " +
                         std::to_string(entries(smpl)) + " samples, " + std::to_string(entries(prog)) + " programs";
            return out;
        }
        case Format::MessageTable: {
            const auto table = messages::parse_table(filename, std::span<const std::uint8_t>{bytes, size});
            if (!table || table->messages.empty()) break;
            auto out = start(module, probe, size, "Message table - the game's texts");
            auto& root = out.inspection.root;
            property(root, "Messages", std::to_string(table->messages.size()));
            if (!table->language.empty()) property(root, "Language", table->language);
            InspectionNode list;
            list.id = "messages";
            list.title = "Messages";
            list.kind = InspectionKind::Collection;
            for (const auto& [number, message] : table->messages) {
                if (list.properties.size() >= 2000U) break;
                std::string text;
                for (const auto& page : message.pages) {
                    for (const auto& line : page.lines) {
                        if (!text.empty()) text += " / ";
                        text += line.text;
                    }
                }
                property(list, "# " + std::to_string(number), text.empty() ? "(empty)" : text);
            }
            root.children.push_back(std::move(list));
            out.detail = "Message table | " + std::to_string(table->messages.size()) + " messages";
            return out;
        }
        case Format::PlainText: {
            const auto all = plain_text::lines(std::span<const std::uint8_t>{bytes, size}, 4000U);
            auto out = start(module, probe, size, "Text");
            auto& root = out.inspection.root;
            property(root, "Lines", std::to_string(all.size()));
            InspectionNode text;
            text.id = "lines";
            text.title = "Lines";
            text.kind = InspectionKind::Collection;
            for (std::size_t i = 0; i < all.size(); ++i) property(text, "line " + std::to_string(i + 1U), all[i]);
            root.children.push_back(std::move(text));
            out.detail = "Text | " + std::to_string(all.size()) + " lines";
            return out;
        }
        case Format::SoGraph: {
            const auto parsed = rf::so::graph::parse(raw);
            if (!parsed.ok()) break;
            auto out = start(module, probe, size, "SO graph - blocks of an action script");
            auto& root = out.inspection.root;
            property(root, "What it is", "An action script of an enemy (its slot stands before the attack list and the hit shapes). "
                                         "This one's actions could not be followed from the start, so its blocks are listed.",
                     EvidenceLevel::StructuralConfirmed);
            property(root, "Blocks", std::to_string(parsed.blocks.size()), EvidenceLevel::StructuralConfirmed);
            for (std::size_t i = 0; i < parsed.blocks.size(); ++i) {
                const auto& block = parsed.blocks[i];
                InspectionNode node;
                node.id = "block-" + std::to_string(i);
                node.title = "Block " + std::to_string(i) + " (type " + std::to_string(block.type) + ")";
                node.kind = InspectionKind::Object;
                node.source_span = SourceSpan{block.base_offset, block.extent_size};
                property(node, "At", hex(block.base_offset));
                property(node, "Size", std::to_string(block.extent_size));
                property(node, "Entries", std::to_string(block.entry_offsets.size()));
                root.children.push_back(std::move(node));
            }
            add_diagnostics(root, parsed.diagnostics);
            out.detail = "SO graph | " + std::to_string(parsed.blocks.size()) + " blocks";
            return out;
        }
        case Format::SoundTable: {
            sound::SoundTable table;
            if (!sound::read_sound_table(data, &table)) break;
            auto out = start(module, probe, size, "dbsT - sound table");
            auto& root = out.inspection.root;
            property(root, "Records", std::to_string(table.records) + " of 32 bytes after a 16-byte header",
                     EvidenceLevel::StructuralConfirmed);
            property(root, "Header words", hex(table.header[0]) + "  " + hex(table.header[1]) + "  " + hex(table.header[2]));
            property(root, "Count field",
                     table.count_field < 0 ? "no header word equals the record count"
                                           : "the word at +" + std::to_string(4 + table.count_field * 4) +
                                                 " equals the record count");
            if (table.trailing != 0U) property(root, "Trailing bytes", std::to_string(table.trailing));
            InspectionNode sounds;
            sounds.id = "sounds";
            sounds.title = "Sounds by number";
            sounds.kind = InspectionKind::Collection;
            for (std::size_t i = 0; i < table.records && i < 4096U; ++i) {
                const auto r = data.subspan(16U + i * 32U, 32U);
                if (r[0] == 0U) continue;  // a number without a sound
                const auto half = [&](std::size_t at) { return static_cast<unsigned>(r[at] | (r[at + 1U] << 8U)); };
                std::string line = r[0] == 1U ? "plays program " + std::to_string(r[6]) + ", key " + std::to_string(r[7])
                                              : "works on a sound that plays (command " + std::to_string(r[0]) + ")";
                line += ", volume " + std::to_string(r[0x0CU]) + " of 127";
                if (r[0x0DU] != 64U) line += r[0x0DU] < 64U ? ", from the left" : ", from the right";
                if (const auto pitch = static_cast<std::int16_t>(half(0x0EU)); pitch != 0) line += ", pitch " + std::to_string(pitch);
                if (const unsigned next = half(0x16U); next != 0xFFFFU && next != i) line += ", then sound " + std::to_string(next);
                property(sounds, "Sound " + std::to_string(i), line + ", importance " + std::to_string(r[9]), EvidenceLevel::ExeConfirmed);
            }
            root.children.push_back(std::move(sounds));
            add_rows(root, "Records", data, 16U, 32U, table.records, EvidenceLevel::StructuralConfirmed);
            out.detail = "dbsT | " + std::to_string(table.records) + " sounds";
            return out;
        }
        case Format::FloatTable: {
            if (size < 16U) break;
            auto out = start(module, probe, size, "ff&A - player settings (player slot 9)");
            auto& root = out.inspection.root;
            const std::size_t rows = std::min(size / 16U, known_fields::kPlayerSettings / 4U);
            property(root, "Use",
                     "Kept at the player object +0x3DE8 and read at fixed places: falls, dodges, Devil Trigger, heights. "
                     "The same in every character and costume of the game.",
                     EvidenceLevel::ExeConfirmed);
            property(root, "Numbers", std::to_string(rows * 4U) + " from the first byte; the file has no tag (\"ff&A\" is the number 10.4)",
                     EvidenceLevel::ExeConfirmed);
            add_settings(root, data, known_fields::player_settings(), known_fields::kPlayerSettings);
            add_rows(root, "All numbers, four a row", data, 0U, 16U, rows);
            out.image_preview = views::render_number_table(number_table(data, rows, "PLAYER SETTINGS  ", "FALLS, DODGES, DEVIL TRIGGER AND HEIGHTS; THE NAMED ONES ARE IN INFO"));
            out.detail = "ff&A | player settings, " + std::to_string(rows * 4U) + " numbers";
            return out;
        }
        case Format::CoatStates: {
            const auto table = motion::CoatStates::parse(data);
            if (!table) break;
            auto out = start(module, probe, size, "COATST - coat motion states (player slot 10)");
            auto& root = out.inspection.root;
            property(root, "States", std::to_string(table->count()) +
                         " entries of two u16 halves; the second is the record (5 floats)",
                     EvidenceLevel::ExeConfirmed);
            property(root, "Use",
                     "The motion script's opcode-3 channel 3 picks the state (0x1401F01F0 -> +0x39C5); on a "
                     "non-zero change 0x1401FBD00 / 0x1401FBD90 give the coat cloth the record's stiffness, "
                     "vertical gravity and wind. State 0 keeps the .clt's own values.",
                     EvidenceLevel::ExeConfirmed);
            InspectionNode rows;
            rows.id = "states";
            rows.title = "States";
            rows.kind = InspectionKind::Collection;
            for (std::size_t i = 0; i < table->count(); ++i) {
                const auto& r = table->records()[i];
                char line[160];
                std::snprintf(line, sizeof line, "record +0x%X (group +0x%X): stiffness %.4g, gravity y %.4g, "
                              "wind %.4g %.4g %.4g",
                              r.offset, r.group, static_cast<double>(r.stiffness), static_cast<double>(r.gravity_y),
                              static_cast<double>(r.wind[0]), static_cast<double>(r.wind[1]),
                              static_cast<double>(r.wind[2]));
                property(rows, "state " + std::to_string(i), line, EvidenceLevel::StructuralConfirmed);
            }
            root.children.push_back(std::move(rows));
            views::NumberTable numbers{"COAT STATES  " + std::to_string(table->count()), "HOW THE COAT HANGS IN EACH STATE OF THE MOTION SCRIPT",
                                       {"STIFFNESS", "GRAVITY Y", "WIND X", "WIND Y", "WIND Z"}, {}};
            for (const auto& r : table->records()) numbers.rows.push_back({r.stiffness, r.gravity_y, r.wind[0], r.wind[1], r.wind[2]});
            out.image_preview = views::render_number_table(numbers);
            out.detail = "COATST | " + std::to_string(table->count()) + " coat states";
            return out;
        }
        case Format::PlayerTuning: {
            if (size < 16U) break;
            auto out = start(module, probe, size, "PLTUNE - player tuning constants (player slot 11)");
            auto& root = out.inspection.root;
            property(root, "Use",
                     "Kept at the player object +0x3DF8 (0x140225D70) and read at fixed offsets by its action "
                     "handlers and the objects it owns (timers, speeds, ranges; 0x1401FEFF0, 0x1401D85D0 ...). "
                     "Gameplay only: nothing drawn depends on it.",
                     EvidenceLevel::ExeConfirmed);
            const auto moves = known_fields::move_settings(data);
            if (!moves.owner.empty()) property(root, "Moves of", std::string{moves.owner}, EvidenceLevel::ExeConfirmed);
            add_settings(root, data, moves.fields, moves.numbers);
            add_rows(root, "Values (four per row: floats, a few ints)", data, 0U, 16U, size / 16U);
            out.image_preview = views::render_number_table(
                number_table(data, size / 16U, "PLAYER TUNING  ", "TIMERS, SPEEDS AND RANGES OF THE PLAYER'S ACTIONS, FOUR A ROW"));
            out.detail = "PLTUNE | " + std::to_string(size / 4U) + " values";
            return out;
        }
        case Format::Hid: {
            const auto hid = demo::parse_hid(data);
            if (!hid) break;
            auto out = start(module, probe, size, "HID - parts shown and hidden");
            auto& root = out.inspection.root;
            property(root, "Use", "Shows and hides the parts of a model while a motion plays.", EvidenceLevel::ExeConfirmed);
            property(root, "Frames", number(hid->start) + " to " + number(hid->end), EvidenceLevel::ExeConfirmed);
            property(root, "Repeats", u32(data, 8U) == 0U ? "no" : "yes, from " + number(f32(data, 0x14U)) + " to " + number(f32(data, 0x18U)),
                     EvidenceLevel::ExeConfirmed);
            property(root, "Parts with keys", std::to_string(hid->objects.size()), EvidenceLevel::ExeConfirmed);
            InspectionNode parts;
            parts.id = "parts";
            parts.title = "Parts";
            parts.kind = InspectionKind::Collection;
            for (const auto& object : hid->objects) {
                std::string line = object.shown ? "shown" : "hidden";
                std::size_t changes = 0U;
                bool now = object.shown;
                for (const auto& key : object.keys) {
                    if (key.shown == now) continue;
                    now = key.shown;
                    if (++changes <= 16U) line += std::string{", "} + (now ? "shown" : "hidden") + " from " + number(key.frame);
                }
                if (changes > 16U) line += ", and " + std::to_string(changes - 16U) + " more changes";
                property(parts, "Part " + std::to_string(object.object), line, EvidenceLevel::ExeAndCorpusConfirmed);
            }
            if (!parts.properties.empty()) root.children.push_back(std::move(parts));
            out.detail = "HID | " + std::to_string(hid->objects.size()) + " parts";
            return out;
        }
        case Format::SpuMap: {
            auto out = start(module, probe, size, "SPUMAPDT - sound memory map");
            auto& root = out.inspection.root;
            const auto maps = known_fields::sound_memory_maps(data);
            property(root, "Use", "How the sound memory of the console is shared out. The game still keeps its sounds by it.", EvidenceLevel::ExeConfirmed);
            property(root, "Maps", std::to_string(maps.size()) + ", each of 16 regions", EvidenceLevel::ExeConfirmed);
            for (std::size_t m = 0; m < maps.size(); ++m) {
                InspectionNode node;
                node.id = "map-" + std::to_string(m);
                node.title = "Map " + std::to_string(m);
                node.kind = InspectionKind::Object;
                std::uint64_t at = known_fields::kFirstSoundRegion;
                for (std::size_t r = 0; r < maps[m].size(); ++r) {
                    if (maps[m][r] != 0U) property(node, "Region " + std::to_string(r), std::to_string(maps[m][r]) + " bytes at " + hex(at), EvidenceLevel::ExeConfirmed);
                    at += maps[m][r];
                }
                property(node, "All regions", std::to_string(at - known_fields::kFirstSoundRegion) + " bytes", EvidenceLevel::ExeConfirmed);
                root.children.push_back(std::move(node));
            }
            out.detail = "SPUMAPDT | " + std::to_string(maps.size()) + " maps";
            return out;
        }
        case Format::Ogg: {
            const auto pcm = sound::decode_ogg(data);
            if (!pcm) break;
            auto out = start(module, probe, size, "OGG - Ogg Vorbis sound");
            auto& root = out.inspection.root;
            property(root, "Sample rate", std::to_string(pcm->sample_rate) + " Hz");
            property(root, "Channels", std::to_string(pcm->channels));
            char seconds[32];
            std::snprintf(seconds, sizeof seconds, "%.2f s",
                          static_cast<double>(pcm->frames()) / static_cast<double>(pcm->sample_rate));
            property(root, "Length", std::string{seconds} + ", " + std::to_string(pcm->frames()) + " frames");
            property(root, "Source", "HD release: the game's ADX streams renamed to .ogg (0x140031D80)",
                     EvidenceLevel::ExeConfirmed);
            out.image_preview = sound::render_waveform(sound::mono(*pcm), pcm->sample_rate,
                                                       "OGG " + std::string{filename});
            out.detail = "OGG | " + std::to_string(pcm->sample_rate) + " Hz, " + std::to_string(pcm->channels) +
                         " channel(s), " + seconds;
            return out;
        }
        case Format::Wmv:
        case Format::Ipu: {
            const bool ipu = module.format == Format::Ipu;
            auto out = start(module, probe, size, ipu ? "IPU - picture stream (MPEG-2 intra frames)" : "WMV - movie (ASF)");
            auto& root = out.inspection.root;
            if (ipu) {
                property(root, "Source", "PS2 IPU stream: the animated pictures of the interface archives");
            } else {
                property(root, "Source", "HD release: the game's SFD movies, the EXE swapping the extension for .wmv",
                         EvidenceLevel::ExeConfirmed);
            }
            std::string error;
            auto movie = video::open_movie(std::make_shared<const std::vector<std::uint8_t>>(data.begin(), data.end()),
                                           &error);
            if (!movie) {
                property(root, "Decoder", error);
                out.detail = std::string{ipu ? "IPU | " : "WMV | "} + error;
                return out;
            }
            const auto& info = movie->info();
            char text[96];
            property(root, "Picture", std::to_string(info.width) + " x " + std::to_string(info.height));
            std::snprintf(text, sizeof text, "%.2f s", info.duration);
            property(root, "Length", text);
            if (info.frame_rate > 0.0) {
                std::snprintf(text, sizeof text, "%.3f", info.frame_rate);
                property(root, "Frames a second", text);
            }
            property(root, "Video", info.video_codec);
            property(root, "Sound", info.audio_codec.empty()
                                        ? std::string{"none"}
                                        : info.audio_codec + ", " + std::to_string(info.audio_rate) + " Hz, " +
                                              std::to_string(info.audio_channels) + " channel(s)");
            if (RgbaImage frame; movie->frame_at(0.0, &frame) && frame.width > 0 && frame.height > 0) {
                out.image_preview.width = static_cast<std::uint32_t>(frame.width);
                out.image_preview.height = static_cast<std::uint32_t>(frame.height);
                out.image_preview.rgba8 = std::move(frame.pixels);
            }
            out.detail = std::string{ipu ? "IPU | " : "WMV | "} + std::to_string(info.width) + "x" + std::to_string(info.height) + " " +
                         info.video_codec + ", " + text;
            return out;
        }
        case Format::Vag: {
            const auto chunks = sound::read_vag(data);
            if (chunks.empty()) break;
            auto out = start(module, probe, size, "VAG - PS-ADPCM sound");
            auto& root = out.inspection.root;
            property(root, "Sounds", std::to_string(chunks.size()), EvidenceLevel::StructuralConfirmed);
            std::vector<std::int16_t> first;
            for (std::size_t i = 0; i < chunks.size() && i < 512U; ++i) {
                const auto& c = chunks[i];
                const auto samples = sound::decode_vag(data, c);
                if (i == 0U) first = samples;
                InspectionNode node;
                node.id = "vag-" + std::to_string(i);
                node.title = "Sound " + std::to_string(i) + (c.name.empty() ? "" : " - " + c.name);
                node.kind = InspectionKind::Object;
                node.source_span = SourceSpan{c.offset, 0x30U + c.data_size};
                property(node, "At", hex(c.offset));
                property(node, "Sample rate", std::to_string(c.sample_rate) + " Hz");
                property(node, "Data", std::to_string(c.data_size) + " bytes, " + std::to_string(c.frames) + " frames");
                char seconds[32];
                std::snprintf(seconds, sizeof seconds, "%.2f s",
                              c.sample_rate == 0U ? 0.0 : static_cast<double>(samples.size()) / c.sample_rate);
                property(node, "Length", seconds);
                property(node, "Version", hex(c.version), EvidenceLevel::StructuralConfirmed);
                root.children.push_back(std::move(node));
            }
            const auto& c0 = chunks.front();
            out.image_preview = sound::render_waveform(
                first, c0.sample_rate,
                std::string{"VAG "} + (c0.name.empty() ? std::string{filename} : c0.name) +
                    (chunks.size() > 1U ? "  (FIRST OF " + std::to_string(chunks.size()) + ")" : ""));
            out.detail = "VAG | " + std::to_string(chunks.size()) + " sound(s), " + std::to_string(c0.sample_rate) + " Hz";
            return out;
        }
        default: break;
        }
        return module_support::reject(probe, module.id, std::string{"not a "} + module.family + " resource");
    } catch (...) {
        return module_support::reject(probe, module.id, "family module failed");
    }
}

[[nodiscard]] NativeModule make(const char* id, const char* family, Format format, bool image = false) noexcept {
    auto capabilities = capability(ResourceCapability::Inspection);
    if (image) capabilities = capabilities | ResourceCapability::ImagePreview;
    return {id, family, format, ModuleKind::Structural, false, run_family, capabilities};
}

}  // namespace

std::vector<NativeModule> family_modules() noexcept {
    return {
        {"formats.lig2.records", "LIG2", Format::Lig2, ModuleKind::Mesh, true, run_family,
         capability(ResourceCapability::Inspection) | ResourceCapability::Geometry},
        make("formats.dca.records", "DCA", Format::Dca),
        make("formats.stage-txt.lexer", "TXT", Format::StageText),
        make("formats.messages.table", "MSG", Format::MessageTable),
        make("formats.text.plain", "TEXT", Format::PlainText),
        make("formats.name-index", ".index", Format::NameIndex),
        make("formats.so.graph", "SO-GRAPH", Format::SoGraph),
        make("formats.sound.dbst", "dbsT", Format::SoundTable),
        make("formats.ff-table", "ff&A", Format::FloatTable),
        make("formats.hid", "HID", Format::Hid),
        make("formats.spumap", "SPUMAPDT", Format::SpuMap),
        make("formats.sound.vag", "VAG", Format::Vag, true),
        make("formats.sound.ogg", "OGG", Format::Ogg, true),
        make("formats.movie.wmv", "WMV", Format::Wmv, true),
        make("formats.movie.ipu", "IPU", Format::Ipu, true),
        make("formats.sound.header", "SNDHD", Format::SoundHeader),
        make("formats.player.coat-states", "COATST", Format::CoatStates),
        make("formats.player.tuning", "PLTUNE", Format::PlayerTuning),
    };
}

}  // namespace dmcresource
