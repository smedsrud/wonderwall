#include "core/ui/ticker.h"
#include "core/ui/typography.h"
#include "core/image/image.h"

#include <algorithm>
#include <initializer_list>
#include <map>
#include <cmath>

namespace ww::ui {

namespace {

int clampInt(int v, int lo, int hi)
{
    return std::max(lo, std::min(hi, v));
}

// Byte offset of code point `n` in `text` (text.size() if past the end).
std::size_t byteOfCodePoint(const std::string &text, int n)
{
    std::size_t i = 0;
    for (int seen = 0; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) {
            if (seen == n)
                return i;
            ++seen;
        }
    }
    return text.size();
}

double easeInOut(double p)
{
    return p < 0.5 ? 2 * p * p : 1 - std::pow(-2 * p + 2, 2) / 2;
}

const char *const kSeparator = "   \xC2\xB7   "; // middle dot, in Latin-1 too

void renderStatus(DisplayList *out, const Rect &area, const std::string &status, FontMeasure measure)
{
    const int size = wallTypography() ? wallTypography()->body : clampInt(area.height / 6, 12, 40);
    const FontMetrics m = measure(size);
    const int maxChars = std::max(1, (area.width - 24) / std::max(1, m.charWidth));
    const auto lines = wrapText(status, maxChars, std::max(1, area.height / std::max(1, m.lineHeight)));
    int y = area.y + (area.height - static_cast<int>(lines.size()) * m.lineHeight) / 2;
    for (const auto &line : lines) {
        out->text(area.x + (area.width - textLength(line) * m.charWidth) / 2, y, colors::textDim, line, size);
        y += m.lineHeight;
    }
}

void renderScrolling(DisplayList *out, const Rect &area, const std::vector<feed::Item> &items, double seconds,
                     FontMeasure measure)
{
    const int size = clampInt(area.height * 52 / 100, 12, 160);
    const FontMetrics m = measure(size);
    const int cw = std::max(1, m.charWidth);
    std::string line;
    for (const auto &item : items)
        line += (item.title.empty() ? item.summary : item.title) + kSeparator;
    const int loop = textLength(line) * cw;
    if (loop <= 0)
        return;
    const double speed = m.lineHeight * 2.2; // pixels a second, in step with the text size
    const int offset = static_cast<int>(std::fmod(seconds * speed, static_cast<double>(loop)));
    const int y = area.y + (area.height - m.lineHeight) / 2;
    const int visible = area.width / cw + 2;
    for (int copyX = area.x - offset; copyX < area.x + area.width; copyX += loop) {
        // Only the characters that can be seen: a feed may be thousands long.
        const int first = std::max(0, (area.x - copyX) / cw);
        const std::string part = utf8Slice(line, first, visible);
        if (!part.empty())
            out->text(copyX + first * cw, y, colors::text, part, size);
    }
}

// The biggest text size from `largest` down to `smallest` at which `text`
// wraps into the room it has (lines of `width` pixels, `height` pixels high,
// at most `maxLines`), so a story is shown whole rather than cut off.
int fitSize(const std::string &text, int largest, int smallest, int width, int height, int maxLines, double spacing,
            FontMeasure measure)
{
    int size = largest;
    for (; size > smallest; size = std::max(smallest, size * 9 / 10)) {
        const FontMetrics m = measure(size);
        const int step = std::max(1, static_cast<int>(m.lineHeight * spacing));
        const int room = std::min(maxLines, height / step);
        if (room > 0 && static_cast<int>(wrapText(text, std::max(1, width / std::max(1, m.charWidth)), 1000).size()) <= room)
            break;
    }
    return size;
}

// The first of the wall's sizes (largest first) at which `text` fits; the
// last one when none does (it is then cut off).
int levelThatFits(const std::string &text, std::initializer_list<int> sizes, int width, int height, int maxLines,
                  double spacing, FontMeasure measure)
{
    int size = 0;
    for (const int s : sizes) {
        size = s;
        const FontMetrics m = measure(s);
        const int step = std::max(1, static_cast<int>(m.lineHeight * spacing));
        const int room = std::min(maxLines, height / step);
        if (room > 0 && static_cast<int>(wrapText(text, std::max(1, width / std::max(1, m.charWidth)), 1000).size()) <= room)
            break;
    }
    return size;
}

// A feed's logo `height` pixels high (at most four times as wide), ready to
// draw on the cell's background; kept for the next frames.
std::pair<int, std::shared_ptr<const std::vector<std::uint8_t>>> logoFor(const image::Rgba &logo, int height)
{
    static std::map<std::pair<const image::Rgba *, int>, std::pair<int, std::shared_ptr<const std::vector<std::uint8_t>>>> made;
    const auto key = std::make_pair(&logo, height);
    if (const auto it = made.find(key); it != made.end())
        return it->second;
    if (made.size() > 64)
        made.clear();
    const image::Rgba scaled = image::scaleToFit(logo, height * 4, height);
    std::pair<int, std::shared_ptr<const std::vector<std::uint8_t>>> result{0, nullptr};
    if (scaled.width > 0 && scaled.height > 0) {
        // As tall as the line: the scaled logo in the middle of a strip that high.
        std::vector<std::uint8_t> strip(static_cast<std::size_t>(scaled.width) * static_cast<std::size_t>(height) * 4);
        const std::vector<std::uint8_t> bgra = image::toBgra(scaled, colors::background);
        for (std::size_t i = 0; i < strip.size(); i += 4) {
            strip[i] = colors::background.b;
            strip[i + 1] = colors::background.g;
            strip[i + 2] = colors::background.r;
            strip[i + 3] = 255;
        }
        const int top = (height - scaled.height) / 2;
        for (int row = 0; row < scaled.height; ++row)
            std::copy_n(bgra.begin() + static_cast<std::ptrdiff_t>(row) * scaled.width * 4, scaled.width * 4,
                        strip.begin() + (static_cast<std::ptrdiff_t>(row + top) * scaled.width * 4));
        result = {scaled.width, std::make_shared<const std::vector<std::uint8_t>>(std::move(strip))};
    }
    made[key] = result;
    return result;
}

// One story, laid out in `r` (already offset for the slide).
void renderStory(DisplayList *out, const Rect &r, const feed::Item &item, FontMeasure measure, int bottomReserve)
{
    const int margin = std::max(12, std::min(r.width, r.height) * 8 / 100);
    const int width = r.width - 2 * margin;
    int y = r.y + margin;
    const int bottom = r.y + r.height - margin - bottomReserve;

    const Typography *type = wallTypography();
    const int metaSize = type ? type->small : clampInt(r.height / 18, 12, 36);
    const FontMetrics meta = measure(metaSize);
    std::string header = item.source;
    const std::string when = shortDate(item.date);
    if (!when.empty())
        header += (header.empty() ? "" : "   ") + when;
    int headerX = r.x + margin;
    if (item.logoPicture) { // the feed's logo, as tall as the line, before its name
        const auto picture = logoFor(*item.logoPicture, meta.lineHeight);
        if (picture.second) {
            out->picture({headerX, y, picture.first, meta.lineHeight}, picture.second);
            headerX += picture.first + meta.charWidth;
        }
    }
    if (!header.empty() || headerX > r.x + margin) {
        const int room = std::max(1, (r.x + margin + width - headerX) / std::max(1, meta.charWidth));
        const auto lines = wrapText(header, room, 1);
        out->text(headerX, y, colors::textDim, lines.empty() ? header : lines[0], metaSize);
        y += meta.lineHeight * 2;
    }

    // The headline gets up to half the room, the summary what is left; both
    // shrink until they fit (down to a readable minimum).
    const int titleSize = type ? levelThatFits(item.title, {type->display, type->body}, width, (bottom - y) / 2, 3, 1.0, measure)
                               : fitSize(item.title, clampInt(std::min(r.height / 10, width / 16), 15, 72), 15, width,
                                         (bottom - y) / 2, 3, 1.0, measure);
    const FontMetrics title = measure(titleSize);
    const int titleRoom = std::max(1, (bottom - y) / std::max(1, title.lineHeight));
    for (const auto &line : wrapText(item.title, std::max(1, width / std::max(1, title.charWidth)), std::min(3, titleRoom))) {
        out->text(r.x + margin, y, colors::text, line, titleSize);
        y += title.lineHeight;
    }
    if (!item.title.empty())
        y += title.lineHeight / 2;

    const int bodySize = type ? levelThatFits(item.summary, {type->body, type->small}, width, bottom - y, 1000, 1.25, measure)
                              : fitSize(item.summary, clampInt(std::min(r.height / 20, width / 30), 14, 40), 14, width,
                                        bottom - y, 1000, 1.25, measure);
    const FontMetrics body = measure(bodySize);
    const int bodyLines = (bottom - y) / std::max(1, body.lineHeight + body.lineHeight / 4);
    if (bodyLines > 0) {
        for (const auto &line : wrapText(item.summary, std::max(1, width / std::max(1, body.charWidth)), bodyLines)) {
            out->text(r.x + margin, y, colors::textDim, line, bodySize);
            y += body.lineHeight + body.lineHeight / 4;
        }
    }
}

void renderCarousel(DisplayList *out, const Rect &area, const std::vector<feed::Item> &items, double seconds,
                    FontMeasure measure)
{
    const auto n = static_cast<long long>(items.size());
    const long long step = static_cast<long long>(std::floor(seconds / kCarouselSeconds));
    const std::size_t current = static_cast<std::size_t>(((step % n) + n) % n);
    const std::size_t next = (current + 1) % items.size();
    const double phase = seconds - static_cast<double>(step) * kCarouselSeconds;
    const double slideStart = kCarouselSeconds - kCarouselSlide;
    const double p = n > 1 && phase > slideStart ? easeInOut((phase - slideStart) / kCarouselSlide) : 0.0;

    // Dots (or "3 / 40" for long feeds) along the bottom: where we are.
    const int dot = clampInt(area.height / 60, 4, 14);
    const int reserve = dot * 4;
    const int shift = static_cast<int>(std::lround(p * area.width));
    renderStory(out, {area.x - shift, area.y, area.width, area.height}, items[current], measure, reserve);
    if (p > 0)
        renderStory(out, {area.x + area.width - shift, area.y, area.width, area.height}, items[next], measure, reserve);

    const int y = area.y + area.height - std::max(12, std::min(area.width, area.height) * 8 / 100) - dot;
    const std::size_t shown = p >= 0.5 ? next : current;
    if (n <= 20) {
        const int gap = dot * 2;
        const int total = static_cast<int>(n) * dot + static_cast<int>(n - 1) * gap;
        int x = area.x + (area.width - total) / 2;
        for (std::size_t i = 0; i < items.size(); ++i) {
            out->fill({x, y, dot, dot}, i == shown ? colors::text : colors::button);
            x += dot + gap;
        }
    } else {
        const int size = wallTypography() ? wallTypography()->small : clampInt(dot * 3, 12, 30);
        const FontMetrics m = measure(size);
        const std::string where = std::to_string(shown + 1) + " / " + std::to_string(n);
        out->text(area.x + (area.width - textLength(where) * m.charWidth) / 2, y + dot - m.lineHeight, colors::textDim,
                  where, size);
    }
}

} // namespace

bool isTickerCommand(const std::vector<std::string> &command)
{
    return command.size() >= 2 && command[0] == "wonderwall:rss";
}

std::vector<std::string> tickerUrls(const std::vector<std::string> &command)
{
    if (!isTickerCommand(command))
        return {};
    return {command.begin() + 1, command.end()};
}

TickerStyle tickerStyle(const Rect &area)
{
    // Room for a headline and a few lines of text, and not a long thin strip.
    return area.height >= 220 && area.width >= 320 && area.width <= area.height * 4 ? TickerStyle::Carousel
                                                                                    : TickerStyle::Ticker;
}

void renderTicker(DisplayList *out, const Rect &area, const std::vector<feed::Item> &items, const std::string &status,
                  double seconds, FontMeasure measure)
{
    out->fill(area, colors::background);
    if (area.width <= 0 || area.height <= 0)
        return;
    out->clip(area);
    if (items.empty())
        renderStatus(out, area, status, measure);
    else if (tickerStyle(area) == TickerStyle::Ticker)
        renderScrolling(out, area, items, seconds, measure);
    else
        renderCarousel(out, area, items, seconds, measure);
    out->endClip();
}

bool tickerAnimating(const Rect &area, std::size_t items, double seconds)
{
    if (items == 0)
        return false;
    if (tickerStyle(area) == TickerStyle::Ticker)
        return true;
    const double phase = std::fmod(seconds, kCarouselSeconds);
    return items > 1 && phase > kCarouselSeconds - kCarouselSlide - 0.1;
}

namespace {
// "https://www.nrk.no" from "https://www.nrk.no/toppsaker.rss"; empty for
// what is not a web address (a file:// feed has no site to ask).
std::string siteOf(const std::string &url)
{
    const std::size_t scheme = url.find("://");
    if (scheme == std::string::npos || (url.compare(0, scheme, "https") != 0 && url.compare(0, scheme, "http") != 0))
        return {};
    const std::size_t end = url.find_first_of("/?#", scheme + 3);
    return end == std::string::npos ? url : url.substr(0, end);
}
} // namespace

TickerSource::TickerSource(std::vector<std::string> urls)
{
    for (auto &url : urls) {
        Source source;
        source.url = std::move(url);
        sources_.push_back(std::move(source));
    }
}

std::vector<std::string> TickerSource::due(double now)
{
    std::vector<std::string> urls;
    for (auto &source : sources_) {
        if (!source.pending && now >= source.next) {
            source.pending = true;
            urls.push_back(source.url);
        }
    }
    for (auto &[feedUrl, logo] : logos_) // a logo once; again a while after none of them worked
        if (!logo.pending && !logo.picture && now >= logo.next && logo.tried < logo.candidates.size()) {
            logo.pending = true;
            urls.push_back(logo.candidates[logo.tried]);
        }
    return urls;
}

std::string TickerSource::keepTo(const std::string &url) const
{
    for (const auto &[feedUrl, logo] : logos_)
        if (logo.pending && logo.candidates[logo.tried] == url)
            return feedUrl;
    return {};
}

void TickerSource::gather()
{
    items_.clear();
    for (const auto &source : sources_)
        for (feed::Item item : source.items) {
            if (const auto it = logos_.find(source.url); it != logos_.end())
                item.logoPicture = it->second.picture;
            items_.push_back(std::move(item));
        }
}

void TickerSource::deliver(const std::string &url, bool ok, const std::string &body, const std::string &error,
                           double now)
{
    for (auto &[feedUrl, logo] : logos_) {
        if (!logo.pending || logo.candidates[logo.tried] != url)
            continue;
        logo.pending = false;
        auto picture = std::make_shared<image::Rgba>();
        if (ok && image::decodePng(body, picture.get(), nullptr, 1024) && picture->width > 0) {
            logo.picture = std::move(picture);
        } else if (++logo.tried >= logo.candidates.size()) {
            logo.tried = 0; // none was a PNG, or none answered: the name alone for now
            logo.next = now + kRefreshSeconds;
        }
        gather();
        return;
    }
    for (auto &source : sources_) {
        if (source.url != url || !source.pending)
            continue;
        source.pending = false;
        source.answered = true;
        feed::Feed parsed;
        std::string why = error;
        if (ok && feed::parse(body, &parsed, &why)) {
            if (!logos_.count(url)) { // fetched by the next due()
                Logo &logo = logos_[url];
                // The feed names its logo: an address from the network, so
                // only one the feed's own site could serve (feed::logoAllowed).
                if (!parsed.logo.empty() && parsed.logo != url && feed::logoAllowed(url, parsed.logo))
                    logo.candidates.push_back(parsed.logo);
                if (const std::string site = siteOf(url); !site.empty())
                    for (const char *icon : {"/apple-touch-icon.png", "/favicon.ico"})
                        if (site + icon != parsed.logo)
                            logo.candidates.push_back(site + icon);
            }
            source.items = std::move(parsed.items);
            source.error.clear();
            source.next = now + kRefreshSeconds;
        } else {
            source.error = why.empty() ? "no answer" : why; // the stories already shown stay
            source.next = now + kRetrySeconds;
        }
    }
    gather();
}

std::string TickerSource::status() const
{
    bool waiting = false;
    for (const auto &source : sources_) {
        if (!source.error.empty())
            return "Could not fetch " + source.url + ": " + source.error;
        waiting = waiting || !source.answered;
    }
    return waiting ? "Fetching news..." : "The feed has no stories";
}

std::vector<std::string> wrapText(const std::string &text, int maxChars, int maxLines)
{
    std::vector<std::string> lines;
    if (maxChars <= 0 || maxLines <= 0)
        return lines;
    std::string line;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && text[i] == ' ')
            ++i;
        std::size_t end = text.find(' ', i);
        if (end == std::string::npos)
            end = text.size();
        std::string word = text.substr(i, end - i);
        i = end;
        if (word.empty())
            continue;
        while (textLength(word) > maxChars) { // a word longer than a line is cut
            if (!line.empty())
                lines.push_back(std::move(line));
            line.clear();
            lines.push_back(utf8Slice(word, 0, maxChars));
            word = word.substr(byteOfCodePoint(word, maxChars));
        }
        if (word.empty())
            continue;
        if (line.empty())
            line = word;
        else if (textLength(line) + 1 + textLength(word) <= maxChars)
            line += " " + word;
        else {
            lines.push_back(std::move(line));
            line = word;
        }
    }
    if (!line.empty())
        lines.push_back(std::move(line));
    if (static_cast<int>(lines.size()) > maxLines) {
        lines.resize(static_cast<std::size_t>(maxLines));
        std::string &last = lines.back();
        if (textLength(last) > maxChars - 3)
            last = utf8Slice(last, 0, std::max(0, maxChars - 3));
        while (!last.empty() && last.back() == ' ')
            last.pop_back();
        last += "...";
    }
    return lines;
}

std::string shortDate(const std::string &date)
{
    // RFC 822 (RSS): "Wed, 16 Dec 2026 18:05:00 +0100" -> "16 Dec 18:05"
    const auto comma = date.find(", ");
    if (comma != std::string::npos && comma <= 4) {
        const std::string rest = date.substr(comma + 2); // "16 Dec 2026 18:05:00 +0100"
        const auto s1 = rest.find(' '), s2 = rest.find(' ', s1 + 1), s3 = rest.find(' ', s2 + 1);
        if (s1 != std::string::npos && s2 != std::string::npos && s3 != std::string::npos &&
            rest.size() >= s3 + 6 && rest[s3 + 3] == ':')
            return rest.substr(0, s2) + " " + rest.substr(s3 + 1, 5);
    }
    // ISO 8601 (Atom): "2026-12-16T18:05:00+01:00" -> "16.12 18:05"
    if (date.size() >= 16 && date[4] == '-' && date[7] == '-' && (date[10] == 'T' || date[10] == ' ') &&
        date[13] == ':')
        return date.substr(8, 2) + "." + date.substr(5, 2) + " " + date.substr(11, 5);
    return date;
}

std::string utf8Slice(const std::string &text, int first, int count)
{
    if (count <= 0)
        return {};
    const std::size_t from = byteOfCodePoint(text, first);
    const std::size_t to = byteOfCodePoint(text, first + count);
    return from >= text.size() ? std::string() : text.substr(from, to - from);
}

} // namespace ww::ui
