#include "dmcresource/spider/session_actions.h"

#include <algorithm>
#include <cctype>
#include <memory>
#include <span>
#include <string>

#include "dmcresource/file_links.h"
#include "dmcresource/file_health.h"
#include "dmcresource/pac_assembly.h"
#include "dmcresource/ptx_rgba.h"
#include "dmcresource/slot_inflate.h"
#include "dmcresource/stage_room.h"

namespace dmcresource::spider::actions {
namespace {

// "st" + digits, then "effect" somewhere after them (any case).
[[nodiscard]] bool names_stage_effect_bank(std::string_view name) {
    std::string lower;
    lower.reserve(name.size());
    for (const char c : name) lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower.size() < 3U || lower.compare(0, 2, "st") != 0 ||
        std::isdigit(static_cast<unsigned char>(lower[2])) == 0) {
        return false;
    }
    std::size_t digits_end = 2U;
    while (digits_end < lower.size() && std::isdigit(static_cast<unsigned char>(lower[digits_end])) != 0) ++digits_end;
    return lower.find("effect", digits_end) != std::string::npos;
}

}  // namespace

namespace {
OpenedResource open_bytes(std::string_view name, const std::uint8_t* bytes, std::size_t size) noexcept {
    OpenedResource out;
    try {
        // An archive of zlib-compressed files opens as the archive they make
        // (assembled, as a stage, or as its files).
        if (bytes != nullptr) {
            if (auto inflated = slot_inflate::expand(std::span<const std::uint8_t>{bytes, size})) {
                return open_bytes(name, inflated->data(), inflated->size());
            }
        }
        out.title = std::string{name};
        auto opened = open_session(name, bytes, size);
        if (!opened) {
            out.title += "\nRejected: supported route failed structural validation or format is outside "
                         "MOD / SCM / DDS / PTX / PAC / MOT.";
            return out;
        }
        out.room_effects = names_stage_effect_bank(name);

        // A PAC holding MODs opens assembled; the raw archive stays browsable
        // from the assembled session's children.
        if (auto assembled = pac_assembly::assemble_pac(*opened, nullptr, name)) {
            out.session = std::move(assembled);
            out.as = OpenedAs::AssembledPac;
            out.title += " · assembled";
            return out;
        }

        // A stage archive opens as its assembled room, not as the file gallery.
        if (stage_room::is_stage_session(*opened) && session_child_count(opened.get()) > 0U) {
            if (auto stage = stage_room::open_stage(name, bytes, size)) {
                stage->health = file_health::check(name, std::span<const std::uint8_t>{bytes, size}, true,
                                                   stage->non_canonical_notes);
                out.session = std::move(stage);
                out.as = OpenedAs::Stage;
                out.title += " · stage";
                return out;
            }
        }

        out.session = std::move(opened);
        out.as = OpenedAs::Plain;
        return out;
    } catch (...) {
        out.session.reset();
        out.as = OpenedAs::Rejected;
        out.title = std::string{name} + "\nOpen failed in the core.";
        out.room_effects = false;
        return out;
    }
}

}  // namespace

OpenedResource open_resource(std::string_view name, const std::uint8_t* bytes, std::size_t size) noexcept {
    auto out = open_bytes(name, bytes, size);
    receive_file(out.session.get(), name, bytes, size);
    file_links::complete(out.session.get());
    return out;
}

void receive_file(Session* session, std::string_view name, const std::uint8_t* bytes, std::size_t size) noexcept {
    if (session == nullptr || bytes == nullptr) return;
    try {
        if (!session->span_source.available()) {
            // The bytes stay, for the map of them: as they were read, so an
            // archive of compressed files as the archive they make.
            const std::span<const std::uint8_t> file{bytes, size};
            auto kept = session->source_bytes;
            if (kept == nullptr || !std::ranges::equal(*kept, file)) {
                auto read = slot_inflate::expand(file);
                if (!read) read = ptx_rgba::compress(file);
                kept = std::make_shared<const std::vector<std::uint8_t>>(read ? std::move(*read) : std::vector<std::uint8_t>(bytes, bytes + size));
            }
            session->span_source = {kept, 0U, kept->size()};
        }
    } catch (...) {  // without them there is no map
    }
    // As it was stored, before anything was inflated or taken apart.
    if (auto file = preflight::placed(preflight::receive("file", name, {bytes, size}), *session)) session->receipts.assign(1U, std::move(file));
}

void receive_textures(Session* session, int part, std::string_view name, const std::uint8_t* bytes, std::size_t size) noexcept {
    if (session == nullptr || bytes == nullptr) return;
    try {
        const std::string role = part < 0 ? std::string{"textures"} : "textures of part " + std::to_string(part);
        auto file = preflight::receive(role, name, {bytes, size});
        if (file == nullptr) return;
        // The last picked ones are the ones shown.
        std::erase_if(session->receipts, [&role](const auto& had) { return had->role == role; });
        session->receipts.push_back(std::move(file));
    } catch (...) {
    }
}

OpenedResource open_resource_description(std::string_view name, const std::uint8_t* bytes,
                                         std::size_t size) noexcept {
    OpenedResource out;
    try {
        out.title = std::string{name};
        out.session = open_description_session(
            name, bytes, size,
            "Shown as a description: the viewer closed while opening this file the last time. "
            "Nothing is parsed or drawn from it until it is asked to draw again.");
        if (!out.session) {
            out.title += "\nRejected: the file is empty or could not be read.";
            return out;
        }
        out.as = OpenedAs::Plain;
        out.title += " \u00b7 description";
        return out;
    } catch (...) {
        out.session.reset();
        out.as = OpenedAs::Rejected;
        out.title = std::string{name} + "\nOpen failed in the core.";
        return out;
    }
}

}  // namespace dmcresource::spider::actions
