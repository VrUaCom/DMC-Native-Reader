#include "dmcresource/spider/collision_report.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <limits>
#include <map>

#include "dmcresource/collision_debug.h"
#include "dmcresource/stage_room.h"
#include "dmcresource/view_renderer.h"

namespace dmcresource::spider::actions {
namespace {

[[nodiscard]] std::string format(const char* pattern, auto... values) {
    char text[256];
    std::snprintf(text, sizeof text, pattern, values...);
    return text;
}

[[nodiscard]] std::string plural(std::size_t count, const char* one, const char* many) {
    return std::to_string(count) + " " + (count == 1U ? one : many);
}

// The stage or room whose HITS the session shows, and what it is called.
struct Shown final {
    std::shared_ptr<const stage_room::Room> room;  // keeps a room's sources alive
    std::vector<const environment_collision::Source*> sources;  // the first is drawn
    std::string where;
};

[[nodiscard]] Shown shown(const Session* session) {
    Shown out;
    if (session == nullptr) return out;
    if (session->hits != nullptr) {
        out.sources.push_back(session->hits.get());
        out.where = "this .hits file";
        return out;
    }
    out.room = session->stage != nullptr ? session->stage : stage_room::current();
    if (out.room == nullptr) return out;
    out.where = session->stage != nullptr ? (out.room->name.empty() ? std::string{"this stage"} : out.room->name)
                                          : "the room " + out.room->name;
    for (const auto& source : out.room->collision_sources) out.sources.push_back(&source);
    return out;
}

}  // namespace

std::vector<environment_collision::Kind> shown_hits_kinds(const Session* session) {
    const auto s = shown(session);
    return s.sources.empty() ? std::vector<environment_collision::Kind>{} : environment_collision::kinds(*s.sources.front());
}

CollisionReport stage_collision_report(const Session* session) {
    CollisionReport report;
    report.title = "Stage collision (HITS)";
    const auto s = shown(session);
    if (s.sources.empty()) {
        report.summary = "No stage collision here: open a stage, a .hits file, or show a room around the model.";
        return report;
    }
    const auto& drawn = *s.sources.front();
    const auto kinds = environment_collision::kinds(drawn);
    std::size_t floors = 0U, walls = 0U, ceilings = 0U;
    for (const auto& k : kinds) {
        floors += k.floors;
        walls += k.walls;
        ceilings += k.ceilings;
    }
    report.summary = "In " + s.where + ": " + plural(s.sources.size(), "HITS source", "HITS sources") + "; the first is drawn, " +
                     plural(drawn.triangles.size(), "record", "records") + " (" + plural(floors, "floor", "floors") +
                     ", " + plural(walls, "wall", "walls") + ", " + plural(ceilings, "ceiling", "ceilings") + ") in " +
                     plural(kinds.size(), "kind", "kinds") +
                     ". Colours follow the flags, the same in every file: a category (invisible walls and the "
                     "like, flags >> 16) has its own, the other records the colour of their type byte. Characters "
                     "stand on floors (normal pointing up, y >= 0.7), stop at walls, and shots hit both.";

    // The sources.
    ReportGroup sources;
    sources.heading = "Sources";
    for (std::size_t i = 0; i < s.sources.size(); ++i) {
        const auto& src = *s.sources[i];
        std::string line = format("%zu. %s", i + 1U, src.resource_name.c_str());
        if (src.resource_slot != std::numeric_limits<std::uint32_t>::max()) line += format(" (slot %u)", src.resource_slot);
        line += ": " + plural(src.triangles.size(), "record", "records") +
                format(", grid %u x %u x %u, from %.0f %.0f %.0f to %.0f %.0f %.0f", src.grid_count_x, src.grid_count_y,
                       src.grid_count_z, src.bounds_min.x, src.bounds_min.y, src.bounds_min.z, src.bounds_max.x,
                       src.bounds_max.y, src.bounds_max.z);
        line += i == 0U ? " \xE2\x80\x94 drawn" : " \xE2\x80\x94 not drawn (the view shows the first)";
        sources.lines.push_back(std::move(line));
    }
    report.groups.push_back(std::move(sources));

    // One group per colour class (collision_color_class: a category, else a
    // type byte), the same colour in every file; its kinds under it.
    std::map<std::uint8_t, std::vector<const environment_collision::Kind*>> classes;
    for (const auto& k : kinds) classes[collision_color_class(k.flags)].push_back(&k);
    for (const auto& [color_class, members] : classes) {
        ReportGroup group;
        group.coloured = true;
        group.colour = collision_class_color(color_class);
        std::size_t records = 0U, f = 0U, w = 0U, c = 0U;
        for (const auto* k : members) {
            records += k->count;
            f += k->floors;
            w += k->walls;
            c += k->ceilings;
        }
        std::string name = collision_class_name(color_class);
        name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
        group.heading = name + " \xC2\xB7 " + plural(records, "record", "records");
        group.lines.push_back(plural(f, "floor", "floors") + ", " + plural(w, "wall", "walls") + ", " +
                              plural(c, "ceiling", "ceilings"));
        for (const auto* k : members) {
            group.lines.push_back(format("flags 0x%08X: ", k->flags) + plural(k->count, "record", "records") + " (" +
                                  std::to_string(k->floors) + " / " + std::to_string(k->walls) + " / " +
                                  std::to_string(k->ceilings) + ")");
        }
        const unsigned categories = members.front()->flags >> 16U;
        if (categories == 0U) {
            group.lines.push_back("No category bits: every collision test sees these records");
        } else {
            std::string bits;
            for (unsigned bit = 1U; bit <= 0x8000U; bit <<= 1U) {
                if ((categories & bit) != 0U) bits += format(bits.empty() ? "0x%X" : " + 0x%X", bit);
            }
            // The skip masks the EXE is known to pass (0x14005E880's callers).
            std::string skipped;
            if ((categories & 0x10U) != 0U) skipped += "Lady's line of sight (mask 0x10)";
            for (const unsigned mask : {0x02U, 0x20U, 0x40U}) {
                if ((categories & mask) == 0U) continue;
                if (!skipped.empty()) skipped += ", ";
                skipped += format("objects of type mask 0x%02X", mask);
            }
            group.lines.push_back("Category bits " + bits + "; " +
                                  (skipped.empty() ? std::string{"no known test skips them"} : "skipped by " + skipped));
        }
        report.groups.push_back(std::move(group));
    }
    return report;
}

CollisionReport attack_collision_report(const Session* session) {
    CollisionReport report;
    report.title = "Character collision";
    const auto* binding = session != nullptr ? session->collision.get() : nullptr;
    if (binding == nullptr) {
        report.summary = "No attack collision: it comes with a character's PAC (its index and shape tables).";
        return report;
    }
    const auto used = collision::collision_attack_ids(*session);
    std::map<std::uint8_t, std::size_t> by_type;
    for (const auto& shape : binding->shapes) ++by_type[shape.type];
    const auto type_name = [](std::uint8_t type) -> std::string {
        switch (type) {
        case 2U: return "sphere";
        case 3U: return "box";
        case 4U: return "capsule";
        default: return "type " + std::to_string(type);
        }
    };
    report.summary = (binding->name.empty() ? std::string{"This model"} : binding->name) + ": " +
                     plural(used.size(), "entry", "entries") + " shown of " + std::to_string(binding->attacks.size()) +
                     ", " + plural(binding->shapes.size(), "shape", "shapes") +
                     ". Each entry places one shape on one bone; its mask says what the shape does (dmc3.exe "
                     "0x1402CCD60, 0x14005A7F0, 0x14005B180): hit (1) strikes the other factions, hurt (2) can be "
                     "struck by anyone, push (4) keeps bodies apart. Now shown: " +
                     collision::describe_collision_selection(*session) + ".";

    ReportGroup shapes;
    shapes.heading = "Shapes";
    shapes.coloured = true;
    shapes.colour = kAttackCollisionColor;
    for (const auto& [type, count] : by_type) {
        float smallest = std::numeric_limits<float>::max(), largest = 0.0F;
        for (const auto& shape : binding->shapes) {
            if (shape.type != type) continue;
            const float size = type == 3U ? std::max({shape.size[0], shape.size[1], shape.size[2]}) : shape.radius;
            smallest = std::min(smallest, size);
            largest = std::max(largest, size);
        }
        const auto one = type_name(type);
        const auto many = type == 3U ? std::string{"boxes"} : type <= 1U || type > 4U ? "shapes of " + one : one + "s";
        shapes.lines.push_back(plural(count, (type <= 1U || type > 4U ? "shape of " + one : one).c_str(), many.c_str()) +
                               (largest > 0.0F ? format(", %s %.1f .. %.1f", type == 3U ? "half size" : "radius",
                                                        smallest, largest)
                                               : std::string{}));
    }
    report.groups.push_back(std::move(shapes));

    // The attacks, by the target layers they hit (mask bits 1 / 2 / 4).
    std::map<std::uint8_t, std::vector<int>> by_mask;
    for (const int id : used) {
        if (static_cast<std::size_t>(id) < binding->attacks.size()) by_mask[binding->attacks[id].mask].push_back(id);
    }
    for (const auto& [mask, ids] : by_mask) {
        ReportGroup group;
        group.coloured = true;
        group.colour = kAttackCollisionColor;
        std::string layers;
        for (const unsigned bit : {1U, 2U, 4U}) {
            if ((mask & bit) == 0U) continue;
            if (!layers.empty()) layers += " + ";
            layers += std::to_string(bit);
        }
        group.heading = collision::collision_role_names(mask) + " (mask " + (layers.empty() ? std::string{"0"} : layers) +
                        ") \xC2\xB7 " + plural(ids.size(), "entry", "entries");
        for (const int id : ids) {
            const auto& e = binding->attacks[static_cast<std::size_t>(id)];
            std::string line = format("attack %d: bone %u, ", id, e.bone);
            if (e.shape < binding->shapes.size()) {
                const auto& shape = binding->shapes[e.shape];
                line += type_name(shape.type) + format(" #%u", e.shape);
                line += shape.type == 3U ? format(", half size %.1f %.1f %.1f", shape.size[0], shape.size[1], shape.size[2])
                                         : format(", radius %.1f", shape.radius);
            }
            group.lines.push_back(std::move(line));
        }
        report.groups.push_back(std::move(group));
    }
    return report;
}

}  // namespace dmcresource::spider::actions
