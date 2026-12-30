// The effects an enemy's actions start, the parts that move by files of their
// own, and the scripts whose resource table comes first. Tables only: no game
// data.
#include "dmcresource/effect_bank.h"
#include "dmcresource/motion/action_effects.h"
#include "dmcresource/motion/motion_player.h"
#include "dmcresource/motion/motion_script.h"
#include "dmcresource/motion/own_motions.h"
#include "dmcresource/spider/stage_actions.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace {

void put(std::vector<std::uint8_t>& out, std::size_t at, unsigned value) {
    if (out.size() < at + 2U) out.resize(at + 2U);
    out[at] = static_cast<std::uint8_t>(value);
    out[at + 1U] = static_cast<std::uint8_t>(value >> 8U);
}

// Two actions, the motion resources before the scripts: a header of three
// offsets, the last 0xFFFF; each table one bank of offsets ended by 0xFFFF.
std::vector<std::uint8_t> resources_first() {
    std::vector<std::uint8_t> b(96U);
    put(b, 0U, 40U);      // scripts
    put(b, 2U, 6U);       // resources
    put(b, 4U, 0xFFFFU);
    put(b, 6U, 4U); put(b, 8U, 0xFFFFU);                         // bank 0
    put(b, 10U, 6U); put(b, 12U, 14U); put(b, 14U, 0xFFFFU);     // two records
    b[16U] = 1U; b[19U] = 1U; put(b, 22U, 3U);                   // one motion, looping, id 3
    b[24U] = 1U; put(b, 30U, 104U);                              // one motion, once, id 104
    put(b, 40U, 4U); put(b, 42U, 0xFFFFU);
    put(b, 44U, 6U); put(b, 46U, 20U); put(b, 48U, 0xFFFFU);
    const auto script = [&b](std::size_t at, std::uint8_t action) {
        b[at] = 1U; b[at + 2U] = 0U; b[at + 5U] = action;        // play (bank 0, action)
        b[at + 6U] = 0U; put(b, at + 8U, 0x7FFFU);               // to the motion's end
    };
    script(50U, 0U);
    script(64U, 1U);
    return b;
}

}  // namespace

int main() {
    using namespace dmcresource;
    using namespace dmcresource::motion;

    // ---- the table ----
    const auto rows = action_effects();
    const auto offsets = action_effect_offsets();
    assert(rows.size() > 100U && !offsets.empty());
    std::set<std::string_view> closed;
    std::string_view stem;
    for (const auto& row : rows) {
        if (row.stem != stem) {  // the rows of one archive lie together
            assert(closed.insert(row.stem).second);
            stem = row.stem;
        }
        assert(row.owner.starts_with(row.stem.starts_with("pl") ? "C" : "CEm"));
        assert(row.file.empty() || (row.stem.starts_with("pl") && row.file.starts_with("plwp_")));
        assert(row.kind == 'V' || row.kind == 'E' || row.kind == 'G' || row.kind == 'P');
        assert(row.mode <= 3U && row.offset < static_cast<int>(offsets.size()));
        assert(row.choices != 1U && (row.choices == 0U ? row.choice == 0U : row.choice < row.choices));
        assert(row.every == 0U ? row.until == 0U : row.until >= row.frame);
        assert(!(row.kind == 'E' && row.id == 272U));  // the shadow is not an action's effect
    }
    for (const auto& o : offsets) for (const float v : o) assert(std::isfinite(v));
    // Lady's pistols: a flash at each of the shots of one action, turned and
    // moved to the barrel by what her class puts before the gun's own matrix.
    std::set<unsigned> flashes;
    for (const auto& row : action_effects_of("em034.pac")) {
        if (row.script_slot != 12U || row.bank != 3U || row.action != 13U || row.kind != 'V' || row.id != 464U) continue;
        assert(row.part_slot == 21U && row.joint == 0U && !row.follows && row.offset >= 0);
        const auto& o = offsets[static_cast<std::size_t>(row.offset)];
        assert(std::fabs(o[2] - 1.0F) < 0.01F && std::fabs(o[6] + 1.0F) < 0.01F && o[9] < -31.0F && o[9] > -32.0F);
        flashes.insert(row.frame);
    }
    assert(flashes.size() == 3U);

    // ---- what flies ----
    const auto shots = shot_effects();
    const auto keys = shot_keys();
    assert(shots.size() > 100U);
    std::size_t used = 0U;
    bool bullet = false;
    for (const auto& shot : shots) {
        assert(shot.owner.starts_with("CEm") && shot.count > 0U && shot.first + shot.count <= keys.size());
        used += shot.count;
        const auto way = keys.subspan(shot.first, shot.count);
        assert(way.front().tick == 0 && static_cast<unsigned>(way.back().tick) == shot.length);
        for (std::size_t i = 1U; i < way.size(); ++i) assert(way[i].tick > way[i - 1U].tick);
        assert(shot_place(shot, -1.0F) == way.front().at && shot_place(shot, 1.0e6F) == way.back().at);
        for (const float v : shot.turn) assert(std::isfinite(v));
        if (shot.stem == "em034" && shot.kind == 'V' && shot.id == 463U && shot.length > 20U) {
            // Lady's bullet flies ahead of her, 35 units a tick.
            const auto from = shot_place(shot, 0.0F), to = shot_place(shot, 10.0F);
            const float d = std::hypot(to[0] - from[0], to[1] - from[1], to[2] - from[2]);
            assert(d > 330.0F && d < 370.0F);
            bullet = bullet || to[2] - from[2] > 300.0F;
        }
    }
    assert(used == keys.size() && bullet);
    // Dante in any of his coats; the pistols' flash sits at the hands.
    const auto dante = action_effects_of("pl000.pac");
    assert(!dante.empty() && action_effects_of("PL013.PAC").data() == dante.data());
    assert(action_effects_of("pl021.pac").data() == action_effects_of("pl023.pac").data());
    assert(action_effects_of("pl002.pac").empty());
    bool flash = false;
    for (const auto& row : dante) flash = flash || (row.bank == 8U && row.kind == 'V' && row.id == 34U && row.joint == 9U);
    assert(flash);
    // Vergil's draw: one of several slashes at frame 39, on the root of model 1.
    const auto vergil = action_effects_of("GData/EM035.PAC");
    std::set<unsigned> slashes;
    std::size_t choices = 0U;
    for (const auto& row : vergil) {
        if (row.script_slot != 11U || row.bank != 3U || row.action != 4U) continue;
        assert(row.frame == 39U && row.kind == 'V' && row.id >= 764U);
        assert(row.part_slot == 1U && row.joint == 0U && row.follows && row.choices >= 2U);
        assert(slashes.insert(row.choice).second);
        choices = row.choices;
    }
    assert(slashes.size() >= 2U && slashes.size() <= choices);
    assert(!action_effects_match(nullptr));

    // ---- parts with motions of their own ----
    const auto wings = own_motion_of("em030.pac", 5U, 2, 34);
    assert(wings && wings->pack_slot == 6U && wings->index == 0U && wings->repeats);
    const auto picked = own_motion_of("em030.pac", 5U, 6, 2);  // its own file, played by itself
    assert(picked && picked->pack_slot == 6U && picked->index == 2U && !picked->repeats);
    const auto second = own_motion_of("em032.pac", 2U, 3, 31);
    assert(second && second->pack_slot == 4U && second->index == 31U && !second->repeats);
    const auto core = own_motion_of("em012.pac", 3U, 8, 0);
    assert(core && core->pack_slot == 8U && core->index == 10U);
    const auto blade = own_motion_of("em035.pac", 25U, 10, 5);
    assert(blade && blade->pack_slot == 37U && blade->index == 5U && !blade->repeats);
    // Told by a script of its own, 38; the other form's by 43.
    assert(own_motion_by_script("em035.pac", 38)->model_slot == 25U);
    assert(own_motion_by_script("em035.pac", 43)->model_slot == 17U);
    assert(own_motion_by_script("em035.pac", 11) == nullptr);
    // Arachne's other half has files of its own beside the first one's.
    assert(own_motion_of("em010.pac", 2U, 8, 3)->pack_slot == 12U);
    assert(own_motion_of("em010.pac", 2U, 12, 3)->pack_slot == 12U);
    assert(!own_motion_of("em010.pac", 1U, 8, 3));
    assert(is_own_motion_pack("em010.pac", 14U) && !is_own_motion_pack("em010.pac", 10U));
    assert(!own_motion_of("em030.pac", 1U, 2, 0) && !own_motion_of("em001.pac", 5U, 2, 0));
    assert(is_own_motion_pack("em030.pac", 6U) && !is_own_motion_pack("em030.pac", 2U));
    assert(slot_in_name("slot_0021.efm") == 21U && !slot_in_name("wings.mod"));

    // ---- a script whose resources come first ----
    auto bytes = resources_first();
    assert(MotionScriptFile::looks_like(bytes));
    const auto script = MotionScriptFile::parse(bytes);
    assert(script && !script->nested() && script->bank_count() == 1U && script->script_count(0U) == 2U);
    const auto first = script->resources(0U, 0U);
    const auto other = script->resources(0U, 1U);
    assert(first.size() == 1U && first[0].id == 3U && first[0].loop == 1U);
    assert(other.size() == 1U && other[0].group() == 1U && other[0].slot() == 4U && other[0].loop == 0U);
    bytes[50U] = 7U;  // a script that plays nothing: some other file
    assert(!MotionScriptFile::looks_like(bytes));
    // The pack each class gives a script goes by the script's own slot.
    const std::vector<MotionPack> packs{{3U, {0U}}, {8U, {0U}}};
    const auto piece = bind_motion_groups(*script, packs, "em017.pac", 9U);
    assert(!piece.empty() && piece[0].archive_slot == 8U && piece[0].exe_confirmed);

    // ---- where an action begins ----
    assert(action_start_frame("pl000.pac", 5U, 3U, 3U) == 23U && action_start_frame("pl013.pac", 5U, 3U, 3U) == 23U);
    assert(action_start_frame("pl000.pac", 5U, 0U, 0U) == 0U && action_start_frame("pl000.pac", 6U, 3U, 3U) == 0U);
    assert(action_start_frame("pl002.pac", 5U, 3U, 3U) == 0U);

    // ---- growth, turning and the texture's slide of an E record ----
    {
        effect_bank::EffectDescriptor::KeyTrack track;
        track.on = true;
        track.start = 1.0F;
        track.ticks = {10, 20, -1};
        track.value = {3.0F, 0.0F, 9.0F};
        const auto at = [&track](float age) { return effect_bank::key_track_at(track, age); };
        assert(at(0.0F) == 1.0F && at(5.0F) == 2.0F && at(10.0F) == 3.0F && at(20.0F) == 1.5F && at(99.0F) == 0.0F);
        track.loops = true;  // the second time round it comes from the last key
        assert(at(35.0F) == 1.5F);

        effect_bank::Record record;
        record.kind = 'E';
        record.id = 1U;
        std::vector<std::uint8_t> e(0x220U);
        record.bytes = e;  // a view: what is written below shows through
        const auto f = [&e](std::size_t o, float v) { std::memcpy(e.data() + o, &v, 4U); };
        e[1U] = 5U;
        put(e, 0x28U, 7U);
        assert(effect_bank::effect_descriptor(record)->model == 7U);
        e[0x211U] = 1U;  // the HD model
        put(e, 0x212U, 18U);
        for (const std::size_t axis : {0U, 1U, 2U}) f(0xA8U + 4U * axis, 1.0F);
        e[0x89U] = 1U;   // the second axis grows
        put(e, 0x90U, 10U);
        put(e, 0x96U, 0xFFFFU);
        f(0xB8U, 5.0F);
        f(0x148U, 6.0F);  // and it turns by six degrees a tick
        e[0x56U] = 1U;
        f(0x1DCU, 0.25F);
        f(0x1E4U, 0.5F);
        const auto read = effect_bank::effect_descriptor(record);
        assert(read && read->model == 18U && read->geometry_known && read->slides && read->slide_speed[0] == 0.5F);
        const auto later = effect_bank::effect_at(*read, 5.0F);
        assert(later.scale[0] == 1.0F && later.scale[1] == 3.0F && later.rotation_degrees[1] == 30.0F);
    }

    // ---- nothing open ----
    assert(script_action_list(nullptr).empty());
    assert(!load_script_action(nullptr, 0U, 0U, 0U).ok);
    assert(spider::actions::action_menu(nullptr).items.empty());
    assert(!spider::actions::play_action(nullptr, 0).empty());
    std::puts("action effects: ok");
}
