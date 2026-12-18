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
    int tenth = -1; // 0 .. 9: the clock shows tenths of a second; -1: it does not
};

ClockTime localClock(std::time_t when);
ClockTime utcClock(std::time_t when);
// The same, to the tenth of a second (`when`: seconds since 1970).
ClockTime localClockTenths(double when);
ClockTime utcClockTenths(double when);
// Local time minus UTC, in minutes (e.g. 60 for CET, 120 for CEST).
int utcOffsetMinutes(std::time_t when);
// "UTC+01:00", "UTC-03:30", "UTC".
std::string offsetLabel(int minutes);

// Which of the seven segments a character lights: bit 0 top, 1 top right,
// 2 bottom right, 3 bottom, 4 bottom left, 5 top left, 6 middle. '-' is the
// middle bar; other characters light nothing.
std::uint8_t segmentsFor(char c);

// Draw `text` (digits, '-', ':', '.', ',', ' ') as segments with its top-left at
// (x, y), `height` pixels tall; returns the width used.
int drawSegments(DisplayList *out, int x, int y, int height, const std::string &text, Color color);
int segmentsWidth(int height, const std::string &text);

// The whole clock face filling `area`.
void renderClock(DisplayList *out, const Rect &area, const ClockTime &local, const ClockTime &utc,
                 int offsetMinutes, const FontMetrics &metrics = FontMetrics());

// True for the built-in clock's catalog command: ["wonderwall:clock"], or
// ["wonderwall:clock", "tenths"] for a clock that shows tenths of a second.
bool isClockCommand(const std::vector<std::string> &command);
bool clockShowsTenths(const std::vector<std::string> &command);

// The built-in countdown (catalog command ["wonderwall:countdown", TARGET]):
// hours, minutes, seconds and hundredths to TARGET, local time, as
// "2026-12-24 18:00", "24.12.2026 18:00" (seconds may follow), a date alone
// (its midnight) or a time alone (the next time the clock shows it).
bool isCountdownCommand(const std::vector<std::string> &command);
bool parseCountdownTarget(const std::string &text, std::time_t now, std::time_t *target, std::string *error = nullptr);
// "24.12.2026 18:00" (seconds only when not 0).
std::string countdownTargetLabel(std::time_t target);
// "12:04:09,37"; more than 99 hours shows all the hours. Never below zero.
std::string countdownText(double remainingSeconds);
// The digits go from white through yellow to red as the time runs out: white
// with `window` seconds or more left, yellow halfway, red at zero (the
// platform passes the time from when the cell started to the target, at most
// an hour).
Color countdownColor(double remainingSeconds, double window);
// Seconds since 1970, to the millisecond: what the countdown counts by.
double epochSeconds();

// The whole countdown face filling `area`: the digits, and under them what
// they count down to.
void renderCountdown(DisplayList *out, const Rect &area, double remainingSeconds, double window,
                     const std::string &targetLabel, const FontMetrics &metrics = FontMetrics());

} // namespace ww::ui
