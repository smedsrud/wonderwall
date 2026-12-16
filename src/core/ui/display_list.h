#pragma once

// Platform-neutral drawing and input for WonderWall's own UI (Admin View).
// The core produces a DisplayList; each platform paints it (GDI, Xlib,
// Cocoa) with a fixed-width font and feeds InputEvents back. Nothing here
// depends on a toolkit.

#include "core/layout/layout_model.h"

#include <cstdint>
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
} // namespace colors

struct DrawCommand
{
    enum class Kind { Fill, Frame, Text };
    Kind kind = Kind::Fill;
    Rect rect;          // Fill/Frame: the rectangle. Text: top-left at rect.x/rect.y
    Color color;
    int thickness = 1;  // Frame
    std::string text;   // UTF-8; platforms draw it with a fixed-width font
};

struct FontMetrics
{
    int charWidth = 8;
    int lineHeight = 16;
};

class DisplayList
{
public:
    void fill(const Rect &r, Color c) { commands_.push_back({DrawCommand::Kind::Fill, r, c, 1, {}}); }
    void frame(const Rect &r, Color c, int thickness = 1)
    {
        commands_.push_back({DrawCommand::Kind::Frame, r, c, thickness, {}});
    }
    void text(int x, int y, Color c, std::string s)
    {
        commands_.push_back({DrawCommand::Kind::Text, {x, y, 0, 0}, c, 1, std::move(s)});
    }
    const std::vector<DrawCommand> &commands() const noexcept { return commands_; }
    void clear() { commands_.clear(); }

private:
    std::vector<DrawCommand> commands_;
};

enum class Key { Unknown, Left, Right, Up, Down, Enter, Escape, F10, Tab };

struct InputEvent
{
    enum class Kind { MouseDown, MouseMove, MouseUp, KeyDown };
    Kind kind = Kind::MouseMove;
    int x = 0;
    int y = 0;
    Key key = Key::Unknown;
};

// Number of UTF-8 code points, so fixed-width text measures correctly.
inline int textLength(const std::string &s)
{
    int n = 0;
    for (const char ch : s)
        n += (static_cast<unsigned char>(ch) & 0xC0) != 0x80;
    return n;
}

} // namespace ww::ui
