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
//
// Edit sources (if settings allow it) turns the app list into the way into
// the catalog: with the same tabs and scrolling, a click on a source opens
// it, alone, in an editor in the middle of the layout preview (orange edge;
// the sources in the list have a dashed orange edge): its name, its
// address (page, feed or program) and its group can be edited; its type is
// chosen for a new one. WonderWall makes the ID and the command (see
// sourceCommand). "+ New source" takes the place of "(none)". "Save source" hands the new catalog to the platform, which
// writes settings.json. While editing, the keyboard types into the focused
// field; Tab/Enter go to the next field, Esc leaves edit mode.

#include "core/admin/admin_pin.h"
#include "core/profile/profile.h"
#include "core/applet/applet.h"
#include "core/feed/hls.h"
#include "core/settings/settings.h"
#include "core/ui/display_list.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ww {

class AdminView
{
public:
    struct Action
    {
        enum class Kind { Nothing, Save, RestartCell, Close, Quit, SaveSettings }; // not "None": Xlib #defines it
        Kind kind = Kind::Nothing;
        int cell = 0;
        Profile profile;   // Save: the profile to write and apply
        Settings settings; // SaveSettings: the catalog to write to settings.json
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
    // The platform reports how a SaveSettings went (settings.json written).
    // What it returns, the platform does next: a Save that restarts the
    // cells using a source just approved or changed (when nothing else is
    // unsaved, so the approval works at once), or Nothing.
    Action onSettingsSaved(bool ok, const std::string &error);
    // Opened while the whole screen is scrambled: Admin View first asks
    // whether to open (it shows the layout and the apps); Esc or "Keep
    // scrambled" closes it again. The platform turns the scramble back on
    // when Admin View closes, either way.
    void requireConfirmation(std::string question);
    // Admin View opens with the PIN: nothing of it shows, and nothing in it
    // can be done, before the right one is typed (or the first one chosen).
    // Esc closes it. `pin` outlives the view, so the wait after wrong PINs
    // goes on when it is closed and opened again. `scrambled`: the screen was,
    // and is again afterwards (instead of requireConfirmation).
    void requirePin(AdminPin *pin, bool scrambled);
    // The window changed size: lay the view out again, keeping every edit.
    void setScreen(Rect screen);
    bool awaitingConfirmation() const noexcept { return pin_ || !gate_.empty(); }
    // A notice from the platform, shown in the message bar (e.g. a missing permission).
    void setMessage(std::string message) { message_ = std::move(message); }
    // The wall changed the sizes of rows and columns while it ran (a cell
    // fitted to its video): they show here as an unsaved change, so Save
    // keeps them and Discard goes back. Ignored unless the cells are the
    // same as in the saved layout.
    void offerLayout(const LayoutModel &layout, std::string why);
    // The cells whose video the wall fitted them to (cell -> shape), for the
    // blue frame; applets' wishes Admin View knows from the profile.
    void setVideoShapes(std::map<int, double> shapes) { videoShapes_ = std::move(shapes); }
    // A cell with a wish for its shape (an applet's size.aspect, a video):
    // the shape, and whether the cell has it now (in the preview). nullopt:
    // no wish. Such cells get a blue frame (light blue on a Brick Wall), with
    // the shape when the wall fits it and it has no room.
    // active: the wall fits the cell to it at its level (a Brick Wall never;
    // an Adaptive Wall not for a range).
    struct Wish { double aspectMin = 0, aspectMax = 0; bool met = false, active = false; };
    std::optional<Wish> wishFor(int cellId) const;

    const Profile &profile() const noexcept { return working_; }
    const Settings &settings() const noexcept { return settings_; }
    // The applets in apps/ (findApplets), so Edit sources can approve them;
    // the platform hands them over when Admin View opens.
    void setApplets(std::vector<AppletInfo> applets);
    const std::vector<AppletInfo> &applets() const noexcept { return applets_; }
    // Edit sources tests a stream: for an applet with "network": "options"
    // whose src= is an HLS playlist (.m3u8), once the address has stood still
    // for a second. The platform fetches for it like for the news feeds: on
    // its timer it hands what fetcher(now) returns (null: nothing to test) to
    // the same fetching, and redraws Admin View when an answer comes.
    std::shared_ptr<feed::Fetcher> fetcher(double now);
    // Edit sources: on, and the source in the editor ("" for a new one not yet
    // saved; nothing chosen yet: editingSource() false).
    bool editingSources() const noexcept { return src_.open; }
    bool editingSource() const noexcept { return src_.open && src_.chosen; }
    const std::string &sourceId() const noexcept { return src_.originalId; }
    bool sourceDirty() const;
    // The source in the editor is an applet that is not approved, or changed
    // since: its save button says Approve.
    bool draftNeedsApproval() const;
    // A source's kind in a word for the app list ("web", "stream", "applet";
    // "" for the built-in ones): shown where a tab mixes kinds.
    std::string sourceTag(const CatalogApp &app) const;
    Rect sourceStrip() const; // Edit sources with no source chosen: the strip that says what to do
    // The source editor's text fields, for drawing, tests and the status file.
    enum class Field { Name, Address, Group };
    Rect fieldRect(Field field) const;
    Rect editorRect() const noexcept { return src_.open ? editor_ : Rect{}; }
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

    struct SourceDraft
    {
        std::string name, address, group;
        SourceKind kind = SourceKind::Web;
        bool operator==(const SourceDraft &) const = default;
    };
    struct SourceEditor
    {
        bool open = false;
        bool chosen = false;      // a source is in the editor
        std::string originalId;   // the catalog entry being edited; "" for a new one
        std::string baseId;       // whose command the new command is made from ("": the catalog's first of its kind)
        SourceDraft draft, original;
        Field field = Field::Address;
        std::size_t caret = 0;    // byte offset into the focused field, on a code-point boundary
        std::string confirm;      // the button pressed once that throws away unsaved edits
        bool confirmDelete = false;
        Settings pending;         // handed to the platform, not yet confirmed saved
        std::string pendingId;    // the source to show once it is saved ("": none)
        std::string pendingNote;  // said once it is saved (other sources approved with it)
    };

    Action press(const Button &button);
    Action pressSource(const Button &button);
    Action handleSourceKey(const ui::InputEvent &event);
    void openSource(const std::string &id); // into the editor; "" with chosen: a new one
    void chooseNothing();
    bool leaveDraft(const std::string &button); // false: asked to confirm first
    std::string *focusedText();
    void clickField(Field field, int x);
    void renderSource(ui::DisplayList *out) const;
    Rect rowRect(int row) const; // the editor's rows: name, type, address, group
    Action saveCatalog(Settings next, std::string showAfter, const std::string &what);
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
    AdminPin *pin_ = nullptr;  // asked for before Admin View opens; null: open
    bool pinScrambled_ = false;
    std::string pinTyped_, pinFirst_; // pinFirst_: the new PIN, to be typed once more
    std::string pinNote_;
    Action handlePin(const ui::InputEvent &event);
    void pinComplete();
    std::string pinQuestion() const;
    std::string message_;
    SourceEditor src_;
    std::vector<AppletInfo> applets_;
    std::shared_ptr<hls::StreamCheck> streamCheck_; // the stream in the editor, tested
    std::string streamKey_;                         // its src= and hosts, as last seen
    double streamKeySince_ = 0;                     // since when (fetcher's clock)
    std::map<int, double> videoShapes_; // cell -> the shape of the video the wall fitted it to
    const AppletInfo *foundApplet(const std::string &address) const; // by the address's first word
    Rect editor_;
    bool restartPending_ = false; // saved sources change what running cells run: Save restarts them
    std::string afterSave_;       // said when the Save that onSettingsSaved started is done
};

} // namespace ww
