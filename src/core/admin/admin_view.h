#pragma once

// Admin View: edit the layout, choose an app per cell from the catalog,
// start/stop cells and save the profile. All logic lives here, so it is the
// same on every platform and fully unit tested; platforms only paint the
// DisplayList and forward input.
//
// Operation:
//   click a cell          select it
//   drag a grid line      resize the neighbouring rows/columns; the line snaps to
//                         1/2, 1/3, 1/4 ... of the screen and to where a cell next
//                         to it is 16:9 (hold Shift to place it freely)
//   Fit 16:9              rows or columns change so the selected cell is 16:9
//   arrow keys            move the selection
//   side panel buttons    split, merge, insert row/column, delete, borders, app, start/stop
//   group tabs            the app list shows one catalog group at a time
//   mouse wheel           scrolls the app list when it is longer than the panel
//   Save                  validate and hand the profile to the platform
//   Esc / F10 / Close     leave Admin View (asks once if there are unsaved changes)

#include "core/profile/profile.h"
#include "core/settings/settings.h"
#include "core/ui/display_list.h"

#include <functional>
#include <string>
#include <vector>

namespace ww {

class AdminView
{
public:
    struct Action
    {
        enum class Kind { Nothing, Save, StartCell, StopCell, Close, Quit }; // not "None": Xlib #defines it
        Kind kind = Kind::Nothing;
        int cell = 0;
        Profile profile; // Save: the profile to write and apply
    };

    struct Button
    {
        std::string id; // e.g. "split-h", "app:browser", "save"
        std::string label;
        Rect rect;
        bool enabled = true;
        bool active = false; // current choice (the cell's app)
    };

    // `profile` is the saved profile (apps refer to the catalog by id).
    AdminView(Profile profile, Settings settings, Rect screen,
              ui::FontMetrics metrics = ui::FontMetrics());

    // Cell state from the supervisor: "running", or "failed: <reason>".
    // The word before ':' colours the preview; the selected cell shows all.
    using StatusText = std::function<std::string(int cellId)>;

    Action handle(const ui::InputEvent &event);
    void render(ui::DisplayList *out, const StatusText &status = {}) const;

    // The platform reports how a Save went.
    void onSaved(bool ok, const std::string &error);
    // Opened while the whole screen is scrambled: Admin View first asks
    // whether to open (it shows the layout and the apps); Esc or "Keep
    // scrambled" closes it again. The platform turns the scramble back on
    // when Admin View closes, either way.
    void requireConfirmation(std::string question);
    // The window changed size: lay the view out again, keeping every edit.
    void setScreen(Rect screen);
    bool awaitingConfirmation() const noexcept { return !gate_.empty(); }
    // A notice from the platform, shown in the message bar (e.g. a missing permission).
    void setMessage(std::string message) { message_ = std::move(message); }
    // The wall changed the sizes of rows and columns while it ran (a cell
    // fitted to its video): they show here as an unsaved change, so Save
    // keeps them and Discard goes back. Ignored unless the cells are the
    // same as in the saved layout.
    void offerLayout(const LayoutModel &layout, std::string why);

    const Profile &profile() const noexcept { return working_; }
    int selectedCell() const noexcept { return selected_; }
    bool dirty() const;
    const std::string &message() const noexcept { return message_; }
    Rect previewRect() const noexcept { return preview_; }
    std::vector<Button> buttons() const;
    // The mouse pointer to show at x,y: a resize arrow over a grid line that
    // can be dragged (and while dragging one), else the normal arrow.
    enum class Cursor { Arrow, ResizeColumns, ResizeRows };
    Cursor cursorAt(int x, int y) const;
    // Where cell `id` is drawn in the preview.
    Rect previewCellRect(int cellId) const;

private:
    struct Drag
    {
        bool active = false;
        bool columns = true; // dragging a column edge (vertical line)
        int edge = 0;        // edge index: 1 .. tracks-1
        int snapped = -1;    // where the line snapped (preview pixels), -1: it did not
        std::string why;     // what it snapped to: "1/2", "Cell 3 16:9"
    };

    Action press(const Button &button);
    // The tab that holds the app of the selected cell, if it has one.
    void followApp();
    // Scroll the app list so the selected cell's app shows.
    void showCurrentApp();
    void select(int cellId);
    void moveSelection(int dx, int dy);
    int cellAt(int x, int y) const;
    bool hitDivider(int x, int y, Drag *drag) const;
    void dragTo(int x, int y, bool free);
    const LayoutCell *neighbour(int dx, int dy) const;
    void layoutChanged(const std::string &what);

    Profile working_;
    std::string savedJson_;
    Settings settings_;
    Rect screen_;
    Rect preview_;
    Rect panel_;
    Rect bar_;
    ui::FontMetrics metrics_;
    int selected_ = 0;
    Drag drag_;
    bool confirmClose_ = false;
    bool confirmQuit_ = false;
    std::string tab_; // the catalog group whose apps the panel lists
    int appScroll_ = 0; // the first row of that list shown, when it does not fit
    struct ListArea
    {
        Rect area;
        int first = 0, visible = 0, total = 0;
    };
    mutable ListArea list_; // where the app list was laid out last, for the wheel and its bar
    std::string gate_; // the question asked before Admin View opens; empty: open
    std::string message_;
};

} // namespace ww
