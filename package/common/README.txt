WonderWall
==========

Real application windows (browsers, programs) in a grid of cells on one
screen, with a clock, news, a logo and a privacy scramble. Everything is in
this folder; nothing is installed and nothing is downloaded.

    wonderwall --help      everything below, in the terminal
    wonderwall --version   which build this is (also in Admin View and the log)


Files
-----

  wonderwall / wonderwall.exe   the program
  start.sh / start.cmd          starts it with the files below
  profile.json                  the layout and the app in every cell (Admin View saves it)
  settings.json                 the app catalog: the apps Admin View offers, and the only
                                ones that may run
  settings-edge.json            Windows: the same apps in Edge, used by start.cmd when
                                Chrome is not installed
  install.sh, session.sh,       Ubuntu, optional: see "A screen of its own" below
  uninstall.sh
  logo.png                      shown in cells without an app
  scramble-v1.png .. v3.png     scramble pictures (not in the lite build, where TV
                                static is the only look)
  scramble-v4.txt               the text of the scramble crawl
  apps/                         applets: web pages that run in cells once approved
                                in Admin View (Edit sources, + New source, Type:
                                Applet). apps/hello/ is the smallest one, in three files (HTML,
                                CSS, JavaScript): copy it to start a new applet.
                                apps/example/ shows what one gets. Both are in the
                                catalog, under Applets. Read
                                next to settings.json (see "Where the files are").
  wonderwall.log                written while it runs: send it along with a problem.
                                It says which apps started and stopped (and why),
                                which windows went into which cell, what an edit
                                of profile.json or settings.json changed, and
                                where WonderWall was stuck if it hangs (watchdog)

Copy the whole folder to the machine (for example ~/WonderWall or
C:\WonderWall) rather than running it from the USB stick: WonderWall saves
the profile and its log next to itself.


Where the files are
-------------------

                     profile.json, wonderwall.log,   settings.json and apps/
                     logo.png, scramble pictures     (the catalog and the applets)
  start.sh /         this folder                     this folder
  start.cmd
  Ubuntu session     ~/.config/wonderwall/           /opt/WonderWall/, owned by root
  (install.sh)       (the user's own)                (cannot be changed from the screen)

With --settings FILE, apps/ is the one next to FILE.


Start
-----

  Windows:  start.cmd --embed
  Ubuntu:   ./start.sh
  Mac:      ./wonderwall --profile profile.json

WonderWall is an ordinary program: one window that fills the screen, with
the apps of its cells inside it. Alt+Tab (Super on Ubuntu) switches to other
programs as usual; closing the window, or Quit WonderWall in Admin View,
stops WonderWall and its apps. Only one WonderWall runs at a time: starting
it again says so.

  Windows: --embed puts the app windows inside the WonderWall window (no
           frames, fullscreen video stays in its cell). Without it they are
           placed over it as windows of their own. Windows may refuse an
           unsigned program (Smart App Control) until it is allowed.
  Ubuntu:  runs in the desktop (GNOME, Xfce, KDE) by itself, in an Xorg
           session. Needs Ubuntu 22.04 or newer. The clock and the news use
           the DejaVu font that comes with Ubuntu. settings.json also offers
           Maps from GNOME (gnome-maps): it is started in a D-Bus session
           of its own, so it opens a new window in its cell instead of
           handing over to one already open. There is no terminal or file
           manager in it: on a screen others use, they are a way out of the
           wall.


Keys
----

  F10   Admin View: the layout, the app in each cell, Restart cell, Save,
        Quit WonderWall (press twice). Close or Esc leaves without saving.
        The apps are listed by group (a tab each, from "group" in
        settings.json); a long list scrolls with the mouse wheel.
        Dragged grid lines snap to halves, thirds, quarters and to 16:9
        cells (Shift: no snapping); the buttons 16:9, 4:3, 1:1 and 1:2 give
        the selected cell that shape at once.
        While the screen is scrambled Admin View first asks: Enter opens it,
        Esc keeps the screen scrambled. Closing Admin View always returns to
        the mode it was opened in.
  F9    scramble the whole screen; F9 again shows it. While scrambled the
        keys 0 .. 4 pick the look: 0 TV static, 1 .. 3 the pictures, 4 the
        text crawl. The apps get no keys while the screen is scrambled.

Single cells can be scrambled all the time: Admin View, select the cell,
"Scramble" until it shows the look, Save.

The sources (the app catalog in settings.json) can be edited in Admin View,
one at a time: "Edit sources" (beside the Application heading) makes the app list (same tabs, same
scrolling) choose a source to edit instead of the app for the cell. The
source opens over the layout with what can be changed: its name, its
address (the page's URL, the feed's URL, or the program) and its group (the
tab it is listed under). "+ New source" makes a new one in the open tab and
asks for its type too: web page, news feed, program or clock. WonderWall
makes the ID (from the name) and the command: a new web page opens in the
same browser as the other web pages, with its own browser profile. "Copy as
new" makes a copy that runs like the original. Save source writes
settings.json without restarting the wall; cells that already run a changed
source restart when you press Save. A source that a cell uses cannot be
deleted. Esc or "Done editing sources" goes back to choosing apps.
Edit sources is off until settings.json says "allowCatalogEdit": true, and
needs a folder the screen user can write to (not after install.sh). Programs
can only be added in settings.json itself, unless it says
"allowCustomCommands": true.

F10 asks for a PIN of four digits. The first time, you choose it: do that
before the wall is left alone. From a terminal: "config pin" (it asks for the
digits), or "config pin reset" if it is forgotten. After five wrong ones there
is a wait. "adminPin": false in settings.json: no PIN.


From a terminal (also over SSH)
-------------------------------

  wonderwall --profile profile.json --send "scramble on v1"
  wonderwall --profile profile.json --send "restart 2"
  wonderwall --profile profile.json --send quit
  wonderwall --profile profile.json config help     change layout, apps, logo

A running WonderWall picks a command up within a second; a changed profile
is applied at once (its apps restart).


Built-in apps
-------------

  wonderwall:clock          the date, and the time here and in UTC
  wonderwall:clock tenths   the same, to the tenth of a second
  wonderwall:countdown TIME hours, minutes, seconds and hundredths to TIME
                            (2026-12-24 18:00, 24.12.2026 18:00 or 18:00, local
                            time), white, yellow, then red over the last hour
  wonderwall:incidents      a "days without incidents" sign; a note on it says 0
  wonderwall:globe OPTION.. the Earth, drawn as lines, turning, with the pins of
                            pins.json (in this folder). Options: rotate=6
                            (degrees a second, 0 = still), focus=LAT,LON,
                            zoom=1 (0.5 to 8), pins=FILE. A pin:
                            {"name": "Oslo", "lat": 59.91, "lon": 10.75,
                             "color": "red", "status": "ok|warn|alert"}
  wonderwall:rss URL ...    news from RSS or Atom feeds: a ticker in a low cell,
                            one story at a time in a bigger one

Two cells with the same browser need separate profile folders
(--user-data-dir= for Chrome and Edge); settings.json already has them,
under {data}: the user's own folder, which WonderWall fills in. Do not use
/tmp or C:\ProgramData for them: other users can get at those.


TV and sound (Mac)
------------------

On the Mac WonderWall shows web pages itself. A video's fullscreen button
fills its cell, not the screen; Esc in that cell leaves it. The TV channels
in settings.json carry --wonderwall-video-fullscreen: their video fills the
cell by itself (cookie questions are rejected, the play button pressed).

Every web cell starts muted, and only one can be heard. A cell that plays
sound shows a speaker in its top left corner: click it to hear that cell
(the others go quiet), click it again to mute it.

A cell a little off the shape of the video in it glides until the video
fits, and a note at the bottom says so. It is not saved: press F10 and
Save to keep it, or Discard.


A screen of its own (Ubuntu, optional)
--------------------------------------

For a screen that shows only WonderWall: sudo ./install.sh copies this folder
to /opt/WonderWall (owned by root, so the app catalog and the applets in
apps/ cannot be changed from the screen) and adds the login session
"WonderWall" (the cog on the login screen). That session has no desktop behind WonderWall; the layout and the
log are then in ~/.config/wonderwall. sudo ./uninstall.sh (or sudo ./install.sh --remove) takes both
away again. Without sudo, use ./start.sh in the desktop.
