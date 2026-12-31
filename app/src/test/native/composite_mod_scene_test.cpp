#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "dmcresource/composite_placement.h"
#include "dmcresource/resource_capabilities.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/spider/black_widow.h"
#include "dmcresource/spider/session_actions.h"

namespace {

void put_u16(std::vector<std::uint8_t>& bytes,
             std::size_t offset,
             std::uint16_t value) {
    assert(offset + 2U <= bytes.size());
    bytes[offset + 0U] = static_cast<std::uint8_t>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

void put_u32(std::vector<std::uint8_t>& bytes,
             std::size_t offset,
             std::uint32_t value) {
    assert(offset + 4U <= bytes.size());
    for (std::size_t i = 0U; i < 4U; ++i) {
        bytes[offset + i] = static_cast<std::uint8_t>(
            (value >> (i * 8U)) & 0xFFU);
    }
}

std::vector<std::uint8_t> make_shared_four_slot_ptx() {
    constexpr std::uint32_t width = 4U;
    constexpr std::uint32_t height = 4U;
    constexpr std::uint32_t mip_count = 3U;
    constexpr std::size_t dds_size = 128U + 8U * mip_count;

    std::vector<std::uint8_t> dds(dds_size, 0U);
    dds[0] = 'D'; dds[1] = 'D'; dds[2] = 'S'; dds[3] = ' ';
    put_u32(dds, 4U, 124U);
    put_u32(dds, 8U, 0x000A1007U);
    put_u32(dds, 12U, height);
    put_u32(dds, 16U, width);
    put_u32(dds, 20U, 8U);
    put_u32(dds, 28U, mip_count);
    put_u32(dds, 76U, 32U);
    put_u32(dds, 80U, 4U);
    dds[84] = 'D'; dds[85] = 'X'; dds[86] = 'T'; dds[87] = '1';
    put_u32(dds, 108U, 0x00401008U);
    put_u16(dds, 128U, 0xF800U);
    put_u16(dds, 130U, 0x07E0U);
    put_u32(dds, 132U, 0U);

    std::vector<std::uint8_t> descriptor(0x70U, 0U);
    put_u32(descriptor, 0x08U, 0x20000U | (mip_count << 8U) | 0x86U);
    put_u32(descriptor, 0x0CU, 0xAAE4U);
    put_u32(descriptor, 0x10U, (height << 16U) | width);
    put_u32(descriptor, 0x14U, 1U);
    put_u32(descriptor, 0x18U, width * 2U);
    put_u32(descriptor, 0x20U, 0x40U);
    put_u32(descriptor, 0x38U, static_cast<std::uint32_t>(dds.size() - 128U));
    put_u32(descriptor, 0x3CU, 2U);
    put_u32(descriptor, 0x40U, 1U);
    put_u32(descriptor, 0x44U, (height << 16U) | width);
    put_u32(descriptor, 0x48U,
            std::bit_cast<std::uint32_t>(1.0F / static_cast<float>(width)));
    put_u32(descriptor, 0x4CU,
            std::bit_cast<std::uint32_t>(1.0F / static_cast<float>(height)));
    put_u32(descriptor, 0x60U, 0U);
    put_u32(descriptor, 0x64U, static_cast<std::uint32_t>(dds.size()));
    put_u32(descriptor, 0x68U, 8U);

    std::vector<std::uint8_t> bundle(5U * 0x800U, 0U);
    put_u32(bundle, 0U, 4U);
    for (std::size_t slot = 0U; slot < 4U; ++slot) {
        put_u32(bundle, 4U + slot * 4U, 1U);
        const std::size_t base = (slot + 1U) * 0x800U;
        std::memcpy(bundle.data() + base, descriptor.data(), descriptor.size());
        std::memcpy(bundle.data() + base + 0x70U, dds.data(), dds.size());
    }
    return bundle;
}

dmcresource::Session make_mod_part(const char* name,
                                   float x_offset,
                                   const std::vector<std::uint32_t>& texture_slots) {
    using namespace dmcresource;

    Session session;
    session.probe.format = Format::Mod;
    session.probe.recognized = true;
    session.probe.content_confirmed = true;
    session.probe.family = "MOD";
    session.probe.domain = "model";
    session.probe.support = "read";
    session.probe.evidence = "test";
    session.probe.mime_type = "application/vnd.dmc.mod";
    session.capabilities =
        capability(ResourceCapability::Inspection) |
        ResourceCapability::Geometry |
        ResourceCapability::Wireframe |
        ResourceCapability::TextureBinding |
        ResourceCapability::UvCoordinates |
        ResourceCapability::SkeletalSkinning |
        ResourceCapability::SkinWeights;
    session.renderable = true;

    for (std::size_t triangle = 0U; triangle < texture_slots.size(); ++triangle) {
        const float triangle_x = x_offset + static_cast<float>(triangle) * 2.0F;
        const std::uint32_t base = static_cast<std::uint32_t>(session.render_mesh.vertices.size());

        Mesh local;
        local.vertices = {
            {triangle_x + 0.0F, 0.0F, 0.0F},
            {triangle_x + 1.0F, 0.0F, 0.0F},
            {triangle_x + 0.0F, 1.0F, 0.0F},
        };
        local.indices = {0U, 1U, 2U};
        local.uv0 = {{0.0F, 0.0F}, {1.0F, 0.0F}, {0.0F, 1.0F}};

        MeshPrimitive primitive;
        primitive.name = std::string{name} + " mesh " + std::to_string(triangle);
        primitive.mesh = local;
        primitive.object_index = 0U;
        primitive.mesh_index = static_cast<std::uint32_t>(triangle);
        primitive.node_index = -1;
        const auto primitive_index = static_cast<std::uint32_t>(session.scene.meshes.size());
        session.scene.meshes.push_back(std::move(primitive));
        session.scene.textures.push_back({
            primitive_index,
            texture_slots[triangle],
            std::string{name} + ".ptx",
        });

        session.render_mesh.vertices.insert(
            session.render_mesh.vertices.end(),
            local.vertices.begin(), local.vertices.end());
        session.render_mesh.uv0.insert(
            session.render_mesh.uv0.end(),
            local.uv0.begin(), local.uv0.end());
        session.render_mesh.indices.push_back(base + 0U);
        session.render_mesh.indices.push_back(base + 1U);
        session.render_mesh.indices.push_back(base + 2U);
        session.render_triangle_texture_slots.push_back(texture_slots[triangle]);
    }

    RenderNode node;
    node.name = std::string{name} + " root";
    node.kind = RenderNodeKind::Bone;
    node.parent = -1;
    node.parent_authority = true;
    node.spatial_authority = false;
    session.scene.nodes.push_back(node);

    session.inspection.format = "MOD";
    session.inspection.root.id = std::string{name} + "-document";
    session.inspection.root.title = name;
    session.inspection.root.kind = InspectionKind::Document;
    InspectionNode object;
    object.id = std::string{name} + "-object";
    object.title = std::string{name} + " object";
    object.kind = InspectionKind::Object;
    session.inspection.root.children.push_back(std::move(object));
    return session;
}

}  // namespace

int main() {
    using namespace dmcresource;
    namespace widow = dmcresource::spider::black_widow;
    namespace actions = dmcresource::spider::actions;

    // Mirrors the sparse local texture-slot usage observed in the real em028
    // four-MOD boss corpus supplied for device acceptance:
    //   em028_001 -> {1}
    //   em028_004 -> {0}
    //   em028_005 -> {2,3}
    //   em028_006 -> {2}
    auto body = make_mod_part("em028_001", 0.0F, {1U});
    auto core = make_mod_part("em028_004", 10.0F, {0U});
    auto wings = make_mod_part("em028_005", 20.0F, {2U, 3U});
    auto tail = make_mod_part("em028_006", 30.0F, {2U});

    std::vector<const Session*> sources{&body, &core, &wings, &tail};
    std::vector<std::string> names{
        "em028_001.mod", "em028_004.mod", "em028_005.mod", "em028_006.mod"};

    auto composite = actions::compose_mod_sessions(sources, names);
    assert(composite != nullptr);
    assert(composite->probe.format == Format::Mod);
    assert(composite->renderable);
    assert(composite->composite_parts.size() == 4U);
    assert(composite->trace.find("spider.cpp23/crusader.action.compose-mods primary-host") != std::string::npos);
    assert(session_composite_part_count(composite.get()) == 4U);
    assert(session_composite_part_name(composite.get(), 0) == "em028_001.mod");
    assert(session_composite_part_name(composite.get(), 1) == "em028_004.mod");
    assert(session_composite_part_name(composite.get(), 2) == "em028_005.mod");
    assert(session_composite_part_name(composite.get(), 3) == "em028_006.mod");

    // Before a texture bank is selected, source-local slot namespaces are
    // remapped into non-overlapping composite ranges.
    assert(composite->composite_parts[0].texture_slot_base == 0U);
    assert(composite->composite_parts[0].texture_slot_span == 2U);
    assert(composite->composite_parts[1].texture_slot_base == 2U);
    assert(composite->composite_parts[1].texture_slot_span == 1U);
    assert(composite->composite_parts[2].texture_slot_base == 3U);
    assert(composite->composite_parts[2].texture_slot_span == 4U);
    assert(composite->composite_parts[3].texture_slot_base == 7U);
    assert(composite->composite_parts[3].texture_slot_span == 3U);

    // The top-level scene keeps only the merged hierarchy namespace. Geometry,
    // skins and texture bindings stay source-local; one flattened mesh powers
    // the shared camera/render path.
    assert(composite->scene.meshes.empty());
    assert(composite->scene.skins.empty());
    assert(composite->scene.textures.empty());
    assert(composite->scene.nodes.size() == 4U);
    assert(composite->scene.nodes[0].name == "em028_001.mod / em028_001 root");
    assert(composite->scene.nodes[1].name == "em028_004.mod / em028_004 root");
    assert(composite->scene.nodes[2].name == "em028_005.mod / em028_005 root");
    assert(composite->scene.nodes[3].name == "em028_006.mod / em028_006 root");

    const std::vector<std::uint32_t> expected_global_slots{1U, 2U, 5U, 6U, 9U};
    assert(composite->render_triangle_texture_slots == expected_global_slots);
    assert(composite->render_mesh.vertices.size() == 15U);
    assert(composite->render_mesh.indices.size() == 15U);
    assert(composite->render_mesh.uv0.size() == 15U);
    assert(composite->render_mesh.vertices[0].x == 0.0F);
    assert(composite->render_mesh.vertices[3].x == 10.0F);
    assert(composite->render_mesh.vertices[6].x == 20.0F);
    assert(composite->render_mesh.vertices[12].x == 30.0F);

    auto state = black_widow_state(composite.get());
    assert(widow::has_state(state, widow::StateFlag::CanRender));
    assert(widow::has_state(state, widow::StateFlag::CanShowUv));
    assert(widow::has_state(state, widow::StateFlag::TextureCompanionAttachable));
    assert(widow::has_state(state, widow::StateFlag::CanAddModelPart));
    assert(widow::has_state(state, widow::StateFlag::CanStageCompanion));
    assert(!widow::has_state(state, widow::StateFlag::TextureCompanionAttached));
    assert(!widow::has_state(state, widow::StateFlag::CanExportPng));

    for (int index = 0; index < 4; ++index) {
        const auto part_state = session_composite_part_state(composite.get(), index);
        assert(part_state.has_value());
        assert(part_state->asset_id ==
               composite->composite_parts[static_cast<std::size_t>(index)].asset_id);
        assert(part_state->instance_id ==
               composite->composite_parts[static_cast<std::size_t>(index)].instance_id);
        assert(!part_state->texture_companion_attached);
    }

    // A broken top-level slot projection disables merged UV actions without
    // destroying explicit per-part PTX attachability from retained source scenes.
    composite->render_triangle_texture_slots[2] =
        std::numeric_limits<std::uint32_t>::max();
    state = black_widow_state(composite.get());
    assert(!widow::has_state(state, widow::StateFlag::CanShowUv));
    assert(widow::has_state(state, widow::StateFlag::TextureCompanionAttachable));
    composite->render_triangle_texture_slots[2] = 5U;

    // One canonical four-slot PTX is decoded once and shared by all four local
    // MOD namespaces. The renderer projection switches from synthetic global
    // namespace slots to actual bank indices, so local slot 2 is stored once
    // even though both wings and tail use it.
    const auto shared_ptx = make_shared_four_slot_ptx();
    assert(actions::attach_ptx(
        composite.get(), "em028_000.ptx", shared_ptx.data(), shared_ptx.size()));
    assert(composite->texture_companion_attached);
    for (const auto& part : composite->composite_parts) {
        assert(part.texture_companion_attached);
    }
    for (int index = 0; index < 4; ++index) {
        const auto part_state = session_composite_part_state(composite.get(), index);
        assert(part_state.has_value());
        assert(part_state->texture_companion_attached);
        const auto description = describe_composite_part_state(composite.get(), index);
        assert(description.find("PTX=attached") != std::string::npos);
    }
    const std::vector<std::uint32_t> expected_shared_bank_slots{1U, 0U, 2U, 3U, 2U};
    assert(composite->render_triangle_texture_slots == expected_shared_bank_slots);
    assert(composite->attached_textures.size() == 4U);
    for (std::size_t slot = 0U; slot < 4U; ++slot) {
        assert(composite->attached_textures[slot].available());
    }
    assert(composite->texture_attachment_detail.find("Shared PTX bank attached")
           != std::string::npos);
    assert(composite->texture_attachment_detail.find("duplicateRgba=0")
           != std::string::npos);

    state = black_widow_state(composite.get());
    assert(widow::has_state(state, widow::StateFlag::TextureCompanionAttached));

    // Re-attaching the same bank to one part must reuse identical decoded RGBA
    // instead of growing texture storage.
    assert(actions::attach_ptx_to_part(
        composite.get(), 0, "em028_000.ptx", shared_ptx.data(), shared_ptx.size()));
    assert(composite->attached_textures.size() == 4U);
    assert(composite->render_triangle_texture_slots == expected_shared_bank_slots);

    // A failed replacement is transactional: the already attached shared bank
    // and slot projection survive intact.
    const auto retained_slot_2 = composite->attached_textures[2].rgba8;
    const auto retained_projection = composite->render_triangle_texture_slots;
    assert(!actions::attach_ptx(composite.get(), "bad.ptx", nullptr, 0U));
    assert(composite->texture_companion_attached);
    assert(composite->attached_textures[2].rgba8 == retained_slot_2);
    assert(composite->render_triangle_texture_slots == retained_projection);

    // The open model grows part by part into what it would be all at once,
    // and what was done to its parts stays.
    {
        const std::vector<const Session*> one{&body}, more{&core, &wings}, last{&tail};
        assert(actions::add_models(nullptr, "", {&core}, {"c"}).session == nullptr);
        assert(actions::add_models(&body, "em028_001.mod", {}, {}).session == nullptr);
        auto grown = actions::add_models(&body, "em028_001.mod", more, {"em028_004.mod", "em028_005.mod"});
        assert(grown.session && grown.title == "em028_001.mod + em028_004.mod + em028_005.mod");
        auto whole = actions::add_models(grown.session.get(), "ignored", last, {"em028_006.mod"});
        assert(whole.session && whole.title == "em028_001.mod + em028_004.mod + em028_005.mod + em028_006.mod");
        const auto fresh = actions::compose_mod_sessions({&body, &core, &wings, &tail}, names);
        assert(whole.session->render_triangle_texture_slots == fresh->render_triangle_texture_slots);
        assert(whole.session->render_mesh.indices == fresh->render_mesh.indices);
        assert(whole.session->render_mesh.vertices.size() == fresh->render_mesh.vertices.size());
        for (std::size_t i = 0U; i < fresh->render_mesh.vertices.size(); ++i)
            assert(whole.session->render_mesh.vertices[i].x == fresh->render_mesh.vertices[i].x);
        assert(whole.session->scene.nodes.size() == 4U && whole.session->scene.nodes[1].name == "em028_004.mod / em028_004 root");
        assert(whole.session->inspection.root.children[2].children.front().title == "em028_005");

        // Textures on the first three: kept, while the fourth has none and says so.
        assert(actions::attach_ptx(grown.session.get(), "em028_000.ptx", shared_ptx.data(), shared_ptx.size()));
        whole = actions::add_models(grown.session.get(), "", last, {"em028_006.mod"});
        const auto none = std::numeric_limits<std::uint32_t>::max();
        assert((whole.session->render_triangle_texture_slots == std::vector<std::uint32_t>{1U, 0U, 2U, 3U, none}));
        assert(whole.session->attached_textures.size() == grown.session->attached_textures.size());
        assert(whole.session->attached_textures[3].rgba8 == grown.session->attached_textures[3].rgba8);
        assert(whole.session->composite_parts[2].texture_companion_attached && !whole.session->composite_parts[3].texture_companion_attached);
        assert(!whole.session->texture_companion_attached);
        assert(actions::attach_ptx_to_part(whole.session.get(), 3, "em028_000.ptx", shared_ptx.data(), shared_ptx.size()));
        // Its own bank: equal pixels of another part are not taken for the same slot.
        assert(whole.session->texture_companion_attached && whole.session->attached_textures.size() == 5U);
        assert((whole.session->render_triangle_texture_slots == std::vector<std::uint32_t>{1U, 0U, 2U, 3U, 4U}));

        // A single model with textures of its own keeps them the same way.
        Session dressed = make_mod_part("em028_001", 0.0F, {1U});
        assert(actions::attach_ptx(&dressed, "em028_000.ptx", shared_ptx.data(), shared_ptx.size()));
        const auto pair = actions::add_models(&dressed, "a.mod", {&core}, {"b.mod"});
        assert(pair.session && pair.session->composite_parts[0].texture_companion_attached);
        assert((pair.session->render_triangle_texture_slots == std::vector<std::uint32_t>{1U, none}));
        assert(pair.session->attached_textures[1].rgba8 == dressed.attached_textures[1].rgba8);

        // A part hung from a joint hangs there still.
        Session host = make_mod_part("host", 0.0F, {0U});
        host.scene.nodes[0].spatial_authority = true;
        host.scene.nodes[0].world.values[12] = 5.0F;
        host.scene.nodes[0].local = host.scene.nodes[0].world;
        auto hung = actions::add_models(&host, "host.mod", {&core}, {"b.mod"});
        assert(hung.session && composite_placement::attach_to_host_joint(hung.session.get(), 0U, 1U, 0U).ok());
        const float at = hung.session->render_mesh.vertices[3].x;
        assert(at != 10.0F);
        const auto three = actions::add_models(hung.session.get(), "", {&tail}, {"c.mod"});
        assert(three.session && three.session->composite_parts[1].placement.mode == CompositePlacementMode::HostJoint);
        assert(three.session->render_mesh.vertices[3].x == at && three.session->render_mesh.vertices[6].x == 30.0F);
    }

    // Invalid/non-MOD mixtures are rejected rather than silently flattened.
    auto not_mod = tail;
    not_mod.probe.format = Format::Scm;
    sources[3] = &not_mod;
    assert(actions::compose_mod_sessions(sources, names) == nullptr);

    return 0;
}
