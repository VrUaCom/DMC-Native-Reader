#!/usr/bin/env python3
"""One core, several shells: every feature of the core is reached by every
shell, or the reason it is not is written here.

A feature is a line of FEATURES: what the C API calls it (macOS, Linux and
Windows go through it) and what the JNI bridge of Android calls it. A new
function of dmc_reader.h that no line covers is an error too, so a feature
cannot reach one shell and be forgotten in the others.

    python3 tools/check_shell_parity.py            # exit 1 on a gap
    python3 tools/check_shell_parity.py --table    # Markdown table
"""
import pathlib, re, sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
CPP = ROOT / "app/src/main/cpp"
HEADER = CPP / "capi/include/dmc_reader.h"

# feature: (C API functions, JNI functions)
FEATURES = {
    "Open a file as the core decides": ("open", "openResource"),
    "Open as a description after a crash": ("open_description", "openResource"),
    "Files of an archive, thumbnails": ("open_child child_count child_title child_preview_size child_preview", "openChild childResourceCount childResourceTitle childResourcePreview"),
    "Character from several PACs": ("open_source assemble", "open assemblePacs"),
    "Character kit": ("character_kit", "characterKit"),
    "Looks of an archive": ("variant_names", "archiveVariantNames"),
    "Composite MODs, placing parts": ("compose parts_list part_attach part_reset", "composeMods compositePartCount attachModPartToHostJoint resetModPartPlacement"),
    "PTX onto a model": ("attach_ptx", "attachPtx attachPtxToPart"),
    "Textures: list, own picture, original": ("texture_count texture_info texture_image texture_override texture_restore", "textureSlots texturePixels overrideTexture restoreTexture"),
    "Texture format change, save": ("reencode_textures texture_format_names texture_format_labels source", "reencodeTextures textureFormatNames textureFormatLabels writeSource"),
    "Info, health, diagnostics, inspection": ("info_text file_health diagnostics inspect", "sessionInfoText fileHealth diagnostics inspectionTopic"),
    "Crash note": ("crash_install crash_context", "installCrashRecorder setCrashContext"),
    "UV gallery": ("open_uv_gallery", "openUvGallery"),
    "Picture sessions, the Info picture": ("image_preview image_preview_size has_dual_preview info_preview_active set_info_preview", "imagePreview imagePreviewWidth hasDualPreview infoPreviewActive setInfoPreviewActive"),
    "Drawing": ("render state_flags", "renderToBuffer blackWidowState"),
    "Picking and holding": ("pick hold", "pickView holdView"),
    "Marker cards": ("marker_card run_card_action", "markerCard runMarkerCardAction"),
    "Companion menu and its actions": ("companion_menu run_companion_action", "companionMenu runCompanionAction"),
    "Motions, strip, scripts": ("motion_strip_build load_library_motion load_scripted_motion load_motion motion_range", "motionStrip loadLibraryMotion loadLibraryMotionScript loadMotion motionEndFrame motionLoopStartFrame"),
    "Effects, class events": ("effect_menu play_effect class_events trigger_class_event", "effectMenu playEffect classEventNames triggerClassEvent"),
    "Sounds of a file": ("sound_menu sound_pcm", "soundMenu soundPcm"),
    "Cutscene: sound, subtitles, camera": ("cutscene_audio_format cutscene_audio_position cutscene_audio_read cutscene_sound_load cutscene_subtitle cutscene_take_camera camera_follows_cuts", "demoAudioFormat demoAudioPosition demoAudioRead loadCutsceneSound demoSubtitle demoTakeCamera cameraFollowsCuts"),
    "Base room": ("room_load room_clear base_room_menu_facts after_new_room preset_label", "loadRoom clearRoom baseRoomMenu roomChange presetLabel"),
    "Stage archives: effects, configuration": ("room_effects_load room_effects_clear stage_config_load stage_config_clear stage_archives stage_slot", "loadRoomEffects clearRoomEffects loadStageConfig clearStageConfig stageArchives stageSlot"),
    "Stage sound bank": ("room_sounds_load room_sounds_clear room_sound_menu room_sound_pcm stage_sound_archive", "loadRoomSounds clearRoomSounds roomSoundMenu roomSoundPcm stageArchives"),
    "Common effects": ("common_effects_load common_effects_clear", "loadCommonEffects clearCommonEffects"),
    "Spawn points, floor spots, breaking": ("base_spawn_points place_at_spawn next_base_spot room_set_broken stage_start_view", "baseSpawnPoints placeAtSpawn nextBaseSpot setRoomBroken stageStartView"),
    "Character collision by role and attack": ("select_collision_roles collision_attack_ids select_collision_attack", "selectCollisionRoles collisionAttackIds selectCollisionAttack"),
    "Collision report, stage collision": ("collision_report collision_kinds stage_collision_source_count room_collision_source_count", "collisionReport collisionKinds stageCollisionSourceCount roomCollisionSourceCount"),
    "Fly": ("fly_enter fly_leave fly_tick", "enterFly leaveFly flyTick"),
    "Moving the camera itself": ("camera_metrics", "cameraMetrics"),
    "Camera state per file": ("camera_reset", "resetCamera"),
    "Photo camera: finder, focus, dials": ("viewfinder camera_mode camera_settings_list camera_set_choices camera_follow_up_of camera_dials_list camera_focus_at camera_focus_lock camera_focus_ring camera_level camera_roll camera_polarizer_turnable camera_polarizer_turn", "viewfinder cameraMode cameraSettings setCameraChoices cameraFollowUps cameraDials cameraFocusAt cameraFocusLock cameraFocusRing cameraLevel cameraRoll cameraPolarizerTurnable"),
    "Pictures: PNG, export, RAW": ("render_capture render_export capture_dng", "renderCapture renderExportImage writeCaptureDng"),
    "Video": ("camera_plan_of video_begin video_frame", "cameraPlan beginVideo renderVideoFrame"),
    "Settings from the core's schema": ("settings_schema apply_settings", "settingsSchema applySettings"),
    "Benchmark, build identity, welcome": ("benchmark build_identity welcome_text", "benchmarkView buildIdentity welcomeText"),
}
# View arithmetic the C API offers; Android has the same steps in DmcRenderView.
ARITHMETIC = "view_reset view_drag view_pan view_twist pinch_zoom fling spin_step angle_delta"
DESKTOP_ONLY_HELPERS = "room_animated video_frame_size"
# Not a feature by itself: memory, lists, versions.
PLUMBING = re.compile(r"(_free|_count|_at|_row|_card|_get|_ready|_warn|_title|_message|_summary|_actions|_rows|_selected)$")
NOT_FOR_SHELLS = {
    "api_version": "asked by adapters built against another header",
    "close": "freeing", "gpu_release": "GPU shells free their window's surfaces",
    "base_room_menu": "the older form of base_room_menu_facts",
    "room_sounds_name": "the menu row names the bank",
    "zoom_step": "touch: Android's two-finger zoom, a wheel has steps",
    "end_touch": "touch", "claim_gesture": "touch: two fingers do one thing at a time",
    "stick_knob": "touch sticks", "companion_dimmed": "Android's shortcut buttons; menus elsewhere",
    "gyro_active": "gyroscope, phones", "gyro_reset": "gyroscope, phones", "gyro_turn": "gyroscope, phones",
    "camera_holds_orientation": "screen rotation, phones", "cutscene_vibration": "vibration, phones",
    "test_crash": "debug", "stage_stem": "helper: names of the archives beside a stage",
    "export_image_size": "helper of render_export", "benchmark_settings": "helper: a line of the report",
    "camera_set_polarizer": "helper: restoring a stored angle",
    "motion_script_can_play": "helper: the strip already lists playable pairs",
    "motion_script_slot": "helper of the strip",
    "child_meta": "engine adapters", "child_texture": "engine adapters", "child_effect_bank": "engine adapters",
    "effect_bank_find": "engine adapters", "effect_bank_parse": "engine adapters", "effect_bank_record": "engine adapters",
    "effect_texture": "engine adapters", "texture_decode": "engine adapters", "walk_active": "AR walking, Android", "walk": "AR walking, Android",
}
# (feature, shell): why it is not there.
EXCEPTIONS = {}

def calls(paths, pattern):
    found = set()
    for path in paths:
        for file in ([path] if path.is_file() else sorted(path.rglob("*.*"))):
            if file.suffix in {".cpp", ".h", ".swift", ".java"}:
                found |= set(re.findall(pattern, file.read_text(encoding="utf-8")))
    return found

shells = {
    "Android": calls([ROOT / "app/src/main/java"], r"NativeBridge\.(\w+)\s*\("),
    "macOS": calls([ROOT / "apple/Sources"], r"\bdmc_(\w+)\s*\("),
    "Linux + Windows": calls([CPP / "desktop"], r"\bdmc_(\w+)\s*\("),
}
api = set(re.findall(r"\bdmc_(\w+)\(", re.sub(r"/\*.*?\*/|//[^\n]*", "", HEADER.read_text(encoding="utf-8"), flags=re.S)))
problems, table = [], []
covered = set(ARITHMETIC.split()) | set(DESKTOP_ONLY_HELPERS.split()) | set(NOT_FOR_SHELLS)
for feature, (capi, jni) in FEATURES.items():
    covered |= set(capi.split())
    row = [feature]
    for unknown in set(capi.split()) - api:
        problems.append(f"{feature}: dmc_{unknown} is not in dmc_reader.h")
    for shell, used in shells.items():
        missing = sorted(set((jni if shell == "Android" else capi).split()) - used)
        reason = EXCEPTIONS.get((feature, shell))
        if missing and not reason:
            problems.append(f"{shell}: {feature}: no call of {', '.join(missing)}")
        row.append("yes" if not missing else reason or "**no**")
    table.append(row)
for name in sorted(api - covered):
    if not PLUMBING.search(name):
        problems.append(f"dmc_{name} is in the API but in no feature of this list")
if "--table" in sys.argv:
    print("| Feature | " + " | ".join(shells) + " |\n|---|" + "---|" * len(shells))
    for row in table: print("| " + " | ".join(row) + " |")
print("\n".join(problems) or f"{len(FEATURES)} features, {len(shells)} shells: level", file=sys.stderr)
sys.exit(1 if problems else 0)
