# Security design

For anyone reviewing WonderWall before it is approved for use. It describes
what WonderWall trusts, what it does with each input, which controls are
built in, what the operator must set up, and the limits of the design.
Vulnerabilities are reported privately: see [SECURITY.md](../SECURITY.md).

## What WonderWall is, and is not

| | |
|---|---|
| Runs as | An ordinary program of the logged-in user. No service, no driver, no elevation, no setuid. It does not take over the OS: no auto-login, no changes to system settings (Ubuntu's optional login session is installed by an administrator with `sudo ./install.sh`). |
| Listens on the network | Nothing. No port, no IPC server, no remote API. Live control is a file or a FIFO on the same machine (below). |
| Fetches from the network | Only the news feeds configured in the catalog, and the feeds' logos and site icons. While Admin View edits a TV source: its stream's playlists (`.m3u8` only), to test it. The browsers in the cells fetch their own pages. |
| Downloads or runs code | Never. No updater, no plug-ins, no scripts. Programs started are only those in the catalog, as argument lists, without a shell. |
| Reports anything anywhere | Never. No telemetry, no crash upload. The log is a local file. |
| Dependencies in the product | The C++ standard library and the OS: Win32 (WinHTTP for feeds), libX11 and `curl` (feeds) on Ubuntu, AppKit/WebKit on the Mac. No third-party libraries. |

## Trust boundaries

| Who or what | Can do | Trusted for |
|---|---|---|
| Administrator (writes `settings.json` and `apps/`) | Decides which programs, web pages, feeds and applets may run at all | Everything: the catalog is the allowlist |
| Operator at the screen (keyboard and mouse) | Without the PIN: scramble (F9), and use the apps in the cells. With it, Admin View (F10): layout, which catalog app runs in which cell, restart, scramble, quit; with `"allowCatalogEdit": true` also editing and approving catalog entries, but programs only with `"allowCustomCommands": true` | Choosing among approved apps |
| The user account WonderWall runs as | Can change the profile, send live commands, read the log and the browser profiles | Same as WonderWall itself: there is no boundary between WonderWall and other programs of the same user |
| Other local users | Nothing, if the files are placed as recommended below | Nothing |
| News feeds and their servers | Deliver text and pictures that WonderWall parses and draws | Nothing: untrusted input |
| Web pages in browser cells | Whatever the browser allows them | Nothing: they run in the browser's own sandbox, in their own process |
| Applets (`apps/<folder>/`) | Run as a web page in a browser per cell | Only after approval, and only the exact approved version |

## Inputs and how each is handled

| Input | Source | Handling |
|---|---|---|
| `settings.json` (catalog) | Administrator | Strict JSON parser (no comments, duplicate keys or unknown fields; size and depth limits). A broken file **fails closed**: empty catalog, no custom commands, no catalog editing. |
| `profile.json` (layout) | Admin View, `wonderwall config`, the user | Strict JSON, validated like Admin View's Save (geometry, unique cells, length limits). A cell can only name a catalog app; its own `"command"` is refused unless the catalog says `"allowCustomCommands": true`. A broken profile falls back to the last good one. |
| Applets | `apps/` next to `settings.json` | Run only when approved: the catalog entry holds the SHA-256 of the folder (every file's path, size and bytes). Hashed again at every start; a changed, added or removed file stops the cell until approved again. The checked copy is what runs. Limits: 2000 files, 64 MB, 8 folder levels; links are not followed. See [applets.md](applets.md). |
| News feeds (RSS, Atom) | Network | Fetched by `curl` (Ubuntu), WinHTTP (Windows), NSURLSession (Mac): http and https only, also after redirects; https never redirects down to http; at most 8 MiB and 20 seconds in all. Parsed, in time proportional to its size, by WonderWall's own parser into plain text (markup removed, no scripts, nothing rendered as HTML). Fuzzed. |
| A feed's logo address | Network (inside the feed) | Fetched only from the feed's own site or domain, also after a redirect, over https when the feed is https, never from `file://` (unless the feed itself is a local file chosen by the administrator). |
| Redirects | Whoever serves a feed, logo or playlist | WonderWall checks every step itself, at most 5: never to `file://`, down to http, or to another machine by IP address or local name (`localhost`, `nas.local`, `intranet`). A public name whose DNS points into the network is not detected. |
| Stream playlists (HLS, `.m3u8`) | Network, while Admin View edits a TV source | Fetched like the news feeds (http and https, at most 8 MiB and 20 seconds), parsed by WonderWall's own parser (at most 2 MB), only to report on them: nothing in them is run or shown as HTML, a variant is fetched only from the stream's own host or one in `hosts=`, and the wall's own fetching never follows a playlist to its video. |
| Pictures (`logo.png`, `scramble-v1..3.png`, feed logos) | Files next to the profile, network | WonderWall's own PNG decoder with size limits (8192 px per side, 1024 px for feed logos). Fuzzed. |
| Fonts | TrueType files already on the system | WonderWall's own rasterizer with bounds checks. Fuzzed. |
| Live commands | `wonderwall --send`, the `--control` FIFO | A fixed, small command set (`start`, `stop`, `restart`, `scramble`, `status`, `quit`): no paths, no programs, no configuration. See below. |
| Command line and environment | Whoever starts WonderWall | Trusted (it is the user's own program). |

## Live control

`--send "LINE"` appends the line to `PROFILE.commands`; the running wall takes
the file within a second (Windows, Ubuntu, Mac). On Ubuntu and the Mac,
`--control PATH` also creates a FIFO there (mode 0600) and writes status to
`PATH.status`.

On Ubuntu and the Mac WonderWall takes `PROFILE.commands` only if it is an
ordinary file (not a link), owned by the user the wall runs as and not
writable by every user; anything else is ignored and logged. The status file
and the FIFO are created new, readable only by that user, and never through
a link. On Windows the inbox is protected by the permissions of the folder
the profile is in (below).

The commands can stop cells, quit the wall or turn the scramble off, but
cannot start anything that is not already in the profile, change the
configuration or reach files.

## Starting programs

- Only catalog entries (or, if explicitly allowed, a profile's own command).
- An argument list, started directly (`execvp` on Ubuntu and the Mac,
  `CreateProcessW` with each argument quoted on Windows): no shell, so no
  shell expansion or injection.
- Each cell is supervised: exit is noticed, restarts back off, and a cell
  that keeps crashing is stopped (crash-loop guard). On Windows each cell is
  in a Job Object, so its child processes end with it.

## Browser profiles: `{data}`

Every browser cell needs its own profile folder (`--user-data-dir`). The
delivered catalogs put them under `{data}`, which WonderWall replaces with
the user's own folder: `~/.local/state/wonderwall` (Ubuntu),
`~/Library/Application Support/WonderWall` (Mac), `%LOCALAPPDATA%\WonderWall`
(Windows). A profile folder holds cookies and sign-ins: it must not be in a
place other users can create or read, such as `/tmp` or `C:\ProgramData`.

## Applets: what they cannot do

Started with the flags of the catalog's first web page (Chrome, Chromium or
Edge), plus:

- no network unless `app.json` says `"network": true`: every address goes to
  a closed local proxy port, names do not resolve, and WebRTC may not send
  UDP past the proxy;
- with `"network": "options"`, only the hosts its catalog entry names (the
  host of each http(s) address among its options, and `hosts=`): they go
  straight, the rest as without network. No IP addresses, `localhost` or
  addresses with a user name. The TV applet plays streams this way, so a
  live channel no longer needs its web page (scripts, ads, trackers) in a
  cell;
- no pop-up windows (`--block-new-web-contents`);
- no reading of other local files (Chromium refuses `fetch()` of `file://`);
- their own browser profile per cell: no shared storage between cells.

On the Mac, applets and web cells are shown in WonderWall's own WebKit view;
without network every http(s) and ws(s) load is blocked there by content
rules (except to the hosts, with `"network": "options"`). Until this
change the offline rule used `a|b`, which WebKit's rules do not support:
the rule did not compile and an applet without network did not load at all
on the Mac (it failed closed, not open).

This isolation is made from the Chromium family's command-line flags and
WebKit's content blocking. It is not an OS sandbox around the browser, and
it does not apply to other browsers. Applets are therefore approved code,
not untrusted code.

## Files on disk

- Writes are atomic (a new temporary file, then rename) and readable only by
  the user (0600 on Ubuntu and the Mac). Temporary files are created new and
  never through a link.
- Reads take ordinary files only (no FIFOs or devices that could block),
  at most 32 MiB.
- Folder listings do not follow links.
- The log is made 0600 and never opened through a link (Ubuntu and the Mac).
- The log (`wonderwall.log`) records starts, stops, failures and every change
  to the profile and catalog. It contains no passwords (WonderWall has none),
  but it names the configured programs and addresses.

## Recommended deployment

1. **A user account for the wall**, not an administrator, used for nothing
   else. Never run WonderWall as root or Administrator.
2. **The catalog and applets read-only for that user.** On Ubuntu,
   `sudo ./install.sh` installs `settings.json` and `apps/` owned by root in
   `/opt/WonderWall`; the user's layout lives in `~/.config/wonderwall`. On
   Windows, place `settings.json` and `apps/` where only administrators can
   write.
3. **The profile folder writable only by the wall's user.** It holds the
   layout and the live-command inbox. Not on a shared or world-writable
   drive. A USB stick is for delivery: copy the folder to the machine.
4. **Set the catalog's switches explicitly:** `"allowCustomCommands": false`
   and `"allowCatalogEdit": false` (the delivered catalogs do; the second is
   also the default), so the catalog only changes by editing the file. A
   terminal or file manager in the catalog is a way out of the wall: the
   delivered catalogs have none. Without a `settings.json`
   at all, WonderWall runs in development mode and allows custom commands.
5. **Browser profiles under `{data}`**, as in the delivered catalogs.
6. **Restrict outgoing traffic** to the sites and feeds the wall shows, if
   the network allows it. Prefer https feeds: http feeds can be altered on
   the way.
7. **Remote administration over SSH with keys** (Ubuntu) or RDP/SSH as the
   organization requires. WonderWall adds no remote access of its own.
8. **Choose the PIN before the wall is left alone**: until there is one, the
   first to press F10 chooses it. `wonderwall config pin` sets it from a
   terminal. The keyboard still reaches the apps in the cells, so place it
   accordingly, or remove it.

## Build and supply chain

- No third-party code in the product; CMake is only the build tool.
- CI (GitHub Actions): every action pinned to a commit SHA, `contents: read`
  as the only permission, Dependabot for the actions.
- Every push: tests on Windows, Ubuntu and macOS; tests with AddressSanitizer,
  UndefinedBehaviorSanitizer and ThreadSanitizer; clang-tidy (bugprone, CERT,
  the Clang static analyzer; `.clang-tidy`), where every finding fails;
  fuzzing of the JSON/profile parser, Admin View input, the TrueType
  rasterizer, the feed parser and the PNG decoder;
  end-to-end tests with real browsers on Windows and Ubuntu.
- Hardened builds: stack protector, `_FORTIFY_SOURCE=3`, PIE, full RELRO,
  non-executable stack, stack-clash protection and CET (x86-64) or PAC/BTI
  (ARM64) on Ubuntu; Control Flow Guard, ASLR, DEP, CET and `/sdl` on Windows;
  stack protector, `_FORTIFY_SOURCE` and PIE on macOS.
- A checked standard library in every build, release too: indexes and sizes
  (`operator[]`, `front()`, `span` ...) are checked, and an out-of-range
  access stops the program (`_GLIBCXX_ASSERTIONS`, libc++ hardening,
  `_MSVC_STL_HARDENING`). `hardening_test` proves it on each platform.
- Format strings: `-Wformat=2`, and `-Werror=format-security` stops the build.
- Builds are CI artifacts named by run, branch and commit (`--version`).

## Limits of the design

Stated so a reviewer can weigh them; they follow from what WonderWall is,
not from errors in it.

- **The PIN is four digits**, against somebody at the keyboard: five tries,
  then a wait of 30 seconds, doubling to 5 minutes (counted again when
  WonderWall restarts). It is stored hashed in `admin.pin` next to the
  profile, but whoever can read that file can try all 10 000, and whoever can
  write it can replace it. It guards Admin View only, not the browsers' own
  shortcuts or, on the Mac, Cmd+Q.
- **The scramble is a visual mask**, not a security boundary: the apps keep
  running under it (they get no keys while it is on).
- **No boundary against the wall's own user account.** Any program running
  as that user can change the profile, send live commands and read the
  browser profiles. Keep that account for the wall.
- **Applet isolation is browser configuration**, not an OS sandbox (above).
- **Web pages in cells are as safe as the browser** that shows them;
  WonderWall does not filter or inspect them.
- **Windows: the live-command inbox and the profile are protected by folder
  permissions** (recommendation 3), not by checks in WonderWall.
- **Windows builds are not code-signed yet.** Until they are, verify where a
  build came from by its `--version` and the CI run.
- **macOS is a development platform**, not reviewed for production use.
