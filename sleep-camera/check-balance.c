// Inspect only aggregate channel levels in the central fifth of the preview.
#define F11_REAR
#define main camera_main
#include "viewfinder.c"
#undef main
#include <stdio.h>

int main(void)
{
    build_color();
    for (frames=0; fread(raw,1,sizeof(raw),stdin)==sizeof(raw); frames++) {
        if (frames%6) continue;
        convert();
        unsigned n=0, high=0, low=0, r=0,g=0,b=0;
        for(int y=H*2/5; y<H*3/5; y+=4)
            for(int x=W*2/5; x<W*3/5; x+=4) {
                if(raw[y][x]>=245) {high++; continue;}
                if(raw[y][x]<40) {low++; continue;}
                guint32 pixel=rgb[x/4][PW-1-y/4];
                r += pixel>>16; g += (pixel>>8)&255; b += pixel&255; n++;
            }
        if(!n) continue;
        printf("%u AWB %d %.2f %.2f center RGB %.1f %.1f %.1f usable %u bright %u dark %u\n",frames,measured,red_gain,blue_gain,(double)r/n,(double)g/n,(double)b/n,n,high,low);
    }
    return !frames;
}
