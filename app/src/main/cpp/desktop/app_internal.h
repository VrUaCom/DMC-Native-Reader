// Small helpers of the shell's sources (app.cpp, app_view.cpp).
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#include <system_error>

#include "app.h"
#include "dmcresource/view_renderer.h"

namespace dmc_desktop {
namespace {  // each of the shell's two sources has its own copy

using dmcresource::RenderFlag;
using dmcresource::render_flag;

constexpr std::uint32_t kBack = 0x0B0B0E, kView = 0x121216, kBar = 0x101014, kButton = 0x1A1A22, kHover = 0x262634,
                        kActive = 0x2A3D66, kEdge = 0x333342, kText = 0xEBEBEE, kDim = 0x8A8A96, kAccent = 0x78AAFF,
                        kGood = 0x2ECC71, kWarn = 0xE67E22, kBad = 0xE74C3C, kOff = 0x55555F;

constexpr int kHeader = 42, kStrip = 58, kFiles = 230, kPanelWidth = 390, kRow = 22, kStatus = 22, kTools = 38;

// Session state bits the shell looks at (spider/black_widow.h).
constexpr int kBitWireframe = 1, kBitHierarchy = 3, kBitUv = 14, kBitUvMapView = 18, kBitHitboxes = 33, kBitBreakRoom = 36;

// Companion ids the core leaves to the shell (spider/companion_menu.h).
enum Companion : int {
    kOpenFile = 1, kTextureFormat = 2, kSaveFile = 3, kAddPac = 4, kBrowseAssembledPac = 5, kBrowseStagePac = 6,
    kStageEffects = 7, kAddModParts = 8, kCompositeParts = 9, kPlaceModPart = 10, kResetModPlacement = 11,
    kAttachPtx = 12, kStageMotion = 13, kStageTexture = 14, kStagePhysics = 15, kStageCloth = 16, kStageOther = 17,
    kStageConfig = 18, kStageConfigRemove = 20, kDiagnostics = 21, kPreflight = 34, kCompare = 40, kBytes = 41, kPhoneCamera = 36, kBlender = 37, kGameCamera = 33, kPhoto = 26, kVideo = 27, kCameraSettings = 28,
    kEffects = 30, kActions = 38, kRoom = 31, kSounds = 32, kSettings = 100, kGestures = 101, kRoomToggle = 102, kNextSpot = 103,
};

constexpr int kPresets = DMC_BASE_ROOMS;
constexpr std::uint32_t kBodyRoles = DMC_COLLISION_HURT | DMC_COLLISION_PUSH;

[[maybe_unused]] std::string take(char* text) {
    std::string out = text != nullptr ? text : "";
    dmc_string_free(text);
    return out;
}
[[maybe_unused]] std::string copy(const char* text) { return text != nullptr ? text : ""; }

[[maybe_unused]] std::string lower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

[[maybe_unused]] std::optional<std::vector<std::uint8_t>> read_file(const fs::path& path) {
    // A file inside an NBZ volume is brought to the cache first.
    if (char* why = dmc_volume_fetch(utf8(path).c_str())) {
        dmc_string_free(why);
        return std::nullopt;
    }
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return std::nullopt;
    const std::streamoff size = in.tellg();
    if (size < 0) return std::nullopt;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    in.seekg(0);
    if (size > 0 && !in.read(reinterpret_cast<char*>(bytes.data()), size)) return std::nullopt;
    return bytes;
}

[[maybe_unused]] std::optional<SourceFile> read_source(const fs::path& path) {
    auto bytes = read_file(path);
    if (!bytes) return std::nullopt;
    return SourceFile{utf8(path.filename()), std::move(*bytes)};
}

// The first `count` tab-separated fields; the last one takes the rest.
[[maybe_unused]] std::vector<std::string> split_tabs(const std::string& line, std::size_t count) {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (out.size() + 1U < count) {
        const std::size_t tab = line.find('\t', at);
        if (tab == std::string::npos) break;
        out.push_back(line.substr(at, tab - at));
        at = tab + 1U;
    }
    out.push_back(line.substr(at));
    return out;
}
[[maybe_unused]] std::vector<std::string> take_strings(dmc_strings* list) {
    std::vector<std::string> out;
    if (list == nullptr) return out;
    for (std::size_t i = 0; i < dmc_strings_count(list); ++i) out.push_back(copy(dmc_strings_at(list, i)));
    dmc_strings_free(list);
    return out;
}

[[maybe_unused]] std::vector<MenuRow> menu_rows(const dmc_menu* menu) {
    std::vector<MenuRow> out;
    if (menu == nullptr) return out;
    for (std::size_t i = 0; i < dmc_menu_count(menu); ++i) {
        const dmc_menu_item* item = dmc_menu_at(menu, i);
        if (item == nullptr) continue;
        out.push_back({item->id, copy(item->label), copy(item->icon), dmc_menu_ready(menu, item->id),
                       dmc_menu_warn(menu, item->id)});
    }
    return out;
}
[[maybe_unused]] std::vector<MenuRow> take_menu(dmc_menu* menu) {
    auto out = menu_rows(menu);
    if (menu != nullptr) dmc_menu_free(menu);
    return out;
}

[[maybe_unused]] std::pair<std::string, std::string> split_line(const std::string& text) {
    const auto end = text.find('\n');
    return end == std::string::npos ? std::pair{text, std::string{}} : std::pair{text.substr(0, end), text.substr(end + 1)};
}

// Folds text to `columns` characters, at spaces where it can.
[[maybe_unused]] std::vector<std::string> wrap(const std::string& text, std::size_t columns) {
    std::vector<std::string> out;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        while (true) {
            // Only a space after the first word is a place to fold: the line's
            // own indent is not, or a long word would never get shorter.
            const std::size_t word = line.find_first_not_of(' ');
            std::size_t at = 0, count = 0, space = 0;
            while (at < line.size() && count < std::max<std::size_t>(columns, 4U)) {
                if (line[at] == ' ' && at > word) space = at;
                const std::size_t from = at;
                next_char(line, &at);
                count += std::max<std::size_t>(1U, glyphs_of(std::string_view{line}.substr(from, at - from)).size());
            }
            if (at >= line.size()) break;
            const std::size_t cut = space > 0 ? space : at;
            out.push_back(line.substr(0, cut));
            line.erase(0, space > 0 ? cut + 1 : cut);
            // A continued line keeps a small indent.
            line.insert(0, "  ");
        }
        out.push_back(line);
    }
    return out;
}

[[maybe_unused]] std::string stamp() {
    const std::time_t now = std::time(nullptr);
    char text[32];
    std::strftime(text, sizeof text, "%Y%m%d-%H%M%S", std::localtime(&now));
    return text;
}

[[maybe_unused]] std::string file_safe(std::string text) {
    for (char& c : text)
        if (std::strchr("/\\:*?\"<>|\n\r\t", c) != nullptr) c = '_';
    if (text.size() > 80) {
        std::size_t end = 80;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) --end;
        text.resize(end);
    }
    return text.empty() ? "view" : text;
}

[[maybe_unused]] Row heading(std::string text) {
    Row row;
    row.kind = Row::Kind::Heading;
    row.label = std::move(text);
    return row;
}
[[maybe_unused]] Row note(std::string text, std::uint32_t colour = 0) {
    Row row;
    row.kind = Row::Kind::Note;
    row.label = std::move(text);
    row.colour = colour;
    return row;
}
[[maybe_unused]] Row action(std::string label, std::function<void()> run, std::string detail = {}, bool enabled = true) {
    Row row;
    row.label = std::move(label);
    row.detail = std::move(detail);
    row.run = std::move(run);
    row.enabled = enabled;
    return row;
}
[[maybe_unused]] Row toggle_row(std::string label, bool on, std::function<void()> run) {
    Row row = action(std::move(label), std::move(run), on ? "on" : "off");
    row.checked = on;
    return row;
}

[[maybe_unused]] std::shared_ptr<RgbaPicture> take_image(dmc_image* image) {
    if (image == nullptr) return nullptr;
    auto out = std::make_shared<RgbaPicture>();
    if (image->width > 0 && image->height > 0 && image->rgba != nullptr) {
        out->width = image->width;
        out->height = image->height;
        const auto size = static_cast<std::size_t>(image->width) * static_cast<std::size_t>(image->height) * 4U;
        out->rgba.assign(image->rgba, image->rgba + size);
    }
    dmc_image_free(image);
    return out->rgba.empty() ? nullptr : out;
}

[[maybe_unused]] Rect fit(const Rect& r, int width, int height) {
    if (width <= 0 || height <= 0) return {};
    const double scale = std::min(static_cast<double>(r.w) / width, static_cast<double>(r.h) / height);
    const int w = std::max(1, static_cast<int>(width * scale)), h = std::max(1, static_cast<int>(height * scale));
    return {r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, w, h};
}

}  // namespace
}  // namespace dmc_desktop
