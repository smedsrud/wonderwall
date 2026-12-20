# Requirements and platform constraints

## Confirmed product requirements

- Product name: WonderWall.
- Native desktop application; no browser UI or iframe. Changed since: web content is shown by real browsers in the cells, and on the Mac (development platform) by WonderWall's own WebKit view; applets are web pages in such browsers (see applets.md).
- Shared C++ codebase for Windows and Ubuntu Linux. macOS is a development/feasibility platform.
- Changed since: no Qt. The product uses only the C++ standard library and the OS (Win32, libX11, AppKit); the old Qt shell is an optional development POC.
- C++20, CMake, and Ninja.
- JSON profiles/settings; no SQL or database.
- Configurable rows and columns, merged cells, and direct divider dragging.
- Selecting an application for a cell should launch it for that cell.
- Each cell has a dedicated stop/exit action. Running state should be evident without a separate manually maintained status field.
- No URL field or browser-specific controls. A browser manages its own navigation.
- STØY is an opaque visual mask over the entire WonderWall display, including Admin View. F10 is the recovery route to Admin View.
- The production Ubuntu machine is dedicated to WonderWall and is offline. Installation dependencies must be prepared for offline transfer.

## Non-goals

- Screenshot mirroring of external windows.
- Embedded browser engine on Windows and Ubuntu (the Mac's WebKit view is a development-platform exception).
- Database-backed configuration.
- Assuming arbitrary external windows can be embedded on every desktop platform.

## Platform constraints to prove

### Windows

Native HWND reparenting and positioning may work for selected applications, but it is not universal. Test focus, keyboard/mouse input, DPI scaling, multiple windows, elevation boundaries, and applications that reject reparenting.

### macOS

Public macOS APIs do not provide a general supported way to reparent arbitrary third-party NSWindow instances as child views of another program's window. Accessibility-based positioning is not equivalent to true embedding. Treat macOS as a feasibility test, not proof of Windows/Linux support.

### Ubuntu Linux / Wayland

Standard Wayland intentionally restricts arbitrary clients from enumerating, moving, resizing, or reparenting other clients' windows. A normal fullscreen window under GNOME Wayland cannot guarantee appliance-like kiosk isolation. Investigate a controlled kiosk session/compositor and supported application-launch/surface-management strategy before committing to architecture.

## Privacy and kiosk notes

The STØY layer is a visual privacy mask, not a security boundary by itself. When enabled, the implementation must ensure underlying application content is not visible through transparency or stale frames. For stronger privacy, consider stopping or suspending source rendering where supported.

A dedicated kiosk session should prevent unrelated desktop UI and overlays, and should supervise WonderWall so it can restart after failure. These requirements need target-machine validation.

## Reliability expectations

- Validate profile data before applying it; reject or safely repair invalid geometry and overlapping cells.
- Save profiles atomically to avoid corruption on power loss.
- Handle missing executables, launch failures, unexpected process exit, and multiple windows deterministically.
- Pin dependency versions and upgrade deliberately.
- Do not claim platform support until a repeatable test has passed on that platform.
