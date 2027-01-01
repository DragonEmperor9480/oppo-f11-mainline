// Host-only test. Substitute a V4L2 lens and synthetic green-channel images.
#include <assert.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <stdarg.h>
static int position;
static int test_ioctl(int fd, unsigned long request, ...)
{
    va_list ap;
    va_start(ap, request);
    struct v4l2_control *c = va_arg(ap, struct v4l2_control *);
    va_end(ap);
    assert(request == VIDIOC_S_CTRL && c->id == V4L2_CID_FOCUS_ABSOLUTE);
    assert(c->value >= 119 && c->value <= 895);
    position = c->value;
    return 0;
}
#define ioctl test_ioctl
#define F11_REAR
#define main camera_main
#include "viewfinder.c"
#undef main
static void simulate(int x, int y, int peak, int move)
{
    focus_request(x, y);
    focus_frame();
    for (int n=0; n<100 && af_state==SWEEP; n++) {
        int amp = MAX(0, 90 - abs(position-peak)/3);
        if (move && af.verifying) amp=0;
        int cx=4*marker_y, cy=4*(PW-1-marker_x);
        for(int j=cy-124;j<cy+124;j++)
            for(int i=cx-124;i<cx+124;i++)
                raw[j][i] = 120 + ((i&4) ? amp : -amp);
        focus_frame();
    }
}
int main(void)
{
    lens = 3;
    af.previous = FAR_POS;
    simulate(PW/2, PH/2, 479, 0);
    assert(af_state == LOCKED && abs(position-479)<=12);
    int saved = position;
    simulate(0,0,-500,0);
    assert(af_state == UNCERTAIN && position==saved);
    simulate(PW,PH,640,1);
    assert(af_state == UNCERTAIN && position==saved);
    simulate(0,PH,895,0);
    assert(af_state == LOCKED && position==895);
    simulate(PW,0,119,0);
    assert(af_state == LOCKED && position==119);
}
