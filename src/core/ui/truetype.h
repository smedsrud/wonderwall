#pragma once

// A small TrueType reader and rasterizer: enough to draw WonderWall's own
// text (clock, news) smoothly from a font file that is already on the
// system, without a font library. Outlines (simple and composite glyphs),
// character map (formats 4 and 12) and advance widths; no hinting, no
// kerning, no shaping. Every read is bounds-checked: a broken file gives
// no glyphs, never a crash.

#include <cstdint>
#include <string>
#include <vector>

namespace ww::ui {

struct GlyphBitmap
{
    int width = 0, height = 0;
    int left = 0;   // from the pen position to the bitmap's left edge
    int top = 0;    // from the baseline up to the bitmap's top edge
    int advance = 0;
    std::vector<std::uint8_t> alpha; // width * height coverage, 0..255
};

class TrueTypeFont
{
public:
    // Takes the whole file. False if it is not a usable TrueType font.
    bool load(std::vector<std::uint8_t> bytes);
    bool loadFile(const std::string &path);
    bool valid() const noexcept { return unitsPerEm_ > 0; }

    // Glyph for a code point at a scale where the line (ascent + descent)
    // is lineHeight pixels. A missing character gives the font's empty box.
    GlyphBitmap render(char32_t codePoint, int lineHeight) const;
    int ascent(int lineHeight) const;  // pixels above the baseline
    int advance(char32_t codePoint, int lineHeight) const;

private:
    std::uint16_t u16(std::size_t at) const;
    std::uint32_t u32(std::size_t at) const;
    std::int16_t s16(std::size_t at) const { return static_cast<std::int16_t>(u16(at)); }
    std::size_t table(const char *tag, std::size_t *length = nullptr) const;
    std::uint32_t glyphIndex(char32_t codePoint) const;
    struct Point { float x, y; bool onCurve; };
    void outline(std::uint32_t glyph, const float m[6], int depth, std::vector<std::vector<Point>> *contours) const;
    float scaleFor(int lineHeight) const;

    std::vector<std::uint8_t> data_;
    int unitsPerEm_ = 0, ascender_ = 0, descender_ = 0, numHMetrics_ = 0, numGlyphs_ = 0;
    bool longLoca_ = false;
    std::size_t loca_ = 0, glyf_ = 0, glyfLength_ = 0, hmtx_ = 0, cmap_ = 0;
};

} // namespace ww::ui
