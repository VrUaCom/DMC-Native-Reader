#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "dmcresource/collision_shapes.h"
#include "dmcresource/mesh.h"

// Collision debug display. The game keeps four debug meshes in its system
// resource list (0x1405B0860): obj\debug\at000.mod .. at003.mod. They are
// NOT shipped here; the same shapes are generated in code with the measured
// dimensions:
//   at000  unit sphere (radius 1)             -> shape type 2, scaled by the radius
//   at001  cube +-1 (= corner table 0x1405CEC60) -> type 3, scaled by the half size
//   at002  capsule radius 1, segment y +-0.5  -> type 4 (rebuilt for each a/b/radius)
//   at003  octagonal prism y +-1              -> type 6 (no sample record yet)
// Evidence: dmc-rengine-cpp docs/research/dmc3-collision-tables-2026-09-24.md.
namespace dmcresource {
struct Session;
}

namespace dmcresource::collision {

// Line list: `lines` holds vertex index pairs.
struct WireMesh final {
    std::vector<Vec3> vertices;
    std::vector<std::uint32_t> lines;
};

[[nodiscard]] const WireMesh& debug_sphere();    // at000
[[nodiscard]] const WireMesh& debug_box();       // at001
[[nodiscard]] const WireMesh& debug_capsule();   // at002 (unit: radius 1, half length 0.5)
[[nodiscard]] const WireMesh& debug_cylinder();  // at003

// Capsule wire for segment a-b and radius r (same rings as at002).
[[nodiscard]] WireMesh capsule_wire(const Vec3& a, const Vec3& b, float radius);

// One shape in bone space as a line list (pairs of points).
[[nodiscard]] std::vector<Vec3> shape_lines(const Shape& shape);

// Collision handle of an assembled character: attack index + shapes, bound
// to the scene nodes of the model whose bone matrices the attacks use.
struct CollisionBinding final {
    std::string name;
    std::vector<AttackEntry> attacks;
    std::vector<Shape> shapes;
    std::size_t node_begin{};
    std::size_t node_count{};
    // -1: every used attack; >= 0: that attack id only.
    int attack{-1};
    // Roles shown (CollisionRole bits): an entry is shown when its mask has one.
    std::uint8_t roles{0x7U};
};

// What an index entry's mask bit makes its shape do, read from dmc3.exe:
// 0x1402CCD60 turns the bits into collision layers by the handle's owner kind
// k (0..5): bit 1 -> layers 6..11 without the owner's own kinds, bit 2 ->
// layers 0..5 (every kind), bit 4 -> layers 12..17. The world pass
// 0x14005A7F0 tests a shape with layer 6 + j against the shapes of kind j and
// counts a contact only when the other shape has layer `k` of the striker's
// kind (0x14005A5F0 / 0x14005A6F0; the striker records `0x40 << j`, the one
// struck `1 << k`). 0x14005B180 tests layer 12 + k to push bodies apart,
// weighing them by +0xE4.
enum class CollisionRole : std::uint8_t {
    Hit = 1U,   // strikes the other factions (hitbox)
    Hurt = 2U,  // can be struck by any kind (hurtbox)
    Push = 4U,  // keeps bodies apart (push box)
};
inline constexpr std::uint8_t kCollisionAllRoles = 0x7U;

// "hit", "hurt + push", ... for a mask.
[[nodiscard]] std::string collision_role_names(std::uint8_t mask);

// World-space line pairs of the selected attack(s) on the current pose.
[[nodiscard]] std::vector<Vec3> posed_collision_lines(const Session& session);

// Used attack ids (mask != 0 and a valid bone/shape) of the session binding
// whose mask has one of the shown roles.
[[nodiscard]] std::vector<int> collision_attack_ids(const Session& session);

// Shows only the entries of `roles` (CollisionRole bits; 0 means all) and
// every one of them (the attack selection goes back to -1).
bool select_collision_roles(Session* session, std::uint8_t roles) noexcept;

// Selects the attack to show (-1 = all). Returns false without a binding.
bool select_collision_attack(Session* session, int attack) noexcept;

// "attack 12: bone 9 sphere #12" style description of the selection.
[[nodiscard]] std::string describe_collision_selection(const Session& session);

}  // namespace dmcresource::collision
