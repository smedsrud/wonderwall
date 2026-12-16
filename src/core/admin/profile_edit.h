#pragma once

// Profile edits shared by Admin View (buttons) and the command line
// (`wonderwall config ...`), so both behave exactly the same. Every
// function is transactional: on failure the profile is unchanged and
// `error` says why, in words an operator can act on.

#include "core/profile/profile.h"
#include "core/settings/settings.h"

#include <string>
#include <vector>

namespace ww::edit {

// Split cell `cell` in two: Horizontal gives two side-by-side cells,
// Vertical two stacked cells. The new half has no app; its ID goes to `added`.
bool split(Profile *profile, int cell, Orientation orientation, int *added, std::string *error);

// The neighbour that shares the whole right (dx=1), bottom (dy=1), left
// (dx=-1) or top (dy=-1) edge of `cell`, or 0.
int neighbour(const Profile &profile, int cell, int dx, int dy);

// Merge `cell` with `other` (they must share a whole edge). The merged cell
// keeps the lower ID; the app of `cell` wins, else the app of `other`.
bool merge(Profile *profile, int cell, int other, int *kept, std::string *error);

// Delete `cell` and its app: a neighbour sharing a whole side (left, above,
// right or below, in that order) grows over it; its ID goes to `grown`.
bool removeCell(Profile *profile, int cell, int *grown, std::string *error);

// A new row below (or column right of) `cell`: empty cells, IDs in `added`.
bool addRow(Profile *profile, int cell, std::vector<int> *added, std::string *error);
bool addColumn(Profile *profile, int cell, std::vector<int> *added, std::string *error);

// Relative sizes of all rows or all columns, e.g. {1, 2} (the second twice
// as big as the first).
bool setSizes(Profile *profile, bool rows, const std::vector<double> &weights, std::string *error);

// Run catalog app `appId` in `cell`; an empty ID removes the app.
bool setApp(Profile *profile, const Settings &settings, int cell, const std::string &appId,
            std::string *error);

// What Save writes: catalog apps by ID only, validated, and refused when two
// cells share one browser profile (the second browser would quit at once and
// restart forever).
bool prepareSave(const Profile &profile, const Settings &settings, Profile *out, std::string *error);

} // namespace ww::edit
