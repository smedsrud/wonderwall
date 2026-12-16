#pragma once

// The built-in clock app (catalog command ["wonderwall:clock"]): date, local
// time with its UTC offset, and Zulu time (UTC), drawn by WonderWall itself
// in the cell, so it is frameless on every platform. Digits are seven-segment
// shapes made of filled rectangles: they scale to any cell without a font.

#include "core/ui/display_list.h"

#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

namespace ww::ui {

struct ClockTime
{
    int year = 1970, month = 1, day = 1;
    int hour = 0, minute = 0, second = 0;
};

ClockTime localClock(std::time_t when);
ClockTime utcClock(std::time_t when);
// Local time minus UTC, in minutes (e.g. 60 for CET, 120 for CEST).
int utcOffsetMinutes(std::time_t when);
// "UTC+01:00", "UTC-03:30", "UTC".
std::string offsetLabel(int minutes);

// Which of the seven segments a character lights: bit 0 top, 1 top right,
// 2 bottom right, 3 bottom, 4 bottom left, 5 top left, 6 middle. '-' is the
// middle bar; other characters light nothing.
std::uint8_t segmentsFor(char c);

// Draw `text` (digits, '-', ':', '.', ' ') as segments with its top-left at
// (x, y), `height` pixels tall; returns the width used.
int drawSegments(DisplayList *out, int x, int y, int height, const std::string &text, Color color);
int segmentsWidth(int height, const std::string &text);

// The whole clock face filling `area`.
void renderClock(DisplayList *out, const Rect &area, const ClockTime &local, const ClockTime &utc,
                 int offsetMinutes, const FontMetrics &metrics = FontMetrics());

// True for the built-in clock's catalog command.
bool isClockCommand(const std::vector<std::string> &command);

} // namespace ww::ui
