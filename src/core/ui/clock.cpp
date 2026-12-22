#include "core/ui/clock.h"
#include "core/ui/typography.h"

#include <algorithm>
#include <chrono>
#include <cmath>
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
    (void)std::snprintf(text, sizeof text, "%02d", v);
    return text;
}

// Widths relative to the digit height. Every digit and '-' is equally wide
// (tabular figures), so the time does not jump as it changes.
int charWidth(int height, char c)
{
    if (c == ':' || c == '.' || c == ',')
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

// One segment with pointed ends: a long hexagon, whose ends are cut at 45
// degrees (with an odd thickness the point is one pixel wide).
void horizontalSegment(DisplayList *out, int x, int y, int length, int t, Color color)
{
    if (length <= 0)
        return;
    const int inset = std::min((t - 1) / 2, (length - 1) / 2);
    const int upper = y + t / 2, lower = y + t - t / 2;
    out->shape({{x + inset, y}, {x + length - inset, y}, {x + length, upper}, {x + length, lower},
                {x + length - inset, y + t}, {x + inset, y + t}, {x, lower}, {x, upper}},
               color);
}

void verticalSegment(DisplayList *out, int x, int y, int length, int t, Color color)
{
    if (length <= 0)
        return;
    const int inset = std::min((t - 1) / 2, (length - 1) / 2);
    const int left = x + t / 2, right = x + t - t / 2;
    out->shape({{left, y}, {right, y}, {x + t, y + inset}, {x + t, y + length - inset},
                {right, y + length}, {left, y + length}, {x, y + length - inset}, {x, y + inset}},
               color);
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

namespace {
int tenthOf(double when)
{
    return std::clamp(static_cast<int>((when - std::floor(when)) * 10), 0, 9);
}
}

ClockTime localClockTenths(double when)
{
    ClockTime t = localClock(static_cast<std::time_t>(std::floor(when)));
    t.tenth = tenthOf(when);
    return t;
}

ClockTime utcClockTenths(double when)
{
    ClockTime t = utcClock(static_cast<std::time_t>(std::floor(when)));
    t.tenth = tenthOf(when);
    return t;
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
        } else if (c == ',') { // a point on the baseline with a tail below it
            out->fill({x + (w - t) / 2, y + height - t, t, t}, color);
            out->fill({x + (w - t) / 2, y + height, std::max(1, t * 2 / 3), t}, color);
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
    std::string localText = two(local.hour) + ":" + two(local.minute) + ":" + two(local.second);
    std::string zuluText = two(utc.hour) + ":" + two(utc.minute) + ":" + two(utc.second);
    if (local.tenth >= 0 && utc.tenth >= 0) { // tenths: a point and one digit more
        localText += "." + std::to_string(local.tenth % 10);
        zuluText += "." + std::to_string(utc.tenth % 10);
    }

    // One block centred in the cell: the date on top, set apart, and under it
    // local time and Zulu time side by side, each under a quiet label. The
    // date is as wide as one time (so it comes out a little smaller), centred
    // over both. Only white and grey; plenty of margin.
    // The labels are text: the wall's small text when it has a typography.
    // The digits are graphics and keep their own size. When the labels do not
    // fit, they step down before they go: first without the offset, then in
    // smaller text, down to six tenths of the small text.
    struct Labels { std::string local, zulu; int size; };
    std::vector<Labels> steps;
    const Typography *type = wallTypography();
    const std::string fullLocal = "LOCAL  " + offsetLabel(offsetMinutes), fullZulu = "ZULU  UTC";
    if (type) {
        const int smallest = std::max(kMinTextSize, type->small * 6 / 10);
        for (int s = type->small;; s = std::max(smallest, s * 85 / 100)) {
            steps.push_back({fullLocal, fullZulu, s});
            steps.push_back({"LOCAL", "ZULU", s});
            if (s <= smallest)
                break;
        }
    } else {
        steps.push_back({fullLocal, fullZulu, 0});
        steps.push_back({"LOCAL", "ZULU", 0});
    }
    std::string localLabel, zuluLabel;
    int labelSize = 0;
    FontMetrics m = metrics;
    int labelH = 0, labelGap = 0;
    const int margin = std::max(6, std::min(area.width, area.height) * 12 / 100);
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
    bool labels = false;
    int width = 0;
    for (const Labels &step : steps) {
        localLabel = step.local;
        zuluLabel = step.zulu;
        labelSize = step.size;
        m = type ? wallMeasure()(labelSize) : metrics;
        labelH = m.lineHeight;
        labelGap = std::max(2, labelH / 2);
        width = widest(true);
        const int longest = static_cast<int>(std::max(localLabel.size(), zuluLabel.size()));
        // Labels must fit over each time and not squeeze the clock too much.
        if (width >= availW / 3 && layout(width, true).timeW >= m.charWidth * longest) {
            labels = true;
            break;
        }
    }
    if (!labels)
        width = widest(false);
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
        out->text(x, y, c::textDim, localLabel, labelSize);
        out->text(zuluX, y, c::textDim, zuluLabel, labelSize);
        y += labelH + labelGap;
    }
    drawSegments(out, x, y, l.timeH, localText, c::text);
    drawSegments(out, zuluX, y, l.timeH, zuluText, c::text);
}

bool isClockCommand(const std::vector<std::string> &command)
{
    return !command.empty() && command[0] == "wonderwall:clock" &&
           (command.size() == 1 || (command.size() == 2 && command[1] == "tenths"));
}

bool clockShowsTenths(const std::vector<std::string> &command)
{
    return isClockCommand(command) && command.size() == 2;
}

bool isCountdownCommand(const std::vector<std::string> &command)
{
    return command.size() == 2 && command[0] == "wonderwall:countdown";
}

namespace {
// Reads exactly `digits` digits at `*p`.
bool number(const std::string &s, std::size_t *p, int digits, int *out)
{
    int v = 0;
    for (int i = 0; i < digits; ++i, ++*p) {
        if (*p >= s.size() || s[*p] < '0' || s[*p] > '9')
            return false;
        v = v * 10 + (s[*p] - '0');
    }
    *out = v;
    return true;
}

bool literal(const std::string &s, std::size_t *p, char c)
{
    if (*p >= s.size() || s[*p] != c)
        return false;
    ++*p;
    return true;
}

// "HH:MM" or "HH:MM:SS" at `*p`.
bool timeOfDay(const std::string &s, std::size_t *p, int *h, int *m, int *sec)
{
    *sec = 0;
    if (!number(s, p, 2, h) || !literal(s, p, ':') || !number(s, p, 2, m))
        return false;
    if (*p < s.size() && s[*p] == ':') {
        ++*p;
        if (!number(s, p, 2, sec))
            return false;
    }
    return *h < 24 && *m < 60 && *sec < 60;
}

bool localTime(int year, int month, int day, int h, int m, int sec, std::time_t *out)
{
    std::tm t{};
    t.tm_year = year - 1900;
    t.tm_mon = month - 1;
    t.tm_mday = day;
    t.tm_hour = h;
    t.tm_min = m;
    t.tm_sec = sec;
    t.tm_isdst = -1;
    const std::time_t when = std::mktime(&t);
    // mktime moves 30.02 to March: such a date is not one.
    if (when == static_cast<std::time_t>(-1) || t.tm_year != year - 1900 || t.tm_mon != month - 1 || t.tm_mday != day)
        return false;
    *out = when;
    return true;
}
}

bool parseCountdownTarget(const std::string &text, std::time_t now, std::time_t *target, std::string *error)
{
    std::string s = text;
    s.erase(0, s.find_first_not_of(" \t"));
    s.erase(s.find_last_not_of(" \t") + 1);
    const auto bad = [&] {
        if (error)
            *error = "Give the time to count down to, like 2026-12-24 18:00, 24.12.2026 18:00 or 18:00.";
        return false;
    };
    std::size_t p = 0;
    int year = 0, month = 0, day = 0, h = 0, m = 0, sec = 0;
    if (s.size() >= 10 && s[4] == '-') { // 2026-12-24
        if (!number(s, &p, 4, &year) || !literal(s, &p, '-') || !number(s, &p, 2, &month) || !literal(s, &p, '-') ||
            !number(s, &p, 2, &day))
            return bad();
    } else if (s.size() >= 10 && s[2] == '.') { // 24.12.2026
        if (!number(s, &p, 2, &day) || !literal(s, &p, '.') || !number(s, &p, 2, &month) || !literal(s, &p, '.') ||
            !number(s, &p, 4, &year))
            return bad();
    } else { // a time alone: the next time the clock shows it
        if (!timeOfDay(s, &p, &h, &m, &sec) || p != s.size())
            return bad();
        const ClockTime today = localClock(now);
        std::time_t when = 0;
        if (!localTime(today.year, today.month, today.day, h, m, sec, &when))
            return bad();
        if (when <= now) { // tomorrow: through mktime, so a month's end is handled
            std::tm t{};
            t.tm_year = today.year - 1900;
            t.tm_mon = today.month - 1;
            t.tm_mday = today.day + 1;
            t.tm_hour = h;
            t.tm_min = m;
            t.tm_sec = sec;
            t.tm_isdst = -1;
            when = std::mktime(&t);
        }
        *target = when;
        return true;
    }
    if (p < s.size()) { // the time of day, after a space or a T
        if (s[p] != ' ' && s[p] != 'T')
            return bad();
        while (p < s.size() && (s[p] == ' ' || s[p] == 'T'))
            ++p;
        if (!timeOfDay(s, &p, &h, &m, &sec) || p != s.size())
            return bad();
    }
    if (year < 1970 || year > 9999 || month < 1 || month > 12 || day < 1 || day > 31 ||
        !localTime(year, month, day, h, m, sec, target))
        return bad();
    return true;
}

std::string countdownTargetLabel(std::time_t target)
{
    const ClockTime t = localClock(target);
    std::string label = two(t.day) + "." + two(t.month) + "." + std::to_string(t.year) + " " + two(t.hour) + ":" +
                        two(t.minute);
    if (t.second)
        label += ":" + two(t.second);
    return label;
}

std::string countdownText(double remainingSeconds)
{
    const long long hundredths =
        remainingSeconds > 0 ? static_cast<long long>(std::ceil(remainingSeconds * 100 - 1e-6)) : 0;
    const long long s = hundredths / 100, hours = s / 3600;
    return (hours < 10 ? "0" : "") + std::to_string(hours) + ":" + two(static_cast<int>(s / 60 % 60)) + ":" +
           two(static_cast<int>(s % 60)) + "," + two(static_cast<int>(hundredths % 100));
}

Color countdownColor(double remainingSeconds, double window)
{
    const double f = window > 0 ? std::clamp(1.0 - remainingSeconds / window, 0.0, 1.0) : 1.0;
    // White, then yellow halfway, then red.
    const Color white = colors::text, yellow{245, 200, 40}, red{235, 38, 38};
    const Color &from = f < 0.5 ? white : yellow, &to = f < 0.5 ? yellow : red;
    const double g = f < 0.5 ? f * 2 : (f - 0.5) * 2;
    const auto mix = [g](std::uint8_t a, std::uint8_t b) {
        return static_cast<std::uint8_t>(std::lround(a + (b - a) * g));
    };
    return {mix(from.r, to.r), mix(from.g, to.g), mix(from.b, to.b)};
}

double epochSeconds()
{
    using namespace std::chrono;
    return duration<double>(system_clock::now().time_since_epoch()).count();
}

void renderCountdown(DisplayList *out, const Rect &area, double remainingSeconds, double window,
                     const std::string &targetLabel, const FontMetrics &metrics)
{
    out->fill(area, colors::background);
    const std::string text = countdownText(remainingSeconds);
    const int margin = std::max(6, std::min(area.width, area.height) * 10 / 100);
    const int availW = area.width - 2 * margin, availH = area.height - 2 * margin;
    if (availW < 20 || availH < 12)
        return;
    const std::string label = "TO  " + targetLabel;
    const Typography *type = wallTypography(); // the label is text: the wall's small text
    const int labelSize = type ? type->small : 0;
    const FontMetrics m = type ? wallMeasure()(labelSize) : metrics;
    const int labelW = m.charWidth * static_cast<int>(label.size());
    int height = heightForWidth(text, availW);
    const int gap = std::max(4, height / 3);
    bool labelled = labelW <= availW && height + gap + m.lineHeight <= availH;
    if (labelled)
        height = std::min(height, availH - gap - m.lineHeight);
    else
        height = std::min(height, availH);
    if (height < 6)
        return;
    labelled = labelled && height >= 3 * m.lineHeight / 2; // not under digits smaller than it
    const int width = segmentsWidth(height, text);
    const int total = height + (labelled ? gap + m.lineHeight : 0);
    const int y = area.y + (area.height - total) / 2;
    drawSegments(out, area.x + (area.width - width) / 2, y, height, text, countdownColor(remainingSeconds, window));
    if (labelled)
        out->text(area.x + (area.width - labelW) / 2, y + height + gap, colors::textDim, label, labelSize);
}

} // namespace ww::ui
