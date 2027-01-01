// One core, several shells: every feature of the core is reached by every
// shell. A feature is a line of kFeatures: what the C API calls it (macOS,
// Linux and Windows go through it) and what Android's JNI bridge calls it. A
// function of dmc_reader.h that no line covers fails too, so a feature cannot
// reach one shell and be forgotten in the others. This checks that a shell
// calls a function, not that what it does with it looks right.
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;
using Names = std::set<std::string>;

namespace {

struct Feature final {
    std::string_view name, c_api, jni;
};

constexpr Feature kFeatures[] = {
    {"Open a file as the core decides",
     "open",
     "openResource"},
    {"Open as a description after a crash",
     "open_description",
     "openResource"},
    {"Files of an archive, thumbnails",
     "open_child child_count child_title child_preview_size child_preview",
     "openChild childResourceCount childResourceTitle childResourcePreview"},
    {"Character from several PACs",
     "open_source assemble",
     "open assemblePacs"},
    {"Looks of an archive",
     "variant_names",
     "archiveVariantNames"},
    {"Composite MODs, placing parts",
     "add_models parts_list part_attach part_reset",
     "addModels compositePartCount attachModPartToHostJoint resetModPartPlacement"},
    {"PTX onto a model",
     "attach_ptx",
     "attachPtx attachPtxToPart"},
    {"Flat pictures: enlarge, move",
     "picture_place picture_zoom picture_move picture_toggle",
     "picturePlace pictureTouch"},
    {"Textures: list, own picture, original",
     "texture_count texture_info texture_image texture_override texture_restore",
     "textureSlots texturePixels overrideTexture restoreTexture"},
    {"Texture format change, save",
     "reencode_textures texture_format_names texture_format_labels source",
     "reencodeTextures textureFormatNames textureFormatLabels writeSource"},
    {"Info, health, diagnostics, inspection",
     "info_text file_health diagnostics inspect",
     "sessionInfoText fileHealth diagnostics inspectionTopic"},
    {"Crash note",
     "crash_install crash_context",
     "installCrashRecorder setCrashContext"},
    {"UV gallery",
     "open_uv_gallery",
     "openUvGallery"},
    {"Picture sessions, the Info picture",
     "image_preview image_preview_size has_dual_preview info_preview_active set_info_preview",
     "imagePreview imagePreviewWidth hasDualPreview infoPreviewActive setInfoPreviewActive"},
    {"Drawing",
     "render state_flags",
     "renderToBuffer blackWidowState"},
    {"Picking and holding",
     "pick hold",
     "pickView holdView"},
    {"Lights: shown, stepped through",
     "lights_view lights_step",
     "lightsView lightsStep"},
    {"Flat or in space",
     "flat_view",
     "flatView"},
    {"The places of a stage configuration",
     "places_view",
     "placesView"},
    {"Marker cards",
     "marker_card run_card_action",
     "markerCard runMarkerCardAction"},
    {"Companion menu and its actions",
     "companion_menu run_companion_action",
     "companionMenu runCompanionAction"},
    {"A phone as the camera",
     "phone_state phone_menu phone_press phone_code phone_sync",
     "phoneState phoneMenu phonePress phoneCode phoneSync"},
    {"What is open, for Blender",
     "blender_make handoff_message handoff_model",
     "blenderModel"},
    {"Motions, strip, scripts",
     "motion_strip_build load_library_motion load_scripted_motion load_motion",
     "motionStrip loadLibraryMotion loadLibraryMotionScript loadMotion"},
    {"What an opened file is, in plain words, and the file check",
     "about_line preflight compare",
     "aboutLine preflight compareWith"},
    {"The file's bytes and what each of them is",
     "bytes_page bytes_find file_map",
     "bytesPage bytesFind fileMap"},
    {"The clock of a playing motion",
     "playback_bind playback_start playback_seek playback_advance",
     "playbackBind playbackStart playbackSeek playbackAdvance"},
    {"Switches of the view: wireframe, bones, shadows, bounds, normals, collision",
     "press_switch",
     "pressSwitch"},
    {"Self-timer and burst",
     "picture_begin picture_advance picture_line",
     "pictureBegin pictureAdvance pictureLine"},
    {"Effects, class events",
     "effect_menu play_effect class_events trigger_class_event",
     "effectMenu playEffect classEventNames triggerClassEvent"},
    {"Every action of an archive's scripts",
     "action_menu load_action",
     "actionMenu loadAction"},
    {"Sounds of a file",
     "sound_menu sound_pcm",
     "soundMenu soundPcm"},
    {"Cutscene: sound, subtitles, camera",
     "cutscene_audio_format cutscene_audio_position cutscene_audio_read cutscene_sound_load cutscene_subtitle cutscene_take_camera camera_follows_cuts",
     "demoAudioFormat demoAudioPosition demoAudioRead loadCutsceneSound demoSubtitle demoTakeCamera cameraFollowsCuts"},
    {"Base room",
     "base_rooms_new base_rooms_text base_rooms_chosen base_rooms_choose base_rooms_room base_rooms_start "
     "base_rooms_load base_rooms_remove base_rooms_set_spawn base_rooms_stand base_room_loaded "
     "base_room_menu_facts preset_label",
     "baseRoomsNew baseRoomsState baseRoomsChoose baseRoomsStart baseRoomsLoad baseRoomsRemove baseRoomsSetSpawn "
     "baseRoomsStand baseRoomMenu presetLabel"},
    {"Stage archives: effects, configuration",
     "room_effects_load room_effects_clear stage_config_load stage_config_clear stage_slot",
     "loadRoomEffects clearRoomEffects loadStageConfig clearStageConfig stageSlot"},
    {"Stage sound bank",
     "room_sounds_load room_sounds_clear room_sound_menu room_sound_pcm",
     "loadRoomSounds clearRoomSounds roomSoundMenu roomSoundPcm"},
    {"Common effects",
     "common_effects_load common_effects_clear lender_effects_load",
     "loadCommonEffects clearCommonEffects loadLenderEffects"},
    {"Spawn points, floor spots, breaking",
     "base_spawn_points place_at_spawn next_base_spot room_set_broken stage_start_view",
     "baseSpawnPoints placeAtSpawn nextBaseSpot setRoomBroken stageStartView"},
    {"Character collision by role and attack",
     "select_collision_roles collision_attack_ids select_collision_attack",
     "nextHitboxes"},
    {"Collision report, stage collision",
     "collision_report collision_kinds stage_collision_source_count room_collision_source_count",
     "collisionReport collisionKinds roomCollisionSourceCount"},
    {"Fly",
     "fly_enter fly_leave fly_tick",
     "enterFly leaveFly flyTick"},
    {"Moving the camera itself",
     "camera_metrics dolly_step",
     "touchSend"},
    {"Camera state per file",
     "camera_reset",
     "resetCamera"},
    {"Photo camera: finder, focus, dials",
     "viewfinder camera_mode camera_settings_list camera_set_choices camera_follow_up_of camera_dials_list camera_focus_at camera_focus_lock camera_focus_ring camera_level camera_roll camera_polarizer_turnable camera_polarizer_turn",
     "viewfinder cameraMode cameraSettings setCameraChoices cameraFollowUps cameraDials cameraFocusAt cameraFocusLock cameraLevel cameraPolarizerTurnable touchSend"},
    {"Pictures: PNG, export, RAW",
     "render_capture render_export capture_dng",
     "renderCapture renderExportImage writeCaptureDng"},
    {"Video",
     "camera_plan_of video_begin video_frame film_sound_new film_sound_play film_sound_stop film_sound_read",
     "cameraPlan beginVideo renderVideoFrame filmSoundNew filmSoundPlay filmSoundStop filmSoundRead"},
    {"Settings from the core's schema",
     "settings_schema apply_settings",
     "settingsSchema applySettings"},
    {"Benchmark, build identity, welcome",
     "benchmark build_identity welcome_text",
     "benchmarkView buildIdentity welcomeText"},
    {"The bar of view tools, the hitbox steps",
     "tilt_camera turn_filter tool_bar next_hitboxes toggle_body_collision",
     "tiltCamera turnFilter toolBar nextHitboxes"},
    {"Game folder: what is in it, what belongs together",
     "library_new library_add library_find library_group library_group_title library_companions",
     "libraryNew libraryAdd libraryFind libraryGroup libraryGroupTitle libraryCompanions"},
    {"What is put on around a character",
     "weave_new weave_open weave_offer weave_start weave_whole weave_toggle weave_add weave_look weave_step weave_settle weave_refuse weave_pacs "
     "weave_look_now weave_title weave_says",
     "weaveNew weaveOpen weaveOffer weaveStart weaveWhole weaveToggle weaveAdd weaveLook weaveStep weaveSettle weaveRefuse weaveState weaveLookNow"},
    {"NBZ volumes in place, and the search of every file",
     "volume_cache volume_is volume_fetch volume_home volume_is_inside library_volumes library_search",
     "volumeCache volumeIs volumeFetch volumeHome libraryVolumes librarySearch"},
};

// Functions a shell need not call, and why.
const std::map<std::string, std::string_view> kNotForShells{
    {"kit", "weave_offer gives the same rows and keeps what is on"},
    {"weave_free", "freeing"},
    {"joints_text", "numbers for programs: the MCP server; a window shows the joints themselves"},
    {"motion_events", "the same"},
    {"related_files", "the same; a window has the card Belongs with"},
    {"compose", "programs with models and no open one: a shell grows the open model with add_models"},
    {"phone_join", "phones, whose browser hands the link over: Android and iOS"},
    {"phone_changed_free", "freeing"},
    {"hands_step", "bare hands: the VR view, not built yet, and programs that load the core"},
    {"hands_reset", "the same"},
    {"phone_bytes_free", "freeing"},
    {"phone_looks_through", "phones and tablets in the hand, joined by the browser's link: Android and iOS"},
    {"phone_picture", "the same"},
    {"phone_photo", "the same"},
    {"phone_turn", "the same"},
    {"phone_rest", "the same"},
    {"phone_step", "the same"},
    {"phone_touch", "the same"},
    {"phone_tools", "the same"},
    {"phone_tool", "the same"},
    {"phone_scene_sync", "a program with a scene of its own: the Blender add-on"},
    {"phone_wants_picture", "the Blender add-on; the shells' pictures are drawn by phone_sync"},
    {"phone_link", "the Blender add-on, for a phone that cannot scan; the shells show the code"},
    {"phone_show", "the same"},
    {"phone_show_photo", "the same"},
    {"gesture_menu", "touch screens: Android and iOS"},
    {"blender_find", "computers, where Blender runs; a phone saves the copy"},
    {"blender_open", "computers, where Blender runs"},
    {"blender_result", "computers, where Blender runs"},
    {"handoff_write", "computers, where Blender runs"},
    {"handoff_free", "freeing"},
    {"picture_touch", "touch screens; a pointer goes through picture_zoom, picture_move and picture_toggle"},
    {"angle_delta", "view arithmetic; touch screens go through the recogniser (touch_send)"},
    {"write_webp", "for macOS, whose system writes none; Android has its own encoder, the desktop shell takes the core's directly"},
    {"text_glyph", "for the desktop shell, which draws its text itself; Android and macOS have the system's fonts"},
    {"api_version", "asked by adapters built against another header"},
    {"base_room_menu", "the older form of base_room_menu_facts"},
    {"after_new_room", "base_rooms_load does it"},
    {"base_rooms_free", "freeing"},
    {"film_sound_free", "freeing"},
    {"benchmark_settings", "helper: a line of the report"},
    {"camera_holds_orientation", "screen rotation, phones"},
    {"camera_set_polarizer", "helper: restoring a stored angle"},
    {"character_kit", "library_companions lists it with where each file is"},
    {"child_effect_bank", "engine adapters"},
    {"child_meta", "engine adapters"},
    {"child_texture", "engine adapters"},
    {"claim_gesture", "inside the recogniser (touch_send)"},
    {"close", "freeing"},
    {"companion_dimmed", "Android's shortcut buttons; menus elsewhere"},
    {"cutscene_vibration", "vibration, phones"},
    {"effect_bank_find", "engine adapters"},
    {"effect_bank_parse", "engine adapters"},
    {"effect_bank_record", "engine adapters"},
    {"effect_texture", "engine adapters"},
    {"end_touch", "inside the recogniser (touch_send)"},
    {"export_image_size", "helper of render_export"},
    {"fling", "view arithmetic; touch screens go through the recogniser (touch_send)"},
    {"gpu_release", "GPU shells free their window's surfaces"},
    {"gyro_active", "gyroscope, phones"},
    {"gyro_reset", "gyroscope, phones"},
    {"gyro_turn", "gyroscope, phones"},
    {"library_free", "freeing"},
    {"motion_range", "playback_bind gives it with the clock"},
    {"playback_stop", "a step of the clock the shell holds"},
    {"picture_running", "a step of the run the shell holds"},
    {"picture_extension", "Android's gallery names files by their kind"},
    {"picture_file", "Android names every picture of a burst by its time"},
    {"motion_script_can_play", "helper: the strip already lists playable pairs"},
    {"motion_script_slot", "helper of the strip"},
    {"pinch_zoom", "view arithmetic; touch screens go through the recogniser (touch_send)"},
    {"room_animated", "helper"},
    {"room_clear", "base_rooms_remove does it"},
    {"room_load", "base_rooms_load does it"},
    {"room_sounds_name", "the menu row names the bank"},
    {"spin_step", "view arithmetic; touch screens go through the recogniser (touch_send)"},
    {"stage_archives", "library_companions names them"},
    {"stage_sound_archive", "library_companions names it"},
    {"stage_stem", "helper: names of the archives beside a stage"},
    {"stick_knob", "touch sticks"},
    {"test_crash", "debug"},
    {"texture_decode", "engine adapters"},
    {"touch_busy", "touch screens: Android, iPhone and iPad (Touch.swift)"},
    {"touch_clear", "touch screens: Android, iPhone and iPad (Touch.swift)"},
    {"touch_event_at", "touch screens: Android, iPhone and iPad (Touch.swift)"},
    {"touch_moving", "touch screens: Android, iPhone and iPad (Touch.swift)"},
    {"touch_new", "touch screens: Android, iPhone and iPad (Touch.swift)"},
    {"touch_scrub", "touch screens: Android, iPhone and iPad (Touch.swift)"},
    {"touch_send", "touch screens: Android, iPhone and iPad (Touch.swift)"},
    {"touch_tick", "touch screens: Android, iPhone and iPad (Touch.swift)"},
    {"video_frame_size", "helper"},
    {"view_drag", "view arithmetic; touch screens go through the recogniser (touch_send)"},
    {"view_pan", "view arithmetic; touch screens go through the recogniser (touch_send)"},
    {"view_reset", "view arithmetic; touch screens go through the recogniser (touch_send)"},
    {"view_twist", "view arithmetic; touch screens go through the recogniser (touch_send)"},
    {"walk", "AR walking, Android"},
    {"walk_active", "AR walking, Android"},
    {"zoom_step", "inside the recogniser (touch_send); a wheel has steps"},
};

Names words(std::string_view text) {
    std::istringstream in{std::string(text)};
    Names out;
    for (std::string word; in >> word;) out.insert(word);
    return out;
}

bool identifier(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; }

// What follows `prefix` and is called: "dmc_open(" gives "open".
void calls_in(std::string_view text, std::string_view prefix, Names* out, bool calls = true) {
    for (std::size_t at = text.find(prefix); at != std::string_view::npos; at = text.find(prefix, at + 1U)) {
        if (at > 0 && identifier(text[at - 1U])) continue;
        std::size_t end = at + prefix.size();
        while (end < text.size() && identifier(text[end])) ++end;
        std::size_t open = end;
        while (open < text.size() && text[open] == ' ') ++open;
        // `calls`: only what is called; else also what is handed on by name.
        if (!calls || (open < text.size() && text[open] == '(')) out->insert(std::string(text.substr(at + prefix.size(), end - at - prefix.size())));
    }
}

std::string read(const fs::path& path) {
    std::ifstream in{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{in}, {}};
}

std::string without_comments(const std::string& text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 2, "/*") == 0) {
            i = text.find("*/", i + 2U);
            if (i == std::string::npos) break;
            ++i;
        } else if (text.compare(i, 2, "//") == 0) {
            i = text.find('\n', i);
            if (i == std::string::npos) break;
            out += '\n';
        } else if (text[i] == '"') {
            // Text on one line: a "*/*" in it is no comment.
            const auto end = text.find_first_of("\"\n", i + 1U);
            std::size_t stop = end;
            while (stop != std::string::npos && text[stop] == '"' && text[stop - 1U] == '\\') stop = text.find_first_of("\"\n", stop + 1U);
            if (stop == std::string::npos) break;
            out.append(text, i, stop - i + 1U);
            i = stop;
        } else {
            out += text[i];
        }
    }
    return out;
}

Names calls(const fs::path& folder, std::string_view prefix) {
    Names out;
    for (const auto& entry : fs::recursive_directory_iterator{folder}) {
        const std::string kind = entry.path().extension().string();
        if (kind == ".cpp" || kind == ".h" || kind == ".swift" || kind == ".java") calls_in(without_comments(read(entry.path())), prefix, &out, false);
    }
    return out;
}

// Memory, lists and versions: no feature by themselves.
bool plumbing(std::string_view name) {
    for (const std::string_view end : {"_free", "_count", "_at", "_row", "_card", "_get", "_ready", "_warn", "_title", "_message", "_summary",
                                       "_actions", "_rows", "_selected"})
        if (name.ends_with(end)) return true;
    return false;
}

}  // namespace

int main() {
    const fs::path root{DMC_READER_SOURCE_ROOT};
    const fs::path cpp = root / "app/src/main/cpp";
    Names api;
    calls_in(without_comments(read(cpp / "capi/include/dmc_reader.h")), "dmc_", &api);
    struct Shell final {
        std::string_view name;
        bool jni;
        Names used;
    };
    const Shell shells[] = {
        {"Android", true, calls(root / "app/src/main/java", "NativeBridge.")},
        {"macOS", false, calls(root / "apple/Sources", "dmc_")},
        {"Linux + Windows", false, calls(cpp / "desktop", "dmc_")},
    };
    std::vector<std::string> problems;
    if (api.empty()) problems.emplace_back("dmc_reader.h was not read");
    Names covered;
    for (const Feature& feature : kFeatures) {
        for (const std::string& name : words(feature.c_api)) {
            covered.insert(name);
            if (!api.contains(name)) problems.push_back(std::string(feature.name) + ": dmc_" + name + " is not in dmc_reader.h");
        }
        for (const Shell& shell : shells)
            for (const std::string& name : words(shell.jni ? feature.jni : feature.c_api))
                if (!shell.used.contains(name)) problems.push_back(std::string(shell.name) + ": " + std::string(feature.name) + ": no call of " + name);
    }
    for (const std::string& name : api)
        if (!covered.contains(name) && !kNotForShells.contains(name) && !plumbing(name))
            problems.push_back("dmc_" + name + " is in the API but in no feature of this list");
    for (const std::string& problem : problems) std::cerr << problem << '\n';
    if (problems.empty()) std::cout << std::size(kFeatures) << " features, " << std::size(shells) << " shells: level\n";
    return problems.empty() ? 0 : 1;
}
