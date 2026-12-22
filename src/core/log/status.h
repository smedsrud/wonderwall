#pragma once

// The lines of the status file that are the same on every platform (what
// `--control` and the tests read); the platform adds its own between them.

#include "core/image/image.h"
#include "core/layout/layout_model.h"
#include "core/storage/profile_store.h"
#include "core/ui/ticker.h"

#include <string>

namespace ww {

// Text that goes between quotes on one line.
std::string quoteFree(std::string text);

// profile, settings (`settingsLine`), scramble and scrambled cells.
std::string statusHead(ProfileSource source, const std::string &problem, const std::string &settingsLine,
                       bool scrambled, image::StoyStyle look, const LayoutModel &layout);

// A news cell: how many stories, and what it says while there are none.
std::string statusTicker(int cellId, const ui::TickerSource &ticker);

} // namespace ww
