// Pictures of files that hold numbers: tables, records, sound banks
// and cutscene clips. What each field is comes from the readers; a field
// without a name is drawn as a number, never as a guess.
#include "dmcresource/format_views.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

#include "dmcresource/raster_card.h"

namespace dmcresource::views {
namespace {

using raster::Canvas;
using raster::Rgb;

constexpr int kScale = 3, kSmall = 2;
constexpr int kLeft = 10, kRight = kViewWidth - 10;

std::string number(double v) {
    char text[32];
    std::snprintf(text, sizeof text, "%.4g", v);
    return text;
}

// Title and up to two lines under it; the y below them.
int heading(Canvas& canvas, std::string_view title, std::string_view note, std::string_view more = {}) {
    canvas.text(kLeft, 8, title, raster::kAccent, kScale);
    int y = 10 + 9 * kScale;
    for (const std::string_view line : {note, more}) {
        if (line.empty()) continue;
        canvas.text(kLeft, y, line, raster::kDim, kSmall);
        y += 9 * kSmall;
    }
    return y + 8;
}

}  // namespace

ImagePreview render_number_table(const NumberTable& table) {
    Canvas canvas{kViewWidth, kViewHeight};
    const int top = heading(canvas, table.title, table.note, "BAR = SIZE WITHIN ITS COLUMN (SQUARE ROOT); GREEN ABOVE ZERO, RED BELOW");
    const int columns = std::max<int>(1, static_cast<int>(table.columns.size()));
    int rows = static_cast<int>(table.rows.size());  // without the rows of zeros at the end
    while (rows > 1 && std::ranges::all_of(table.rows[static_cast<std::size_t>(rows - 1)], [](float v) { return v == 0.0F; })) --rows;
    std::vector<float> largest(static_cast<std::size_t>(columns), 0.0F);
    for (const auto& row : table.rows)
        for (std::size_t c = 0; c < row.size() && c < largest.size(); ++c)
            if (std::isfinite(row[c])) largest[c] = std::max(largest[c], std::abs(row[c]));
    const int first = 64, width = (kRight - first) / columns, start = top + 9 * kSmall + 6;
    for (int c = 0; c < columns; ++c) canvas.text(first + c * width, top, table.columns[static_cast<std::size_t>(c)], raster::kLabel, kSmall);
    const int height = std::clamp((kViewHeight - start - 6) / std::max(1, rows), 9, 44), text = height >= 18 ? kSmall : 1;
    for (int r = 0; r < rows; ++r) {
        const int y = start + r * height;
        if (y + height > kViewHeight) break;  // the rest is in Info
        if (r % 2 == 0) canvas.fill(kLeft, y, kRight, y + height, raster::kPanel);
        const int line = y + (height - 7 * text) / 2;
        canvas.text(kLeft + 4, line, std::to_string(r), raster::kDim, text);
        const auto& row = table.rows[static_cast<std::size_t>(r)];
        for (std::size_t c = 0; c < row.size() && c < largest.size(); ++c) {
            const int x = first + static_cast<int>(c) * width, bar_x = x + 6 * text * 9;
            if (!std::isfinite(row[c])) {
                canvas.text(x, line, "INT", raster::kDim, text);
                continue;
            }
            canvas.text(x, line, number(static_cast<double>(row[c])), row[c] == 0.0F ? raster::kDim : raster::kLabel, text);
            const int room = first + raster::whole(c + 1U) * width - 12 - bar_x;
            const int bar = largest[c] > 0.0F ? raster::whole(static_cast<float>(room) * std::sqrt(std::abs(row[c]) / largest[c])) : 0;
            if (bar > 0) canvas.fill(bar_x, y + 2, bar_x + bar, y + height - 2, row[c] < 0.0F ? Rgb{200, 90, 90} : Rgb{90, 170, 110});
        }
    }
    if (const auto zero = static_cast<int>(table.rows.size()) - rows; zero > 0 && start + (rows + 1) * height <= kViewHeight)
        canvas.text(kLeft + 4, start + rows * height + 2, "AND " + std::to_string(zero) + " ROWS OF ZEROS", raster::kDim, text);
    return canvas.take();
}

ImagePreview render_camera_paths(const std::vector<known_fields::CameraPath>& paths) {
    Canvas canvas{kViewWidth, kViewHeight};
    const int top = heading(canvas, "CAMERA FLIGHTS  " + std::to_string(paths.size()), "FROM ABOVE: BLUE THE CAMERA, ORANGE WHERE IT LOOKS; GREEN DOT: THE START",
                            "EACH FLIGHT TO ITS OWN SCALE");
    const int count = std::max<int>(1, static_cast<int>(paths.size()));
    int columns = 1;
    while (columns * columns < count) ++columns;
    const int rows = (count + columns - 1) / columns, wide = (kRight - kLeft) / columns, tall = (kViewHeight - top - 6) / rows;
    constexpr Rgb eye{120, 170, 230}, look{235, 160, 70}, sight{70, 74, 86}, start{90, 190, 120};
    for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
        const auto& path = paths[static_cast<std::size_t>(i)];
        const int x0 = kLeft + i % columns * wide, y0 = top + i / columns * tall;
        canvas.fill(x0, y0, x0 + wide - 4, y0 + tall - 4, raster::kPanel);
        canvas.text(x0 + 4, y0 + 4, std::to_string(i) + (wide > 150 ? "  " + std::to_string(path.frames) + " FRAMES" : ""), raster::kLabel, wide > 240 ? kSmall : 1);
        float low[2]{1e30F, 1e30F}, high[2]{-1e30F, -1e30F};
        for (const auto* line : {&path.eye, &path.target})
            for (const auto& p : *line)
                for (int a = 0; a < 2; ++a) {
                    low[a] = std::min(low[a], p[static_cast<std::size_t>(a * 2)]);
                    high[a] = std::max(high[a], p[static_cast<std::size_t>(a * 2)]);
                }
        const float size = std::max({high[0] - low[0], high[1] - low[1], 1.0F});
        if (path.eye.empty() || !std::isfinite(size)) continue;
        const int room = std::max(8, std::min(wide, tall - 20) - 28);
        const auto at = [&](const std::array<float, 3>& p) {
            return std::pair{x0 + wide / 2 + raster::whole((p[0] - (low[0] + high[0]) / 2.0F) / size * static_cast<float>(room)),
                             y0 + 10 + tall / 2 + raster::whole((p[2] - (low[1] + high[1]) / 2.0F) / size * static_cast<float>(room))};
        };
        for (std::size_t p = 0; p < path.eye.size(); ++p) {
            const auto [ex, ey] = at(path.eye[p]);
            const auto [tx, ty] = at(path.target[p]);
            canvas.line(ex, ey, tx, ty, sight);
        }
        for (std::size_t p = 1; p < path.eye.size(); ++p) {
            const auto [ax, ay] = at(path.target[p - 1]);
            const auto [bx, by] = at(path.target[p]);
            canvas.line(ax, ay, bx, by, look);
            const auto [cx, cy] = at(path.eye[p - 1]);
            const auto [dx, dy] = at(path.eye[p]);
            canvas.line(cx, cy, dx, dy, eye);
        }
        const auto [sx, sy] = at(path.eye.front());
        canvas.fill(sx - 3, sy - 3, sx + 4, sy + 4, start);
    }
    return canvas.take();
}

ImagePreview render_sound_bank_view(const std::vector<SoundSpan>& sounds) {
    Canvas canvas{kViewWidth, kViewHeight};
    double longest = 0.0, total = 0.0;
    for (const auto& sound : sounds) {
        longest = std::max(longest, sound.seconds());
        total += sound.seconds();
    }
    const int top = heading(canvas, "SOUND BANK  " + std::to_string(sounds.size()) + " SOUNDS",
                            "EACH BAR IS AS LONG AS ITS SOUND PLAYS; ALL TOGETHER " + number(std::round(total * 10.0) / 10.0) + " S",
                            "THE SOUNDS THEMSELVES ARE IN THE VAG FILE BESIDE IT");
    const int height = std::clamp((kViewHeight - top - 6) / std::max<int>(1, static_cast<int>(sounds.size())), 10, 60);
    const int text = height >= 18 ? kSmall : 1, bar_x = kLeft + 6 * text * 26;
    for (std::size_t i = 0; i < sounds.size(); ++i) {
        const int y = top + static_cast<int>(i) * height;
        if (y + height > kViewHeight) break;
        if (i % 2U == 0U) canvas.fill(kLeft, y, kRight, y + height, raster::kPanel);
        char label[64];
        std::snprintf(label, sizeof label, "%3zu  %6.2f S  %5u HZ", i, sounds[i].seconds(), sounds[i].rate);
        canvas.text(kLeft + 4, y + (height - 7 * text) / 2, label, raster::kLabel, text);
        const int bar = longest > 0.0 ? raster::whole((kRight - 8 - bar_x) * sounds[i].seconds() / longest) : 0;
        canvas.fill(bar_x, y + 3, bar_x + std::max(1, bar), y + height - 3, Rgb{120, 170, 230});
    }
    return canvas.take();
}

ImagePreview render_clips_view(const std::vector<ClipSpan>& clips) {
    Canvas canvas{kViewWidth, kViewHeight};
    float from = 0.0F, to = 1.0F;
    bool motors = false;
    for (const auto& clip : clips) {
        if (std::isfinite(clip.to)) to = std::max(to, clip.to);
        motors = motors || clip.motors;
    }
    if (!clips.empty()) {
        from = to;
        for (const auto& clip : clips) if (std::isfinite(clip.from)) from = std::min(from, clip.from);
    }
    const float span = std::max(1.0F, to - from);
    int top = heading(canvas, "CUTSCENE CLIPS  " + std::to_string(clips.size()),
                      "FRAMES " + number(static_cast<double>(from)) + " TO " + number(static_cast<double>(to)) + ", 60 A SECOND",
                      motors ? "CONTROLLER RUMBLE: LARGE MOTOR ORANGE, SMALL MOTOR BLUE" : "");
    const auto x_of = [&](float frame) { return kLeft + 8 + raster::whole(static_cast<float>(kRight - kLeft - 16) * std::clamp((frame - from) / span, 0.0F, 1.0F)); };
    if (motors) {
        const int bottom = top + 300;
        canvas.fill(kLeft, top, kRight, bottom, raster::kPanel);
        float largest = 1.0F;
        for (const auto& clip : clips) for (const float v : clip.motor) largest = std::max(largest, v);
        const auto y_of = [&](float v) { return bottom - 6 - raster::whole(280.0F * std::clamp(v / largest, 0.0F, 1.0F)); };
        for (const auto& clip : clips) {
            if (!clip.motors) continue;
            const int x0 = x_of(clip.from), x1 = std::max(x0 + 2, x_of(clip.to));
            for (int x = x0; x <= x1; ++x) {
                const float t = static_cast<float>(x - x0) / static_cast<float>(x1 - x0);
                const int large = y_of(clip.motor[0] + (clip.motor[1] - clip.motor[0]) * t), little = y_of(clip.motor[2] + (clip.motor[3] - clip.motor[2]) * t);
                canvas.line(x, large, x, bottom - 6, Rgb{150, 100, 50});
                canvas.fill(x, large - 1, x + 1, large + 2, raster::kAccent);
                if (clip.motor[2] > 0.0F || clip.motor[3] > 0.0F) canvas.fill(x, little - 2, x + 1, little + 2, Rgb{120, 200, 255});
            }
        }
        canvas.text(kLeft + 6, top + 6, number(static_cast<double>(largest)), raster::kDim, kSmall);
        top = bottom + 12;
    }
    const int height = std::clamp((kViewHeight - top - 6) / std::max<int>(1, static_cast<int>(clips.size())), 10, 56);
    const int text = height >= 36 ? kSmall : 1;
    for (std::size_t i = 0; i < clips.size(); ++i) {
        const int y = top + static_cast<int>(i) * height;
        if (y + height > kViewHeight) break;
        if (i % 2U == 0U) canvas.fill(kLeft, y, kRight, y + height, raster::kPanel);
        const int x0 = x_of(clips[i].from), x1 = std::max(x0 + 3, x_of(clips[i].to));
        canvas.text(kLeft + 6, y + 3, clips[i].label, raster::kLabel, text);
        canvas.fill(x0, y + 5 + 7 * text, x1, y + height - 3, i % 2U == 0U ? Rgb{120, 170, 230} : Rgb{140, 210, 160});
    }
    return canvas.take();
}

}  // namespace dmcresource::views
