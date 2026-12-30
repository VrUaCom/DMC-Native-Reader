#include "dmcresource/motion/action_effects.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <vector>

#include "dmcresource/matrix_ops.h"
#include "dmcresource/motion/enemy_effects.h"
#include "dmcresource/motion/motion_player.h"
#include "dmcresource/motion/own_motions.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/stage_room.h"

namespace dmcresource::motion {
namespace {

constexpr ActionEffect kRows[] = {
#define ACTION_EFFECT(stem, owner, script, bank, action, frame, every, until, kind, id, file, part, joint, follows, mode, \
                      choice, choices, offset)                                                                          \
    {stem, owner, script, bank, action, frame, every, until, kind, id, file, part, joint, follows, mode, choice, choices, offset},
#include "action_effects.inc"
#undef ACTION_EFFECT
};

constexpr std::array<float, 12> kOffsets[] = {
#define ACTION_EFFECT_OFFSET(...) {__VA_ARGS__},
#include "action_effects.inc"
#undef ACTION_EFFECT_OFFSET
};

constexpr ShotEffect kShots[] = {
#define SHOT_EFFECT(stem, owner, script, bank, action, frame, kind, id, length, first, count, ...) \
    {stem, owner, script, bank, action, frame, kind, id, length, first, count, {__VA_ARGS__}},
#include "shot_effects.inc"
#undef SHOT_EFFECT
};
constexpr ShotKey kShotKeys[] = {
#define SHOT_KEY(tick, x, y, z) {tick, {x, y, z}},
#include "shot_effects.inc"
#undef SHOT_KEY
};

// An aura stays on its joint for as long as the action plays.
constexpr float kFollowTicks = 36000.0F;

[[nodiscard]] bool has_stem(std::string_view name, std::string_view stem) noexcept {
    for (std::size_t start = 0U; start + stem.size() <= name.size(); ++start) {
        std::size_t i = 0U;
        while (i < stem.size() && std::tolower(static_cast<unsigned char>(name[start + i])) == stem[i]) ++i;
        if (i == stem.size()) return true;
    }
    return false;
}

[[nodiscard]] bool holds(const effect_bank::Bank& bank, char kind, std::uint16_t id) noexcept {
    return std::any_of(bank.records.begin(), bank.records.end(),
                       [kind, id](const effect_bank::Record& r) { return r.kind == kind && r.id == id; });
}

// World of node `joint` of the model in archive slot `slot`, when this look
// shows it.
[[nodiscard]] std::optional<Matrix4> joint_world(const Session& session, std::string_view file, std::uint8_t slot,
                                                 std::uint8_t joint) {
    std::size_t begin = 0U;
    if (session.composite_parts.empty()) {
        if (!file.empty() || session.single_model_slot != slot || joint >= session.scene.nodes.size()) return std::nullopt;
        return session.scene.nodes[joint].world;
    }
    for (const auto& part : session.composite_parts) {
        const std::size_t count = part.scene.nodes.size();
        // A part of an added archive carries that archive's name before its own.
        const bool added = part.name.find('/') != std::string::npos && !part.name.starts_with("slot_");
        if (slot_in_name(part.name) == std::uint32_t{slot} && added != file.empty() &&
            (file.empty() || has_stem(part.name, file))) {
            if (joint >= count || begin + joint >= session.scene.nodes.size()) return std::nullopt;
            return session.scene.nodes[begin + joint].world;
        }
        begin += count;
    }
    return std::nullopt;
}

// Where the enemy stands: the ground under its root, as far as the motion
// has carried it.
[[nodiscard]] std::optional<Matrix4> standing_place(const Session& session) {
    const RenderScene& scene = session.composite_parts.empty() ? session.scene : session.composite_parts.front().scene;
    std::size_t begin = 0U;
    std::size_t part = 0U;
    if (session.enemy_body_part && *session.enemy_body_part < session.composite_parts.size()) part = *session.enemy_body_part;
    for (std::size_t i = 0U; i < part; ++i) begin += session.composite_parts[i].scene.nodes.size();
    const auto& rest_scene = part == 0U ? scene : session.composite_parts[part].scene;
    Matrix4 out;
    out.values = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    if (rest_scene.nodes.empty() || begin >= session.scene.nodes.size()) return out;
    // A scene of one model keeps no rest of its own: its root starts at the origin.
    const bool alone = session.composite_parts.empty();
    const auto& now = session.scene.nodes[begin].world.values;
    const auto& rest = rest_scene.nodes.front().world.values;
    out.values[12] = now[12] - (alone ? 0.0F : rest[12]);
    out.values[14] = now[14] - (alone ? 0.0F : rest[14]);
    return out;
}

// The four ways the game takes a matrix (0x1402E7A90 / 0x1402E7DE0).
[[nodiscard]] Matrix4 taken(const Matrix4& m, std::uint8_t mode) noexcept {
    Matrix4 out = m;
    if (mode == 1U) {
        out.values = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F,
                      m.values[12], m.values[13], m.values[14], 1.0F};
    } else if (mode == 2U) {
        out.values[12] = out.values[13] = out.values[14] = 0.0F;
    } else if (mode == 3U) {
        for (std::size_t row = 0U; row < 3U; ++row) {
            const float x = m.values[row * 4U], y = m.values[row * 4U + 1U], z = m.values[row * 4U + 2U];
            const float length = std::sqrt(x * x + y * y + z * z);
            if (!(length > 1.0e-6F)) continue;
            for (std::size_t c = 0U; c < 3U; ++c) out.values[row * 4U + c] /= length;
        }
    }
    return out;
}

[[nodiscard]] std::optional<Matrix4> row_world(const Session& session, const ActionEffect& row) {
    auto world = row.part_slot == kWhereItStands ? standing_place(session) : joint_world(session, row.file, row.part_slot, row.joint);
    if (!world) return std::nullopt;
    world = taken(*world, row.mode);
    // What the class itself put before the joint's matrix (0x1402E7F60 / 0x1402E5DB1).
    if (row.offset >= 0 && static_cast<std::size_t>(row.offset) < std::size(kOffsets)) {
        const auto& o = kOffsets[row.offset];
        Matrix4 local;
        local.values = {o[0], o[1], o[2], 0.0F, o[3], o[4], o[5], 0.0F, o[6], o[7], o[8], 0.0F, o[9], o[10], o[11], 1.0F};
        Matrix4 out;
        if (!matrix_ops::multiply(local, *world, &out)) return std::nullopt;
        world = out;
    }
    return world;
}

[[nodiscard]] std::size_t row_index(const ActionEffect& row) noexcept {
    return static_cast<std::size_t>(&row - std::data(kRows));
}

}  // namespace

std::span<const ActionEffect> action_effects() noexcept { return kRows; }
std::span<const std::array<float, 12>> action_effect_offsets() noexcept { return kOffsets; }
std::span<const ShotEffect> shot_effects() noexcept { return kShots; }
std::span<const ShotKey> shot_keys() noexcept { return kShotKeys; }

std::array<float, 3> shot_place(const ShotEffect& shot, float ticks) noexcept {
    const auto keys = shot_keys().subspan(shot.first, shot.count);
    if (keys.empty()) return {};
    if (!(ticks > static_cast<float>(keys.front().tick))) return keys.front().at;
    for (std::size_t i = 1U; i < keys.size(); ++i) {
        const float from = static_cast<float>(keys[i - 1U].tick), to = static_cast<float>(keys[i].tick);
        if (ticks > to) continue;
        const float part = to > from ? (ticks - from) / (to - from) : 1.0F;
        std::array<float, 3> out{};
        for (std::size_t c = 0U; c < 3U; ++c) out[c] = keys[i - 1U].at[c] + (keys[i].at[c] - keys[i - 1U].at[c]) * part;
        return out;
    }
    return keys.back().at;
}

namespace {
// Dante's looks are played by one class with one script layout.
[[nodiscard]] std::string_view played_as(std::string_view archive_name) noexcept {
    for (const std::string_view look : {"pl011", "pl013", "pl015", "pl016", "pl018"}) {
        if (has_stem(archive_name, look)) return "pl000";
    }
    if (has_stem(archive_name, "pl023")) return "pl021";  // Vergil without his coat
    return archive_name;
}

struct ActionStart final {
    std::string_view stem;
    std::uint8_t bank;
    std::uint8_t action;
    std::uint16_t frame;
};
constexpr ActionStart kPlayerStarts[] = {
#define ACTION_START(stem, bank, action, frame) {stem, bank, action, frame},
#include "action_starts.inc"
#undef ACTION_START
};
}  // namespace

std::uint16_t action_start_frame(std::string_view archive_name, std::uint32_t script_slot, std::size_t bank,
                                 std::size_t action) noexcept {
    if (script_slot != 5U) return 0U;
    archive_name = played_as(archive_name);
    for (const auto& start : kPlayerStarts) {
        if (has_stem(archive_name, start.stem) && start.bank == bank && start.action == action) return start.frame;
    }
    return 0U;
}

std::span<const ActionEffect> action_effects_of(std::string_view archive_name) noexcept {
    archive_name = played_as(archive_name);
    // Rows of one archive lie together.
    const std::span<const ActionEffect> all{kRows};
    const auto first = std::find_if(all.begin(), all.end(),
                                    [archive_name](const auto& row) { return has_stem(archive_name, row.stem); });
    auto last = first;
    while (last != all.end() && last->stem == first->stem) ++last;
    return {first, last};
}

namespace {
[[nodiscard]] std::span<const ShotEffect> shot_effects_of(std::string_view archive_name) noexcept {
    archive_name = played_as(archive_name);
    const std::span<const ShotEffect> all{kShots};
    const auto first = std::find_if(all.begin(), all.end(), [archive_name](const auto& row) { return has_stem(archive_name, row.stem); });
    auto last = first;
    while (last != all.end() && last->stem == first->stem) ++last;
    return {first, last};
}
[[nodiscard]] std::size_t shot_index(const ShotEffect& shot) noexcept { return static_cast<std::size_t>(&shot - std::data(kShots)); }

constexpr std::uint32_t kRowKeys = 0x80000000U, kShotKeysFrom = 0xC0000000U;

// The motion went back while the runtime ran on (Lady's own bridge): what this
// table started is let go, and starts again.
void let_go(Session& session) {
    std::erase_if(session.enemy_effect_actors, [&session](const auto& entry) {
        if (entry.first < kRowKeys) return false;
        DynamicActorEvent out;
        out.kind = DynamicActorEventKind::Retire;
        out.actor = entry.first >= kShotKeysFrom ? kShotEffectActor : kActionEffectActor;
        out.actor_instance = entry.second;
        session.effect_runtime->apply_actor_event(out);
        return true;
    });
    session.shot_places.clear();
}

// The shots of this action: each on the way its shell took.
void shots_step(Session& session, const CurrentScriptAction& action, float frame) {
    for (const auto& shot : shot_effects_of(session.archive_name)) {
        const float ticks = frame - static_cast<float>(shot.frame);
        if (shot.script_slot != action.script_slot || shot.bank != action.bank || shot.action != action.action || ticks < 0.0F ||
            (!session.enemy_class.empty() && session.enemy_class != shot.owner)) {
            continue;
        }
        const auto key = kShotKeysFrom | static_cast<std::uint32_t>(shot_index(shot));
        const bool over = shot.length != 0U && ticks > static_cast<float>(shot.length);
        const auto known = std::ranges::find(session.shot_places, key, &std::pair<std::uint32_t, Matrix4>::first);
        if (over) {
            if (known == session.shot_places.end()) continue;
            const auto it = std::ranges::find(session.enemy_effect_actors, key, &std::pair<std::uint32_t, std::uint64_t>::first);
            if (it != session.enemy_effect_actors.end()) {
                DynamicActorEvent out;
                out.kind = DynamicActorEventKind::Retire;
                out.actor = kShotEffectActor;
                out.actor_state = static_cast<std::uint16_t>(shot_index(shot));
                out.actor_instance = it->second;
                out.script_frame = frame;
                session.effect_runtime->apply_actor_event(out);
            }
            continue;
        }
        // From where the character stood when it was let go.
        Matrix4 stood;
        if (known != session.shot_places.end()) {
            stood = known->second;
        } else {
            const auto place = standing_place(session);
            if (!place) continue;
            stood = *place;
            session.shot_places.emplace_back(key, stood);
        }
        const auto at = shot_place(shot, ticks);
        const auto& r = shot.turn;
        Matrix4 local;
        local.values = {r[0], r[1], r[2], 0.0F, r[3], r[4], r[5], 0.0F, r[6], r[7], r[8], 0.0F, at[0], at[1], at[2], 1.0F};
        Matrix4 world;
        if (!matrix_ops::multiply(local, stood, &world)) continue;
        emit_enemy_effect(session, kShotEffectActor, key, shot_index(shot), static_cast<float>(shot.frame), frame, world, kFollowTicks);
    }
}
}  // namespace

bool action_effects_match(const Session* session) noexcept {
    if (session == nullptr) return false;
    const auto owned = [session](const auto& row) { return session->enemy_class.empty() || session->enemy_class == row.owner; };
    return std::ranges::any_of(action_effects_of(session->archive_name), owned) ||
           std::ranges::any_of(shot_effects_of(session->archive_name), owned);
}

float last_effect_start(const Session& session, std::uint32_t script_slot, std::size_t bank, std::size_t action) noexcept {
    float last = -1.0F;
    const auto look = [&](const auto& rows) {
        for (const auto& row : rows) {
            if (row.script_slot != script_slot || row.bank != bank || row.action != action ||
                (!session.enemy_class.empty() && session.enemy_class != row.owner)) {
                continue;
            }
            last = std::max(last, static_cast<float>(row.frame));
        }
    };
    look(action_effects_of(session.archive_name));
    look(shot_effects_of(session.archive_name));
    return last;
}

bool install_action_effects(Session* session, std::span<const EffectBinding> own) {
    const auto rows = action_effects_of(session->archive_name);
    const auto common = stage_room::common_effect_host();
    const auto lender = stage_room::lender_host(session->archive_name);
    std::vector<EffectBinding> bindings{own.begin(), own.end()};
    std::erase_if(session->effect_resources,
                  [](const EffectResourceRef& r) { return r.resource_slot == kCommonEffectSlot || r.resource_slot == kLenderEffectSlot; });
    const auto add = [&](const auto& row, std::uint8_t actor, bool follows, std::size_t index) {
        if (!session->enemy_class.empty() && session->enemy_class != row.owner) return;
        std::optional<std::uint32_t> slot;
        for (const auto& bank : session->effect_banks) {
            if (holds(bank.bank, row.kind, row.id)) slot = bank.resource_slot;
        }
        for (const auto& [host, name] : {std::pair{lender.get(), kLenderEffectSlot}, std::pair{common.get(), kCommonEffectSlot}}) {
            if (slot || host == nullptr) continue;
            for (const auto& bank : host->effect_banks) {
                if (holds(bank.bank, row.kind, row.id)) slot = name;
            }
            if (slot) session->effect_resources.push_back({row.kind, row.id, name, EvidenceStatus::EXE_AND_CORPUS_CONFIRMED});
        }
        if (!slot) return;
        bindings.push_back({actor, row.kind, row.id, *slot,
                            follows ? RuntimeEffectParent::DynamicActor : RuntimeEffectParent::RuntimeMatrix,
                            static_cast<std::uint16_t>(index), 0xFFU, 0xFFU, 0xFFU,
                            EvidenceStatus::EXE_AND_CORPUS_CONFIRMED,
                            // What a shell carries goes with it.
                            actor == kShotEffectActor && follows ? EffectLifetimeRule::ParentActorRetire : EffectLifetimeRule::EffectCallback,
                            EvidenceStatus::EXE_CONFIRMED, std::span<const EffectChildRef>{}, 0U});
    };
    for (const auto& row : rows) add(row, kActionEffectActor, row.follows, row_index(row));
    for (const auto& shot : shot_effects_of(session->archive_name)) add(shot, kShotEffectActor, shot.length != 0U, shot_index(shot));
    if (bindings.empty()) return false;
    return set_script_effect_bindings(session, bindings);
}

void action_effects_step(Session* session, float frame) noexcept {
    if (session == nullptr || session->effect_runtime == nullptr || !std::isfinite(frame)) return;
    try {
        // Each time round the game may pick another of the effects that share
        // a start: here they take turns.
        if (frame < session->action_effect_frame) {
            ++session->action_effect_round;
            let_go(*session);
        }
        session->action_effect_frame = frame;
        const auto action = current_script_action(session);
        if (!action || action->archive != 0U) return;  // a weapon's own script starts none of these
        shots_step(*session, *action, frame);
        for (const auto& row : action_effects_of(session->archive_name)) {
            if (row.script_slot != action->script_slot || row.bank != action->bank || row.action != action->action ||
                frame < static_cast<float>(row.frame) ||
                (!session->enemy_class.empty() && session->enemy_class != row.owner) ||
                (row.choices > 1U && session->action_effect_round % row.choices != row.choice)) {
                continue;
            }
            const auto world = row_world(*session, row);
            if (!world) continue;
            const std::size_t starts =
                row.every == 0U ? 1U
                                : 1U + static_cast<std::size_t>(std::min(frame, static_cast<float>(row.until)) -
                                                                static_cast<float>(row.frame)) / row.every;
            // One that starts every tick: the latest ones, the first are long over.
            constexpr std::size_t kMostStarts = 1024U, kLatest = 240U;
            for (std::size_t i = starts > kLatest ? starts - kLatest : 0U; i < starts && i < kMostStarts; ++i) {
                const auto key = kRowKeys | static_cast<std::uint32_t>(row_index(row) * kMostStarts + i);
                emit_enemy_effect(*session, kActionEffectActor, key, row_index(row),
                                  static_cast<float>(row.frame) + static_cast<float>(i * row.every), frame, *world,
                                  kFollowTicks);
            }
        }
    } catch (...) {
    }
}

void action_effects_reset(Session* session) noexcept {
    if (session != nullptr) {
        session->enemy_effect_actors.clear();
        session->shot_places.clear();
    }
}

}  // namespace dmcresource::motion
