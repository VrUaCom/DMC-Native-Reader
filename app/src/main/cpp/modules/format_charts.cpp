// Pictures of files that hold numbers: lights, tables, records, sound banks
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

void ring(Canvas& canvas, int cx, int cy, double radius, Rgb c, int x0, int y0, int x1, int y1) {
    const int steps = std::clamp(static_cast<int>(radius * 4.0), 24, 2400);
    for (int i = 0; i < steps; ++i) {
        const double a = i * 6.283185307179586 / steps;
        const int x = cx + static_cast<int>(std::lround(std::cos(a) * radius)), y = cy + static_cast<int>(std::lround(std::sin(a) * radius));
        if (x >= x0 && x < x1 && y >= y0 && y < y1) canvas.put(x, y, c);
    }
}

void arrow(Canvas& canvas, double x0, double y0, double x1, double y1, Rgb c) {
    const double dx = x1 - x0, dy = y1 - y0, length = std::hypot(dx, dy);
    const auto line = [&](double ax, double ay, double bx, double by) {
        canvas.line(static_cast<int>(ax), static_cast<int>(ay), static_cast<int>(bx), static_cast<int>(by), c);
    };
    line(x0, y0, x1, y1);
    if (length < 1.0) return;
    const double ux = dx / length * 14.0, uy = dy / length * 14.0;
    line(x1, y1, x1 - ux - uy * 0.5, y1 - uy + ux * 0.5);
    line(x1, y1, x1 - ux + uy * 0.5, y1 - uy - ux * 0.5);
}

// A light's colour as bright as it can be drawn: its hue stays readable.
Rgb lit(const std::array<std::uint16_t, 3>& rgb) {
    const int top = std::max({static_cast<int>(rgb[0]), static_cast<int>(rgb[1]), static_cast<int>(rgb[2])});
    if (top == 0) return raster::kDim;
    const auto part = [&](std::uint16_t v) { return static_cast<std::uint8_t>(v * 255 / top); };
    return {part(rgb[0]), part(rgb[1]), part(rgb[2])};
}

double reach_of(const game_lights::LightRecord& light) {
    return light.type == 0U && light.falloff > 0.0F ? 1.0 / std::sqrt(static_cast<double>(light.falloff)) : 0.0;
}

}  // namespace

ImagePreview render_light_view(const game_lights::LightTable& table) {
    Canvas canvas{kViewWidth, kViewHeight};
    std::vector<const game_lights::LightRecord*> points, others;
    for (const auto& light : table.records)
        if (light.active) (light.type == 0U ? points : others).push_back(&light);
    const int top = heading(canvas, "STAGE LIGHTS  " + std::to_string(points.size()) + " POINT  " + std::to_string(others.size()) + " OTHER",
                            "DOT = POINT LIGHT   CIRCLE = WHERE ITS LIGHT ENDS   ARROW = DIRECTIONAL LIGHT",
                            "COLOURS AT FULL BRIGHTNESS; THE SWATCHES BELOW ARE AS STORED");

    // Both drawings on one scale, around every point light and its reach.
    std::array<double, 3> low{}, high{};
    for (std::size_t axis = 0; axis < 3U; ++axis) {
        low[axis] = points.empty() ? -1000.0 : std::numeric_limits<double>::max();
        high[axis] = points.empty() ? 1000.0 : std::numeric_limits<double>::lowest();
        for (const auto* light : points) {
            // A far reach may leave the drawing: the lights stay apart.
            const double reach = std::min(reach_of(*light), 1500.0);
            low[axis] = std::min(low[axis], static_cast<double>(light->position[axis]) - reach);
            high[axis] = std::max(high[axis], static_cast<double>(light->position[axis]) + reach);
        }
    }
    const auto view = [&](std::string_view name, int y0, int y1, std::size_t vertical, bool up) {
        canvas.fill(kLeft, y0, kRight, y1, raster::kPanel);
        canvas.text(kLeft + 8, y0 + 8, name, raster::kLabel, kSmall);
        const double wide = std::max(1.0, high[0] - low[0]), tall = std::max(1.0, high[vertical] - low[vertical]);
        const double scale = std::min((kRight - kLeft - 60) / wide, (y1 - y0 - 80) / tall);
        const double mx = (kLeft + kRight) / 2.0, my = (y0 + y1) / 2.0 + 8.0;
        const auto place = [&](const std::array<float, 3>& p) {
            const double v = (p[vertical] - (low[vertical] + high[vertical]) / 2.0) * scale;
            return std::array{mx + (p[0] - (low[0] + high[0]) / 2.0) * scale, my + (up ? -v : v)};
        };
        // A grid of round steps.
        double step = 100.0;
        while (step * scale < 60.0) step *= step * scale * 5.0 < 60.0 ? 10.0 : 5.0;
        for (double x = std::ceil(low[0] / step) * step; x <= high[0]; x += step) {
            const int at = static_cast<int>(mx + (x - (low[0] + high[0]) / 2.0) * scale);
            canvas.line(at, y0 + 30, at, y1 - 24, raster::kGrid);
            canvas.text(at + 3, y1 - 18, number(x), raster::kDim, 1);
        }
        for (double v = std::ceil(low[vertical] / step) * step; v <= high[vertical]; v += step) {
            const double off = (v - (low[vertical] + high[vertical]) / 2.0) * scale;
            const int at = static_cast<int>(my + (up ? -off : off));
            if (at < y0 + 30 || at > y1 - 24) continue;
            canvas.line(kLeft + 30, at, kRight - 6, at, raster::kGrid);
            canvas.text(kLeft + 4, at - 3, number(v), raster::kDim, 1);
        }
        for (const auto* light : points) {
            const auto at = place(light->position);
            ring(canvas, static_cast<int>(at[0]), static_cast<int>(at[1]), reach_of(*light) * scale, lit(light->rgb), kLeft, y0 + 26, kRight, y1);
        }
        for (const auto* light : points) {
            const auto at = place(light->position);
            canvas.circle(static_cast<int>(at[0]), static_cast<int>(at[1]), 8, lit(light->rgb));
            canvas.text(static_cast<int>(at[0]) + 12, static_cast<int>(at[1]) - 6, std::to_string(light->index), raster::kLabel, kSmall);
        }
        // A directional light shines from its point, however far: an arrow
        // from there towards the middle.
        int side = 0;
        for (const auto* light : others) {
            const double dx = light->position[0], dv = up ? -light->position[vertical] : light->position[vertical], length = std::hypot(dx, dv);
            if (light->type != 1U || length < 1.0e-6) continue;
            const double cx = kRight - 70.0 - side * 110.0, cy = y0 + 76.0;
            arrow(canvas, cx + dx / length * 36.0, cy + dv / length * 36.0, cx - dx / length * 20.0, cy - dv / length * 20.0, lit(light->rgb));
            canvas.text(static_cast<int>(cx) - 8, y0 + 8, std::to_string(light->index), raster::kLabel, kSmall);
            ++side;
        }
    };
    const std::size_t listed = points.size() + others.size() + 2U;
    const int list_h = std::min(420, static_cast<int>((listed + 1U) / 2U) * 28 + 12);
    const int middle = kViewHeight - list_h, half = top + (middle - top) * 58 / 100;
    view("FROM ABOVE  (X RIGHT, Z DOWN)", top, half - 8, 2U, false);
    view("FROM THE SIDE  (X RIGHT, Y UP)", half, middle - 8, 1U, true);

    int row = 0;
    const auto swatch = [&](const std::array<float, 3>& rgb, const std::string& text) {
        const int x = kLeft + (row % 2) * (kViewWidth / 2), y = middle + 4 + row / 2 * 28;
        ++row;
        if (y + 22 > kViewHeight) return;
        const auto part = [](float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.0F, 255.0F)); };
        canvas.fill(x, y, x + 40, y + 22, {part(rgb[0]), part(rgb[1]), part(rgb[2])});
        canvas.text(x + 48, y + 4, text, raster::kLabel, kSmall);
    };
    swatch(table.ambient, "AMBIENT, STAGE OBJECTS");
    swatch(table.ambient_mask2, "AMBIENT, MODELS");
    for (const auto* list : {&points, &others})
        for (const auto* light : *list) {
            std::string text = std::to_string(light->index) + (light->type == 0U ? " POINT" : light->type == 1U ? " DIRECTIONAL" : " TYPE " + std::to_string(light->type));
            if (light->type == 0U) text += " REACH " + number(std::round(reach_of(*light)));
            if (light->colour_modifier != 0U) text += " MODIFIER " + std::to_string(light->colour_modifier);
            swatch({static_cast<float>(light->rgb[0]), static_cast<float>(light->rgb[1]), static_cast<float>(light->rgb[2])}, text);
        }
    return canvas.take();
}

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
            const int room = first + static_cast<int>(c + 1U) * width - 12 - bar_x;
            const int bar = largest[c] > 0.0F ? static_cast<int>(static_cast<float>(room) * std::sqrt(std::abs(row[c]) / largest[c])) : 0;
            if (bar > 0) canvas.fill(bar_x, y + 2, bar_x + bar, y + height - 2, row[c] < 0.0F ? Rgb{200, 90, 90} : Rgb{90, 170, 110});
        }
    }
    if (const auto zero = static_cast<int>(table.rows.size()) - rows; zero > 0 && start + (rows + 1) * height <= kViewHeight)
        canvas.text(kLeft + 4, start + rows * height + 2, "AND " + std::to_string(zero) + " ROWS OF ZEROS", raster::kDim, text);
    return canvas.take();
}

ImagePreview render_record_profile(std::string_view title, const std::vector<std::vector<float>>& records) {
    Canvas canvas{kViewWidth, kViewHeight};
    float largest = 0.0F;
    std::size_t words = 1U;
    for (const auto& record : records) {
        words = std::max(words, record.size());
        for (const float v : record) if (std::isfinite(v)) largest = std::max(largest, std::abs(v));
    }
    const int top = heading(canvas, title, "THE FIELDS HAVE NO KNOWN NAMES: EACH NUMBER THAT IS NOT ZERO, AT ITS PLACE IN THE RECORD",
                            "ONE SCALE FOR ALL RECORDS, UP TO " + number(static_cast<double>(largest)));
    const int count = std::max<int>(1, static_cast<int>(records.size()));
    const int height = std::clamp((kViewHeight - top - 6) / count, 14, 160);
    for (int r = 0; r < static_cast<int>(records.size()); ++r) {
        const int y = top + r * height, base = y + height - 4;
        if (y + height > kViewHeight) break;
        canvas.fill(kLeft, y, kRight, y + height - 3, raster::kPanel);
        canvas.text(kLeft + 4, y + 4, std::to_string(r), raster::kLabel, height > 24 ? kSmall : 1);
        const auto& record = records[static_cast<std::size_t>(r)];
        const double step = (kRight - kLeft - 60.0) / static_cast<double>(words);
        for (std::size_t w = 0; w < record.size(); ++w) {
            if (!std::isfinite(record[w]) || record[w] == 0.0F || largest == 0.0F) continue;
            const int x = kLeft + 56 + static_cast<int>(static_cast<double>(w) * step);
            const int bar = std::max(2, static_cast<int>(static_cast<float>(height - 12) * std::abs(record[w]) / largest));
            canvas.fill(x, base - bar, x + std::max(2, static_cast<int>(step) - 1), base, record[w] < 0.0F ? Rgb{200, 90, 90} : Rgb{120, 170, 230});
        }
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
        const int bar = longest > 0.0 ? static_cast<int>((kRight - 8 - bar_x) * sounds[i].seconds() / longest) : 0;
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
    const auto x_of = [&](float frame) { return kLeft + 8 + static_cast<int>(static_cast<float>(kRight - kLeft - 16) * std::clamp((frame - from) / span, 0.0F, 1.0F)); };
    if (motors) {
        const int bottom = top + 300;
        canvas.fill(kLeft, top, kRight, bottom, raster::kPanel);
        float largest = 1.0F;
        for (const auto& clip : clips) for (const float v : clip.motor) largest = std::max(largest, v);
        const auto y_of = [&](float v) { return bottom - 6 - static_cast<int>(280.0F * std::clamp(v / largest, 0.0F, 1.0F)); };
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
