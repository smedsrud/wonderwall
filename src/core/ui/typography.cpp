#include "core/ui/typography.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ww::ui {

namespace {
std::string hex(Color c)
{
    char out[8];
    (void)std::snprintf(out, sizeof out, "#%02x%02x%02x", c.r, c.g, c.b);
    return out;
}

std::string px(int value) { return std::to_string(value) + "px"; }
}

const char *textLevelName(TextLevel level) noexcept
{
    switch (level) {
    case TextLevel::Display: return "display";
    case TextLevel::Small: return "small";
    case TextLevel::Body: break;
    }
    return "body";
}

bool parseTextLevel(const std::string &name, TextLevel *out)
{
    for (const TextLevel level : {TextLevel::Display, TextLevel::Body, TextLevel::Small})
        if (name == textLevelName(level)) {
            *out = level;
            return true;
        }
    return false;
}

namespace {
Typography wallType;
FontMeasure wallFonts = nullptr;
}

void setWallTypography(const Typography &typography, FontMeasure measure)
{
    wallType = typography;
    wallFonts = measure;
}

void clearWallTypography()
{
    wallType = {};
    wallFonts = nullptr;
}

const Typography *wallTypography() noexcept
{
    return wallType.body > 0 && wallFonts ? &wallType : nullptr;
}

FontMeasure wallMeasure() noexcept { return wallFonts; }

int autoTextSize(int screenHeight)
{
    return std::clamp(static_cast<int>(std::lround(screenHeight / 40.0)), 12, kMaxTextSize);
}

Typography typographyFor(int textSize, int screenHeight)
{
    const int body = std::clamp(textSize > 0 ? textSize : autoTextSize(screenHeight), kMinTextSize, kMaxTextSize);
    Typography t;
    t.body = body;
    t.display = static_cast<int>(std::lround(body * kDisplayRatio));
    t.small = std::max(kMinTextSize, static_cast<int>(std::lround(body * kSmallRatio)));
    return t;
}

std::string wallCss(const Typography &t)
{
    // The status colors are the wall's own (Admin View's running / problem);
    // warn is the selection yellow.
    std::string css;
    css += "/* WonderWall wall.css: the wall's text sizes, fonts and colors.\n"
           "   Given to every applet; it styles only what has these classes.\n"
           "   See docs/applets.md. */\n";
    css += ":root {\n";
    css += "  --ww-display: " + px(t.display) + ";\n";
    css += "  --ww-body: " + px(t.body) + ";\n";
    css += "  --ww-small: " + px(t.small) + ";\n";
    css += "  --ww-font: system-ui, -apple-system, \"Segoe UI\", Ubuntu, \"DejaVu Sans\", sans-serif;\n";
    css += "  --ww-font-figures: \"DejaVu Sans Mono\", Consolas, Menlo, \"Ubuntu Mono\", monospace;\n";
    css += "  --ww-background: " + hex(colors::background) + ";\n";
    css += "  --ww-panel: " + hex(colors::panel) + ";\n";
    css += "  --ww-text: " + hex(colors::text) + ";\n";
    css += "  --ww-dim: " + hex(colors::textDim) + ";\n";
    css += "  --ww-accent: " + hex(colors::guide) + ";\n";
    css += "  --ww-ok: " + hex(colors::running) + ";\n";
    css += "  --ww-warn: " + hex(colors::selection) + ";\n";
    css += "  --ww-fail: " + hex(colors::problem) + ";\n";
    css += "}\n";
    css += ".ww-wall { margin: 0; background: var(--ww-background); color: var(--ww-text);\n"
           "  font: 400 var(--ww-body)/1.25 var(--ww-font); }\n";
    css += ".ww-display { font-size: var(--ww-display); line-height: 1.1; font-weight: 600; }\n";
    css += ".ww-body { font-size: var(--ww-body); line-height: 1.25; }\n";
    css += ".ww-small { font-size: var(--ww-small); line-height: 1.3; }\n";
    css += ".ww-strong { font-weight: 600; }\n";
    css += ".ww-figure { font-family: var(--ww-font-figures); font-variant-numeric: tabular-nums; }\n";
    css += ".ww-dim { color: var(--ww-dim); }\n";
    css += ".ww-accent { color: var(--ww-accent); }\n";
    css += ".ww-ok { color: var(--ww-ok); }\n";
    css += ".ww-warn { color: var(--ww-warn); }\n";
    css += ".ww-fail { color: var(--ww-fail); }\n";
    return css;
}

} // namespace ww::ui
