/* Test helper: ask the window manager to make a window fullscreen, the way
 * browsers and video players do (EWMH _NET_WM_STATE client message).
 * "send_fullscreen WINDOW off" asks it to leave fullscreen instead. */
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    const int off = argc == 3;
    if (argc != 2 && !(off && argv[2][0] == 'o')) {
        fprintf(stderr, "usage: send_fullscreen WINDOW_ID [off]\n");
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
    event.xclient.data.l[0] = off ? 0 : 1; /* _NET_WM_STATE_REMOVE / _ADD */
    event.xclient.data.l[1] = (long)XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    XSendEvent(dpy, DefaultRootWindow(dpy), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &event);
    /* Also try the blunt way: resize to the whole screen. */
    if (!off)
        XMoveResizeWindow(dpy, event.xclient.window, 0, 0,
                      (unsigned)DisplayWidth(dpy, 0), (unsigned)DisplayHeight(dpy, 0));
    XCloseDisplay(dpy);
    return 0;
}
