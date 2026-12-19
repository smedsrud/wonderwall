#include "core/ui/incidents.h"

#include <algorithm>
#include <cmath>

namespace ww::ui {

namespace {
constexpr Color kSign{238, 238, 232};
constexpr Color kInk{32, 34, 38};          // the sign's print and frames
constexpr Color kNote{253, 224, 71};       // the sticky note
constexpr Color kNoteGlue{238, 206, 58};   // its sticky strip at the top
constexpr Color kNoteShadow{196, 196, 186};
constexpr Color kPen{28, 40, 120};         // the marker the 0 is written with

const char *const kLines[] = {"DAYS WITHOUT", "INCIDENTS"};
constexpr int kLongest = 12; // characters in the longest line

// The biggest font (pixels high) whose two lines fit `width` x `height`.
int fontFor(FontMeasure measure, int width, int height)
{
    int best = 0;
    for (int size = 8; size <= 400; size += 2) {
        const FontMetrics m = measure(size);
        if (m.charWidth * kLongest > width || 2 * m.lineHeight > height)
            break;
        best = size;
    }
    return best;
}

// A hand-written 0 in `note`: a tilted oval of round dots, a little uneven,
// its end running past its start as a pen does.
void writeZero(DisplayList *out, const Rect &note)
{
    const double cx = note.x + note.width * 0.5, cy = note.y + note.height * 0.56;
    const double rx = note.width * 0.22, ry = note.height * 0.31;
    const int pen = std::max(2, note.width / 13);
    const double tilt = -0.22; // radians: leaning right, as written
    const double c = std::cos(tilt), s = std::sin(tilt);
    const double around = 2 * 3.14159265358979 * std::max(rx, ry);
    const int steps = std::max(24, static_cast<int>(around / std::max(1.0, pen / 3.0)));
    const double from = -1.9, to = from + 2 * 3.14159265358979 + 0.55; // a little past the start
    for (int i = 0; i <= steps; ++i) {
        const double a = from + (to - from) * i / steps;
        const double wobble = 1 + 0.045 * std::sin(3 * a + 0.7) + 0.025 * std::sin(7 * a);
        const double drift = (a - from) / (to - from) * 0.06 * rx; // the end lands a little off
        const double x = rx * wobble * std::cos(a) + drift, y = ry * wobble * std::sin(a);
        const int px = static_cast<int>(std::lround(cx + x * c - y * s)), py = static_cast<int>(std::lround(cy + x * s + y * c));
        // A round dot: rows of a circle.
        const int r = pen / 2;
        for (int dy = -r; dy <= r; ++dy) {
            const int half = static_cast<int>(std::sqrt(static_cast<double>(r * r - dy * dy)));
            out->fill({px - half, py + dy, 2 * half + 1, 1}, kPen);
        }
    }
}

// The empty box for the number, and the note stuck over it.
void drawBox(DisplayList *out, const Rect &box)
{
    const int line = std::max(2, box.width / 28);
    out->frame(box, kInk, line);
    const int side = box.width * 88 / 100;
    const Rect note{box.x + box.width * 9 / 100, box.y + box.height * 5 / 100, side, side};
    const int shadow = std::max(2, side / 30);
    out->fill({note.x + shadow, note.y + shadow, note.width, note.height}, kNoteShadow);
    out->fill(note, kNote);
    out->fill({note.x, note.y, note.width, note.height * 16 / 100}, kNoteGlue);
    writeZero(out, note);
}

// Print: each line twice, a pixel or two apart, so it reads as bold.
void print(DisplayList *out, int x, int y, int size, const FontMetrics &m)
{
    const int bold = std::max(1, size / 40);
    for (int i = 0; i < 2; ++i)
        for (int dx = 0; dx <= bold; ++dx)
            out->text(x + dx, y + i * m.lineHeight, kInk, kLines[i], size);
}
} // namespace

bool isIncidentsCommand(const std::vector<std::string> &command)
{
    return command.size() == 1 && command[0] == "wonderwall:incidents";
}

void renderIncidents(DisplayList *out, const Rect &area, FontMeasure measure)
{
    out->fill(area, colors::background);
    const int margin = std::max(4, std::min(area.width, area.height) * 6 / 100);
    const Rect sign{area.x + margin, area.y + margin, area.width - 2 * margin, area.height - 2 * margin};
    if (sign.width < 40 || sign.height < 30)
        return; // too small for a sign
    out->fill(sign, kSign);
    out->frame(sign, kInk, std::max(2, std::min(sign.width, sign.height) / 70));
    const int pad = std::max(6, std::min(sign.width, sign.height) * 9 / 100);
    const int innerW = sign.width - 2 * pad, innerH = sign.height - 2 * pad;
    if (innerW < 20 || innerH < 20)
        return;
    const bool wide = sign.width * 10 >= sign.height * 14;
    if (wide) { // the box on the left, the words beside it
        const int side = std::min(innerH, innerW * 38 / 100);
        const Rect box{sign.x + pad, sign.y + (sign.height - side) / 2, side, side};
        drawBox(out, box);
        const int textX = box.x + side + pad, textW = sign.x + sign.width - pad - textX;
        const int size = fontFor(measure, textW, side);
        if (size > 0) {
            const FontMetrics m = measure(size);
            print(out, textX, sign.y + (sign.height - 2 * m.lineHeight) / 2, size, m);
        }
    } else { // the box on top, the words under it
        int size = fontFor(measure, innerW, innerH * 35 / 100);
        const FontMetrics m = size > 0 ? measure(size) : FontMetrics{};
        const int textH = size > 0 ? 2 * m.lineHeight : 0;
        const int side = std::min(innerW * 80 / 100, innerH - textH - pad / 2);
        if (side < 16)
            return;
        const int top = sign.y + (sign.height - (side + pad / 2 + textH)) / 2;
        drawBox(out, {sign.x + (sign.width - side) / 2, top, side, side});
        if (size > 0) {
            const int textW = m.charWidth * kLongest;
            print(out, sign.x + (sign.width - textW) / 2, top + side + pad / 2, size, m);
        }
    }
}

} // namespace ww::ui
