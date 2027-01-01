// SPDX-License-Identifier: GPL-2.0
// F11 CAMSV, packed 8-bit Bayer rows. Rear builds also support JPEG capture.
#include <gtk/gtk.h>
#include <poll.h>
#include <stdatomic.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <math.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/videodev2.h>

#ifdef F11_REAR
#define APP_TITLE "F11 Rear Camera"
#define APP_ID "f11-rear"
#define BAYER_FORMAT V4L2_PIX_FMT_SGBRG8
enum { W = 2000, H = 1500 };
#else
#define APP_TITLE "F11 Front Camera"
#define APP_ID "f11-front"
#define BAYER_FORMAT V4L2_PIX_FMT_SGRBG8
enum { W = 2320, H = 1744 };
#endif
enum { PW = H/4, PH = W/4 };
static guint8 raw[H][W];
#ifndef F11_REAR
static guint8 lut[256];
#endif
static guint32 rgb[PH][PW];
static GtkWidget *window, *area;

static guint frames, draws;
static _Atomic gint64 last_frame;
static atomic_bool stopping;
static guint32 ready[PH][PW], display[PH][PW];
static GMutex lock;
static gboolean pending, pending_display;

#ifdef F11_REAR
#include "color.inc"
#include "focus.inc"
#endif

static gboolean present(gpointer unused)
{
    g_mutex_lock(&lock);
    memcpy(display, ready, sizeof(display));
    pending = FALSE;
    pending_display = TRUE;
    g_mutex_unlock(&lock);
    gtk_widget_queue_draw(area);
    return G_SOURCE_REMOVE;
}

static void convert(void)
{
#ifdef F11_REAR
    if (frames % 6 == 0) update_balance();
#endif
    // Average each 4x4 tile. Rear GBRG exchanges red and blue with front GRBG.
    for (int y = 0; y < H; y += 4)
        for (int x = 0; x < W; x += 4) {
            int r = 0, g = 0, b = 0;
            for (int j = y; j < y+4; j += 2)
                for (int i = x; i < x+4; i += 2) {
                    r += raw[j][i+1];
                    g += raw[j][i] + raw[j+1][i+1];
                    b += raw[j+1][i];
                }
#ifdef F11_REAR
            rgb[x/4][PW - 1 - y/4] = render(&preview_color, (b+2)/4, (g+4)/8, (r+2)/4);
#else
            rgb[PH - 1 - x/4][PW - 1 - y/4] = (lut[r/4] << 16) | (lut[g/8] << 8) | lut[b/4];
#endif
        }
}

static gboolean draw(GtkWidget *widget, cairo_t *cr, gpointer unused)
{
    double w = gtk_widget_get_allocated_width(widget);
    double h = gtk_widget_get_allocated_height(widget);
    double s = MIN(w/PW, h/PH);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_paint(cr);
    if (!pending_display && !draws) return TRUE;
    cairo_surface_t *img = cairo_image_surface_create_for_data(
        (unsigned char *)display, CAIRO_FORMAT_RGB24, PW, PH, PW*4);
    cairo_translate(cr, (w-PW*s)/2, (h-PH*s)/2);
    cairo_scale(cr, s, s);
    cairo_set_source_surface(cr, img, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_FAST);
    cairo_paint(cr);
    cairo_surface_destroy(img);
#ifdef F11_REAR
    focus_draw(cr);
#endif
    if (pending_display) draws++;
    pending_display = FALSE;
    return TRUE;
}

#include "capture.inc"

static gboolean check_visible(gpointer unused)
{
    if (g_get_monotonic_time() - last_frame > 5000000 ||
        !gtk_window_is_active(GTK_WINDOW(window))) {
        gtk_main_quit();
        return FALSE;
    }
    return TRUE;
}

int main(int argc, char **argv)
{
    g_set_prgname(APP_ID);
    g_set_application_name(APP_TITLE);
    gtk_init(&argc, &argv);
#ifdef F11_REAR
    build_color();
#else
    for (int i = 0; i < 256; i++)
        lut[i] = 255 * sqrt(MAX(i-16, 0)/239.0);
#endif
    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), APP_TITLE);
    gtk_window_set_default_size(GTK_WINDOW(window), 360, 640);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(window), box);
    area = gtk_drawing_area_new();
    gtk_box_pack_start(GTK_BOX(box), area, TRUE, TRUE, 0);
    GtkWidget *close_button = gtk_button_new_with_label("Close camera");
    gtk_widget_set_size_request(close_button, -1, 56);
    gtk_box_pack_end(GTK_BOX(box), close_button, FALSE, FALSE, 0);
    g_signal_connect(close_button, "clicked", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(area, "draw", G_CALLBACK(draw), NULL);
#ifdef F11_REAR
    video_path = argc > 1 ? argv[1] : NULL;
    photo_status = gtk_label_new("12 MP · Tap preview to focus");
    gtk_box_pack_start(GTK_BOX(box), photo_status, FALSE, FALSE, 6);
    shutter = gtk_button_new_with_label("Take photo");
    gtk_widget_set_size_request(shutter, -1, 64);
    gtk_box_pack_start(GTK_BOX(box), shutter, FALSE, FALSE, 4);
    g_signal_connect(shutter, "clicked", G_CALLBACK(take_photo), NULL);
    gtk_widget_add_events(area, GDK_BUTTON_PRESS_MASK);
    g_signal_connect(area, "button-press-event", G_CALLBACK(focus_tap), NULL);
#endif
    gtk_widget_show_all(window);
    gtk_window_present(GTK_WINDOW(window));
    last_frame = g_get_monotonic_time();
    if (argc < 2 || !start_camera(argv[1], W, H)) {
        perror("Starting CAMSV");
        return 1;
    }
    if (argc > 2) limit = g_ascii_strtoull(argv[2], NULL, 10);
#ifdef F11_REAR
    if (argc > 3 && argv[3][0]) {
        lens = open(argv[3], O_RDWR | O_CLOEXEC);
        if (lens < 0) perror("Opening focus motor");
        else {
            af.previous = FAR_POS;
            focus_request(PW/2, PH/2);
        }
    }
#endif
#ifdef F11_SHUTTER_TEST
    // Only the dedicated test build can trigger the shutter automatically.
    if (!g_str_has_prefix(g_get_home_dir(), "/run/user/1000/photo-test.")) return 2;
    gtk_button_clicked(GTK_BUTTON(shutter));
#endif
    GThread *thread = g_thread_new("capture", capture_loop, NULL);
    g_timeout_add_seconds(3, check_visible, NULL);
    gtk_main();
    stopping = TRUE;
    g_thread_join(thread);
#ifdef F11_REAR
    if (lens >= 0) close(lens);
    if (encoder) g_thread_join(encoder);
#endif
    release_camera();
    if (frames > 1 && last_frame > start_time)
        g_printerr("%u frames, %u draws, %u skipped, %.1f fps, %.2f ms conversion\n",
                   frames, draws, dropped, (frames-1)*1e6/(last_frame-start_time),
                   conversion_us/1000.0/frames);
    return draws ? 0 : 1;
}
