#include "core/admin/admin_view.h"

#include "core/admin/profile_edit.h"
#include "core/image/image.h"
#include "core/layout/fit.h"
#include "core/version.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <set>
#include <utility>

namespace ww {

namespace {
constexpr int kMargin = 16;
constexpr int kGap = 8;
// The shapes a cell can be given at once (the buttons under the cell's own).
constexpr std::pair<const char *, double> kShapes[] = {{"16:9", 16.0 / 9}, {"4:3", 4.0 / 3}, {"1:1", 1.0}, {"1:2", 0.5}};
constexpr int kDividerTolerance = 6;
constexpr int kMinTrackPixels = 24;
constexpr int kEditFrame = 4; // the source editor's orange edge, thicker than a selection
constexpr int kSnapPixels = 8; // a dragged grid line this close to a snap point jumps to it

// A dashed edge drawn inside `r`: short fills along each side.
void dashedFrame(ui::DisplayList *out, const Rect &r, ui::Color color, int t)
{
    constexpr int dash = 6, gap = 4;
    for (int x = r.x; x < r.x + r.width; x += dash + gap) {
        const int w = std::min(dash, r.x + r.width - x);
        out->fill({x, r.y, w, t}, color);
        out->fill({x, r.y + r.height - t, w, t}, color);
    }
    for (int y = r.y; y < r.y + r.height; y += dash + gap) {
        const int h = std::min(dash, r.y + r.height - y);
        out->fill({r.x, y, t, h}, color);
        out->fill({r.x + r.width - t, y, t, h}, color);
    }
}

bool contains(const Rect &r, int x, int y)
{
    return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
}

std::string fit(const std::string &text, int width, const ui::FontMetrics &m)
{
    const int maxChars = std::max(0, width / std::max(1, m.charWidth));
    if (ui::textLength(text) <= maxChars)
        return text;
    // Cut on a code-point boundary and mark the cut.
    std::string out;
    int chars = 0;
    for (std::size_t i = 0; i < text.size() && chars < maxChars - 1; ++i) {
        out.push_back(text[i]);
        if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80)
            ++chars;
        while (i + 1 < text.size() && (static_cast<unsigned char>(text[i + 1]) & 0xC0) == 0x80)
            out.push_back(text[++i]);
    }
    return maxChars > 0 ? out + "~" : std::string();
}

bool continuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

std::size_t nextPoint(const std::string &s, std::size_t i)
{
    if (i >= s.size())
        return s.size();
    ++i;
    while (i < s.size() && continuation(s[i]))
        ++i;
    return i;
}

std::size_t prevPoint(const std::string &s, std::size_t i)
{
    if (i == 0)
        return 0;
    --i;
    while (i > 0 && continuation(s[i]))
        --i;
    return i;
}

int pointsBefore(const std::string &s, std::size_t end) { return ui::textLength(s.substr(0, std::min(end, s.size()))); }

std::size_t offsetOfPoint(const std::string &s, int n)
{
    std::size_t i = 0;
    while (n-- > 0 && i < s.size())
        i = nextPoint(s, i);
    return i;
}

// First character shown in a text field `visible` characters wide, so the
// caret stays in view.
int fieldStart(int caretChars, int visible) { return caretChars < visible ? 0 : caretChars - visible + 1; }

std::string trim(const std::string &s)
{
    const auto a = s.find_first_not_of(" \t");
    if (a == std::string::npos)
        return {};
    return s.substr(a, s.find_last_not_of(" \t") - a + 1);
}

std::size_t maxChars(AdminView::Field field)
{
    switch (field) {
    case AdminView::Field::Name: return 200;
    case AdminView::Field::Group: return 64;
    case AdminView::Field::Address: break;
    }
    return 2000;
}

constexpr AdminView::Field kFields[] = {AdminView::Field::Name, AdminView::Field::Address, AdminView::Field::Group};

const char *addressLabel(SourceKind kind)
{
    switch (kind) {
    case SourceKind::Web: return "Address (https://...)";
    case SourceKind::Feed: return "Feed address (https://...; several: separated by spaces)";
    case SourceKind::Program: return "Program (its path, or its name if it is on the PATH)";
    case SourceKind::Countdown: return "Counts down to (2026-12-24 18:00, 24.12.2026 18:00 or 18:00)";
    case SourceKind::Globe: return "Options (rotate=6 focus=LAT,LON zoom=1 pins=pins.json; all may be left out)";
    case SourceKind::Applet: return "Applet: its folder in apps/, then options for the page as key=value";
    case SourceKind::Clock: return "Nothing to set: the clock is built in";
    case SourceKind::Incidents: break;
    }
    return "Nothing to set: the sign is built in";
}
}

AdminView::AdminView(Profile profile, Settings settings, Rect screen, ui::FontMetrics metrics)
    : working_(std::move(profile)), settings_(std::move(settings)), screen_(screen), metrics_(metrics)
{
    savedJson_ = working_.toJson();
    setScreen(screen);
    if (!working_.layout.cells().empty())
        selected_ = working_.layout.cells().front().id;
    if (const auto groups = settings_.groups(); !groups.empty())
        tab_ = groups.front();
    followApp();
}

void AdminView::setScreen(Rect screen)
{
    screen_ = screen;
    const int panelWidth = std::clamp(screen.width / 4, 300, 440);
    const int barHeight = metrics_.lineHeight * 2 + kGap * 2;
    panel_ = {screen.x + screen.width - panelWidth, screen.y, panelWidth, screen.height - barHeight};
    bar_ = {screen.x, screen.y + screen.height - barHeight, screen.width, barHeight};
    // The preview keeps the screen's aspect ratio, so it shows the real layout.
    const int availW = screen.width - panelWidth - 2 * kMargin;
    const int availH = screen.height - barHeight - 2 * kMargin;
    int w = availW, h = screen.height > 0 ? availW * screen.height / std::max(1, screen.width) : availH;
    if (h > availH) {
        h = availH;
        w = availH * screen.width / std::max(1, screen.height);
    }
    preview_ = {screen.x + kMargin + (availW - w) / 2, screen.y + kMargin + (availH - h) / 2, w, h};
    // The source editor floats in the middle of the preview, narrower than
    // it and as high as it needs, so it reads as a window of its own.
    const int lh = metrics_.lineHeight, fh = lh + 12;
    const int wanted = 2 * kMargin + lh + kGap + 4 * (lh + 4 + fh + kGap) + 3 * lh + kGap + fh;
    const int roomW = std::max(0, panel_.x - screen.x - 4 * kMargin);
    const int roomH = std::max(0, screen.height - bar_.height - 4 * kMargin);
    const int ew = std::min(roomW, std::max(64 * metrics_.charWidth, availW * 2 / 3));
    const int eh = std::min(roomH, wanted);
    const int ex = std::clamp(preview_.x + (preview_.width - ew) / 2, screen.x + 2 * kMargin,
                              std::max(screen.x + 2 * kMargin, panel_.x - 2 * kMargin - ew));
    const int ey = std::clamp(preview_.y + (preview_.height - eh) / 2, screen.y + 2 * kMargin,
                              std::max(screen.y + 2 * kMargin, bar_.y - 2 * kMargin - eh));
    editor_ = {ex, ey, ew, eh};
}

void AdminView::offerLayout(const LayoutModel &layout, std::string why)
{
    const auto &have = working_.layout;
    if (layout.rows() != have.rows() || layout.columns() != have.columns() || layout.cells().size() != have.cells().size())
        return;
    for (std::size_t i = 0; i < layout.cells().size(); ++i) {
        const LayoutCell &a = layout.cells()[i], &b = have.cells()[i];
        if (a.id != b.id || a.row != b.row || a.column != b.column || a.rowSpan != b.rowSpan || a.columnSpan != b.columnSpan)
            return;
    }
    if (!working_.layout.setRowWeights(layout.rowWeights()) || !working_.layout.setColumnWeights(layout.columnWeights()))
        return;
    message_ = std::move(why);
}

std::optional<AdminView::Wish> AdminView::wishFor(int cellId) const
{
    Wish wish;
    if (const auto video = videoShapes_.find(cellId); video != videoShapes_.end()) {
        wish.aspectMin = wish.aspectMax = video->second;
    } else if (const AppSpec *app = working_.appForCell(cellId); app && app->aspectMax > 0 && app->problem.empty()) {
        wish.aspectMin = app->aspectMin;
        wish.aspectMax = app->aspectMax;
    } else {
        return std::nullopt;
    }
    // The preview is small: a pixel there is more than the wall's 3 %.
    const Rect r = previewCellRect(cellId);
    const double tolerance = fitting::VideoFit::kTolerance + 0.02;
    wish.met = r.height > 0 && fitting::mismatch(r, wish.aspectMin) > -tolerance &&
               fitting::mismatch(r, wish.aspectMax) < tolerance;
    const Adaptation level = working_.layout.adaptation();
    wish.active = level == Adaptation::ShapeShifter || (level == Adaptation::Adaptive && wish.aspectMin == wish.aspectMax);
    return wish;
}

std::string AdminView::sourceTag(const CatalogApp &app) const
{
    switch (sourceKind(app.command)) {
    case SourceKind::Web: return "web";
    case SourceKind::Applet: {
        const AppletInfo *applet = foundApplet(app.command.size() > 1 ? app.command[1] : std::string());
        const bool stream = applet && applet->networkFromOptions && app.command.size() > 2 &&
                            std::any_of(app.command.begin() + 2, app.command.end(),
                                        [](const std::string &w) { return w.rfind("src=", 0) == 0; });
        return stream ? "stream" : "applet";
    }
    default: return {};
    }
}

Rect AdminView::sourceStrip() const
{
    // Two lines of text and the Done button, in the editor's middle.
    const int sh = 2 * kMargin + 2 * metrics_.lineHeight + 4 + kGap + metrics_.lineHeight + 12;
    return {editor_.x, editor_.y + std::max(0, (editor_.height - sh) / 2), editor_.width, sh};
}

bool AdminView::draftNeedsApproval() const
{
    if (!src_.open || !src_.chosen || src_.draft.kind != SourceKind::Applet)
        return false;
    const AppletInfo *applet = foundApplet(src_.draft.address);
    if (!applet || !applet->problem.empty())
        return false;
    const CatalogApp *entry = src_.originalId.empty() ? nullptr : settings_.find(src_.originalId);
    return !entry || entry->sha256 != applet->sha256;
}

bool AdminView::sourceDirty() const
{
    if (!src_.open || !src_.chosen)
        return false;
    if (src_.originalId.empty() || src_.draft != src_.original)
        return true;
    // An applet whose folder changed: Save source approves the new version.
    const CatalogApp *entry = settings_.find(src_.originalId);
    const AppletInfo *applet = src_.draft.kind == SourceKind::Applet ? foundApplet(src_.draft.address) : nullptr;
    return entry && applet && applet->problem.empty() && applet->sha256 != entry->sha256;
}

void AdminView::setApplets(std::vector<AppletInfo> applets)
{
    applets_ = std::move(applets);
}

std::shared_ptr<feed::Fetcher> AdminView::fetcher(double now)
{
    std::string src;
    std::vector<std::string> hosts;
    if (editingSource() && src_.draft.kind == SourceKind::Applet) {
        const AppletInfo *applet = foundApplet(src_.draft.address);
        std::vector<std::string> command;
        std::string unused;
        if (applet && applet->problem.empty() && applet->networkFromOptions &&
            sourceCommand(settings_, src_.draft.kind, "stream-test", src_.draft.address, nullptr, "", &command, &unused)) {
            for (std::size_t i = 2; i < command.size(); ++i)
                if (command[i].rfind("src=", 0) == 0)
                    src = command[i].substr(4);
            hosts = appletHosts(command);
        }
    }
    std::string lowered = src;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lowered.find(".m3u8") == std::string::npos) { // only playlists: a video file is not fetched whole
        streamCheck_.reset();
        streamKey_.clear();
        return nullptr;
    }
    if (streamCheck_ && streamCheck_->src() == src && streamCheck_->allowed() == hosts)
        return streamCheck_;
    std::string key = src;
    for (const auto &host : hosts)
        key += "\n" + host;
    if (key != streamKey_) { // changed: wait until it stands still (no fetch per key press)
        streamKey_ = key;
        streamKeySince_ = now;
        streamCheck_.reset();
        return nullptr;
    }
    if (now - streamKeySince_ < 1.0)
        return nullptr;
    streamCheck_ = std::make_shared<hls::StreamCheck>(src, hosts);
    return streamCheck_;
}

const AppletInfo *AdminView::foundApplet(const std::string &address) const
{
    const std::string folder = trim(address).substr(0, trim(address).find_first_of(" \t"));
    for (const auto &applet : applets_)
        if (applet.folder == folder)
            return &applet;
    return nullptr;
}

Rect AdminView::rowRect(int row) const
{
    const int lh = metrics_.lineHeight, fh = lh + 12;
    const int top = editor_.y + kMargin + lh + kGap;
    return {editor_.x + kMargin, top + row * (lh + 4 + fh + kGap) + lh + 4, editor_.width - 2 * kMargin, fh};
}

Rect AdminView::fieldRect(Field field) const
{
    if (!src_.open || !src_.chosen)
        return {};
    return rowRect(field == Field::Name ? 0 : field == Field::Address ? 2 : 3); // row 1: the type
}

std::string *AdminView::focusedText()
{
    if (!src_.open || !src_.chosen)
        return nullptr;
    SourceDraft &d = src_.draft;
    switch (src_.field) {
    case Field::Name: return &d.name;
    case Field::Group: return &d.group;
    case Field::Address: break;
    }
    return !sourceHasAddress(d.kind) ? nullptr : &d.address;
}

void AdminView::chooseNothing()
{
    src_.chosen = false;
    src_.originalId.clear();
    src_.baseId.clear();
    src_.draft = src_.original = {};
    src_.confirm.clear();
    src_.confirmDelete = false;
}

void AdminView::openSource(const std::string &id)
{
    src_.confirm.clear();
    src_.confirmDelete = false;
    src_.chosen = true;
    src_.draft = {};
    const CatalogApp *app = id.empty() ? nullptr : settings_.find(id);
    src_.originalId = src_.baseId = app ? app->id : std::string();
    if (app)
        src_.draft = {app->name, sourceAddress(app->command), app->group, sourceKind(app->command)};
    src_.original = src_.draft;
    src_.field = app ? (!sourceHasAddress(src_.draft.kind) ? Field::Name : Field::Address) : Field::Name;
    const std::string *text = focusedText();
    src_.caret = text ? text->size() : 0;
}

bool AdminView::leaveDraft(const std::string &button)
{
    if (!sourceDirty() || src_.confirm == button)
        return true;
    src_.confirm = button;
    message_ = "Unsaved changes to this source. Press again to throw them away, or Save source.";
    return false;
}

void AdminView::clickField(Field field, int x)
{
    if (field == Field::Address && !sourceHasAddress(src_.draft.kind))
        return;
    const bool wasFocused = src_.field == field;
    const Rect box = fieldRect(field);
    const int visible = std::max(1, (box.width - 16) / std::max(1, metrics_.charWidth));
    const std::string *before = focusedText();
    const int start = wasFocused && before ? fieldStart(pointsBefore(*before, src_.caret), visible) : 0;
    src_.field = field;
    const std::string &text = *focusedText();
    const int column = (x - box.x - 8 + metrics_.charWidth / 2) / std::max(1, metrics_.charWidth);
    src_.caret = offsetOfPoint(text, std::clamp(start + std::max(0, column), 0, ui::textLength(text)));
}

bool AdminView::dirty() const
{
    return working_.toJson() != savedJson_;
}

Rect AdminView::previewCellRect(int cellId) const
{
    return working_.layout.cellRect(cellId, preview_);
}

int AdminView::cellAt(int x, int y) const
{
    const auto rects = working_.layout.cellRects(preview_);
    const auto &cells = working_.layout.cells();
    for (std::size_t i = 0; i < cells.size(); ++i) {
        if (contains(rects[i], x, y))
            return cells[i].id;
    }
    return 0;
}

const LayoutCell *AdminView::neighbour(int dx, int dy) const
{
    return working_.layout.findCell(edit::neighbour(working_, selected_, dx, dy));
}

std::vector<AdminView::Button> AdminView::buttons() const
{
    if (awaitingConfirmation()) {
        const int w = std::min(screen_.width - 40, 520), h = metrics_.lineHeight + 16;
        const int x = screen_.x + (screen_.width - w) / 2, y = screen_.y + screen_.height / 2 + metrics_.lineHeight;
        const int half = (w - 12) / 2;
        if (pin_)
            return {{"gate-back", pinScrambled_ ? "Keep scrambled" : "Close", {x, y, w, h}, true}};
        return {{"gate-open", "Open Admin View", {x, y, half, h}, true},
                {"gate-back", "Keep scrambled", {x + half + 12, y, half, h}, true, true}};
    }
    std::vector<Button> list;
    const int x = panel_.x + kMargin;
    const int fullW = panel_.width - 2 * kMargin;
    const int halfW = (fullW - kGap) / 2;
    const int h = metrics_.lineHeight + 12;
    int y = panel_.y + kMargin + metrics_.lineHeight * 3 + kGap; // below title and cell header
    const LayoutCell *sel = working_.layout.findCell(selected_);
    const bool have = sel != nullptr;
    const bool canGrowColumns = working_.layout.columns() < LayoutModel::maxTracks();
    const bool canGrowRows = working_.layout.rows() < LayoutModel::maxTracks();

    const auto pair = [&](Button a, Button b) {
        a.rect = {x, y, halfW, h};
        b.rect = {x + halfW + kGap, y, halfW, h};
        list.push_back(std::move(a));
        list.push_back(std::move(b));
        y += h + kGap;
    };
    const bool editing = src_.open;
    const AppSpec *current = have ? working_.appForCell(selected_) : nullptr;

    // Three parts, top to bottom: the cell (its place in the grid and its
    // shape), what runs in it (Application, with Edit sources), and the
    // wall (borders, its level) just above Quit and Save.
    pair({"split-h", "Split |", {}, have && (sel->columnSpan > 1 || canGrowColumns)},
         {"split-v", "Split -", {}, have && (sel->rowSpan > 1 || canGrowRows)});
    pair({"merge-right", "Merge right", {}, neighbour(1, 0) != nullptr},
         {"merge-down", "Merge down", {}, neighbour(0, 1) != nullptr});
    pair({"insert-column", "+ Column", {}, have && canGrowColumns},
         {"insert-row", "+ Row", {}, have && canGrowRows});
    const std::string look = have ? sel->scramble : std::string();
    pair({"delete-cell", "Delete cell", {}, have && working_.layout.cells().size() > 1},
         {"scramble", "Scramble: " + (look.empty() ? std::string("off") : look), {}, have, !look.empty()});
    {
        // The cell gets a shape at once, on every level of the wall. Lit
        // when it has it; off when the cells around it would get too small.
        const int quarterW = (fullW - 3 * kGap) / 4;
        int sx = x;
        for (const auto &[name, shape] : kShapes) {
            bool fits = false, possible = false;
            if (have) {
                fits = std::abs(fitting::mismatch(working_.layout.cellRect(selected_, screen_), shape)) < 0.005;
                LayoutModel trial = working_.layout;
                possible = !fits && fitting::fitCell(&trial, selected_, screen_, shape);
            }
            list.push_back({std::string("shape:") + name, name, {sx, y, quarterW, h}, fits || possible, fits});
            sx += quarterW + kGap;
        }
        y += h + kGap;
    }
    list.push_back({"restart", "Restart cell", {x, y, fullW, h}, have && current != nullptr && !editing});
    y += h + kGap;

    y += metrics_.lineHeight + kGap; // "Application" heading, with Edit sources at its right
    if (settings_.allowCatalogEdit) {
        const std::string label = editing ? "Done" : "Edit sources";
        const int w = ui::textLength(label) * metrics_.charWidth + 8;
        list.push_back({"sources", label, {x + fullW - w, y - metrics_.lineHeight - 4, w, metrics_.lineHeight}, true,
                        editing});
    }
    // One tab per catalog group (none when there is only one), in rows that
    // wrap; the list below shows the apps of the chosen tab.
    const auto groups = settings_.groups();
    if (groups.size() > 1) {
        int tx = x;
        for (const auto &group : groups) {
            const std::string label = group.empty() ? "Other" : group;
            const int w = std::min(fullW, ui::textLength(label) * metrics_.charWidth + 20);
            if (tx > x && tx + w > x + fullW) {
                tx = x;
                y += h + 4;
            }
            list.push_back({"tab:" + group, label, {tx, y, w, h}, true, group == tab_});
            tx += w + 4;
        }
        y += h + kGap;
    }
    // The apps of the open tab, in the space between the tabs and the wall.
    // When they do not all fit, the list scrolls a row at a time (mouse
    // wheel or trackpad over it) and a bar at its right shows where.
    struct Entry
    {
        std::string id, label;
        bool active;
    };
    // Editing sources: the list chooses the source to edit, "(none)" makes a new one.
    std::vector<Entry> entries{editing ? Entry{"src-new", "+ New source", src_.chosen && src_.originalId.empty()}
                                       : Entry{"app:", "(none)", have && !current}};
    for (const auto &app : settings_.apps)
        if (groups.size() <= 1 || app.group == tab_)
            entries.push_back({"app:" + app.id, app.name.empty() ? app.id : app.name,
                               editing ? src_.chosen && src_.originalId == app.id : current && current->appId == app.id});
    if (!editing && current && current->appId.empty())
        entries.push_back({"app-custom", "custom: " + (current->command.empty() ? std::string("?") : current->command.front()),
                           true});
    const int bottom = panel_.y + panel_.height - kMargin - h;
    const int quitY = bottom - h - metrics_.lineHeight - 12;
    const int wallY = quitY - kGap - h;
    const int wallHeading = wallY - metrics_.lineHeight - 4;
    const int rowH = h + 4;
    const int total = static_cast<int>(entries.size());
    const int visible = std::clamp((wallHeading - kGap - y + 4) / rowH, 1, std::max(1, total));
    const int first = std::clamp(appScroll_, 0, std::max(0, total - visible));
    const int listW = total > visible ? fullW - 10 : fullW;
    list_ = {{x, y, fullW, visible * rowH - 4}, first, visible, total};
    for (int i = first; i < first + visible && i < total; ++i)
        list.push_back({entries[i].id, entries[i].label, {x, y + (i - first) * rowH, listW, h}, have || editing,
                        entries[i].active});
    y = std::max(wallY, y + visible * rowH - 4 + kGap + metrics_.lineHeight + 4);

    // The wall: how it looks and how far it fits itself ("Wall" heading).
    const bool borders = working_.layout.borders();
    pair({"borders", borders ? "[x] Borders" : "[ ] Borders", {}, true, borders},
         {"wall", adaptationLabel(working_.layout.adaptation()), {}, true, false});

    // Save / Discard / Close sit at the bottom of the panel; Quit above them,
    // with the version line in between.
    list.push_back({"quit", confirmQuit_ ? "Really quit WonderWall?" : "Quit WonderWall",
                    {x, quitY, fullW, h}, true, confirmQuit_});

    const int thirdW = (fullW - 2 * kGap) / 3;
    const bool canSave = dirty() || restartPending_;
    list.push_back({"save", "Save", {x, bottom, thirdW, h}, canSave, canSave});
    list.push_back({"discard", "Discard", {x + thirdW + kGap, bottom, thirdW, h}, dirty()});
    list.push_back({"close", "Close", {x + 2 * (thirdW + kGap), bottom, thirdW, h}, true});

    if (editing && src_.chosen) { // the editor's own buttons, at its bottom
        const int bw = (editor_.width - 2 * kMargin - 4 * kGap) / 5;
        const int by = editor_.y + editor_.height - kMargin - h;
        int bx = editor_.x + kMargin;
        const bool isNew = src_.originalId.empty();
        const auto add = [&](std::string id, std::string label, bool enabled, bool active = false) {
            list.push_back({std::move(id), std::move(label), {bx, by, bw, h}, enabled, active});
            bx += bw + kGap;
        };
        const bool changed = sourceDirty();
        { // the type: chosen for a new source, shown for one that exists
            const Rect row = rowRect(1);
            list.push_back({"src-kind", std::string("Type: ") + sourceKindName(src_.draft.kind) +
                                            (isNew ? "  (click to change)" : ""),
                            {row.x, row.y, std::min(row.width, 34 * metrics_.charWidth + 16), row.height}, isNew});
        }
        // An applet that is not approved (or changed since): the next step is to approve it.
        const bool approve = draftNeedsApproval();
        add("src-save", approve ? (isNew ? "Approve new source" : "Approve") : isNew ? "Save new source" : "Save source",
            changed || approve, changed || approve);
        add("src-copy", "Copy as new", !isNew && settings_.apps.size() < 256);
        add("src-delete", src_.confirmDelete ? "Really delete?" : isNew ? "Drop new" : "Delete", true, src_.confirmDelete);
        add("src-discard", "Undo changes", changed && !isNew);
        add("src-close", "Done", true);
    } else if (editing) { // nothing chosen: the strip, with Done
        const Rect strip = sourceStrip();
        list.push_back({"src-done", "Done", {strip.x + kMargin, strip.y + strip.height - kMargin - h,
                                              std::min(strip.width - 2 * kMargin, 12 * metrics_.charWidth + 16), h},
                        true, true});
    }
    return list;
}

void AdminView::select(int cellId)
{
    if (working_.layout.findCell(cellId)) {
        selected_ = cellId;
        confirmClose_ = false;
        followApp();
    }
}

void AdminView::followApp()
{
    if (src_.open)
        return; // the tabs are browsing the catalog

    const auto groups = settings_.groups();
    const AppSpec *app = working_.appForCell(selected_);
    const CatalogApp *entry = app && !app->appId.empty() ? settings_.find(app->appId) : nullptr;
    if (entry)
        tab_ = entry->group;
    else if (std::find(groups.begin(), groups.end(), tab_) == groups.end())
        tab_ = groups.empty() ? std::string() : groups.front();
    showCurrentApp();
}

void AdminView::showCurrentApp()
{
    appScroll_ = 0;
    const std::string id = [&] {
        const AppSpec *app = working_.appForCell(selected_);
        return app ? (app->appId.empty() ? std::string("app-custom") : "app:" + app->appId) : std::string("app:");
    }();
    for (int pass = 0; pass < 2; ++pass) { // lay out, then scroll to the row of the cell's app
        bool shown = false;
        for (const auto &button : buttons())
            shown = shown || button.id == id;
        if (shown)
            return;
        int row = 0, found = -1; // its row: "(none)" first, then the tab's apps in catalog order
        const auto groups = settings_.groups();
        for (const auto &app : settings_.apps)
            if (groups.size() <= 1 || app.group == tab_) {
                ++row;
                if ("app:" + app.id == id)
                    found = row;
            }
        if (id == "app-custom")
            found = row + 1; // last
        if (found < 0)
            return; // not in this tab: its top
        appScroll_ = std::max(0, found - list_.visible + 1);
    }
}



void AdminView::moveSelection(int dx, int dy)
{
    const Rect r = previewCellRect(selected_);
    // A point just outside the selected cell, in the middle of that side.
    const int x = dx < 0 ? r.x - 2 : dx > 0 ? r.x + r.width + 1 : r.x + r.width / 2;
    const int y = dy < 0 ? r.y - 2 : dy > 0 ? r.y + r.height + 1 : r.y + r.height / 2;
    if (const int id = cellAt(x, y))
        select(id);
}

AdminView::Cursor AdminView::cursorAt(int x, int y) const
{
    Drag drag;
    if (drag_.active)
        drag = drag_;
    else if (!hitDivider(x, y, &drag))
        return Cursor::Arrow;
    return drag.columns ? Cursor::ResizeColumns : Cursor::ResizeRows;
}

bool AdminView::hitDivider(int x, int y, Drag *drag) const
{
    if (!contains(preview_, x, y))
        return false;
    // The cell at a row and column of the grid. By the grid, not by pixels:
    // with borders, the pixels at a line are the gap between the cells.
    const auto cellIn = [&](int row, int column) -> const LayoutCell * {
        for (const LayoutCell &c : working_.layout.cells())
            if (row >= c.row && row < c.row + c.rowSpan && column >= c.column && column < c.column + c.columnSpan)
                return &c;
        return nullptr;
    };
    // The track (row or column) a coordinate is in: the last edge at or before it.
    const auto trackAt = [](const std::vector<int> &edges, int v) {
        int track = 0;
        for (std::size_t k = 1; k + 1 < edges.size(); ++k)
            if (v >= edges[k])
                track = static_cast<int>(k);
        return track;
    };
    const auto xs = working_.layout.columnEdges(preview_);
    const auto ys = working_.layout.rowEdges(preview_);
    for (std::size_t i = 1; i + 1 < xs.size(); ++i) {
        if (std::abs(x - xs[i]) > kDividerTolerance)
            continue;
        // Only where the line is visible: the cell left of it must end there.
        const LayoutCell *cell = cellIn(trackAt(ys, y), static_cast<int>(i) - 1);
        if (cell && cell->column + cell->columnSpan == static_cast<int>(i)) {
            *drag = {true, true, static_cast<int>(i), -1, {}};
            return true;
        }
    }
    for (std::size_t i = 1; i + 1 < ys.size(); ++i) {
        if (std::abs(y - ys[i]) > kDividerTolerance)
            continue;
        const LayoutCell *cell = cellIn(static_cast<int>(i) - 1, trackAt(xs, x));
        if (cell && cell->row + cell->rowSpan == static_cast<int>(i)) {
            *drag = {true, false, static_cast<int>(i), -1, {}};
            return true;
        }
    }
    return false;
}

void AdminView::dragTo(int x, int y, bool free)
{
    const auto edges = drag_.columns ? working_.layout.columnEdges(preview_)
                                     : working_.layout.rowEdges(preview_);
    const auto i = static_cast<std::size_t>(drag_.edge);
    if (drag_.edge < 1 || i + 1 >= edges.size()) {
        drag_.active = false; // the line no longer exists (layout changed mid-drag)
        return;
    }
    const int lo = edges[i - 1] + kMinTrackPixels;
    const int hi = edges[i + 1] - kMinTrackPixels;
    if (lo >= hi)
        return;
    int pos = std::clamp(drag_.columns ? x : y, lo, hi);
    drag_.snapped = -1;
    drag_.why.clear();
    if (!free) {
        // Snap points near the pointer: simple parts of the screen, and where
        // a cell beside the line would be 16:9 (the line moves only that one
        // edge of it, so its other side stays put).
        struct Target
        {
            double at;
            std::string why;
        };
        std::vector<Target> targets;
        const double from = edges.front(), length = edges.back() - edges.front();
        for (const auto &[n, d] : {std::pair{1, 2}, {1, 3}, {2, 3}, {1, 4}, {3, 4}})
            targets.push_back({from + length * n / d, std::to_string(n) + "/" + std::to_string(d)});
        const auto rects = working_.layout.cellRects(preview_);
        const auto &cells = working_.layout.cells();
        for (std::size_t c = 0; c < cells.size(); ++c) {
            const LayoutCell &cell = cells[c];
            const Rect &r = rects[c];
            const int start = drag_.columns ? cell.column : cell.row;
            const int end = start + (drag_.columns ? cell.columnSpan : cell.rowSpan);
            const double size = drag_.columns ? r.width : r.height;
            const double want = drag_.columns ? r.height * fitting::kVideo : r.width / fitting::kVideo;
            const std::string why = "Cell " + std::to_string(cell.id) + " 16:9";
            if (end == drag_.edge)
                targets.push_back({edges[i] + want - size, why}); // the cell before the line
            else if (start == drag_.edge)
                targets.push_back({edges[i] - (want - size), why}); // the cell after it
        }
        double best = kSnapPixels + 1;
        for (const auto &target : targets) {
            const int at = static_cast<int>(std::lround(target.at));
            const int raw = drag_.columns ? x : y;
            if (at < lo || at > hi || std::abs(at - raw) >= best)
                continue;
            best = std::abs(at - raw);
            pos = at;
            drag_.snapped = at;
            drag_.why = target.why;
        }
    }
    const double first = pos - edges[i - 1];
    const double second = edges[i + 1] - pos;
    if (drag_.columns)
        working_.layout.resizeColumnDivider(drag_.edge - 1, first, second);
    else
        working_.layout.resizeRowDivider(drag_.edge - 1, first, second);
}

void AdminView::layoutChanged(const std::string &what)
{
    message_ = what;
    confirmClose_ = false;
    drag_.active = false; // a drag never survives a layout change
}

void AdminView::requireConfirmation(std::string question)
{
    gate_ = std::move(question);
}

void AdminView::requirePin(AdminPin *pin, bool scrambled)
{
    pin_ = pin;
    pinScrambled_ = scrambled;
    pinTyped_.clear();
    pinFirst_.clear();
    pinNote_.clear();
}

std::string AdminView::pinQuestion() const
{
    switch (pin_->state()) {
    case AdminPin::State::Set: return "Type the PIN to open Admin View (Esc closes)";
    case AdminPin::State::NotChosen:
        return pinFirst_.empty() ? "Choose a PIN for Admin View: four digits" : "Type the new PIN once more";
    case AdminPin::State::Broken: break;
    }
    return "admin.pin cannot be read. In a terminal: wonderwall config pin reset";
}

void AdminView::pinComplete()
{
    const std::string typed = std::move(pinTyped_);
    pinTyped_.clear();
    const auto now = AdminPin::Clock::now();
    const AdminPin::State state = pin_->state();
    if (state == AdminPin::State::Broken)
        return;
    if (state == AdminPin::State::NotChosen) {
        if (pinFirst_.empty()) {
            pinFirst_ = typed;
            pinNote_.clear();
            return;
        }
        const bool same = pinFirst_ == typed;
        pinFirst_.clear();
        std::string error;
        if (!same) {
            pinNote_ = "They were not the same. Choose again.";
            return;
        }
        if (!pin_->choose(typed, &error)) {
            pinNote_ = "The PIN could not be saved: " + error;
            return;
        }
        message_ = "The PIN is saved. F10 asks for it from now on.";
    } else if (!pin_->check(typed, now)) {
        const int wait = pin_->wait(now);
        pinNote_ = wait > 0 ? "Wrong PIN. Wait " + std::to_string(wait) + " seconds before the next try." : "Wrong PIN.";
        return;
    } else if (pinScrambled_) {
        message_ = "Scramble is off while Admin View is open; it comes back when you close it.";
    }
    pin_ = nullptr;
    pinNote_.clear();
}

AdminView::Action AdminView::handlePin(const ui::InputEvent &event)
{
    using Kind = ui::InputEvent::Kind;
    if (event.kind == Kind::MouseDown) {
        for (const auto &button : buttons())
            if (contains(button.rect, event.x, event.y))
                return press(button);
    } else if (event.kind == Kind::KeyDown) {
        if (event.key == ui::Key::Escape || event.key == ui::Key::F10)
            return press(buttons().back());
        if (event.key == ui::Key::Backspace && !pinTyped_.empty())
            pinTyped_.pop_back();
    } else if (event.kind == Kind::Text && event.text.size() == 1 && event.text[0] >= '0' && event.text[0] <= '9') {
        // One key at a time: a PIN is typed, not pasted.
        if (const int wait = pin_->wait(AdminPin::Clock::now()); wait > 0) {
            pinTyped_.clear();
            pinNote_ = "Wait " + std::to_string(wait) + " seconds before the next try.";
            return {};
        }
        pinTyped_ += event.text;
        if (pinTyped_.size() == AdminPin::kDigits)
            pinComplete();
    }
    return {};
}

AdminView::Action AdminView::press(const Button &button)
{
    Action action;
    if (!button.enabled)
        return action;
    if (button.id == "gate-open") {
        gate_.clear();
        message_ = "Scramble is off while Admin View is open; it comes back when you close it.";
        return action;
    }
    if (button.id == "gate-back") {
        action.kind = Action::Kind::Close;
        return action;
    }
    if (button.id == "quit") {
        if (confirmQuit_) {
            action.kind = Action::Kind::Quit;
            message_ = "Quitting...";
        } else {
            confirmQuit_ = true;
            message_ = "Quit stops WonderWall and every app in its cells. Press it again to quit.";
        }
        return action;
    }
    confirmQuit_ = false; // any other button: no longer about to quit
    if (button.id == "sources") {
        if (src_.open) {
            if (!leaveDraft(button.id))
                return action;
            src_ = SourceEditor{};
            message_ = "Done editing sources.";
            followApp();
        } else {
            src_.open = true;
            const AppSpec *app = working_.appForCell(selected_);
            if (app && settings_.find(app->appId))
                openSource(app->appId);
            message_ = "Choose a source in the list to edit it, or + New source. Use the tabs for other groups.";
            std::string fresh; // applets in apps/ that no source runs yet
            for (const auto &applet : applets_) {
                bool listed = false;
                for (const auto &entry : settings_.apps)
                    listed = listed || (sourceKind(entry.command) == SourceKind::Applet && entry.command[1] == applet.folder);
                if (!listed)
                    fresh += (fresh.empty() ? "" : ", ") + applet.folder;
            }
            if (!fresh.empty())
                message_ = "New in apps/: " + fresh + ". To approve one: + New source, Type: Applet, its folder.";
        }
        return action;
    }
    if (src_.open && (button.id.rfind("src", 0) == 0 || button.id.rfind("app:", 0) == 0))
        return pressSource(button);
    if (button.id != "src-delete")
        src_.confirmDelete = false;
    std::string error;
    const int sel = selected_;
    if (button.id == "split-h" || button.id == "split-v") {
        if (edit::split(&working_, sel, button.id == "split-h" ? Orientation::Horizontal : Orientation::Vertical,
                        nullptr, &error))
            layoutChanged("Cell " + std::to_string(sel) + " split.");
        else
            message_ = error;
    } else if (button.id.rfind("shape:", 0) == 0) {
        const std::string name = button.id.substr(6);
        double shape = 0;
        for (const auto &[n, s] : kShapes)
            if (name == n)
                shape = s;
        if (button.active)
            message_ = "Cell " + std::to_string(sel) + " is " + name + " already.";
        else if (shape > 0 && fitting::fitCell(&working_.layout, sel, screen_, shape))
            layoutChanged("Cell " + std::to_string(sel) + " is " + name + " now.");
        else
            message_ = "Cell " + std::to_string(sel) + " cannot be " + name + ": the cells around it would get too small.";
    } else if (button.id == "merge-right" || button.id == "merge-down") {
        const int other = edit::neighbour(working_, sel, button.id == "merge-right" ? 1 : 0,
                                          button.id == "merge-down" ? 1 : 0);
        int kept = 0;
        if (other && edit::merge(&working_, sel, other, &kept, &error)) {
            selected_ = kept;
            layoutChanged("Cells merged.");
        } else if (other) {
            message_ = error;
        }
    } else if (button.id == "delete-cell") {
        int grown = 0;
        if (edit::removeCell(&working_, sel, &grown, &error)) {
            selected_ = grown;
            layoutChanged("Cell " + std::to_string(sel) + " deleted; cell " + std::to_string(grown) + " took its place.");
        } else {
            message_ = error;
        }
    } else if (button.id == "scramble") {
        // off -> static -> v1 .. v4 -> off; Save shows it on the wall.
        std::vector<std::string> looks{""}; // off, then the looks this build has
        for (int n = 0; n <= image::kMaxStoyLook; ++n)
            looks.push_back(image::stoyStyleName(static_cast<image::StoyStyle>(n)));
        const LayoutCell *cell = working_.layout.findCell(sel);
        std::size_t next = 0;
        for (std::size_t i = 0; cell && i < looks.size(); ++i)
            if (cell->scramble == looks[i])
                next = (i + 1) % looks.size();
        working_.layout.setScramble(sel, looks[next], &error);
        layoutChanged(next == 0 ? "Cell " + std::to_string(sel) + " is not scrambled."
                                : "Cell " + std::to_string(sel) + " is scrambled with " + looks[next] + " (Save to show it).");
    } else if (button.id == "wall") {
        const Adaptation now = working_.layout.adaptation();
        const Adaptation next = now == Adaptation::Brick      ? Adaptation::Adaptive
                                : now == Adaptation::Adaptive ? Adaptation::ShapeShifter
                                                              : Adaptation::Brick;
        working_.layout.setAdaptation(next);
        layoutChanged(std::string(adaptationLabel(next)) + ": " +
                      (next == Adaptation::Brick      ? "the lines stay where you put them."
                       : next == Adaptation::Adaptive ? "the wall fits videos, and applets that want one shape."
                                                      : "the wall fits every wish: videos, then applets' shapes, then their ranges."));
    } else if (button.id == "borders") {
        working_.layout.setBorders(!working_.layout.borders());
        layoutChanged(working_.layout.borders() ? "Borders between the cells: on." : "Borders between the cells: off.");
    } else if (button.id == "insert-column" || button.id == "insert-row") {
        const LayoutCell cell = *working_.layout.findCell(sel);
        const bool column = button.id == "insert-column";
        std::vector<int> added;
        const bool ok = column ? edit::addColumn(&working_, sel, &added, &error)
                               : edit::addRow(&working_, sel, &added, &error);
        if (ok) {
            // Select the new cell right beside (or below) the selected one.
            for (int id : added) {
                const LayoutCell *fresh = working_.layout.findCell(id);
                if (fresh && (column ? fresh->row == cell.row : fresh->column == cell.column)) {
                    selected_ = id;
                    break;
                }
            }
            std::string list;
            for (int id : added)
                list += (list.empty() ? "" : ", ") + std::to_string(id);
            layoutChanged(std::string(column ? "Column added right of" : "Row added below") + " cell " +
                          std::to_string(sel) + ": new " + (added.size() == 1 ? "cell " : "cells ") + list +
                          ".");
        } else {
            message_ = error;
        }
    } else if (button.id.rfind("tab:", 0) == 0) {
        tab_ = button.id.substr(4);
        appScroll_ = 0;
    } else if (button.id.rfind("app:", 0) == 0) {
        const std::string appId = button.id.substr(4);
        if (edit::setApp(&working_, settings_, sel, appId, &error))
            layoutChanged(appId.empty() ? "Cell " + std::to_string(sel) + " has no app."
                                        : "Cell " + std::to_string(sel) + " will run " + button.label + ".");
        else
            message_ = error;
    } else if (button.id == "restart") {
        action.kind = Action::Kind::RestartCell;
        action.cell = sel;
        message_ = "Restarting cell " + std::to_string(sel) + ": its app starts again from its own address.";
    } else if (button.id == "save") {
        Profile toSave;
        if (!edit::prepareSave(working_, settings_, &toSave, &error)) {
            message_ = "Cannot save: " + error;
            return action;
        }
        action.kind = Action::Kind::Save;
        action.profile = std::move(toSave);
        message_ = "Saving...";
    } else if (button.id == "discard") {
        Profile saved;
        if (Profile::fromJson(savedJson_, &saved, &error)) {
            working_ = std::move(saved);
            if (!working_.layout.findCell(selected_) && !working_.layout.cells().empty())
                selected_ = working_.layout.cells().front().id;
            layoutChanged("Changes discarded.");
        }
    } else if (button.id == "close") {
        if ((dirty() || sourceDirty()) && !confirmClose_) {
            confirmClose_ = true;
            message_ = sourceDirty() ? "Unsaved changes to a source. Close again to throw them away, or Save source."
                                     : "Unsaved changes. Close again to discard them, or Save.";
            return action;
        }
        action.kind = Action::Kind::Close;
    }
    return action;
}

AdminView::Action AdminView::saveCatalog(Settings next, std::string showAfter, const std::string &what)
{
    Action action;
    std::string error;
    if (!next.validate(&error)) {
        message_ = "Cannot save the source: " + error;
        return action;
    }
    // A source a cell uses cannot go away (or change its ID) under it.
    for (const auto &app : working_.apps)
        if (!app.appId.empty() && !next.find(app.appId)) {
            message_ = "Cannot " + what + ": cell " + std::to_string(app.cell) + " uses '" + app.appId +
                       "'. Choose another app for that cell first.";
            return action;
        }
    Profile saved;
    if (Profile::fromJson(savedJson_, &saved))
        for (const auto &app : saved.apps)
            if (!app.appId.empty() && !next.find(app.appId)) {
                message_ = "Cannot " + what + ": the saved layout uses '" + app.appId + "' in cell " +
                           std::to_string(app.cell) + ". Save the layout first.";
                return action;
            }
    src_.pending = next;
    src_.pendingId = std::move(showAfter);
    src_.pendingNote.clear();
    action.kind = Action::Kind::SaveSettings;
    action.settings = std::move(next);
    message_ = "Saving settings.json...";
    return action;
}

AdminView::Action AdminView::pressSource(const Button &button)
{
    Action action;
    const std::string &id = button.id;
    if (id != "src-delete")
        src_.confirmDelete = false;
    if (id.rfind("app:", 0) == 0) {
        const std::string appId = id.substr(4);
        if (src_.chosen && appId == src_.originalId)
            return action;
        if (!leaveDraft(id))
            return action;
        openSource(appId);
        message_ = "Editing '" + appId + "'. Save source writes settings.json.";
    } else if (id == "src-new") {
        if (src_.chosen && src_.originalId.empty())
            return action;
        if (!leaveDraft(id))
            return action;
        openSource("");
        src_.draft.group = src_.original.group = tab_;
        message_ = "New source" + (tab_.empty() ? std::string() : " in " + tab_) +
                   ": a name, its type and its address, then Save new source.";
    } else if (id == "src-kind") {
        std::vector<SourceKind> kinds = {SourceKind::Web,       SourceKind::Feed,      SourceKind::Clock,
                                         SourceKind::Countdown, SourceKind::Incidents, SourceKind::Globe,
                                         SourceKind::Applet};
        if (settings_.allowCustomCommands) // else which programs may run is decided in settings.json only
            kinds.push_back(SourceKind::Program);
        std::size_t next = 0;
        for (std::size_t i = 0; i < kinds.size(); ++i)
            if (kinds[i] == src_.draft.kind)
                next = (i + 1) % kinds.size();
        src_.draft.kind = kinds[next];
        if (!sourceHasAddress(src_.draft.kind) && src_.field == Field::Address)
            src_.field = Field::Name;
        src_.caret = focusedText() ? focusedText()->size() : 0;
    } else if (id == "src-copy") {
        SourceDraft copy = src_.draft;
        if (!copy.name.empty())
            copy.name += " (copy)";
        src_.baseId = src_.originalId; // the copy runs like the original, with its own browser profile
        src_.originalId.clear();
        src_.original = {};
        src_.draft = copy;
        src_.field = !sourceHasAddress(copy.kind) ? Field::Name : Field::Address;
        src_.caret = focusedText()->size();
        message_ = "A copy, not saved yet. Change what differs, then Save new source.";
    } else if (id == "src-discard") {
        src_.draft = src_.original;
        src_.caret = focusedText() ? std::min(src_.caret, focusedText()->size()) : 0;
        message_ = "Changes undone.";
    } else if (id == "src-close" || id == "src-done") { // Done: leave Edit sources, as the link does
        Button done;
        done.id = "sources";
        return press(done);
    } else if (id == "src-delete") {
        if (src_.originalId.empty()) { // a new one that was never saved
            chooseNothing();
            message_ = "The new source was dropped.";
            return action;
        }
        if (!src_.confirmDelete) {
            src_.confirmDelete = true;
            message_ = "Delete '" + src_.originalId + "' from settings.json? Press Really delete? to do it.";
            return action;
        }
        src_.confirmDelete = false;
        Settings next = settings_;
        next.apps.erase(std::remove_if(next.apps.begin(), next.apps.end(),
                                       [&](const CatalogApp &a) { return a.id == src_.originalId; }),
                        next.apps.end());
        return saveCatalog(std::move(next), "", "delete '" + src_.originalId + "'");
    } else if (id == "src-save") {
        CatalogApp app;
        app.name = trim(src_.draft.name);
        app.group = trim(src_.draft.group);
        if (src_.draft.kind == SourceKind::Applet) { // approving: the folder as it is now
            const AppletInfo *applet = foundApplet(src_.draft.address);
            if (!applet || !applet->problem.empty()) {
                src_.field = Field::Address;
                src_.caret = src_.draft.address.size();
                message_ = "Cannot approve the applet: " +
                           (applet ? applet->problem : "there is no folder apps/" + trim(src_.draft.address) + ".");
                return action;
            }
            app.sha256 = applet->sha256;
            if (app.name.empty())
                app.name = applet->name;
            if (app.group.empty())
                app.group = applet->group;
        }
        if (app.name.empty()) {
            src_.field = Field::Name;
            src_.caret = 0;
            message_ = "Give the source a name.";
            return action;
        }
        const bool isNew = src_.originalId.empty();
        app.id = isNew ? newSourceId(app.name, settings_) : src_.originalId;
        const CatalogApp *base = src_.baseId.empty() ? nullptr : settings_.find(src_.baseId);
        std::string error;
        // Which programs may run is the file's to say, unless any may: a
        // program's name and group can be changed here, not what it starts.
        if (src_.draft.kind == SourceKind::Program && !settings_.allowCustomCommands &&
            (!base || trim(src_.draft.address) != sourceAddress(base->command))) {
            message_ = "Cannot save the source: programs can only be added or changed in settings.json (allowCustomCommands is false).";
            return action;
        }
        if (!sourceCommand(settings_, src_.draft.kind, app.id, src_.draft.address, base ? &base->command : nullptr,
                           src_.baseId, &app.command, &error)) {
            src_.field = Field::Address;
            src_.caret = src_.draft.address.size();
            message_ = "Cannot save the source: " + error;
            return action;
        }
        Settings next = settings_;
        const std::string newId = app.id;
        auto at = std::find_if(next.apps.begin(), next.apps.end(), [&](const CatalogApp &a) { return a.id == src_.originalId; });
        if (!isNew && at != next.apps.end()) {
            *at = std::move(app);
        } else { // new: after the last source of its group, so the tab keeps its order
            auto last = next.apps.end();
            for (auto it = next.apps.begin(); it != next.apps.end(); ++it)
                if (it->group == app.group)
                    last = it + 1;
            next.apps.insert(last, std::move(app));
        }
        // What is approved is the folder's code, not the source: every other
        // approved source with the same folder (one video player, many
        // channels) gets the new version too.
        if (src_.draft.kind == SourceKind::Applet) {
            const CatalogApp *saved = next.find(newId);
            int others = 0;
            for (auto &other : next.apps)
                if (saved && other.id != newId && !other.sha256.empty() && other.sha256 != saved->sha256 &&
                    other.command.size() >= 2 && other.command[0] == kAppletCommand &&
                    other.command[1] == saved->command[1]) {
                    other.sha256 = saved->sha256;
                    ++others;
                }
            if (others > 0) {
                const std::string note = " This version of apps/" + saved->command[1] + " is approved for " +
                                         std::to_string(others) + " other source" + (others == 1 ? "" : "s") + " too.";
                Action saving = saveCatalog(std::move(next), newId, "save the source");
                if (saving.kind == Action::Kind::SaveSettings)
                    src_.pendingNote = note;
                return saving;
            }
        }
        return saveCatalog(std::move(next), newId, "save the source");
    }
    return action;
}

AdminView::Action AdminView::handleSourceKey(const ui::InputEvent &event)
{
    std::string *text = focusedText();
    if (event.kind == ui::InputEvent::Kind::Text) {
        if (!text || event.text.empty())
            return {};
        std::string typed;
        for (const char c : event.text)
            if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7f)
                typed.push_back(c);
        if (static_cast<std::size_t>(ui::textLength(*text)) + static_cast<std::size_t>(ui::textLength(typed)) > maxChars(src_.field)) {
            message_ = "That field is full.";
            return {};
        }
        const std::size_t at = std::min(src_.caret, text->size());
        text->insert(at, typed);
        src_.caret = at + typed.size();
        src_.confirm.clear();
        return {};
    }
    if (event.kind != ui::InputEvent::Kind::KeyDown)
        return {};
    switch (event.key) {
    case ui::Key::Escape:
    case ui::Key::F10:
        for (const auto &button : buttons())
            if (button.id == "sources")
                return press(button);
        break;
    case ui::Key::Tab:
    case ui::Key::Enter:
    case ui::Key::Down:
    case ui::Key::Up:
        if (src_.chosen) {
            const int n = static_cast<int>(std::size(kFields));
            const int step = event.key == ui::Key::Up ? n - 1 : 1;
            do
                src_.field = kFields[(static_cast<int>(src_.field) + step) % n];
            while (!focusedText());
            src_.caret = focusedText()->size();
        }
        break;
    default:
        if (!text)
            break;
        src_.caret = std::min(src_.caret, text->size());
        if (event.key == ui::Key::Left)
            src_.caret = prevPoint(*text, src_.caret);
        else if (event.key == ui::Key::Right)
            src_.caret = nextPoint(*text, src_.caret);
        else if (event.key == ui::Key::Home)
            src_.caret = 0;
        else if (event.key == ui::Key::End)
            src_.caret = text->size();
        else if (event.key == ui::Key::Backspace && src_.caret > 0) {
            const std::size_t from = prevPoint(*text, src_.caret);
            text->erase(from, src_.caret - from);
            src_.caret = from;
        } else if (event.key == ui::Key::Delete && src_.caret < text->size()) {
            text->erase(src_.caret, nextPoint(*text, src_.caret) - src_.caret);
        }
        src_.confirm.clear();
        break;
    }
    return {};
}

AdminView::Action AdminView::handle(const ui::InputEvent &event)
{
    using Kind = ui::InputEvent::Kind;
    if (pin_)
        return handlePin(event);
    if (!gate_.empty()) { // only the question: open, or keep scrambled
        if (event.kind == Kind::MouseDown) {
            for (const auto &button : buttons())
                if (contains(button.rect, event.x, event.y))
                    return press(button);
        } else if (event.kind == Kind::KeyDown) {
            if (event.key == ui::Key::Enter)
                return press(buttons().front());
            if (event.key == ui::Key::Escape || event.key == ui::Key::F10)
                return press(buttons().back());
        }
        return {};
    }
    switch (event.kind) {
    case Kind::MouseDown: {
        drag_.active = false; // a new press always ends an unfinished drag
        for (const auto &button : buttons()) {
            if (contains(button.rect, event.x, event.y))
                return press(button);
        }
        if (src_.open && contains(editor_, event.x, event.y)) { // the editor covers the preview there
            for (const Field field : kFields)
                if (contains(fieldRect(field), event.x, event.y))
                    clickField(field, event.x);
            return {};
        }
        Drag drag;
        if (hitDivider(event.x, event.y, &drag)) {
            drag_ = drag;
            return {};
        }
        if (const int id = cellAt(event.x, event.y))
            select(id);
        return {};
    }
    case Kind::Scroll:
        buttons(); // where the app list is now
        if (contains(list_.area, event.x, event.y))
            appScroll_ = std::clamp(list_.first + event.rows, 0, std::max(0, list_.total - list_.visible));
        return {};
    case Kind::MouseMove:
        if (drag_.active)
            dragTo(event.x, event.y, event.shift);
        return {};
    case Kind::MouseUp:
        if (drag_.active) {
            dragTo(event.x, event.y, event.shift);
            drag_.active = false;
            layoutChanged(drag_.why.empty() ? "Size changed." : "Size changed: snapped to " + drag_.why + ".");
        }
        return {};
    case Kind::Text:
        return src_.open ? handleSourceKey(event) : Action{};
    case Kind::KeyDown:
        if (src_.open)
            return handleSourceKey(event);
        switch (event.key) {
        case ui::Key::Left: moveSelection(-1, 0); break;
        case ui::Key::Right: moveSelection(1, 0); break;
        case ui::Key::Up: moveSelection(0, -1); break;
        case ui::Key::Down: moveSelection(0, 1); break;
        case ui::Key::Escape:
        case ui::Key::F10:
            for (const auto &button : buttons()) {
                if (button.id == "close")
                    return press(button);
            }
            break;
        default: break;
        }
        return {};
    }
    return {};
}

void AdminView::onSaved(bool ok, const std::string &error)
{
    if (ok) {
        savedJson_ = working_.toJson();
        restartPending_ = false;
        message_ = afterSave_.empty() ? std::string("Saved. Cells restart with the new layout.") : afterSave_;
    } else {
        message_ = "Save failed: " + error;
    }
    afterSave_.clear();
    confirmClose_ = false;
}

AdminView::Action AdminView::onSettingsSaved(bool ok, const std::string &error)
{
    if (!ok) {
        message_ = "Saving settings.json failed: " + error;
        return {};
    }
    const Settings old = settings_;
    settings_ = src_.pending;
    // Cell names that came from the catalog follow a renamed source.
    for (auto &app : working_.apps) {
        const CatalogApp *before = app.appId.empty() ? nullptr : old.find(app.appId);
        const CatalogApp *after = app.appId.empty() ? nullptr : settings_.find(app.appId);
        if (before && after && app.name == before->name)
            app.name = after->name;
    }
    // Cells already running a source whose command changed, or that was
    // approved (a new hash): Save restarts them.
    bool restart = false;
    Profile saved;
    if (Profile::fromJson(savedJson_, &saved))
        for (const auto &app : saved.apps) {
            const CatalogApp *before = app.appId.empty() ? nullptr : old.find(app.appId);
            const CatalogApp *after = app.appId.empty() ? nullptr : settings_.find(app.appId);
            restart = restart ||
                      (before && after && (before->command != after->command || before->sha256 != after->sha256));
        }
    // An applet approved just now: its hash is new.
    const CatalogApp *savedSource = src_.pendingId.empty() ? nullptr : settings_.find(src_.pendingId);
    const CatalogApp *oldSource = src_.pendingId.empty() ? nullptr : old.find(src_.pendingId);
    const bool approved = savedSource && !savedSource->sha256.empty() &&
                          (!oldSource || oldSource->sha256 != savedSource->sha256);
    restartPending_ = restartPending_ || restart;
    if (src_.open) {
        const CatalogApp *shown = src_.pendingId.empty() ? nullptr : settings_.find(src_.pendingId);
        if (shown) {
            const Field field = src_.field;
            openSource(shown->id);
            src_.field = field;
            src_.caret = focusedText()->size();
            tab_ = shown->group; // its tab, also after its group changed
        } else {
            chooseNothing();
            const auto groups = settings_.groups();
            if (std::find(groups.begin(), groups.end(), tab_) == groups.end())
                tab_ = groups.empty() ? std::string() : groups.front();
        }
        appScroll_ = 0;
        if (shown) // scroll the list to it
            for (int pass = 0; pass < 2; ++pass) {
                bool visible = false;
                for (const auto &b : buttons())
                    visible = visible || b.id == "app:" + shown->id;
                if (visible)
                    break;
                int row = 0, found = 0;
                for (const auto &app : settings_.apps)
                    if (settings_.groups().size() <= 1 || app.group == tab_) {
                        ++row;
                        if (app.id == shown->id)
                            found = row;
                    }
                appScroll_ = std::max(0, found - list_.visible + 1);
            }
    }
    const std::string name = savedSource ? (savedSource->name.empty() ? savedSource->id : savedSource->name) : std::string();
    if (restart && !dirty()) { // nothing else unsaved: the cells that use it start again now
        Button save;
        save.id = "save";
        Action action = press(save);
        if (action.kind == Action::Kind::Save) {
            afterSave_ = message_ = (approved ? "Approved: '" + name + "' starts now in the cells that use it."
                                 : std::string("Source saved; the cells that use it start again now.")) +
                       src_.pendingNote;
            return action;
        }
    }
    if (approved && !restart)
        message_ = "Approved: '" + name + "' can run. To show it: Done, click a cell, choose it, Save." + src_.pendingNote;
    else if (approved)
        message_ = "Approved: '" + name + "'. Press Save to start the cells that use it." + src_.pendingNote;
    else
        message_ = std::string(src_.pendingId.empty() ? "Source deleted from settings.json." : "Source saved to settings.json.") +
                   src_.pendingNote + (restart ? " Press Save to restart the cells that use it." : "");
    return {};
}

void AdminView::renderSource(ui::DisplayList *out) const
{
    namespace c = ui::colors;
    const auto &m = metrics_;
    const int tw = editor_.width - 2 * kMargin;
    const int tx = editor_.x + kMargin;
    if (!src_.chosen) { // only a strip that says what to do, in the editor's middle
        const Rect strip = sourceStrip();
        out->fill(strip, c::panel);
        out->frame(strip, c::edit, kEditFrame);
        out->text(tx, strip.y + kMargin, c::edit, fit("Edit sources (settings.json)", tw, m));
        out->text(tx, strip.y + kMargin + m.lineHeight + 4, c::textDim,
                  fit("Choose a source in the app list at the right (tabs: groups), or + New source.", tw, m));
        return;
    }
    out->fill(editor_, c::panel);
    out->frame(editor_, c::edit, kEditFrame);
    const bool isNew = src_.originalId.empty();
    std::string named = trim(src_.draft.name); // an applet without a name gets app.json's
    if (named.empty() && src_.draft.kind == SourceKind::Applet)
        if (const AppletInfo *applet = foundApplet(src_.draft.address); applet && applet->problem.empty())
            named = applet->name;
    const std::string id = isNew ? newSourceId(named, settings_) : src_.originalId;
    out->text(tx, editor_.y + kMargin, c::text,
              fit((isNew ? "New source" : "Source") + std::string("   ID: ") + id + (isNew ? " (from the name)" : "") +
                      (sourceDirty() ? "   * unsaved" : ""),
                  tw, m));
    out->text(tx, rowRect(1).y - m.lineHeight - 4, c::textDim, "Type");
    const SourceDraft &d = src_.draft;
    for (const Field field : kFields) {
        const Rect box = fieldRect(field);
        const std::string &text = field == Field::Name ? d.name : field == Field::Group ? d.group : d.address;
        const bool usable = field != Field::Address || sourceHasAddress(d.kind);
        const bool focused = usable && src_.field == field;
        out->text(box.x, box.y - m.lineHeight - 4, c::textDim,
                  field == Field::Name    ? "Name"
                  : field == Field::Group ? "Group (the tab it is listed under; empty: Other)"
                                          : addressLabel(d.kind));
        out->fill(box, usable ? c::cellEmpty : c::buttonDisabled);
        out->frame(box, focused ? c::selection : c::divider, focused ? 2 : 1);
        if (!usable)
            continue;
        const int visible = std::max(1, (box.width - 16) / std::max(1, m.charWidth));
        const int caretChars = focused ? pointsBefore(text, src_.caret) : 0;
        const int start = focused ? fieldStart(caretChars, visible) : 0;
        const std::size_t from = offsetOfPoint(text, start);
        const int ty = box.y + (box.height - m.lineHeight) / 2;
        out->text(box.x + 8, ty, c::text, text.substr(from, offsetOfPoint(text, start + visible) - from));
        if (focused)
            out->fill({box.x + 8 + (caretChars - start) * m.charWidth, ty, 2, m.lineHeight}, c::selection);
    }
    // What it will run, as WonderWall makes it.
    const Rect group = fieldRect(Field::Group);
    int hy = group.y + group.height + kGap;
    const CatalogApp *base = src_.baseId.empty() ? nullptr : settings_.find(src_.baseId);
    std::vector<std::string> command;
    std::string problem;
    if (d.kind == SourceKind::Applet) { // approved, changed, or what is wrong with it
        const AppletInfo *applet = foundApplet(d.address);
        const CatalogApp *entry = isNew ? nullptr : settings_.find(src_.originalId);
        std::string state;
        bool bad = false;
        if (trim(d.address).empty())
            state = "Write the name of a folder in apps/.";
        else if (!applet)
            bad = true, state = "There is no folder apps/" + trim(d.address).substr(0, trim(d.address).find(' ')) + ".";
        else if (!applet->problem.empty())
            bad = true, state = applet->problem;
        else if (!entry || entry->sha256.empty())
            state = "Not approved yet: Approve lets apps/" + applet->folder + " run as it is now.";
        else if (entry->sha256 != applet->sha256)
            bad = true, state = "apps/" + applet->folder + " has changed since it was approved: Approve lets this version run.";
        else
            state = "Approved: apps/" + applet->folder + " is as it was approved.";
        if (applet && applet->problem.empty() && applet->networkFromOptions) {
            std::vector<std::string> words;
            std::string unused;
            sourceCommand(settings_, d.kind, id, d.address, nullptr, "", &words, &unused);
            std::string hosts;
            for (const auto &host : appletHosts(words))
                hosts += (hosts.empty() ? "" : ", ") + host;
            state += hosts.empty() ? "  It reaches only hosts its options name, and they name none: no network."
                                   : "  It reaches only " + hosts + ".";
        } else if (applet && applet->problem.empty()) {
            state += applet->network ? "  It asks for network access." : "  No network.";
        }
        out->text(tx, hy, bad ? c::problem : c::textDim, fit(state, tw, m));
        hy += m.lineHeight;
        std::string found;
        for (const auto &a : applets_)
            found += (found.empty() ? "" : ", ") + a.folder;
        out->text(tx, hy, c::textDim, fit("In apps/: " + (found.empty() ? std::string("(nothing)") : found), tw, m));
        if (streamCheck_) { // the stream its src= names, tested
            hy += m.lineHeight;
            if (streamCheck_->state() == hls::StreamCheck::State::Checking)
                out->text(tx, hy, c::textDim, fit("Testing the stream...", tw, m));
            for (const auto &line : streamCheck_->lines()) {
                out->text(tx, hy, line.problem ? c::problem : c::running, fit(line.text, tw, m));
                hy += m.lineHeight;
            }
            if (!streamCheck_->lines().empty())
                hy -= m.lineHeight;
        }
    } else if (sourceCommand(settings_, d.kind, id, d.address, base ? &base->command : nullptr, src_.baseId, &command,
                             &problem))
        out->text(tx, hy, c::textDim, fit("Runs: " + formatCommand(command), tw, m));
    else if (!trim(d.address).empty() || d.kind == SourceKind::Web)
        out->text(tx, hy, trim(d.address).empty() ? c::textDim : c::problem, fit(problem, tw, m));
    hy += m.lineHeight;
    std::string groups;
    for (const auto &g : settings_.groups())
        if (!g.empty())
            groups += (groups.empty() ? "" : ", ") + g;
    if (!groups.empty())
        out->text(tx, hy, c::textDim, fit("Groups now: " + groups, tw, m));
}

void AdminView::render(ui::DisplayList *out, const StatusText &status) const
{
    if (awaitingConfirmation()) { // only the question: nothing of the layout or the apps is shown
        namespace c = ui::colors;
        out->fill(screen_, c::background);
        const ui::FontMetrics &gm = metrics_;
        const auto buttonsNow = buttons();
        const Rect &first = buttonsNow.front().rect;
        const int bx = first.x, bw = buttonsNow.back().rect.x + buttonsNow.back().rect.width - first.x;
        const Rect box{bx - 20, first.y - 3 * gm.lineHeight - 36, bw + 40, 4 * gm.lineHeight + 64};
        out->fill(box, c::panel);
        out->frame(box, c::selection, 2);
        const int line2 = box.y + 16 + gm.lineHeight + 6;
        if (pin_) {
            std::string dots; // how many are typed, never which
            for (std::size_t i = 0; i < AdminPin::kDigits; ++i)
                dots += i < pinTyped_.size() ? "* " : "_ ";
            out->text(bx, box.y + 16, c::text, fit(pinQuestion(), bw, gm));
            out->text(bx, line2, c::text, dots);
            if (!pinNote_.empty()) {
                const int used = (ui::textLength(dots) + 1) * gm.charWidth;
                out->text(bx + used, line2, c::problem, fit(pinNote_, bw - used, gm));
            }
        } else {
            out->text(bx, box.y + 16, c::text, fit("WonderWall is scrambled", bw, gm));
            out->text(bx, line2, c::textDim, fit(gate_, bw, gm));
        }
        for (const auto &button : buttonsNow) {
            out->fill(button.rect, button.active ? c::buttonActive : c::button);
            out->text(button.rect.x + 8, button.rect.y + (button.rect.height - gm.lineHeight) / 2, c::text,
                      fit(button.label, button.rect.width - 16, gm));
        }
        return;
    }
    namespace c = ui::colors;
    const auto &m = metrics_;
    out->fill(screen_, c::background);

    // Layout preview.
    const Adaptation level = working_.layout.adaptation();
    const auto rects = working_.layout.cellRects(preview_);
    const auto &cells = working_.layout.cells();
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const Rect r = rects[i];
        const LayoutCell &cell = cells[i];
        const AppSpec *app = working_.appForCell(cell.id);
        std::string state = status ? status(cell.id) : std::string();
        state = state.substr(0, state.find(':')); // the detail is shown in the panel
        if (state == "empty")
            state.clear(); // "(no app)" already says it
        out->fill(r, app ? c::cell : c::cellEmpty);
        const auto wish = wishFor(cell.id);
        const bool problem = state == "failed" || state == "waiting";
        // Green: running; red: a problem; blue: the wall fits it to its wish
        // (light blue: a wish a Brick Wall leaves alone).
        const bool fitted = wish && wish->active, idle = wish && level == Adaptation::Brick;
        const ui::Color edge = problem              ? c::problem
                               : fitted             ? c::fitted
                               : idle               ? c::fittedIdle
                               : state == "running" ? c::running
                                                    : c::divider;
        out->frame(r, edge, (fitted || idle) && !problem ? 2 : 1);
        if (fitted && !wish->met && !problem) {
            state = "wants " + fitting::aspectName(wish->aspectMin) +
                    (wish->aspectMax > wish->aspectMin ? " to " + fitting::aspectName(wish->aspectMax) : std::string()) +
                    ": no room";
        }
        const int tx = r.x + kGap, tw = r.width - 2 * kGap;
        int ty = r.y + kGap;
        if (r.height >= m.lineHeight + kGap) {
            out->text(tx, ty, c::text, fit("Cell " + std::to_string(cell.id), tw, m));
            ty += m.lineHeight;
        }
        if (r.height >= 2 * m.lineHeight + kGap) {
            std::string name = "(no app)";
            const CatalogApp *entry = app && !app->appId.empty() ? settings_.find(app->appId) : nullptr;
            if (entry && !entry->name.empty())
                name = entry->name;
            else if (app)
                name = !app->name.empty() ? app->name : !app->appId.empty() ? app->appId
                                                         : app->command.empty() ? "?" : app->command.front();
            out->text(tx, ty, app ? c::text : c::textDim, fit(name, tw, m));
            ty += m.lineHeight;
        }
        if (!state.empty() && r.height >= 3 * m.lineHeight + kGap)
            out->text(tx, ty, edge == c::divider ? c::textDim : edge, fit(state, tw, m));
    }
    if (const LayoutCell *sel = working_.layout.findCell(selected_)) {
        (void)sel;
        out->frame(previewCellRect(selected_), c::selection, 3);
    }
    if (src_.open)
        renderSource(out);
    // A dragged grid line that snapped: a guide across the preview, and why.
    if (drag_.active && drag_.snapped >= 0) {
        const Rect line = drag_.columns ? Rect{drag_.snapped - 1, preview_.y, 3, preview_.height}
                                        : Rect{preview_.x, drag_.snapped - 1, preview_.width, 3};
        out->fill(line, c::guide);
        const int w = (ui::textLength(drag_.why) + 2) * m.charWidth;
        const Rect tag = drag_.columns ? Rect{std::min(drag_.snapped + 6, preview_.x + preview_.width - w), preview_.y + 6, w,
                                              m.lineHeight + 4}
                                       : Rect{preview_.x + 6, std::max(preview_.y, drag_.snapped - m.lineHeight - 10), w,
                                              m.lineHeight + 4};
        out->fill(tag, c::panel);
        out->frame(tag, c::guide, 1);
        out->text(tag.x + m.charWidth, tag.y + 2, c::guide, drag_.why);
    }

    // Side panel.
    out->fill(panel_, c::panel);
    const int px = panel_.x + kMargin, pw = panel_.width - 2 * kMargin;
    out->text(px, panel_.y + kMargin, c::text, fit("WonderWall - Admin View", pw, m));
    out->text(px, panel_.y + kMargin + m.lineHeight + 4, c::textDim,
              fit("Cell " + std::to_string(selected_) + (dirty() ? "   * unsaved changes" : ""), pw, m));
    // State of the selected cell, with the reason if it is not running.
    const std::string selectedState = status ? status(selected_) : std::string();
    if (!selectedState.empty() && selectedState != "empty") {
        const std::string word = selectedState.substr(0, selectedState.find(':'));
        const ui::Color color = word == "running" ? c::running
                                : (word == "failed" || word == "waiting") ? c::problem
                                                                         : c::textDim;
        out->text(px, panel_.y + kMargin + 2 * (m.lineHeight + 4), color, fit(selectedState, pw, m));
    }
    // Which build this is, just above Save / Discard / Close.
    out->text(px, panel_.y + panel_.height - kMargin - (m.lineHeight + 12) - m.lineHeight - 6, c::textDim,
              fit("Version " + version(), pw, m));
    // Each source's kind (web, stream, applet), where the list shows more than one.
    std::map<std::string, std::string> tags;
    std::set<std::string> kinds;
    for (const auto &button : buttons())
        if (button.id.rfind("app:", 0) == 0 && button.id.size() > 4)
            if (const CatalogApp *app = settings_.find(button.id.substr(4))) {
                tags[button.id] = sourceTag(*app);
                if (!tags[button.id].empty())
                    kinds.insert(tags[button.id]);
            }
    if (kinds.size() < 2)
        tags.clear();
    bool headingDone = false;
    for (const auto &button : buttons()) {
        if (!headingDone && (button.id.rfind("app", 0) == 0 || button.id.rfind("tab:", 0) == 0 || button.id == "src-new")) {
            out->text(px, button.rect.y - m.lineHeight - 4, c::textDim, src_.open ? "Sources" : "Application");
            headingDone = true;
        }
        if (button.id == "borders")
            out->text(px, button.rect.y - m.lineHeight - 4, c::textDim, "Wall");
        if (button.id == "sources") { // a link beside the Application heading, not a button
            out->text(button.rect.x + 4, button.rect.y, c::guide, button.label);
            continue;
        }
        // Editing sources: + New source is orange (blue while it is the one
        // in the editor) and every source that can be edited has an orange
        // dashed edge.
        const bool newSource = button.id == "src-new";
        const bool candidate = src_.open && button.id.rfind("app:", 0) == 0 && button.id.size() > 4;
        const ui::Color bg = !button.enabled                ? c::buttonDisabled
                             : button.active                ? c::buttonActive
                             : newSource                    ? c::edit
                                                            : c::button;
        out->fill(button.rect, bg);
        if (candidate && !button.active)
            dashedFrame(out, button.rect, c::edit, 2);
        const int textX = button.rect.x + 8;
        const int textY = button.rect.y + (button.rect.height - m.lineHeight) / 2;
        const auto tag = tags.find(button.id);
        const int tagW = tag == tags.end() || tag->second.empty() ? 0 : ui::textLength(tag->second) * m.charWidth + 8;
        if (tagW > 0) // the kind, small and quiet at the right: a hint, not a choice
            out->text(button.rect.x + button.rect.width - 8 - tagW + 8, textY, c::textDim, tag->second);
        out->text(textX, textY, button.enabled ? c::text : c::textDim,
                  fit(button.label, button.rect.width - 16 - tagW, m));
    }

    // The app list's scroll bar, when it does not all fit.
    if (list_.total > list_.visible) {
        const Rect &a = list_.area;
        const Rect track{a.x + a.width - 6, a.y, 6, a.height};
        out->fill(track, c::buttonDisabled);
        const int thumbH = std::max(16, a.height * list_.visible / list_.total);
        const int thumbY = a.y + (a.height - thumbH) * list_.first / std::max(1, list_.total - list_.visible);
        out->fill({track.x, thumbY, track.width, thumbH}, c::divider);
    }

    // Message bar.

    out->fill(bar_, c::panel);
    const int bx = bar_.x + kMargin, bw = bar_.width - 2 * kMargin;
    out->text(bx, bar_.y + kGap, c::text, fit(message_, bw, m));
    out->text(bx, bar_.y + kGap + m.lineHeight, c::textDim,
              fit(src_.open ? "Editing sources: typing goes to the yellow field. Tab/Enter: next field. Esc: done editing."
                            : "Click a cell to select it. Drag grid lines to resize (they snap; Shift: freely). Arrows move. Esc or F10 closes.",
                  bw, m));
}

} // namespace ww
