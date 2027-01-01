#include "dmcresource/spider/about.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <map>
#include <vector>

#include "dmcresource/demo_session.h"
#include "dmcresource/flat_view.h"
#include "dmcresource/game_lights.h"
#include "dmcresource/light_scene.h"
#include "dmcresource/motion/motion_player.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/spider/game_library.h"
#include "dmcresource/spider/tool_bar.h"
#include "dmcresource/stage_room.h"

namespace dmcresource::spider {
namespace {

// 5798 as "5 798".
std::string count(std::size_t n) {
    std::string out = std::to_string(n);
    for (std::size_t at = out.size(); at > 3U;) out.insert(at -= 3U, " ");
    return out;
}
std::string count(std::size_t n, std::string_view one, std::string_view many) { return count(n) + " " + std::string{n == 1U ? one : many}; }

std::string joined(const std::vector<std::string>& parts) {
    std::string out;
    for (const auto& part : parts) out += (out.empty() ? "" : ", ") + part;
    return out;
}

// The file's own name, without a shell's " · assembled" and folders.
std::string_view bare(std::string_view name) {
    if (const auto line = name.find('\n'); line != std::string_view::npos) name = name.substr(0, line);
    if (const auto plus = name.find(" + "); plus != std::string_view::npos) name = name.substr(0, plus);
    if (const auto dot = name.find(" \xC2\xB7 "); dot != std::string_view::npos) name = name.substr(0, dot);
    return name.substr(name.find_last_of("/\\") + 1U);
}

struct Seen final {
    std::string what;       // "Character"
    std::string sentence;
    std::vector<std::string> facts;   // for the line
    std::vector<std::string> inside;  // for the text
};

std::size_t lamps(const Session& session) {
    const auto table = light_scene::lights(&session);
    return table == nullptr ? 0U : static_cast<std::size_t>(std::ranges::count_if(table->records, [](const auto& r) { return r.active; }));
}

// The files of an archive by kind, most first.
std::vector<std::string> kinds(const Session& session) {
    std::map<std::string_view, std::pair<std::size_t, FormatWords>> found;
    std::size_t unknown = 0;
    for (const auto& child : session.children) {
        if (!child.probe.recognized || child.probe.format == Format::Unknown) {
            ++unknown;
            continue;
        }
        const auto words = format_words(child.probe.format);
        auto& entry = found[words.what];
        ++entry.first;
        entry.second = words;
    }
    std::vector<std::pair<std::size_t, FormatWords>> sorted;
    for (const auto& [name, entry] : found) sorted.push_back(entry);
    std::ranges::stable_sort(sorted, [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<std::string> out;
    for (const auto& [n, words] : sorted) out.push_back(n == 1U ? std::string{words.what} : count(n, words.what, words.many));
    // The records of an effect bank have no format of their own.
    if (unknown > 0U) out.push_back(session.probe.format == Format::EffectBank ? count(unknown, "effect", "effects") : count(unknown, "file not known yet", "files not known yet"));
    return out;
}

// What a stage configuration places, by kind; before `more`.
constexpr std::array kPlaces{stage_config::Kind::Pos, stage_config::Kind::Eve, stage_config::Kind::Cam, stage_config::Kind::Itm, stage_config::Kind::Ste};
std::vector<std::string> placed(const Session& session, std::vector<std::string> more) {
    std::vector<std::string> out;
    for (const auto kind : kPlaces)
        if (const auto n = place_scene::count(*session.places->config, kind); n > 0U) out.push_back(place_scene::counted(kind, n));
    out.insert(out.end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end()));
    return out;
}

Seen look(const Session& session, std::string_view name) {
    Seen out;
    const auto words = format_words(session.probe.format);
    out.what = words.what;
    out.sentence = words.sentence;
    const bool archive = !session.children.empty();
    const bool cutscene = demo::is_demo(&session);
    const std::size_t triangles = session.render_mesh.indices.size() / 3U;
    if (cutscene) {
        const auto demo_words = format_words(Format::Demo);
        out.what = demo_words.what;
        out.sentence = demo_words.sentence;
        if (const float end = demo::end_frame(&session); end > 0.0F) {
            char text[32];
            std::snprintf(text, sizeof text, "%.1f seconds", static_cast<double>(end) / 60.0);
            out.facts.emplace_back(text);
        }
    } else if (session.stage != nullptr) {
        out.what = "stage";
        out.sentence = "A place of the game, put together from its archive: geometry, textures, collision and what moves in it.";
        out.facts.push_back(count(session.stage->mesh.indices.size() / 3U, "triangle", "triangles"));
        if (!session.stage->textures.empty()) out.facts.push_back(count(session.stage->textures.size(), "texture", "textures"));
        if (!session.stage->collision_sources.empty()) out.facts.push_back(count(session.stage->collision_sources.size(), "collision file", "collision files"));
    } else if (session.lights != nullptr && session.lights->file != nullptr) {
        if (archive) {
            out.what = "stage configuration";
            out.sentence = "What stands and happens in a stage: lights, spawn points, zones, cameras, items, effects, enemy waves. Whatever has a place is drawn there; every file also opens on its own from the list.";
        }
        out.facts.push_back(count(lamps(session), "light", "lights"));
        if (session.places->config != nullptr) out.facts = placed(session, std::move(out.facts));
    } else if (session.places->config != nullptr) {
        if (archive) out.what = "stage configuration";
        out.facts = placed(session, {});
    } else if (archive && session.renderable && triangles > 0U) {
        out.what = "models in an archive";
        switch (library_group(bare(name))) {
            case LibraryGroup::characters: out.what = "character"; break;
            case LibraryGroup::enemies: out.what = "enemy or boss"; break;
            case LibraryGroup::weapons: out.what = "weapon"; break;
            default: break;
        }
        out.sentence = "Put together from its archive: models, textures and motions, as the game joins them.";
    }
    if (session.stage == nullptr && !cutscene && session.renderable && !session.plan_scene() && triangles > 0U) {
        if (session.composite_parts.size() > 1U) out.facts.push_back(count(session.composite_parts.size(), "part", "parts"));
        // Objects the game keeps hidden are in the file and not on the screen.
        std::size_t held = 0;
        for (const auto& part : session.composite_parts)
            for (const auto& primitive : part.scene.meshes) held += primitive.mesh.indices.size() / 3U;
        out.facts.push_back(held > triangles ? count(triangles) + " of " + count(held) + " triangles shown" : count(triangles, "triangle", "triangles"));
        if (session.hierarchy_overlay.available()) out.facts.push_back(count(session.hierarchy_overlay.points.size(), "bone", "bones"));
        const auto textures = static_cast<std::size_t>(std::ranges::count_if(session.attached_textures, [](const auto& t) { return t.available(); }));
        if (textures > 0U) out.facts.push_back(count(textures, "texture", "textures"));
        else if (session.probe.format == Format::Mod || session.probe.format == Format::Scm) out.facts.emplace_back("no textures loaded");
    }
    if (!cutscene && !session.motion_library.empty()) out.facts.push_back(count(session.motion_library.size(), "motion", "motions"));
    if (const auto sounds = session.sound_bytes != nullptr ? session_sound_count(&session) : 0U; sounds > 0U) out.facts.push_back(count(sounds, "sound", "sounds"));
    if (!archive && session.image_preview.available() && session.probe.format == Format::Dds) {
        out.facts.push_back(std::to_string(session.image_preview.width) + " x " + std::to_string(session.image_preview.height) + " pixels");
    }
    if (archive) {
        out.inside = kinds(session);
        if (out.facts.empty()) out.facts = out.inside;
    }
    if (session.uv_gallery != nullptr) {
        // The model's textures with its surface laid out flat over each.
        out.what = session.uv_map_index ? "UV map" : "UV maps";
        out.sentence = "How the surface of a model lies on its textures: every triangle where its piece of the picture is.";
        if (!session.uv_map_index) out.facts = {count(session.uv_gallery->maps.size(), "texture", "textures")};
        return out;
    }
    if (session.probe.format == Format::Unknown && !archive && !session.renderable) {
        out.what = "file of a kind the Reader does not know";
        out.sentence = "Its bytes are shown as they are.";
    }
    return out;
}

std::string capital(std::string text) {
    if (!text.empty() && text.front() >= 'a' && text.front() <= 'z') text.front() = static_cast<char>(text.front() - 'a' + 'A');
    return text;
}

}  // namespace

FormatWords format_words(Format format) noexcept {
    switch (format) {
        case Format::Scm: return {"stage geometry", "stage geometry files", "The visible 3D geometry of a stage: walls, floors, objects."};
        case Format::Mod: return {"3D model", "3D models", "A character, enemy, weapon or object: its surface, its bones and which texture goes where."};
        case Format::Dds: return {"texture", "textures", "One picture that is laid over a model."};
        case Format::Ptx: return {"texture set", "texture sets", "All the pictures of a model or a stage in one file."};
        case Format::Evt: return {"mission script", "mission scripts", "The course of a mission: rooms, fights, cutscenes, in order."};
        case Format::Hits: return {"stage collision", "stage collision files", "The invisible shapes the game walks on and bumps into; not the walls you see."};
        case Format::Pac: return {"archive", "archives", "A box of other files, kept by number and not by name."};
        case Format::Pnst: return {"archive", "archives", "A box of other files, kept by number and not by name."};
        case Format::Mot: return {"motion", "motions", "How the bones of a model move, frame by frame. It needs its model to be seen."};
        case Format::Shw: return {"shadow shape", "shadow shapes", "The simplified body a model casts its shadow with."};
        case Format::Tsc: return {"texture scroll", "texture scrolls", "Textures that slide over a model: flowing energy, moving light."};
        case Format::Clt: return {"cloth settings", "cloth settings", "How the loose parts of a model hang and swing: coats, belts, hair."};
        case Format::MotionScript: return {"action script", "action scripts", "The actions of a character: which motion follows which, with their effects and sounds."};
        case Format::CollisionShapes: return {"hit shapes", "hit shape files", "The capsules and spheres that are hit or that hit, fixed to the bones of a model."};
        case Format::AttackIndex: return {"attack list", "attack lists", "Which hit shapes work in which attack."};
        case Format::EffectBank: return {"effect bank", "effect banks", "Sparks, trails, flashes and their pictures, called by number."};
        case Format::Fon: return {"font", "fonts", "The letters of the game's texts."};
        case Format::StagePos: return {"spawn points", "spawn point files", "Where characters appear in a stage and which way they face."};
        case Format::StageEve: return {"event zones", "event zone files", "Areas of the floor where something happens when you step in."};
        case Format::StageCam: return {"camera zones", "camera zone files", "Areas of a stage and the paths of its camera."};
        case Format::StageItm: return {"item places", "item place files", "Where the items of a stage lie."};
        case Format::StageSte: return {"placed effects", "placed effect files", "Which effects stand in a stage and where."};
        case Format::StageEst: return {"enemy waves", "enemy wave files", "The fights of a stage: a small program for every wave and difficulty."};
        case Format::StageSef: return {"screen effects", "screen effect files", "The screen effects of a stage: fog, blur, glow, haze, grain."};
        case Format::Lig2: return {"lights", "light files", "The lamps of a stage: where they are, how far they reach, their colours."};
        case Format::Dca: return {"camera flights", "camera flight files", "The flights of the camera over a stage that its script starts: the way, where it looks and for how long."};
        case Format::StageText: return {"room setup", "room setup files", "A text that sets a room up: its doors and boxes."};
        case Format::NameIndex: return {"name list", "name lists", "The names of the files in the archive around it."};
        case Format::SoGraph: return {"action script blocks", "files of action script blocks", "An action script of an enemy whose actions could not be followed; its blocks are listed."};
        case Format::SoundTable: return {"sound table", "sound tables", "The list of sounds the game calls by number."};
        case Format::FloatTable: return {"player rules", "player rule files", "Numbers every player character shares: falls, dodges, Devil Trigger, heights. A part of them has known names."};
        case Format::Hid: return {"part switch", "part switches", "When the parts of a model are hidden and shown in a cutscene."};
        case Format::SpuMap: return {"sound memory map", "sound memory maps", "How the sound memory of the console is shared out in 16 regions."};
        case Format::Vag: return {"sounds", "sound files", "Recorded sounds: voices, hits, steps."};
        case Format::Ogg: return {"recording", "recordings", "Music or the sound of a cutscene."};
        case Format::Demo: return {"cutscene", "cutscenes", "A scene played by the game itself: models, camera, lights and sound on one time line."};
        case Format::DemoCamera: return {"cutscene camera", "cutscene cameras", "The way of the camera through a cutscene."};
        case Format::DemoClips: return {"cutscene time line", "cutscene time lines", "What happens when in a cutscene."};
        case Format::Wmv: return {"movie", "movies", "A film shown by the game."};
        case Format::MessageTable: return {"game texts", "game text files", "Texts the game shows, in one language."};
        case Format::PlainText: return {"text", "texts", "Text in readable letters."};
        case Format::Ipu: return {"movie", "movies", "A film in the format of the first console release."};
        case Format::SoundHeader: return {"sound settings", "sound setting files", "Volume, pitch and range of the sounds in the file beside it."};
        case Format::CoatStates: return {"coat settings", "coat settings", "How the player's coat hangs in different moves."};
        case Format::PlayerTuning: return {"player settings", "player settings", "Timers, speeds and ranges of the player's moves."};
        case Format::Unknown: break;
    }
    return {"unknown file", "unknown files", "The Reader has no name for this kind of file yet."};
}

Format format_of(std::string_view kind) noexcept {
    for (int i = 1; i < 256; ++i) {
        const auto format = static_cast<Format>(i);
        if (format_words(format).what != "unknown file" && format_name(format) == kind) return format;
    }
    return Format::Unknown;
}

std::string labelled(std::string_view kind) { return labelled(format_of(kind), kind); }

std::string labelled(Format format, std::string_view kind) {
    return format == Format::Unknown ? std::string{kind} : capital(std::string{format_words(format).what}) + " (" + std::string{kind} + ")";
}

std::string about_line(const Session* session, std::string_view name) {
    if (session == nullptr) return {};
    const auto seen = look(*session, name);
    // "2 lights", not "Lights: 2 lights".
    if (seen.facts.size() == 1U) {
        const auto& fact = seen.facts.front();
        if (const auto word = fact.find_first_not_of("0123456789 "); word != std::string::npos && word > 0U && seen.what.starts_with(fact.substr(word))) return fact;
    }
    // A long list of kinds is for Info; the line names the first ones.
    auto facts = seen.facts;
    const bool cut = facts.size() > 6U;
    if (cut) facts.resize(6U);
    return capital(seen.what) + (facts.empty() ? "" : ": " + joined(facts)) + (cut ? ", ..." : "");
}

std::string about_text(const Session* session, std::string_view name) {
    if (session == nullptr) return {};
    const auto seen = look(*session, name);
    std::string out = "WHAT THIS IS\n" + capital(seen.what) + ". " + seen.sentence + "\n";
    if (!seen.facts.empty() && seen.facts != seen.inside) out += capital(joined(seen.facts)) + ".\n";
    if (!seen.inside.empty()) {
        out += "\nINSIDE\n";
        for (const auto& kind : seen.inside) out += "- " + kind + "\n";
    }

    std::vector<std::string> can;
    const auto bar = tool_bar(session, {.wireframe = true});
    const auto has = [&bar](Tool tool) { return std::ranges::any_of(bar, [tool](const ToolButton& b) { return b.id == tool; }); };
    out += "\nON THE SCREEN\n";
    if (session->uv_gallery != nullptr) out += session->uv_map_index ? "One UV map over its texture.\n" : "The UV maps, one for each texture.\n";
    else if (flat_view::on(session)) out += "Its plan: seen straight from above, X to the right and Z down.\n";
    else if (demo::is_demo(session)) out += "The cutscene, with the game's own camera.\n";
    else if (session->stage != nullptr) out += "The stage in 3D.\n";
    else if (session->lights != nullptr && session->lights->file != nullptr) out += session->places->config != nullptr ? "The stage's plan in 3D: a ball at each lamp, and the floor as the lamps light it.\n" : "The lights in 3D: a ball at each lamp, a ring as far as it reaches, the floor as they light it.\n";
    else if (session->places->config != nullptr) out += "The places in 3D, over a floor with the stage's coordinates.\n";
    else if (session->renderable) out += session->probe.format == Format::Hits ? "The collision in 3D, coloured by kind.\n" : "The model in 3D.\n";
    else if (!session->children.empty()) out += "The files of the archive.\n";
    else if (session->probe.format == Format::Dds || session->probe.format == Format::Ptx) out += "The picture.\n";
    else if (session->probe.format == Format::Mot) out += "A chart of the motion. To see it move, open its model or its archive.\n";
    else out += "A picture of what the file holds.\n";

    // Each colour's meaning, where places are drawn.
    if (const auto& config = session->places->config; config != nullptr)
        for (const auto kind : kPlaces)
            if (const auto n = place_scene::count(*config, kind); n > 0U)
                out += "- " + place_scene::counted(kind, n) + ": " + std::string{place_scene::drawn_as(kind)} + "\n";

    if (const auto pairs = file_links::archive_text(session); !pairs.empty()) out += "\nWHAT BELONGS TOGETHER\n" + pairs;
    if (const auto files = file_links::related(session); !files.empty()) {
        out += "\nBELONGS WITH\n";
        for (const auto& file : files) out += "- " + file.title + ": " + file.words + "\n";
        can.emplace_back("go to them: \xE2\x8B\xAE, Belongs with");
    }
    if (flat_view::available(session)) can.emplace_back("press 2D / 3D to see it flat from above or in space");
    if (session->renderable) can.emplace_back("turn, move and zoom the view");
    if (motion::has_motion(session) || !session->motion_library.empty()) can.emplace_back("play its motions and step through their frames");
    if (session->sound_bytes != nullptr) can.emplace_back("listen to it");
    if (!session->children.empty()) can.emplace_back("open every file inside on its own");
    if (has(Tool::wireframe)) can.emplace_back("see the wireframe");
    if (has(Tool::bones)) can.emplace_back("see the bones; hold one for its name and number");
    if (has(Tool::places)) can.emplace_back("press Places to see one kind at a time; hold a place for what it is and its numbers");
    if (has(Tool::lights)) can.emplace_back("press Lights and Light - / + to go through the lights; hold one for its numbers");
    if (has(Tool::fly)) can.emplace_back("fly through it");
    if (!can.empty()) {
        out += "\nYOU CAN\n";
        for (const auto& line : can) out += "- " + line + "\n";
    }
    return out;
}

}  // namespace dmcresource::spider
