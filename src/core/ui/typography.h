#pragma once

// The wall's typography: three text sizes, made from one, so every cell
// (built-in tools and applets) uses the same few sizes and colors. How big
// text must be to be read depends on the screen and the room, not on the
// cell, so the one size is the profile's "textSize" (or, without it, one
// made from the screen's height).
//
//   display  headings, key figures   2 x the text size
//   body     ordinary text           the text size
//   small    status, labels, sources 0.7 x the text size
//
// No more than three sizes, one family for text and one fixed-width family
// for figures, two weights, and colors with a fixed meaning (ok, warn, fail):
// the rules of a page that is easy on the eye. The clock's digits are
// graphics, not text, and keep their own shape.

#include "core/ui/display_list.h"

#include <string>

namespace ww::ui {

enum class TextLevel { Display, Body, Small };

const char *textLevelName(TextLevel level) noexcept; // "display", "body", "small"
bool parseTextLevel(const std::string &name, TextLevel *out);

inline constexpr double kDisplayRatio = 2.0;
inline constexpr double kSmallRatio = 0.7;
inline constexpr int kMinTextSize = 8;
inline constexpr int kMaxTextSize = 400;

// The text size for a screen this high when the profile sets none: about
// 40 lines of body text from top to bottom (27 px on a 1080 px screen).
int autoTextSize(int screenHeight);

struct Typography
{
    int display = 0, body = 0, small = 0; // pixels: the font size (CSS font-size, DrawCommand::size)

    int size(TextLevel level) const noexcept
    {
        return level == TextLevel::Display ? display : level == TextLevel::Small ? small : body;
    }
};

// The three sizes from the profile's text size (0: autoTextSize).
Typography typographyFor(int textSize, int screenHeight);

// The wall's typography for the built-in tools (clock, countdown, news): the
// platform sets it when it knows the screen and the profile, with how it
// measures its fonts. Until then (and in tests that do not set it) the tools
// size their text from their cell, as before.
void setWallTypography(const Typography &typography, FontMeasure measure);
void clearWallTypography();
const Typography *wallTypography() noexcept; // nullptr: not set
FontMeasure wallMeasure() noexcept;

// wall.css: what WonderWall gives an applet's page (see docs/applets.md):
// CSS variables (--ww-display, --ww-body, --ww-small, the fonts, the colors)
// and classes that use them (.ww-wall, .ww-display, .ww-body, .ww-small,
// .ww-strong, .ww-figure, .ww-dim, .ww-accent, .ww-ok, .ww-warn, .ww-fail).
// It styles nothing a page has not asked for with a class.
std::string wallCss(const Typography &typography);

} // namespace ww::ui
