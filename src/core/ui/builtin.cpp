#include "core/ui/builtin.h"

#include "core/ui/clock.h"
#include "core/ui/incidents.h"

#include <ctime>

namespace ww::ui {

namespace {
// The hundredths run until a little after zero.
bool counting(const BuiltinCell &cell)
{
    return cell.countdown && cell.countdownTarget - epochSeconds() > -0.5;
}
} // namespace

void renderBuiltin(DisplayList *out, const Rect &area, const BuiltinCell &cell, double seconds,
                   const FontMetrics &font, FontMeasure measure)
{
    if (cell.clock) {
        const double precise = epochSeconds();
        const std::time_t now = static_cast<std::time_t>(precise);
        renderClock(out, area, cell.clockTenths ? localClockTenths(precise) : localClock(now),
                    cell.clockTenths ? utcClockTenths(precise) : utcClock(now), utcOffsetMinutes(now), font);
    } else if (cell.countdown) {
        renderCountdown(out, area, cell.countdownTarget - epochSeconds(), cell.countdownWindow,
                        countdownTargetLabel(static_cast<std::time_t>(cell.countdownTarget)), font);
    } else if (cell.incidents) {
        renderIncidents(out, area, measure);
    } else if (cell.ticker) {
        renderTicker(out, area, cell.ticker->items(), cell.ticker->status(), seconds, measure);
    } else if (cell.globe) {
        renderGlobe(out, area, cell.globe->options(), cell.globe->pins(), seconds, measure);
    }
}

bool mayMove(const BuiltinCell &cell)
{
    return (cell.clock && cell.clockTenths) || counting(cell) || cell.ticker || cell.globe;
}

bool nextFrame(BuiltinCell *cell, const Rect &area, double seconds)
{
    const bool was = cell->moving;
    cell->moving = (cell->clock && cell->clockTenths) || counting(*cell) ||
                   (cell->ticker && tickerAnimating(area, cell->ticker->items().size(), seconds)) ||
                   (cell->globe && cell->globe->animating());
    return cell->moving || was;
}

} // namespace ww::ui
