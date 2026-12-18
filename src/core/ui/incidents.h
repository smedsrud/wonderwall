#pragma once

// The built-in "days without incidents" sign (catalog command
// ["wonderwall:incidents"]): a sign with an empty box for the number, and
// over the box a yellow sticky note with a hand-written 0. A joke: it never
// counts. Drawn by WonderWall itself, so it is frameless on every platform.

#include "core/ui/display_list.h"

#include <string>
#include <vector>

namespace ww::ui {

bool isIncidentsCommand(const std::vector<std::string> &command);

// The whole sign filling `area`: the box with its note beside the words in a
// wide cell, above them in a tall one.
void renderIncidents(DisplayList *out, const Rect &area, FontMeasure measure);

} // namespace ww::ui
