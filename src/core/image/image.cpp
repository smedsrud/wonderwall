#include "core/image/image.h"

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
        offs[static_cast<std::size_t>(len + 1)] =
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
            return h.symbol[static_cast<std::size_t>(index + (code - first))];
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
            const std::size_t dist = static_cast<std::size_t>(kDistBase[symbol] + s->bit(kDistExtra[symbol]));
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
    const std::size_t bitsPerPixel = static_cast<std::size_t>(channels * depth);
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

} // namespace ww::image
