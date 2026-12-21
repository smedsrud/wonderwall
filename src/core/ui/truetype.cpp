#include "core/ui/truetype.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>

namespace ww::ui {

namespace {
std::size_t z(int v) { return static_cast<std::size_t>(v); }
} // namespace

std::uint16_t TrueTypeFont::u16(std::size_t at) const
{
    return at + 2 <= data_.size() ? static_cast<std::uint16_t>(data_[at] << 8 | data_[at + 1]) : 0;
}

std::uint32_t TrueTypeFont::u32(std::size_t at) const
{
    return static_cast<std::uint32_t>(u16(at)) << 16 | u16(at + 2);
}

std::size_t TrueTypeFont::table(const char *tag, std::size_t *length) const
{
    const int count = u16(4);
    for (int i = 0; i < count; ++i) {
        const std::size_t entry = 12 + static_cast<std::size_t>(i) * 16;
        if (entry + 16 > data_.size())
            break;
        if (std::memcmp(&data_[entry], tag, 4) == 0) {
            const std::size_t offset = u32(entry + 8), size = u32(entry + 12);
            if (offset >= data_.size() || size > data_.size() - offset)
                return 0;
            if (length)
                *length = size;
            return offset;
        }
    }
    return 0;
}

bool TrueTypeFont::load(std::vector<std::uint8_t> bytes)
{
    data_ = std::move(bytes);
    unitsPerEm_ = 0;
    const std::uint32_t version = u32(0);
    if (data_.size() < 12 || (version != 0x00010000 && version != 0x74727565)) // TrueType outlines only
        return false;
    const std::size_t head = table("head"), hhea = table("hhea"), maxp = table("maxp");
    loca_ = table("loca");
    glyf_ = table("glyf", &glyfLength_);
    hmtx_ = table("hmtx");
    cmap_ = table("cmap");
    if (!head || !hhea || !maxp || !loca_ || !glyf_ || !hmtx_ || !cmap_)
        return false;
    longLoca_ = u16(head + 50) != 0;
    ascender_ = s16(hhea + 4);
    descender_ = s16(hhea + 6);
    numHMetrics_ = u16(hhea + 34);
    numGlyphs_ = u16(maxp + 4);
    const int em = u16(head + 18);
    if (em < 16 || em > 16384 || ascender_ <= descender_ || numHMetrics_ == 0)
        return false;
    unitsPerEm_ = em;
    return true;
}

bool TrueTypeFont::loadFile(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.size() > (64u << 20))
        return false;
    return load(std::move(bytes));
}

std::uint32_t TrueTypeFont::glyphIndex(char32_t cp) const
{
    const int count = u16(cmap_ + 2);
    std::size_t best = 0;
    int bestFormat = 0;
    for (int i = 0; i < count; ++i) {
        const std::size_t rec = cmap_ + 4 + static_cast<std::size_t>(i) * 8;
        const int platform = u16(rec), encoding = u16(rec + 2);
        const std::size_t sub = cmap_ + u32(rec + 4);
        const int format = u16(sub);
        const bool unicode = platform == 0 || (platform == 3 && (encoding == 1 || encoding == 10));
        if (unicode && (format == 12 || (format == 4 && bestFormat != 12))) {
            best = sub;
            bestFormat = format;
        }
    }
    if (bestFormat == 12) {
        const std::uint32_t groups = u32(best + 12);
        for (std::uint32_t g = 0; g < groups && g < 100000; ++g) {
            const std::size_t at = best + 16 + static_cast<std::size_t>(g) * 12;
            const std::uint32_t start = u32(at), end = u32(at + 4);
            if (cp >= start && cp <= end)
                return u32(at + 8) + (cp - start);
        }
        return 0;
    }
    if (bestFormat == 4 && cp <= 0xFFFF) {
        const std::size_t segments = u16(best + 6) / 2u;
        const std::size_t ends = best + 14, starts = ends + segments * 2 + 2, deltas = starts + segments * 2,
                          ranges = deltas + segments * 2;
        for (std::size_t s = 0; s < segments; ++s) {
            if (cp > u16(ends + s * 2))
                continue;
            const std::uint16_t start = u16(starts + s * 2);
            if (cp < start)
                return 0;
            const std::uint16_t delta = u16(deltas + s * 2), range = u16(ranges + s * 2);
            if (range == 0)
                return static_cast<std::uint16_t>(cp + delta);
            const std::uint16_t g = u16(ranges + s * 2 + range + (cp - start) * 2);
            return g ? static_cast<std::uint16_t>(g + delta) : 0;
        }
    }
    return 0;
}

void TrueTypeFont::outline(std::uint32_t glyph, const float m[6], int depth,
                           std::vector<std::vector<Point>> *contours) const
{
    if (depth > 8 || glyph >= static_cast<std::uint32_t>(numGlyphs_))
        return;
    const std::size_t a = longLoca_ ? u32(loca_ + glyph * 4) : u16(loca_ + glyph * 2) * 2u;
    const std::size_t b = longLoca_ ? u32(loca_ + glyph * 4 + 4) : u16(loca_ + glyph * 2 + 2) * 2u;
    if (b <= a || b > glyfLength_)
        return; // empty glyph (a space) or broken
    const std::size_t g = glyf_ + a, gEnd = glyf_ + b;
    const int contourCount = s16(g);
    const auto apply = [&](float x, float y, bool on) {
        return Point{m[0] * x + m[2] * y + m[4], m[1] * x + m[3] * y + m[5], on};
    };
    if (contourCount >= 0) {
        std::vector<int> endPts(z(contourCount));
        for (std::size_t c = 0; c < endPts.size(); ++c)
            endPts[c] = u16(g + 10 + c * 2);
        const int pointCount = contourCount ? endPts.back() + 1 : 0;
        if (pointCount <= 0 || pointCount > 65535)
            return;
        std::size_t p = g + 10 + endPts.size() * 2;
        p += 2 + u16(p); // instructions
        std::vector<std::uint8_t> flags;
        flags.reserve(static_cast<std::size_t>(pointCount));
        while (static_cast<int>(flags.size()) < pointCount && p < gEnd) {
            const std::uint8_t f = data_[p++];
            flags.push_back(f);
            if ((f & 8) && p < gEnd)
                for (int r = data_[p++]; r > 0 && static_cast<int>(flags.size()) < pointCount; --r)
                    flags.push_back(f);
        }
        if (static_cast<int>(flags.size()) < pointCount)
            return;
        std::vector<int> xs(static_cast<std::size_t>(pointCount)), ys(static_cast<std::size_t>(pointCount));
        int v = 0;
        for (std::size_t i = 0; i < z(pointCount); ++i) {
            const std::uint8_t f = flags[i];
            if (f & 2) {
                const int d = p < gEnd ? data_[p++] : 0;
                v += (f & 16) ? d : -d;
            } else if (!(f & 16)) {
                v += s16(p);
                p += 2;
            }
            xs[i] = v;
        }
        v = 0;
        for (std::size_t i = 0; i < z(pointCount); ++i) {
            const std::uint8_t f = flags[i];
            if (f & 4) {
                const int d = p < gEnd ? data_[p++] : 0;
                v += (f & 32) ? d : -d;
            } else if (!(f & 32)) {
                v += s16(p);
                p += 2;
            }
            ys[i] = v;
        }
        int start = 0;
        for (std::size_t c = 0; c < endPts.size(); ++c) {
            const int end = std::min(endPts[c], pointCount - 1);
            std::vector<Point> contour;
            for (std::size_t i = z(start); end >= 0 && i <= z(end); ++i)
                contour.push_back(apply(static_cast<float>(xs[i]), static_cast<float>(ys[i]), flags[i] & 1));
            if (contour.size() >= 2)
                contours->push_back(std::move(contour));
            start = end + 1;
        }
        return;
    }
    // Composite: parts with their own offset and scale (accented letters).
    std::size_t p = g + 10;
    for (int part = 0; part < 64 && p + 4 <= gEnd; ++part) {
        const std::uint16_t f = u16(p), child = u16(p + 2);
        p += 4;
        float dx = 0, dy = 0;
        if (f & 1) {
            if (f & 2) {
                dx = s16(p);
                dy = s16(p + 2);
            }
            p += 4;
        } else {
            if (f & 2) {
                dx = static_cast<std::int8_t>(p < gEnd ? data_[p] : 0);
                dy = static_cast<std::int8_t>(p + 1 < gEnd ? data_[p + 1] : 0);
            }
            p += 2;
        }
        float c[4] = {1, 0, 0, 1};
        const auto f2 = [&](std::size_t at) { return s16(at) / 16384.0f; };
        if (f & 8) {
            c[0] = c[3] = f2(p);
            p += 2;
        } else if (f & 0x40) {
            c[0] = f2(p);
            c[3] = f2(p + 2);
            p += 4;
        } else if (f & 0x80) {
            c[0] = f2(p);
            c[1] = f2(p + 2);
            c[2] = f2(p + 4);
            c[3] = f2(p + 6);
            p += 8;
        }
        const float child_m[6] = {m[0] * c[0] + m[2] * c[1], m[1] * c[0] + m[3] * c[1],
                                  m[0] * c[2] + m[2] * c[3], m[1] * c[2] + m[3] * c[3],
                                  m[0] * dx + m[2] * dy + m[4], m[1] * dx + m[3] * dy + m[5]};
        outline(child, child_m, depth + 1, contours);
        if (!(f & 0x20))
            break;
    }
}

float TrueTypeFont::scaleFor(int lineHeight) const
{
    return valid() ? static_cast<float>(lineHeight) / static_cast<float>(ascender_ - descender_) : 0.0f;
}

int TrueTypeFont::ascent(int lineHeight) const
{
    return static_cast<int>(std::lround(static_cast<float>(ascender_) * scaleFor(lineHeight)));
}

int TrueTypeFont::advance(char32_t cp, int lineHeight) const
{
    if (!valid())
        return 0;
    std::uint32_t g = glyphIndex(cp);
    if (g >= static_cast<std::uint32_t>(numHMetrics_))
        g = static_cast<std::uint32_t>(numHMetrics_ - 1);
    return static_cast<int>(std::lround(u16(hmtx_ + g * 4) * scaleFor(lineHeight)));
}

namespace {

// Coverage by signed area, accumulated per pixel and summed along each row
// (the approach of font-rs): exact anti-aliasing for straight segments.
struct Accumulator
{
    int w, h, stride;
    std::vector<float> acc;
    Accumulator(int width, int height) : w(width), h(height), stride(width + 2), acc(z(width + 2) * z(height) + 2, 0.0f) {}

    void line(float x0, float y0, float x1, float y1)
    {
        if (y0 == y1)
            return;
        float dir = 1;
        if (y0 > y1) {
            std::swap(x0, x1);
            std::swap(y0, y1);
            dir = -1;
        }
        const float dxdy = (x1 - x0) / (y1 - y0);
        float x = x0;
        if (y0 < 0) {
            x -= y0 * dxdy;
            y0 = 0;
        }
        y1 = std::min(y1, static_cast<float>(h));
        for (int y = static_cast<int>(y0); y < h && static_cast<float>(y) < y1; ++y) {
            const std::size_t row = z(y) * z(stride);
            const float dy = std::min(static_cast<float>(y + 1), y1) - std::max(static_cast<float>(y), y0);
            const float xnext = x + dxdy * dy;
            const float d = dy * dir;
            const float xa = std::clamp(std::min(x, xnext), 0.0f, static_cast<float>(w));
            const float xb = std::clamp(std::max(x, xnext), 0.0f, static_cast<float>(w));
            const float xaFloor = std::floor(xa);
            const int xai = static_cast<int>(xaFloor);
            const float xbCeil = std::ceil(xb);
            const int xbi = static_cast<int>(xbCeil);
            if (xbi <= xai + 1) {
                const float xmf = 0.5f * (xa + xb) - xaFloor;
                acc[row + z(xai)] += d - d * xmf;
                acc[row + z(xai) + 1] += d * xmf;
            } else {
                const float s = 1.0f / (xb - xa);
                const float xaf = xa - xaFloor;
                const float a0 = 0.5f * s * (1 - xaf) * (1 - xaf);
                const float xbf = xb - xbCeil + 1;
                const float am = 0.5f * s * xbf * xbf;
                acc[row + z(xai)] += d * a0;
                if (xbi == xai + 2) {
                    acc[row + z(xai) + 1] += d * (1 - a0 - am);
                } else {
                    const float a1 = s * (1.5f - xaf);
                    acc[row + z(xai) + 1] += d * (a1 - a0);
                    for (int xi = xai + 2; xi < xbi - 1; ++xi)
                        acc[row + z(xi)] += d * s;
                    const float a2 = a1 + static_cast<float>(xbi - xai - 3) * s;
                    acc[row + z(xbi - 1)] += d * (1 - a2 - am);
                }
                acc[row + z(xbi)] += d * am;
            }
            x = xnext;
        }
    }

    std::vector<std::uint8_t> finish() const
    {
        std::vector<std::uint8_t> out(z(w) * z(h));
        for (int y = 0; y < h; ++y) {
            float sum = 0;
            for (int x = 0; x < w; ++x) {
                sum += acc[z(y) * z(stride) + z(x)];
                out[z(y) * z(w) + z(x)] =
                    static_cast<std::uint8_t>(std::lround(std::min(1.0f, std::fabs(sum)) * 255.0f));
            }
        }
        return out;
    }
};

} // namespace

GlyphBitmap TrueTypeFont::render(char32_t cp, int lineHeight) const
{
    GlyphBitmap out;
    if (!valid() || lineHeight <= 0 || lineHeight > 2000)
        return out;
    out.advance = advance(cp, lineHeight);
    const float s = scaleFor(lineHeight);
    const float m[6] = {s, 0, 0, -s, 0, 0}; // font units (y up) to pixels (y down), origin at the pen
    std::vector<std::vector<Point>> contours;
    outline(glyphIndex(cp), m, 0, &contours);
    if (contours.empty())
        return out;
    float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
    for (const auto &c : contours)
        for (const auto &pt : c) {
            minX = std::min(minX, pt.x);
            maxX = std::max(maxX, pt.x);
            minY = std::min(minY, pt.y);
            maxY = std::max(maxY, pt.y);
        }
    out.left = static_cast<int>(std::floor(minX));
    const int topPx = static_cast<int>(std::floor(minY));
    out.top = -topPx;
    out.width = static_cast<int>(std::ceil(maxX)) - out.left + 1;
    out.height = static_cast<int>(std::ceil(maxY)) - topPx + 1;
    if (out.width <= 0 || out.height <= 0 || out.width > 4000 || out.height > 4000) {
        out.width = out.height = 0;
        return out;
    }
    Accumulator a(out.width, out.height);
    const float ox = static_cast<float>(-out.left), oy = static_cast<float>(-topPx);
    for (const auto &c : contours) {
        // Walk the contour: off-curve points are quadratic controls; two in a
        // row have an implied on-curve point between them.
        const std::size_t n = c.size();
        std::size_t first = 0;
        while (first < n && !c[first].onCurve)
            ++first;
        Point start = first < n ? c[first]
                                : Point{(c[0].x + c[1].x) / 2, (c[0].y + c[1].y) / 2, true};
        Point pen = start;
        bool haveControl = false;
        Point control{};
        const auto curve = [&](const Point &p0, const Point &ctl, const Point &p1) {
            const float ddx = p0.x - 2 * ctl.x + p1.x, ddy = p0.y - 2 * ctl.y + p1.y;
            const int steps = std::clamp(1 + static_cast<int>(std::sqrt(std::sqrt(ddx * ddx + ddy * ddy) * 4)), 1, 32);
            float px = p0.x, py = p0.y;
            for (int i = 1; i <= steps; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(steps), u = 1 - t;
                const float qx = u * u * p0.x + 2 * u * t * ctl.x + t * t * p1.x;
                const float qy = u * u * p0.y + 2 * u * t * ctl.y + t * t * p1.y;
                a.line(px + ox, py + oy, qx + ox, qy + oy);
                px = qx;
                py = qy;
            }
        };
        const std::size_t begin = first < n ? first + 1 : 0;
        for (std::size_t k = 0; k < n; ++k) {
            const Point &pt = c[(begin + k) % n];
            if (pt.onCurve) {
                if (haveControl)
                    curve(pen, control, pt);
                else
                    a.line(pen.x + ox, pen.y + oy, pt.x + ox, pt.y + oy);
                pen = pt;
                haveControl = false;
            } else if (haveControl) {
                const Point mid{(control.x + pt.x) / 2, (control.y + pt.y) / 2, true};
                curve(pen, control, mid);
                pen = mid;
                control = pt;
            } else {
                control = pt;
                haveControl = true;
            }
        }
        if (haveControl)
            curve(pen, control, start);
        else if (pen.x != start.x || pen.y != start.y)
            a.line(pen.x + ox, pen.y + oy, start.x + ox, start.y + oy);
    }
    out.alpha = a.finish();
    return out;
}

} // namespace ww::ui
