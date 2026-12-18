#pragma once

// Images for WonderWall's own surfaces: the logo in empty cells and the
// STOY static. Standard library only, so Linux (libX11) and Windows (GDI)
// can show a PNG without an image library.

#include "core/ui/display_list.h"

#include <cstdint>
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

// Scramble looks: TV static (the default); v1 .. v3: the operator's own
// pictures scramble-v1.png .. scramble-v3.png next to the profile; v4: a text
// crawl (scramble-v4.txt).
// The lite build (WONDERWALL_LITE) has only TV static: no pictures, no crawl.
enum class StoyStyle : int { Static = 0, V1 = 1, V2 = 2, V3 = 3, Crawl = 4 };
#ifdef WONDERWALL_LITE
inline constexpr int kMaxStoyLook = 0;
#else
inline constexpr int kMaxStoyLook = 4;
#endif
// "static", "v1" .. "v4" (up to kMaxStoyLook); false for anything else.
bool parseStoyStyle(const std::string &name, StoyStyle *out);
// The looks this build has, for messages and help: "static, v1, v2, v3 or v4"
// ("static" in the lite build).
std::string stoyLookList();
const char *stoyStyleName(StoyStyle style);
// The file of a look: "scramble-v1.png" ..., "scramble-v4.txt" for the crawl
// (v4), empty for static.
std::string stoyFileName(StoyStyle style);
// The whole screen (w x h, B,G,R,255) for look v1..v3 from the PNG file's
// bytes, scaled to cover the screen (cropped, never stretched). Without a
// usable file a built-in broken screen is shown instead (v2: cracked glass,
// v1 and v3: a dead LCD), so STOY never shows the apps.
std::vector<std::uint8_t> stoyPicture(StoyStyle style, int w, int h, std::uint32_t seed, std::string_view png);
// A dead LCD panel: an ink blot bleeding in from one side with a rainbow edge,
// and coloured lines running across the whole screen.
std::vector<std::uint8_t> brokenLcd(int w, int h, std::uint32_t seed);
// Cracked glass: cracks spreading from a point of impact, rings between
// them, crushed glass and a small leak of colour where it was hit.
std::vector<std::uint8_t> crackedGlass(int w, int h, std::uint32_t seed);

// v4: a text crawl. The text (scramble-v4.txt, or a built-in text when that is
// empty) runs up the screen and away into the distance, over a field of stars.
// Paragraphs (separated by blank lines) are wrapped to kCrawlChars characters;
// "" marks the gap between two paragraphs.
inline constexpr int kCrawlChars = 30;
std::vector<std::string> crawlLines(std::string_view text);
// The lines, white on black and centred, as a column of text for the platform
// to paint into a *width x *height bitmap with its own (monospaced) font.
ui::DisplayList crawlColumn(const std::vector<std::string> &lines, int size, ui::FontMeasure measure, int *width,
                            int *height);
// One channel of a painted bitmap: the column as the crawl reads it.
struct Gray {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels; // width * height
};
// From a painted B,G,R,x bitmap (its green channel).
Gray grayFromBgra(const std::uint8_t *bgra, int width, int height, int stride);
// The screen (w x h, B,G,R,255) `seconds` after the crawl started. It starts
// again from the first line once the last one has gone.
void crawlFrame(const Gray &column, int w, int h, double seconds, std::vector<std::uint8_t> *out);

} // namespace ww::image
