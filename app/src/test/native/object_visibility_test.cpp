// Which body objects a player class draws (motion/object_visibility.h): the
// rules of CPlDante / CPlNewVergil on a synthetic body of one triangle per
// object, and the hand switch read from the script's opcode-3 b3.
#include "dmcresource/motion/object_visibility.h"
#include "dmcresource/motion/part_attachment.h"
#include "dmcresource/resource_session.h"

#include <cassert>
#include <set>
#include <vector>

using namespace dmcresource;
namespace m = dmcresource::motion;

namespace {

// A session whose part 1 is a body of `objects` objects, one triangle each;
// part 0 is another model of one triangle in front of it.
Session body(std::uint32_t objects) {
    Session s;
    s.composite_parts.resize(2U);
    MeshPrimitive other;
    other.mesh.vertices = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    s.composite_parts[0].scene.meshes.push_back(other);
    s.render_mesh.vertices = other.mesh.vertices;
    s.render_mesh.indices = {0, 1, 2};
    s.render_triangle_texture_slots = {9};
    for (std::uint32_t o = 0; o < objects; ++o) {
        MeshPrimitive p;
        p.object_index = o;
        p.mesh.vertices = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
        s.composite_parts[1].scene.meshes.push_back(p);
        const auto base = static_cast<std::uint32_t>(s.render_mesh.vertices.size());
        s.render_mesh.vertices.insert(s.render_mesh.vertices.end(), p.mesh.vertices.begin(), p.mesh.vertices.end());
        s.render_mesh.indices.insert(s.render_mesh.indices.end(), {base, base + 1, base + 2});
        s.render_triangle_texture_slots.push_back(o);
    }
    return s;
}

// The objects whose triangle is still drawn (by the texture slot each carries).
std::set<std::uint32_t> drawn(const Session& s) {
    std::set<std::uint32_t> out;
    assert(s.render_triangle_texture_slots.size() * 3U == s.render_mesh.indices.size());
    for (const auto slot : s.render_triangle_texture_slots) {
        if (slot != 9U) out.insert(slot);
    }
    return out;
}

}  // namespace

int main() {
    assert(m::visibility_rule_for("C:/data/PL000.pac") == m::VisibilityRule::dante);
    assert(m::visibility_rule_for("pl018.pac") == m::VisibilityRule::dante);
    assert(m::visibility_rule_for("pl021.pac") == m::VisibilityRule::new_vergil);
    assert(m::visibility_rule_for("pl001.pac") == m::VisibilityRule::none);
    assert(m::visibility_rule_for("em034.pac") == m::VisibilityRule::none);

    // Dante: hand 0, no Beowulf -> objects 1, 4, 5 hidden; the other model untouched.
    auto dante = body(20U);
    assert(m::install_object_visibility(&dante, 1U, m::VisibilityRule::dante));
    auto shown = drawn(dante);
    assert(!shown.count(1) && !shown.count(4) && !shown.count(5));
    assert(shown.count(0) && shown.count(3) && shown.count(6) && shown.count(19));
    assert(dante.render_triangle_texture_slots.front() == 9U);
    assert((m::hidden_objects(&dante) == std::vector<std::uint32_t>{1, 4, 5}));
    // The script's b3 0x41 switches to hand 1; Beowulf swaps forearms and shins.
    m::set_hand_variant(&dante, 1);
    shown = drawn(dante);
    assert(shown.count(1) && !shown.count(0));
    m::set_beowulf(&dante, true);
    shown = drawn(dante);
    assert(shown.count(4) && shown.count(5) && !shown.count(3) && !shown.count(6));
    m::set_beowulf(&dante, false);
    m::set_hand_variant(&dante, 0);
    assert((m::hidden_objects(&dante) == std::vector<std::uint32_t>{1, 4, 5}));

    // NewVergil: hands 2 / 4, Beowulf parts 7 / 9 against 8 / 10.
    auto vergil = body(14U);
    assert(m::install_object_visibility(&vergil, 1U, m::VisibilityRule::new_vergil));
    assert((m::hidden_objects(&vergil) == std::vector<std::uint32_t>{4, 7, 9}));
    m::set_beowulf(&vergil, true);
    assert((m::hidden_objects(&vergil) == std::vector<std::uint32_t>{2, 8, 10}));

    // A body with too few objects keeps everything.
    auto small = body(4U);
    assert(!m::install_object_visibility(&small, 1U, m::VisibilityRule::dante) && !small.object_visibility);

    // The hand at a frame: b3 with bit 0x40 and value 0 / 1, the last one passed.
    std::vector<m::ScriptSignalKey> keys;
    assert(m::hand_variant_at(keys, 10.0F) == 0);
    keys.push_back({-1.0F, {0, 0, 0x41, 0, 0}});
    assert(m::hand_variant_at(keys, 0.0F) == 1);
    keys.push_back({20.0F, {0, 0, 0x40, 0, 0}});
    assert(m::hand_variant_at(keys, 20.0F) == 1 && m::hand_variant_at(keys, 21.0F) == 0);
    keys.push_back({30.0F, {0, 0, 0x45, 0, 0}});   // other values leave the hand as it is
    keys.push_back({40.0F, {0, 0, 0x21, 0, 0}});   // bit 0x20 is a rumble, not a hand
    assert(m::hand_variant_at(keys, 50.0F) == 0);

    // Beowulf's model: plwp_fight.pac, ten nodes on body joints (0x1404E0BD0).
    assert(m::beowulf_archive("obj/PLWP_FIGHT.pac") && !m::beowulf_archive("plwp_fight2.pac"));
    assert(m::kBeowulfNodeJoints.front() == (std::pair<std::uint32_t, std::uint32_t>{1U, 8U}));
    assert(m::kBeowulfNodeJoints.back() == (std::pair<std::uint32_t, std::uint32_t>{10U, 22U}));

    // Jester: his look (body, hat on joint 5, cane on joint 9) apart from the ball and shells.
    const auto jester = m::archive_variants("EM037.pac");
    assert(jester.size() == 6U && jester[0].include_top_level_mod_count == 3U);
    assert(jester[0].include_top_level_mod_slots[2] == 15U && jester[0].part_attachment_count == 2U);
    assert(jester[0].part_attachments[0].host_joint == 5U && jester[0].part_attachments[1].host_joint == 9U);
    assert(jester[0].part_attachments[1].zyx_offset && jester[1].include_top_level_mod_slots[0] == 17U);

    // Vergil: three weapons, each with the devil trigger off and on.
    const auto boss = m::archive_variants("EM035.pac");
    assert(boss.size() == 6U);
    assert(boss[0].label == "Yamato · DT off" && boss[1].label == "Beowulf · DT off");
    assert(boss[2].label == "Force Edge (Sparda) + Yamato · DT off");
    assert(boss[3].label == "Yamato · DT on" && boss[5].label == "Force Edge (Sparda) + Yamato · DT on");
    const auto shows = [](const m::ArchiveVariant& v, std::uint32_t slot) {
        for (std::uint32_t k = 0U; k < v.include_top_level_mod_count; ++k) {
            if (v.include_top_level_mod_slots[k] == slot) return true;
        }
        return false;
    };
    assert(shows(boss[0], 1U) && shows(boss[0], 28U) && !shows(boss[0], 32U) && !shows(boss[0], 55U));
    assert(shows(boss[1], 51U) && shows(boss[1], 55U) && shows(boss[2], 32U));
    assert(shows(boss[3], 15U) && shows(boss[3], 17U) && !shows(boss[3], 28U));
    assert(shows(boss[4], 45U) && shows(boss[4], 46U) && shows(boss[4], 55U) && shows(boss[5], 32U));
    assert(m::enemy_constraints_for("em035.pac", 18U)->body_slot == 15U);
    assert(m::enemy_cloth_slot("em035.pac", 46U) == 47U);
    assert(m::body_capsule_coat("em035.pac", 3U) && !m::body_capsule_coat("em035.pac", 46U));
    assert(!m::body_capsule_coat("em028.pac", 5U));

    // Shadows of the shown models only: SHW 5 for the body of either fight.
    assert(boss[0].shadow_pair_count == 4U && boss[0].shadow_pairs[0].model_slot == 1U);
    assert(boss[1].shadow_pairs[0].model_slot == 51U && boss[1].shadow_pairs[0].texture_slot == 5U);
    assert(boss[2].shadow_pair_count == 5U && boss[3].shadow_pair_count == 2U && boss[4].shadow_pairs[0].texture_slot == 48U);

    // Vanguard's sleeves: hand, elbow and shoulder, upright.
    const auto sleeve = m::enemy_constraints_for("em008.pac", 9U);
    assert(sleeve && sleeve->constraints.size() == 3U && sleeve->constraints[0].host_node == 9U &&
           sleeve->constraints[0].upright && sleeve->constraints[2].host_node == 7U);
    // Player devil triggers: one cloth model at a time.
    const auto dt = m::archive_variants("pl005.pac");
    assert(dt.size() == 2U && shows(dt[0], 4U) && !shows(dt[0], 2U) && shows(dt[1], 2U) && !shows(dt[1], 4U));
    assert(shows(m::archive_variants("pl010.pac")[0], 5U) && m::enemy_cloth_slot("pl010.pac", 5U) == 6U);
    assert(m::enemy_constraints_for("pl010.pac", 4U)->constraints[0].host_node == 12U);
    // The amulet of the coatless costumes: joint 3, its root in its own place.
    std::vector<std::uint8_t> amulet(0x40U, 0U);
    amulet[0] = 'M'; amulet[1] = 'O'; amulet[2] = 'D'; amulet[0x11] = 8U; amulet[0x13] = 5U;
    assert(m::player_amulet(amulet) && m::player_coat_host_joint(amulet, 24U) == 3U);
    amulet[0x11] = 33U;
    assert(!m::player_amulet(amulet) && m::player_coat_host_joint(amulet, 24U) == 8U);

    // One actor per chess piece, each with its own motions.
    const auto chess = m::archive_variants("em017.pac");
    assert(chess.size() == 4U && chess[3].label == "Rook" && chess[3].motion_packs[0] == 18U);
    // Doppelganger: the sword on the back or in the hand, extra body objects hidden.
    const auto shadow = m::archive_variants("em031.pac");
    assert(shadow.size() == 2U && shadow[0].part_attachments[0].host_joint == 3U && shadow[0].hide_count == 9U);
    assert(m::archive_variants("em012.pac")[0].texture_overrides[0].texture_slot == 1U);
    // Rudra plays em026.pac's motions without its models.
    assert(m::character_kit("em027.pac").size() == 1U && m::character_kit("em027.pac")[0].start);
    assert(m::motions_only_archive("a/em027.pac", "EM026.PAC") && !m::motions_only_archive("em026.pac", "em027.pac"));
    // Agni and Rudra wear their own waist cloth (CEm026 [this+0x3B79]): slot 4
    // for Agni, 5 for Rudra, on body joint 12 with no offset; .clt 6 and 7.
    {
        const auto ar = m::archive_variants("em026.pac");
        assert(ar.size() == 3U);
        const auto cloth_on = [](const m::ArchiveVariant& v, std::uint32_t slot) {
            for (std::size_t i = 0U; i < v.part_attachment_count; ++i) {
                const auto& a = v.part_attachments[i];
                if (a.child_model_slot == slot) {
                    return a.host_model_slot == 1U && a.host_joint == 12U && a.explicit_offset &&
                           a.translation == std::array<float, 3>{} && a.rotation_xyz_radians == std::array<float, 3>{};
                }
            }
            return false;
        };
        assert(ar[0].label == "Agni" && shows(ar[0], 4U) && !shows(ar[0], 5U) && cloth_on(ar[0], 4U));
        assert(ar[1].label == "Rudra" && shows(ar[1], 5U) && !shows(ar[1], 4U) && cloth_on(ar[1], 5U));
        assert(!shows(ar[2], 4U) && !shows(ar[2], 5U));
        assert(m::enemy_cloth_slot("em026.pac", 4U) == 6U && m::enemy_cloth_slot("x/EM026.PAC", 5U) == 7U);
        assert(!m::enemy_cloth_slot("em027.pac", 4U).has_value());
    }

    // A character's kit: Dante's base motions, weapons by motion bank, DT bodies.
    const auto kit = m::character_kit("PL000.pac");
    const auto has = [&kit](std::string_view kind, std::string_view file, bool start) {
        for (const auto& e : kit) {
            if (e.kind == kind && e.file == file && e.start == start) return true;
        }
        return false;
    };
    assert(has("motions", "pl000_00_0.pac", true) && has("motions", "pl000_00_3.pac", true));
    assert(has("weapon", "plwp_sword.pac", true) && has("weapon", "plwp_gun.pac", true));
    assert(has("weapon", "plwp_fight.pac", false) && has("dt", "pl005.pac", false));
    assert(!m::character_kit("pl021.pac").empty() && m::character_kit("em000.pac").empty());
    return 0;
}
