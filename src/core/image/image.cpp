#include "core/image/image.h"

#include "core/ui/ticker.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace ww::image {

namespace {
std::size_t sz(int v) { return static_cast<std::size_t>(v); }


bool fail(std::string *error, const char *message)
{
    if (error)
        *error = message;
    return false;
}

// ---- inflate (RFC 1950/1951), after Mark Adler's puff -----------------------

struct Bits
{
    const std::uint8_t *data = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;
    std::uint32_t buffer = 0;
    int count = 0;
    bool overrun = false;

    int bit(int need)
    {
        std::uint32_t value = buffer;
        while (count < need) {
            if (pos >= size) {
                overrun = true;
                return 0;
            }
            value |= static_cast<std::uint32_t>(data[pos++]) << count;
            count += 8;
        }
        buffer = value >> need;
        count -= need;
        return static_cast<int>(value & ((1u << need) - 1));
    }
};

constexpr int kMaxBits = 15;

struct Huffman
{
    std::array<short, kMaxBits + 1> count{};
    std::vector<short> symbol;
};

// Canonical Huffman code from code lengths. Returns <0 if over-subscribed.
int construct(Huffman *h, const short *length, int n)
{
    h->count.fill(0);
    h->symbol.assign(static_cast<std::size_t>(n), 0);
    for (int s = 0; s < n; ++s)
        h->count[static_cast<std::size_t>(length[s])]++;
    if (h->count[0] == n)
        return 0; // no codes: complete, but decoding will fail
    int left = 1;
    for (int len = 1; len <= kMaxBits; ++len) {
        left <<= 1;
        left -= h->count[static_cast<std::size_t>(len)];
        if (left < 0)
            return left;
    }
    std::array<short, kMaxBits + 1> offs{};
    for (int len = 1; len < kMaxBits; ++len)
        offs[static_cast<std::size_t>(len) + 1] =
            static_cast<short>(offs[static_cast<std::size_t>(len)] + h->count[static_cast<std::size_t>(len)]);
    for (int s = 0; s < n; ++s) {
        if (length[s] != 0)
            h->symbol[static_cast<std::size_t>(offs[static_cast<std::size_t>(length[s])]++)] = static_cast<short>(s);
    }
    return left;
}

int decode(Bits *s, const Huffman &h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= kMaxBits; ++len) {
        code |= s->bit(1);
        if (s->overrun)
            return -1;
        const int count = h.count[static_cast<std::size_t>(len)];
        if (code - count < first)
            return h.symbol[static_cast<std::size_t>(index) + static_cast<std::size_t>(code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1; // ran out of codes
}

constexpr short kLengthBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                   31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr short kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr short kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr short kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

bool codes(Bits *s, std::vector<std::uint8_t> *out, std::size_t limit, const Huffman &lencode, const Huffman &distcode)
{
    for (;;) {
        int symbol = decode(s, lencode);
        if (symbol < 0)
            return false;
        if (symbol < 256) {
            if (out->size() >= limit)
                return false;
            out->push_back(static_cast<std::uint8_t>(symbol));
        } else if (symbol == 256) {
            return true;
        } else {
            symbol -= 257;
            if (symbol >= 29)
                return false;
            const int len = kLengthBase[symbol] + s->bit(kLengthExtra[symbol]);
            symbol = decode(s, distcode);
            if (symbol < 0 || symbol >= 30)
                return false;
            const std::size_t dist = static_cast<std::size_t>(kDistBase[symbol]) + static_cast<std::size_t>(s->bit(kDistExtra[symbol]));
            if (s->overrun || dist > out->size() || out->size() + static_cast<std::size_t>(len) > limit)
                return false;
            const std::size_t from = out->size() - dist;
            for (int i = 0; i < len; ++i)
                out->push_back((*out)[from + static_cast<std::size_t>(i)]); // may overlap: byte by byte
        }
    }
}

bool stored(Bits *s, std::vector<std::uint8_t> *out, std::size_t limit)
{
    s->buffer = 0; // discard the rest of the current byte
    s->count = 0;
    if (s->pos + 4 > s->size)
        return false;
    const unsigned len = static_cast<unsigned>(s->data[s->pos] | (s->data[s->pos + 1] << 8));
    const unsigned nlen = static_cast<unsigned>(s->data[s->pos + 2] | (s->data[s->pos + 3] << 8));
    s->pos += 4;
    if (len != (~nlen & 0xffffu) || s->pos + len > s->size || out->size() + len > limit)
        return false;
    out->insert(out->end(), s->data + s->pos, s->data + s->pos + len);
    s->pos += len;
    return true;
}

bool fixedBlock(Bits *s, std::vector<std::uint8_t> *out, std::size_t limit)
{
    static Huffman lencode, distcode;
    static bool built = false;
    if (!built) {
        short lengths[288];
        int i = 0;
        for (; i < 144; ++i) lengths[i] = 8;
        for (; i < 256; ++i) lengths[i] = 9;
        for (; i < 280; ++i) lengths[i] = 7;
        for (; i < 288; ++i) lengths[i] = 8;
        construct(&lencode, lengths, 288);
        for (i = 0; i < 30; ++i) lengths[i] = 5;
        construct(&distcode, lengths, 30);
        built = true;
    }
    return codes(s, out, limit, lencode, distcode);
}

bool dynamicBlock(Bits *s, std::vector<std::uint8_t> *out, std::size_t limit)
{
    static constexpr short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    const int nlen = s->bit(5) + 257;
    const int ndist = s->bit(5) + 1;
    const int ncode = s->bit(4) + 4;
    if (s->overrun || nlen > 286 || ndist > 30)
        return false;
    short lengths[320] = {};
    for (int i = 0; i < ncode; ++i)
        lengths[order[i]] = static_cast<short>(s->bit(3));
    Huffman lencode, distcode;
    if (s->overrun || construct(&lencode, lengths, 19) != 0)
        return false; // the code-length code must be complete
    int index = 0;
    while (index < nlen + ndist) {
        int symbol = decode(s, lencode);
        if (symbol < 0)
            return false;
        if (symbol < 16) {
            lengths[index++] = static_cast<short>(symbol);
            continue;
        }
        short len = 0;
        int repeat;
        if (symbol == 16) {
            if (index == 0)
                return false;
            len = lengths[index - 1];
            repeat = 3 + s->bit(2);
        } else if (symbol == 17) {
            repeat = 3 + s->bit(3);
        } else {
            repeat = 11 + s->bit(7);
        }
        if (s->overrun || index + repeat > nlen + ndist)
            return false;
        while (repeat--)
            lengths[index++] = len;
    }
    if (lengths[256] == 0)
        return false; // no end-of-block code
    const int litLeft = construct(&lencode, lengths, nlen);
    if (litLeft < 0 || (litLeft > 0 && nlen - lencode.count[0] != 1))
        return false; // incomplete only for a single code
    const int distLeft = construct(&distcode, lengths + nlen, ndist);
    if (distLeft < 0 || (distLeft > 0 && ndist - distcode.count[0] != 1))
        return false;
    return codes(s, out, limit, lencode, distcode);
}

// zlib stream (RFC 1950) into `out`, at most `limit` bytes.
bool inflateZlib(const std::vector<std::uint8_t> &in, std::vector<std::uint8_t> *out, std::size_t limit)
{
    if (in.size() < 6)
        return false;
    const unsigned cmf = in[0], flg = in[1];
    if ((cmf & 0x0f) != 8 || (cmf >> 4) > 7 || ((cmf << 8) | flg) % 31 != 0 || (flg & 0x20))
        return false; // deflate, 32K window at most, valid check bits, no preset dictionary
    Bits s;
    s.data = in.data() + 2;
    s.size = in.size() - 2;
    int last;
    do {
        last = s.bit(1);
        const int type = s.bit(2);
        if (s.overrun)
            return false;
        bool ok = false;
        if (type == 0)
            ok = stored(&s, out, limit);
        else if (type == 1)
            ok = fixedBlock(&s, out, limit);
        else if (type == 2)
            ok = dynamicBlock(&s, out, limit);
        if (!ok || s.overrun)
            return false;
    } while (!last);
    return true;
}

// ---- PNG ----------------------------------------------------------------------

std::uint32_t be32(const std::uint8_t *p)
{
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | p[3];
}

std::uint8_t toByte(double v)
{
    return static_cast<std::uint8_t>(std::clamp(v + 0.5, 0.0, 255.0));
}

int paeth(int a, int b, int c)
{
    const int p = a + b - c;
    const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    if (pa <= pb && pa <= pc)
        return a;
    return pb <= pc ? b : c;
}

} // namespace

bool decodePng(std::string_view data, Rgba *out, std::string *error, int maxSide)
{
    static constexpr std::uint8_t signature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(data.data());
    if (data.size() < 8 || !std::equal(signature, signature + 8, bytes))
        return fail(error, "not a PNG file");

    std::uint32_t width = 0, height = 0;
    int depth = 0, colorType = -1;
    std::vector<std::uint8_t> idat;
    std::vector<std::uint8_t> palette;       // RGB triplets
    std::vector<std::uint8_t> paletteAlpha;  // tRNS for palette images
    int transparentGray = -1;
    int transparentRgb[3] = {-1, -1, -1};
    bool seenEnd = false;

    std::size_t pos = 8;
    while (pos + 12 <= data.size()) {
        const std::uint32_t length = be32(bytes + pos);
        const std::string type(reinterpret_cast<const char *>(bytes + pos + 4), 4);
        if (length > data.size() - pos - 12)
            return fail(error, "PNG chunk runs past the end of the file");
        const std::uint8_t *body = bytes + pos + 8;
        pos += 12 + length;
        if (type == "IHDR") {
            if (length != 13)
                return fail(error, "bad PNG header");
            width = be32(body);
            height = be32(body + 4);
            depth = body[8];
            colorType = body[9];
            if (body[10] != 0 || body[11] != 0)
                return fail(error, "unknown PNG compression or filter method");
            if (body[12] != 0)
                return fail(error, "interlaced PNGs are not supported; save the logo without interlacing");
            if (width == 0 || height == 0 || width > static_cast<std::uint32_t>(maxSide) ||
                height > static_cast<std::uint32_t>(maxSide))
                return fail(error, "PNG is empty or too large");
            const bool okDepth =
                (colorType == 0 && (depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)) ||
                (colorType == 3 && (depth == 1 || depth == 2 || depth == 4 || depth == 8)) ||
                ((colorType == 2 || colorType == 4 || colorType == 6) && (depth == 8 || depth == 16));
            if (!okDepth)
                return fail(error, "unsupported PNG colour type or bit depth");
        } else if (type == "PLTE") {
            if (length % 3 != 0 || length > 768)
                return fail(error, "bad PNG palette");
            palette.assign(body, body + length);
        } else if (type == "tRNS") {
            if (colorType == 3)
                paletteAlpha.assign(body, body + std::min<std::uint32_t>(length, 256));
            else if (colorType == 0 && length >= 2)
                transparentGray = (body[0] << 8) | body[1];
            else if (colorType == 2 && length >= 6)
                for (int i = 0; i < 3; ++i)
                    transparentRgb[i] = (body[2 * i] << 8) | body[2 * i + 1];
        } else if (type == "IDAT") {
            if (colorType < 0)
                return fail(error, "PNG data before the header");
            if (idat.size() + length > (64u << 20))
                return fail(error, "PNG is too large");
            idat.insert(idat.end(), body, body + length);
        } else if (type == "IEND") {
            seenEnd = true;
            break;
        }
    }
    if (colorType < 0 || idat.empty() || !seenEnd)
        return fail(error, "PNG is incomplete");
    if (colorType == 3 && palette.empty())
        return fail(error, "palette PNG without a palette");

    const int channels = colorType == 0 ? 1 : colorType == 2 ? 3 : colorType == 3 ? 1 : colorType == 4 ? 2 : 4;
    const std::size_t bitsPerPixel = static_cast<std::size_t>(channels) * static_cast<std::size_t>(depth);
    const std::size_t rowBytes = (static_cast<std::size_t>(width) * bitsPerPixel + 7) / 8;
    const std::size_t bpp = std::max<std::size_t>(1, bitsPerPixel / 8);
    const std::size_t expected = static_cast<std::size_t>(height) * (rowBytes + 1);

    std::vector<std::uint8_t> raw;
    raw.reserve(expected);
    if (!inflateZlib(idat, &raw, expected) || raw.size() != expected)
        return fail(error, "PNG image data is damaged");

    // Undo the per-row filters in place.
    std::vector<std::uint8_t> previous(rowBytes, 0);
    for (std::uint32_t y = 0; y < height; ++y) {
        std::uint8_t *row = raw.data() + static_cast<std::size_t>(y) * (rowBytes + 1);
        const int filter = row[0];
        std::uint8_t *line = row + 1;
        for (std::size_t i = 0; i < rowBytes; ++i) {
            const int a = i >= bpp ? line[i - bpp] : 0;
            const int b = previous[i];
            const int c = i >= bpp ? previous[i - bpp] : 0;
            int value = line[i];
            switch (filter) {
            case 0: break;
            case 1: value += a; break;
            case 2: value += b; break;
            case 3: value += (a + b) / 2; break;
            case 4: value += paeth(a, b, c); break;
            default: return fail(error, "PNG image data is damaged (filter)");
            }
            line[i] = static_cast<std::uint8_t>(value);
        }
        std::copy(line, line + rowBytes, previous.begin());
    }

    Rgba image;
    image.width = static_cast<int>(width);
    image.height = static_cast<int>(height);
    image.pixels.resize(static_cast<std::size_t>(width) * height * 4);
    const auto sample = [&](const std::uint8_t *line, std::size_t index) -> int {
        // Sample `index` of a row (in units of `depth` bits).
        if (depth == 8)
            return line[index];
        if (depth == 16)
            return (line[2 * index] << 8) | line[2 * index + 1];
        const std::size_t bit = index * static_cast<std::size_t>(depth);
        const int shift = 8 - depth - static_cast<int>(bit % 8);
        return (line[bit / 8] >> shift) & ((1 << depth) - 1);
    };
    const auto to8 = [&](int v) -> std::uint8_t {
        if (depth == 16)
            return static_cast<std::uint8_t>(v >> 8);
        if (depth == 8)
            return static_cast<std::uint8_t>(v);
        return static_cast<std::uint8_t>(v * 255 / ((1 << depth) - 1));
    };
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::uint8_t *line = raw.data() + static_cast<std::size_t>(y) * (rowBytes + 1) + 1;
        for (std::uint32_t x = 0; x < width; ++x) {
            std::uint8_t *px = image.pixels.data() + (static_cast<std::size_t>(y) * width + x) * 4;
            const std::size_t base = static_cast<std::size_t>(x) * static_cast<std::size_t>(channels);
            switch (colorType) {
            case 0: {
                const int v = sample(line, base);
                px[0] = px[1] = px[2] = to8(v);
                px[3] = v == transparentGray ? 0 : 255;
                break;
            }
            case 2: {
                const int r = sample(line, base), g = sample(line, base + 1), b = sample(line, base + 2);
                px[0] = to8(r);
                px[1] = to8(g);
                px[2] = to8(b);
                px[3] = (r == transparentRgb[0] && g == transparentRgb[1] && b == transparentRgb[2]) ? 0 : 255;
                break;
            }
            case 3: {
                const std::size_t i = static_cast<std::size_t>(sample(line, base));
                if (i * 3 + 2 >= palette.size())
                    return fail(error, "PNG uses a colour outside its palette");
                px[0] = palette[i * 3];
                px[1] = palette[i * 3 + 1];
                px[2] = palette[i * 3 + 2];
                px[3] = i < paletteAlpha.size() ? paletteAlpha[i] : 255;
                break;
            }
            case 4:
                px[0] = px[1] = px[2] = to8(sample(line, base));
                px[3] = to8(sample(line, base + 1));
                break;
            default:
                for (int ch = 0; ch < 4; ++ch)
                    px[ch] = to8(sample(line, base + static_cast<std::size_t>(ch)));
                break;
            }
        }
    }
    *out = std::move(image);
    return true;
}

Rgba scaleToFit(const Rgba &image, int maxWidth, int maxHeight)
{
    Rgba out;
    if (image.width <= 0 || image.height <= 0 || maxWidth <= 0 || maxHeight <= 0)
        return out;
    const double scale = std::min(static_cast<double>(maxWidth) / image.width,
                                  static_cast<double>(maxHeight) / image.height);
    out.width = std::max(1, static_cast<int>(image.width * scale));
    out.height = std::max(1, static_cast<int>(image.height * scale));
    out.pixels.assign(sz(out.width) * sz(out.height) * 4, 0);
    const auto at = [&](int x, int y) {
        return image.pixels.data() + (sz(y) * sz(image.width) + sz(x)) * 4;
    };
    for (int y = 0; y < out.height; ++y) {
        for (int x = 0; x < out.width; ++x) {
            double acc[4] = {0, 0, 0, 0};
            if (scale < 1.0) {
                // Area average over the source pixels this pixel covers, with
                // premultiplied alpha so transparent edges do not darken.
                const int x0 = static_cast<int>(x / scale), x1 = std::max(x0 + 1, std::min(image.width, static_cast<int>((x + 1) / scale)));
                const int y0 = static_cast<int>(y / scale), y1 = std::max(y0 + 1, std::min(image.height, static_cast<int>((y + 1) / scale)));
                double n = 0;
                for (int sy = y0; sy < y1 && sy < image.height; ++sy) {
                    for (int sx = x0; sx < x1 && sx < image.width; ++sx) {
                        const std::uint8_t *p = at(sx, sy);
                        const double a = p[3] / 255.0;
                        acc[0] += p[0] * a;
                        acc[1] += p[1] * a;
                        acc[2] += p[2] * a;
                        acc[3] += p[3];
                        n += 1;
                    }
                }
                if (n > 0)
                    for (double &v : acc)
                        v /= n;
            } else {
                // Bilinear.
                const double fx = std::clamp((x + 0.5) / scale - 0.5, 0.0, image.width - 1.0);
                const double fy = std::clamp((y + 0.5) / scale - 0.5, 0.0, image.height - 1.0);
                const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
                const int jx = std::min(ix + 1, image.width - 1), jy = std::min(iy + 1, image.height - 1);
                const double tx = fx - ix, ty = fy - iy;
                const std::uint8_t *q[4] = {at(ix, iy), at(jx, iy), at(ix, jy), at(jx, jy)};
                const double w[4] = {(1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty};
                for (int k = 0; k < 4; ++k) {
                    const double a = q[k][3] / 255.0;
                    acc[0] += q[k][0] * a * w[k];
                    acc[1] += q[k][1] * a * w[k];
                    acc[2] += q[k][2] * a * w[k];
                    acc[3] += q[k][3] * w[k];
                }
            }
            std::uint8_t *o = out.pixels.data() + (sz(y) * sz(out.width) + sz(x)) * 4;
            const double alpha = acc[3] / 255.0;
            for (int ch = 0; ch < 3; ++ch)
                o[ch] = toByte(alpha > 0 ? acc[ch] / alpha : 0.0);
            o[3] = toByte(acc[3]);
        }
    }
    return out;
}

std::vector<std::uint8_t> toBgra(const Rgba &image, ui::Color background)
{
    std::vector<std::uint8_t> out(sz(image.width) * sz(image.height) * 4);
    for (std::size_t i = 0; i + 3 < image.pixels.size(); i += 4) {
        const unsigned a = image.pixels[i + 3];
        const auto mix = [&](unsigned fg, unsigned bg) {
            return static_cast<std::uint8_t>((fg * a + bg * (255 - a) + 127) / 255);
        };
        out[i] = mix(image.pixels[i + 2], background.b);
        out[i + 1] = mix(image.pixels[i + 1], background.g);
        out[i + 2] = mix(image.pixels[i], background.r);
        out[i + 3] = 255;
    }
    return out;
}

std::vector<std::uint8_t> noiseTile(int size, std::uint32_t seed, int grain)
{
    size = std::max(1, size);
    grain = std::max(1, grain);
    std::vector<std::uint8_t> out(sz(size) * sz(size) * 4);
    std::uint32_t state = seed * 2654435761u + 0x9e3779b9u; // xorshift32, never zero
    if (state == 0)
        state = 1;
    const auto next = [&]() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    };
    const int blocks = (size + grain - 1) / grain;
    std::vector<std::uint8_t> values(sz(blocks) * sz(blocks));
    for (auto &v : values) {
        // Mostly mid greys with some bright and dark specks, like analogue static.
        const std::uint32_t r = next();
        const int base = static_cast<int>(r & 0xff);
        const int spread = static_cast<int>((r >> 8) & 0x3f) - 32;
        v = static_cast<std::uint8_t>(std::clamp(base + spread, 0, 255));
    }
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const std::uint8_t v = values[sz(y / grain) * sz(blocks) + sz(x / grain)];
            std::uint8_t *p = out.data() + (sz(y) * sz(size) + sz(x)) * 4;
            p[0] = p[1] = p[2] = v;
            p[3] = 255;
        }
    }
    return out;
}

bool parseStoyStyle(const std::string &name, StoyStyle *out)
{
    if (name == "static") {
        *out = StoyStyle::Static;
        return true;
    }
    if (name.size() == 2 && name[0] == 'v' && name[1] >= '1' && name[1] <= static_cast<char>('0' + kMaxStoyLook)) {
        *out = static_cast<StoyStyle>(name[1] - '0');
        return true;
    }
    return false;
}

std::string stoyLookList()
{
    std::string list = "static";
    for (int n = 1; n <= kMaxStoyLook; ++n)
        list += std::string(n == kMaxStoyLook ? " or " : ", ") + stoyStyleName(static_cast<StoyStyle>(n));
    return list;
}

const char *stoyStyleName(StoyStyle style)
{
    static const char *const names[] = {"static", "v1", "v2", "v3", "v4"};
    const int n = static_cast<int>(style);
    return n >= 0 && n <= kMaxStoyLook ? names[n] : "static";
}

namespace {
constexpr double kPi = 3.14159265358979323846;

// The broken-screen pictures: a B,G,R,255 canvas with blending, lines and
// a seeded random source, so the same seed gives the same picture.
struct Canvas {
    int w, h;
    std::vector<std::uint8_t> px;
    std::uint32_t state;

    Canvas(int width, int height, std::uint32_t seed)
        : w(std::max(1, width)), h(std::max(1, height)), px(sz(w) * sz(h) * 4, 255),
          state(seed * 2654435761u + 0x9e3779b9u)
    {
        if (state == 0)
            state = 1;
    }
    double random() // 0..1
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return static_cast<double>(state) / 4294967296.0;
    }
    double between(double a, double b) { return a + (b - a) * random(); }
    void set(int x, int y, double r, double g, double b)
    {
        std::uint8_t *p = px.data() + (sz(y) * sz(w) + sz(x)) * 4;
        p[0] = static_cast<std::uint8_t>(std::clamp(b, 0.0, 255.0));
        p[1] = static_cast<std::uint8_t>(std::clamp(g, 0.0, 255.0));
        p[2] = static_cast<std::uint8_t>(std::clamp(r, 0.0, 255.0));
    }
    void blend(int x, int y, double r, double g, double b, double a)
    {
        if (x < 0 || y < 0 || x >= w || y >= h || a <= 0)
            return;
        a = std::min(a, 1.0);
        const std::uint8_t *p = px.data() + (sz(y) * sz(w) + sz(x)) * 4;
        set(x, y, p[2] + (r - p[2]) * a, p[1] + (g - p[1]) * a, p[0] + (b - p[0]) * a);
    }
    void line(double x0, double y0, double x1, double y1, double r, double g, double b, double a)
    {
        const int steps = static_cast<int>(std::max(std::abs(x1 - x0), std::abs(y1 - y0))) + 1;
        for (int i = 0; i <= steps; ++i) {
            const double t = static_cast<double>(i) / steps;
            blend(static_cast<int>(std::lround(x0 + (x1 - x0) * t)), static_cast<int>(std::lround(y0 + (y1 - y0) * t)),
                  r, g, b, a);
        }
    }
};

// Hue 0..360 at full saturation, scaled by v (0..1), as r,g,b 0..255.
std::array<double, 3> hue(double degrees, double v)
{
    const double hh = std::fmod(std::fmod(degrees, 360.0) + 360.0, 360.0) / 60.0;
    const double x = 1 - std::abs(std::fmod(hh, 2.0) - 1);
    std::array<double, 3> c{};
    switch (static_cast<int>(hh)) {
    case 0: c = {1, x, 0}; break;
    case 1: c = {x, 1, 0}; break;
    case 2: c = {0, 1, x}; break;
    case 3: c = {0, x, 1}; break;
    case 4: c = {x, 0, 1}; break;
    default: c = {1, 0, x}; break;
    }
    return {c[0] * 255 * v, c[1] * 255 * v, c[2] * 255 * v};
}

// Liquid crystal leaking out: a black blot with a wobbly outline and a
// rainbow edge that fades into the picture around it.
void inkBlot(Canvas &c, double cx, double cy, double radius, double fringe)
{
    constexpr int kWaves = 14; // a few big lobes and many small ragged ones
    double amp[kWaves], phase[kWaves];
    for (int k = 0; k < kWaves; ++k) {
        amp[k] = c.between(0.02, 0.15) / (1 + k * 0.7);
        phase[k] = c.between(0, 2 * kPi);
    }
    const double reach = radius * 1.9;
    const int x0 = std::max(0, static_cast<int>(cx - reach)), x1 = std::min(c.w - 1, static_cast<int>(cx + reach));
    const int y0 = std::max(0, static_cast<int>(cy - reach)), y1 = std::min(c.h - 1, static_cast<int>(cy + reach));
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const double dx = x - cx, dy = y - cy;
            const double angle = std::atan2(dy, dx);
            double edge = 1;
            for (int k = 0; k < kWaves; ++k)
                edge += amp[k] * std::sin((k + 2) * angle + phase[k]);
            const double band = 0.25 + 0.2 * std::sin(angle * 3 + phase[0]) * std::sin(angle * 7 + phase[1]);
            const double d = std::sqrt(dx * dx + dy * dy) / (radius * edge);
            if (d < 1) {
                const double mottle = 6 + 8 * std::sin(x * 0.05 + std::sin(y * 0.07) * 3);
                c.set(x, y, mottle * 0.6, mottle * 0.3, mottle);
            } else if (d < 1 + band) {
                const double t = (d - 1) / band;
                const auto col = hue(290 - t * 300 + 60 * std::sin(angle * 9 + y * 0.02), 0.8);
                c.blend(x, y, col[0], col[1], col[2], std::pow(1 - t, 1.3) * fringe);
            }
        }
    }
}
} // namespace

std::vector<std::uint8_t> brokenLcd(int w, int h, std::uint32_t seed)
{
    Canvas c(w, h, seed);
    // The panel: backlit, a cold grey-blue, brighter across the middle.
    for (int y = 0; y < c.h; ++y) {
        const double v = 46 + 30 * std::sin(kPi * y / c.h);
        for (int x = 0; x < c.w; ++x)
            c.set(x, y, v * 0.78, v * 0.88, v);
    }
    // Dead rows and columns: thin coloured lines across the whole screen, a
    // few bands of them side by side, and some columns from top to bottom.
    static const double palette[][3] = {{255, 0, 200}, {0, 255, 255}, {40, 255, 60}, {255, 255, 255},
                                        {255, 240, 0}, {60, 90, 255}, {255, 40, 40}};
    const auto colour = [&]() { return palette[static_cast<int>(c.random() * 7) % 7]; };
    const int lines = 8 + c.h / 45;
    for (int i = 0; i < lines; ++i) {
        const int y = static_cast<int>(c.random() * c.h), thick = c.random() < 0.75 ? 1 : 2 + static_cast<int>(c.random() * 2);
        const double *col = colour();
        const double a = c.between(0.55, 0.95);
        for (int t = 0; t < thick; ++t)
            c.line(0, y + t, c.w - 1, y + t, col[0], col[1], col[2], a);
    }
    for (int band = 0; band < 2; ++band) {
        const int y = static_cast<int>(c.random() * c.h), rows = 6 + static_cast<int>(c.random() * 14);
        for (int t = 0; t < rows; ++t) {
            const auto col = hue(t * 47.0 + band * 120, 1);
            c.line(0, y + t, c.w - 1, y + t, col[0], col[1], col[2], 0.8);
        }
    }
    for (int i = 0; i < 4; ++i) {
        const int x = static_cast<int>(c.random() * c.w);
        const double *col = colour();
        c.line(x, 0, x, c.h - 1, col[0], col[1], col[2], 0.7);
    }
    // The blow on one side: a blot leaking from the edge, rows smeared out
    // of it, and a few cracks.
    const bool right = c.random() < 0.6;
    const double cx = right ? c.w * c.between(0.88, 1.0) : c.w * c.between(0.0, 0.12);
    const double cy = c.h * c.between(0.25, 0.75), radius = c.h * c.between(0.22, 0.34);
    for (int i = 0; i < 14; ++i) {
        const double y = cy + c.between(-radius, radius) * 0.8, length = c.w * c.between(0.15, 0.7);
        for (int k = 0; k < static_cast<int>(length); ++k) {
            const double x = right ? cx - k : cx + k;
            c.blend(static_cast<int>(x), static_cast<int>(y), 0.0, 0.0, 0.0, 0.9 * (1 - k / length));
        }
    }
    inkBlot(c, cx, cy, radius, 0.6);
    for (int i = 0; i < 9; ++i) {
        double x = cx, y = cy, angle = c.between(0, 2 * kPi);
        const int steps = 6 + static_cast<int>(c.random() * 10);
        for (int s = 0; s < steps; ++s) {
            angle += c.between(-0.35, 0.35);
            const double nx = x + std::cos(angle) * radius * 0.18, ny = y + std::sin(angle) * radius * 0.18;
            c.line(x, y, nx, ny, 235, 240, 255, 0.55);
            x = nx;
            y = ny;
        }
    }
    return std::move(c.px);
}

std::vector<std::uint8_t> crackedGlass(int w, int h, std::uint32_t seed)
{
    Canvas c(w, h, seed);
    // A dark screen with a soft reflection running across it.
    for (int y = 0; y < c.h; ++y) {
        for (int x = 0; x < c.w; ++x) {
            const double t = static_cast<double>(x) / c.w + static_cast<double>(y) / c.h;
            const double v = 14 + 26 * std::max(0.0, 1 - std::abs(t - 0.75) * 2.2);
            c.set(x, y, v * 0.9, v * 0.95, v * 1.1);
        }
    }
    const double ix = c.w * c.between(0.28, 0.68), iy = c.h * c.between(0.3, 0.65);
    const double unit = std::min(c.w, c.h);
    inkBlot(c, ix, iy, unit * c.between(0.03, 0.05), 0.35); // the panel behind the glass leaks too
    // Cracks: jagged rays from the impact to the edges, with branches. Each
    // ray remembers its points so rings can join neighbouring rays.
    const int rays = 14 + static_cast<int>(c.random() * 9);
    std::vector<std::vector<std::array<double, 2>>> paths;
    for (int r = 0; r < rays; ++r) {
        double angle = (r + c.between(-0.3, 0.3)) * 2 * kPi / rays, x = ix, y = iy;
        std::vector<std::array<double, 2>> path{{x, y}};
        while (x > -10 && y > -10 && x < c.w + 10 && y < c.h + 10) {
            angle += c.between(-0.16, 0.16);
            const double step = unit * c.between(0.025, 0.06);
            const double nx = x + std::cos(angle) * step, ny = y + std::sin(angle) * step;
            const double dist = std::hypot(nx - ix, ny - iy) / unit;
            const double a = std::max(0.35, 0.95 - dist * 0.5);
            c.line(x + 1, y + 1, nx + 1, ny + 1, 0, 0, 0, a * 0.6); // shadow: the crack has depth
            c.line(x, y, nx, ny, 225, 232, 240, a);
            if (c.random() < 0.13) { // a branch
                double bx = nx, by = ny, ba = angle + (c.random() < 0.5 ? -1 : 1) * c.between(0.35, 0.8);
                const int steps = 3 + static_cast<int>(c.random() * 9);
                for (int s = 0; s < steps; ++s) {
                    ba += c.between(-0.2, 0.2);
                    const double l = unit * c.between(0.015, 0.04);
                    const double ex = bx + std::cos(ba) * l, ey = by + std::sin(ba) * l;
                    c.line(bx, by, ex, ey, 215, 222, 232, a * 0.7);
                    bx = ex;
                    by = ey;
                }
            }
            x = nx;
            y = ny;
            path.push_back({x, y});
        }
        paths.push_back(std::move(path));
    }
    // Rings: near the impact the glass breaks in circles between the rays.
    const auto pointAt = [&](const std::vector<std::array<double, 2>> &path, double radius) {
        for (const auto &p : path)
            if (std::hypot(p[0] - ix, p[1] - iy) >= radius)
                return p;
        return path.back();
    };
    for (double radius : {0.035, 0.08, 0.14, 0.23, 0.36}) {
        const double r = radius * unit * c.between(0.85, 1.15);
        for (int k = 0; k < rays; ++k) {
            if (c.random() < 0.3)
                continue;
            const auto a = pointAt(paths[sz(k)], r), b = pointAt(paths[sz((k + 1) % rays)], r);
            const double mx = (a[0] + b[0]) / 2 + c.between(-3, 3), my = (a[1] + b[1]) / 2 + c.between(-3, 3);
            c.line(a[0], a[1], mx, my, 215, 222, 232, 0.6);
            c.line(mx, my, b[0], b[1], 215, 222, 232, 0.6);
        }
    }
    // Crushed glass where it was hit: a bright spot full of tiny cracks.
    const double crush = unit * 0.03;
    for (int y = static_cast<int>(iy - crush * 2); y <= static_cast<int>(iy + crush * 2); ++y)
        for (int x = static_cast<int>(ix - crush * 2); x <= static_cast<int>(ix + crush * 2); ++x) {
            const double d = std::hypot(x - ix, y - iy) / (crush * 2);
            if (d < 1)
                c.blend(x, y, 230, 235, 240, (1 - d) * (1 - d) * 0.8);
        }
    for (int i = 0; i < 70; ++i) {
        const double a = c.between(0, 2 * kPi), d = c.between(0, crush * 1.6), l = c.between(2, crush * 0.6);
        const double x = ix + std::cos(a) * d, y = iy + std::sin(a) * d, b = c.between(0, 2 * kPi);
        c.line(x, y, x + std::cos(b) * l, y + std::sin(b) * l, 250, 252, 255, 0.7);
    }
    return std::move(c.px);
}

std::string stoyFileName(StoyStyle style)
{
    if (style == StoyStyle::Static)
        return {};
    return std::string("scramble-") + stoyStyleName(style) + (style == StoyStyle::Crawl ? ".txt" : ".png");
}

std::vector<std::uint8_t> stoyPicture(StoyStyle style, int w, int h, std::uint32_t seed, std::string_view png)
{
    w = std::max(1, w);
    h = std::max(1, h);
    Rgba picture;
    if (!png.empty() && decodePng(png, &picture) && picture.width > 0 && picture.height > 0) {
        // Cover the screen: scale until both sides are filled, cut the rest off evenly.
        const double s = std::max(static_cast<double>(w) / picture.width, static_cast<double>(h) / picture.height);
        const Rgba big = scaleToFit(picture, static_cast<int>(std::ceil(picture.width * s)),
                                    static_cast<int>(std::ceil(picture.height * s)));
        if (big.width >= w && big.height >= h) {
            const auto bgra = toBgra(big, {0, 0, 0});
            std::vector<std::uint8_t> out(sz(w) * sz(h) * 4);
            const int ox = (big.width - w) / 2, oy = (big.height - h) / 2;
            for (int y = 0; y < h; ++y)
                std::copy_n(bgra.data() + (sz(y + oy) * sz(big.width) + sz(ox)) * 4, sz(w) * 4,
                            out.data() + sz(y) * sz(w) * 4);
            return out;
        }
    }
    return style == StoyStyle::V2 ? crackedGlass(w, h, seed) : brokenLcd(w, h, seed);
}

// ---- v4: the text crawl -----------------------------------------------------

std::vector<std::string> crawlLines(std::string_view text)
{
    static const char *const builtIn =
        "WONDERWALL\n\n"
        "This screen is scrambled.\n\n"
        "The applications on the wall keep running behind this picture. Nothing of them is shown "
        "until scramble is turned off again.\n\n"
        "Write your own text in scramble-v4.txt, next to the profile: one paragraph after another, "
        "with an empty line between them.";
    std::string_view source = text;
    if (source.find_first_not_of(" \t\r\n") == std::string_view::npos)
        source = builtIn;
    std::vector<std::string> out;
    std::string paragraph;
    const auto flush = [&] {
        if (paragraph.empty())
            return;
        if (!out.empty())
            out.emplace_back(); // the gap between paragraphs
        for (auto &line : ui::wrapText(paragraph, kCrawlChars, 1000))
            out.push_back(std::move(line));
        paragraph.clear();
    };
    std::size_t start = 0;
    while (start <= source.size() && out.size() < 400) { // 400 lines: a long crawl already
        std::size_t end = source.find('\n', start);
        if (end == std::string_view::npos)
            end = source.size();
        std::string_view line = source.substr(start, end - start);
        const std::size_t first = line.find_first_not_of(" \t\r");
        if (first == std::string_view::npos) {
            flush();
        } else {
            line = line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
            if (!paragraph.empty())
                paragraph += ' ';
            paragraph.append(line);
        }
        start = end + 1;
    }
    flush();
    if (out.size() > 400)
        out.resize(400);
    return out;
}

ui::DisplayList crawlColumn(const std::vector<std::string> &lines, int size, ui::FontMeasure measure, int *width,
                            int *height)
{
    const ui::FontMetrics m = measure ? measure(size) : ui::FontMetrics{};
    const int charWidth = std::max(1, m.charWidth), lineHeight = std::max(1, m.lineHeight) * 6 / 5;
    *width = charWidth * (kCrawlChars + 2);
    *height = lineHeight * static_cast<int>(std::max<std::size_t>(1, lines.size()));
    ui::DisplayList list;
    list.fill({0, 0, *width, *height}, {0, 0, 0});
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].empty())
            continue;
        const int x = (*width - charWidth * ui::textLength(lines[i])) / 2;
        list.text(x, static_cast<int>(i) * lineHeight, {255, 255, 255}, lines[i], size);
    }
    return list;
}

Gray grayFromBgra(const std::uint8_t *bgra, int width, int height, int stride)
{
    Gray g;
    if (!bgra || width <= 0 || height <= 0 || stride < width * 4)
        return g;
    g.width = width;
    g.height = height;
    g.pixels.resize(sz(width) * sz(height));
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            g.pixels[sz(y) * sz(width) + sz(x)] = bgra[sz(y) * sz(stride) + sz(x) * 4 + 1];
    return g;
}

void crawlFrame(const Gray &column, int w, int h, double seconds, std::vector<std::uint8_t> *out)
{
    w = std::max(1, w);
    h = std::max(1, h);
    out->assign(sz(w) * sz(h) * 4, 0);
    for (std::size_t i = 3; i < out->size(); i += 4)
        (*out)[i] = 255;
    // Stars: the same ones in every frame.
    std::uint32_t state = 0x5eed1234u;
    const auto next = [&state] {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    };
    for (int i = 0, n = w * h / 1500; i < n; ++i) {
        const int x = static_cast<int>(next() % sz(w)), y = static_cast<int>(next() % sz(h));
        const auto b = static_cast<std::uint8_t>(70 + next() % 186);
        std::uint8_t *p = out->data() + (sz(y) * sz(w) + sz(x)) * 4;
        p[0] = p[1] = p[2] = b;
    }
    if (column.width <= 1 || column.height <= 1 || column.pixels.size() < sz(column.width) * sz(column.height))
        return;

    // A plane tilted away from the viewer: screen row y (t = 1 at the bottom,
    // t -> 0 at the horizon) shows column row v = s - a * (1/t - 1), at scale
    // s0 * t. The first line leads; s grows with time, so the text runs away.
    const double horizon = h * 0.2, depth = h - horizon;
    const double s0 = 0.8 * w / column.width;           // the column's scale at the bottom of the screen
    const double a = depth / s0;                         // letters keep their shape at the bottom
    const double tMin = 0.1, fade = 0.25;                // gone at tMin, faded in over `fade`
    const double far = a * (1 / tMin - 1);               // column rows between the bottom and the horizon
    const double speed = column.width / 20.0;            // column rows a second
    const double cycle = column.height + far + 3 * speed; // then 3 s of stars, and again
    const double s = std::fmod(std::max(0.0, seconds) * speed, cycle);
    const int gold[3]    = {90, 214, 250};               // B, G, R
    for (int y = static_cast<int>(horizon + tMin * depth); y < h; ++y) {
        const double t = (y + 0.5 - horizon) / depth;
        if (t <= tMin)
            continue;
        const double v = s - a * (1 / t - 1);
        if (v < 0 || v >= column.height - 1)
            continue;
        const double alpha = std::min(1.0, (t - tMin) / fade);
        const double scale = s0 * t;
        const int v0 = static_cast<int>(v);
        const double fy = v - v0;
        const std::uint8_t *row0 = column.pixels.data() + sz(v0) * sz(column.width);
        const std::uint8_t *row1 = row0 + column.width;
        const int x0 = std::max(0, static_cast<int>(std::ceil(w / 2.0 - (column.width / 2.0) * scale)));
        const int x1 = std::min(w, static_cast<int>(w / 2.0 + (column.width / 2.0 - 1) * scale));
        std::uint8_t *line = out->data() + sz(y) * sz(w) * 4;
        // Fixed point, so a pixel costs an addition and not a division: `u`
        // is the column's x with 32 bits of fraction, the weights are 0 .. 256.
        constexpr double one = 4294967296.0;
        std::int64_t u = static_cast<std::int64_t>((column.width / 2.0 + (x0 + 0.5 - w / 2.0) / scale) * one);
        const std::int64_t step = static_cast<std::int64_t>(one / scale);
        const int down = static_cast<int>(fy * 256), strength = static_cast<int>(alpha * 256);
        for (int x = x0; x < x1; ++x, u += step) {
            const std::int64_t u0 = u >> 32;
            if (u0 < 0 || u0 >= column.width - 1)
                continue;
            const int a0 = row0[u0], a1 = row0[u0 + 1], b0 = row1[u0], b1 = row1[u0 + 1];
            if ((a0 | a1 | b0 | b1) == 0)
                continue; // no letter here: most of the screen
            const int right = static_cast<int>((u >> 24) & 255);
            const int top = a0 * 256 + (a1 - a0) * right, bottom = b0 * 256 + (b1 - b0) * right;
            const int grey = (top * 256 + (bottom - top) * down) / 255; // 0 .. 65536
            const int k = static_cast<int>((static_cast<std::int64_t>(grey) * strength) >> 8);
            std::uint8_t *p = line + sz(x) * 4;
            for (int c = 0; c < 3; ++c)
                p[c] = static_cast<std::uint8_t>(p[c] + (((gold[c] - p[c]) * k) >> 16));
        }
    }
}

} // namespace ww::image
