#include "core/ui/globe.h"

#include "core/json/json.h"

#include <algorithm>
#include <cmath>

namespace ww::ui {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kRad = kPi / 180;

constexpr Color kSpace{10, 12, 16};
constexpr Color kOcean{12, 30, 52};
constexpr Color kRim{70, 120, 170};
constexpr Color kGrid{28, 52, 80};
constexpr Color kBorder{52, 104, 98};
constexpr Color kCoast{110, 214, 176};
constexpr Color kLabel{226, 232, 240};
constexpr Color kLabelShadow{6, 10, 16};

struct Vec
{
    double x, y, z;
};

// A place as a unit vector: x towards 0,0, y towards 0,90E, z to the North Pole.
Vec unit(double lat, double lon)
{
    const double a = lat * kRad, b = lon * kRad;
    return {std::cos(a) * std::cos(b), std::cos(a) * std::sin(b), std::sin(a)};
}

// The globe's lines as unit vectors, made once: a line is a run of points.
struct Lines
{
    std::vector<Vec> points;
    std::vector<std::size_t> starts; // where each line begins in points; one past the last at the end
};

Lines unpack(const std::int16_t *data, std::size_t size)
{
    Lines lines;
    for (std::size_t i = 0; i < size;) {
        const std::size_t n = static_cast<std::size_t>(data[i++]);
        lines.starts.push_back(lines.points.size());
        for (std::size_t k = 0; k < n && i + 1 < size; ++k, i += 2)
            lines.points.push_back(unit(data[i + 1] / 100.0, data[i] / 100.0));
    }
    lines.starts.push_back(lines.points.size());
    return lines;
}

// Parallels every 30 degrees (and the equator), meridians every 30, as lines.
Lines grid()
{
    Lines lines;
    for (int lat = -60; lat <= 60; lat += 30) {
        lines.starts.push_back(lines.points.size());
        for (int lon = -180; lon <= 180; lon += 3)
            lines.points.push_back(unit(lat, lon));
    }
    for (int lon = -180; lon < 180; lon += 30) {
        lines.starts.push_back(lines.points.size());
        for (int lat = -84; lat <= 84; lat += 3)
            lines.points.push_back(unit(lat, lon));
    }
    lines.starts.push_back(lines.points.size());
    return lines;
}

const Lines &coastLines()
{
    static const Lines lines = unpack(globe_data::coast, globe_data::coastSize);
    return lines;
}

const Lines &borderLines()
{
    static const Lines lines = unpack(globe_data::borders, globe_data::bordersSize);
    return lines;
}

const Lines &gridLines()
{
    static const Lines lines = grid();
    return lines;
}

// Turns the Earth so the place in the middle faces the viewer, and puts it
// on the screen: depth > 0 is the near side.
struct View
{
    double sinLon, cosLon, sinLat, cosLat;
    double cx, cy, radius;

    View(const Rect &area, const GlobeOptions &options, double seconds)
    {
        double lat = 0, lon = 0;
        globeCenter(options, seconds, &lat, &lon);
        sinLon = std::sin(lon * kRad);
        cosLon = std::cos(lon * kRad);
        sinLat = std::sin(lat * kRad);
        cosLat = std::cos(lat * kRad);
        cx = area.x + area.width / 2.0;
        cy = area.y + area.height / 2.0;
        radius = std::min(area.width, area.height) * 0.45 * options.zoom;
    }

    // x right, y up, z towards the viewer; all on the unit sphere.
    Vec turn(const Vec &p) const
    {
        const double x = p.x * cosLon + p.y * sinLon, y = -p.x * sinLon + p.y * cosLon;
        return {y, -x * sinLat + p.z * cosLat, x * cosLat + p.z * sinLat};
    }

    Point screen(const Vec &v) const
    {
        return {static_cast<int>(std::lround(cx + v.x * radius)), static_cast<int>(std::lround(cy - v.y * radius))};
    }
};

// Where the line from a (near side) to b (far side) goes over the rim.
Vec rim(const Vec &a, const Vec &b)
{
    const double t = a.z / (a.z - b.z);
    Vec p{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, 0};
    const double n = std::sqrt(p.x * p.x + p.y * p.y);
    if (n > 0) {
        p.x /= n;
        p.y /= n;
    }
    return p;
}

// The near-side parts of every line; a line that goes over the rim ends on it.
void drawLines(DisplayList *out, const View &view, const Lines &lines, Color color, int thickness)
{
    std::vector<Point> run;
    const auto flush = [&] {
        if (run.size() >= 2)
            out->lines(std::move(run), color, thickness);
        run.clear();
    };
    for (std::size_t l = 0; l + 1 < lines.starts.size(); ++l) {
        Vec prev{};
        bool prevNear = false;
        for (std::size_t i = lines.starts[l]; i < lines.starts[l + 1]; ++i) {
            const Vec v = view.turn(lines.points[i]);
            const bool near = v.z > 0;
            if (i > lines.starts[l] && near != prevNear)
                run.push_back(view.screen(near ? rim(v, prev) : rim(prev, v)));
            if (!near && prevNear)
                flush();
            if (near) {
                const Point p = view.screen(v);
                if (run.empty() || !(run.back() == p))
                    run.push_back(p);
            }
            prev = v;
            prevNear = near;
        }
        flush();
    }
}

std::vector<Point> circle(double cx, double cy, double r, int steps)
{
    std::vector<Point> points;
    points.reserve(static_cast<std::size_t>(steps));
    for (int i = 0; i < steps; ++i) {
        const double a = 2 * kPi * i / steps;
        points.push_back({static_cast<int>(std::lround(cx + r * std::cos(a))),
                          static_cast<int>(std::lround(cy + r * std::sin(a)))});
    }
    return points;
}

Color mix(Color a, Color b, double t) // t = 0: a, 1: b
{
    const auto m = [t](std::uint8_t x, std::uint8_t y) {
        return static_cast<std::uint8_t>(std::lround(x + (y - x) * std::clamp(t, 0.0, 1.0)));
    };
    return {m(a.r, b.r), m(a.g, b.g), m(a.b, b.b)};
}

bool number(const std::string &text, double *out)
{
    json::Value v;
    if (text.empty() || !json::parse(text, &v) || !v.isNumber())
        return false;
    *out = v.asNumber();
    return true;
}

bool fail(std::string *error, std::string message)
{
    if (error)
        *error = std::move(message);
    return false;
}

bool colorByName(const std::string &name, Color *out)
{
    static const struct { const char *name; Color color; } named[] = {
        {"red", {239, 68, 68}},     {"orange", {249, 115, 22}}, {"yellow", {250, 204, 21}},
        {"green", {74, 222, 128}},  {"cyan", {34, 211, 238}},   {"blue", {96, 165, 250}},
        {"purple", {192, 132, 252}}, {"pink", {244, 114, 182}}, {"white", {241, 245, 249}},
        {"gray", {148, 163, 184}},  {"grey", {148, 163, 184}},
    };
    for (const auto &n : named)
        if (name == n.name) {
            *out = n.color;
            return true;
        }
    if (name.size() != 7 || name[0] != '#')
        return false;
    int rgb[3];
    for (int i = 0; i < 3; ++i) {
        int value = 0;
        for (int k = 1 + 2 * i; k < 3 + 2 * i; ++k) {
            const char c = name[static_cast<std::size_t>(k)];
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0)
                return false;
            value = value * 16 + d;
        }
        rgb[i] = value;
    }
    *out = {static_cast<std::uint8_t>(rgb[0]), static_cast<std::uint8_t>(rgb[1]), static_cast<std::uint8_t>(rgb[2])};
    return true;
}

// A pin: a dot with a dark edge, and a ring that grows out of it and fades
// into the sea; an alert pin's ring is faster, wider and thicker.
void drawPin(DisplayList *out, const Point &at, const GlobePin &pin, double r, double seconds, double phaseOffset)
{
    const double period = pin.status == PinStatus::Alert ? 1.0 : pin.status == PinStatus::Warn ? 1.8 : 3.0;
    const double reach = pin.status == PinStatus::Alert ? 4.0 : 2.6;
    const double phase = std::fmod(seconds / period + phaseOffset, 1.0);
    const int ring = std::max(1, static_cast<int>(r / (pin.status == PinStatus::Alert ? 2.5 : 4)));
    const double rr = r * (1 + (reach - 1) * phase);
    std::vector<Point> pulse = circle(at.x, at.y, rr, 32);
    pulse.push_back(pulse.front());
    out->lines(std::move(pulse), mix(pin.color, kOcean, phase), ring);
    out->shape(circle(at.x, at.y, r + std::max(1.0, r / 4), 20), kSpace);
    out->shape(circle(at.x, at.y, r, 20), pin.color);
}
} // namespace

bool isGlobeCommand(const std::vector<std::string> &command)
{
    return !command.empty() && command[0] == "wonderwall:globe";
}

bool globeOptions(const std::vector<std::string> &command, GlobeOptions *out, std::string *error)
{
    GlobeOptions o;
    for (std::size_t i = 1; i < command.size(); ++i) {
        const std::string &arg = command[i];
        const std::size_t eq = arg.find('=');
        const std::string key = arg.substr(0, eq), value = eq == std::string::npos ? std::string() : arg.substr(eq + 1);
        if (eq == std::string::npos)
            return fail(error, "'" + arg + "': the globe's options are rotate=, focus=, zoom= and pins=.");
        if (key == "rotate") {
            if (!number(value, &o.rotate) || std::fabs(o.rotate) > 360)
                return fail(error, "rotate= takes degrees a second, from -360 to 360 (0 stands still).");
        } else if (key == "focus") {
            const std::size_t comma = value.find(',');
            if (comma == std::string::npos || !number(value.substr(0, comma), &o.lat) ||
                !number(value.substr(comma + 1), &o.lon) || std::fabs(o.lat) > 90 || std::fabs(o.lon) > 180)
                return fail(error, "focus= takes latitude,longitude in degrees, such as focus=59.91,10.75.");
        } else if (key == "zoom") {
            if (!number(value, &o.zoom) || o.zoom < 0.5 || o.zoom > 8)
                return fail(error, "zoom= takes a number from 0.5 to 8.");
        } else if (key == "pins") {
            if (value.empty())
                return fail(error, "pins= takes a file name.");
            o.pins = value;
        } else {
            return fail(error, "'" + key + "': the globe's options are rotate=, focus=, zoom= and pins=.");
        }
    }
    if (out)
        *out = o;
    return true;
}

bool parsePins(std::string_view text, std::vector<GlobePin> *out, std::string *error)
{
    json::Value root;
    std::string why;
    if (!json::parse(text, &root, &why))
        return fail(error, "not JSON: " + why);
    const json::Value *list = root.isObject() ? root.find("pins") : nullptr;
    if (!list || !list->isArray())
        return fail(error, "it needs {\"pins\": [...]}");
    std::vector<GlobePin> pins;
    for (std::size_t i = 0; i < list->asArray().size(); ++i) {
        const json::Value &p = list->asArray()[i];
        const std::string where = "pin " + std::to_string(i + 1);
        if (!p.isObject())
            return fail(error, where + " is not an object");
        GlobePin pin;
        const json::Value *lat = p.find("lat"), *lon = p.find("lon");
        if (!lat || !lon || !lat->isNumber() || !lon->isNumber() || std::fabs(lat->asNumber()) > 90 ||
            std::fabs(lon->asNumber()) > 180)
            return fail(error, where + " needs \"lat\" (-90 to 90) and \"lon\" (-180 to 180)");
        pin.lat = lat->asNumber();
        pin.lon = lon->asNumber();
        if (const json::Value *name = p.find("name")) {
            if (!name->isString())
                return fail(error, where + ": \"name\" is not text");
            pin.name = name->asString();
        }
        if (const json::Value *status = p.find("status")) {
            const std::string s = status->isString() ? status->asString() : std::string();
            if (s == "ok")
                pin.status = PinStatus::Ok, pin.color = {74, 222, 128};
            else if (s == "warn")
                pin.status = PinStatus::Warn, pin.color = {251, 191, 36};
            else if (s == "alert")
                pin.status = PinStatus::Alert, pin.color = {239, 68, 68};
            else
                return fail(error, where + ": \"status\" is ok, warn or alert");
        }
        if (const json::Value *color = p.find("color"))
            if (!color->isString() || !colorByName(color->asString(), &pin.color))
                return fail(error, where + ": \"color\" is a name (red, green, ...) or \"#rrggbb\"");
        pins.push_back(std::move(pin));
    }
    if (out)
        *out = std::move(pins);
    return true;
}

void globeCenter(const GlobeOptions &options, double seconds, double *lat, double *lon)
{
    *lat = options.lat;
    // Turning eastward, the place facing the viewer moves west.
    double l = std::fmod(options.lon - options.rotate * seconds, 360.0);
    if (l > 180)
        l -= 360;
    if (l < -180)
        l += 360;
    *lon = l;
}

bool globePoint(const Rect &area, const GlobeOptions &options, double seconds, double lat, double lon, Point *out)
{
    const View view(area, options, seconds);
    const Vec v = view.turn(unit(lat, lon));
    if (v.z <= 0)
        return false;
    *out = view.screen(v);
    return true;
}

void renderGlobe(DisplayList *out, const Rect &area, const GlobeOptions &options, const std::vector<GlobePin> &pins,
                 double seconds, FontMeasure measure)
{
    out->fill(area, kSpace);
    const View view(area, options, seconds);
    if (view.radius < 8)
        return; // too small for a globe
    out->clip(area);
    const int steps = std::clamp(static_cast<int>(view.radius / 3), 48, 360);
    out->shape(circle(view.cx, view.cy, view.radius, steps), kOcean);
    // Lines, pins and names are as big as the cell makes them, whatever the zoom.
    const double unzoomed = view.radius / options.zoom;
    const int line = std::max(1, static_cast<int>(std::lround(unzoomed / 300)));
    drawLines(out, view, gridLines(), kGrid, 1);
    drawLines(out, view, borderLines(), kBorder, 1);
    drawLines(out, view, coastLines(), kCoast, line);
    std::vector<Point> edge = circle(view.cx, view.cy, view.radius, steps);
    edge.push_back(edge.front());
    out->lines(std::move(edge), kRim, std::max(2, line + 1));

    // Pins, then their names over everything.
    const double r = std::clamp(unzoomed / 70, 3.0, 14.0);
    const int size = std::clamp(static_cast<int>(unzoomed / 16), 11, 36);
    const FontMetrics m = measure(size);
    struct Label { Point at; const std::string *name; };
    std::vector<Label> labels;
    for (std::size_t i = 0; i < pins.size(); ++i) {
        const Vec v = view.turn(unit(pins[i].lat, pins[i].lon));
        if (v.z <= 0.05)
            continue; // on the far side, or just at the rim
        const Point at = view.screen(v);
        drawPin(out, at, pins[i], r, seconds, i * 0.37); // each pin on its own beat
        if (!pins[i].name.empty() && unzoomed >= 60)
            labels.push_back({at, &pins[i].name});
    }
    for (const Label &l : labels) {
        const int x = l.at.x + static_cast<int>(r * 1.8), y = l.at.y - m.lineHeight / 2;
        out->text(x + 1, y + 1, kLabelShadow, *l.name, size);
        out->text(x, y, kLabel, *l.name, size);
    }
    out->endClip();
}

GlobeSource::GlobeSource(const std::vector<std::string> &command, const std::string &profileDir)
{
    globeOptions(command, &options_); // a bad option: the defaults (the editor refuses one)
    const std::string &p = options_.pins;
    const bool absolute = p[0] == '/' || p[0] == '\\' || (p.size() > 2 && p[1] == ':');
    pinsPath_ = absolute ? p : profileDir + p;
}

std::string GlobeSource::refresh(FileSystem &fs, double seconds)
{
    if (read_ && seconds - checked_ < 0.9) // a caller once a second may be a little early
        return {};
    checked_ = seconds;
    std::string content, why;
    const bool there = fs.read(pinsPath_, &content, &why);
    if (!there)
        content.clear();
    if (read_ && content == content_)
        return {};
    const bool first = !read_;
    read_ = true;
    content_ = content;
    if (!there) {
        const bool had = !pins_.empty();
        pins_.clear();
        return first || !had ? std::string() : "globe: " + pinsPath_ + " is gone; no pins";
    }
    std::vector<GlobePin> pins;
    if (!parsePins(content, &pins, &why))
        return "globe: " + pinsPath_ + " cannot be used (" + why + "); keeping the pins shown";
    pins_ = std::move(pins);
    return "globe: " + std::to_string(pins_.size()) + " pin(s) from " + pinsPath_;
}

} // namespace ww::ui
