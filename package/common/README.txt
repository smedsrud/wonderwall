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

Change it from a terminal, also over SSH:
  wonderwall --profile profile.json config help
  wonderwall --profile profile.json --send "scramble on v1"

Keys: F9 scrambles the cells marked in Admin View ("Scramble this cell",
then Save), or the whole screen when none is marked; Shift+F9 always the
whole screen. While the whole screen is scrambled, 0 is TV
static, 1 .. 3 the pictures and 4 the text crawl. F10 opens Admin View.
