#pragma once

// Images for WonderWall's own surfaces: the logo in empty cells and the
// STOY static. Standard library only, so Linux (libX11) and Windows (GDI)
// can show a PNG without an image library.

#include "core/ui/display_list.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ww::image {

// 8-bit RGBA, rows top to bottom, not premultiplied.
struct Rgba
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels; // width * height * 4
};

// Decodes a PNG: every colour type and bit depth of the standard, with
// transparency (tRNS). Interlaced PNGs are refused with a clear error.
// Hostile input is safe: sizes are bounded by `maxSide` and every read is
// checked.
bool decodePng(std::string_view data, Rgba *out, std::string *error = nullptr, int maxSide = 8192);

// Scaled to fit inside maxWidth x maxHeight, aspect kept (area average when
// shrinking, bilinear when growing). An empty image if it does not fit at all.
Rgba scaleToFit(const Rgba &image, int maxWidth, int maxHeight);

// Composited over a solid background, as 32-bit B,G,R,255 per pixel: the
// layout of a top-down Windows DIB and of a little-endian X11 TrueColor image.
std::vector<std::uint8_t> toBgra(const Rgba &image, ui::Color background);

// STOY: a square tile of television static (grey noise in blocks of `grain`
// pixels), as B,G,R,255. Different seeds give different frames; showing
// them in turn at random offsets makes the screen flicker like static.
std::vector<std::uint8_t> noiseTile(int size, std::uint32_t seed, int grain = 2);

// STOY looks: TV static (the default), or v1 .. v9: the operator's own
// pictures scramble-v1.png .. scramble-v9.png next to the profile.
enum class StoyStyle : int { Static = 0, V1 = 1, V2 = 2, V3 = 3 }; // v4..v9: StoyStyle(4..9)
inline constexpr int kMaxStoyLook = 9;
// "static", "v1" .. "v9"; false for anything else.
bool parseStoyStyle(const std::string &name, StoyStyle *out);
const char *stoyStyleName(StoyStyle style);
// The picture file of a look: "scramble-v1.png" ... (empty for static).
std::string stoyFileName(StoyStyle style);
// The whole screen (w x h, B,G,R,255) for look v1..v3 from the PNG file's
// bytes, scaled to cover the screen (cropped, never stretched). Without a
// usable file a built-in broken screen is shown instead (v2: cracked glass,
// v1 and v3: a dead LCD), so STOY never shows the apps.
std::vector<std::uint8_t> stoyPicture(StoyStyle style, int w, int h, std::uint32_t seed, std::string_view png);
// STOY with a look per cell: the whole screen in the global look, and every
// cell whose look differs drawn in its own (its picture fitted to the cell).
// `looks` are the cells' looks, already resolved (a cell on "default" has the
// global one), in the order of `rects`. `png` gives a look's file bytes.
// Static areas are left black: the platform animates static there.
std::vector<std::uint8_t> stoyScreen(int w, int h, StoyStyle global, const std::vector<Rect> &rects,
                                     const std::vector<StoyStyle> &looks, std::uint32_t seed,
                                     const std::function<std::string(StoyStyle)> &png);
// A cell's scramble setting ("" or "default", "static", "v1" ..) as a look.
StoyStyle cellStoyLook(const std::string &setting, StoyStyle global);
// A dead LCD panel: an ink blot bleeding in from one side with a rainbow edge,
// and coloured lines running across the whole screen.
std::vector<std::uint8_t> brokenLcd(int w, int h, std::uint32_t seed);
// Cracked glass: cracks spreading from a point of impact, rings between
// them, crushed glass and a small leak of colour where it was hit.
std::vector<std::uint8_t> crackedGlass(int w, int h, std::uint32_t seed);

} // namespace ww::image
