// Cutscene reader (demo.h, demo_session.h) on synthetic bytes: the .cam
// channels and their Hermite / linear keys, clip timing with its time scale,
// the archive layout (script, clip texts, name list / container pairs), the
// cutscene camera over the timeline and the viewer camera it becomes.
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <memory>
#include <span>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "dmcresource/demo.h"
#include "dmcresource/demo_session.h"
#include "dmcresource/spider/film_sound.h"
#include "dmcresource/messages.h"
#include "dmcresource/motion/motion_player.h"
#include "dmcresource/dmc_resource.h"
#include "dmcresource/native_module.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/sound.h"
#include "demo_tone_ogg.h"

using namespace dmcresource;

namespace {

using Bytes = std::vector<std::uint8_t>;

void put32(Bytes& b, std::size_t at, std::uint32_t v) { std::memcpy(b.data() + at, &v, 4U); }
void putf(Bytes& b, std::size_t at, float v) { std::memcpy(b.data() + at, &v, 4U); }
void push32(Bytes& b, std::uint32_t v) {
    b.resize(b.size() + 4U);
    put32(b, b.size() - 4U, v);
}
void pushf(Bytes& b, float v) {
    b.resize(b.size() + 4U);
    putf(b, b.size() - 4U, v);
}

bool near(float a, float b, float eps = 1.0e-3F) { return std::fabs(a - b) <= eps; }

// A camera over frames [start, end]: eye x Hermite (0 -> 100 with zero
// slopes), fov linear (40 -> 20), everything else from the base values.
Bytes make_cam(float start, float end, std::uint32_t first_key, std::uint32_t last_key) {
    Bytes b(0x60U, 0U);
    put32(b, 0x00U, 0x60U);
    std::memcpy(b.data() + 4U, "CAM\0", 4U);
    put32(b, 0x08U, (1U << 6U) | (1U << 12U));
    for (const auto [at, v] : {std::pair{0x10U, start}, {0x14U, end}, {0x18U, start}, {0x1CU, end}}) putf(b, at, v);
    const float base[14] = {10, 0, 0, 0, 0, 0, 5, 50, 7, 5, 50, 200, 45, 0};
    for (std::size_t i = 0; i < 14; ++i) putf(b, 0x20U + i * 4U, base[i]);
    push32(b, 2U);  // tracks
    // eye x: Hermite keys (frame | 0x8000, value, in, out)
    b.push_back(8U + 2U * 16U); b.push_back(0U); b.push_back(2U); b.push_back(0U);
    push32(b, 0xFFAA0001U);  // kind 1 (upper bytes are noise in the retail files)
    push32(b, first_key | 0x8000U); pushf(b, 0.0F); pushf(b, 0.0F); pushf(b, 0.0F);
    push32(b, last_key | 0x8000U); pushf(b, 100.0F); pushf(b, 0.0F); pushf(b, 0.0F);
    // fov: linear keys (frame, value)
    b.push_back(8U + 2U * 8U); b.push_back(0U); b.push_back(2U); b.push_back(0U);
    push32(b, 0U);
    push32(b, first_key); pushf(b, 40.0F);
    push32(b, last_key); pushf(b, 20.0F);
    return b;
}

Bytes text(std::string_view s) { return Bytes(s.begin(), s.end()); }

// PAC of slots, 16-byte aligned.
Bytes pac(const std::vector<Bytes>& slots) {
    const auto align = [](std::size_t v) { return (v + 15U) & ~std::size_t{15U}; };
    Bytes out(align(8U + slots.size() * 4U), 0U);
    std::memcpy(out.data(), "PAC\0", 4U);
    put32(out, 4U, static_cast<std::uint32_t>(slots.size()));
    for (std::size_t i = 0; i < slots.size(); ++i) {
        put32(out, 8U + i * 4U, static_cast<std::uint32_t>(out.size()));
        out.insert(out.end(), slots[i].begin(), slots[i].end());
        out.resize(align(out.size()), 0U);
    }
    return out;
}

}  // namespace

int main() {
    // ---- .cam ----
    const auto cam_bytes = make_cam(100.0F, 200.0F, 100U, 200U);
    assert(demo::looks_like_cam(cam_bytes));
    const auto cam = demo::parse_cam(cam_bytes);
    assert(cam && cam->tracks.size() == 2U && cam->start == 100.0F && cam->end == 200.0F);
    assert(cam->tracks[0].channel == demo::CamChannel::EyeX && cam->tracks[0].hermite);
    assert(cam->tracks[1].channel == demo::CamChannel::Fov && !cam->tracks[1].hermite);
    assert(cam->tracks[0].keys[0].frame == 100.0F);  // the 0x8000 flag is not part of the frame
    // Hermite with zero slopes: half way is half the value; the group
    // translate (10, 0, 0) moves eye and target.
    auto pose = demo::evaluate(*cam, 150.0F);
    assert(near(pose.eye.x, 10.0F + 50.0F) && near(pose.eye.y, 50.0F) && near(pose.eye.z, 7.0F));
    assert(near(pose.target.x, 15.0F) && near(pose.target.z, 200.0F));
    assert(near(pose.fov_degrees, 30.0F));
    // Ease: a quarter of the way is below a quarter of the value.
    assert(demo::evaluate(*cam, 125.0F).eye.x < 10.0F + 25.0F);
    // Held before the first and after the last key.
    assert(near(demo::evaluate(*cam, 0.0F).eye.x, 10.0F) && near(demo::evaluate(*cam, 999.0F).eye.x, 110.0F));
    // A negative range start: stored frames count from it.
    const auto early = demo::parse_cam(make_cam(-70.0F, 30.0F, 0U, 100U));
    assert(early && early->tracks[0].keys.front().frame == -70.0F && early->tracks[0].keys.back().frame == 30.0F);
    // The stage configuration's CAM member (tag at +0) is something else.
    Bytes stage_cam(64U, 0U);
    std::memcpy(stage_cam.data(), "CAM\0", 4U);
    assert(!demo::looks_like_cam(stage_cam));

    // ---- .hid: flagged objects and their states ----
    {
        Bytes hid(0x20U, 0U);
        put32(hid, 0x00U, 0x20U);
        std::memcpy(hid.data() + 4U, "HID\0", 4U);
        putf(hid, 0x0CU, 250.0F);
        putf(hid, 0x10U, 432.0F);
        hid[0x1CU] = 3U;          // three objects
        hid[0x1DU] = 1U;          // object 0 has a track
        hid[0x1FU] = 1U;          // object 2 has a track
        push32(hid, 2U);
        for (const float state : {-1.0F, 0.0F}) {
            hid.push_back(20U); hid.push_back(0U); hid.push_back(1U); hid.push_back(0U);
            push32(hid, 7U);
            pushf(hid, state);
            pushf(hid, 1.0F);
            hid.push_back(0x00U); hid.push_back(0xFAU); hid.push_back(0U); hid.push_back(0U);  // frame 250 (big-endian)
        }
        const auto parsed = demo::parse_hid(hid);
        assert(parsed && parsed->start == 250.0F && parsed->objects.size() == 2U);
        assert(parsed->objects[0].object == 0U && parsed->objects[0].shown);
        assert(parsed->objects[1].object == 2U && !parsed->objects[1].shown);
        // Keys quantize a value between the track's floats (-2 .. 2: 0xbfff
        // is +1, hidden; 0x3fff is -1, shown) and hold until the next one.
        Bytes keyed(0x20U, 0U);
        put32(keyed, 0x00U, 0x20U);
        std::memcpy(keyed.data() + 4U, "HID\0", 4U);
        putf(keyed, 0x0CU, 0.0F);
        putf(keyed, 0x10U, 300.0F);
        keyed[0x1CU] = 1U;
        keyed[0x1DU] = 1U;
        push32(keyed, 1U);
        keyed.push_back(28U); keyed.push_back(0U); keyed.push_back(3U); keyed.push_back(0U);
        push32(keyed, 7U);
        pushf(keyed, -2.0F);
        pushf(keyed, 2.0F);
        for (const auto [frame, value] : {std::pair{0U, 0xBFFFU}, std::pair{56U, 0x3FFFU}, std::pair{275U, 0xBFFFU}}) {
            keyed.push_back(static_cast<std::uint8_t>(frame >> 8U)); keyed.push_back(static_cast<std::uint8_t>(frame));
            keyed.push_back(static_cast<std::uint8_t>(value >> 8U)); keyed.push_back(static_cast<std::uint8_t>(value));
        }
        const auto steps = demo::parse_hid(keyed);
        assert(steps && steps->objects.size() == 1U && steps->objects[0].keys.size() == 3U);
        const auto& object = steps->objects[0];
        assert(!object.shown && !object.shown_at(55.0F) && object.shown_at(56.0F) && object.shown_at(200.0F) &&
               !object.shown_at(275.0F) && !object.shown_at(1000.0F));
        Bytes not_hid(0x20U, 0U);
        assert(!demo::parse_hid(not_hid));
    }

    // ---- clips ----
    const std::string camera_set =
        "; camera clips\r\n# Clip\r\nSetFrame\t0.000000\r\nSkipFrame\t0.000000\r\nCutFrame\t0.000000\r\n"
        "ClipScale\t1.000000\r\nLife\t100.000000\r\nCamera\tcm1.cam\r\n# End\r\n"
        "# Clip\r\nSetFrame\t150.000000\r\nSkipFrame\t0.000000\r\nCutFrame\t0.000000\r\n"
        "ClipScale\t2.000000\r\nLife\t50.000000\r\nCamera\tcm1.cam\r\n# End\r\n# End\r\n";
    assert(demo::looks_like_clips(camera_set));
    const auto clips = demo::parse_clips(camera_set);
    assert(clips.size() == 2U && clips[1].clip_scale == 2.0F && clips[1].end_frame() == 250.0F);
    assert(clips[1].covers(200.0F) && !clips[1].covers(250.0F) && near(clips[1].local_frame(200.0F), 25.0F));
    assert(clips[0].value("Camera") == "cm1.cam" && clips[0].value("Nothing").empty());

    // ---- the archive ----
    const std::string script =
        "; (# = section)\r\n\r\n# Load\r\nCamera\t\tm99_t00_CameraLoad.txt\r\n\r\n# Set\r\n"
        "Camera\t\tm99_t00_CameraSet.txt\r\nModel\t00\tm99_t00_Model00Set.txt\r\nSound\t\tm99_t00_SoundSet.txt\r\n"
        "PadVibe\t\tm99_t00_PadVibeSet.txt\r\nFade\t\tm99_t00_FadeSet.txt\r\nScrEfc\t\tm99_t00_ScrEfcSet.txt\r\n"
        "Message\t\tm99_t00_MessageSet.txt\r\n# End\r\n";
    // A fade out to black (alpha 128: opaque) from 200 over 60 frames.
    const std::string fade_set =
        "# Clip\r\nSetFrame\t200.000000\r\nSkipFrame\t0.000000\r\nCutFrame\t0.000000\r\nClipScale\t1.000000\r\n"
        "FadeType\tO\r\nDistRGBA\t0 0 0 128\r\nLife\t60\r\n# End\r\n# End\r\n";
    const std::string sound_set =
        "# Clip\r\nSetFrame\t30.000000\r\nSkipFrame\t0.000000\r\nCutFrame\t0.000000\r\nClipScale\t1.000000\r\n"
        "No\t2\r\n# End\r\n# End\r\n";
    // Pad vibration past the picture: it belongs to the movie after it.
    const std::string vibe_set =
        "# Clip\r\nSetFrame\t900.000000\r\nSkipFrame\t0.000000\r\nCutFrame\t0.000000\r\nClipScale\t1.000000\r\n"
        "Life\t10\r\nLMotorSt\t200\r\nLMotorEd\t0\r\nSMotorSt\t0\r\nSMotorEd\t0\r\n# End\r\n# End\r\n";
    // Message 7 from frame 150.
    const std::string message_set =
        "# Clip\r\nSetFrame\t150.000000\r\nSkipFrame\t0.000000\r\nCutFrame\t0.000000\r\nClipScale\t1.000000\r\n"
        "Life\t0\r\nNo\t7\r\n# End\r\n# End\r\n";
    // Depth fog (GFG) over the first 100 frames: clear at 100, orange
    // 0x8050b4ff (bytes R G B A) at half strength (64 of 0x80) at 1100.
    const std::string screen_set =
        "# Clip\r\nSetFrame\t0.000000\r\nSkipFrame\t0.000000\r\nCutFrame\t0.000000\r\nClipScale\t1.000000\r\n"
        "Life\t100\r\nId\tGFG\r\nParam\r\nType\t0\r\nStartZ\t100.0\r\nEndZ\t1100.0\r\n"
        "MinColor\t-2147483648\r\nMinAlpha\t0\r\nMaxColor\t-2142194433\r\nMaxAlpha\t64\r\n# End\r\n# End\r\n";
    const auto archive = pac({text(script),
                              text("m99_t00_CameraSet.txt\r\nm99_t00_Model00Set.txt\r\nm99_t00_SoundSet.txt\r\n"
                                   "m99_t00_PadVibeSet.txt\r\nm99_t00_FadeSet.txt\r\nm99_t00_ScrEfcSet.txt\r\n"
                                   "m99_t00_MessageSet.txt\r\n# End\r\n"),
                              pac({text(camera_set), text("# End\r\n"), text(sound_set), text(vibe_set), text(fade_set),
                                   text(screen_set), text(message_set)}),
                              text(";skipped.scm\r\ncm1.cam\r\n# End\r\n"), pac({cam_bytes})});
    assert(demo::looks_like_demo(archive));
    const auto doc = demo::parse_demo(archive);
    assert(doc && doc->name == "m99_t00" && doc->lists.size() == 7U);
    assert(doc->list("Camera") != nullptr && doc->list("Camera")->clips.size() == 2U);
    assert(doc->list("Model", 0) != nullptr && doc->list("Model", 0)->clips.empty());
    assert(doc->members.size() == 1U && doc->members[0].name == "cm1.cam" && doc->camera("cm1.cam") != nullptr);
    assert(doc->skipped.size() == 1U && doc->skipped[0] == "skipped.scm");
    // The picture ends with its last camera or fade; the pad vibration runs on.
    assert(doc->end_frame == 260.0F && doc->timeline_end_frame == 910.0F);
    // The camera: inside the first clip (its own frames from the range start),
    // held after it, then the second clip at half speed.
    auto shot = demo::camera_at(*doc, 50.0F);
    assert(shot && shot->clip == 0 && near(shot->local_frame, 150.0F) && near(shot->pose.eye.x, 60.0F));
    shot = demo::camera_at(*doc, 120.0F);
    assert(shot && shot->clip == 0 && near(shot->local_frame, 200.0F));
    shot = demo::camera_at(*doc, 200.0F);
    assert(shot && shot->clip == 1 && near(shot->local_frame, 125.0F));

    // ---- identity ----
    assert(probe("m99_t00.pac", archive.data(), archive.size()).format == Format::Demo);
    assert(probe("x.bin", cam_bytes.data(), cam_bytes.size()).format == Format::DemoCamera);
    assert(probe("x.txt", reinterpret_cast<const std::uint8_t*>(camera_set.data()), camera_set.size()).format ==
           Format::DemoClips);
    for (const char* family : {"DEMO", "DEMO-CAM", "CLIPS"}) assert(NativeModuleRegistry::find(family) != nullptr);
    const auto info = run_decode_pipeline("cm1.cam", cam_bytes.data(), cam_bytes.size());
    assert(info.accepted && info.image_preview.width > 0 && info.inspection.root.children.size() == 3U);

    // ---- the viewer camera of a shot ----
    demo::CameraPose look;
    look.eye = {0.0F, 0.0F, 0.0F};
    look.target = {0.0F, 0.0F, 10.0F};
    look.fov_degrees = 2.0F * 0.5F * 180.0F / 3.14159265F;  // the viewer's own framing
    auto view = demo::view_of(look);
    assert(near(view.yaw, 0.0F) && near(view.pitch, 0.0F) && near(view.zoom, 1.0F));
    look.target = {10.0F, 10.0F, 0.0F};
    look.fov_degrees = 30.0F;
    view = demo::view_of(look);
    assert(near(view.yaw, 1.5707963F) && near(view.pitch, 0.7853982F) && view.zoom > 1.0F);

    // ---- the archive's own texts: the script and a name list ----
    {
        const std::string script = "; (# = section)\r\n\r\n# Load\r\nCamera\t\tm99_t00_CameraLoad.txt\r\n\r\n"
                                   "# Set\r\nCamera\t\tm99_t00_CameraSet.txt\r\n\r\n# End\r\n";
        assert(demo::looks_like_script(script + std::string(8, '\0')));
        assert(!demo::looks_like_script("# Load\r\n# Set\r\n"));  // no comment first
        const std::string names = "m99_t00_PadVibeSet.txt\r\nm99_t00_MessageSet.txt\r\n# End\r\n";
        assert(demo::looks_like_name_list(names + std::string(9, '\0')));
        const auto listed = demo::list_names(names);
        assert(listed.size() == 2U && listed[0] == "m99_t00_PadVibeSet.txt" && listed[1] == "m99_t00_MessageSet.txt");
        assert(!demo::looks_like_name_list("m99_t00_PadVibeSet.txt\r\n"));        // no # End
        assert(!demo::looks_like_name_list("Camera m99.txt\r\n# End\r\n"));     // a blank in a name
        assert(!demo::looks_like_name_list("# End\r\n"));                          // no names
        assert(!demo::looks_like_name_list(script));
        assert(demo::looks_like_effect_list("G 105\r\nG 3\r\nP 228\r\nA 34\r\n# End\r\n"));
        assert(!demo::looks_like_effect_list(names) && !demo::looks_like_name_list("G 105\r\n# End\r\n"));
    }

    // ---- opened: no models, no stage, but pad vibration -> a movie's track,
    // the timeline its movie plays on ----
    auto opened = open_session("m99_t00.pac", archive.data(), archive.size());
    assert(opened && demo::is_demo(opened.get()) && opened->probe.format == Format::Demo && opened->renderable);
    // The DEMO document root has no source span (it describes the cutscene),
    // but the archive children keep PAC-relative spans. Provenance must carry
    // the whole archive length so those direct slices stay mapped; derived
    // children such as the timeline must still have no span.
    assert(opened->child_source_root.has_value());
    assert(opened->child_source_root->size == archive.size());
    for (const auto& child : opened->children) {
        if (child.source_span.size == 0U) continue;
        assert(child.source_span.offset <= opened->child_source_root->size);
        assert(child.source_span.size <= opened->child_source_root->size - child.source_span.offset);
    }
    for (const auto& child : opened->children)
        if (child.id == "timeline") assert(child.source_span.size == 0U && child.source_span.offset == 0U);
    // Its archive's files, one step away: the same children as a gallery,
    // nothing drawn.
    {
        const auto files = open_files_view(opened.get());
        assert(files && !files->renderable && files->children.size() == opened->children.size());
        assert(!open_files_view(nullptr));
    }
    // The fog of the GFG clip while it runs; the pad vibration eased over
    // its clip (200 to 0 over 10 frames).
    assert(motion::load_library_motion(opened.get(), 0).ok);
    assert(motion::apply_motion_frame(opened.get(), 50.0F));
    {
        const auto fog = demo::fog(*opened);
        assert(fog && fog->enabled && fog->start == 100.0F && fog->end == 1100.0F && fog->near_alpha == 0.0F &&
               near(fog->far_alpha, 0.5F) && fog->far_colour[0] == 0xFFU && fog->far_colour[1] == 0xB4U &&
               fog->far_colour[2] == 0x50U);
    }
    assert(motion::apply_motion_frame(opened.get(), 150.0F) && !demo::fog(*opened));
    assert(demo::vibration(*opened, 899.0F) == 0 && demo::vibration(*opened, 905.0F) == 100 &&
           demo::vibration(*opened, 910.0F) == 0);
    // ---- subtitles: a message table (messages.h) ----
    {
        // Comments in Shift-JIS, a Windows-1252 e acute, two lines, a page
        // cleared after 20 frames and a 10-frame gap, a jump, typed text.
        const std::string table_text =
            "# NotRegistered\r\n; \x83\x81\x83\x62\r\n"
            "# Msg 00007\r\n\t\"<PS 100 421><IT 0><SZ 24>\"\r\n\t\"D\xe9sol\xe9,<BR>second line<WT 20><CL>\"\r\n"
            "\t\"<WT 10><PS 200 430>page two<WT 30>\"\r\n\t\"<JP 8><FO 0>\"\r\n# End\r\n"
            "# Msg 00008\r\n\t\"<IT 2><FC 128 64 0>abc<WT 5><NE>\"\r\n# End\r\n# AllEnd\r\n";
        const std::span<const std::uint8_t> table_bytes{reinterpret_cast<const std::uint8_t*>(table_text.data()),
                                                        table_text.size()};
        assert(messages::looks_like_table(table_bytes));
        const auto table = messages::parse_table("m99_t00_msg_eng.txt", table_bytes);
        assert(table && table->language == "eng" && table->messages.size() == 2U);
        const auto& m7 = table->messages.at(7);
        auto shown = messages::shown_at(m7, 5.0F);
        assert(shown && shown->lines.size() == 2U && shown->lines[0] == "D\xC3\xA9sol\xC3\xA9," &&
               shown->lines[1] == "second line" && shown->x == 100.0F && shown->size == 24.0F);
        assert(!messages::shown_at(m7, 25.0F));                                   // the gap
        shown = messages::shown_at(m7, 31.0F);
        assert(shown && shown->lines.size() == 1U && shown->lines[0] == "page two" && shown->x == 200.0F);
        // Message 8 follows at 60: typed two frames a letter, then held (NE).
        shown = messages::shown_at(m7, 62.5F);
        assert(shown && shown->lines[0] == "ab" && shown->front[1] == 64U);
        assert(messages::shown_at(m7, 1000.0F) && messages::shown_at(m7, 1000.0F)->lines[0] == "abc");
        assert(!messages::shown_at(table->messages.at(8), -1.0F));
        const auto look = messages::layout(*messages::shown_at(m7, 5.0F));
        assert(near(look.centre_x, 0.5F) && near(look.top, 421.0F / 480.0F) && look.front[0] == 255U && look.back[0] == 0U);
        assert(messages::layout(*shown).front[1] == 127U);
        assert(!messages::parse_table("x.txt", std::span<const std::uint8_t>{cam_bytes}));

        // On the cutscene: message 7 from its clip at 150, nothing before.
        std::string line;
        assert(demo::attach_subtitles(opened.get(), "m99_t00_msg_eng.txt", table_bytes, &line));
        assert(line == "Subtitles (eng): 1 of 1 messages of this cutscene");
        assert(motion::apply_motion_frame(opened.get(), 149.0F) && !demo::subtitle(*opened));
        assert(motion::apply_motion_frame(opened.get(), 155.0F));
        const auto on = demo::subtitle(*opened);
        assert(on && on->lines.size() == 2U && on->lines[1] == "second line");
    }
    // The fade: none before it, half way through it, black after it.
    assert(motion::load_library_motion(opened.get(), 0).ok);
    assert(motion::apply_motion_frame(opened.get(), 100.0F) && demo::fade_at(*opened).amount == 0.0F);
    assert(motion::apply_motion_frame(opened.get(), 230.0F) && near(demo::fade_at(*opened).amount, 0.5F));
    assert(motion::apply_motion_frame(opened.get(), 600.0F) && near(demo::fade_at(*opened).amount, 1.0F));
    {
        RgbaImage grey;
        grey.width = grey.height = 1;
        grey.pixels = {200U, 100U, 50U, 255U};
        (void)motion::apply_motion_frame(opened.get(), 230.0F);
        demo::apply_fade(*opened, &grey);
        assert(grey.pixels[0] == 100U && grey.pixels[1] == 50U && grey.pixels[2] == 25U && grey.pixels[3] == 255U);
    }
    // ---- Ogg Vorbis ----
    const std::span<const std::uint8_t> tone{kToneOgg, sizeof kToneOgg};
    assert(sound::looks_like_ogg(tone) && !sound::looks_like_ogg(archive));
    const auto pcm = sound::decode_ogg(tone);
    assert(pcm && pcm->sample_rate == 8000U && pcm->channels == 1U);
    assert(pcm->frames() > 3500U && pcm->frames() < 4500U);
    std::int32_t peak = 0;
    for (const auto v : pcm->samples) peak = std::max<std::int32_t>(peak, std::abs(static_cast<std::int32_t>(v)));
    assert(peak > 2000);  // the generator's sine is at 1/8 of full scale
    assert(probe("x.bin", kToneOgg, sizeof kToneOgg).format == Format::Ogg);

    // ---- the cutscene's sound: from its Sound clip's frame, silent before,
    // nothing past the picture's end ----
    {
        Session scene;
        scene.demo = std::make_shared<demo::Player>();
        scene.demo->doc = *doc;
        std::string line;
        assert(demo::attach_audio(&scene, "tone.ogg", tone, &line));
        assert(line.find("frame 30") != std::string::npos && line.find("stream 2") != std::string::npos);
        const auto format = demo::audio_format(&scene);
        assert(format && format->sample_rate == 8000U && format->channels == 1U);
        assert(demo::audio_position(&scene, 30.0F) == 4000);
        const auto before = demo::audio_read(&scene, 0, 1000);
        assert(before.size() == 1000U && std::all_of(before.begin(), before.end(), [](std::int16_t v) { return v == 0; }));
        const auto playing = demo::audio_read(&scene, 4000, 1000);
        assert(playing.size() == 1000U && std::any_of(playing.begin(), playing.end(), [](std::int16_t v) { return v != 0; }));
        const auto end = demo::audio_position(&scene, 260.0F);
        assert(demo::audio_read(&scene, end, 100).empty() && demo::audio_read(&scene, end - 10, 100).size() == 10U);
        {   // The same sound in a film: 48 kHz stereo, in step with the picture.
            spider::FilmSound film;
            const auto loud = [](const std::vector<std::int16_t>& pcm) { return std::ranges::count_if(pcm, [](std::int16_t v) { return v != 0; }); };
            std::vector<std::int16_t> out(1600), whole;
            film.read(&scene, 30.0F, false, out);
            assert(loud(out) == 0);  // it stands still
            for (int i = 0; i < 30; ++i) {
                film.read(&scene, 30.0F + static_cast<float>(i), true, out);
                whole.insert(whole.end(), out.begin(), out.end());
            }
            const auto source = demo::audio_read(&scene, demo::audio_position(&scene, 30.0F), 4100);
            const double step = static_cast<double>(format->sample_rate) / spider::FilmSound::rate;
            for (std::size_t i = 0; i < whole.size() / 2U; ++i) {  // no seam between the shares
                const double at = static_cast<double>(i) * step;
                const auto k = static_cast<std::size_t>(at);
                const double a = source[k * format->channels], b = source[(k + 1U) * format->channels];
                assert(std::abs(whole[i * 2U] - (a + (b - a) * (at - static_cast<double>(k)))) <= 1.0);
            }
            assert(loud(whole) > 1000);
            // Another place of the scene: the sound goes there at once.
            film.read(&scene, 90.0F, true, out);
            const auto there = demo::audio_read(&scene, demo::audio_position(&scene, 90.0F), 1);
            assert(out[0] == there[0]);
            // A sound of its own over nothing, at another rate, to its end.
            const std::vector<std::int16_t> steady(2400, 1000);
            film.play(steady, 24000);
            film.read(nullptr, 0.0F, true, out);
            assert(out[0] == 1000 && out[1599] == 1000);
            for (int i = 0; i < 6; ++i) film.read(nullptr, 0.0F, true, out);
            assert(loud(out) == 0);
        }
        assert(!demo::attach_audio(&scene, "camera.cam", cam_bytes, &line));
    }
    return 0;
}
