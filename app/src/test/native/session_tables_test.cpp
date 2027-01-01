// The plain tables: a joint's turn comes back from its matrix, words and
// numbers pick joints, and what is not there is said, not made up.
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <iostream>
#include <random>
#include <string>

#include "dmcresource/resource_session.h"
#include "dmcresource/session_tables.h"

using namespace dmcresource;

namespace {

struct Rows { float m[3][3]; };
Rows times(const Rows& a, const Rows& b) {
    Rows out{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            for (int k = 0; k < 3; ++k) out.m[r][c] += a.m[r][k] * b.m[k][c];
    return out;
}
// Row vectors: about X, then Y, then Z.
Rows turned(float x, float y, float z) {
    constexpr float k = 0.017453292519943295F;
    const float cx = std::cos(x * k), sx = std::sin(x * k), cy = std::cos(y * k), sy = std::sin(y * k), cz = std::cos(z * k), sz = std::sin(z * k);
    const Rows a{{{1, 0, 0}, {0, cx, sx}, {0, -sx, cx}}}, b{{{cy, 0, -sy}, {0, 1, 0}, {sy, 0, cy}}}, c{{{cz, sz, 0}, {-sz, cz, 0}, {0, 0, 1}}};
    return times(times(a, b), c);
}
RenderNode node(const char* name, int parent, const Rows& turn, float scale, float x, float y, float z) {
    RenderNode out;
    out.name = name;
    out.parent = parent;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) out.world.values[static_cast<std::size_t>(r * 4 + c)] = turn.m[r][c] * scale;
    out.world.values[12] = x;
    out.world.values[13] = y;
    out.world.values[14] = z;
    return out;
}
bool has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

}  // namespace

int main() {
    std::mt19937 random{5};
    std::uniform_real_distribution<float> angle{-180.0F, 180.0F};
    for (int i = 0; i < 5000; ++i) {
        const auto want = turned(angle(random), i % 10 == 0 ? (i % 20 == 0 ? 90.0F : -90.0F) : angle(random), angle(random));
        const auto t = session_tables::turns_of(want.m);
        const auto got = turned(t.x, t.y, t.z);
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) assert(std::fabs(got.m[r][c] - want.m[r][c]) < 0.005F);
    }

    Session session;
    assert(session_tables::joints(session, "", 10).empty() && session_tables::motion_events(session, 0).empty() && session_tables::related_files(session).empty());
    const auto hip = turned(0, 30, 0), knee = times(turned(20, 0, 0), hip);
    session.scene.nodes = {node("Hip", -1, hip, 1.0F, 1, 2, 3), node("Left knee", 0, knee, 2.0F, 4, 5, 6)};
    const auto all = session_tables::joints(session, "", 10);
    assert(has(all, "0  Hip  parent none  place 1.00 2.00 3.00  turn 0.00 30.00 0.00\n"));
    assert(has(all, "1  Left knee  parent 0  place 4.00 5.00 6.00") && has(all, "to parent 20.00 0.00 0.00  scale 2.00 2.00 2.00"));
    assert(!has(session_tables::joints(session, "knee", 10), "Hip") && !has(session_tables::joints(session, "0", 10), "knee"));
    assert(has(session_tables::joints(session, "tail", 10), "numbers 0 to 1") && has(session_tables::joints(session, "", 1), "and 1 more"));

    // A motion no script plays, of bytes that are no motion.
    session.motion_library.push_back({.name = "slot_01.mot", .bytes = {1, 2, 3}, .actions = {}, .script_links = {}});
    const auto events = session_tables::motion_events(session, 0);
    assert(has(events, "slot_01.mot") && has(events, "No action script") && has(events, "blows and of sounds are not in the game's files"));
    std::cout << "session tables: ok\n";
}
