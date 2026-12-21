#pragma once

// Platform-neutral drawing and input for WonderWall's own UI (Admin View).
// The core produces a DisplayList; each platform paints it (GDI, Xlib,
// Cocoa) with a fixed-width font and feeds InputEvents back. Nothing here
// depends on a toolkit.

#include "core/layout/layout_model.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ww::ui {

struct Color
{
    std::uint8_t r = 0, g = 0, b = 0;
    bool operator==(const Color &) const = default;
};

namespace colors {
inline constexpr Color background{24, 26, 30};
inline constexpr Color panel{36, 39, 45};
inline constexpr Color cell{48, 52, 60};
inline constexpr Color cellEmpty{40, 43, 50};
inline constexpr Color text{230, 232, 236};
inline constexpr Color textDim{150, 156, 166};
inline constexpr Color selection{250, 204, 21};
inline constexpr Color running{74, 222, 128};
inline constexpr Color problem{248, 113, 113};
inline constexpr Color button{64, 70, 82};
inline constexpr Color buttonActive{37, 99, 235};
inline constexpr Color buttonDisabled{44, 47, 54};
inline constexpr Color divider{120, 128, 140};
inline constexpr Color guide{56, 189, 248}; // where a dragged grid line snapped
inline constexpr Color fitted{96, 165, 250}; // Admin View: a cell sized by the wall to its wish
inline constexpr Color fittedIdle{191, 219, 254}; // Admin View: a wish a Brick Wall leaves alone
inline constexpr Color edit{234, 88, 12}; // Admin View: Edit sources (the editor, its sources, + New source)
} // namespace colors

struct Point
{
    int x = 0;
    int y = 0;
    bool operator==(const Point &) const = default;
};

struct DrawCommand
{
    // Clip: later commands draw only inside rect, until a Clip with an empty
    // rect (width or height 0) ends it. Clips do not nest.
    // Lines: a line through `points`, `thickness` wide. Shape: `points` as a
    // filled polygon. For both, rect is the box around the points.
    // Picture: `picture` (B,G,R,255 per pixel, rows top to bottom, exactly
    // rect.width x rect.height) drawn at rect.
    enum class Kind { Fill, Frame, Text, Clip, Lines, Shape, Picture };
    Kind kind = Kind::Fill;
    Rect rect;          // Fill/Frame/Clip: the rectangle. Text: top-left at rect.x/rect.y
    Color color;
    int thickness = 1;  // Frame, Lines
    std::string text;   // UTF-8; platforms draw it with a fixed-width font
    int size = 0;       // Text: 0 = the UI font; else a bigger font about this many pixels high
    std::vector<Point> points; // Lines, Shape
    std::shared_ptr<const std::vector<std::uint8_t>> picture; // Picture

    // Pictures are the same when they are the same object.
    bool operator==(const DrawCommand &) const = default;
};

struct FontMetrics
{
    int charWidth = 8;
    int lineHeight = 16;
};

// The platform's answer to "how big is the font you draw for size N?" (see
// DrawCommand::size). Lets the core lay out big text the platform can draw.
using FontMeasure = FontMetrics (*)(int size);

class DisplayList
{
public:
    void fill(const Rect &r, Color c) { commands_.push_back({DrawCommand::Kind::Fill, r, c, 1, {}, 0, {}, {}}); }
    void frame(const Rect &r, Color c, int thickness = 1)
    {
        commands_.push_back({DrawCommand::Kind::Frame, r, c, thickness, {}, 0, {}, {}});
    }
    void text(int x, int y, Color c, std::string s, int size = 0)
    {
        commands_.push_back({DrawCommand::Kind::Text, {x, y, 0, 0}, c, 1, std::move(s), size, {}, {}});
    }
    void clip(const Rect &r) { commands_.push_back({DrawCommand::Kind::Clip, r, {}, 1, {}, 0, {}, {}}); }
    // A line through two or more points; fewer draw nothing.
    void lines(std::vector<Point> points, Color c, int thickness = 1)
    {
        if (points.size() >= 2)
            commands_.push_back({DrawCommand::Kind::Lines, bounds(points), c, thickness, {}, 0, std::move(points), {}});
    }
    // A filled polygon of three or more points; fewer draw nothing.
    void shape(std::vector<Point> points, Color c)
    {
        if (points.size() >= 3)
            commands_.push_back({DrawCommand::Kind::Shape, bounds(points), c, 1, {}, 0, std::move(points), {}});
    }
    // A picture, already the size of `r` (see DrawCommand::Picture).
    void picture(const Rect &r, std::shared_ptr<const std::vector<std::uint8_t>> bgra)
    {
        if (bgra && r.width > 0 && r.height > 0 &&
            bgra->size() == static_cast<std::size_t>(r.width) * static_cast<std::size_t>(r.height) * 4)
            commands_.push_back({DrawCommand::Kind::Picture, r, {}, 1, {}, 0, {}, std::move(bgra)});
    }
    void endClip() { clip({0, 0, 0, 0}); }
    const std::vector<DrawCommand> &commands() const noexcept { return commands_; }
    void clear() { commands_.clear(); }
    // Nothing to draw again when the list is the same as last time.
    bool operator==(const DisplayList &) const = default;

private:
    static Rect bounds(const std::vector<Point> &points)
    {
        int x0 = points[0].x, y0 = points[0].y, x1 = x0, y1 = y0;
        for (const Point &p : points) {
            x0 = p.x < x0 ? p.x : x0;
            y0 = p.y < y0 ? p.y : y0;
            x1 = p.x > x1 ? p.x : x1;
            y1 = p.y > y1 ? p.y : y1;
        }
        return {x0, y0, x1 - x0 + 1, y1 - y0 + 1};
    }

    std::vector<DrawCommand> commands_;
};

enum class Key { Unknown, Left, Right, Up, Down, Enter, Escape, F10, Tab, Backspace, Delete, Home, End };

struct InputEvent
{
    // Text: typed characters (UTF-8 in `text`, never control characters),
    // after the platform has applied Shift, AltGr and the keyboard layout.
    enum class Kind { MouseDown, MouseMove, MouseUp, KeyDown, Scroll, Text };
    Kind kind = Kind::MouseMove;
    int x = 0;
    int y = 0;
    Key key = Key::Unknown;
    int rows = 0; // Scroll: rows to move at x,y; positive shows what is further down
    bool shift = false; // mouse events: Shift is held (a dragged grid line does not snap)
    std::string text; // Text
};

// One Unicode code point as UTF-8; empty for control characters, surrogates
// and anything outside Unicode, so platforms can pass what a key produced.
inline std::string utf8(std::uint32_t cp)
{
    std::string s;
    if (cp < 0x20 || cp == 0x7f || (cp >= 0x80 && cp < 0xa0) || (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
        return s;
    if (cp < 0x80) {
        s.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        s.push_back(static_cast<char>(0xc0 | (cp >> 6)));
        s.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if (cp < 0x10000) {
        s.push_back(static_cast<char>(0xe0 | (cp >> 12)));
        s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        s.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else {
        s.push_back(static_cast<char>(0xf0 | (cp >> 18)));
        s.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
        s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        s.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    }
    return s;
}

// Number of UTF-8 code points, so fixed-width text measures correctly.
inline int textLength(const std::string &s)
{
    int n = 0;
    for (const char ch : s)
        n += (static_cast<unsigned char>(ch) & 0xC0) != 0x80;
    return n;
}

// Pasted text (the clipboard, UTF-8) as one line for a text field: each run of
// tabs, line breaks and spaces becomes one space, other control characters
// go, and the ends are trimmed, so a copied URL with a line break after it
// (or a list of feed URLs, one per line) fits the field.
inline std::string pastedText(const std::string &clip)
{
    std::string out;
    bool space = false;
    for (const char ch : clip) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            space = true;
            continue;
        }
        if (c < 0x20 || c == 0x7f)
            continue;
        if (space && !out.empty())
            out.push_back(' ');
        space = false;
        out.push_back(ch);
    }
    return out;
}

} // namespace ww::ui
