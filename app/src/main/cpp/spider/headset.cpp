#include "dmcresource/spider/headset.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <span>

#include "dmcresource/view_renderer.h"

namespace dmcresource::spider::headset {
namespace {

constexpr float kBezelMm = 3.0F;          // between the tray and the glass
constexpr float kEyesApart = 0.063F;      // metres
constexpr float kNeckUp = 0.075F, kNeckAhead = 0.08F;  // from where the head turns to between the eyes
constexpr float kUnitsPerMetre = 100.0F;  // a unit of a scene is a centimetre
constexpr float kNearer = 1.8F, kNearest = 2.4F;  // times closer than the framing; 2.7 is a model's edge
constexpr float kPi = 3.14159265358979F;
constexpr std::array<float, 9> kSame{1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};

struct Made final { const char* name; Lenses lenses; };
// The second Cardboard as Google gives it to makers (support.google.com/cardboard/manufacturers,
// 6321873). The first's numbers are not checked against a document; the last is a guess for
// a headset that holds the phone by its middle: the two distances are the user's to adjust.
constexpr Made kMade[]{
    {"Cardboard, 2014", {60.0F, 42.0F, 35.0F, 0.441F, 0.156F, 40.0F * kPi / 180.0F}},
    {"Cardboard 2, 2015", {63.9F, 39.3F, 35.0F, 0.33582564F, 0.55348791F, 60.0F * kPi / 180.0F}},
    {"Holds the phone by its middle", {63.0F, 42.0F, 0.0F, 0.34F, 0.55F, 50.0F * kPi / 180.0F}},
};
constexpr float kApart[]{-4.0F, -2.0F, 0.0F, 2.0F, 4.0F};  // mm more between the lenses
constexpr float kAway[]{-4.0F, -2.0F, 0.0F, 2.0F, 4.0F};   // mm more to the screen
struct Size final { const char* name; float metre; };      // metres of the scene to one walked
constexpr Size kSizes[]{{"a figure on a table, 1:8", 8.0F}, {"half of life", 2.0F}, {"life", 1.0F}, {"twice life", 0.5F}};
struct Sharp final { const char* name; int side; };
constexpr Sharp kSharp[]{{"fast", 800}, {"balanced", 1200}, {"sharp", 1800}};
constexpr std::array<int, 5> kCounts{static_cast<int>(std::size(kMade)), static_cast<int>(std::size(kApart)), static_cast<int>(std::size(kAway)),
                                     static_cast<int>(std::size(kSizes)), static_cast<int>(std::size(kSharp))};

float wrap(float angle) noexcept { return std::remainder(angle, 2.0F * kPi); }

// The camera's axes in the world: right, up, ahead.
std::array<Vec3, 3> axes(const Turn& turn) noexcept {
    const CameraBasis basis = camera_basis(turn.yaw, turn.pitch);
    const float c = std::cos(turn.roll), s = std::sin(turn.roll);
    const Vec3& r = basis.right;
    const Vec3& u = basis.up;
    return {Vec3{r.x * c - u.x * s, r.y * c - u.y * s, r.z * c - u.z * s}, Vec3{r.x * s + u.x * c, r.y * s + u.y * c, r.z * s + u.z * c},
            basis.forward};
}

Vec3 along(const Vec3& from, const Vec3& way, float by) noexcept { return {from.x + way.x * by, from.y + way.y * by, from.z + way.z * by}; }

std::string signed_mm(float mm) {
    const int whole = static_cast<int>(mm);
    return whole == 0 ? "as made" : (whole > 0 ? "+" : "\xE2\x88\x92") + std::to_string(std::abs(whole)) + " mm";
}

}  // namespace

EyeWarp bend(const Screen& screen, const Lenses& lenses, int side) {
    EyeWarp out;
    out.width = std::max(screen.width, 2);
    out.height = std::max(screen.height, 2);
    const auto mm = [](float v) { return std::isfinite(v) && v > 1.0F ? v : 16.0F; };  // a phone that does not tell: 400 dpi
    const float x = mm(screen.per_mm_x), y = mm(screen.per_mm_y);
    const float w = static_cast<float>(out.width), h = static_cast<float>(out.height);
    const float half = lenses.between_mm * 0.5F * x;
    out.centre_x = {w * 0.5F - half, w * 0.5F + half};
    out.centre_y = lenses.bottom_mm > 0.0F ? h - (lenses.bottom_mm - kBezelMm) * y : h * 0.5F;
    out.tan_per_pixel = {1.0F / (x * lenses.to_screen_mm), 1.0F / (y * lenses.to_screen_mm)};
    out.k1 = lenses.k1;
    out.k2 = lenses.k2;
    out.edge = std::tan(lenses.field);
    // How far to each side an eye sees: the glass of its half, or the lens' edge.
    const auto reach = [&](float pixels, float per_pixel) {
        const float r = std::fabs(pixels) * per_pixel, r2 = r * r;
        return std::min(r * (1.0F + out.k1 * r2 + out.k2 * r2 * r2), out.edge);
    };
    const float spare = 1.04F;  // for the head's turn since the picture was drawn
    out.reach = {spare * std::max(reach(out.centre_x[0], out.tan_per_pixel[0]), reach(w * 0.5F - out.centre_x[0], out.tan_per_pixel[0])),
                 spare * std::max(reach(out.centre_y, out.tan_per_pixel[1]), reach(h - out.centre_y, out.tan_per_pixel[1]))};
    // As fine in the middle as the glass, unless that is too large.
    float focal = 1.0F / out.tan_per_pixel[0];
    const float longest = 2.0F * std::max(out.reach[0], out.reach[1]) * focal;
    if (longest > static_cast<float>(side)) focal *= static_cast<float>(side) / longest;
    out.eye_width = std::max(64, static_cast<int>(std::lround(2.0F * out.reach[0] * focal)));
    out.eye_height = std::max(64, static_cast<int>(std::lround(2.0F * out.reach[1] * focal)));
    // The picture's own numbers, after its sides became whole.
    out.focal = static_cast<float>(out.eye_width) / (2.0F * out.reach[0]);
    out.reach[1] = static_cast<float>(out.eye_height) / (2.0F * out.focal);
    out.turn = kSame;
    return out;
}

std::optional<std::array<float, 2>> seen_at(const EyeWarp& warp, int eye, float x, float y, const std::array<float, 9>& turn) noexcept {
    const float dx = (x - warp.centre_x[static_cast<std::size_t>(eye & 1)]) * warp.tan_per_pixel[0];
    const float dy = (y - warp.centre_y) * warp.tan_per_pixel[1];
    const float r2 = dx * dx + dy * dy;
    const float bent = 1.0F + warp.k1 * r2 + warp.k2 * r2 * r2;
    const float ex = dx * bent, ey = -dy * bent;
    if (ex * ex + ey * ey > warp.edge * warp.edge) return std::nullopt;
    const float vx = turn[0] * ex + turn[1] * ey + turn[2];
    const float vy = turn[3] * ex + turn[4] * ey + turn[5];
    const float vz = turn[6] * ex + turn[7] * ey + turn[8];
    if (vz <= 1.0e-3F) return std::nullopt;
    const float u = 0.5F + 0.5F * vx / (vz * warp.reach[0]), v = 0.5F - 0.5F * vy / (vz * warp.reach[1]);
    if (u < 0.0F || u > 1.0F || v < 0.0F || v > 1.0F) return std::nullopt;
    return std::array<float, 2>{u, v};
}

RgbaImage through_lenses(const EyeWarp& warp, const RgbaImage& left, const RgbaImage& right, const std::array<float, 9>& turn) {
    RgbaImage out;
    out.width = warp.width;
    out.height = warp.height;
    out.pixels.assign(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height) * 4U, 0U);
    for (int y = 0; y < out.height; ++y) {
        for (int x = 0; x < out.width; ++x) {
            auto* to = out.pixels.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(out.width) + static_cast<std::size_t>(x)) * 4U;
            to[3] = 255U;
            const int eye = x * 2 < out.width ? 0 : 1;
            const RgbaImage& from = eye == 0 ? left : right;
            const auto at = seen_at(warp, eye, static_cast<float>(x) + 0.5F, static_cast<float>(y) + 0.5F, turn);
            if (!at || from.width < 1 || from.pixels.size() < static_cast<std::size_t>(from.width) * static_cast<std::size_t>(from.height) * 4U) continue;
            const float u = (*at)[0] * static_cast<float>(from.width) - 0.5F, v = (*at)[1] * static_cast<float>(from.height) - 0.5F;
            const int x0 = static_cast<int>(std::floor(u)), y0 = static_cast<int>(std::floor(v));
            const float fx = u - static_cast<float>(x0), fy = v - static_cast<float>(y0);
            const auto texel = [&](int tx, int ty, int c) {
                tx = std::clamp(tx, 0, from.width - 1);
                ty = std::clamp(ty, 0, from.height - 1);
                return static_cast<float>(from.pixels[(static_cast<std::size_t>(ty) * static_cast<std::size_t>(from.width) + static_cast<std::size_t>(tx)) * 4U +
                                                      static_cast<std::size_t>(c)]);
            };
            for (int c = 0; c < 3; ++c) {
                const float top = texel(x0, y0, c) * (1.0F - fx) + texel(x0 + 1, y0, c) * fx;
                const float low = texel(x0, y0 + 1, c) * (1.0F - fx) + texel(x0 + 1, y0 + 1, c) * fx;
                to[c] = static_cast<std::uint8_t>(std::lround(top * (1.0F - fy) + low * fy));
            }
        }
    }
    return out;
}

std::array<float, 9> between(const Turn& drawn, const Turn& now) noexcept {
    const auto a = axes(drawn), b = axes(now);
    std::array<float, 9> out{};
    for (std::size_t row = 0U; row < 3U; ++row)
        for (std::size_t col = 0U; col < 3U; ++col) out[row * 3U + col] = a[row].x * b[col].x + a[row].y * b[col].y + a[row].z * b[col].z;
    return out;
}

void Headset::restore(std::string_view text) {
    std::array<int, 5> read{};
    const char* at = text.data();
    const char* const end = at + text.size();
    for (std::size_t i = 0U; i < read.size(); ++i) {
        const auto [next, error] = std::from_chars(at, end, read[i]);
        if (error != std::errc{} || read[i] < 0 || read[i] >= kCounts[i]) return;
        at = next != end ? next + 1 : next;
    }
    const std::lock_guard guard{lock_};
    chosen_ = read;
}

std::string Headset::text() const {
    const std::lock_guard guard{lock_};
    std::string out;
    for (const int value : chosen_) (out += out.empty() ? "" : " ") += std::to_string(value);
    return out;
}

actions::Menu Headset::choices() const {
    const std::lock_guard guard{lock_};
    const auto at = [&](std::size_t i) { return static_cast<std::size_t>(chosen_[i]); };
    return {"The phone in a headset",
            "Put the phone in a headset with lenses, sideways. You stand where the camera is and look by turning your head. "
            "Its button, or a touch of the glass: once plays or pauses, twice faces ahead again, held takes the next motion. Back ends it. "
            "Stop when you feel unwell, and mind what is around you.",
            {{0, std::string{"Headset: "} + kMade[at(0U)].name, {}},
             {1, "Between the lenses: " + signed_mm(kApart[at(1U)]), {}},
             {2, "From the lenses to the screen: " + signed_mm(kAway[at(2U)]), {}},
             {3, std::string{"Size: "} + kSizes[at(3U)].name, {}},
             {4, std::string{"Picture: "} + kSharp[at(4U)].name, {}}}};
}

void Headset::press(int id) {
    if (id < 0 || id >= static_cast<int>(kCounts.size())) return;
    const std::lock_guard guard{lock_};
    auto& value = chosen_[static_cast<std::size_t>(id)];
    value = (value + 1) % kCounts[static_cast<std::size_t>(id)];
}

float Headset::units() const noexcept { return kUnitsPerMetre * kSizes[static_cast<std::size_t>(chosen_[3])].metre; }

Lenses Headset::lenses() const noexcept {
    Lenses out = kMade[static_cast<std::size_t>(chosen_[0])].lenses;
    out.between_mm += kApart[static_cast<std::size_t>(chosen_[1])];
    out.to_screen_mm += kAway[static_cast<std::size_t>(chosen_[2])];
    return out;
}

bool Headset::enter(const Session* session, int width, int height, float yaw, float zoom, std::uint32_t render_flags,
                    const ViewControls& controls) {
    auto eye = session_camera_eye(session, width, height, yaw, 0.0F, zoom, render_flags, controls);
    if (!eye) return false;
    // A camera that turns about a model stands far off and looks through a
    // narrow lens; a person comes closer, the more the more it is enlarged.
    if (!controls.fly) {
        const float nearer = std::clamp((std::isfinite(zoom) ? zoom : 1.0F) * kNearer, 1.0F, kNearest);
        *eye = along(*eye, camera_basis(yaw, 0.0F).forward, session_camera_distance(session) * (1.0F - 1.0F / nearer));
    }
    const std::lock_guard guard{lock_};
    const float metre = units();
    const Vec3 ahead = camera_basis(yaw, 0.0F).forward;
    neck_ = along(*eye, ahead, -kNeckAhead * metre);
    neck_.y -= kNeckUp * metre;
    yaw_ = yaw;
    heading_.reset();
    phone_ = {};
    walks_ = false;
    worn_ = true;
    return true;
}

void Headset::leave() noexcept {
    const std::lock_guard guard{lock_};
    worn_ = false;
}

bool Headset::worn() const noexcept {
    const std::lock_guard guard{lock_};
    return worn_;
}

void Headset::turn(float heading, float elevation, float roll) noexcept {
    if (!std::isfinite(heading) || !std::isfinite(elevation) || !std::isfinite(roll)) return;
    const std::lock_guard guard{lock_};
    if (!heading_) heading_ = heading;
    phone_ = {heading, elevation, roll};
}

void Headset::walk(float forward, float right, float up) noexcept {
    if (!std::isfinite(forward) || !std::isfinite(right) || !std::isfinite(up)) return;
    const std::lock_guard guard{lock_};
    if (!worn_) return;
    // What follows the phone's place has the head's own swing in it.
    if (!walks_) {
        const auto at = axes(head());
        neck_ = along(along(neck_, at[1], kNeckUp * units()), at[2], kNeckAhead * units());
        walks_ = true;
    }
    neck_ = fly_move(neck_, head().yaw, 0.0F, forward * units(), right * units(), up * units());
}

Headset::Step Headset::tap(Tap tap) noexcept {
    const std::lock_guard guard{lock_};
    if (!worn_) return Step::None;
    switch (tap) {
        case Tap::Once: return Step::PlayOrPause;
        case Tap::Held: return Step::NextMotion;
        case Tap::Twice:
            // What was ahead at the start is ahead again.
            if (heading_) heading_ = phone_.yaw;
            return Step::None;
    }
    return Step::None;
}

Turn Headset::head() const noexcept {
    // Turning to the right lowers the yaw, as the drone's look does.
    return {yaw_ - wrap(phone_.yaw - heading_.value_or(phone_.yaw)), std::clamp(phone_.pitch, -1.55F, 1.55F), phone_.roll};
}

Headset::Eyes Headset::eyes() const noexcept {
    const std::lock_guard guard{lock_};
    Eyes out;
    out.turn = head();
    const auto at = axes(out.turn);
    const float metre = units();
    const Vec3 middle = walks_ ? neck_ : along(along(neck_, at[1], kNeckUp * metre), at[2], kNeckAhead * metre);
    out.at = {along(middle, at[0], -0.5F * kEyesApart * metre), along(middle, at[0], 0.5F * kEyesApart * metre)};
    return out;
}

RgbaImage Headset::render(const Session* session, const Screen& screen, std::uint32_t render_flags, bool present) {
    if (session == nullptr || !worn()) return {};
    EyeWarp warp;
    {
        const std::lock_guard guard{lock_};
        warp = bend(screen, lenses(), kSharp[static_cast<std::size_t>(chosen_[4])].side);
    }
    const Eyes eyes = this->eyes();
    // Asked for as the picture goes to the glass: where the head is by then.
    warp.late = [this, drawn = eyes.turn] {
        const std::lock_guard guard{lock_};
        return between(drawn, head());
    };
    const float zoom = 2.0F * std::tan(0.5F) * warp.focal / static_cast<float>(std::min(warp.eye_width, warp.eye_height));
    std::array<RgbaImage, 2> pictures;
    EyesShare share;
    warp.share = &share;
    for (int eye = 0; eye < 2; ++eye) {
        EyeWarp one = warp;
        one.eye = eye;
        ViewControls controls;
        controls.fly = true;
        controls.eye = eyes.at[static_cast<std::size_t>(eye)];
        controls.roll = eyes.turn.roll;
        controls.lens_zoom = zoom;
        controls.warp = &one;
        controls.present = present && eye == 1;
        auto& picture = pictures[static_cast<std::size_t>(eye)];
        picture = render_session(session, warp.eye_width, warp.eye_height, eyes.turn.yaw, eyes.turn.pitch, zoom, render_flags, controls);
        if (picture.width < 1) return {};
        // The chip kept the left one and made the whole out of both.
        if (eye == 1 && one.kept) {
            picture.width = warp.width;
            picture.height = warp.height;
            return std::move(picture);
        }
        if (eye == 0 && one.kept) continue;
    }
    if (pictures[0].pixels.empty() || pictures[1].pixels.empty()) return {};
    return through_lenses(warp, pictures[0], pictures[1], warp.late());
}

Headset& worn() noexcept {
    static Headset one;
    return one;
}

}  // namespace dmcresource::spider::headset
