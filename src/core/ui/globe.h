#pragma once

// The built-in globe (catalog command ["wonderwall:globe", OPTION...]): the
// Earth as seen from space (an orthographic projection), drawn as lines:
// coastlines, dimmer land borders and a faint grid of latitudes and
// longitudes. It turns slowly, or stands still over a place, and shows the
// pins of a pins.json file. Drawn by WonderWall itself, on every platform.
//
// Options, each one argument:
//   rotate=DEG     degrees a second it turns eastward; 0 stands still (default 6)
//   focus=LAT,LON  the place it faces; with rotate=0 it stays there
//                  (default 20,10: the northern half, Europe in the middle)
//   zoom=N         how close it is, 0.5 to 8; above 1 it overflows the cell (default 1)
//   pins=FILE      the pins (default pins.json); a relative path is next to the profile
//
// pins.json:
//   {"pins": [{"name": "Oslo", "lat": 59.91, "lon": 10.75,
//              "color": "red", "status": "alert"}]}
// name, color and status may be left out. color is a name (red, orange,
// yellow, green, cyan, blue, purple, pink, white, gray) or "#rrggbb";
// status is ok, warn or alert: without a color it picks one (green, amber,
// red), and an alert pin pulses harder. Pins on the far side are hidden.

#include "core/storage/profile_store.h"
#include "core/ui/display_list.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ww::ui {

struct GlobeOptions
{
    double rotate = 6;  // degrees a second, eastward
    double lat = 20;    // the place it faces (at time 0 when it turns)
    double lon = 10;
    double zoom = 1;
    std::string pins = "pins.json";
};

enum class PinStatus { None, Ok, Warn, Alert };

struct GlobePin
{
    std::string name;
    double lat = 0;
    double lon = 0;
    Color color{250, 204, 21};
    PinStatus status = PinStatus::None;
};

bool isGlobeCommand(const std::vector<std::string> &command);
// The options of a globe command; false, with the reason, for one it does
// not know or a value out of range.
bool globeOptions(const std::vector<std::string> &command, GlobeOptions *out, std::string *error = nullptr);
bool parsePins(std::string_view json, std::vector<GlobePin> *out, std::string *error = nullptr);

// The place in the middle of the globe `seconds` after the wall started.
void globeCenter(const GlobeOptions &options, double seconds, double *lat, double *lon);
// Where a place is drawn in `area`: false if it is on the far side.
bool globePoint(const Rect &area, const GlobeOptions &options, double seconds, double lat, double lon, Point *out);

void renderGlobe(DisplayList *out, const Rect &area, const GlobeOptions &options, const std::vector<GlobePin> &pins,
                 double seconds, FontMeasure measure);

// A globe cell: its options and its pins, read again when pins.json changes.
class GlobeSource
{
public:
    // `profileDir` ends with a slash (or is empty): where a relative pins file is.
    GlobeSource(const std::vector<std::string> &command, const std::string &profileDir);
    const GlobeOptions &options() const noexcept { return options_; }
    const std::vector<GlobePin> &pins() const noexcept { return pins_; }
    const std::string &pinsPath() const noexcept { return pinsPath_; }
    // Reads the pins file when it has changed; at most once a second. Returns
    // a line for the log when something changed (pins read, or why not).
    std::string refresh(FileSystem &fs, double seconds);
    // True while the picture moves (it turns, or pins pulse).
    bool animating() const noexcept { return options_.rotate != 0 || !pins_.empty(); }

private:
    GlobeOptions options_;
    std::string pinsPath_;
    std::vector<GlobePin> pins_;
    std::string content_;   // the pins file as last read
    bool read_ = false;     // read at least once
    double checked_ = -1e9; // when it was last read
};

namespace globe_data {
// tools/globe-data.sh: lines of (count, then lon, lat in hundredths of a degree).
extern const std::int16_t *const coast;
extern const std::size_t coastSize;
extern const std::int16_t *const borders;
extern const std::size_t bordersSize;
} // namespace globe_data

} // namespace ww::ui
