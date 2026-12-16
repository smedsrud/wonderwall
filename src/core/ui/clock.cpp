#include "core/ui/clock.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace ww::ui {

namespace {
ClockTime fromTm(const std::tm &t)
{
    return {t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec};
}

std::string two(int v)
{
    char text[8];
    std::snprintf(text, sizeof text, "%02d", v);
    return text;
}

// Widths relative to the digit height. Every digit and '-' is equally wide
// (tabular figures), so the time does not jump as it changes.
int charWidth(int height, char c)
{
    if (c == ':' || c == '.')
        return std::max(2, height * 18 / 100);
    if (c == ' ')
        return std::max(2, height * 30 / 100);
    return std::max(3, height * 52 / 100); // digit or '-'
}

int glyphGap(int height)
{
    return std::max(1, height * 15 / 100); // air between characters
}

int stroke(int height)
{
    return std::max(1, height / 11);
}

// One segment with pointed ends (a long hexagon), drawn as one-pixel rows
// (horizontal) or columns (vertical) whose length shrinks towards the edges.
void horizontalSegment(DisplayList *out, int x, int y, int length, int t, Color color)
{
    for (int k = 0; k < t; ++k) {
        const int inset = std::abs(2 * k - (t - 1)) / 2;
        if (length - 2 * inset > 0)
            out->fill({x + inset, y + k, length - 2 * inset, 1}, color);
    }
}

void verticalSegment(DisplayList *out, int x, int y, int length, int t, Color color)
{
    for (int k = 0; k < t; ++k) {
        const int inset = std::abs(2 * k - (t - 1)) / 2;
        if (length - 2 * inset > 0)
            out->fill({x + k, y + inset, 1, length - 2 * inset}, color);
    }
}
}

ClockTime localClock(std::time_t when)
{
    std::tm t{};
#ifdef _WIN32
    localtime_s(&t, &when);
#else
    localtime_r(&when, &t);
#endif
    return fromTm(t);
}

ClockTime utcClock(std::time_t when)
{
    std::tm t{};
#ifdef _WIN32
    gmtime_s(&t, &when);
#else
    gmtime_r(&when, &t);
#endif
    return fromTm(t);
}

int utcOffsetMinutes(std::time_t when)
{
    const ClockTime l = localClock(when), u = utcClock(when);
    // Days apart can only be -1, 0 or 1; compare as minutes of a day plus that.
    const auto dayNumber = [](const ClockTime &c) { return c.year * 400 + c.month * 32 + c.day; };
    int days = 0;
    if (dayNumber(l) > dayNumber(u))
        days = 1;
    else if (dayNumber(l) < dayNumber(u))
        days = -1;
    return days * 1440 + (l.hour * 60 + l.minute) - (u.hour * 60 + u.minute);
}

std::string offsetLabel(int minutes)
{
    if (minutes == 0)
        return "UTC";
    const int a = std::abs(minutes);
    return std::string("UTC") + (minutes > 0 ? "+" : "-") + two(a / 60) + ":" + two(a % 60);
}

std::uint8_t segmentsFor(char c)
{
    static constexpr std::uint8_t digits[10] = {0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f};
    if (c >= '0' && c <= '9')
        return digits[c - '0'];
    return c == '-' ? 0x40 : 0;
}

int segmentsWidth(int height, const std::string &text)
{
    int width = 0;
    for (std::size_t i = 0; i < text.size(); ++i)
        width += charWidth(height, text[i]) + (i + 1 < text.size() ? glyphGap(height) : 0);
    return width;
}

int drawSegments(DisplayList *out, int x, int y, int height, const std::string &text, Color color)
{
    const int gap = glyphGap(height);
    const int t = stroke(height);
    const int s = std::max(1, t / 3); // the thin gap between neighbouring segments
    const int start = x;
    for (char c : text) {
        const int w = charWidth(height, c);
        if (c == ':') {
            const int cx = x + (w - t) / 2;
            out->fill({cx, y + height * 32 / 100 - t / 2, t, t}, color);
            out->fill({cx, y + height * 68 / 100 - t / 2, t, t}, color);
        } else if (c == '.') {
            out->fill({x + (w - t) / 2, y + height - t, t, t}, color); // on the baseline
        } else if (const std::uint8_t bits = segmentsFor(c)) {
            const int mid = y + height / 2 - t / 2;
            const int bottom = y + height - t;
            // '1' stands in the middle of its place, so "12" has no hole in it.
            const int left = c == '1' ? x + (w - t) / 2 : x, right = c == '1' ? left : x + w - t;
            const int hx = x + t / 2 + s, hl = w - t - 2 * s; // horizontal: between the verticals
            const int upper = y + t / 2 + s, upperL = mid + t / 2 - s - upper;
            const int lower = mid + t / 2 + s, lowerL = bottom + t / 2 - s - lower;
            if (bits & 0x01) horizontalSegment(out, hx, y, hl, t, color);
            if (bits & 0x40) horizontalSegment(out, hx, mid, hl, t, color);
            if (bits & 0x08) horizontalSegment(out, hx, bottom, hl, t, color);
            if (bits & 0x20) verticalSegment(out, left, upper, upperL, t, color);
            if (bits & 0x02) verticalSegment(out, right, upper, upperL, t, color);
            if (bits & 0x10) verticalSegment(out, left, lower, lowerL, t, color);
            if (bits & 0x04) verticalSegment(out, right, lower, lowerL, t, color);
        }
        x += w + gap;
    }
    return x - start - (text.empty() ? 0 : gap);
}

namespace {
// The tallest digit height whose row is at most `width` wide.
int heightForWidth(const std::string &text, int width)
{
    int lo = 0, hi = 4096;
    while (lo < hi) {
        const int mid = (lo + hi + 1) / 2;
        if (segmentsWidth(mid, text) <= width)
            lo = mid;
        else
            hi = mid - 1;
    }
    return lo;
}
}

void renderClock(DisplayList *out, const Rect &area, const ClockTime &local, const ClockTime &utc,
                 int offsetMinutes, const FontMetrics &metrics)
{
    namespace c = colors;
    out->fill(area, c::background);
    const std::string date = two(local.day) + "." + two(local.month) + "." + std::to_string(local.year); // 16.12.2026
    const std::string localText = two(local.hour) + ":" + two(local.minute) + ":" + two(local.second);
    const std::string zuluText = two(utc.hour) + ":" + two(utc.minute) + ":" + two(utc.second);

    // One block centred in the cell: the date on top, set apart, and under it
    // local time and Zulu time side by side, each under a quiet label. The
    // date is as wide as one time (so it comes out a little smaller), centred
    // over both. Only white and grey; plenty of margin.
    const std::string localLabel = "LOCAL  " + offsetLabel(offsetMinutes);
    const std::string zuluLabel = "ZULU  UTC";
    const int margin = std::max(6, std::min(area.width, area.height) * 12 / 100);
    const int labelH = metrics.lineHeight;
    const int labelGap = std::max(2, labelH / 2);
    const int availW = area.width - 2 * margin, availH = area.height - 2 * margin;
    if (availW < 20 || availH < 12)
        return; // the cell is too small for a clock

    struct Layout { int timeW, timeH, dateH, columnGap, dateGap, height; };
    const auto layout = [&](int width, bool labels) {
        Layout l{};
        l.columnGap = width * 12 / 100;
        l.timeW = (width - l.columnGap) / 2;
        l.timeH = heightForWidth(localText, l.timeW);
        l.dateH = heightForWidth(date, l.timeW);
        l.dateGap = l.timeH * 80 / 100;
        l.height = l.dateH + l.dateGap + (labels ? labelH + labelGap : 0) + l.timeH;
        return l;
    };
    const auto widest = [&](bool labels) { // the widest block that fits the height
        int lo = 0, hi = availW;
        while (lo < hi) {
            const int mid = (lo + hi + 1) / 2;
            if (layout(mid, labels).height <= availH)
                lo = mid;
            else
                hi = mid - 1;
        }
        return lo;
    };
    bool labels = true;
    int width = widest(true);
    // Labels must fit over each time; if the cell is too small, leave them out.
    if (width < availW / 3 || layout(width, true).timeW < metrics.charWidth * static_cast<int>(localLabel.size())) {
        labels = false;
        width = widest(false);
    }
    const Layout l = layout(width, labels);
    if (l.dateH < 6)
        return;
    const int x = area.x + (area.width - width) / 2;
    int y = area.y + (area.height - l.height) / 2;
    const int dateW = segmentsWidth(l.dateH, date);
    drawSegments(out, x + (width - dateW) / 2, y, l.dateH, date, c::textDim);
    y += l.dateH + l.dateGap;
    const int zuluX = x + l.timeW + l.columnGap;
    if (labels) {
        out->text(x, y, c::textDim, localLabel);
        out->text(zuluX, y, c::textDim, zuluLabel);
        y += labelH + labelGap;
    }
    drawSegments(out, x, y, l.timeH, localText, c::text);
    drawSegments(out, zuluX, y, l.timeH, zuluText, c::text);
}

bool isClockCommand(const std::vector<std::string> &command)
{
    return command.size() == 1 && command[0] == "wonderwall:clock";
}

} // namespace ww::ui
