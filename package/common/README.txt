WonderWall
==========

This folder is complete: the program and everything it reads.

  wonderwall / wonderwall.exe   the program
  start.sh / start.cmd          starts it with the files below
  profile.json                  the layout and the app in every cell
  settings.json                 the app catalog (what Admin View offers)
  logo.png                      shown in cells without an app
  scramble-v1.png .. scramble-v3.png    scramble pictures (optional; "scramble on v1")
  scramble-v4.txt               the text of the scramble crawl ("scramble on v4")
  wonderwall.log                written while it runs

Copy the whole folder to the machine (for example /opt/wonderwall or
C:\WonderWall) rather than running it from the stick: WonderWall saves the
profile and its log next to itself.

Ubuntu: WonderWall is the window manager, so it cannot start inside the
desktop ("another window manager is already running"). Install it as a
login session instead; nothing is downloaded:
  sudo ./install.sh        then log out, choose "WonderWall" under the cog
                           on the login screen and log in
  sudo ./install.sh --remove
The layout and log are then in ~/.config/wonderwall.

Change it from a terminal, also over SSH:
  wonderwall --profile profile.json config help
  wonderwall --profile profile.json --send "scramble on v1"

Keys: F9 scrambles the whole screen; then 0 is TV static, 1 .. 3 the
pictures and 4 the text crawl. Single cells: Admin View, "Scramble this
cell" (off, static, v1 .. v4), then Save; or "config scramble 2 v4". F10 opens Admin View.
