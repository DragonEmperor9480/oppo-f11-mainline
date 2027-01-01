#define main camera_main
#include "viewfinder.c"
#undef main
#include <assert.h>
int main(void) {
    for(int i=0;i<256;i++) lut[i]=i;
    for(int y=0;y<H;y++) for(int x=0;x<W;x++) raw[y][x]=(y/4*11+x/4)%256;
    convert();
    for(int y=0;y<PH;y++) for(int x=0;x<PW;x++)
        assert(rgb[y][x] == (((PW-1-x)*11+PH-1-y)%256)*0x010101u);
    return 0;
}
