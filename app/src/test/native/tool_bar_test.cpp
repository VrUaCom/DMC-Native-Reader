// The bar of view tools every shell draws: which buttons, in which order.
#include "dmcresource/spider/tool_bar.h"

#undef NDEBUG
#include <cassert>
#include <iostream>
#include <memory>
#include <set>

using namespace dmcresource;
using namespace dmcresource::spider;

int main() {
    const auto idle = tool_bar(nullptr, {});
    assert(idle.size() == 1U && idle[0].id == Tool::open);

    Session model;
    auto maps = std::make_shared<UvGallery>();
    maps->maps.resize(1U);
    model.uv_gallery = maps;
    model.uv_map_index = 0U;  // the smallest session there is something to draw of
    const auto bar = tool_bar(&model, {});
    assert(!bar.empty() && (bar.front().id == Tool::reset || bar.front().id == Tool::export_png) && !bar.front().on);
    std::set<int> seen;
    int before = 0;
    for (const auto& button : bar) {
        assert(!button.glyph.empty() && !button.name.empty() && !button.help.empty());
        assert(button.name.size() <= 8U && button.help.find('\t') == std::string::npos);
        assert(seen.insert(static_cast<int>(button.id)).second);
        assert(static_cast<int>(button.id) > before);  // one order everywhere
        before = static_cast<int>(button.id);
        assert(button.id != Tool::open && button.id != Tool::hitboxes);  // nothing that this file has not
    }

    // Collision of a file without any: a message, nothing shown.
    assert(next_hitboxes(nullptr, HitboxView::hidden).view == HitboxView::hidden);
    const auto none = next_hitboxes(&model, HitboxView::hidden);
    assert(none.view == HitboxView::hidden && !none.message.empty());
    assert(next_hitboxes(&model, HitboxView::all).view == HitboxView::hidden);
    assert(toggle_body_collision(&model, HitboxView::body).view == HitboxView::hidden);
    assert(toggle_body_collision(&model, HitboxView::hidden).view == HitboxView::hidden);
    std::cout << "tool bar: ok\n";
}
