/* Test helper for STOY hardening.
 *   x11_stoy_probe popup SECONDS  - map an override-redirect window (like a
 *                                   menu or notification) and keep raising it
 *   x11_stoy_probe grabbed        - exit 0 if another client holds the keyboard
 *   x11_stoy_probe noise X Y W H  - exit 0 if the area shows changing static
 *                                   (many grey levels, different 150 ms later)
 *   x11_stoy_probe near|far X Y W H R G B TOL
 *                                 - print how many pixels are within (near) or
 *                                   beyond (far) TOL of the colour R,G,B
 */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void rgb(XImage *image, int x, int y, int *r, int *g, int *b)
{
    unsigned long p = XGetPixel(image, x, y);
    *r = (int)((p >> 16) & 0xff);
    *g = (int)((p >> 8) & 0xff);
    *b = (int)(p & 0xff);
}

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
    if (strcmp(argv[1], "noise") == 0 && argc == 6) {
        int x = atoi(argv[2]), y = atoi(argv[3]), w = atoi(argv[4]), h = atoi(argv[5]);
        XImage *a = XGetImage(dpy, root, x, y, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
        usleep(150000);
        XImage *b = XGetImage(dpy, root, x, y, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
        if (!a || !b)
            return 2;
        int seen[256] = {0}, distinct = 0, changed = 0, samples = 0;
        for (int j = 0; j < h; j += 7) {
            for (int i = 0; i < w; i += 11) {
                int r, g, bl, r2, g2, b2;
                rgb(a, i, j, &r, &g, &bl);
                rgb(b, i, j, &r2, &g2, &b2);
                if (!seen[r]++)
                    ++distinct;
                changed += r != r2;
                ++samples;
            }
        }
        printf("distinct=%d changed=%d/%d\n", distinct, changed, samples);
        return distinct > 32 && changed * 2 > samples ? 0 : 1;
    }
    if ((strcmp(argv[1], "near") == 0 || strcmp(argv[1], "far") == 0) && argc == 10) {
        int x = atoi(argv[2]), y = atoi(argv[3]), w = atoi(argv[4]), h = atoi(argv[5]);
        int R = atoi(argv[6]), G = atoi(argv[7]), B = atoi(argv[8]), tol = atoi(argv[9]);
        XImage *image = XGetImage(dpy, root, x, y, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
        if (!image)
            return 2;
        int near = 0, total = 0;
        for (int j = 0; j < h; ++j) {
            for (int i = 0; i < w; ++i) {
                int r, g, b;
                rgb(image, i, j, &r, &g, &b);
                near += abs(r - R) + abs(g - G) + abs(b - B) <= tol;
                ++total;
            }
        }
        printf("%d\n", strcmp(argv[1], "near") == 0 ? near : total - near);
        return 0;
    }
    return 2;
}
