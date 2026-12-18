#pragma once

// What changed between two profiles or two app catalogs, as short log lines
// ("cell 2: app web-1 -> news", "catalog web-1: command ... -> ..."), so the
// log says what an edit of profile.json or settings.json (by hand, Admin
// View or `config`) did.

#include "core/profile/profile.h"
#include "core/settings/settings.h"

#include <string>
#include <vector>

namespace ww {

std::vector<std::string> describeProfileChanges(const Profile &before, const Profile &after);
std::vector<std::string> describeSettingsChanges(const Settings &before, const Settings &after);

} // namespace ww
