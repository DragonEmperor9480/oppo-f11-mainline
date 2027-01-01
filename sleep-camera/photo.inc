// SPDX-License-Identifier: GPL-2.0
// F11 still capture. The focus FD stays open across sensor mode changes.
enum { PHOTO_W = 4000, PHOTO_H = 3000 };
static const char *video_path;
static GtkWidget *shutter, *photo_status;
static atomic_bool photo_request, photo_busy;
static GThread *encoder;

static gboolean saved(gpointer msg)
{
    if (!stopping) {
        gtk_label_set_text(GTK_LABEL(photo_status), msg);
        gtk_widget_set_sensitive(shutter, TRUE);
        photo_busy = FALSE;
#ifdef F11_SHUTTER_TEST
        static unsigned completed;
        if (++completed < 2) gtk_button_clicked(GTK_BUTTON(shutter));
#endif
    }
    return G_SOURCE_REMOVE;
}

static void report_photo(char *msg)
{
    g_printerr("%s\n", msg);
    g_idle_add_full(G_PRIORITY_DEFAULT, saved, msg, g_free);
}

static void take_photo(GtkButton *button, gpointer unused)
{
    if (atomic_exchange(&photo_busy, TRUE)) return;
    gtk_widget_set_sensitive(shutter, FALSE);
    gtk_label_set_text(GTK_LABEL(photo_status), "Capturing 12 MP…");
    photo_request = TRUE;
}

// Interpolate the missing channels at each GBRG site. Reflect at the edges
// to keep the Bayer phase. Rotate clockwise as in the portrait preview.
static GdkPixbuf *demosaic(const guint8 *src, const Color *color)
{
    GdkPixbuf *out = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, PHOTO_H, PHOTO_W);
    if (!out) return NULL;
    int stride = gdk_pixbuf_get_rowstride(out);
    guint8 *dst = gdk_pixbuf_get_pixels(out);
    for (int y=0; y<PHOTO_H; y++) {
        const guint8 *row = src + y*PHOTO_W;
        const guint8 *up = row + (y ? -PHOTO_W : PHOTO_W);
        const guint8 *down = row + (y+1 < PHOTO_H ? PHOTO_W : -PHOTO_W);
        for (int x=0; x<PHOTO_W; x++) {
            int l = x ? x-1 : 1;
            int r = x+1 < PHOTO_W ? x+1 : x-1;
            int h = row[l]+row[r], v = up[x]+down[x];
            int red, green, blue;
            if ((x ^ y) & 1) {
                int opposite = (up[l]+up[r]+down[l]+down[r]+2)/4;
                red = (y&1) ? row[x] : opposite;
                blue = (y&1) ? opposite : row[x];
                green = (h+v+2)/4;
            } else {
                green = row[x];
                red = ((y&1) ? h+1 : v+1)/2;
                blue = ((y&1) ? v+1 : h+1)/2;
            }
            guint8 *p = dst + x*stride + 3*(PHOTO_H-1-y);
            guint32 pixel = render(color, red, green, blue);
            p[0]=pixel>>16; p[1]=pixel>>8; p[2]=pixel;
        }
    }
    return out;
}

typedef struct {
    Color color;
    guint8 *raw;
} Photo;

static gpointer save_jpeg(gpointer data)
{
    Photo *photo = data;
    GdkPixbuf *image = demosaic(photo->raw, &photo->color);
    g_free(photo->raw);
    g_free(data);
    if (!image) {
        report_photo(g_strdup("Unable to allocate photo"));
        return NULL;
    }
    GDateTime *now = g_date_time_new_now_local();
    char *name = g_date_time_format(now, "IMG_%Y%m%d_%H%M%S_%f.jpg");
    g_date_time_unref(now);
    char *dir = g_build_filename(g_get_home_dir(), "Pictures", "Camera", NULL);
    char *path = g_build_filename(dir, name, NULL);
    char *tmp = g_build_filename(dir, ".capture-XXXXXX", NULL);
    GError *error = NULL;
    gboolean ok = FALSE;
    if (g_mkdir_with_parents(dir, 0700) == 0) {
        int fd = g_mkstemp(tmp);
        if (fd >= 0) {
            close(fd);
            if (gdk_pixbuf_save(image, tmp, "jpeg", &error, "quality", "95", NULL))
                ok = link(tmp, path) == 0;
            unlink(tmp);
        }
    }
    if (error) {
        g_printerr("JPEG: %s\n", error->message);
        g_error_free(error);
    }
    g_object_unref(image);
    report_photo(g_strdup(ok ? "Saved to Pictures/Camera" : "Could not save photo"));
    g_free(tmp); g_free(path); g_free(dir); g_free(name);
    return NULL;
}

static gboolean configure_mode(const char *script)
{
    char *args[] = { "timeout", "5", "bash", (char *)script, "--configure-only", NULL };
    int status;
    return g_spawn_sync(NULL, args, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL,
                        NULL, NULL, &status, NULL) && g_spawn_check_wait_status(status, NULL);
}

static guint8 *read_photo(void)
{
    struct pollfd f = { .fd = camera, .events = POLLIN };
    gint64 deadline = g_get_monotonic_time() + 2500000;
    unsigned valid = 0;
    while (!stopping && g_get_monotonic_time() < deadline) {
        struct v4l2_plane plane = {0};
        struct v4l2_buffer buf = { .type = type, .memory = V4L2_MEMORY_MMAP,
            .length = 1, .m.planes = &plane };
        int n = poll(&f, 1, 200);
        if (n < 0 && errno == EINTR) continue;
        if (!n) continue;
        if (n < 0 || camera_ioctl(VIDIOC_DQBUF, &buf)) break;
        if (buf.index >= G_N_ELEMENTS(buffers) || plane.data_offset ||
            plane.bytesused > buffers[buf.index].length) break;
        if (!(buf.flags & V4L2_BUF_FLAG_ERROR) &&
            plane.bytesused == PHOTO_W*PHOTO_H && ++valid == 4)
            return g_memdup2(buffers[buf.index].ptr, PHOTO_W*PHOTO_H);
        if (camera_ioctl(VIDIOC_QBUF, &buf)) break;
    }
    return NULL;
}

static gboolean capture_photo(void)
{
    if (encoder) { g_thread_join(encoder); encoder = NULL; }
    gint64 start = g_get_monotonic_time();
    release_camera();
    guint8 *shot = NULL;
    if (configure_mode("./test-photo") && start_camera(video_path, PHOTO_W, PHOTO_H))
        shot = read_photo();
    release_camera();
    gboolean restored = configure_mode("./test-rear") &&
                        !stopping && start_camera(video_path, W, H);
    last_frame = g_get_monotonic_time();
    g_printerr("Still mode round trip %.0f ms\n", (last_frame-start)/1000.0);
    if (shot) {
        Photo *photo = g_new(Photo, 1);
        *photo = (Photo){ .color = preview_color, .raw = shot };
        encoder = g_thread_new("jpeg", save_jpeg, photo);
    } else
        report_photo(g_strdup("Capture failed · try again"));
    return restored;
}
