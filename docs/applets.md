# Applets

An applet is a web page that WonderWall shows in a cell: a folder under
`apps/`, next to `settings.json` (the app catalog), with an `index.html`. New tools for the wall
are made as applets, so changing one does not mean building WonderWall for
three platforms again.

```
WonderWall/
  profile.json
  settings.json
  apps/
    example/
      index.html     the page (required)
      app.json       what WonderWall should know about it (optional)
      ...            anything the page loads: .js, .css, pictures, data
```

## Where apps/ is

Next to `settings.json`, the allowlist, not next to the profile: where the
catalog is locked down, the applets are too.

| Started with | `profile.json`, `wonderwall.log` (the layout; Admin View saves it) | `settings.json` and `apps/` (the catalog and the applets: the allowlist) |
|---|---|---|
| `start.sh` / `start.cmd`, or `wonderwall --profile …` (a folder on disk or a USB stick; Windows, Mac, Ubuntu) | the WonderWall folder | the WonderWall folder (`--settings` elsewhere: next to that file) |
| The Ubuntu login session (`sudo ./install.sh`, then `session.sh`) | `~/.config/wonderwall/`, the user's own | `/opt/WonderWall/`, owned by root: the screen's user cannot change them |

With `--settings /some/where/settings.json`, it is `/some/where/apps/`.
`sudo ./install.sh` copies the delivered applets to `/opt/WonderWall/apps/`
(each replaces the one of its name; applets added there stay), owned by root
and only readable for others. To add one there: `sudo cp -R myapplet
/opt/WonderWall/apps/`, then approve it. Approving writes `settings.json`, so
in the session that is done as root, by editing the file (see below), or by
running Admin View from a folder copy.

## An applet is an ordinary web page

Nothing in an applet has to know about WonderWall. It is developed and tested
in any browser: open `index.html`, add `?cell=1&zoom=2` to the address to see
what WonderWall would pass it. An applet can live in a repository of its own
and be copied into `apps/`; WonderWall's side of the contract is all on this
page.

## app.json

All fields are optional. Anything else in the file is refused (the applet
shows as broken in Admin View), so a typo is noticed rather than ignored.

| Field | Type | Meaning |
|---|---|---|
| `name` | text, ≤ 200 | The name in Admin View when it is approved (default: the folder's name) |
| `group` | text, ≤ 200 | Its tab in the app list, when Admin View's group field is left empty |
| `description` | text, ≤ 1000 | What it does |
| `network` | true/false | May reach the network (default false: no network at all) |

## What the page gets

- **Its cell**: the browser window fills the cell; the page should fill the
  window (`html, body { height: 100% }`) and follow `resize`.
- **Its options and its cell number**, as the page's query: the catalog entry
  `["wonderwall:applet", "globe", "zoom=2", "focus=59.9,10.7"]` in cell 3 opens
  `index.html?zoom=2&focus=59.9,10.7&cell=3`. Options are set in Admin View
  (Edit sources: the folder, then `key=value` words).
- **Its own browser profile per cell**: `localStorage` and IndexedDB survive a
  restart of the cell, and two cells running the same applet do not share them.

## What the page does not get

- **No network**, unless `app.json` has `"network": true`: the browser is
  started with every address going to a closed port. Admin View says when an
  applet asks for the network.
- **No other local files**: the page loads its own files with `<script src>`,
  `<link>` and `<img>`, but the browser refuses `fetch()` and XMLHttpRequest of
  `file://` addresses. Put data in a `.js` file (`const pins = [...]`).
- **No pop-up windows**: `window.open` and new windows are blocked, so nothing
  can cover the wall.
- **No other cells**: applets in different cells do not share storage or
  channels. Talking between cells may come later as a deliberate, described
  feature.
- **Nothing of WonderWall**: the page runs in the browser's sandbox, in a
  process of its own; it cannot reach WonderWall, its files or its settings.

## Approval: an applet in apps/ does not run by being there

The catalog in `settings.json` is the allowlist, and an applet is in it only
once it is approved:

1. Put the folder in `apps/`.
2. Admin View → **Edit sources...** says which applets in `apps/` are new.
   **+ New source**, **Type: Applet**, write the folder's name (and any
   options), **Save new source**.
3. Put it in a cell as any other app, and **Save**.

Approving stores the folder's SHA-256 (every file's path, size and bytes) in
the catalog entry:

```json
{ "id": "example-applet", "name": "Example applet", "group": "Applets",
  "command": ["wonderwall:applet", "example"],
  "sha256": "3f1c…" }
```

When a cell starts, WonderWall hashes the folder again. If anything was
changed, added or removed since the approval, the cell does not start and
says why; Admin View shows "changed since it was approved", and **Save
source** approves the new version. So a file put into `apps/` cannot change
what an approved applet does without someone approving it again.

`"allowCatalogEdit": false` in `settings.json` removes Edit sources: applets
can then only be approved by writing the entry (and its hash) into the file.
`apps/` lies next to `settings.json` and should be as locked down as it:
`install.sh` installs both owned by root.

## How it runs

WonderWall makes the command when the cell starts: the browser and flags of
the catalog's first web page (so there must be one), `--app=file:///…/apps/
FOLDER/index.html?…`, its own `--user-data-dir` for the cell
(`…-applet-ID-cellN`), `--block-new-web-contents`, and without network
`--proxy-server=127.0.0.1:9 --proxy-bypass-list=<-loopback>
--host-resolver-rules="MAP * ~NOTFOUND"`. It is supervised, placed and
restarted like any other app.

Limits: at most 2000 files, 64 MB and 8 folder levels per applet; files
named `.DS_Store`, `Thumbs.db` and `desktop.ini` are not part of it.

## A browser per cell

Each applet is a browser of its own: typically 100–200 MB of memory. Light
things that run everywhere (the clock, the countdown) stay built in; applets
are for the rest.

## Later

- Each cell's CPU and memory in Admin View, and limits that restart or stop
  an applet that uses too much.
- A refresh interval per cell (pages and applets), or none.
- Talking between cells, if a real need for it appears.

See `apps/example/` in the package.
