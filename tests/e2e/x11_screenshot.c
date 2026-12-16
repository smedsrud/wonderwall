/* Test helper: save the whole X screen as a binary PPM (P6). */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>

static unsigned channel(unsigned long pixel, unsigned long mask)
{
    if (!mask)
        return 0;
    int shift = __builtin_ctzl(mask);
    unsigned long max = mask >> shift;
    return (unsigned)(((pixel & mask) >> shift) * 255 / max);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: x11_screenshot OUT.ppm\n");
        return 2;
    }
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy)
        return 1;
    int screen = DefaultScreen(dpy);
    unsigned w = (unsigned)DisplayWidth(dpy, screen), h = (unsigned)DisplayHeight(dpy, screen);
    XImage *image = XGetImage(dpy, RootWindow(dpy, screen), 0, 0, w, h, AllPlanes, ZPixmap);
    if (!image)
        return 1;
    Visual *v = DefaultVisual(dpy, screen);
    FILE *out = fopen(argv[1], "wb");
    if (!out)
        return 1;
    fprintf(out, "P6\n%u %u\n255\n", w, h);
    for (unsigned y = 0; y < h; ++y)
        for (unsigned x = 0; x < w; ++x) {
            unsigned long p = XGetPixel(image, (int)x, (int)y);
            unsigned char rgb[3] = {(unsigned char)channel(p, v->red_mask),
                                    (unsigned char)channel(p, v->green_mask),
                                    (unsigned char)channel(p, v->blue_mask)};
            fwrite(rgb, 1, 3, out);
        }
    fclose(out);
    XDestroyImage(image);
    XCloseDisplay(dpy);
    return 0;
}
