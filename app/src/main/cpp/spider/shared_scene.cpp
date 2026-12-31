#include "dmcresource/spider/shared_scene.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <utility>

namespace dmcresource::spider::shared_scene {
namespace {

constexpr double kHolds = 0.4;        // so long after a move the camera is still in that user's hand
constexpr double kOpens = 40.0;       // a large archive over a slow card
constexpr double kLookAgain = 4.0;
constexpr float kFastest = 4.0F * 60.0F;  // playback speed's upper end, frames a second
constexpr float kApart = 5.0F;        // frames two playing clocks may differ by

bool same_name(std::string_view a, std::string_view b) noexcept {
    const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return std::ranges::equal(a, b, [&](char x, char y) { return low(x) == low(y); });
}
bool same(const Shown& a, const Shown& b) noexcept {
    return same_name(a.file, b.file) && a.look == b.look && a.playing == b.playing && a.a == b.a && a.b == b.b;
}

void put(std::string* out, std::int64_t v) { *out += ' '; *out += std::to_string(v); }
void put(std::string* out, float v) {
    // to_chars for a real number needs a newer system than the Reader does.
    char text[48];
    (void)std::snprintf(text, sizeof text, "%.7g", std::isfinite(v) ? static_cast<double>(v) : 0.0);
    *out += ' ';
    for (const char* c = text; *c != '\0'; ++c) *out += *c == ',' ? '.' : *c;  // some locales' point
}

bool whole(std::string_view* text, std::int64_t most, std::int64_t* out) noexcept {
    while (!text->empty() && text->front() == ' ') text->remove_prefix(1);
    const auto [end, error] = std::from_chars(text->data(), text->data() + text->size(), *out);
    if (error != std::errc{} || *out < -1 || *out > most) return false;
    text->remove_prefix(static_cast<std::size_t>(end - text->data()));
    return true;
}
// from_chars for a real number is not in every library the Reader is built with.
bool real(std::string_view* text, float most, float* out) noexcept {
    while (!text->empty() && text->front() == ' ') text->remove_prefix(1);
    const auto word = text->substr(0, text->find(' '));
    double value = 0.0, scale = 1.0, sign = 1.0;
    std::size_t i = 0, digits = 0;
    if (i < word.size() && word[i] == '-') { sign = -1.0; ++i; }
    for (; i < word.size() && word[i] >= '0' && word[i] <= '9'; ++i, ++digits) value = value * 10.0 + (word[i] - '0');
    if (i < word.size() && word[i] == '.')
        for (++i; i < word.size() && word[i] >= '0' && word[i] <= '9'; ++i, ++digits) value += (word[i] - '0') * (scale /= 10.0);
    if (digits == 0U || digits > 40U) return false;
    if (i < word.size() && word[i] == 'e') {
        ++i;
        const bool down = i < word.size() && word[i] == '-';
        if (i < word.size() && (word[i] == '-' || word[i] == '+')) ++i;
        int power = 0;
        if (i == word.size()) return false;
        for (; i < word.size() && word[i] >= '0' && word[i] <= '9' && power < 100; ++i) power = power * 10 + (word[i] - '0');
        value *= std::pow(10.0, down ? -power : power);
    }
    if (i != word.size() || !std::isfinite(value) || value > static_cast<double>(most)) return false;
    *out = static_cast<float>(sign * value);
    text->remove_prefix(word.size());
    return true;
}

}  // namespace

Change Sync::step(double seconds, const Here& here) {
    Change out;
    const double dt = begun_ ? std::clamp(seconds - last_, 0.0, 10.0) : 0.0;
    last_ = seconds;
    const auto look_at_input = [&] {
        std::copy(std::begin(here.input), std::end(here.input), std::begin(last_input_));
        have_input_ = here.camera.has_value();
    };
    if (!begun_) {
        begun_ = true;
        last_shown_ = here.shown;
        last_moment_ = here.moment;
        look_at_input();
        if (host_) {
            shown_ = here.shown;
            if (here.moment) moment_ = *here.moment;
            if (here.camera) camera_ = *here.camera;
            for (Count* c : {&shown_count_, &moment_count_, &camera_count_}) mine(c);
        }
    }

    // ---- What is shown ----
    const auto set_out = [&] {
        going_ = !shown_.file.empty() && !same(here.shown, shown_);
        asked_ = false;
        asked_look_ = -1.0e9;
        until_ = seconds + kOpens;
    };
    if (heard_shown_) {
        if (newer(heard_shown_->count, shown_count_)) {
            shown_count_ = heard_shown_->count;
            shown_ = heard_shown_->shown;
            last_shown_ = here.shown;
            set_out();
        }
        heard_shown_.reset();
    }
    if (!same(here.shown, last_shown_)) {
        // The user here chose something else, or this device is on its way.
        const bool on_the_way = going_ && (here.shown.file.empty() || same_name(here.shown.file, shown_.file));
        if (!on_the_way && !here.shown.file.empty()) {
            going_ = false;
            if (!same(here.shown, shown_)) {
                shown_ = here.shown;
                mine(&shown_count_);
                moment_ = here.moment.value_or(Moment{});
                mine(&moment_count_);
                last_moment_ = here.moment;
            }
        }
        last_shown_ = here.shown;
    }
    waits_for_.clear();
    if (going_) {
        if (!same_name(here.shown.file, shown_.file)) {
            waits_for_ = shown_.file;
            if (!asked_) out.open = shown_.file;
            asked_ = true;
            // Given up, but still said: the user may open the file by hand.
            if (seconds > until_ && here.shown.file.empty()) until_ = seconds + kOpens;
        } else if (here.shown.look != shown_.look) {
            if (seconds - asked_look_ > kLookAgain) {
                out.look = shown_.look;
                asked_look_ = seconds;
            }
            if (seconds > until_) going_ = false;
        } else {
            going_ = false;
            if (!same(here.shown, shown_) && shown_.playing != Playing::nothing) {
                out.play = shown_;
                out.moment = heard_moment_ && newer(heard_moment_->first, moment_count_) ? heard_moment_->second : moment_;
                last_moment_ = out.moment;
                last_shown_ = shown_;
            }
            if (camera_count_.changes > 0 && here.camera) out.camera = camera_;
            // The file's opening set this device's own view: no one moved it.
            have_input_ = false;
        }
    }
    const bool together = !going_ && (same(here.shown, shown_) || out.play.has_value()) && !shown_.file.empty();
    if (!together) {
        look_at_input();
        have_input_ = false;
        last_moment_ = here.moment;
        held_ = false;
        return out;
    }

    // ---- Where the motion stands ----
    if (here.moment && !out.play) {
        const Moment now = *here.moment;
        bool changed = !last_moment_ && now.playing;
        if (last_moment_) {
            const Moment was = *last_moment_;
            const float most = static_cast<float>(dt) * kFastest + 6.0F;
            const bool at_end = here.end > 0.0F && now.frame >= here.end - 0.5F;
            if (was.playing != now.playing) changed = !(was.playing && at_end);
            else if (!now.playing) changed = std::abs(now.frame - was.frame) > 0.01F;
            else {
                const float step = now.frame - was.frame;
                const bool looped = step < -1.0F && here.end > 0.0F && was.frame >= here.end - most;
                changed = !looped && (step < -1.0F || step > most);
            }
        }
        if (heard_moment_) {
            if (newer(heard_moment_->first, moment_count_)) {
                moment_count_ = heard_moment_->first;
                changed = false;
            }
            const bool theirs = moment_count_.hosts != host_ && heard_moment_->first.changes == moment_count_.changes;
            if (theirs && !changed) {
                moment_ = heard_moment_->second;
                float apart = std::abs(moment_.frame - now.frame);
                // Across the loop's seam the two are close, not far.
                if (here.end > here.loop_start && here.end > 0.0F) apart = std::min(apart, std::abs(here.end - here.loop_start - apart));
                const bool ended = !now.playing && here.end > 0.0F && now.frame >= here.end - 0.5F && moment_.frame >= here.end - 2.0F * kApart;
                if ((moment_.playing != now.playing && !ended) || apart > (now.playing ? kApart : 0.01F)) out.moment = moment_;
            }
            heard_moment_.reset();
        }
        if (changed) mine(&moment_count_);
        if (moment_count_.hosts == host_) moment_ = now;
        last_moment_ = out.moment ? *out.moment : now;
    } else if (!here.moment) {
        last_moment_.reset();
        heard_moment_.reset();
    } else {
        if (heard_moment_ && newer(heard_moment_->first, moment_count_)) moment_count_ = heard_moment_->first;
        heard_moment_.reset();
    }

    // ---- The camera ----
    if (!here.camera) {
        have_input_ = false;
        return out;
    }
    bool moved = false;
    if (have_input_ && !out.camera)
        for (std::size_t i = 0; i < std::size(last_input_); ++i)
            moved = moved || std::abs(here.input[i] - last_input_[i]) > 1.0e-5F * std::max(1.0F, std::abs(last_input_[i]));
    if (moved && host_) touched_ = seconds;
    held_ = host_ && seconds - touched_ < kHolds;
    if (moved && (host_ || !they_hold_)) {
        camera_ = *here.camera;
        mine(&camera_count_);
    }
    if (heard_camera_) {
        if (newer(heard_camera_->first, camera_count_) && !held_) {
            camera_count_ = heard_camera_->first;
            camera_ = heard_camera_->second;
            out.camera = camera_;
        } else if (held_ && heard_camera_->first.changes >= camera_count_.changes) {
            camera_count_ = heard_camera_->first;   // answered with a newer one below
            mine(&camera_count_);
        }
        heard_camera_.reset();
    }
    look_at_input();
    // What is put there now is not this user's move.
    if (out.camera) have_input_ = false;
    return out;
}

void Sync::settled(const float (&input)[9]) noexcept {
    std::copy(std::begin(input), std::end(input), std::begin(last_input_));
    have_input_ = true;
}

std::optional<Pose> Sync::take_camera() {
    if (!heard_camera_) return std::nullopt;
    const auto heard = *std::exchange(heard_camera_, std::nullopt);
    if (!newer(heard.first, camera_count_)) return std::nullopt;
    camera_count_ = heard.first;
    camera_ = heard.second;
    return camera_;
}

void Sync::put_camera(const Pose& pose) {
    if (they_hold_ || camera_count_.changes == 0) return;
    camera_ = pose;
    mine(&camera_count_);
}

std::string Sync::say_camera() const {
    std::string out;
    if (camera_count_.changes > 0) say_camera(&out);
    return out;
}

void Sync::say_camera(std::string* out) const {
    *out += 'C';
    put(out, camera_count_.changes);
    put(out, static_cast<std::int64_t>(camera_count_.hosts));
    put(out, static_cast<std::int64_t>(held_));
    for (const float v : {camera_.eye.x, camera_.eye.y, camera_.eye.z, camera_.yaw, camera_.pitch, camera_.zoom, camera_.room_yaw, camera_.roll}) put(out, v);
    *out += '\n';
}

std::string Sync::say() const {
    if (!begun_) return {};
    std::string out = "S";
    const auto count = [&out](const Count& c) { put(&out, c.changes); put(&out, static_cast<std::int64_t>(c.hosts)); };
    count(shown_count_);
    for (const int v : {shown_.look, static_cast<int>(shown_.playing), shown_.a, shown_.b}) put(&out, static_cast<std::int64_t>(v));
    out += ' ';
    for (const char c : shown_.file) out += static_cast<unsigned char>(c) < 32U ? '_' : c;
    out += "\nT";
    count(moment_count_);
    put(&out, moment_.frame);
    put(&out, static_cast<std::int64_t>(moment_.playing));
    out += '\n';
    say_camera(&out);
    return out;
}

bool Sync::hear(std::string_view lines) {
    std::optional<Heard> shown;
    std::optional<std::pair<Count, Moment>> moment;
    std::optional<std::pair<Count, Pose>> camera;
    std::int64_t holds = 0;
    while (!lines.empty()) {
        const auto end = lines.find('\n');
        auto text = lines.substr(0, end);
        lines.remove_prefix(end == std::string_view::npos ? lines.size() : end + 1U);
        if (text.empty()) continue;
        const char kind = text.front();
        text.remove_prefix(1);
        Count count;
        std::int64_t hosts = 0;
        if (!whole(&text, 1'000'000'000'000LL, &count.changes) || !whole(&text, 1, &hosts) || count.changes < 0) return false;
        count.hosts = hosts == 1;
        if (kind == 'S') {
            std::int64_t v[4]{};
            for (auto& n : v) if (!whole(&text, 1'000'000, &n)) return false;
            if (v[0] < 0 || v[1] < 0 || v[1] > 3 || text.empty()) return false;
            text.remove_prefix(1);
            // A name, never a way to another folder.
            if (text.size() > 200U || text.find_first_of("/\\:") != std::string_view::npos) return false;
            shown = Heard{count, {std::string{text}, static_cast<int>(v[0]), static_cast<Playing>(v[1]), static_cast<int>(v[2]), static_cast<int>(v[3])}};
        } else if (kind == 'T') {
            Moment m;
            std::int64_t playing = 0;
            if (!real(&text, 1.0e7F, &m.frame) || !whole(&text, 1, &playing)) return false;
            m.playing = playing == 1;
            moment = {count, m};
        } else if (kind == 'C') {
            Pose p;
            if (!whole(&text, 1, &holds)) return false;
            for (float* v : {&p.eye.x, &p.eye.y, &p.eye.z, &p.yaw, &p.pitch, &p.zoom, &p.room_yaw, &p.roll}) if (!real(&text, 1.0e9F, v)) return false;
            p.pitch = std::clamp(p.pitch, -1.55F, 1.55F);
            if (p.zoom < 1.0e-3F || p.zoom > 1.0e4F) return false;
            camera = {count, p};
        } else {
            return false;
        }
    }
    if (shown) heard_shown_ = std::move(shown);
    if (moment) heard_moment_ = moment;
    if (camera) {
        heard_camera_ = camera;
        they_hold_ = holds == 1;
    }
    return true;
}

}  // namespace dmcresource::spider::shared_scene
