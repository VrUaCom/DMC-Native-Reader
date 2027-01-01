#include "dmcresource/pac_assembly.h"
#include "dmcresource/motion/own_motions.h"
#include "dmcresource/motion/object_visibility.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "dmc_rengine/formats/mod.hpp"
#include "dmcresource/file_links.h"
#include "dmcresource/archive_entry.h"
#include "dmcresource/collision_debug.h"
#include "dmcresource/effect_bank.h"
#include "dmcresource/effect_host.h"
#include "dmcresource/mod_bytes.h"
#include "dmcresource/texture_set.h"
#include "dmcresource/shadow_hull.h"
#include "dmcresource/motion/motion_player.h"
#include "dmcresource/motion/part_attachment.h"
#include "dmcresource/motion/uv_scroll.h"
#include "dmcresource/motion/skeleton_rig.h"
#include "dmcresource/spider/session_actions.h"

namespace dmcresource::pac_assembly {
namespace {

constexpr std::size_t kMaxNestingDepth = 3U;

struct Entry final {
    std::size_t archive{};
    std::size_t depth{};      // 0 = directly in the archive, >0 = nested
    bool effect_bank{};       // inside a PNST nested in the archive
    std::string name;
    std::string container;   // "" for the top-level archive
    std::optional<std::uint32_t> slot;
    archive::EntryKind kind;
    const std::vector<std::uint8_t>* bytes{};
};

[[nodiscard]] std::optional<std::uint32_t> slot_of(const ChildResource& child) {
    constexpr std::string_view prefix = "slot-";
    if (child.id.rfind(prefix, 0) != 0U) return std::nullopt;
    std::uint32_t value = 0U;
    for (std::size_t i = prefix.size(); i < child.id.size(); ++i) {
        const char c = child.id[i];
        if (c < '0' || c > '9') return std::nullopt;
        value = value * 10U + static_cast<std::uint32_t>(c - '0');
    }
    return value;
}

void collect(const Session& container,
             std::size_t archive,
             const std::string& prefix,
             std::size_t depth,
             bool effect_bank,
             std::vector<std::unique_ptr<Session>>* nested_owner,
             std::vector<Entry>* out,
             AssemblyReport* report) {
    for (const auto& child : container.children) {
        if (child.source_bytes.empty()) continue;
        const auto kind = archive::classify_payload(child.source_bytes.data(),
                                                    child.source_bytes.size());
        const std::string name = prefix + child.suggested_filename;
        if (kind.format == Format::Pac || kind.format == Format::Pnst || kind.format == Format::EffectBank) {
            if (depth >= kMaxNestingDepth) continue;
            auto nested = open_session(name, child.source_bytes.data(), child.source_bytes.size());
            // A rejected archive opens as a raw binary view without children.
            if (!nested || nested->children.empty()) continue;
            ++report->nested_archives;
            nested_owner->push_back(std::move(nested));
            // A PNST nested in an archive is an effect bank: CEm028 hands its
            // slot 9 to 0x1402C04C0 (slot 0 table + slot 1 resource PNST),
            // never to a model loader; weapon PNSTs keep trails in slot 2.
            collect(*nested_owner->back(), archive, name + "/", depth + 1U,
                    effect_bank || kind.format == Format::Pnst || kind.format == Format::EffectBank,
                    nested_owner, out, report);
            continue;
        }
        if (kind.shadow) ++report->shadows;
        out->push_back({archive, depth, effect_bank, name, prefix, slot_of(child), kind,
                        &child.source_bytes});
    }
}

// Nearest PTX before `index` in the same container, else the nearest after it.
[[nodiscard]] std::optional<std::size_t> texture_for(const std::vector<Entry>& entries,
                                                     std::size_t index) {
    const auto& container = entries[index].container;
    const auto archive = entries[index].archive;
    const auto same = [&](const Entry& e) {
        return e.archive == archive && e.container == container && e.kind.format == Format::Ptx;
    };
    for (std::size_t i = index; i-- > 0U;) {
        if (same(entries[i])) return i;
    }
    for (std::size_t i = index + 1U; i < entries.size(); ++i) {
        if (same(entries[i])) return i;
    }
    // Modded archives sometimes keep the PTX in another container of the
    // same archive: fall back to the nearest PTX anywhere in that archive.
    const auto any = [&](const Entry& e) {
        return e.archive == archive && e.kind.format == Format::Ptx;
    };
    for (std::size_t i = index; i-- > 0U;) {
        if (any(entries[i])) return i;
    }
    for (std::size_t i = index + 1U; i < entries.size(); ++i) {
        if (any(entries[i])) return i;
    }
    return std::nullopt;
}

// Enemy motions: bind each id group of the script to a motion PAC and label
// every MOT with the actions that play it (table B, 0x14005A360).
void label_enemy_motions(const motion::MotionScriptFile& script,
                         std::string_view archive_name,
                         std::vector<Session::MotionPayload>& motions,
                         std::string* detail,
                         std::uint32_t script_slot) {
    std::vector<motion::MotionPack> packs;
    for (const auto& m : motions) {
        if (m.pack_slot < 0 || m.mot_slot < 0) continue;
        const auto slot = static_cast<std::uint32_t>(m.pack_slot);
        auto it = std::find_if(packs.begin(), packs.end(),
                               [slot](const motion::MotionPack& p) { return p.archive_slot == slot; });
        if (it == packs.end()) {
            packs.push_back({slot, {}});
            it = std::prev(packs.end());
        }
        it->slots.push_back(static_cast<std::uint32_t>(m.mot_slot));
    }
    std::sort(packs.begin(), packs.end(),
              [](const motion::MotionPack& a, const motion::MotionPack& b) {
                  return a.archive_slot < b.archive_slot;
              });
    const auto groups = motion::bind_motion_groups(script, packs, archive_name, script_slot);
    for (const auto& g : groups) {
        if (detail != nullptr) {
            *detail += " motionGroup" + std::to_string(g.group) + "=" +
                (g.archive_slot ? "slot" + std::to_string(*g.archive_slot) : std::string{"unbound"}) +
                (g.exe_confirmed ? "(exe)" : "(data)");
        }
        if (!g.archive_slot) continue;
        for (auto& m : motions) {
            if (m.pack_slot != static_cast<int>(*g.archive_slot) || m.mot_slot < 0) continue;
            if (!m.actions.empty()) continue;  // first (lowest) group wins the label
            const auto id = static_cast<std::uint16_t>(g.group * 100U + static_cast<unsigned>(m.mot_slot));
            const auto actions = script.actions_for(id);
            if (actions.empty()) continue;
            std::string label = "act";
            bool loop = false;
            for (std::size_t k = 0U; k < actions.size(); ++k) {
                if (k == 6U) {
                    label += ",+" + std::to_string(actions.size() - 6U);
                    break;
                }
                label += (k == 0U ? " " : ",") + std::to_string(actions[k].action);
            }
            for (const auto& r : script.resources(actions.front().bank, actions.front().action)) {
                if (r.id == id && r.loop == 1U) loop = true;
            }
            if (loop) label += " loop";
            m.actions = label;
            m.name = label + " · " + m.name;
        }
    }
}

[[nodiscard]] bool player_archive(std::string_view name) noexcept {
    const auto slash = name.find_last_of("/\\");
    if (slash != std::string_view::npos) name.remove_prefix(slash + 1U);
    return name.size() >= 2U &&
           std::tolower(static_cast<unsigned char>(name[0])) == 'p' &&
           std::tolower(static_cast<unsigned char>(name[1])) == 'l';
}

// Drop the triangles of `objects` (MeshPrimitive::object_index) of one
// composite part; vertices stay so skinning and attachments keep their ranges.
std::size_t hide_part_objects(Session* session, std::size_t part_index,
                              std::span<const std::uint32_t> objects) {
    if (session == nullptr || part_index >= session->composite_parts.size()) return 0U;
    std::size_t begin = 0U;
    for (std::size_t part = 0U; part < part_index; ++part) {
        for (const auto& primitive : session->composite_parts[part].scene.meshes) {
            begin += primitive.mesh.vertices.size();
        }
    }
    std::vector<std::pair<std::size_t, std::size_t>> ranges;
    std::size_t cursor = begin;
    for (const auto& primitive : session->composite_parts[part_index].scene.meshes) {
        const auto count = primitive.mesh.vertices.size();
        for (const auto object : objects) {
            if (primitive.object_index == object) ranges.push_back({cursor, cursor + count});
        }
        cursor += count;
    }
    if (ranges.empty()) return 0U;
    const auto hidden = [&ranges](std::uint32_t vertex) {
        for (const auto& [lo, hi] : ranges) {
            if (vertex >= lo && vertex < hi) return true;
        }
        return false;
    };
    auto& indices = session->render_mesh.indices;
    auto& slots = session->render_triangle_texture_slots;
    const bool slotted = slots.size() * 3U == indices.size();
    std::vector<std::uint32_t> kept_indices;
    std::vector<std::uint32_t> kept_slots;
    std::size_t removed = 0U;
    for (std::size_t t = 0U; t + 2U < indices.size(); t += 3U) {
        if (hidden(indices[t]) || hidden(indices[t + 1U]) || hidden(indices[t + 2U])) {
            ++removed;
            continue;
        }
        kept_indices.insert(kept_indices.end(), indices.begin() + static_cast<std::ptrdiff_t>(t),
                            indices.begin() + static_cast<std::ptrdiff_t>(t + 3U));
        if (slotted) kept_slots.push_back(slots[t / 3U]);
    }
    indices = std::move(kept_indices);
    if (slotted) slots = std::move(kept_slots);
    return removed;
}

}  // namespace

std::unique_ptr<Session> assemble_pac(const Session& pac,
                                      AssemblyReport* report_out,
                                      std::string_view archive_name,
                                      std::size_t enemy_variant) noexcept {
    const Session* archives[] = {&pac};
    const std::string_view names[] = {archive_name};
    return assemble_archives(archives, names, report_out, enemy_variant);
}

std::unique_ptr<Session> assemble_archives(std::span<const Session* const> archives,
                                           std::span<const std::string_view> archive_names,
                                           AssemblyReport* report_out,
                                           std::size_t enemy_variant) noexcept {
    AssemblyReport report;
    try {
        if (archives.empty() || archives.size() != archive_names.size()) return nullptr;
        for (const auto* archive : archives) {
            if (archive == nullptr ||
                (archive->probe.format != Format::Pac && archive->probe.format != Format::Pnst)) {
                return nullptr;
            }
        }
        const Session& pac = *archives.front();
        const std::string_view archive_name = archive_names.front();
        std::vector<std::unique_ptr<Session>> nested;
        std::vector<Entry> entries;
        std::vector<std::uint32_t> effect_bank_slots;
        std::vector<motion::EffectResourceRef> effect_resources;
        std::vector<Session::EffectBank> effect_banks;
        for (std::size_t a = 0U; a < archives.size(); ++a) {
            const std::string prefix = a == 0U ? std::string{} : std::string{archive_names[a]} + "/";
            // Added archives keep their own container key so pairing never
            // crosses archives; archive 0 keeps "" for the player slot rule.
            collect(*archives[a], a, prefix, 0U, false, &nested, &entries, &report);
        }

        // Keep the direct FXBANK slot identity available to the runtime
        // bridge. `collect()` intentionally descends into the bank's PNST
        // children, so the nested V/P/E/G records must not be mistaken for a
        // new top-level resource slot. The slot number is provenance only;
        // resource resolution still uses the canonical kind/u16-id pair.
        // An added archive (a weapon) brings its bank along under a number of its
        // own: the player's class takes its effects from the weapon in hand.
        for (std::size_t a = 0U; a < archives.size(); ++a)
        for (const auto& child : archives[a]->children) {
            auto slot = slot_of(child);
            if (!slot.has_value() || child.source_bytes.empty()) continue;
            const auto kind = archive::classify_payload(
                child.source_bytes.data(), child.source_bytes.size());
            if (kind.format != Format::EffectBank) continue;
            if (a != 0U) *slot += static_cast<std::uint32_t>(a) * 0x100U;
            if (a == 0U && std::find(effect_bank_slots.begin(), effect_bank_slots.end(), *slot) ==
                effect_bank_slots.end()) {
                effect_bank_slots.push_back(*slot);
            }
            auto source = std::make_shared<std::vector<std::uint8_t>>(
                child.source_bytes.begin(), child.source_bytes.end());
            auto loaded = dmcresource::load_effect_bank(source, *slot);
            if (!loaded.has_value()) continue;
            const auto parsed = std::optional<effect_bank::Bank>{loaded->bank};
            Session::EffectBank retained = std::move(*loaded);
            if (a != 0U) retained.archive = std::string{archive_names[a]};
            effect_banks.push_back(std::move(retained));
            for (const auto& record : parsed->records) {
                const motion::EffectResourceRef resource{
                    record.kind,
                    record.id,
                    *slot,
                    motion::EvidenceStatus::EXE_AND_CORPUS_CONFIRMED};
                const auto duplicate = std::find_if(
                    effect_resources.begin(), effect_resources.end(),
                    [&resource](const motion::EffectResourceRef& candidate) {
                        return candidate.effect_kind == resource.effect_kind &&
                               candidate.effect_id == resource.effect_id &&
                               candidate.resource_slot == resource.resource_slot;
                    });
                if (duplicate == effect_resources.end()) {
                    effect_resources.push_back(resource);
                }
            }
        }

        const auto positions = motion::archive_variants(archive_name);
        const motion::ArchiveVariant* position =
            positions.empty() ? nullptr
                              : &positions[std::min(enemy_variant, positions.size() - 1U)];
        const motion::EnemyVariant* variant = position != nullptr ? position->enemy : nullptr;
        const std::uint32_t weapon_slot = variant == nullptr ? 0U
            : (position->alternate_weapon ? variant->weapon_slot_alt : variant->weapon_slot);
        const std::uint32_t cloth_count =
            variant == nullptr || (variant->cloth_only_first_variant && position->alternate_weapon)
                ? 0U
                : variant->cloth_count;
        if (position != nullptr) report.enemy_class = position->label;
        std::vector<std::unique_ptr<Session>> models;
        std::vector<std::string> model_names;
        bool beowulf_attached = false;  // plwp_fight on the body (below)
        std::vector<std::size_t> model_entry;
        std::vector<std::optional<std::size_t>> texture_for_model;
        std::vector<Session::MotionPayload> motions;
        // Who belongs to whom, for file_links.h: entries, and slots of the archive.
        std::vector<std::pair<std::uint32_t, std::uint32_t>> cloth_pairs;
        std::vector<std::pair<std::size_t, std::size_t>> shadow_pairs;
        struct HitFiles final {
            std::size_t model{};
            std::uint32_t attacks{}, shapes{};
        };
        std::optional<HitFiles> hit_files;

        for (std::size_t index = 0U; index < entries.size(); ++index) {
            const auto& entry = entries[index];
            if (entry.kind.format == Format::Mod && entry.effect_bank) {
                // Effect models (slash trails, sparks, bat particles) are
                // spawned by the effect system, not loaded as actor models.
                ++report.effect_models_skipped;
                continue;
            }
            if (entry.kind.format == Format::Mod && entry.archive != 0U &&
                entry.archive < archive_names.size() &&
                motion::motions_only_archive(archive_name, archive_names[entry.archive])) {
                // Added for its motions: its models are another actor.
                ++report.variant_models_skipped;
                continue;
            }
            if (entry.kind.format == Format::Mod && position != nullptr &&
                position->include_top_level_mod_count != 0U &&
                entry.archive == 0U && entry.container.empty()) {
                bool used = false;
                if (entry.slot) {
                    for (std::uint32_t s = 0U;
                         s < position->include_top_level_mod_count &&
                         s < position->include_top_level_mod_slots.size();
                         ++s) {
                        used = used || *entry.slot == position->include_top_level_mod_slots[s];
                    }
                }
                if (!used) {
                    // The MOD is still preserved/browsable as a PAC child. It is
                    // only excluded from this actor appearance because the
                    // archive contains mutually exclusive looks/equipment.
                    ++report.variant_models_skipped;
                    continue;
                }
            }
            if (entry.kind.format == Format::Mod && variant != nullptr && entry.archive == 0U &&
                entry.container.empty()) {
                // Shared enemy archive: keep only this class's body, cloth and weapon.
                bool used = entry.slot == variant->body_slot || entry.slot == weapon_slot;
                for (std::uint32_t c = 0U; c < cloth_count; ++c) {
                    used = used || entry.slot == variant->cloth[c].slot;
                }
                if (!used) {
                    ++report.variant_models_skipped;
                    continue;
                }
            }
            if (entry.kind.format == Format::Mod) {
                auto model = open_session(entry.name, entry.bytes->data(), entry.bytes->size());
                if (!model || !model->renderable) continue;
                models.push_back(std::move(model));
                model_names.push_back(entry.name);
                model_entry.push_back(index);
                std::optional<std::size_t> texture = texture_for(entries, index);
                if (position != nullptr && entry.archive == 0U &&
                    entry.container.empty() && entry.slot) {
                    for (std::uint32_t o = 0U;
                         o < position->texture_override_count &&
                         o < position->texture_overrides.size();
                         ++o) {
                        const auto& override = position->texture_overrides[o];
                        if (*entry.slot != override.model_slot) continue;
                        for (std::size_t t = 0U; t < entries.size(); ++t) {
                            if (entries[t].archive == 0U && entries[t].container.empty() &&
                                entries[t].slot == override.texture_slot &&
                                entries[t].kind.format == Format::Ptx) {
                                texture = t;
                                break;
                            }
                        }
                        break;
                    }
                }
                if (variant != nullptr && variant->texture_slot != motion::kNoEnemySlot &&
                    entry.archive == 0U && entry.container.empty() &&
                    entry.slot == variant->body_slot) {
                    for (std::size_t t = 0U; t < entries.size(); ++t) {
                        if (entries[t].archive == 0U && entries[t].container.empty() &&
                            entries[t].slot == variant->texture_slot &&
                            entries[t].kind.format == Format::Ptx) {
                            texture = t;
                        }
                    }
                }
                texture_for_model.push_back(texture);
            } else if (entry.kind.format == Format::Mot) {
                // Shared enemy archive: only the motion PACs this class reads.
                if (variant != nullptr && variant->motion_slots[0] != 0U && entry.archive == 0U &&
                    entry.depth == 1U && entry.container.rfind("slot_", 0) == 0U) {
                    std::uint32_t pack = 0U;
                    try {
                        pack = static_cast<std::uint32_t>(std::stoul(entry.container.substr(5U, 4U)));
                    } catch (...) {
                        pack = 0U;
                    }
                    const auto& wanted = variant->motion_slots;
                    if (std::find(wanted.begin(), wanted.end(), pack) == wanted.end()) {
                        ++report.variant_motions_skipped;
                        continue;
                    }
                }
                // A look with its own motion PACs (one actor of several).
                if (position != nullptr && position->motion_pack_count != 0U && entry.archive == 0U &&
                    entry.depth == 1U && entry.container.rfind("slot_", 0) == 0U) {
                    std::uint32_t pack = 0U;
                    try {
                        pack = static_cast<std::uint32_t>(std::stoul(entry.container.substr(5U, 4U)));
                    } catch (...) {
                        pack = 0U;
                    }
                    const auto* first = position->motion_packs.data();
                    const auto* last = first + position->motion_pack_count;
                    if (std::find(first, last, pack) == last) {
                        ++report.variant_motions_skipped;
                        continue;
                    }
                }
                // Weapon banks (pl000_00_N.pac) are labelled with their weapon.
                const auto bank = entry.archive < archive_names.size()
                    ? motion::weapon_motion_bank(archive_names[entry.archive])
                    : std::nullopt;
                Session::MotionPayload payload{
                    .name = bank ? std::string{bank->weapon_name} + " · " + entry.name
                                 : entry.name,
                    .bytes = *entry.bytes,
                    .bank = -1,
                    .index = -1,
                    .pack_slot = -1,
                    .mot_slot = -1,
                    .actions = {},
                    .script_links = {}};
                // Motion script address: pl000.pac slots 2/3/4 hold banks 0/1/2
                // (pl000_00_0..2), an added pl000_00_<N>.pac is bank N; the MOT
                // index is its slot.
                if (entry.slot) {
                    std::optional<std::size_t> script_bank;
                    if (entry.archive == 0U && player_archive(archive_name) && entry.depth == 1U) {
                        for (std::uint32_t k = 2U; k <= 4U; ++k) {
                            if (entry.container == archive::slot_filename(k, {Format::Pac, "PAC", "pac"}) + "/") {
                                script_bank = k - 2U;
                            }
                        }
                    } else if (entry.archive < archive_names.size() && entry.depth == 0U) {
                        script_bank = motion::player_motion_bank(archive_names[entry.archive]);
                    }
                    if (script_bank) {
                        payload.bank = static_cast<int>(*script_bank);
                        payload.index = static_cast<int>(*entry.slot);
                    }
                }
                if (entry.slot && entry.depth == 1U && entry.container.size() > 5U &&
                    entry.container.rfind("slot_", 0) == 0U) {
                    try {
                        payload.pack_slot = std::stoi(entry.container.substr(5U, 4U));
                        payload.mot_slot = static_cast<int>(*entry.slot);
                    } catch (...) {
                        payload.pack_slot = -1;
                    }
                }
                motions.push_back(std::move(payload));
            }
        }
        if (models.empty()) {
            report.detail = "PAC assembly: archive holds no renderable MOD";
            if (report_out != nullptr) *report_out = std::move(report);
            return nullptr;
        }

        std::unique_ptr<Session> assembled;
        if (models.size() == 1U) {
            assembled = std::move(models.front());
            if (const auto& entry = entries[model_entry.front()]; entry.archive == 0U && entry.container.empty()) {
                assembled->single_model_slot = entry.slot;
            }
            if (texture_for_model.front().has_value()) {
                const auto& ptx = entries[*texture_for_model.front()];
                if (spider::actions::attach_ptx(assembled.get(), ptx.name,
                                                ptx.bytes->data(), ptx.bytes->size())) {
                    ++report.textures_attached;
                }
            } else {
                ++report.textures_unpaired;
            }
        } else {
            std::vector<const Session*> parts;
            parts.reserve(models.size());
            for (const auto& model : models) parts.push_back(model.get());
            // -1: no inferred host; parts start in their source coordinates.
            assembled = spider::actions::compose_mod_sessions(parts, model_names, -1);
            if (!assembled) {
                report.detail = "PAC assembly: MOD parts could not be composed";
                if (report_out != nullptr) *report_out = std::move(report);
                return nullptr;
            }
            if (variant != nullptr) assembled->enemy_class = std::string{variant->class_name};

            // One PTX for every part (player PACs: slot 0) -> one shared bank.
            bool shared = texture_for_model.front().has_value();
            for (const auto& texture : texture_for_model) {
                shared = shared && texture == texture_for_model.front();
            }
            if (shared) {
                const auto& ptx = entries[*texture_for_model.front()];
                if (spider::actions::attach_ptx(assembled.get(), ptx.name,
                                                ptx.bytes->data(), ptx.bytes->size())) {
                    report.textures_attached = models.size();
                }
            } else {
                for (std::size_t part = 0U; part < texture_for_model.size(); ++part) {
                    if (!texture_for_model[part].has_value()) {
                        ++report.textures_unpaired;
                        continue;
                    }
                    const auto& ptx = entries[*texture_for_model[part]];
                    if (spider::actions::attach_ptx_to_part(
                            assembled.get(), static_cast<int>(part), ptx.name,
                            ptx.bytes->data(), ptx.bytes->size())) {
                        ++report.textures_attached;
                    }
                }
            }

            // Body: archive 0 top-level slot 1 for player PACs, else its first MOD.
            std::optional<std::size_t> body;
            std::optional<std::size_t> coat;
            const bool player = player_archive(archive_name);
            for (std::size_t part = 0U; part < model_entry.size(); ++part) {
                const auto& entry = entries[model_entry[part]];
                if (entry.archive != 0U) continue;
                if (!body && !player) body = part;
                if (!player || !entry.container.empty() || !entry.slot.has_value()) continue;
                if (*entry.slot == motion::kPlayerBodySlot) body = part;
                if (*entry.slot == motion::kPlayerCoatSlot) coat = part;
            }
            // IPlayer coat: top-level slot 12 hangs from body joint 3 (or
            // 3 + coat header +0x13 under the coat-joint EXE patch).
            if (body && coat) {
                const auto& coat_bytes = *entries[model_entry[*coat]].bytes;
                const auto body_joints =
                    assembled->composite_parts[*body].scene.nodes.size();
                const auto host = motion::player_coat_host_joint(coat_bytes, body_joints);
                // Coats take the joint; the amulet keeps its root's own place.
                const bool at_joint = !motion::player_amulet(coat_bytes);
                if (motion::attach_part_skeleton(assembled.get(), *body, *coat, host, at_joint)) {
                    ++report.attached_parts;
                    report.detail_attachments += " coat=slot12->bodyJoint" + std::to_string(host);
                    if (host != motion::kPlayerCoatHostJoint) {
                        report.detail_attachments += "(coat+0x13 patch)";
                    }
                    // Slot 15 node constraints (coat patch, hook 0x140215373).
                    for (const auto& e : entries) {
                        if (e.archive != 0U || !e.container.empty() ||
                            e.slot != motion::kPlayerCoatConstraintSlot) {
                            continue;
                        }
                        const auto constraints = motion::parse_coat_constraints(*e.bytes);
                        if (!constraints.empty() &&
                            motion::set_part_node_constraints(assembled.get(), *coat, constraints)) {
                            report.detail_attachments += " coatConstraints=" +
                                std::to_string(constraints.size()) + "(slot15)";
                        }
                        break;
                    }
                }
            }
            // Player devil-trigger / costume archives without the slot-12 coat
            // (pl005 ... pl025): each cloth MOD (a .clt follows it) hangs from
            // the body like the coat bank of draw 0x140218960, which roots the
            // DT cloth at body joint 3 (back) or 14 (hips). A cloth whose first
            // bone rises (wings) takes joint 3, one that hangs takes joint 14.
            if (player && body && !coat) {
                for (std::size_t part = 0U; part < model_entry.size(); ++part) {
                    if (part == *body) continue;
                    const auto& entry = entries[model_entry[part]];
                    if (entry.archive != 0U || !entry.container.empty() || !entry.slot) continue;
                    bool cloth = false;
                    for (const auto& other : entries) {
                        if (other.archive == 0U && other.container.empty() && other.slot &&
                            *other.slot == *entry.slot + 1U && other.kind.format == Format::Clt) {
                            cloth = true;
                        }
                    }
                    if (!cloth) continue;
                    const auto& nodes = assembled->composite_parts[part].scene.nodes;
                    const bool rises = nodes.size() > 1U && nodes[1].world.values[13] > 0.0F;
                    const std::uint32_t host = rises ? 3U : 14U;
                    if (host >= assembled->composite_parts[*body].scene.nodes.size()) continue;
                    if (motion::attach_part_skeleton(assembled.get(), *body, part, host, true)) {
                        ++report.attached_parts;
                        report.detail_attachments += " cloth slot" + std::to_string(*entry.slot) +
                            "->bodyJoint" + std::to_string(host);
                    }
                }
            }
            // Enemy node constraints (CEm028 init 0x140130480): top-level part
            // slots follow body joints node by node.
            for (std::size_t part = 0U; part < model_entry.size(); ++part) {
                const auto& entry = entries[model_entry[part]];
                if (entry.archive != 0U || !entry.container.empty() || !entry.slot) continue;
                const auto record = motion::enemy_constraints_for(archive_name, *entry.slot);
                if (!record) continue;
                for (std::size_t host = 0U; host < model_entry.size(); ++host) {
                    const auto& host_entry = entries[model_entry[host]];
                    if (host_entry.archive != 0U || !host_entry.container.empty() ||
                        host_entry.slot != record->body_slot) {
                        continue;
                    }
                    if (motion::attach_part_nodes(assembled.get(), host, part,
                                                  record->constraints)) {
                        ++report.attached_parts;
                        report.detail_attachments += " slot" + std::to_string(*entry.slot) +
                            "->bodyJoints(" + std::to_string(record->constraints.size()) + ")";
                    }
                    break;
                }
            }
            // Enemy class: cloth models on their body joints, weapon on joint 9.
            if (variant != nullptr) {
                std::optional<std::size_t> host;
                for (std::size_t part = 0U; part < model_entry.size(); ++part) {
                    const auto& entry = entries[model_entry[part]];
                    if (entry.archive == 0U && entry.container.empty() &&
                        entry.slot == variant->body_slot) {
                        host = part;
                    }
                }
                if (host) assembled->enemy_body_part = *host;
                for (std::size_t part = 0U; host && part < model_entry.size(); ++part) {
                    const auto& entry = entries[model_entry[part]];
                    if (entry.archive != 0U || !entry.container.empty() || !entry.slot) continue;
                    for (std::uint32_t c = 0U; c < cloth_count; ++c) {
                        if (*entry.slot != variant->cloth[c].slot) continue;
                        if (motion::attach_part_skeleton(assembled.get(), *host, part,
                                                         variant->cloth[c].host_joint,
                                                         variant->cloth_root_at_joint)) {
                            // Nodes of their own (Vanguard's sleeves).
                            if (const auto nodes = motion::enemy_constraints_for(archive_name, *entry.slot)) {
                                (void)motion::set_part_node_constraints(assembled.get(), part, nodes->constraints);
                            }
                            ++report.attached_parts;
                            report.detail_attachments += " cloth slot" + std::to_string(*entry.slot) +
                                "->bodyJoint" + std::to_string(variant->cloth[c].host_joint);
                        }
                    }
                    if (*entry.slot == weapon_slot &&
                        motion::attach_part_skeleton(
                            assembled.get(), *host, part, variant->weapon_joint, false,
                            motion::attach_local_matrix_zyx(variant->weapon_translation,
                                                            variant->weapon_rotation_zyx))) {
                        ++report.attached_parts;
                        assembled->enemy_weapon_part = part;
                        report.detail_attachments += " weapon slot" + std::to_string(*entry.slot) +
                            "->bodyJoint" + std::to_string(variant->weapon_joint);
                    }
                }
            }
            // PAC appearance companion attachments. CEm034 core equipment
            // now carries exact EXE-confirmed host joints and local records;
            // hair remains structural/corpus-confirmed.
            if (position != nullptr && position->part_attachment_count != 0U) {
                for (std::uint32_t a = 0U;
                     a < position->part_attachment_count &&
                     a < position->part_attachments.size();
                     ++a) {
                    const auto& attach = position->part_attachments[a];
                    std::optional<std::size_t> host;
                    std::optional<std::size_t> child;
                    for (std::size_t part = 0U; part < model_entry.size(); ++part) {
                        const auto& entry = entries[model_entry[part]];
                        if (entry.archive != 0U || !entry.container.empty() || !entry.slot) continue;
                        if (*entry.slot == attach.host_model_slot) host = part;
                        if (*entry.slot == attach.child_model_slot) child = part;
                    }
                    const auto offset = !attach.explicit_offset ? Matrix4{}
                        : attach.zyx_offset
                            ? motion::attach_local_matrix_zyx(
                                  attach.translation, attach.rotation_xyz_radians)
                            : motion::attach_local_matrix(
                                  attach.translation, attach.rotation_xyz_radians);
                    if (host && child &&
                        motion::attach_part_skeleton(
                            assembled.get(), *host, *child, attach.host_joint,
                            attach.root_local_identity, offset)) {
                        ++report.attached_parts;
                        const char* level = attach.exe_confirmed
                            ? " exe slot"
                            : (attach.structural_confirmed
                                   ? " structural slot"
                                   : " candidate slot");
                        report.detail_attachments +=
                            std::string{level} +
                            std::to_string(attach.child_model_slot) +
                            "->slot" + std::to_string(attach.host_model_slot) +
                            "/joint" + std::to_string(attach.host_joint);

                        const auto evidence = attach.exe_confirmed
                            ? EvidenceLevel::ExeConfirmed
                            : (attach.structural_confirmed
                                   ? EvidenceLevel::StructuralConfirmed
                                   : EvidenceLevel::Recognized);
                        const char* tag = attach.exe_confirmed
                            ? " [EXE_CONFIRMED]"
                            : (attach.structural_confirmed
                                   ? " [STRUCTURAL_CONFIRMED]"
                                   : " [SEMANTIC_CANDIDATE]");
                        assembled->inspection.root.properties.push_back({
                            "AppearanceAttachment",
                            "MOD slot" + std::to_string(attach.child_model_slot) +
                                " -> MOD slot" + std::to_string(attach.host_model_slot) +
                                " / body joint " + std::to_string(attach.host_joint) +
                                (attach.explicit_offset ? " / canonical local offset" : "") +
                                tag,
                            evidence});

                        if (attach.exe_confirmed) {
                            if (const auto* contract =
                                    motion::lady_component_contract_for_slot(
                                        attach.child_model_slot);
                                contract != nullptr) {
                                assembled->lady_component_bindings.push_back({
                                    *host,
                                    *child,
                                    contract->component,
                                    contract->model_slot,
                                    motion::LadyPlacementPreset::BodyStowed,
                                    motion::LadyControlDomain::BodyConstraint,
                                });
                            }
                        }
                    }
                }
                if (archive_name.find("em034") != std::string_view::npos) {
                    assembled->non_canonical_notes.push_back(
                        "em034 hair placement (slot 17/34 -> body joint 5) is "
                        "STRUCTURAL_CONFIRMED from retail UV, MOD bounds and pl002_01.clt; "
                        "exact CEm034 class-init code is not yet EXE_CONFIRMED.");
                    assembled->inspection.root.properties.push_back({
                        "LadyDynamicActors",
                        "slots25/26/30 remain PAC children: slot25 is CEm034Shl02; "
                        "slots26+30 are CEm034Shl03. They are spawned runtime actors, "
                        "not persistent body attachments. Shl03 slot30 uses the "
                        "EXE-confirmed per-frame five-bone straight tether; Shl02 "
                        "spawn pose is exact while post-spawn steering requires the "
                        "live gameplay target manager and is not fabricated standalone.",
                        EvidenceLevel::ExeAndCorpusConfirmed});
                    assembled->inspection.root.properties.push_back({
                        "LadyComponentRuntime",
                        "slots20..24 default to BodyStowed; preset1 is ActiveDeployed. "
                        "component3 preset1 uses CEm034+0x43C0 = body joint13 "
                        "world scaled by +0x4400 (update 0x140171240).",
                        EvidenceLevel::ExeConfirmed});
                }
            }
            // Chains (.clt text slots): player coat slot 12 <- slot 13, enemy
            // model slots per kEnemyClothSources; solver 0x1402C9450.
            {
                const auto clt_text = [&](std::uint32_t slot) -> std::string_view {
                    for (const auto& e : entries) {
                        if (e.archive != 0U || !e.container.empty() || e.slot != slot) continue;
                        const auto& bytes = *e.bytes;
                        if (bytes.empty() || bytes.front() != ';') return {};
                        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
                    }
                    return {};
                };
                for (std::size_t part = 0U; part < model_entry.size(); ++part) {
                    const auto& entry = entries[model_entry[part]];
                    if (entry.archive != 0U || !entry.container.empty() || !entry.slot) continue;
                    std::optional<std::uint32_t> clt_slot;
                    if (player && coat) {
                        if (part == *coat) clt_slot = motion::kPlayerCoatClothSlot;
                    } else {
                        clt_slot = motion::enemy_cloth_slot(archive_name, *entry.slot);
                    }
                    if (!clt_slot) continue;
                    const auto text = clt_text(*clt_slot);
                    if (text.empty()) continue;
                    // Chains with collision (0x1402CA2F0): IPlayer coats on the
                    // body capsules, CEm028 hair on the neck/head capsules.
                    std::span<const motion::ClothCapsule> capsules;
                    std::array<motion::ClothCapsule, 6> coat_capsules{};
                    if (player && coat) {
                        // Slot 15 may replace the shapes (coat patch).
                        std::span<const std::uint8_t> slot15;
                        for (const auto& e : entries) {
                            if (e.archive == 0U && e.container.empty() &&
                                e.slot == motion::kPlayerCoatConstraintSlot) {
                                slot15 = *e.bytes;
                            }
                        }
                        coat_capsules = motion::player_coat_capsules(slot15);
                        capsules = coat_capsules;
                        if (motion::player_amulet(*entry.bytes)) capsules = motion::kPlayerAmuletCapsules;
                    } else if (*entry.slot == 4U && *clt_slot == 7U &&
                               motion::enemy_constraints_for(archive_name, 4U).has_value()) {
                        capsules = motion::kEm028HairCapsules;
                    } else if (motion::body_capsule_coat(archive_name, *entry.slot)) {
                        // The same six body capsules (0x14058B260) as the player's coat.
                        capsules = motion::kPlayerCoatCapsules;
                    }
                    const auto nodes =
                        motion::attach_part_cloth(assembled.get(), part, text, 60U, capsules);
                    // The coat's motion states (slot 10 after the ff&A table).
                    if (nodes > 0U && player && coat && part == *coat) {
                        for (const auto& e : entries) {
                            if (e.archive != 0U || !e.container.empty() || e.slot != motion::kPlayerCoatStatesSlot ||
                                e.bytes == nullptr) {
                                continue;
                            }
                            if (auto states = motion::CoatStates::parse(*e.bytes)) {
                                const auto& cloth = assembled->composite_parts[part].placement.cloth;
                                if (cloth != nullptr) {
                                    assembled->coat_states =
                                        std::make_shared<const motion::CoatStates>(std::move(*states));
                                    assembled->coat_part = part;
                                    assembled->coat_base = cloth->params;
                                    assembled->coat_base_blocks = cloth->blocks;
                                    assembled->coat_state = 0;
                                    report.detail_attachments += " coat states slot10(" +
                                        std::to_string(assembled->coat_states->count()) + ")";
                                }
                            }
                        }
                    }
                    if (nodes > 0U) {
                        cloth_pairs.emplace_back(*entry.slot, *clt_slot);
                        ++report.cloth_parts;
                        report.detail_attachments += " cloth slot" + std::to_string(*entry.slot) +
                            "<-clt" + std::to_string(*clt_slot) + "(" + std::to_string(nodes) +
                            " nodes)";
                    }
                }
            }
            // Model objects the selected position does not draw (MOD object bit 0).
            if (position != nullptr && position->hide_count > 0U) {
                for (std::size_t part = 0U; part < model_entry.size(); ++part) {
                    const auto& entry = entries[model_entry[part]];
                    if (entry.archive != 0U || !entry.container.empty() ||
                        entry.slot != position->hide_slot) {
                        continue;
                    }
                    const auto hidden = hide_part_objects(
                        assembled.get(), part,
                        std::span<const std::uint32_t>{position->hide_objects.data(),
                                                       position->hide_count});
                    report.detail_attachments += " hidden slot" + std::to_string(*entry.slot) +
                        " objects(" + std::to_string(hidden) + " triangles)";
                }
            }
            // Added weapon archives: every MOD hangs from its record's joint.
            for (std::size_t a = 1U; body && a < archive_names.size(); ++a) {
                if (motion::beowulf_archive(archive_names[a])) {
                    // Beowulf: its nodes follow ten body joints (0x140229100).
                    std::vector<CompositeNodeConstraint> nodes;
                    for (const auto& [node, joint] : motion::kBeowulfNodeJoints) {
                        nodes.push_back({node, joint, Matrix4{}});
                    }
                    for (std::size_t part = 0U; part < model_entry.size(); ++part) {
                        if (entries[model_entry[part]].archive != a) continue;
                        if (motion::attach_part_nodes(assembled.get(), *body, part, nodes)) {
                            ++report.attached_parts;
                            beowulf_attached = true;
                            report.detail_attachments += " CPlWpFight->bodyJoints(10 nodes)";
                        }
                    }
                    continue;
                }
                const auto record = motion::weapon_record_for_archive(archive_names[a]);
                if (!record) continue;
                const auto offset = motion::weapon_offset_matrix(*record);
                const auto second = motion::weapon_second_part(record->class_name);
                if (const auto rule = motion::weapon_motion_rule(record->class_name)) {
                    for (const auto& e : entries) {
                        if (e.archive != a || e.kind.format != Format::Mot || e.depth != 1U || !e.slot ||
                            motion::slot_in_name(e.container) != rule->pack_slot) {
                            continue;
                        }
                        assembled->weapon_motions.push_back({record->class_name, static_cast<int>(*e.slot), *e.bytes});
                    }
                }
                // Where it rests: on the back, or - guns the game draws only in the
                // hand - in the hand.
                const auto bind_weapon = [&](std::size_t part) {
                    motion::WeaponBinding binding{part, record->class_name, 0U};
                    binding.rest = motion::weapon_state_record(record->class_name, 0U) != nullptr ? 0U : 40U;
                    binding.second = record->class_name == "CPlWpGun" && entries[model_entry[part]].slot == 1U;
                    if (record->class_name == "CPlWpLadyGun" && entries[model_entry[part]].slot == 4U) binding.after = 1U;
                    if (record->class_name == "CPlWpNewVergilSword") {
                        binding.lane = entries[model_entry[part]].slot == 1U ? 1U : 2U;
                    }
                    binding.rest = static_cast<std::uint8_t>(binding.rest + binding.after);
                    (void)motion::set_weapon_state(assembled.get(), binding, binding.rest);
                    assembled->weapon_bindings.push_back(binding);
                };
                for (std::size_t part = 0U; part < model_entry.size(); ++part) {
                    if (entries[model_entry[part]].archive != a) continue;
                    if (record->class_name == "CPlWpNunchaku" && entries[model_entry[part]].slot == 2U) {
                        // The chain between the rods hangs by the game's physics,
                        // which is not known: beside him it would only be wrong.
                        std::vector<std::uint32_t> objects;
                        for (const auto& mesh : assembled->composite_parts[part].scene.meshes) {
                            objects.push_back(static_cast<std::uint32_t>(mesh.object_index));
                        }
                        (void)hide_part_objects(assembled.get(), part, objects);
                        report.detail_attachments += " chain slot2 not shown on the body (open the weapon by itself to see it)";
                        continue;
                    }
                    if (second) {
                        // One MOD, two blades on their own nodes (0x140227CF0).
                        const std::array<CompositeNodeConstraint, 2> nodes{{
                            {second->first_node, record->joint, offset},
                            {second->second_node, second->joint,
                             motion::attach_local_matrix(second->translation,
                                                         second->rotation_xyz_radians)},
                        }};
                        if (motion::attach_part_nodes(assembled.get(), *body, part, nodes)) {
                            ++report.attached_parts;
                            bind_weapon(part);
                            report.detail_attachments += " " + std::string{record->class_name} +
                                "->bodyJoint" + std::to_string(record->joint) + "(node" +
                                std::to_string(second->first_node) + "+node" +
                                std::to_string(second->second_node) + ")";
                            continue;
                        }
                    }
                    if (motion::attach_part_skeleton(assembled.get(), *body, part,
                                                     record->joint, false, offset)) {
                        ++report.attached_parts;
                        bind_weapon(part);
                        report.detail_attachments += " " + std::string{record->class_name} +
                            "->bodyJoint" + std::to_string(record->joint);
                    }
                }
            }
        }

        // The player class's draw bits on the body (hands, Beowulf parts):
        // motion/object_visibility.h.
        if (const auto rule = motion::visibility_rule_for(archive_name); rule != motion::VisibilityRule::none) {
            for (std::size_t part = 0U; part < model_entry.size(); ++part) {
                const auto& entry = entries[model_entry[part]];
                if (entry.archive != 0U || !entry.container.empty() || entry.slot != motion::kPlayerBodySlot) continue;
                if (motion::install_object_visibility(assembled.get(), part, rule)) {
                    // Beowulf equipped (0x140212BE0 checks melee weapon 4): only with
                    // its model on the body, else the bare shins would show nothing.
                    if (beowulf_attached) motion::set_beowulf(assembled.get(), true);
                    std::string hidden;
                    for (const auto object : motion::hidden_objects(assembled.get())) {
                        hidden += (hidden.empty() ? "" : ",") + std::to_string(object);
                    }
                    report.detail_attachments += " drawBits=" +
                        std::string{rule == motion::VisibilityRule::dante ? "CPlDante" : "CPlNewVergil"} +
                        "(hidden objects " + hidden + ")";
                }
                break;
            }
        }

        // A part whose bones sit exactly on bones of the body (Vergil's
        // Beowulf, em035 slot 55: its nodes 1-10 on body joints 8, 9, 16, 17,
        // 18, 12, 13, 20, 21, 22, as the plwp_fight table 0x1404E0BD0 copies
        // them) follows those body joints, node by node.
        if (assembled->composite_parts.size() > 1U) {
            // The body: the free part (not hung from another) with the most bones.
            std::size_t host = 0U;
            std::size_t most = 0U;
            for (std::size_t part = 0U; part < assembled->composite_parts.size(); ++part) {
                const auto& candidate = assembled->composite_parts[part];
                if (candidate.placement.mode != CompositePlacementMode::SourceCoordinates) continue;
                if (candidate.scene.nodes.size() > most) {
                    most = candidate.scene.nodes.size();
                    host = part;
                }
            }
            const auto& body_nodes = assembled->composite_parts[host].scene.nodes;
            for (std::size_t part = 0U; part < assembled->composite_parts.size(); ++part) {
                const auto& child = assembled->composite_parts[part];
                if (part == host || child.placement.mode != CompositePlacementMode::SourceCoordinates ||
                    child.scene.nodes.size() < 3U || child.scene.nodes.size() >= body_nodes.size()) {
                    continue;
                }
                std::vector<CompositeNodeConstraint> nodes;
                bool all = true;
                for (std::uint32_t k = 1U; k < child.scene.nodes.size() && all; ++k) {
                    const auto& p = child.scene.nodes[k].world.values;
                    if (std::abs(p[12]) + std::abs(p[13]) + std::abs(p[14]) < 0.01F) { all = false; break; }
                    std::optional<std::uint32_t> joint;
                    for (std::uint32_t j = 1U; j < body_nodes.size(); ++j) {
                        const auto& q = body_nodes[j].world.values;
                        if (std::abs(p[12] - q[12]) + std::abs(p[13] - q[13]) + std::abs(p[14] - q[14]) < 0.01F) {
                            joint = j;
                            break;
                        }
                    }
                    if (!joint) { all = false; break; }
                    nodes.push_back({k, *joint, Matrix4{}});
                }
                if (!all || nodes.size() < 2U) continue;
                if (motion::attach_part_nodes(assembled.get(), host, part, nodes)) {
                    ++report.attached_parts;
                    report.detail_attachments += " part" + std::to_string(part) + "->bodyJoints(" +
                        std::to_string(nodes.size()) + " nodes on matching joints)";
                }
            }
        }

        assembled->effect_bank_slots = std::move(effect_bank_slots);
        assembled->effect_resources = std::move(effect_resources);
        assembled->effect_banks = std::move(effect_banks);

        // Texture scrolls (.tsc, CDrawUV): objects whose source flags carry a
        // scroll number move their UVs with the playback clock. A single model
        // is the session itself (no composite parts).
        const auto part_meshes = [&assembled](std::size_t part) -> const std::vector<MeshPrimitive>& {
            return assembled->composite_parts.empty() ? assembled->scene.meshes
                                                      : assembled->composite_parts[part].scene.meshes;
        };
        for (std::size_t part = 0U; part < model_entry.size(); ++part) {
            const auto& entry = entries[model_entry[part]];
            if (entry.archive != 0U || !entry.container.empty() || !entry.slot) continue;
            const auto tsc_slot = motion::tsc_slot_for(archive_name, *entry.slot);
            if (!tsc_slot) continue;
            std::vector<motion::ScrollRecord> records;
            for (const auto& e : entries) {
                if (e.archive != 0U || !e.container.empty() || e.slot != *tsc_slot) continue;
                records = motion::parse_tsc(
                    {reinterpret_cast<const char*>(e.bytes->data()), e.bytes->size()});
            }
            if (records.empty()) continue;
            const ModBytes view{entry.bytes->data(), entry.bytes->size()};
            const auto parsed = dmc::rengine::formats::mod::Parser::parse(view.span());
            if (!parsed.ok()) continue;
            const auto& objects = parsed.document.outer_models;
            std::size_t cursor = 0U;
            for (std::size_t p = 0U; p < part; ++p) {
                for (const auto& primitive : part_meshes(p)) {
                    cursor += primitive.mesh.vertices.size();
                }
            }
            std::size_t bound = 0U;
            for (const auto& primitive : part_meshes(part)) {
                const auto begin = cursor;
                const auto count = primitive.mesh.vertices.size();
                cursor += count;
                if (primitive.object_index >= objects.size()) continue;
                const auto& object = objects[primitive.object_index];
                const int number = motion::object_scroll_number(object.source_flags);
                if (number < 0) continue;
                const motion::ScrollRecord* record = nullptr;
                for (const auto& candidate : records) {
                    if (candidate.number == number) record = &candidate;
                }
                if (record == nullptr || primitive.mesh_index >= object.meshes.size()) continue;
                if (record->texture >= 0 &&
                    object.meshes[primitive.mesh_index].texture_slot !=
                        static_cast<std::uint16_t>(record->texture)) {
                    continue;
                }
                const auto& uv = assembled->render_mesh.uv0;
                if (begin + count > uv.size()) continue;
                motion::UvScrollBinding binding;
                binding.vertex_begin = begin;
                binding.rest_uv.assign(uv.begin() + static_cast<std::ptrdiff_t>(begin),
                                       uv.begin() + static_cast<std::ptrdiff_t>(begin + count));
                binding.record = *record;
                binding.state = motion::start_scroll(*record);
                // JntNo (type 10 facing): defaults to MOD +0x13, clamped to
                // the node count (0x14030AFC0).
                std::size_t node_begin = 0U;
                for (std::size_t p = 0U; p < part && !assembled->composite_parts.empty(); ++p) {
                    node_begin += assembled->composite_parts[p].scene.nodes.size();
                }
                const auto node_count = parsed.document.header.transform_domain_count;
                const auto joint = record->joint >= 0 && record->joint <= node_count
                    ? static_cast<std::size_t>(record->joint)
                    : static_cast<std::size_t>(parsed.document.header.default_joint_index());
                binding.joint_node = node_begin + joint;
                assembled->uv_scrolls.push_back(std::move(binding));
                ++bound;
            }
            if (bound > 0U) {
                ++report.uv_scroll_parts;
                report.detail_attachments += " tsc slot" + std::to_string(*entry.slot) +
                    "<-slot" + std::to_string(*tsc_slot) + "(" + std::to_string(bound) +
                    " meshes)";
            }
        }
        // SHW: a shadow belongs to one MOD of its archive and container, looked
        // up among all of them -- a look draws the shadows of its own models
        // only. The owner is the class's own pair (shadow_pairs) or, in order,
        // the MOD since the last run of SHWs with the same node count (header
        // +0x11) or one more. The hulls follow that model's joints.
        {
            std::vector<std::size_t> node_begin(models.size(), 0U);
            std::vector<std::size_t> node_count(models.size(), 0U);
            std::vector<std::shared_ptr<const motion::SkeletonRig>> rigs(models.size());
            if (models.size() == 1U) {
                node_count[0] = assembled->scene.nodes.size();
                rigs[0] = assembled->scene.rig;
            } else if (assembled->composite_parts.size() == models.size()) {
                std::size_t cursor = 0U;
                for (std::size_t part = 0U; part < models.size(); ++part) {
                    const auto& scene = assembled->composite_parts[part].scene;
                    node_begin[part] = cursor;
                    node_count[part] = scene.nodes.size();
                    rigs[part] = scene.rig;
                    cursor += scene.nodes.size();
                }
            }
            const auto mod_nodes = [&entries](std::size_t index) -> std::uint32_t {
                const auto& bytes = entries[index].bytes;
                return bytes != nullptr && bytes->size() > 0x11U ? (*bytes)[0x11] : 0U;
            };
            std::vector<bool> claimed(entries.size(), false);
            // The MOD entry an SHW entry casts for, by the order of the archive.
            const auto owner_entry = [&](std::size_t index, std::uint32_t nodes) -> std::optional<std::size_t> {
                const auto& shw = entries[index];
                const auto beside = [&](std::size_t k) {
                    return entries[k].archive == shw.archive && entries[k].container == shw.container;
                };
                // The MODs of the block: those after the run of SHWs before this one's.
                std::size_t block = 0U;
                bool in_run = true;
                for (std::size_t k = index; k-- > 0U;) {
                    if (!beside(k) || entries[k].effect_bank) continue;
                    if (entries[k].kind.format == Format::Mod) in_run = false;
                    if (entries[k].kind.format == Format::Shw && !in_run) {
                        block = k;
                        break;
                    }
                }
                for (std::uint32_t spare = 0U; spare < 2U; ++spare) {
                    for (std::size_t k = block; k < index; ++k) {
                        if (beside(k) && entries[k].kind.format == Format::Mod && !entries[k].effect_bank &&
                            !claimed[k] && mod_nodes(k) == nodes + spare) {
                            return k;
                        }
                    }
                }
                std::optional<std::size_t> nearest;
                for (std::size_t k = 0U; k < entries.size(); ++k) {
                    if (!beside(k) || entries[k].kind.format != Format::Mod || entries[k].effect_bank ||
                        mod_nodes(k) != nodes) {
                        continue;
                    }
                    if (!nearest || k < index) nearest = k;
                }
                return nearest;
            };
            for (std::size_t index = 0U; index < entries.size(); ++index) {
                const auto& entry = entries[index];
                if (entry.kind.format != Format::Shw || entry.effect_bank) continue;
                auto hulls = shadow::parse_hulls(entry.bytes->data(), entry.bytes->size());
                if (!hulls || hulls->hulls.empty()) continue;
                std::optional<std::size_t> source;
                if (position != nullptr && position->shadow_pair_count != 0U && entry.archive == 0U &&
                    entry.container.empty()) {
                    for (std::uint32_t s = 0U; s < position->shadow_pair_count; ++s) {
                        if (entry.slot != position->shadow_pairs[s].texture_slot) continue;
                        for (std::size_t k = 0U; k < entries.size(); ++k) {
                            if (entries[k].archive == 0U && entries[k].container.empty() &&
                                entries[k].slot == position->shadow_pairs[s].model_slot) {
                                source = k;
                            }
                        }
                    }
                } else {
                    source = owner_entry(index, hulls->node_count);
                    if (source) claimed[*source] = true;
                }
                if (!source) continue;
                std::optional<std::size_t> owner;
                for (std::size_t part = 0U; part < model_entry.size(); ++part) {
                    if (model_entry[part] == *source && rigs[part] != nullptr &&
                        rigs[part]->node_count() == node_count[part] &&
                        hulls->max_selector() < node_count[part]) {
                        owner = part;
                    }
                }
                if (!owner) continue;
                shadow::ShadowBinding binding;
                binding.name = entry.name;
                binding.node_begin = node_begin[*owner];
                binding.node_count = node_count[*owner];
                binding.rig = rigs[*owner];
                binding.hulls = std::move(*hulls);
                assembled->shadow_bindings.push_back(std::move(binding));
                shadow_pairs.emplace_back(*source, index);
                ++report.shadows_bound;
                report.detail_attachments += " " + entry.name + "->" + model_names[*owner];
            }
            // Collision handle (0x14005C260): the shape table of the top-level
            // archive and the index in the slot before it; attacks use the body
            // (first top-level MOD) bone matrices.
            for (std::size_t index = 0U; index < entries.size() && assembled->collision == nullptr; ++index) {
                const auto& shapes_entry = entries[index];
                if (shapes_entry.kind.format != Format::CollisionShapes || shapes_entry.archive != 0U ||
                    !shapes_entry.container.empty() || !shapes_entry.slot) {
                    continue;
                }
                const std::span<const std::uint8_t> shape_bytes{shapes_entry.bytes->data(),
                                                                shapes_entry.bytes->size()};
                const auto shapes = collision::parse_shapes(shape_bytes);
                const Entry* index_entry = nullptr;
                for (const auto& e : entries) {
                    if (e.archive != 0U || !e.container.empty() || !e.slot || *e.slot >= *shapes_entry.slot) continue;
                    if (index_entry == nullptr || *e.slot > *index_entry->slot) index_entry = &e;
                }
                if (index_entry == nullptr ||
                    !collision::looks_like_attack_index(
                        std::span<const std::uint8_t>{index_entry->bytes->data(), index_entry->bytes->size()},
                        shapes.size())) {
                    continue;
                }
                std::optional<std::size_t> owner;
                for (std::size_t part = 0U; part < model_entry.size(); ++part) {
                    const auto& model = entries[model_entry[part]];
                    if (model.archive != 0U || !model.container.empty()) continue;
                    if (!owner || model_entry[part] < model_entry[*owner]) owner = part;
                }
                if (!owner || node_count[*owner] == 0U) continue;
                auto binding = std::make_shared<collision::CollisionBinding>();
                hit_files = {model_entry[*owner], *index_entry->slot, *shapes_entry.slot};
                binding->name = index_entry->name + "+" + shapes_entry.name;
                binding->attacks = collision::parse_attack_index(
                    std::span<const std::uint8_t>{index_entry->bytes->data(), index_entry->bytes->size()});
                binding->shapes = shapes;
                binding->node_begin = node_begin[*owner];
                binding->node_count = node_count[*owner];
                assembled->collision = std::move(binding);
                report.detail_attachments += " collision slot" + std::to_string(*index_entry->slot) + "+slot" +
                    std::to_string(*shapes_entry.slot) + "->" + model_names[*owner] + "(" +
                    std::to_string(collision::collision_attack_ids(*assembled).size()) + " attacks)";
            }
        }

        report.models = models.size();

        // CEm034 dynamic Shl visuals are retained as latent source resources,
        // never as persistent composite parts. They are materialized only by
        // Script Play spawn events.
        if (archive_name.find("em034") != std::string_view::npos &&
            position != nullptr) {
            const auto first_slot =
                position->include_top_level_mod_count != 0U
                    ? position->include_top_level_mod_slots[0]
                    : 1U;
            const std::uint32_t equipment_ptx =
                first_slot == 32U ? 33U : 19U;

            const auto materialize_dynamic =
                [&](std::uint8_t actor,
                    std::uint32_t model_slot,
                    std::uint32_t ptx_slot,
                    bool exact_deformation) {
                    const decltype(entries)::value_type* model_entry_ptr = nullptr;
                    const decltype(entries)::value_type* ptx_entry_ptr = nullptr;
                    for (const auto& e : entries) {
                        if (e.archive != 0U || !e.container.empty() || !e.slot) {
                            continue;
                        }
                        if (*e.slot == model_slot &&
                            e.kind.format == Format::Mod) {
                            model_entry_ptr = &e;
                        }
                        if (*e.slot == ptx_slot &&
                            e.kind.format == Format::Ptx) {
                            ptx_entry_ptr = &e;
                        }
                    }
                    if (model_entry_ptr == nullptr) return;
                    auto source = open_session(
                        model_entry_ptr->name,
                        model_entry_ptr->bytes->data(),
                        model_entry_ptr->bytes->size());
                    if (!source || !source->renderable) return;
                    if (ptx_entry_ptr != nullptr) {
                        (void)spider::actions::attach_ptx(
                            source.get(),
                            ptx_entry_ptr->name,
                            ptx_entry_ptr->bytes->data(),
                            ptx_entry_ptr->bytes->size());
                    }

                    Session::LadyDynamicVisual visual;
                    visual.actor = actor;
                    visual.model_slot = model_slot;
                    visual.source_scene = source->scene;
                    visual.source_mesh = source->render_mesh;
                    visual.texture_slots =
                        source->render_triangle_texture_slots;
                    visual.textures = source->attached_textures;
                    visual.exact_deformation = exact_deformation;
                    assembled->lady_dynamic_visuals.push_back(
                        std::move(visual));
                };

            materialize_dynamic(2U, 25U, equipment_ptx, true);
            materialize_dynamic(3U, 26U, equipment_ptx, true);
            // slot30 is a five-node skinned tether. Its per-frame straight
            // chain matrices are EXE-confirmed and materialized by the
            // presentation layer using the retained canonical source scene.
            materialize_dynamic(3U, 30U, 29U, true);

            if (!assembled->lady_dynamic_visuals.empty()) {
                report.detail_attachments +=
                    " ladyDynamicLatent=" +
                    std::to_string(assembled->lady_dynamic_visuals.size());
            }
        }

        // Parse every top-level MotionScript before filtering the MOT library.
        // A script may target a component that is host-constrained in the rest
        // pose (CEm034 slot20); those MOTs still need to remain visible so the
        // user can launch them through the independent script controller.
        for (const auto& e : entries) {
            if (e.archive != 0U || !e.container.empty() || !e.slot ||
                e.kind.format != Format::MotionScript) {
                continue;
            }
            auto script = motion::MotionScriptFile::parse(
                std::span<const std::uint8_t>{e.bytes->data(), e.bytes->size()});
            if (!script) continue;
            report.detail_attachments += " motionScript=slot" + std::to_string(*e.slot) + "(" +
                std::to_string(script->bank_count()) + " banks)";
            auto shared = std::make_shared<const motion::MotionScriptFile>(std::move(*script));

            Session::MotionScriptRole role = Session::MotionScriptRole::Primary;
            const bool lady_archive =
                archive_name.find("em034") != std::string_view::npos;
            if (lady_archive && *e.slot == 12U) {
                role = Session::MotionScriptRole::LadyBody;
            } else if (lady_archive && *e.slot == 13U) {
                role = Session::MotionScriptRole::LadyComponent0;
            }

            assembled->motion_scripts.push_back({*e.slot, role, shared, static_cast<std::uint32_t>(e.archive)});

            // Motion-card action labels belong to the body/primary script.
            // Component0 has its own script button and must not overwrite the
            // body card's label.
            if (!shared->nested() &&
                role != Session::MotionScriptRole::LadyComponent0) {
                label_enemy_motions(*shared, archive_name, motions,
                                    &report.detail_attachments, *e.slot);
            }

            if (assembled->motion_script == nullptr ||
                role == Session::MotionScriptRole::LadyBody) {
                assembled->motion_script = shared;
            }
        }

        // Build the generic script->motion-pack reachability before pruning.
        // This preserves component-only MOTs (notably em034 slot11) while
        // retaining the old rule that unrelated, non-drivable packs stay out
        // of the motion strip.
        std::vector<motion::MotionPack> motion_packs;
        for (const auto& m : motions) {
            if (m.pack_slot < 0 || m.mot_slot < 0) continue;
            const auto pack_slot = static_cast<std::uint32_t>(m.pack_slot);
            auto it = std::find_if(
                motion_packs.begin(), motion_packs.end(),
                [pack_slot](const motion::MotionPack& p) {
                    return p.archive_slot == pack_slot;
                });
            if (it == motion_packs.end()) {
                motion_packs.push_back({pack_slot, {}});
                it = std::prev(motion_packs.end());
            }
            it->slots.push_back(static_cast<std::uint32_t>(m.mot_slot));
        }

        // Materialize exact per-MOT ScriptLinks once. UI and playback then
        // consume the same bank/action/state/lane authority instead of
        // independently re-solving a resource route on every tap.
        const bool lady_archive =
            archive_name.find("em034") != std::string_view::npos;
        for (std::size_t script_index = 0U;
             script_index < assembled->motion_scripts.size();
             ++script_index) {
            const auto& binding = assembled->motion_scripts[script_index];
            if (binding.script == nullptr) continue;

            auto groups = motion::bind_motion_groups(
                *binding.script, motion_packs, archive_name, binding.archive_slot);

            // em034_013 has a class-specific resource array independent of the
            // body script: bank4/group4 -> top-level PAC slot11.
            if (lady_archive &&
                binding.role == Session::MotionScriptRole::LadyComponent0) {
                groups.clear();
                motion::MotionGroupBinding g;
                g.group = 4U;
                g.archive_slot = 11U;
                g.exe_confirmed = true;
                for (const auto& m : motions) {
                    if (m.pack_slot == 11 && m.mot_slot >= 0) {
                        g.slots.push_back(
                            static_cast<std::uint32_t>(m.mot_slot));
                    }
                }
                groups.push_back(std::move(g));
            }

            for (const auto& group : groups) {
                if (!group.archive_slot) continue;
                for (auto& m : motions) {
                    if (m.pack_slot != static_cast<int>(*group.archive_slot) ||
                        m.mot_slot < 0 || m.mot_slot >= 100) {
                        continue;
                    }
                    const auto id = static_cast<std::uint16_t>(
                        group.group * 100U +
                        static_cast<std::uint16_t>(m.mot_slot));
                    const auto actions = binding.script->actions_for(id);
                    if (actions.empty()) continue;

                    const motion::ScriptAction* pick = &actions.front();
                    for (const auto& action : actions) {
                        if (action.bank == group.group &&
                            action.action ==
                                static_cast<std::size_t>(m.mot_slot)) {
                            pick = &action;
                            break;
                        }
                        if (action.bank == group.group &&
                            pick->bank != group.group) {
                            pick = &action;
                        } else if (action.action ==
                                       static_cast<std::size_t>(m.mot_slot) &&
                                   pick->action !=
                                       static_cast<std::size_t>(m.mot_slot)) {
                            pick = &action;
                        }
                    }

                    Session::MotionPayload::ScriptLink link;
                    link.script_index = script_index;
                    link.bank = pick->bank;
                    link.action = pick->action;
                    if (binding.role ==
                            Session::MotionScriptRole::LadyBody) {
                        if (const auto mapped =
                                motion::lady_state_for_body_script_action(
                                    pick->bank, pick->action);
                            mapped.has_value()) {
                            link.lady_state = mapped->state;
                            link.lady_lane_mask = mapped->lane_mask;
                        }
                    }
                    const bool duplicate = std::any_of(
                        m.script_links.begin(), m.script_links.end(),
                        [&](const Session::MotionPayload::ScriptLink& existing) {
                            return existing.script_index == link.script_index &&
                                   existing.bank == link.bank &&
                                   existing.action == link.action;
                        });
                    if (!duplicate) m.script_links.push_back(link);
                }
            }
        }

        report.motions = motions.size();
        {
            std::vector<Session::MotionPayload> drivable;
            drivable.reserve(motions.size());
            for (auto& m : motions) {
                // A look of one part does not list the motions of the others
                // (Lady's scripts also move a part that is let go of first).
                const bool lady = !assembled->lady_component_bindings.empty();
                const bool own = m.pack_slot >= 0 && assembled->composite_parts.size() > 1U &&
                                 motion::is_own_motion_pack(archive_name, static_cast<std::uint32_t>(m.pack_slot));
                if ((lady && !m.script_links.empty()) || own || motion::motion_can_drive(*assembled, m.bytes)) {
                    drivable.push_back(std::move(m));
                }
            }
            if (drivable.size() != motions.size()) {
                report.detail_attachments +=
                    " motionsHidden=" +
                    std::to_string(motions.size() - drivable.size());
            }
            motions = std::move(drivable);
            report.motions = motions.size();
        }
        assembled->motion_library = std::move(motions);
        if (std::any_of(motion::own_motions().begin(), motion::own_motions().end(), [&](const auto& own) {
                return motion::own_motion_of(archive_name, own.model_slot, 0, 0).has_value();
            })) {
            for (const auto& entry : entries) {
                if (entry.kind.format != Format::Mot || entry.archive != 0U || entry.depth != 1U || !entry.slot) continue;
                const auto pack = motion::slot_in_name(entry.container);
                if (!pack) continue;
                Session::MotionPayload file;
                file.name = entry.name;
                file.bytes = *entry.bytes;
                file.pack_slot = static_cast<int>(*pack);
                file.mot_slot = static_cast<int>(*entry.slot);
                assembled->own_motion_files.push_back(std::move(file));
            }
        }
        assembled->archive_name = std::string{archive_name};
        // One profile registry callback serves every archive. It installs
        // only EXE/corpus-confirmed data for the current profile; unknown
        // profiles remain effect-free until their provider is reversed.
        assembled->script_effect_bridge.prepare = motion::install_effect_bindings;
        assembled->children = pac.children;
        {
            // Only files that lie in the archive itself: those are listed.
            const auto child_at = [&](std::optional<std::uint32_t> slot) {
                for (std::size_t i = 0U; slot && i < assembled->children.size(); ++i)
                    if (slot_of(assembled->children[i]) == slot) return static_cast<int>(i);
                return -1;
            };
            const auto child_of = [&](std::size_t entry) {
                const auto& e = entries[entry];
                return e.archive == 0U && e.container.empty() ? child_at(e.slot) : -1;
            };
            auto& links = assembled->links;
            for (std::size_t part = 0U; part < model_entry.size() && part < texture_for_model.size(); ++part)
                if (texture_for_model[part]) file_links::add(links, child_of(model_entry[part]), child_of(*texture_for_model[part]), "its textures", "wears these textures");
            for (const auto& [model, shadow] : shadow_pairs) file_links::add(links, child_of(model), child_of(shadow), "its shadow", "casts this shadow");
            for (const auto& [model, cloth] : cloth_pairs) file_links::add(links, child_at(model), child_at(cloth), "how its loose parts hang and swing", "hangs and swings by these settings");
            if (assembled->coat_states != nullptr && assembled->coat_part && *assembled->coat_part < model_entry.size())
                file_links::add(links, child_of(model_entry[*assembled->coat_part]), child_at(motion::kPlayerCoatStatesSlot), "how it hangs in each move", "hangs by these settings");
            if (hit_files) {
                file_links::add(links, child_of(hit_files->model), child_at(hit_files->attacks), "its attacks", "attacks by this list");
                file_links::add(links, child_of(hit_files->model), child_at(hit_files->shapes), "its hit shapes", "hits and is hit with these shapes");
            }
            for (std::size_t part = 0U; part < assembled->composite_parts.size() && part < model_entry.size(); ++part) {
                const auto& placement = assembled->composite_parts[part].placement;
                if (placement.resolved && placement.host_part_index < model_entry.size())
                    file_links::add(links, child_of(model_entry[placement.host_part_index]), child_of(model_entry[part]), "hangs from it", "carries it");
            }
            if (!model_entry.empty()) {
                const std::size_t body = std::min(assembled->enemy_body_part.value_or(0U), model_entry.size() - 1U);
                const int owner = child_of(model_entry[body]);
                for (const auto& script : assembled->motion_scripts) file_links::add(links, owner, child_at(script.archive_slot), "its actions", "acts by this script");
                for (const auto& m : assembled->motion_library)
                    if (m.pack_slot >= 0) file_links::add(links, owner, child_at(static_cast<std::uint32_t>(m.pack_slot)), "its motions", "moves by these motions");
            }
        }
        // Children keep the offsets module_archive validated against the
        // source archive. Carry that archive's span separately: inspection.root
        // is the composed model (single MOD keeps its own span), and must not
        // be rewritten as the whole PAC for presentation/export.
        assembled->child_source_root = pac.inspection.root.source_span;
        if (!assembled->children.empty()) {
            assembled->capabilities |= capability(ResourceCapability::ChildResources);
        }
        {
            std::size_t placed = 0U;
            for (const auto& part : assembled->composite_parts) {
                if (part.placement.resolved &&
                    part.placement.mode == CompositePlacementMode::HostJointSkeleton) {
                    ++placed;
                }
            }
            for (auto& property : assembled->inspection.root.properties) {
                if (property.key != "placement") continue;
                property.value =
                    std::to_string(placed) + " host-joint attached; " +
                    std::to_string(assembled->composite_parts.size() - placed) +
                    " source-space";
                property.evidence = EvidenceLevel::DataConfirmed;
                break;
            }
        }
        if (position != nullptr) {
            assembled->inspection.root.properties.push_back({
                "PACAppearance", position->label, EvidenceLevel::DataConfirmed});
            if (position->include_top_level_mod_count != 0U) {
                std::string slots;
                for (std::uint32_t i = 0U;
                     i < position->include_top_level_mod_count &&
                     i < position->include_top_level_mod_slots.size();
                     ++i) {
                    if (!slots.empty()) slots += ",";
                    slots += std::to_string(position->include_top_level_mod_slots[i]);
                }
                assembled->inspection.root.properties.push_back({
                    "IncludedTopLevelMODSlots", slots,
                    EvidenceLevel::StructuralConfirmed});
                assembled->inspection.root.properties.push_back({
                    "OtherTopLevelMODs",
                    std::to_string(report.variant_models_skipped) +
                        " preserved as PAC children; not overlaid in this appearance",
                    EvidenceLevel::DataConfirmed});
            }
            if (position->texture_override_count != 0U) {
                std::string overrides;
                for (std::uint32_t i = 0U;
                     i < position->texture_override_count &&
                     i < position->texture_overrides.size();
                     ++i) {
                    if (!overrides.empty()) overrides += ", ";
                    overrides += "MOD slot" +
                        std::to_string(position->texture_overrides[i].model_slot) +
                        "->PTX slot" +
                        std::to_string(position->texture_overrides[i].texture_slot);
                }
                assembled->inspection.root.properties.push_back({
                    "AppearanceTexturePairing", overrides,
                    EvidenceLevel::DataConfirmed});
            }
        }
        report.detail =
            "PAC assembly (read-only): models=" + std::to_string(report.models) +
            " texturesAttached=" + std::to_string(report.textures_attached) +
            " texturesUnpaired=" + std::to_string(report.textures_unpaired) +
            " motions=" + std::to_string(report.motions) +
            " shadowRecords=" + std::to_string(report.shadows) +
            " shadowsBound=" + std::to_string(report.shadows_bound) +
            " cloth=" + std::to_string(report.cloth_parts) +
            " uvScroll=" + std::to_string(report.uv_scroll_parts) +
            " nestedArchives=" + std::to_string(report.nested_archives) +
            " attachedParts=" + std::to_string(report.attached_parts) +
            " effectModelsSkipped=" + std::to_string(report.effect_models_skipped) +
            (report.enemy_class.empty() ? std::string{}
                                        : " archiveVariant=" + report.enemy_class +
                                              " variantModelsSkipped=" +
                                              std::to_string(report.variant_models_skipped)) +
            " ptxPairing=" +
            (position != nullptr && position->texture_override_count != 0U
                 ? std::string{"explicit-appearance-override"}
                 : std::string{"nearest-preceding-in-container"}) +
            report.detail_attachments;
        if (!assembled->detail.empty()) assembled->detail += "\n";
        assembled->detail += report.detail;
        if (!assembled->trace.empty()) assembled->trace += "\n";
        assembled->trace += "[OK] native.pac.assembly";
        if (report_out != nullptr) *report_out = std::move(report);
        // The files it was put together from, for the file check.
        for (std::size_t a = 0U; a < archives.size(); ++a) {
            if (a == 0U) assembled->span_source = archives[a]->span_source;  // its files are the ones listed
            for (const auto& file : archives[a]->receipts) {
                if (a == 0U || file->role != "file") {
                    assembled->receipts.push_back(file);
                    continue;
                }
                auto added = std::make_shared<preflight::Receipt>(*file);
                added->role = "added archive";
                assembled->receipts.push_back(std::move(added));
            }
        }
        return assembled;
    } catch (...) {
        if (report_out != nullptr) {
            *report_out = {};
            report_out->detail = "PAC assembly failed";
        }
        return nullptr;
    }
}


}  // namespace dmcresource::pac_assembly

namespace dmcresource {

std::optional<Session::EffectBank> load_effect_bank(
    std::shared_ptr<const std::vector<std::uint8_t>> source, std::uint32_t slot) {
    if (!source) return std::nullopt;
    const auto parsed = effect_bank::parse_bank(
        std::span<const std::uint8_t>{source->data(), source->size()});
    if (!parsed.has_value()) return std::nullopt;
    Session::EffectBank retained;
    retained.resource_slot = slot;
    retained.source = std::move(source);
    retained.bank = *parsed;
    // E resolves T through the bank's own texture manager. Decode only those
    // exact T records once and retain their canonical ids; the live renderer
    // never substitutes an attached model texture.
    for (const auto& record : retained.bank.records) {
        if (record.kind != 'T') continue;
        const auto dds = effect_bank::texture_dds(record);
        if (dds.empty()) continue;
        const auto dds_bytes = std::span<const std::byte>{
            reinterpret_cast<const std::byte*>(dds.data()), dds.size()};
        const auto parsed_textures = texture_set::parse_dds(dds_bytes);
        if (!parsed_textures.ok()) continue;
        const auto* texture_slot = texture_set::find_slot(parsed_textures, 0U);
        if (texture_slot == nullptr) continue;
        Session::EffectTexture texture;
        texture.id = record.id;
        if (texture_set::decode_base_mip(dds_bytes, *texture_slot, &texture.image) &&
            texture.image.available()) {
            retained.textures.push_back(std::move(texture));
        }
    }
    // The models that mode 5 effects show, with the texture set beside them.
    for (const auto& record : retained.bank.records) {
        if (record.kind != 'M' || record.bytes.size() < 16U) continue;
        const bool efm = std::memcmp(record.bytes.data(), "EFM ", 4U) == 0;
        if (!efm && std::memcmp(record.bytes.data(), "MOD ", 4U) != 0) continue;
        auto shown = open_session(efm ? "effect.efm" : "effect.mod", record.bytes.data(), record.bytes.size());
        if (shown == nullptr || shown->render_mesh.indices.empty()) continue;
        if (record.companion.size() > 64U) {
            (void)spider::actions::attach_ptx(shown.get(), "effect.ptx", record.companion.data(), record.companion.size());
        }
        Session::EffectModel model;
        model.id = record.id;
        model.mesh = std::move(shown->render_mesh);
        model.triangle_textures = std::move(shown->render_triangle_texture_slots);
        model.textures = std::move(shown->attached_textures);
        retained.models.push_back(std::move(model));
    }
    return retained;
}

}  // namespace dmcresource
