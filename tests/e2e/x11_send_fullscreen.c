/* Test helper: ask the window manager to make a window fullscreen, the way
 * browsers and video players do (EWMH _NET_WM_STATE client message). */
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: send_fullscreen WINDOW_ID\n");
        return 2;
    }
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy)
        return 1;
    XEvent event = {0};
    event.xclient.type = ClientMessage;
    event.xclient.window = (Window)strtoul(argv[1], NULL, 0);
    event.xclient.message_type = XInternAtom(dpy, "_NET_WM_STATE", False);
    event.xclient.format = 32;
    event.xclient.data.l[0] = 1; /* _NET_WM_STATE_ADD */
    event.xclient.data.l[1] = (long)XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    XSendEvent(dpy, DefaultRootWindow(dpy), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &event);
    /* Also try the blunt way: resize to the whole screen. */
    XMoveResizeWindow(dpy, event.xclient.window, 0, 0,
                      (unsigned)DisplayWidth(dpy, 0), (unsigned)DisplayHeight(dpy, 0));
    XCloseDisplay(dpy);
    return 0;
}
