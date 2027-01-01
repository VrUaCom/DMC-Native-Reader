// The phone in a headset: the lenses' bend, the head, the eyes and the two
// pictures of one scene (spider/headset.h).
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <iostream>

#include "dmcresource/spider/headset.h"
#include "dmcresource/view_renderer.h"

using namespace dmcresource;
using namespace dmcresource::spider::headset;

namespace {

bool near(float a, float b, float by) { return std::fabs(a - b) <= by; }
bool near(const Vec3& a, const Vec3& b, float by) { return near(a.x, b.x, by) && near(a.y, b.y, by) && near(a.z, b.z, by); }
Vec3 middle(const Headset::Eyes& e) {
    return {(e.at[0].x + e.at[1].x) * 0.5F, (e.at[0].y + e.at[1].y) * 0.5F, (e.at[0].z + e.at[1].z) * 0.5F};
}

// The mean column of what is not the background in one half of the screen.
float column(const RgbaImage& image, int from, int to) {
    double sum = 0.0;
    int count = 0;
    for (int y = image.height * 2 / 5; y < image.height * 3 / 5; ++y)
        for (int x = from; x < to; ++x) {
            const auto* p = image.pixels.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)) * 4U;
            if (p[0] + p[1] + p[2] < 200) continue;
            sum += x - from;
            ++count;
        }
    assert(count > 20);
    return static_cast<float>(sum / count);
}

}  // namespace

int main() {
    const Screen screen{1200, 600, 8.0F, 8.0F};  // 150 x 75 mm
    const Lenses lenses{60.0F, 40.0F, 35.0F, 0.34F, 0.55F, 1.0F};
    const auto warp = bend(screen, lenses, 4096);
    const auto same = between({}, {});
    for (int i = 0; i < 9; ++i) assert(near(same[static_cast<std::size_t>(i)], i % 4 == 0 ? 1.0F : 0.0F, 1.0e-6F));
    assert(warp.centre_x[0] == 360.0F && warp.centre_x[1] == 840.0F && warp.centre_y == 600.0F - 32.0F * 8.0F);
    // A lens' middle is the picture's; out from it the picture is drawn in.
    for (int eye = 0; eye < 2; ++eye) {
        const float x = warp.centre_x[static_cast<std::size_t>(eye)];
        const auto at = seen_at(warp, eye, x, warp.centre_y, same);
        assert(at && near((*at)[0], 0.5F, 1.0e-5F) && near((*at)[1], 0.5F, 1.0e-5F));
        const auto a = seen_at(warp, eye, x + 60.0F, warp.centre_y, same), b = seen_at(warp, eye, x + 120.0F, warp.centre_y, same);
        assert(a && b && (*a)[0] > 0.5F && (*b)[0] - 0.5F > 2.0F * ((*a)[0] - 0.5F));
        const auto up = seen_at(warp, eye, x, warp.centre_y - 60.0F, same);
        assert(up && (*up)[1] < 0.5F);
    }
    assert(!seen_at(warp, 0, 0.0F, 599.0F, same));  // past the lens' edge
    // What the eye's picture shows at a tangent is where the glass shows it.
    {
        const float r = 100.0F * warp.tan_per_pixel[0], seen = r * (1.0F + 0.34F * r * r + 0.55F * r * r * r * r);
        const auto at = seen_at(warp, 1, warp.centre_x[1] - 100.0F, warp.centre_y, same);
        assert(at && near((0.5F - (*at)[0]) * static_cast<float>(warp.eye_width), seen * warp.focal, 0.05F));
    }
    assert(near(static_cast<float>(warp.eye_height) * 0.5F / warp.focal, warp.reach[1], 1.0e-4F));
    const auto small = bend(screen, lenses, 300);
    assert(std::max(small.eye_width, small.eye_height) <= 301 && near(small.reach[0], warp.reach[0], 1.0e-6F));
    // The head turned on to the right since: the middle shows what was to the right; up: what was above.
    auto late = seen_at(warp, 0, warp.centre_x[0], warp.centre_y, between({0.5F, 0.0F, 0.0F}, {0.4F, 0.0F, 0.0F}));
    assert(late && near((*late)[0], 0.5F + 0.5F * std::tan(0.1F) / warp.reach[0], 1.0e-4F) && near((*late)[1], 0.5F, 1.0e-4F));
    late = seen_at(warp, 0, warp.centre_x[0], warp.centre_y, between({0.5F, 0.0F, 0.0F}, {0.5F, 0.1F, 0.0F}));
    assert(late && (*late)[1] < 0.5F);
    // A screen that tells nothing of its size still gives numbers.
    assert(bend({1000, 500, 0.0F, NAN}, lenses, 1000).eye_width > 64);

    // ---- choices ----
    Headset set;
    const std::string first = set.text();
    assert(set.choices().items.size() == 5U);
    for (int id = 0; id < 5; ++id) {
        const auto before = set.choices().items[static_cast<std::size_t>(id)].label;
        set.press(id);
        assert(set.choices().items[static_cast<std::size_t>(id)].label != before);
    }
    const std::string changed = set.text();
    Headset again;
    for (const char* bad : {"", "9 9 9 9 9", "1 2", "a b c d e", "-1 0 0 0 0"}) { again.restore(bad); assert(again.text() == first); }
    again.restore(changed);
    assert(again.text() == changed && changed != first);
    again.press(-1);
    again.press(99);
    assert(again.text() == changed);

    // ---- the head ----
    Session model;
    model.renderable = true;
    model.capabilities = capability(ResourceCapability::Geometry);
    // A narrow upright board, 60 wide, at the origin, seen from both sides.
    model.render_mesh.vertices = {{-30.0F, 0.0F, 0.0F}, {30.0F, 0.0F, 0.0F}, {30.0F, 400.0F, 0.0F}, {-30.0F, 400.0F, 0.0F}};
    model.render_mesh.indices = {0U, 1U, 2U, 0U, 2U, 3U, 0U, 2U, 1U, 0U, 3U, 2U};
    assert(!set.worn() && set.tap(Headset::Tap::Once) == Headset::Step::None);
    assert(!set.enter(nullptr, 640, 480, 0.0F, 1.0F, 0U, {}) && set.render(&model, screen, 0U, false).width == 0);

    Headset head;
    head.restore("1 2 2 2 0");  // life size
    ViewControls controls;
    controls.fly = true;
    controls.eye = {0.0F, 200.0F, -400.0F};
    assert(head.enter(&model, 640, 480, 0.0F, 1.0F, 0U, controls) && head.worn());
    head.turn(2.0F, 0.0F, 0.0F);  // whichever way the phone faces at first is ahead
    auto e = head.eyes();
    assert(near(e.turn.yaw, 0.0F, 1.0e-5F) && near(middle(e), controls.eye, 0.01F));
    const Vec3 right = camera_basis(0.0F, 0.0F).right;
    assert(near((e.at[1].x - e.at[0].x) * right.x, 6.3F, 0.01F) && near(e.at[0].y, e.at[1].y, 1.0e-4F));
    // To the right lowers the yaw; the eyes go round the neck.
    head.turn(2.0F + 1.5707963F, 0.0F, 0.0F);
    e = head.eyes();
    assert(near(e.turn.yaw, -1.5707963F, 1.0e-4F));
    assert(near(middle(e), {8.0F * right.x, 200.0F, -408.0F}, 0.05F));
    // Leaned to the right, the right eye is the lower.
    head.turn(2.0F, 0.0F, 0.4F);
    e = head.eyes();
    assert(e.at[1].y < e.at[0].y);
    // Twice: ahead again.
    head.turn(3.0F, 0.0F, 0.0F);
    assert(head.tap(Headset::Tap::Once) == Headset::Step::PlayOrPause && head.tap(Headset::Tap::Held) == Headset::Step::NextMotion);
    assert(!near(head.eyes().turn.yaw, 0.0F, 0.5F) && head.tap(Headset::Tap::Twice) == Headset::Step::None);
    assert(near(head.eyes().turn.yaw, 0.0F, 1.0e-5F));

    // From an orbit one comes closer than its camera, never into the model.
    const auto orbit = session_camera_eye(&model, 640, 480, 0.0F, 0.0F, 1.0F, 0U, {});
    Headset other;
    other.restore("1 2 2 2 0");
    assert(orbit && other.enter(&model, 640, 480, 0.0F, 1.0F, 0U, {}));
    const float far_off = -orbit->z, closer = -middle(other.eyes()).z;
    assert(closer > 0.0F && near(far_off / closer, 1.8F, 0.01F));
    assert(other.enter(&model, 640, 480, 0.0F, 8.0F, 0U, {}) && near(far_off / -middle(other.eyes()).z, 2.4F, 0.01F));

    // ---- two pictures of one scene ----
    const auto picture = head.render(&model, screen, 0U, false);
    assert(picture.width == screen.width && picture.height == screen.height);
    const auto worn_as = bend(screen, {63.9F, 39.3F, 35.0F, 0.33582564F, 0.55348791F, 1.0F}, 800);  // the second Cardboard
    const float l = column(picture, 0, 600) + 0.5F - worn_as.centre_x[0], r = column(picture, 600, 1200) + 600.5F - worn_as.centre_x[1];
    // The board is 4 m ahead: the left eye has it to the right of its middle, the right eye to the left, alike.
    std::cout << "the board: " << l << " and " << r << " pixels from the lenses' middles\n";
    assert(l > 1.0F && r < -1.0F && near(l, -r, 0.6F));
    assert(near(l - r, 6.3F / 400.0F / worn_as.tan_per_pixel[0], 1.0F));
    // A step ahead is a metre of the scene, without a jump as the walking starts.
    const Vec3 before = middle(head.eyes());
    head.walk(0.0F, 0.0F, 0.0F);
    assert(near(middle(head.eyes()), before, 0.01F));
    head.walk(1.0F, 0.0F, 0.0F);
    assert(near(middle(head.eyes()), {before.x, before.y, before.z + 100.0F}, 0.01F));
    head.leave();
    assert(!head.worn() && head.render(&model, screen, 0U, false).width == 0);
    std::cout << "headset: ok\n";
}
