// SPDX-License-Identifier: GPL-2.0
#define F11_REAR
#define main camera_main
#include "viewfinder.c"
#undef main
#include <assert.h>

static void fill(int r, int g, int b)
{
    for (int y=0; y<H; y+=2)
        for (int x=0; x<W; x+=2) {
            raw[y][x] = raw[y+1][x+1] = g;
            raw[y+1][x] = r;
            raw[y][x+1] = b;
        }
}

int main(void)
{
    build_color();
    fill(16,16,16);
    convert();
    assert(!measured && !rgb[0][0]);
    fill(48,80,64);
    convert();
    assert(measured && red_gain == 2 && fabs(blue_gain-4.0/3) < 0.01);
    Color shot = preview_color;
    guint32 neutral = render(&shot,48,80,64);
    assert(rgb[0][0] == neutral && neutral == (neutral&255)*0x010101);
    fill(80,96,48);
    update_balance();
    assert(red_gain < 2 && red_gain > 1.7 && blue_gain < 1.7);
    for (int i=0; i<40; i++) update_balance();
    assert(fabs(red_gain-1.25)<0.001 && fabs(blue_gain-2.5)<0.001);
    assert(render(&shot,48,80,64) == neutral);
    assert(render(&preview_color,48,80,64) != neutral);
    Color stable = preview_color;
    fill(255,255,255); update_balance();
    fill(19,21,18); update_balance();
    fill(210,50,24); update_balance();
    assert(!memcmp(&stable,&preview_color,sizeof(stable)));
    // A well-exposed neutral patch should outweigh a dim, tinted background.
    fill(28,32,26);
    for (int y=0; y<H/4; y+=2)
        for (int x=0; x<W; x+=2) {
            raw[y][x] = raw[y+1][x+1] = 112;
            raw[y+1][x] = 64;
            raw[y][x+1] = 80;
        }
    measured = FALSE;
    update_balance();
    assert(measured && red_gain == 2 && blue_gain == 1.5);
    for (int i=1; i<256; i++) assert(tone(i)>=tone(i-1));
}
