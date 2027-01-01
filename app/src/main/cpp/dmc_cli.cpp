// Portable CLI companion for DMC Native Reader.
// Provides inspection topics, report generation, workspace scan, PNG export, and benchmarking.
// Standard C++23, zero Windows-specific dependencies.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <map>
#include <regex>
#include <thread>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#include <io.h>
#include <sys/stat.h>
#else
#include <unistd.h>
#endif

#include "capi/include/dmc_reader.h"
#include "desktop/png_io.h"
#include "dmcresource/motion/motion_player.h"
#include "dmcresource/preflight.h"
#include "dmcresource/spider/many_files.h"
#include "dmcresource/spider/blender.h"
#include "dmcresource/spider/session_actions.h"
#include "dmcresource/dmc_resource.h"
#include "dmcresource/inspection_format.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/session_inspection.h"
#include "dmcresource/spider/black_widow.h"
#include "dmcresource/spider/game_library.h"
#include "dmcresource/spider/game_volume.h"
#include "dmcresource/spider/stage_actions.h"

#ifndef DMC_NATIVE_READER_BUILD_SHA
#define DMC_NATIVE_READER_BUILD_SHA "unknown"
#endif

namespace fs = std::filesystem;
using dmcresource::InspectionKind;
using dmcresource::InspectionNode;
using dmcresource::Session;
using dmcresource::spider::black_widow::has_state;
using dmcresource::spider::black_widow::StateFlag;

namespace {

std::vector<std::uint8_t> ReadFileBytes(const fs::path& path) {
    // A file inside an NBZ volume is brought out first.
    if (std::string why; !dmcresource::spider::volume::fetch(path.string(), &why)) std::cerr << why << "\n";
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    file.seekg(0, std::ios::end);
    const auto size = file.tellg();
    if (size <= 0) return {};
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), size);
    return bytes;
}

std::string JsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (const char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

constexpr const char* InspectionKindName(InspectionKind kind) {
    switch (kind) {
        case InspectionKind::Document: return "Document";
        case InspectionKind::Header: return "Header";
        case InspectionKind::Collection: return "Collection";
        case InspectionKind::Object: return "Object";
        case InspectionKind::Mesh: return "Mesh";
        case InspectionKind::Node: return "Node";
        case InspectionKind::Bone: return "Bone";
        case InspectionKind::Transform: return "Transform";
        case InspectionKind::Skin: return "Skin";
        case InspectionKind::Texture: return "Texture";
        case InspectionKind::MaterialState: return "MaterialState";
        case InspectionKind::Container: return "Container";
        case InspectionKind::Text: return "Text";
        case InspectionKind::Diagnostic: return "Diagnostic";
        default: return "Unknown";
    }
}

void WriteInspectionNodeJson(std::ostream& out, const InspectionNode& node) {
    out << "{\"id\":\"" << JsonEscape(node.id) << "\",\"title\":\"" << JsonEscape(node.title)
        << "\",\"kind\":\"" << InspectionKindName(node.kind) << "\"";
    if (node.source_span.has_value()) {
        out << ",\"offset\":" << node.source_span->offset << ",\"size\":" << node.source_span->size;
    }
    out << ",\"properties\":[";
    for (std::size_t i = 0; i < node.properties.size(); ++i) {
        if (i != 0) out << ",";
        const auto& p = node.properties[i];
        out << "{\"key\":\"" << JsonEscape(p.key) << "\",\"value\":\"" << JsonEscape(p.value)
            << "\"}";
    }
    out << "],\"children\":[";
    for (std::size_t i = 0; i < node.children.size(); ++i) {
        if (i != 0) out << ",";
        WriteInspectionNodeJson(out, node.children[i]);
    }
    out << "]}";
}

struct NamedFlag {
    StateFlag flag;
    const char* name;
};
constexpr NamedFlag kAllFlags[] = {
    {StateFlag::CanRender, "CanRender"},
    {StateFlag::CanWireframe, "CanWireframe"},
    {StateFlag::CanInspect, "CanInspect"},
    {StateFlag::CanShowHierarchy, "CanShowHierarchy"},
    {StateFlag::HasSkinning, "HasSkinning"},
    {StateFlag::HasSkinWeights, "HasSkinWeights"},
    {StateFlag::HasTextureBindings, "HasTextureBindings"},
    {StateFlag::CanPreviewImage, "CanPreviewImage"},
    {StateFlag::HasChildResources, "HasChildResources"},
    {StateFlag::IsText, "IsText"},
    {StateFlag::IsContainer, "IsContainer"},
    {StateFlag::HasCollision, "HasCollision"},
    {StateFlag::HasAdjacency, "HasAdjacency"},
    {StateFlag::HasTransformSelectors, "HasTransformSelectors"},
    {StateFlag::CanShowUv, "CanShowUv"},
    {StateFlag::ChildBrowserMode, "ChildBrowserMode"},
    {StateFlag::TextureCompanionAttachable, "TextureCompanionAttachable"},
    {StateFlag::TextureCompanionAttached, "TextureCompanionAttached"},
    {StateFlag::UvMapView, "UvMapView"},
    {StateFlag::CanInspectUv, "CanInspectUv"},
    {StateFlag::CanInspectMeshes, "CanInspectMeshes"},
    {StateFlag::CanInspectHierarchy, "CanInspectHierarchy"},
    {StateFlag::CanExportPng, "CanExportPng"},
    {StateFlag::CanAddModelPart, "CanAddModelPart"},
    {StateFlag::CanStageCompanion, "CanStageCompanion"},
};

std::vector<std::string> ActiveCapabilityNames(dmcresource::spider::black_widow::StateBits bits) {
    std::vector<std::string> out;
    for (const auto& f : kAllFlags) {
        if (has_state(bits, f.flag)) out.emplace_back(f.name);
    }
    return out;
}

std::unique_ptr<Session> OpenPath(const fs::path& path, std::string* error) {
    const auto bytes = ReadFileBytes(path);
    if (bytes.empty()) {
        *error = "could not read file or file is empty";
        return nullptr;
    }
    try {
        auto session = dmcresource::open_session(path.string(), bytes.data(), bytes.size());
        if (!session) *error = "open_session returned null";
        return session;
    } catch (const std::exception& e) {
        *error = e.what();
        return nullptr;
    } catch (...) {
        *error = "unknown exception opening resource";
        return nullptr;
    }
}

// ---- PNG Encoding ---------------------------------------------------------
using dmc_desktop::png::SaveRgbaToPng;
#if defined(_WIN32)
constexpr int kBinary = _O_BINARY;
#else
constexpr int kBinary = 0;
#endif

// ---- Commands -------------------------------------------------------------

int CmdInspect(const fs::path& path, std::string topic_str) {
    const auto bytes = ReadFileBytes(path);
    if (bytes.empty()) {
        std::cerr << "error: could not read file: " << path.string() << "\n";
        return 1;
    }

    auto res = dmc_open(path.string().c_str(), bytes.data(), bytes.size());
    if (res.session == nullptr) {
        std::cerr << "error: rejected: " << (res.title ? res.title : "unknown reason") << "\n";
        dmc_string_free(res.title);
        return 1;
    }
    dmc_string_free(res.title);

    int topic = 0;
    if (!topic_str.empty()) {
        std::transform(topic_str.begin(), topic_str.end(), topic_str.begin(), ::tolower);
        if (topic_str == "1" || topic_str == "uv") topic = 1;
        else if (topic_str == "2" || topic_str == "mesh" || topic_str == "meshes") topic = 2;
        else if (topic_str == "3" || topic_str == "hierarchy" || topic_str == "bones") topic = 3;
    }

    if (topic >= 1 && topic <= 3) {
        char* text = dmc_inspect(res.session, topic);
        if (text) {
            std::cout << text << "\n";
            dmc_string_free(text);
        }
        dmc_close(res.session);
        return 0;
    }

    std::string error;
    auto session = OpenPath(path, &error);
    if (!session) {
        std::cerr << "error: " << path.string() << ": " << error << "\n";
        dmc_close(res.session);
        return 1;
    }

    const auto& probe = session->probe;
    std::cout << "build_sha: " << DMC_NATIVE_READER_BUILD_SHA << "\n";
    std::cout << "path: " << path.string() << "\n";
    std::cout << "family: " << probe.family << "\n";
    std::cout << "domain: " << probe.domain << "\n";
    std::cout << "support: " << probe.support << "\n";
    std::cout << "evidence: " << probe.evidence << "\n";
    std::cout << "identity: "
              << (probe.content_confirmed ? "content-confirmed" : "extension/name-only") << "\n";
    std::cout << "renderable: " << (session->renderable ? "true" : "false") << "\n";
    std::cout << "composite_parts: " << session->composite_parts.size() << "\n";
    std::cout << "children: " << dmcresource::session_child_count(session.get()) << "\n";

    char* report = nullptr;
    const int health = dmc_file_health(res.session, path.filename().string().c_str(), &report);
    std::cout << "health: " << (health == 0 ? "clean" : (health == 1 ? "warning" : "problem")) << "\n";
    if (report && *report) {
        std::cout << "health_report: " << report << "\n";
        dmc_string_free(report);
    }

    const auto bits = dmcresource::black_widow_state(session.get());
    std::cout << "capabilities:";
    for (const auto& name : ActiveCapabilityNames(bits)) std::cout << " " << name;
    std::cout << "\n";

    if (!session->detail.empty()) std::cout << "detail: " << session->detail << "\n";
    if (!session->trace.empty()) std::cout << "trace: " << session->trace << "\n";

    if (!session->inspection.empty()) {
        std::cout << "\n--- inspection tree ---\n"
                  << dmcresource::format_inspection_tree(session->inspection);
    }

    dmc_close(res.session);
    return 0;
}

// The file check (preflight.h) of a file as a shell opens it.
// 0: the structure passes, 2: it fails, 3: unknown, 1: not read.
int CmdPreflight(const fs::path& path, bool as_json) {
    const auto bytes = ReadFileBytes(path);
    auto opened = dmcresource::spider::actions::open_resource(path.filename().string(), bytes.data(), bytes.size());
    if (!opened.session) {
        std::cerr << "error: " << opened.title << "\n";
        return 1;
    }
    const auto report = dmcresource::preflight::check(opened.session.get());
    std::cout << (as_json ? dmcresource::preflight::json(report) : dmcresource::preflight::text(report));
    using dmcresource::preflight::Status;
    return report.structure.status == Status::pass ? 0 : report.structure.status == Status::fail ? 2 : 3;
}

// A file and another copy of it. 0: the same bytes, 2: not, 1: not read.
int CmdCompare(const fs::path& first, const fs::path& second) {
    const auto a = ReadFileBytes(first), b = ReadFileBytes(second);
    if (a.empty() || b.empty()) {
        std::cerr << "error: could not read " << (a.empty() ? first : second).string() << "\n";
        return 1;
    }
    const auto one = dmcresource::preflight::receive("file", first.filename().string(), a);
    const auto two = dmcresource::preflight::receive("file", second.filename().string(), b);
    if (one == nullptr || two == nullptr) return 1;
    const auto found = dmcresource::preflight::compare(*one, *two);
    std::cout << found.text;
    return found.same_bytes ? 0 : 2;
}

// What the Blender button hands over (blender.h), into a folder; with a motion
// of the file's library, that motion. `start`: this computer's Blender is
// started on it, as the button does, and its answer awaited.
int CmdBlender(const fs::path& path, const fs::path& folder, int motion, bool start, bool window) {
    const auto bytes = ReadFileBytes(path);
    auto opened = dmcresource::spider::actions::open_resource(path.filename().string(), bytes.data(), bytes.size());
    if (!opened.session) {
        std::cerr << "error: " << opened.title << "\n";
        return 1;
    }
    if (motion >= 0) {
        const auto report = dmcresource::motion::load_library_motion(opened.session.get(), static_cast<std::size_t>(motion));
        if (!report.ok) {
            std::cerr << "error: " << report.detail << "\n";
            return 1;
        }
    }
    const auto handoff = dmcresource::spider::blender::make(opened.session.get(), path.filename().string(), 0.0F);
    std::string error;
    if (!dmcresource::spider::blender::write(handoff, folder, &error)) {
        std::cerr << "error: " << error << "\n";
        return 1;
    }
    std::cout << handoff.message << "\n";
    if (!start) return 0;
    const fs::path program = dmcresource::spider::blender::find({});
    std::cout << "Blender: " << program.string() << "\n";
    if (!dmcresource::spider::blender::open(program, folder, &error, window)) {
        std::cerr << "error: " << error << "\n";
        return 1;
    }
    for (int i = 0; i < 1800; ++i) {
        if (const std::string said = dmcresource::spider::blender::result(folder); !said.empty()) {
            std::cout << said << "\n";
            return 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
    }
    std::cerr << "error: Blender did not answer in three minutes\n";
    return 1;
}

int CmdReport(const fs::path& path, const fs::path& out_path) {
    std::string error;
    auto session = OpenPath(path, &error);
    std::ofstream out(out_path, std::ios::binary);
    if (!out) {
        std::cerr << "error: could not write " << out_path.string() << "\n";
        return 1;
    }
    if (!session) {
        out << "{\"path\":\"" << JsonEscape(path.string()) << "\",\"ok\":false,\"error\":\""
            << JsonEscape(error) << "\"}";
        std::cerr << "error: " << path.string() << ": " << error << "\n";
        return 1;
    }

    const auto& probe = session->probe;
    const auto bits = dmcresource::black_widow_state(session.get());
    out << "{";
    out << "\"build_sha\":\"" << DMC_NATIVE_READER_BUILD_SHA << "\",";
    out << "\"path\":\"" << JsonEscape(path.string()) << "\",";
    out << "\"ok\":true,";
    out << "\"family\":\"" << JsonEscape(probe.family) << "\",";
    out << "\"domain\":\"" << JsonEscape(probe.domain) << "\",";
    out << "\"support\":\"" << JsonEscape(probe.support) << "\",";
    out << "\"evidence\":\"" << JsonEscape(probe.evidence) << "\",";
    out << "\"content_confirmed\":" << (probe.content_confirmed ? "true" : "false") << ",";
    out << "\"renderable\":" << (session->renderable ? "true" : "false") << ",";
    out << "\"composite_parts\":" << session->composite_parts.size() << ",";
    out << "\"children\":" << dmcresource::session_child_count(session.get()) << ",";
    out << "\"detail\":\"" << JsonEscape(session->detail) << "\",";
    out << "\"trace\":\"" << JsonEscape(session->trace) << "\",";
    out << "\"capabilities\":[";
    const auto names = ActiveCapabilityNames(bits);
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i != 0) out << ",";
        out << "\"" << names[i] << "\"";
    }
    out << "],";
    out << "\"inspection\":";
    if (session->inspection.empty()) {
        out << "null";
    } else {
        WriteInspectionNodeJson(out, session->inspection.root);
    }
    out << "}";
    std::cout << "wrote " << out_path.string() << "\n";
    return 0;
}

int CmdWorkspaceScan(const fs::path& folder, const fs::path& out_path) {
    if (!fs::exists(folder) || !fs::is_directory(folder)) {
        std::cerr << "error: not a directory: " << folder.string() << "\n";
        return 1;
    }
    constexpr std::uintmax_t kMaxScanBytes = 256ULL * 1024 * 1024;

    std::ofstream out(out_path, std::ios::binary);
    if (!out) {
        std::cerr << "error: could not write " << out_path.string() << "\n";
        return 1;
    }

    out << "[";
    bool first = true;
    std::size_t scanned = 0, recognized = 0, content_confirmed = 0, skipped_large = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(
             folder, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) break;
        if (!it->is_regular_file(ec)) continue;
        const auto& entry_path = it->path();
        const auto file_size = it->file_size(ec);
        if (ec) continue;
        ++scanned;
        if (!first) out << ",";
        first = false;

        if (file_size > kMaxScanBytes) {
            ++skipped_large;
            out << "{\"path\":\"" << JsonEscape(entry_path.string()) << "\",\"size\":" << file_size
                << ",\"skipped\":\"too_large\"}";
            continue;
        }

        const auto bytes = ReadFileBytes(entry_path);
        const auto probe_result =
            dmcresource::probe(entry_path.string(), bytes.data(), bytes.size());
        if (probe_result.recognized) ++recognized;
        if (probe_result.content_confirmed) ++content_confirmed;

        out << "{\"path\":\"" << JsonEscape(entry_path.string()) << "\",\"size\":" << file_size
            << ",\"family\":\"" << JsonEscape(probe_result.family) << "\",\"recognized\":"
            << (probe_result.recognized ? "true" : "false")
            << ",\"content_confirmed\":" << (probe_result.content_confirmed ? "true" : "false")
            << "}";
    }
    out << "]";
    std::cout << "scanned=" << scanned << " recognized=" << recognized
              << " content_confirmed=" << content_confirmed << " skipped_large=" << skipped_large
              << "\nwrote " << out_path.string() << "\n";
    return 0;
}

int CmdExport(const fs::path& input_path, const fs::path& out_path) {
    const auto bytes = ReadFileBytes(input_path);
    if (bytes.empty()) {
        std::cerr << "error: could not read " << input_path.string() << "\n";
        return 1;
    }

    auto res = dmc_open(input_path.string().c_str(), bytes.data(), bytes.size());
    if (res.session == nullptr) {
        std::cerr << "error: open rejected: " << (res.title ? res.title : "unknown reason") << "\n";
        dmc_string_free(res.title);
        return 1;
    }
    dmc_string_free(res.title);

    int img_w = 0, img_h = 0;
    std::vector<uint8_t> pixels;

    dmc_image* export_img = dmc_render_export(res.session);
    if (export_img != nullptr && export_img->rgba != nullptr) {
        img_w = export_img->width;
        img_h = export_img->height;
        pixels.assign(export_img->rgba, export_img->rgba + static_cast<std::size_t>(img_w * img_h * 4));
        dmc_image_free(export_img);
    } else if (dmc_image_preview_size(res.session, &img_w, &img_h) && img_w > 0 && img_h > 0) {
        pixels.resize(static_cast<std::size_t>(img_w * img_h * 4));
        if (!dmc_image_preview(res.session, pixels.data(), pixels.size())) {
            std::cerr << "error: failed to read image preview\n";
            dmc_close(res.session);
            return 1;
        }
    } else {
        img_w = 1024;
        img_h = 1024;
        dmc_view view{};
        dmc_view_reset(&view);
        pixels.resize(static_cast<std::size_t>(img_w * img_h * 4));
        const int rc = dmc_render(res.session, img_w, img_h, &view, pixels.data(), pixels.size());
        if (rc == 0) {
            std::cerr << "error: render failed for " << input_path.string() << "\n";
            dmc_close(res.session);
            return 1;
        }
    }

    if (!SaveRgbaToPng(out_path, img_w, img_h, pixels.data())) {
        std::cerr << "error: failed to write PNG to " << out_path.string() << "\n";
        dmc_close(res.session);
        return 1;
    }

    std::cout << "exported " << img_w << "x" << img_h << " PNG to " << out_path.string() << "\n";
    dmc_close(res.session);
    return 0;
}

int CmdBenchmark(const fs::path& input_path, float seconds) {
    const auto bytes = ReadFileBytes(input_path);
    if (bytes.empty()) {
        std::cerr << "error: could not read " << input_path.string() << "\n";
        return 1;
    }

    auto res = dmc_open(input_path.string().c_str(), bytes.data(), bytes.size());
    if (res.session == nullptr) {
        std::cerr << "error: open rejected: " << (res.title ? res.title : "unknown reason") << "\n";
        dmc_string_free(res.title);
        return 1;
    }
    dmc_string_free(res.title);

    dmc_view view{};
    dmc_view_reset(&view);

    std::cout << "running benchmark for " << seconds << " seconds on " << input_path.string() << "...\n";
    char* report = dmc_benchmark(res.session, 1024, 768, &view, 0.0f, seconds, "Default Settings");
    if (report) {
        std::cout << report << "\n";
        dmc_string_free(report);
    } else {
        std::cout << "benchmark returned no report\n";
    }

    dmc_close(res.session);
    return 0;
}

int CmdTexFormats() {
    dmc_strings* names = dmc_texture_format_names();
    dmc_strings* labels = dmc_texture_format_labels();
    if (!names || !labels) {
        std::cerr << "error: failed to query texture formats\n";
        return 1;
    }
    const size_t cnt = dmc_strings_count(names);
    std::cout << "Available Texture Compression Formats (" << cnt << "):\n";
    for (size_t i = 0; i < cnt; ++i) {
        std::cout << "  " << dmc_strings_at(names, i) << " - " << dmc_strings_at(labels, i) << "\n";
    }
    dmc_strings_free(names);
    dmc_strings_free(labels);
    return 0;
}

int CmdReencode(const fs::path& input_path, const std::string& format, const fs::path& out_path) {
    const auto bytes = ReadFileBytes(input_path);
    if (bytes.empty()) {
        std::cerr << "error: could not read " << input_path.string() << "\n";
        return 1;
    }
    auto res = dmc_open(input_path.string().c_str(), bytes.data(), bytes.size());
    if (res.session == nullptr) {
        std::cerr << "error: open rejected: " << (res.title ? res.title : "unknown reason") << "\n";
        dmc_string_free(res.title);
        return 1;
    }
    dmc_string_free(res.title);

    char* detail = nullptr;
    dmc_session* reencoded = dmc_reencode_textures(res.session, format.c_str(), false, &detail);
    std::cout << "Re-encode report: " << (detail ? detail : "OK") << "\n";
    if (detail) dmc_string_free(detail);

    if (reencoded == nullptr) {
        std::cerr << "error: re-encoding to format " << format << " produced no session\n";
        dmc_close(res.session);
        return 1;
    }

    if (!out_path.empty()) {
        const char* src_name = nullptr;
        const uint8_t* src_bytes = nullptr;
        size_t src_size = 0;
        if (dmc_source(reencoded, &src_name, &src_bytes, &src_size) && src_bytes && src_size > 0) {
            std::ofstream out(out_path, std::ios::binary);
            if (out) {
                out.write(reinterpret_cast<const char*>(src_bytes), src_size);
                std::cout << "saved re-encoded asset (" << src_size << " bytes) to " << out_path.string() << "\n";
            } else {
                std::cerr << "error: failed to write output to " << out_path.string() << "\n";
            }
        } else {
            std::cerr << "warning: re-encoded session does not provide raw serializable source bytes\n";
        }
    }

    dmc_close(reencoded);
    dmc_close(res.session);
    return 0;
}

int CmdExportDng(const fs::path& input_path, const fs::path& out_path) {
    const auto bytes = ReadFileBytes(input_path);
    if (bytes.empty()) {
        std::cerr << "error: could not read " << input_path.string() << "\n";
        return 1;
    }
    auto res = dmc_open(input_path.string().c_str(), bytes.data(), bytes.size());
    if (res.session == nullptr) {
        std::cerr << "error: open rejected: " << (res.title ? res.title : "unknown reason") << "\n";
        dmc_string_free(res.title);
        return 1;
    }
    dmc_string_free(res.title);

    int fd = open(out_path.string().c_str(), O_WRONLY | O_CREAT | O_TRUNC | kBinary, 0644);
    if (fd < 0) {
        std::cerr << "error: could not open " << out_path.string() << " for writing\n";
        dmc_close(res.session);
        return 1;
    }

    dmc_view view{};
    dmc_view_reset(&view);
    dmc_image* developed = nullptr;
    const bool ok = dmc_capture_dng(res.session, 1920, 1080, &view, 60.0f, fd, &developed);
    close(fd);

    if (ok) {
        std::cout << "exported 16-bit linear RAW DNG to " << out_path.string() << "\n";
        if (developed) {
            fs::path preview_path = out_path;
            preview_path.replace_extension(".preview.png");
            SaveRgbaToPng(preview_path, developed->width, developed->height, developed->rgba);
            std::cout << "saved developed preview (" << developed->width << "x" << developed->height << ") to " << preview_path.string() << "\n";
            dmc_image_free(developed);
        }
    } else {
        std::cerr << "error: dmc_capture_dng failed or unsupported for " << input_path.string() << "\n";
        if (developed) dmc_image_free(developed);
        dmc_close(res.session);
        return 1;
    }

    dmc_close(res.session);
    return 0;
}

int CmdCollision(const fs::path& input_path, bool attack) {
    const auto bytes = ReadFileBytes(input_path);
    if (bytes.empty()) {
        std::cerr << "error: could not read " << input_path.string() << "\n";
        return 1;
    }
    auto res = dmc_open(input_path.string().c_str(), bytes.data(), bytes.size());
    if (res.session == nullptr) {
        std::cerr << "error: open rejected: " << (res.title ? res.title : "unknown reason") << "\n";
        dmc_string_free(res.title);
        return 1;
    }
    dmc_string_free(res.title);

    dmc_report* rep = dmc_collision_report(res.session, attack);
    if (!rep) {
        std::cout << "No collision or hitbox report available for " << input_path.filename().string() << "\n";
        dmc_close(res.session);
        return 0;
    }

    const char* title = dmc_report_title(rep);
    const char* summary = dmc_report_summary(rep);
    std::cout << "=== " << (title ? title : "Collision Report") << " ===\n";
    if (summary) std::cout << summary << "\n\n";

    const size_t group_count = dmc_report_group_count(rep);
    for (size_t i = 0; i < group_count; ++i) {
        const dmc_report_group* g = dmc_report_group_at(rep, i);
        if (!g) continue;
        std::cout << "[" << i << "] " << (g->heading ? g->heading : "Group");
        if (g->rgb >= 0) {
            std::cout << " (RGB: #" << std::hex << g->rgb << std::dec << ")";
        }
        std::cout << "\n";
        if (g->lines && g->lines[0] != '\0') {
            std::cout << g->lines << "\n";
        }
        std::cout << "\n";
    }

    dmc_report_free(rep);
    dmc_close(res.session);
    return 0;
}

// One line of the survey: what the core makes of an archive with what comes with it.
struct Survey final {
    std::string opened{"rejected"};
    std::string with, missing;
    bool drawn{};
    std::size_t files{}, textures{}, looks{}, motions{}, posed{}, attacks{}, effects{}, events{}, sounds{};
};

std::size_t CountMenu(dmc_menu* menu) {
    const std::size_t count = menu != nullptr ? dmc_menu_count(menu) : 0U;
    dmc_menu_free(menu);
    return count;
}

std::size_t CountStrings(dmc_strings* list) {
    const std::size_t count = list != nullptr ? dmc_strings_count(list) : 0U;
    dmc_strings_free(list);
    return count;
}

Survey SurveyFile(const dmcresource::spider::GameLibrary& library, const dmcresource::spider::LibraryFile& file) {
    constexpr int side = 128;
    Survey out;
    const auto bytes = ReadFileBytes(fs::path(file.handle));
    dmc_open_result opened = dmc_open(file.name.c_str(), bytes.data(), bytes.size());
    dmc_string_free(opened.title);
    if (opened.session == nullptr) return out;
    dmc_session* session = opened.session;
    out.opened = opened.opened_as == DMC_OPENED_STAGE ? "stage" : opened.opened_as == DMC_OPENED_ASSEMBLED_PAC ? "assembled" : "archive";
    out.files = dmc_child_count(session);
    const auto add = [](std::string& list, const std::string& name) { list += (list.empty() ? "" : ",") + name; };

    // The kit it starts with, as the shells add it.
    std::vector<dmc_session*> sources;
    std::vector<const char*> names;
    std::vector<std::vector<std::uint8_t>> kept;
    std::vector<std::string> kept_names;
    const auto companions = library.companions(file.name, file.folder);
    if (opened.opened_as == DMC_OPENED_ASSEMBLED_PAC) {
        kept_names.push_back(file.name);
        kept.push_back(bytes);
    }
    for (const auto& item : companions) {
        const bool kit = item.role == "weapon" || item.role == "motions";
        if (!item.start || item.role == "common") continue;
        if (item.handle.empty()) add(out.missing, item.file);
        else if (kit && !kept.empty()) {
            kept_names.push_back(item.file);
            kept.push_back(ReadFileBytes(fs::path(item.handle)));
            add(out.with, item.file);
        }
    }
    if (kept.size() > 1U) {
        for (std::size_t i = 0; i < kept.size(); ++i)
            if (dmc_session* source = dmc_open_source(kept_names[i].c_str(), kept[i].data(), kept[i].size())) {
                sources.push_back(source);
                names.push_back(kept_names[i].c_str());
            }
        if (dmc_session* whole = dmc_assemble(sources.data(), names.data(), sources.size(), 0U)) {
            dmc_close(session);
            session = whole;
        }
        for (dmc_session* source : sources) dmc_close(source);
    }

    dmc_view view{};
    dmc_view_reset(&view);
    view.motion_frame = std::numeric_limits<float>::quiet_NaN();
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(side) * side * 4U);
    const auto drawn = [&] {
        for (std::size_t i = 4; i < pixels.size(); i += 4)
            if (!std::equal(pixels.begin() + static_cast<std::ptrdiff_t>(i), pixels.begin() + static_cast<std::ptrdiff_t>(i + 3U), pixels.begin())) return true;
        return false;
    };
    out.drawn = dmc_render(session, side, side, &view, pixels.data(), pixels.size()) != 0 && drawn();
    out.textures = dmc_texture_count(session);
    out.looks = CountStrings(dmc_variant_names(file.name.c_str()));
    out.attacks = dmc_collision_attack_ids(session, nullptr, 0U);
    out.effects = CountMenu(dmc_effect_menu(session));
    out.events = CountStrings(dmc_class_events(session));
    out.sounds = CountMenu(dmc_sound_menu(session));
    if (dmc_motion_strip* strip = dmc_motion_strip_build(session, true, nullptr, 0U)) {
        for (std::size_t i = 0; i < dmc_motion_strip_count(strip); ++i) {
            const int index = dmc_motion_strip_card(strip, i)->library_index;
            if (index < 0) continue;
            ++out.motions;
            dmc_string_free(dmc_load_library_motion(session, static_cast<std::size_t>(index)));
            view.motion_frame = 1.0F;
            if (dmc_render(session, side, side, &view, pixels.data(), pixels.size()) == 1) ++out.posed;
        }
        dmc_motion_strip_free(strip);
    }
    dmc_close(session);
    return out;
}

// What a session shows by itself: "picture" (a texture, or the plate the core
// draws of a file's data), "view" (a model or a scene), else "text" (its
// description only).
std::string_view Shows(dmc_session* session) {
    constexpr int side = 96;
    if (int width = 0, height = 0; dmc_image_preview_size(session, &width, &height) && width > 0 && height > 0) {
        std::vector<std::uint8_t> picture(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U);
        if (dmc_image_preview(session, picture.data(), picture.size())) return "picture";
    }
    dmc_view view{};
    dmc_view_reset(&view);
    view.motion_frame = std::numeric_limits<float>::quiet_NaN();
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(side) * side * 4U);
    if (dmc_render(session, side, side, &view, pixels.data(), pixels.size()) != 0)
        for (std::size_t i = 4; i < pixels.size(); i += 4)
            if (!std::equal(pixels.begin() + static_cast<std::ptrdiff_t>(i), pixels.begin() + static_cast<std::ptrdiff_t>(i + 4U), pixels.begin())) return "view";
    return "text";
}

// Every look of an archive (dmc_variant_names) by itself: built, drawn, moved.
void SurveyLooks(const dmcresource::spider::LibraryFile& file, std::ostream& out, std::size_t& total, std::size_t& good) {
    dmc_strings* looks = dmc_variant_names(file.name.c_str());
    const std::size_t count = looks != nullptr ? dmc_strings_count(looks) : 0U;
    const auto bytes = count != 0U ? ReadFileBytes(fs::path(file.handle)) : std::vector<std::uint8_t>{};
    dmc_session* source = count != 0U ? dmc_open_source(file.name.c_str(), bytes.data(), bytes.size()) : nullptr;
    const char* name = file.name.c_str();
    for (std::size_t i = 0; i < count; ++i) {
        const dmc_session* sources[] = {source};
        dmc_session* scene = source != nullptr ? dmc_assemble(sources, &name, 1U, i) : nullptr;
        const bool drawn = scene != nullptr && Shows(scene) == "view";
        std::size_t motions = 0;
        if (dmc_motion_strip* strip = scene != nullptr ? dmc_motion_strip_build(scene, true, nullptr, 0U) : nullptr) {
            for (std::size_t card = 0; card < dmc_motion_strip_count(strip); ++card)
                motions += dmc_motion_strip_card(strip, card)->library_index >= 0 ? 1U : 0U;
            dmc_motion_strip_free(strip);
        }
        out << file.name << '\t' << dmc_strings_at(looks, i) << '\t' << (scene != nullptr ? "yes" : "no") << '\t' << (drawn ? "yes" : "no")
            << '\t' << motions << std::endl;
        ++total;
        good += drawn ? 1U : 0U;
        dmc_close(scene);
    }
    dmc_close(source);
    dmc_strings_free(looks);
}

// How the files of one kind are shown, however deep in archives they lie.
struct KindShown final {
    std::size_t view{}, picture{}, text{}, closed{};
    std::string text_example;
};
using KindTable = std::map<std::string, KindShown>;

void SurveyInside(const dmc_session* parent, const std::string& where, int depth, KindTable& kinds) {
    for (std::size_t i = 0; i < dmc_child_count(parent); ++i) {
        dmc_slot_meta meta{};
        std::string family = dmc_child_meta(parent, i, &meta) && meta.family != nullptr ? meta.family : "";
        dmc_string_free(meta.family);
        if (meta.status == DMC_SLOT_EMPTY) continue;
        if (family.empty()) {  // a bank lists its effects by letter and number ("G 13", "#2 \xC2\xB7 V 463")
            static const std::regex record{"(#[0-9]+ \xC2\xB7 )?[A-Z] [0-9]+ .*"};
            char* title = dmc_child_title(parent, i);
            if (title != nullptr && std::regex_match(title, record)) family = "effect record";
            dmc_string_free(title);
        }
        KindShown& kind = kinds[family.empty() ? "(unknown)" : family];
        const std::string here = where + "#" + std::to_string(i);
        dmc_session* child = dmc_open_child(parent, i);
        const std::string_view shows = child != nullptr ? Shows(child) : "";
        const bool archive = child != nullptr && dmc_child_count(child) != 0U;
        if (child == nullptr) ++kind.closed;
        else if (shows == "picture") ++kind.picture;
        else if (shows == "view" || archive) ++kind.view;  // an archive shows its files
        else ++kind.text;
        if ((child == nullptr || shows == "text") && !archive && kind.text_example.empty()) kind.text_example = here;
        if (archive && depth < 6) SurveyInside(child, here, depth + 1, kinds);
        dmc_close(child);
    }
}

// Every archive of a game folder: opened, drawn and each of its motions posed;
// beside the table, <out>.looks.tsv (each look of an archive) and
// <out>.kinds.tsv (each kind of file inside: in 3D, as a picture or only described). The table holds names and counts only,
// nothing of the files, so tables of different platforms can be compared.
int CmdSurvey(const fs::path& folder, const fs::path& out_path) {
    using namespace dmcresource::spider;
    GameLibrary library;
    std::error_code error;
    for (fs::recursive_directory_iterator at{folder, fs::directory_options::skip_permission_denied, error}, end; !error && at != end; at.increment(error)) {
        std::error_code ignored;
        if (at.depth() >= static_cast<int>(GameLibrary::max_depth)) at.disable_recursion_pending();
        if (at->is_regular_file(ignored) &&
            !library.add(at->path().filename().string(), at->path().parent_path().string(), at->path().string())) break;
    }
    std::ofstream out(out_path, std::ios::binary);
    if (library.size() == 0U || !out) {
        std::cerr << "error: " << (out ? "no files in " + folder.string() : "could not write " + out_path.string()) << "\n";
        return 1;
    }
    fs::path looks_path = out_path, kinds_path = out_path;
    looks_path.replace_extension(".looks.tsv");
    kinds_path.replace_extension(".kinds.tsv");
    std::ofstream looks_out(looks_path, std::ios::binary), kinds_out(kinds_path, std::ios::binary);
    looks_out << "file\tlook\tbuilt\tdrawn\tmotions\n";
    KindTable kinds;
    std::size_t looks = 0, looks_drawn = 0;
    out << "group\tfile\topened\tdrawn\tfiles\ttextures\tlooks\tmotions\tposed\thitboxes\teffects\tevents\tsounds\twith\tmissing\n";
    for (int index = 0; index < static_cast<int>(LibraryGroup::count); ++index) {
        const auto group = static_cast<LibraryGroup>(index);
        std::size_t total = 0, opened = 0, drawn = 0, motions = 0, posed = 0;
        for (const LibraryFile* file : library.group(group)) {
            std::cerr << file->name << "\n";  // the last one named is the one a crash is in
            const Survey line = SurveyFile(library, *file);
            out << library_group_title(group) << '\t' << file->name << '\t' << line.opened << '\t' << (line.drawn ? "yes" : "no") << '\t'
                << line.files << '\t' << line.textures << '\t' << line.looks << '\t' << line.motions << '\t' << line.posed << '\t'
                << line.attacks << '\t' << line.effects << '\t' << line.events << '\t' << line.sounds << '\t' << line.with << '\t'
                << line.missing << std::endl;
            SurveyLooks(*file, looks_out, looks, looks_drawn);
            const auto bytes = ReadFileBytes(fs::path(file->handle));
            if (dmc_session* source = dmc_open_source(file->name.c_str(), bytes.data(), bytes.size())) {
                SurveyInside(source, file->name, 0, kinds);
                dmc_close(source);
            }
            ++total;
            opened += line.opened != "rejected" ? 1U : 0U;
            drawn += line.drawn ? 1U : 0U;
            motions += line.motions;
            posed += line.posed;
        }
        std::cout << library_group_title(group) << ": " << total << " files, " << opened << " opened, " << drawn << " drawn, "
                  << posed << " of " << motions << " motions posed\n";
    }
    std::cout << "Looks: " << looks << ", " << looks_drawn << " drawn\n";
    kinds_out << "kind\tview\tpicture\ttext only\tnot opened\tan example shown as text\n";
    for (const auto& [name, kind] : kinds) {
        kinds_out << name << '\t' << kind.view << '\t' << kind.picture << '\t' << kind.text << '\t' << kind.closed << '\t' << kind.text_example << '\n';
        std::cout << "  " << name << ": " << kind.view << " in 3D or as an archive, " << kind.picture << " as a picture, " << kind.text << " as text, " << kind.closed << " not opened\n";
    }
    return 0;
}

// Every game file of a folder or volume, or two such sets against each other
// (spider/many_files.h). 0: nothing broken (or all the same), 2: something is, 1: not done.
dmcresource::spider::tarantula::Control SayProgress() {
    return {[](const dmcresource::spider::tarantula::Progress& at) {
        if (at.done == at.total || at.done % 25U == 0U) std::cerr << "\r" << at.done << " of " << at.total << (at.done == at.total ? "\n" : "") << std::flush;
        return true;
    }};
}

int CmdCheckAll(const std::string& path, const fs::path& json_path) {
    namespace many = dmcresource::spider::many_files;
    const auto set = many::gather(path);
    const auto checked = many::check(set, SayProgress());
    if (!json_path.empty()) {
        std::ofstream out(json_path, std::ios::binary);
        out << many::json(set, checked);
        if (!out.flush()) {
            std::cerr << "error: could not write " << json_path.string() << "\n";
            return 1;
        }
    }
    std::cout << many::text(set, checked);
    return !set.error.empty() ? 1 : checked.broken > 0U ? 2 : 0;
}

int CmdCompareAll(const std::string& first, const std::string& second) {
    namespace many = dmcresource::spider::many_files;
    const auto a = many::gather(first), b = many::gather(second);
    const auto found = many::compare(a, b, SayProgress());
    std::cout << found.text;
    if (!a.error.empty() || !b.error.empty() || found.unread > 0U) return 1;
    return found.changed + found.only_first + found.only_second > 0U ? 2 : 0;
}

// The files of an NBZ volume; with "--check" each is read and its checksum compared.
int CmdVolume(const fs::path& path, const std::string& words, bool check) {
    using namespace dmcresource::spider;
    GameLibrary library;
    (void)library.add(path.filename().string(), path.parent_path().string(), path.string());
    for (const auto& line : library.volume_lines()) std::cout << line.title << ": " << line.detail << "\n";
    if (library.volumes().empty() || !library.volumes()[0].error.empty()) return 1;
    std::size_t total = 0, bad = 0;
    for (const auto& line : library.search(words, GameLibrary::max_files, &total)) {
        if (line.handle == path.string()) continue;
        std::string why;
        if (check && !volume::verify(line.handle, &why)) {
            ++bad;
            std::cout << line.title << ": " << why << "\n";
        } else if (!check) {
            std::cout << line.title << "\t" << line.detail << "\n";
        }
    }
    if (check) std::cout << (bad == 0U ? "every file is whole" : std::to_string(bad) + " damaged") << "\n";
    return bad == 0U ? 0 : 1;
}

void PrintUsage() {
    std::cerr << "dmc_native_reader_cli <command> [args]\n"
              << "  inspect <file> [topic: uv | mesh | hierarchy | all]\n"
              << "  preflight <file> [--json]\n"
              << "  compare <file> <other copy>\n"
              << "  check-all <folder | volume.nbz> [--json <out.json>]\n"
              << "  compare-all <folder | volume.nbz> <another>\n"
              << "  blender <file> <folder> [motion number, -1: none] [--open | --open-hidden]\n"
              << "  collision <file> [--attack]\n"
              << "  report <file> --json <out.json>\n"
              << "  workspace-scan <folder> --json <out.json>\n"
              << "  volume <DMC3-0.nbz> [words | --check]\n"
              << "  survey <game folder> <out.tsv>\n"
              << "  export <file> <out.png>\n"
              << "  export-dng <file> <out.dng>\n"
              << "  benchmark <file> [seconds]\n"
              << "  tex-formats\n"
              << "  reencode <file> <format> [out_file]\n";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        PrintUsage();
        return 2;
    }
    const std::string_view command = argv[1];
    std::error_code no_temp;
    dmcresource::spider::volume::set_cache((fs::temp_directory_path(no_temp) / "dmc-native-reader-cli").string());
    if (command == "tex-formats") {
        return CmdTexFormats();
    }
    if (command == "reencode" && argc >= 4) {
        const fs::path out_file = (argc >= 5) ? fs::path(argv[4]) : fs::path();
        return CmdReencode(fs::path(argv[2]), argv[3], out_file);
    }
    if (command == "export-dng" && argc >= 4) {
        return CmdExportDng(fs::path(argv[2]), fs::path(argv[3]));
    }
    if (command == "collision" && argc >= 3) {
        const bool attack = (argc >= 4 && std::string_view(argv[3]) == "--attack");
        return CmdCollision(fs::path(argv[2]), attack);
    }
    if (command == "inspect" && argc >= 3) {
        const std::string topic = (argc >= 4) ? argv[3] : "";
        return CmdInspect(fs::path(argv[2]), topic);
    }
    if (command == "check-all" && argc >= 3) return CmdCheckAll(argv[2], argc >= 5 && std::string{argv[3]} == "--json" ? fs::path(argv[4]) : fs::path{});
    if (command == "compare-all" && argc >= 4) return CmdCompareAll(argv[2], argv[3]);
    if (command == "compare" && argc >= 4) return CmdCompare(fs::path(argv[2]), fs::path(argv[3]));
    if (command == "preflight" && argc >= 3) return CmdPreflight(fs::path(argv[2]), argc >= 4 && std::string_view(argv[3]) == "--json");
    if (command == "blender" && argc >= 4) return CmdBlender(fs::path(argv[2]), fs::path(argv[3]), argc >= 5 ? std::atoi(argv[4]) : -1, std::string_view(argv[argc - 1]).starts_with("--open"), std::string_view(argv[argc - 1]) != "--open-hidden");
    if (command == "report" && argc >= 5 && std::string_view(argv[3]) == "--json") {
        return CmdReport(fs::path(argv[2]), fs::path(argv[4]));
    }
    if (command == "workspace-scan" && argc >= 5 && std::string_view(argv[3]) == "--json") {
        return CmdWorkspaceScan(fs::path(argv[2]), fs::path(argv[4]));
    }
    if (command == "volume" && argc >= 3) {
        const std::string words = argc >= 4 ? argv[3] : "";
        return CmdVolume(fs::path(argv[2]), words == "--check" ? "" : words, words == "--check");
    }
    if (command == "survey" && argc >= 4) {
        return CmdSurvey(fs::path(argv[2]), fs::path(argv[3]));
    }
    if (command == "export" && argc >= 4) {
        return CmdExport(fs::path(argv[2]), fs::path(argv[3]));
    }
    if (command == "benchmark" && argc >= 3) {
        float secs = 5.0f;
        if (argc >= 4) {
            try { secs = std::stof(argv[3]); } catch (...) {}
        }
        return CmdBenchmark(fs::path(argv[2]), secs);
    }
    PrintUsage();
    return 2;
}
