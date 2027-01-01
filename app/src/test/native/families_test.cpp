#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "dmcresource/decode_pipeline.h"
#include "dmcresource/dmc_resource.h"
#include "dmcresource/inspection_format.h"
#include "dmcresource/known_fields.h"
#include "dmcresource/native_module.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/spider/black_widow.h"
#include "dmcresource/spider/stage_actions.h"
#include "dmcresource/sound.h"

using namespace dmcresource;

namespace {

struct Writer {
    std::vector<std::uint8_t> bytes;
    void text(std::string_view t) { bytes.insert(bytes.end(), t.begin(), t.end()); }
    void u32(std::uint32_t v) { put(&v, 4); }
    void be32(std::uint32_t v) {
        for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<std::uint8_t>(v >> s));
    }
    void f32(float v) { put(&v, 4); }
    void zeros(std::size_t n) { bytes.insert(bytes.end(), n, 0U); }
    void put(const void* p, std::size_t n) {
        const auto* b = static_cast<const std::uint8_t*>(p);
        bytes.insert(bytes.end(), b, b + n);
    }
};

std::string expect(const std::vector<std::uint8_t>& bytes, Format format, std::string_view family,
                   std::string_view in_info) {
    const auto probe = dmcresource::probe("renamed.bin", bytes.data(), bytes.size());
    assert(probe.format == format);
    assert(std::string_view{format_name(format)} == family);
    const auto* module = NativeModuleRegistry::find(family);
    assert(module != nullptr && module->format == format && module->renderable == (format == Format::Lig2));
    const auto result = run_decode_pipeline("renamed.bin", bytes.data(), bytes.size());
    assert(result.accepted);
    // Files of numbers bring a drawing; texts get their card from the session.
    const bool numbers = format == Format::Dca || format == Format::FloatTable;
    assert(!numbers || result.image_preview.available());
    assert(result.renderable == (format == Format::Lig2));
    const auto info = format_inspection_tree(result.inspection);
    assert(info.find(in_info) != std::string::npos);
    return info;
}

}  // namespace

int main() {
    // LIG2: header 0x20, 48 records of 0x30.
    Writer lig;
    lig.text("LIG2");
    lig.zeros(0x1C);
    for (int r = 0; r < 48; ++r) {
        for (int w = 0; w < 12; ++w) lig.f32(0.25F * static_cast<float>(w));
    }
    expect(lig.bytes, Format::Lig2, "LIG2", "48 of 0x30");

    // DCA: header 0x10, records of 0x410.
    Writer dca;
    dca.text(std::string_view{"DCA\0", 4});
    dca.u32(2U << 16U);
    dca.zeros(8);
    for (int r = 0; r < 2; ++r) {
        const std::size_t at = dca.bytes.size();
        dca.zeros(0x410);
        const auto put = [&](std::size_t where, const auto& v) { std::memcpy(dca.bytes.data() + at + where, &v, sizeof v); };
        put(0x000U, 100.0F); put(0x00CU, 300.0F); put(0x188U, -50.0F);
        put(0x300U, 0.785398F); put(0x304U, 1.0F); put(0x384U, 0.5F);
        dca.bytes[at + 0x400U] = 2U;
        put(0x404U, 120);
    }
    {
        const auto info = expect(dca.bytes, Format::Dca, "DCA", "2 of 0x410");
        assert(info.find("120 frames (2.00 s)") != std::string::npos);
        const auto paths = known_fields::camera_paths(dca.bytes);
        assert(paths && paths->size() == 2U && (*paths)[1].eye.size() == 2U && (*paths)[1].eye[1][0] == 300.0F);
        assert((*paths)[0].target[0][2] == -50.0F && std::abs((*paths)[0].view_degrees[0] - 45.0F) < 0.01F);
        // More points than a record has room for, and a count past the end.
        auto wrong = dca.bytes;
        wrong[0x10U + 0x400U] = 33U;
        assert(!known_fields::camera_paths(wrong));
        wrong = dca.bytes;
        wrong[6U] = 3U;
        assert(!known_fields::camera_paths(wrong));
        assert(!run_decode_pipeline("renamed.bin", wrong.data(), wrong.size()).accepted);
    }

    // Stage text with directives; a plain sentence is not stage text.
    Writer txt;
    txt.text("// room\r\n#SET 1 BREAK\r\nDOOR 0 1 2\r\nNEXTROOM 101\r\n");
    expect(txt.bytes, Format::StageText, "TXT", "DOOR: 1");
    const std::string_view plain = "hello world\n";
    assert(probe("note.bin", reinterpret_cast<const std::uint8_t*>(plain.data()), plain.size()).format !=
           Format::StageText);

    // .index name list, with its PNST marker line.
    Writer index;
    index.text("PNST\r\nst100_000.scm\r\nst100_001.ptx\r\n");
    index.zeros(4);
    expect(index.bytes, Format::NameIndex, ".index", "slot 1: st100_001.ptx");

    // The SO "volume table" of dmc-rengine-cpp is the collision shape table
    // the Reader reads from the EXE: such bytes stay COLSHAPE.
    Writer volumes;
    for (int r = 0; r < 3; ++r) {
        const bool segment = r == 2;
        volumes.u32(segment ? 4U : 2U);
        volumes.zeros(12);
        volumes.f32(10.0F * r); volumes.f32(0.0F); volumes.f32(5.0F); volumes.f32(1.0F);
        if (segment) {
            volumes.f32(40.0F); volumes.f32(0.0F); volumes.f32(5.0F); volumes.f32(1.0F);
            volumes.f32(3.0F); volumes.zeros(12);
        } else {
            volumes.f32(4.0F); volumes.zeros(12);
            volumes.zeros(16);
        }
        volumes.zeros(16);
    }
    assert(probe("slot_0040.bin", volumes.bytes.data(), volumes.bytes.size()).format == Format::CollisionShapes);
    assert(NativeModuleRegistry::find("SO-VOLUMES") == nullptr && NativeModuleRegistry::find("SO-LINKS") == nullptr);
    assert(NativeModuleRegistry::find("SO-GRAPH") != nullptr);

    // dbsT: the word at +4 counts the 32-byte records.
    Writer tsb;
    tsb.text("dbsT");
    tsb.u32(2U); tsb.zeros(8);
    tsb.zeros(64);
    expect(tsb.bytes, Format::SoundTable, "dbsT", "+4 equals the record count");

    // ff&A: rows of four floats.
    Writer ff;
    ff.text("ff&A");
    ff.zeros(12);
    for (int r = 0; r < 56; ++r) { ff.f32(1.0F); ff.f32(2.0F); ff.f32(3.0F); ff.f32(4.0F); }
    {
        // "ff&A" is its first number, not a tag in front of the numbers.
        const auto info = expect(ff.bytes, Format::FloatTable, "ff&A", "224 from the first byte");
        assert(info.find("10.4 a frame  (+0x0)") != std::string::npos);
        assert(info.find("Turn to the target") != std::string::npos);
    }
    // The settings of the moves: Dante's 448 and Vergil's 168 are two lists.
    std::vector<std::uint8_t> moves(448U * 4U);
    std::fill_n(moves.begin(), 168U * 4U, std::uint8_t{1U});
    assert(known_fields::move_settings(moves).owner == "Vergil" && known_fields::move_settings({moves.data(), 672U}).owner == "Vergil");
    assert(known_fields::move_settings({moves.data(), 668U}).fields.empty());
    const auto vergil = known_fields::move_settings(moves);
    moves[0x700U - 1U] = 1U;
    assert(known_fields::move_settings(moves).owner == "Dante");
    const auto name_at = [](std::span<const known_fields::Field> fields, std::size_t at) {
        for (const auto& field : fields) if (field.at == at) return field.name;
        return std::string_view{};
    };
    // The step of Artemis is a setting of the player, not of the moves.
    assert(name_at(known_fields::player_settings(), 0x164U) == "Artemis: charge step");
    assert(name_at(known_fields::move_settings(moves).fields, 0x164U).empty());
    assert(name_at(known_fields::move_settings(moves).fields, 0x130U).starts_with("Ebony & Ivory"));
    assert(name_at(vergil.fields, 0x130U).starts_with("Judgement Cut"));
    // Every named place is inside its file, in order, and named once.
    const auto in_order = [](std::span<const known_fields::Field> fields, std::size_t end) {
        for (std::size_t i = 0; i < fields.size(); ++i) {
            if (fields[i].at >= end || fields[i].name.empty()) return false;
            if (i > 0U && fields[i].at <= fields[i - 1U].at) return false;
        }
        return true;
    };
    assert(in_order(known_fields::player_settings(), 224U * 4U) && in_order(known_fields::move_settings(moves).fields, moves.size()) &&
           in_order(vergil.fields, 672U));
    for (std::uint32_t kind = 1U; kind <= 15U; ++kind) {
        const auto effect = known_fields::screen_effect(kind);
        assert(!effect.name.empty() && effect.least > 0x10U && in_order(effect.fields, effect.least - 1U));
    }
    assert(known_fields::screen_effect(0U).name.empty() && known_fields::screen_effect(16U).name.empty());


    // HID: the tag at +4.
    Writer hid;
    hid.u32(0x20U);
    hid.text(std::string_view{"HID\0", 4});
    hid.u32(1U);
    for (const float f : {0.0F, 60.0F, 10.0F, 60.0F}) hid.f32(f);
    hid.bytes.insert(hid.bytes.end(), {2U, 0U, 1U, 0U});  // part 1 of two has keys
    hid.u32(1U);
    hid.bytes.insert(hid.bytes.end(), {24U, 0U, 2U, 0U});
    hid.u32(7U); hid.f32(-1.0F); hid.f32(0.0F);
    hid.bytes.insert(hid.bytes.end(), {0U, 0U, 0U, 0U, 0U, 30U, 0xFFU, 0xFFU});
    assert(expect(hid.bytes, Format::Hid, "HID", "yes, from 10 to 60").find("shown, hidden from 30") != std::string::npos);

    // SPUMAPDT.
    Writer spu;
    spu.text("SPUMAPDT");
    spu.u32(1U); spu.u32(0U);
    for (std::uint32_t r = 0U; r < 16U; ++r) spu.u32(r < 2U ? 0x1000U : 0U);
    expect(spu.bytes, Format::SpuMap, "SPUMAPDT", "4096 bytes at 0x6020");
    // A room that sets nothing up: only the end mark.
    Writer nothing;
    nothing.text("$\r\n"); nothing.zeros(13);
    assert(probe("slot", nothing.bytes.data(), nothing.bytes.size()).format == Format::StageText);

    // VAG: two chunks; the first decodes to a ramp and ends on its flag.
    Writer vag;
    const auto chunk = [&](std::string_view name, std::uint32_t rate) {
        vag.text("VAGp"); vag.be32(0x20U); vag.be32(0U); vag.be32(48U); vag.be32(rate);
        vag.zeros(12);
        std::string padded{name};
        padded.resize(16, '\0');
        vag.text(padded);
        vag.zeros(16);                                    // frame 0: silence
        vag.bytes.push_back(0x00U); vag.bytes.push_back(0U);  // frame 1: shift 0, filter 0
        for (int i = 0; i < 14; ++i) vag.bytes.push_back(0x77U);
        vag.bytes.push_back(0x00U); vag.bytes.push_back(1U);  // frame 2: end flag
        vag.zeros(14);
    };
    chunk("voice", 22050U);
    chunk("other", 11025U);
    {
        const std::span<const std::uint8_t> data{vag.bytes};
        const auto chunks = sound::read_vag(data);
        assert(chunks.size() == 2U && chunks[0].name == "voice" && chunks[1].sample_rate == 11025U);
        const auto samples = sound::decode_vag(data, chunks[0]);
        assert(samples.size() == 84U);
        assert(samples[0] == 0 && samples[28] == 7 * 4096);
    }
    expect(vag.bytes, Format::Vag, "VAG", "22050 Hz");
    {
        // The session keeps the sound and decodes it on demand for playback.
        auto session = open_session("voice.vag", vag.bytes.data(), vag.bytes.size());
        assert(session && session_sound_count(session.get()) == 2U);
        assert(session_sound_rate(session.get(), 1U) == 11025U);
        assert(session_sound_title(session.get(), 0U).find("voice") != std::string::npos);
        assert(session_sound_samples(session.get(), 0U).size() == 84U);
        assert(session_sound_samples(session.get(), 5U).empty());
        auto silent = open_session("lig.lig", lig.bytes.data(), lig.bytes.size());
        assert(silent && session_sound_count(silent.get()) == 0U);
        // Black Widow offers playback; the Spider actions name and decode.
        namespace widow = dmcresource::spider::black_widow;
        namespace act = dmcresource::spider::actions;
        assert(widow::has_state(black_widow_state(session.get()), widow::StateFlag::CanPlaySound));
        assert(!widow::has_state(black_widow_state(silent.get()), widow::StateFlag::CanPlaySound));
        const auto menu = act::sound_menu(session.get());
        assert(menu.items.size() == 2U && menu.items[1].id == 1 && menu.items[0].label.find("voice") != std::string::npos);
        const auto pcm = act::sound_pcm(session.get(), 0);
        assert(pcm.sample_rate == 22050U && pcm.samples.size() == 84U && pcm.message.find("voice") != std::string::npos);
        assert(act::sound_pcm(session.get(), 9).samples.empty());
    }
    {
        const auto result = run_decode_pipeline("voice.vag", vag.bytes.data(), vag.bytes.size());
        assert(result.image_preview.available());
    }
    return 0;
}
