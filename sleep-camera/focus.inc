// SPDX-License-Identifier: GPL-2.0
// Contrast AF for the 0x0600 GM1SP module. Only the capture thread moves the lens.
enum { FAR_POS = 119, NEAR_POS = 895, COARSE = 97, FINE = 24, ROI = 33 };
enum focus_state { IDLE, SWEEP, LOCKED, UNCERTAIN, OFFLINE };
static atomic_int target, af_state;
static int lens = -1;
static int marker_x = PW/2, marker_y = PH/2;
static _Atomic gint64 marker_time;

static struct {
    int x, y, pos, previous, best, step, end, wait, count;
    double peak, floor, total;
    gboolean verifying;
} af;

static void focus_request(int x, int y)
{
    marker_x = CLAMP(x, ROI, PW-ROI-1);
    marker_y = CLAMP(y, ROI, PH-ROI-1);
    marker_time = g_get_monotonic_time();
    atomic_store(&target, marker_y * PW + marker_x);
}

static gboolean focus_tap(GtkWidget *w, GdkEventButton *e, gpointer data)
{
    double width = gtk_widget_get_allocated_width(w);
    double height = gtk_widget_get_allocated_height(w);
    double scale = MIN(width/PW, height/PH);
    if (scale <= 0 || lens < 0) return FALSE;
    double x = (e->x - width/2) / scale + PW/2;
    double y = (e->y - height/2) / scale + PH/2;
    if (x < 0 || y < 0 || x >= PW || y >= PH) return FALSE;
    focus_request(x, y);
    return TRUE;
}

static void focus_draw(cairo_t *cr)
{
    int state = atomic_load(&af_state);
    if (state == IDLE || state == OFFLINE) return;
    if (state != SWEEP && g_get_monotonic_time() - marker_time > 3200000) return;
    cairo_set_line_width(cr, 1.8);
    if (state == LOCKED) cairo_set_source_rgb(cr, 0.25, 1, 0.42);
    else if (state == UNCERTAIN) cairo_set_source_rgb(cr, 1, 0.5, 0.1);
    else cairo_set_source_rgb(cr, 1, 0.88, 0.25);
    cairo_rectangle(cr, marker_x-ROI, marker_y-ROI, ROI*2, ROI*2);
    cairo_stroke(cr);
}

// Integrate gradients on the two green samples in each Bayer cell.
// Comparing like colors avoids mistaking the Bayer pattern for detail.
static inline int green(int x, int y)
{
    return raw[y][x] + raw[y+1][x+1];
}

static double sharpness(int px, int py)
{
    int cx = 4*py, cy = 4*(PW-1-px);
    double energy = 0, brightness = 0;
    for (int y = cy-120; y < cy+120; y += 2)
        for (int x = cx-120; x < cx+120; x += 2) {
            int dx = green(x+2,y) - green(x-2,y);
            int dy = green(x,y+2) - green(x,y-2);
            energy += dx*dx + dy*dy;
            brightness += MAX(4, green(x,y)-32);
        }
    return energy / brightness;
}

static gboolean move_lens(int pos)
{
    struct v4l2_control c = { .id = V4L2_CID_FOCUS_ABSOLUTE, .value = pos };
    if (ioctl(lens, VIDIOC_S_CTRL, &c) < 0) {
        perror("Lens position");
        atomic_store(&af_state, OFFLINE);
        return FALSE;
    }
    af.wait = abs(pos-af.pos) > 200 ? 4 : 2;
    af.pos = pos;
    af.count = 0;
    af.total = 0;
    return TRUE;
}

static void focus_frame(void)
{
    if (lens < 0 || atomic_load(&af_state) == OFFLINE) return;
    int point = atomic_exchange(&target, 0);
    if (point) {
        af.x = point % PW;
        af.y = point / PW;
        af.verifying = FALSE;
        af.step = COARSE;
        af.end = NEAR_POS;
        af.peak = -1;
        af.floor = G_MAXDOUBLE;
        atomic_store(&af_state, SWEEP);
        move_lens(FAR_POS);
        return;
    }
    if (atomic_load(&af_state) != SWEEP) return;
    if (af.wait > 0) { af.wait--; return; }
    af.total += sharpness(af.x, af.y);
    if (++af.count < 2) return;
    double score = af.total / af.count;
    if (g_getenv("F11_AF_DEBUG")) g_printerr("focus %d %.4f\n", af.pos, score);
    if (af.verifying) {
        // The subject may have moved between the sweep and the final position.
        gboolean ok = score >= af.peak * 0.75 && score > af.floor * 1.05;
        if (ok) af.previous = af.pos;
        else if (!move_lens(af.previous)) return;
        marker_time = g_get_monotonic_time() - 2000000;
        atomic_store(&af_state, ok ? LOCKED : UNCERTAIN);
        g_printerr("AF %s pos=%d contrast=%.3f..%.3f final=%.3f\n",
                   ok ? "locked" : "unstable", af.pos, af.floor, af.peak, score);
        return;
    }
    if (score > af.peak) { af.peak = score; af.best = af.pos; }
    af.floor = MIN(af.floor, score);
    if (af.pos + af.step <= af.end) {
        move_lens(af.pos + af.step);
        return;
    }
    if (af.step == COARSE && af.peak > af.floor * 1.06) {
        af.step = FINE;
        af.peak = -1;
        af.end = MIN(NEAR_POS, af.best + 3*FINE);
        move_lens(MAX(FAR_POS, af.best - 3*FINE));
        return;
    }
    if (af.peak > af.floor * 1.06) {
        af.verifying = TRUE;
        move_lens(af.best);
        return;
    }
    if (!move_lens(af.previous)) return;
    marker_time = g_get_monotonic_time() - 2000000;
    atomic_store(&af_state, UNCERTAIN);
    g_printerr("AF low contrast, retaining %d\n", af.previous);
}
