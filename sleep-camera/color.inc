// SPDX-License-Identifier: GPL-2.0
// Rear GBRG, 8-bit sensor samples. Only the capture thread updates balance.
enum { BLACK = 16 };
typedef struct {
    guint8 red[256], green[256], blue[256];
    int saturation;
} Color;
static Color preview_color;
static double red_gain = 1.65, blue_gain = 1.65;
static gboolean measured;

static guint8 tone(double signal)
{
    // Keep midtones close to sRGB, rolling off bright boosted channels.
    double x = MAX(signal, 0.0) / (255 - BLACK);
    if (x > 0.65) x = 1.0 - 0.35 * exp(-(x-0.65)/0.35);
    double value = x <= 0.0031308 ? 12.92*x : 1.055*pow(x, 1.0/2.4)-0.055;
    return (guint8)(255*value + 0.5);
}

static void build_color(void)
{
    for (int i = 0; i < 256; i++) {
        preview_color.red[i] = tone((i-BLACK)*red_gain);
        preview_color.green[i] = tone(i-BLACK);
        preview_color.blue[i] = tone((i-BLACK)*blue_gain);
    }
    preview_color.saturation = 40; // +15.6% chroma around display luma
}

static inline guint32 render(const Color *c, int red, int green, int blue)
{
    int r = c->red[red], g = c->green[green], b = c->blue[blue];
    int y = (54*r + 183*g + 19*b + 128) >> 8;
    r += (r-y)*c->saturation / 256;
    g += (g-y)*c->saturation / 256;
    b += (b-y)*c->saturation / 256;
    return (CLAMP(r,0,255)<<16) | (CLAMP(g,0,255)<<8) | CLAMP(b,0,255);
}

static double median_gain(const unsigned *hist, unsigned count)
{
    unsigned sum = 0;
    for (int i = 0; i < 256; i++) {
        sum += hist[i];
        if (sum > count/2) return i/64.0;
    }
    return 1.0;
}

static void update_balance(void)
{
    unsigned rh[256] = {0}, bh[256] = {0}, count = 0, total = 0;
    // Sparse 8x8 averages suppress pixel noise. Reject shadows, clipped
    // patches and implausible illuminants before taking robust medians.
    for (int y = 16; y <= H-8; y += 32)
        for (int x = 16; x <= W-8; x += 32) {
            int r = 0, g = 0, b = 0, peak = 0;
            for (int j = y; j < y+8; j += 2)
                for (int i = x; i < x+8; i += 2) {
                    r += raw[j+1][i];
                    g += raw[j][i] + raw[j+1][i+1];
                    b += raw[j][i+1];
                    peak = MAX(peak, MAX(MAX(raw[j][i], raw[j][i+1]),
                                         MAX(raw[j+1][i], raw[j+1][i+1])));
                }
            r -= 16*BLACK; b -= 16*BLACK; g = g/2 - 16*BLACK;
            if (peak >= 248 || g < 16*12 || MIN(r,b) < 16*5) continue;
            int rr = (64*g+r/2)/r, bb = (64*g+b/2)/b;
            if (rr < 55 || rr > 175 || bb < 55 || bb > 219 ||
                rr+bb < 145 || rr+bb > 310) continue;
            // Favor well-exposed surfaces over noisy shadows. Cap the
            // contribution so a few bright patches cannot dictate balance.
            unsigned weight = MIN(8, g/(16*16)+1);
            weight *= weight;
            rh[rr] += weight;
            bh[bb] += weight;
            total += weight;
            count++;
        }
    if (count < 48) return;
    double rate = measured ? 0.22 : 1.0;
    red_gain += rate*(median_gain(rh,total)-red_gain);
    blue_gain += rate*(median_gain(bh,total)-blue_gain);
    measured = TRUE;
    build_color();
    if (g_getenv("F11_COLOR_DEBUG") && frames % 30 == 0)
        g_printerr("AWB %u patches R %.3f G 1 B %.3f\n", count, red_gain, blue_gain);
}
