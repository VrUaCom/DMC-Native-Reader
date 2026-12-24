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
