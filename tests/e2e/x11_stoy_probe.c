/* Test helper for STOY hardening.
 *   x11_stoy_probe popup SECONDS  - map an override-redirect window (like a
 *                                   menu or notification) and keep raising it
 *   x11_stoy_probe grabbed        - exit 0 if another client holds the keyboard
 */
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy || argc < 2)
        return 2;
    Window root = DefaultRootWindow(dpy);
    if (strcmp(argv[1], "grabbed") == 0) {
        int result = XGrabKeyboard(dpy, root, False, GrabModeAsync, GrabModeAsync, CurrentTime);
        if (result == GrabSuccess)
            XUngrabKeyboard(dpy, CurrentTime);
        XCloseDisplay(dpy);
        return result == AlreadyGrabbed ? 0 : 1;
    }
    if (strcmp(argv[1], "popup") == 0 && argc == 3) {
        XSetWindowAttributes attrs;
        attrs.override_redirect = True;
        attrs.background_pixel = WhitePixel(dpy, DefaultScreen(dpy));
        Window w = XCreateWindow(dpy, root, 100, 100, 300, 200, 0, CopyFromParent, InputOutput,
                                 CopyFromParent, CWOverrideRedirect | CWBackPixel, &attrs);
        XStoreName(dpy, w, "sneaky popup");
        XMapRaised(dpy, w);
        int rounds = atoi(argv[2]) * 10;
        for (int i = 0; i < rounds; ++i) {
            XRaiseWindow(dpy, w);
            XFlush(dpy);
            usleep(100000);
        }
        XCloseDisplay(dpy);
        return 0;
    }
    return 2;
}
