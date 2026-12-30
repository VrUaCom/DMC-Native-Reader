#include "dmcresource/spider/touch.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <tuple>

#include "dmcresource/camera_control.h"
#include "dmcresource/spider/camera.h"

namespace dmcresource::spider::touch {

std::vector<std::pair<Gesture, std::string>> gesture_list() {
    return {
        {kPan, "Two fingers drag \xE2\x80\x94 pan the camera; pinch \xE2\x80\x94 zoom (zoom and lens shown)"},
        {kDolly, "Hold one finger, slide another up / down on the other half \xE2\x80\x94 move the camera (distance shown)"},
        {kTwist, "Two fingers twist \xE2\x80\x94 turn the model in the room (the view when there is no room)"},
        {kClosePan, "Two fingers held together, dragged \xE2\x80\x94 move the camera up / down, left / right (no zoom)"},
        {kTurn, "Hold one finger, twist two others round it \xE2\x80\x94 turn the camera round the model / centre"},
        {kDoubleTap, "Double tap \xE2\x80\x94 reset the view; on the room floor: stand the model there"},
        {kTapPause, "Tap the model \xE2\x80\x94 pause / resume the animation"},
        {kFling, "Flick \xE2\x80\x94 the view keeps turning and slows down"},
        {kScrub, "Long press, then drag sideways \xE2\x80\x94 step through animation frames"},
        {kBone, "Long press \xE2\x80\x94 name and number of the joint under the finger"},
        {kEdgeMotion, "Swipe in from the left / right edge \xE2\x80\x94 previous / next animation"},
        {kThreeSwipe, "Three fingers sideways \xE2\x80\x94 previous / next position (enemy class, weapon, dress)"},
        {kTopUi, "Swipe down from the top of the view \xE2\x80\x94 hide / show the bars"},
        {kScreenshot, "Three-finger tap \xE2\x80\x94 save a PNG of the view"},
        {kFollow, "Four-finger tap \xE2\x80\x94 camera follows the model / stays in place"},
    };
}

namespace {

using view_gesture::angle_delta;

// Sizes in dp, times in seconds.
constexpr float kEdge = 48.0F, kStray = 8.0F, kSlop = 11.0F, kDoubleReach = 48.0F;
constexpr float kCloseMillimetres = 24.0F;
constexpr double kHoldAfter = 0.5, kSecondTap = 0.3, kQuick = 0.5, kPath = 0.1;

const Finger* find(std::span<const Finger> fingers, std::int64_t id) noexcept {
    const auto at = std::ranges::find(fingers, id, &Finger::id);
    return at == fingers.end() ? nullptr : &*at;
}

float between(const Finger& a, const Finger& b) noexcept { return std::hypot(b.x - a.x, b.y - a.y); }
float direction(const Finger& a, const Finger& b) noexcept { return std::atan2(b.y - a.y, b.x - a.x); }

std::string number(const char* format, float value) {
    char text[48];
    std::snprintf(text, sizeof text, format, static_cast<double>(value));
    return text;
}

std::string zoom_line(float zoom, const Surface& surface) {
    // 35 mm full frame: half its diagonal is 21.635 mm; the short side sees half a radian each way at zoom 1.
    const auto width = static_cast<float>(std::max(1, surface.width)), height = static_cast<float>(std::max(1, surface.height));
    const float mm = 21.635F * zoom / (std::tan(0.5F) * std::hypot(width, height) / std::min(width, height));
    return number(zoom >= 10.0F ? "%.1f\xC3\x97" : "%.2f\xC3\x97", zoom) + number(mm >= 20.0F ? "  %.0f mm" : "  %.1f mm", mm);
}

// DMC3 model units are read as centimetres (a character is about 175 tall).
std::string distance_line(float units, bool target) {
    const float metres = std::fabs(units) / 100.0F;
    const std::string text = metres >= 1.0F ? number(metres >= 100.0F ? "%.0f m" : metres >= 10.0F ? "%.1f m" : "%.2f m", metres)
                                            : number("%.0f cm", metres * 100.0F);
    if (target) return "Distance " + text;
    return std::string{"Camera moved "} + (units < -0.05F ? "\xE2\x88\x92" : units > 0.05F ? "+" : "") + text;
}

}  // namespace

bool Recogniser::busy() const noexcept { return spin_.active() || tap_waits_ || (down_ && most_ == 1 && !strayed_ && !held_); }
bool Recogniser::moving() const noexcept { return down_ || spin_.active(); }

void Recogniser::scrub() noexcept { scrubbing_ = down_ && most_ == 1; }

void Recogniser::clear() noexcept {
    *this = {};
    dmcresource::camera::end_touch();
}

void Recogniser::claim(const Host& host, View* view, std::vector<Event>* out) {
    if (claimed_) return;
    claimed_ = true;
    if (!host.take_camera) return;
    const auto taken = host.take_camera();
    if (!taken) return;
    const float room = view->orbit.room_yaw;
    view->orbit = *taken;
    view->orbit.zoom = std::clamp(view->orbit.zoom, view_gesture::kZoomMin, view_gesture::kZoomMax);
    view->orbit.room_yaw = room;
    view->dolly = 0.0F;
    touch_zoom_ = span_zoom_ = view->orbit.zoom;
    out->push_back({.act = Act::camera_taken});
}

void Recogniser::begin_multi(std::span<const Finger> fingers, std::int64_t skip) {
    float x = 0.0F, y = 0.0F;
    count_ = 0;
    const Finger *first = nullptr, *second = nullptr;
    for (const Finger& f : fingers) {
        if (f.id == skip) continue;
        x += f.x;
        y += f.y;
        ++count_;
        if (first == nullptr) first = &f;
        else if (second == nullptr) second = &f;
    }
    if (count_ == 0) return;
    mid_x_ = x / static_cast<float>(count_);
    mid_y_ = y / static_cast<float>(count_);
    if (second != nullptr) {
        angle_ = direction(*first, *second);
        span_ = between(*first, *second);
    }
}

void Recogniser::begin_pair(std::span<const Finger> fingers, const Surface& surface) {
    pair_ = Pair::undecided;
    pair_from_ = {fingers[0], fingers[1]};
    pair_close_ = between(fingers[0], fingers[1]) / std::max(0.1F, surface.per_mm) < kCloseMillimetres;
}

void Recogniser::begin_triple(std::span<const Finger> fingers, const Surface& surface) {
    triple_ = (surface.allowed & kTurn) != 0U ? Triple::undecided : Triple::normal;
    triple_from_ = {fingers[0], fingers[1], fingers[2]};
    camera3_ = Camera3::undecided;
    camera3_from_ = camera3_angle_ = direction(fingers[0], fingers[1]);
    camera3_y_ = exposure_y_ = mid_y_;
}

void Recogniser::end_readouts(std::vector<Event>* out) {
    if (pair_ == Pair::dolly || triple_ == Triple::turn || zoom_shown_) out->push_back({.act = Act::fade_readout});
    zoom_shown_ = false;
    pair_ = Pair::normal;
    triple_ = Triple::normal;
}

std::vector<Event> Recogniser::touch(Phase phase, std::int64_t changed, std::span<const Finger> fingers, double seconds,
                                     const Surface& surface, const Host& host, View* view) {
    if (phase != Phase::move) flat_count_ = 0U;
    std::vector<Event> out;
    if (view == nullptr) return out;
    if (phase == Phase::cancel || fingers.empty()) {
        end_readouts(&out);
        const bool was = scrubbing_;
        down_ = scrubbing_ = tap_waits_ = false;
        dmcresource::camera::end_touch();
        if (was) out.push_back({.act = Act::scrub_end});
        out.push_back({.act = Act::moved});
        return out;
    }
    const float density = std::max(0.1F, surface.density);
    const auto allowed = [&](Gesture g) { return (surface.allowed & g) != 0U; };

    if (phase == Phase::down && fingers.size() == 1U) {
        const Finger& f = fingers.front();
        const bool tapped = tap_waits_ && seconds - tap_at_ <= kSecondTap && std::hypot(f.x - tap_x_, f.y - tap_y_) < kDoubleReach * density;
        // A tap that was still waiting for a second one, somewhere else.
        if (tap_waits_ && !tapped) out.push_back({.act = Act::tap, .x = tap_x_, .y = tap_y_, .value = camera_ ? 1.0F : 0.0F});
        tap_waits_ = false;
        spin_ = {};
        down_ = true;
        camera_ = camera::finder_on();
        claimed_ = strayed_ = held_ = scrubbing_ = shift_taken_ = turned_ = camera3_used_ = zoom_shown_ = false;
        second_ = tapped;
        most_ = 1;
        turning_ = f.id;
        last_x_ = down_x_ = f.x;
        last_y_ = down_y_ = f.y;
        down_at_ = seconds;
        shift_ = 0.0F;
        pair_ = Pair::normal;
        triple_ = Triple::normal;
        touch_zoom_ = view->orbit.zoom;
        path_.assign(1U, {seconds, f.x, f.y});
        dmcresource::camera::end_touch();
        const float edge = kEdge * density;
        const auto width = static_cast<float>(surface.width);
        edge_ = camera_ && f.x > width - edge && f.y >= edge    ? Edge::focus
                : allowed(kTopUi) && f.y < edge                 ? Edge::top
                : allowed(kEdgeMotion) && f.x < edge            ? Edge::left
                : allowed(kEdgeMotion) && f.x > width - edge    ? Edge::right
                                                                : Edge::none;
        if (tapped && edge_ == Edge::none && !surface.flat && (camera_ || allowed(kDoubleTap))) {
            strayed_ = true;  // spent: no third tap, no long press
            out.push_back({.act = Act::double_tap, .x = f.x, .y = f.y, .value = camera_ ? 1.0F : 0.0F});
        }
        return out;
    }
    if (!down_) return out;

    if (phase == Phase::down) {
        most_ = std::max(most_, static_cast<int>(fingers.size()));
        if (scrubbing_) out.push_back({.act = Act::scrub_end});
        scrubbing_ = false;
        edge_ = Edge::none;
        if (const Finger* f = find(fingers, turning_)) { last_x_ = f->x; last_y_ = f->y; }
        begin_multi(fingers, -1);
        if (fingers.size() == 2U) {
            begin_pair(fingers, surface);
            many_x_ = mid_x_;
            many_y_ = mid_y_;
        } else {
            many_x_ = mid_x_;
            many_y_ = mid_y_;
            end_readouts(&out);
            if (fingers.size() == 3U) begin_triple(fingers, surface);
        }
        return out;
    }

    if (phase == Phase::move) {
        if (surface.flat) {
            move_flat(fingers, surface, view, &out);
            return out;
        }
        if (fingers.size() >= 2U) {
            move_many(fingers, surface, host, view, &out);
        } else if (const Finger* f = find(fingers, turning_)) {
            path_.push_back({seconds, f->x, f->y});
            while (path_.size() > 2U && seconds - path_.front().at > kPath) path_.erase(path_.begin());
            move_one(*f, surface, host, view, &out);
        }
        return out;
    }

    // Phase::up
    const Finger* lifted = find(fingers, changed);
    if (fingers.size() > 1U) {
        // The finger that stays becomes the one that turns, from where it is.
        if (fingers.size() >= 3U && !shift_taken_) {
            shift_ = mid_x_ - many_x_;  // before the middle jumps
            shift_taken_ = true;
        }
        if (changed == turning_) turning_ = fingers[lifted == &fingers[0] ? 1U : 0U].id;
        if (const Finger* f = find(fingers, turning_)) {
            last_x_ = f->x;
            last_y_ = f->y;
            path_.assign(1U, {seconds, f->x, f->y});
        }
        if (fingers.size() <= 3U) end_readouts(&out);
        if (fingers.size() > 2U) {
            begin_multi(fingers, changed);
            span_zoom_ = view->orbit.zoom;
        } else if (most_ >= 3) {
            begin_multi(fingers, changed);
        }
        return out;
    }
    end_readouts(&out);
    down_ = false;
    dmcresource::camera::end_touch();
    finish(lifted != nullptr ? *lifted : fingers.front(), seconds, surface, view, &out);
    out.push_back({.act = Act::moved});
    return out;
}

void Recogniser::move_one(const Finger& f, const Surface& surface, const Host& host, View* view, std::vector<Event>* out) {
    const float density = std::max(0.1F, surface.density);
    const float from_x = f.x - down_x_, from_y = f.y - down_y_;
    if (std::hypot(from_x, from_y) > kStray * density) strayed_ = true;
    if (edge_ != Edge::none && most_ == 1 && std::hypot(from_x, from_y) > 16.0F * density) {
        // Not the edge's swipe after all: it turns the view like any drag.
        const bool along = edge_ == Edge::top     ? from_y > std::fabs(from_x)
                           : edge_ == Edge::left  ? from_x > std::fabs(from_y)
                           : edge_ == Edge::focus ? std::fabs(from_y) > std::fabs(from_x)
                                                  : -from_x > std::fabs(from_y);
        if (!along) edge_ = Edge::none;
    }
    const float dx = f.x - last_x_, dy = f.y - last_y_;
    if (edge_ == Edge::focus && most_ == 1) {
        // Up focuses farther, down nearer: a screen's height is about twenty times the distance.
        const float steps = -dy / static_cast<float>(std::max(1, surface.height)) * 3.0F;
        if (std::fabs(steps) > 0.0005F) {
            out->push_back({.act = Act::say, .line = camera::focus_message(camera::turn_focus_ring(steps))});
            out->push_back({.act = Act::moved});
        }
    } else if (scrubbing_) {
        if (dx != 0.0F) out->push_back({.act = Act::scrub, .value = dx / (3.2F * density)});
    } else if (edge_ == Edge::none) {
        if (strayed_) claim(host, view, out);
        if (view_gesture::drag(view->orbit, dx, dy)) out->push_back({.act = Act::moved});
    }
    last_x_ = f.x;
    last_y_ = f.y;
}

// The UV layout: one finger moves it, two enlarge it about their middle.
void Recogniser::move_flat(std::span<const Finger> fingers, const Surface& surface, View* view, std::vector<Event>* out) {
    const std::size_t count = std::min<std::size_t>(fingers.size(), 2U);
    if (count == 0U) return;
    const float x = count == 2U ? (fingers[0].x + fingers[1].x) * 0.5F : fingers[0].x;
    const float y = count == 2U ? (fingers[0].y + fingers[1].y) * 0.5F : fingers[0].y;
    const float span = count == 2U ? std::max(1.0F, between(fingers[0], fingers[1])) : 0.0F;
    if (flat_count_ == count) {
        bool moved = view_gesture::pan(view->orbit, x - flat_x_, y - flat_y_, surface.width, surface.height);
        if (count == 2U && flat_span_ > 0.0F && span != flat_span_) {
            const float before = view->orbit.zoom;
            view->orbit.zoom = view_gesture::pinch_zoom(before, span / flat_span_);
            const float left = before > 0.0F ? 1.0F - view->orbit.zoom / before : 0.0F;
            (void)view_gesture::pan(view->orbit, (x - static_cast<float>(surface.width) * 0.5F) * left,
                                    (y - static_cast<float>(surface.height) * 0.5F) * left, surface.width, surface.height);
            moved = true;
        }
        if (moved) out->push_back({.act = Act::moved});
    }
    flat_count_ = count;
    flat_x_ = x;
    flat_y_ = y;
    flat_span_ = span;
}

void Recogniser::decide_pair(std::span<const Finger> fingers, const Surface& surface, const Host& host, View* view, std::vector<Event>* out) {
    const Finger *a = find(fingers, pair_from_[0].id), *b = find(fingers, pair_from_[1].id);
    if (a == nullptr || b == nullptr) {
        pair_ = Pair::normal;
        return;
    }
    const float slop = kSlop * std::max(0.1F, surface.density);
    const float moved_a = between(pair_from_[0], *a), moved_b = between(pair_from_[1], *b);
    if (moved_a < slop && moved_b < slop) return;
    const auto settle = [&](Pair pair) {
        pair_ = pair;
        span_zoom_ = view->orbit.zoom;
        begin_multi(fingers, -1);  // from here, without a jump
        out->push_back({.act = Act::drop_readout});
    };
    if (pair_close_ && (surface.allowed & kClosePan) != 0U) {
        // Held together and moving as one; spreading apart is still a pinch.
        const float travel = std::hypot((a->x + b->x - pair_from_[0].x - pair_from_[1].x) * 0.5F,
                                        (a->y + b->y - pair_from_[0].y - pair_from_[1].y) * 0.5F);
        if (std::fabs(between(*a, *b) - between(pair_from_[0], pair_from_[1])) < 0.6F * travel) return settle(Pair::close_pan);
    }
    const bool first = moved_a >= slop, second = moved_b >= slop;
    const Finger &held = first ? *b : *a, &dragged = first ? *a : *b, &from = first ? pair_from_[0] : pair_from_[1];
    const float half = static_cast<float>(surface.width) * 0.5F;
    if ((surface.allowed & kDolly) != 0U && first != second && (held.x < half) != (dragged.x < half) &&
        std::fabs(dragged.y - from.y) > 1.4F * std::fabs(dragged.x - from.x) && host.camera_metrics &&
        dmcresource::camera::claim_gesture(dmcresource::camera::Gesture::Dolly)) {
        pair_ = Pair::dolly;
        hold_id_ = held.id;
        drag_id_ = dragged.id;
        drag_y_ = from.y;
        std::tie(dolly_base_, dolly_limit_) = host.camera_metrics();
        return;
    }
    settle(Pair::normal);
}

void Recogniser::move_dolly(std::span<const Finger> fingers, const Surface& surface, View* view, std::vector<Event>* out) {
    const Finger *held = find(fingers, hold_id_), *dragged = find(fingers, drag_id_);
    if (held == nullptr || dragged == nullptr) return;
    const auto side = static_cast<float>(std::max(1, std::min(surface.width, surface.height)));
    // Up is forward.
    view->dolly = dmcresource::camera::dolly_step(view->dolly, (drag_y_ - dragged->y) / (0.5F * side), dolly_limit_);
    drag_y_ = dragged->y;
    // A model has a distance; a stage can be entered: how far the camera went.
    const bool target = dolly_limit_ <= 1.0F;
    const float units = target ? dolly_base_ * (1.0F - view->dolly) : dolly_base_ * view->dolly;
    out->push_back({.act = Act::show_dolly, .x = held->x, .y = held->y, .x2 = dragged->x, .y2 = dragged->y, .value = units,
                    .value2 = target ? 1.0F : 0.0F, .line = distance_line(units, target)});
    out->push_back({.act = Act::moved});
}

void Recogniser::decide_triple(std::span<const Finger> fingers, const Surface& surface, std::vector<Event>* out) {
    const float slop = kSlop * std::max(0.1F, surface.density);
    std::array<const Finger*, 3> now{};
    std::size_t still = 0U;
    int still_count = 0, moved_count = 0;
    for (std::size_t i = 0; i < 3U; ++i) {
        now[i] = find(fingers, triple_from_[i].id);
        if (now[i] == nullptr) {
            triple_ = Triple::normal;
            return;
        }
        const float moved = between(triple_from_[i], *now[i]);
        if (moved >= slop) ++moved_count;
        if (moved < slop * 0.8F) {
            still = i;
            ++still_count;
        }
    }
    if (moved_count < 2) {
        if (moved_count == 1 && still_count < 2) triple_ = Triple::normal;  // not two round one
        return;
    }
    if (still_count != 1) {
        triple_ = Triple::normal;  // all three moved: a swipe
        return;
    }
    // The two must turn, not slide together.
    const std::size_t a = (still + 1U) % 3U, b = (still + 2U) % 3U;
    const float start = direction(triple_from_[a], triple_from_[b]);
    if (std::fabs(angle_delta(start, direction(*now[a], *now[b]))) < 0.08F) {
        const float dx_a = now[a]->x - triple_from_[a].x, dx_b = now[b]->x - triple_from_[b].x;
        if ((dx_a > 0.0F) == (dx_b > 0.0F) && std::fabs(dx_a) > 2.0F * slop) triple_ = Triple::normal;
        return;
    }
    if (!dmcresource::camera::claim_gesture(dmcresource::camera::Gesture::Turn)) {
        triple_ = Triple::normal;  // a pinch or a dolly owns this touch
        return;
    }
    triple_ = Triple::turn;
    turned_ = true;
    hold_id_ = triple_from_[still].id;
    twist_ids_ = {triple_from_[a].id, triple_from_[b].id};
    turn_angle_ = start;
    turn_total_ = 0.0F;
    out->push_back({.act = Act::drop_readout});
}

void Recogniser::move_turn(std::span<const Finger> fingers, View* view, std::vector<Event>* out) {
    const Finger *a = find(fingers, twist_ids_[0]), *b = find(fingers, twist_ids_[1]), *held = find(fingers, hold_id_);
    if (a == nullptr || b == nullptr || held == nullptr) return;
    const float angle = direction(*a, *b);
    const float delta = angle_delta(turn_angle_, angle);
    turn_angle_ = angle;
    // Round the model or the centre; the room stays where it is.
    if (view_gesture::twist(view->orbit, delta, false)) {
        turn_total_ += delta;
        out->push_back({.act = Act::moved});
    }
    const float degrees = turn_total_ * 57.29578F;
    out->push_back({.act = Act::show_turn, .x = held->x, .y = held->y, .value = degrees,
                    .line = "Camera turn " + number(degrees < -0.5F ? "\xE2\x88\x92%.0f\xC2\xB0" : degrees > 0.5F ? "+%.0f\xC2\xB0" : "%.0f\xC2\xB0", std::fabs(degrees))});
}

void Recogniser::move_camera3(std::span<const Finger> fingers, float y, const Surface& surface, std::vector<Event>* out) {
    const float density = std::max(0.1F, surface.density);
    const float angle = direction(fingers[0], fingers[1]);
    if (camera3_ == Camera3::undecided) {
        if (std::fabs(angle_delta(camera3_from_, angle)) > 0.15F) {
            camera3_ = Camera3::roll;
            camera3_used_ = true;
        } else if (std::fabs(y - camera3_y_) > 30.0F * density) {
            camera3_ = Camera3::exposure;
            camera3_used_ = true;
            exposure_y_ = y;
        }
    }
    if (camera3_ == Camera3::roll) {
        // The picture turns with the fingers: the camera the other way.
        const float roll = camera::turn_roll(-angle_delta(camera3_angle_, angle));
        out->push_back({.act = Act::say, .line = "Roll " + std::to_string(std::lround(roll * 57.29578F)) + "\xC2\xB0"});
        out->push_back({.act = Act::moved});
    } else if (camera3_ == Camera3::exposure) {
        // Every 50 dp up brightens by a step, down darkens.
        const float step = 50.0F * density;
        for (; exposure_y_ - y >= step; exposure_y_ -= step) out->push_back({.act = Act::step_exposure, .value = 1.0F});
        for (; y - exposure_y_ >= step; exposure_y_ += step) out->push_back({.act = Act::step_exposure, .value = -1.0F});
    }
    camera3_angle_ = angle;
}

void Recogniser::move_many(std::span<const Finger> fingers, const Surface& surface, const Host& host, View* view, std::vector<Event>* out) {
    if (static_cast<int>(fingers.size()) != count_) begin_multi(fingers, -1);
    float x = 0.0F, y = 0.0F;
    for (const Finger& f : fingers) {
        x += f.x;
        y += f.y;
    }
    x /= static_cast<float>(fingers.size());
    y /= static_cast<float>(fingers.size());
    if (fingers.size() == 3U && most_ == 3) {
        if (camera_) {
            move_camera3(fingers, y, surface, out);
        } else {
            if (triple_ == Triple::undecided) decide_triple(fingers, surface, out);
            if (triple_ == Triple::turn) {
                claim(host, view, out);
                move_turn(fingers, view, out);
            }
        }
    } else if (fingers.size() == 2U && most_ == 2) {
        if (pair_ == Pair::undecided) {
            decide_pair(fingers, surface, host, view, out);
            if (pair_ == Pair::undecided) return;
            claim(host, view, out);
            if (pair_ != Pair::dolly) return;  // it starts from here
        }
        if (pair_ == Pair::dolly) {
            move_dolly(fingers, surface, view, out);
        } else {
            bool changed = false;
            if (pair_ == Pair::close_pan || (surface.allowed & kPan) != 0U)
                changed = view_gesture::pan(view->orbit, x - mid_x_, y - mid_y_, surface.width, surface.height);
            if (pair_ == Pair::normal) {
                const float angle = direction(fingers[0], fingers[1]);
                const float delta = angle_delta(angle_, angle);
                angle_ = angle;
                if (camera::polarizer_turnable()) {
                    if (std::fabs(delta) > 0.0005F) {
                        camera::turn_polarizer(delta);
                        changed = true;
                    }
                } else if ((surface.allowed & kTwist) != 0U) {
                    changed = view_gesture::twist(view->orbit, delta, surface.room_shown) || changed;
                }
                const float next = view_gesture::pinch_zoom(span_zoom_, between(fingers[0], fingers[1]) / std::max(1.0F, span_));
                if (next != view->orbit.zoom && dmcresource::camera::zoom_step(touch_zoom_, next, false)) {
                    view->orbit.zoom = next;
                    changed = zoom_shown_ = true;
                    out->push_back({.act = Act::show_zoom, .x = x, .y = y, .value = next, .line = zoom_line(next, surface)});
                }
            }
            if (changed) out->push_back({.act = Act::moved});
        }
    }
    mid_x_ = x;
    mid_y_ = y;
}

void Recogniser::finish(const Finger& last, double seconds, const Surface& surface, View* view, std::vector<Event>* out) {
    const float density = std::max(0.1F, surface.density);
    const float dx = last.x - down_x_, dy = last.y - down_y_;
    const double lasted = seconds - down_at_;
    if (scrubbing_) {
        scrubbing_ = false;
        out->push_back({.act = Act::scrub_end});
        return;
    }
    const bool still = std::hypot(mid_x_ - many_x_, mid_y_ - many_y_) < (most_ == 2 ? 12.0F : 24.0F) * density;
    if (camera_ && most_ == 2) {
        if (still && lasted < 0.3 && std::fabs(view->orbit.zoom - touch_zoom_) < 0.01F) out->push_back({.act = Act::level});
        return;
    }
    if (camera_ && most_ >= 3) {
        // Three that only touched take the picture; no swipe, no follow in camera mode.
        if (most_ == 3 && !camera3_used_ && lasted < kQuick && std::fabs(shift_) < 24.0F * density) out->push_back({.act = Act::take_picture});
        return;
    }
    if (most_ >= 4) {
        if ((surface.allowed & kFollow) != 0U && lasted < kQuick) {
            view->follow = !view->follow;
            out->push_back({.act = Act::follow, .value = view->follow ? 1.0F : 0.0F,
                            .line = view->follow ? "\xF0\x9F\x8E\xA5 Camera follows the model" : "\xF0\x9F\x8E\xA5 Camera stays in place"});
        }
        return;
    }
    if (most_ == 3) {
        if (turned_) return;
        if ((surface.allowed & kThreeSwipe) != 0U && std::fabs(shift_) > 80.0F * density) {
            out->push_back({.act = Act::step_variant, .value = shift_ < 0.0F ? 1.0F : -1.0F});
        } else if ((surface.allowed & kScreenshot) != 0U && lasted < kQuick && std::fabs(shift_) < 24.0F * density) {
            out->push_back({.act = Act::take_picture});
        }
        return;
    }
    if (most_ != 1) return;
    if (edge_ == Edge::top && dy > 60.0F * density) {
        out->push_back({.act = Act::toggle_bars});
    } else if (edge_ == Edge::left && dx > 80.0F * density) {
        out->push_back({.act = Act::step_motion, .value = -1.0F});
    } else if (edge_ == Edge::right && dx < -80.0F * density) {
        out->push_back({.act = Act::step_motion, .value = 1.0F});
    } else if (edge_ == Edge::none && !strayed_ && !held_) {
        tap_waits_ = true;
        tap_x_ = last.x;
        tap_y_ = last.y;
        tap_at_ = seconds;
    } else if (edge_ == Edge::none && !held_ && !surface.flat && (surface.allowed & kFling) != 0U && path_.size() > 1U) {
        // The speed over the finger's last tenth of a second.
        const Sample& from = path_.front();
        const double took = std::max(0.001, seconds - from.at);
        if (seconds - path_.back().at < 0.06) {
            spin_ = view_gesture::fling(static_cast<float>((last.x - from.x) / took), static_cast<float>((last.y - from.y) / took), density);
            spin_at_ = seconds;
        }
    }
}

std::vector<Event> Recogniser::tick(double seconds, const Surface& surface, View* view) {
    std::vector<Event> out;
    if (view == nullptr) return out;
    if (down_ && most_ == 1 && !strayed_ && !held_ && seconds - down_at_ >= kHoldAfter) {
        held_ = true;
        if (edge_ == Edge::none && !surface.flat) out.push_back({.act = Act::hold, .x = last_x_, .y = last_y_, .value = camera_ ? 1.0F : 0.0F});
    }
    if (tap_waits_ && seconds - tap_at_ > kSecondTap) {
        tap_waits_ = false;
        out.push_back({.act = Act::tap, .x = tap_x_, .y = tap_y_, .value = camera_ ? 1.0F : 0.0F});
    }
    if (spin_.active()) {
        const auto passed = static_cast<float>(seconds - spin_at_);
        spin_at_ = seconds;
        (void)view_gesture::spin_step(view->orbit, spin_, passed);
        out.push_back({.act = Act::moved});
    }
    return out;
}

}  // namespace dmcresource::spider::touch
