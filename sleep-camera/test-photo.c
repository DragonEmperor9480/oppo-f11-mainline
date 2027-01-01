// SPDX-License-Identifier: GPL-2.0
// Host test for the rear still path. No camera or GTK display needed.
#define F11_REAR
#define main camera_main
#include "viewfinder.c"
#undef main
#include <assert.h>

int main(void)
{
    const guint8 colors[4][3] = {
        {230, 30, 55}, {12, 190, 60}, {10, 55, 245}, {130, 150, 170}
    };
    guint8 *src = g_malloc(PHOTO_W * PHOTO_H);
    Color identity = {0};
    for (int i = 0; i < 256; i++)
        identity.red[i] = identity.green[i] = identity.blue[i] = i;
    for (int y = 0; y < PHOTO_H; y++) {
        for (int x = 0; x < PHOTO_W; x++) {
            int q = 2 * (y >= PHOTO_H/2) + (x >= PHOTO_W/2);
            int channel = 1 + (x & 1) - (y & 1); // GB / RG
            src[y * PHOTO_W + x] = colors[q][channel];
        }
    }
    GdkPixbuf *out = demosaic(src, &identity);
    assert(out && gdk_pixbuf_get_width(out) == PHOTO_H);
    assert(gdk_pixbuf_get_height(out) == PHOTO_W);
    const guint8 *pixels = gdk_pixbuf_read_pixels(out);
    int stride = gdk_pixbuf_get_rowstride(out);
    // Clockwise rotation maps the bottom left quadrant to the top left.
    // Check all Bayer phases and outer edges, excluding blended seams.
    for (int y = 0; y < PHOTO_W; y++) {
        for (int x = 0; x < PHOTO_H; x++) {
            if (abs(2*x+1-PHOTO_H) <= 1 || abs(2*y+1-PHOTO_W) <= 1)
                continue;
            int q = 2 * (x < PHOTO_H/2) + (y >= PHOTO_W/2);
            assert(!memcmp(pixels + stride*y + 3*x, colors[q], 3));
        }
    }
    g_object_unref(out);
    g_free(src);
}
