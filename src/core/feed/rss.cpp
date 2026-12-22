#include "core/feed/rss.h"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <utility>

namespace ww::feed {

namespace {

void appendUtf8(std::string *out, std::uint32_t cp)
{
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
        cp = 0xFFFD;
    if (cp < 0x80) {
        out->push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

// Decodes &amp; &lt; &gt; &quot; &apos; &nbsp; &#NN; &#xHH; (others are kept as text).
std::string decodeEntities(std::string_view s)
{
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') {
            out.push_back(s[i]);
            continue;
        }
        // Looked for close by only: a feed of nothing but '&' must not make
        // every one of them search the rest of the text.
        const std::size_t length = s.substr(i, 11).find(';');
        if (length == std::string_view::npos) {
            out.push_back('&');
            continue;
        }
        const std::size_t end = i + length;
        const std::string_view name = s.substr(i + 1, length - 1);
        std::uint32_t cp = 0;
        bool ok = true;
        if (name == "amp") cp = '&';
        else if (name == "lt") cp = '<';
        else if (name == "gt") cp = '>';
        else if (name == "quot") cp = '"';
        else if (name == "apos") cp = '\'';
        else if (name == "nbsp") cp = ' ';
        else if (name.size() > 1 && name[0] == '#') {
            const bool hex = name[1] == 'x' || name[1] == 'X';
            std::size_t k = hex ? 2 : 1;
            if (k >= name.size())
                ok = false;
            for (; ok && k < name.size(); ++k) {
                const char c = name[k];
                int digit = -1;
                if (c >= '0' && c <= '9') digit = c - '0';
                else if (hex && c >= 'a' && c <= 'f') digit = c - 'a' + 10;
                else if (hex && c >= 'A' && c <= 'F') digit = c - 'A' + 10;
                if (digit < 0 || cp > 0x10FFFF) {
                    ok = false;
                    break;
                }
                cp = cp * (hex ? 16u : 10u) + static_cast<std::uint32_t>(digit);
            }
        } else {
            ok = false;
        }
        if (!ok) {
            out.push_back('&');
            continue;
        }
        appendUtf8(&out, cp);
        i = end;
    }
    return out;
}

// Text content of an element body: CDATA kept as is, tags removed, entities
// decoded outside CDATA. Feeds sometimes escape HTML inside the title
// ("&lt;b&gt;"), so tags are removed again after decoding.
std::string textOf(std::string_view body)
{
    std::string raw;
    for (std::size_t i = 0; i < body.size();) {
        if (body.compare(i, 9, "<![CDATA[") == 0) {
            const std::size_t end = body.find("]]>", i + 9);
            const std::size_t stop = end == std::string_view::npos ? body.size() : end;
            // CDATA is literal: escape & so the decoding below leaves it alone.
            for (char c : body.substr(i + 9, stop - i - 9)) {
                if (c == '&')
                    raw += "&amp;";
                else
                    raw.push_back(c);
            }
            i = end == std::string_view::npos ? body.size() : end + 3;
        } else if (body[i] == '<') {
            const std::size_t end = body.find('>', i);
            i = end == std::string_view::npos ? body.size() : end + 1;
            raw.push_back(' ');
        } else {
            raw.push_back(body[i++]);
        }
    }
    std::string decoded = decodeEntities(raw);
    std::string text;
    bool inTag = false, space = true;
    for (char c : decoded) {
        if (c == '<') {
            inTag = true;
            continue;
        }
        if (inTag) {
            inTag = c != '>';
            continue;
        }
        const bool white = c == ' ' || c == '\t' || c == '\n' || c == '\r';
        if (white) {
            if (!space)
                text.push_back(' ');
            space = true;
        } else {
            text.push_back(c);
            space = false;
        }
    }
    while (!text.empty() && text.back() == ' ')
        text.pop_back();
    return text;
}

// An element name matches `name` exactly, or with one of the prefixes feeds
// use for their own elements (atom:title, rss:item). Other prefixes are
// different elements: media:title is not the title.
bool sameName(std::string_view full, std::string_view name)
{
    if (full == name)
        return true;
    for (std::string_view prefix : {std::string_view("atom:"), std::string_view("rss:")}) {
        if (full.size() == prefix.size() + name.size() && full.substr(0, prefix.size()) == prefix &&
            full.substr(prefix.size()) == name)
            return true;
    }
    return false;
}

// Where the name at `k` ends. No name looked for is this long, so a long run
// without an end is not read again and again.
std::size_t nameEnd(std::string_view xml, std::size_t k)
{
    constexpr std::size_t kLongestName = 64;
    const std::size_t stop = std::min(xml.size(), k + kLongestName);
    while (k < stop && xml[k] != '<' && xml[k] != '>' && xml[k] != ' ' && xml[k] != '/' && xml[k] != '\t' && xml[k] != '\n' &&
           xml[k] != '\r')
        ++k;
    return k;
}

// Position just after the start tag of element `name` found in [from, limit);
// npos if none. `selfClosing` tells whether it was `<name/>`.
std::size_t findStart(std::string_view xml, std::string_view name, std::size_t from, std::size_t limit,
                      bool *selfClosing)
{
    xml = xml.substr(0, limit); // never read past it: the time stays in step with the size
    for (std::size_t i = xml.find('<', from); i != std::string_view::npos; i = xml.find('<', i + 1)) {
        const std::size_t k = nameEnd(xml, i + 1);
        if (!sameName(xml.substr(i + 1, k - i - 1), name))
            continue;
        const std::size_t close = xml.find('>', k);
        if (close == std::string_view::npos)
            return std::string_view::npos;
        if (selfClosing)
            *selfClosing = xml[close - 1] == '/';
        return close + 1;
    }
    return std::string_view::npos;
}

// Position of the end tag of `name` in [from, limit); npos if none.
std::size_t findEnd(std::string_view xml, std::string_view name, std::size_t from, std::size_t limit)
{
    xml = xml.substr(0, limit);
    for (std::size_t i = xml.find("</", from); i != std::string_view::npos; i = xml.find("</", i + 2)) {
        const std::size_t k = nameEnd(xml, i + 2);
        if (sameName(xml.substr(i + 2, k - i - 2), name))
            return i;
    }
    return std::string_view::npos;
}

// A wall shows a headline and a few lines: more is cut off (between two
// characters), so a feed cannot fill the memory with one endless title.
constexpr std::size_t kMaxText = 4096;

std::string shortened(std::string text)
{
    if (text.size() <= kMaxText)
        return text;
    std::size_t end = kMaxText;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
        --end;
    text.resize(end);
    text.shrink_to_fit();
    return text;
}

// Text of the first of `names` (in that order of preference) inside [from, to).
std::string field(std::string_view xml, std::size_t from, std::size_t to, std::initializer_list<std::string_view> names)
{
    for (std::string_view name : names) {
        bool empty = false;
        const std::size_t start = findStart(xml, name, from, to, &empty);
        if (start == std::string_view::npos || empty)
            continue;
        const std::size_t end = findEnd(xml, name, start, to);
        if (end == std::string_view::npos)
            continue;
        std::string text = textOf(xml.substr(start, end - start));
        if (!text.empty())
            return shortened(std::move(text));
    }
    return {};
}

} // namespace

bool parse(std::string_view xml, Feed *feed, std::string *error, std::size_t maxItems, std::size_t maxBytes)
{
    *feed = Feed();
    const auto fail = [&](const char *why) {
        if (error)
            *error = why;
        return false;
    };
    if (xml.size() > maxBytes)
        return fail("the feed is too large");
    const bool rss = xml.find("<rss") != std::string_view::npos || xml.find("RDF") != std::string_view::npos ||
                     xml.find("<channel") != std::string_view::npos;
    const bool atom = !rss && xml.find("<feed") != std::string_view::npos;
    if (!atom && !rss)
        return fail("not an RSS or Atom feed");
    const std::string_view itemName = atom ? "entry" : "item";

    bool ignored = false;
    const std::size_t firstItem = findStart(xml, itemName, 0, xml.size(), &ignored);
    const std::size_t headEnd = firstItem == std::string_view::npos ? xml.size() : firstItem;
    feed->title = field(xml, 0, headEnd, {"title"});
    if (atom) {
        feed->logo = field(xml, 0, headEnd, {"logo", "icon"});
    } else {
        bool unused = false;
        const std::size_t imageStart = findStart(xml, "image", 0, headEnd, &unused);
        const std::size_t imageEnd = imageStart == std::string_view::npos ? imageStart : findEnd(xml, "image", imageStart, xml.size());
        if (imageEnd != std::string_view::npos)
            feed->logo = field(xml, imageStart, imageEnd, {"url"});
    }
    if (feed->logo.rfind("https://", 0) != 0 && feed->logo.rfind("http://", 0) != 0 && feed->logo.rfind("file://", 0) != 0)
        feed->logo.clear(); // only an address WonderWall can fetch

    std::size_t pos = 0;
    while (feed->items.size() < maxItems) {
        bool selfClosing = false;
        const std::size_t bodyStart = findStart(xml, itemName, pos, xml.size(), &selfClosing);
        if (bodyStart == std::string_view::npos)
            break;
        if (selfClosing) {
            pos = bodyStart;
            continue;
        }
        const std::size_t bodyEnd = findEnd(xml, itemName, bodyStart, xml.size());
        if (bodyEnd == std::string_view::npos)
            break;
        Item item;
        item.title = field(xml, bodyStart, bodyEnd, {"title"});
        item.summary = atom ? field(xml, bodyStart, bodyEnd, {"summary", "content"})
                            : field(xml, bodyStart, bodyEnd, {"description", "content:encoded"});
        item.date = field(xml, bodyStart, bodyEnd, {"pubDate", "dc:date", "updated", "published"});
        item.source = feed->title;
        item.logo = feed->logo;
        if (!item.title.empty() || !item.summary.empty())
            feed->items.push_back(std::move(item));
        pos = bodyEnd + 1;
    }
    if (error)
        error->clear();
    return true;
}

std::string filePathOf(const std::string &url)
{
    if (url.rfind("file://", 0) != 0)
        return {};
    std::string path = url.substr(7);
    if (path.rfind("localhost/", 0) == 0)
        path = path.substr(9);
#ifdef _WIN32
    if (path.size() >= 3 && path[0] == '/' && path[2] == ':')
        path = path.substr(1); // /C:/x.xml -> C:/x.xml
#endif
    return path;
}

namespace {
std::string schemeOf(const std::string &url)
{
    const std::size_t end = url.find("://");
    if (end == std::string::npos || end == 0)
        return {};
    std::string scheme = url.substr(0, end);
    for (char &ch : scheme)
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
    return scheme;
}

// "www.nrk.no" from "https://user@WWW.nrk.no:443/x"; empty if there is none.
std::string hostOf(const std::string &url)
{
    const std::size_t start = url.find("://");
    if (start == std::string::npos)
        return {};
    std::string authority = url.substr(start + 3, url.find_first_of("/?#\\", start + 3) - (start + 3));
    if (const std::size_t at = authority.rfind('@'); at != std::string::npos)
        authority = authority.substr(at + 1);
    if (!authority.empty() && authority.front() == '[') // IPv6 literal: kept whole
        return authority.substr(0, authority.find(']') + 1);
    authority = authority.substr(0, authority.find(':'));
    while (!authority.empty() && authority.back() == '.')
        authority.pop_back();
    for (char &ch : authority)
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
    return authority;
}

// An address by number, in any of the ways a browser or curl reads one:
// 10.0.0.5, 167772165, 0x0a.0.0.5, [fd00::1]. No top domain begins with a digit.
bool isIpLiteral(const std::string &host)
{
    if (host.empty())
        return false;
    const std::size_t dot = host.rfind('.');
    const char first = host[dot == std::string::npos ? 0 : dot + 1 < host.size() ? dot + 1 : 0];
    return host.front() == '[' || (first >= '0' && first <= '9');
}

// A name that only means something on the wall's own network.
bool isLocalName(const std::string &host)
{
    const std::size_t dot = host.rfind('.');
    if (dot == std::string::npos)
        return true; // localhost, intranet
    const std::string top = host.substr(dot + 1);
    for (const char *local : {"localhost", "local", "internal", "intranet", "lan", "home", "corp", "private", "arpa"})
        if (top == local)
            return true;
    return false;
}

// The domain a site belongs to: "nrk.no" for "www.nrk.no", "bbc.co.uk" for
// "feeds.bbc.co.uk" (co, com, org, ... under a country code are taken as
// part of the suffix). An IP address is its own domain.
std::string domainOf(const std::string &host)
{
    if (isIpLiteral(host))
        return host;
    std::vector<std::string> labels;
    std::size_t start = 0;
    while (start <= host.size()) {
        const std::size_t dot = host.find('.', start);
        labels.push_back(host.substr(start, dot == std::string::npos ? std::string::npos : dot - start));
        if (dot == std::string::npos)
            break;
        start = dot + 1;
    }
    std::size_t keep = 2;
    if (labels.size() >= 3 && labels.back().size() == 2) {
        const std::string &second = labels[labels.size() - 2];
        for (const char *suffix : {"co", "com", "net", "org", "gov", "edu", "ac", "ne", "or", "go", "mil", "gob", "nic"})
            if (second == suffix)
                keep = 3;
    }
    if (labels.size() <= keep)
        return host;
    std::string domain;
    for (std::size_t i = labels.size() - keep; i < labels.size(); ++i)
        domain += (domain.empty() ? "" : ".") + labels[i];
    return domain;
}
} // namespace

bool logoAllowed(const std::string &feedUrl, const std::string &logo)
{
    if (logo.empty() || logo.size() > 2048)
        return false;
    for (const char ch : logo)
        if (static_cast<unsigned char>(ch) <= 0x20 || ch == 0x7f || ch == '\\') // a '\\' ends the host for some, not for others
            return false;
    const std::string feedScheme = schemeOf(feedUrl);
    const std::string logoScheme = schemeOf(logo);
    if (feedScheme == "file") // a local feed, chosen by the administrator
        return logoScheme == "file" || logoScheme == "https";
    if (logoScheme != "https" && !(logoScheme == "http" && feedScheme == "http"))
        return false;
    if (feedScheme != "https" && feedScheme != "http")
        return false;
    const std::string feedHost = hostOf(feedUrl);
    const std::string logoHost = hostOf(logo);
    if (feedHost.empty() || logoHost.empty())
        return false;
    if (logoHost == feedHost)
        return true;
    if (isIpLiteral(feedHost) || isIpLiteral(logoHost))
        return false;
    const std::string domain = domainOf(feedHost);
    return logoHost == domain ||
           (logoHost.size() > domain.size() &&
            logoHost.compare(logoHost.size() - domain.size(), domain.size(), domain) == 0 &&
            logoHost[logoHost.size() - domain.size() - 1] == '.');
}

bool redirectAllowed(const std::string &keepTo, const std::string &from, const std::string &to)
{
    const std::string scheme = schemeOf(to), before = schemeOf(from);
    if (to.size() > 4096 || (scheme != "https" && !(scheme == "http" && before == "http")))
        return false;
    for (const char ch : to)
        if (static_cast<unsigned char>(ch) <= 0x20 || ch == 0x7f || ch == '\\')
            return false;
    if (!keepTo.empty())
        return logoAllowed(keepTo, to);
    const std::string host = hostOf(to);
    if (host.empty())
        return false;
    return host == hostOf(from) || (!isIpLiteral(host) && !isLocalName(host));
}

} // namespace ww::feed
