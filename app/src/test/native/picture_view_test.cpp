// Looking at a flat picture: whole at first, enlarged under the finger, never out of the view.
#include "dmcresource/picture_view.h"

#undef NDEBUG
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

using namespace dmcresource::picture_view;
using dmcresource::spider::touch::Finger;
using dmcresource::spider::touch::Phase;

namespace {
bool near(float a, float b) { return std::fabs(a - b) < 0.05F; }
}

int main() {
    const Size view{1000, 1600}, font{800, 8000};
    State state;
    auto at = place(state, view, font);
    assert(near(at.width, 160) && near(at.height, 1600) && near(at.x, 420) && near(at.y, 0));

    // Whole: nothing to move, nothing smaller.
    assert(!move(state, 50, 50, view, font) && !zoom_at(state, 0.5F, 500, 800, view, font));

    // Enlarged about a point: what is under it stays.
    const float under = (400 - at.y) / at.height;
    assert(zoom_at(state, 10, 500, 400, view, font));
    at = place(state, view, font);
    assert(near(at.width, 1600) && near((400 - at.y) / at.height, under));

    // Moved, up to the picture's edge.
    assert(move(state, 100, 0, view, font) && near(place(state, view, font).x, at.x + 100));
    assert(move(state, 1e6F, 1e6F, view, font));
    at = place(state, view, font);
    assert(near(at.x, 0) && near(at.y, 0));
    assert(!zoom_at(state, std::numeric_limits<float>::quiet_NaN(), 0, 0, view, font));
    (void)zoom_at(state, 1e9F, 0, 0, view, font);
    assert(near(place(state, view, font).width / 800, 16));  // a pixel over 16
    assert(place(state, Size{}, font).width == 0.0F && place(state, view, Size{}).width == 0.0F);

    // Two taps: a long page fills the width; two more: whole.
    const auto tap = [&](double t, float x, float y) {
        const std::vector<Finger> one{{1, x, y}};
        bool shown = touch(state, Phase::down, 1, one, t, 1, view, font);
        return touch(state, Phase::up, 1, one, t + 0.05, 1, view, font) || shown;
    };
    state = {};
    assert(!tap(1.0, 500, 800) && tap(1.2, 505, 802));
    assert(near(place(state, view, font).width, 1000) && near(place(state, view, font).x, 0));
    assert(!tap(5.0, 500, 800) && !tap(9.0, 500, 800) && tap(9.2, 500, 800));
    assert(near(place(state, view, font).height, 1600));

    // A pinch, then one finger goes on moving without a jump.
    std::vector<Finger> two{{1, 400, 800}, {2, 600, 800}};
    assert(!touch(state, Phase::down, 1, std::span{two}.first(1), 20, 1, view, font));
    assert(!touch(state, Phase::down, 2, two, 20.1, 1, view, font));
    two = {{1, 0, 800}, {2, 1000, 800}};
    assert(touch(state, Phase::move, -1, two, 20.2, 1, view, font) && near(state.zoom, 5));
    assert(!touch(state, Phase::up, 2, two, 20.3, 1, view, font));
    const float y = place(state, view, font).y;
    two = {{1, 0, 700}};
    assert(touch(state, Phase::move, -1, two, 20.4, 1, view, font) && near(place(state, view, font).y, y - 100));
    assert(!touch(state, Phase::up, 1, two, 20.5, 1, view, font) && near(state.zoom, 5));
    (void)touch(state, Phase::cancel, -1, {}, 21, 1, view, font);
    assert(state.fingers == 0);
    std::cout << "picture view: ok\n";
}
