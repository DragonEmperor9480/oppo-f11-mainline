// Single-plane Bayer on the CAMSV multi-planar queue.
static struct {
    void *ptr;
    size_t length;
} buffers[4];
static int camera = -1;
static enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
static unsigned limit, dropped;
static gint64 start_time, conversion_us;

static int camera_ioctl(unsigned long op, void *data)
{
    int rc;
    do rc = ioctl(camera, op, data); while (rc < 0 && errno == EINTR);
    return rc;
}

static gboolean start_camera(const char *path, unsigned width, unsigned height)
{
    struct v4l2_format fmt = { .type = type };
    struct v4l2_pix_format_mplane *pix = &fmt.fmt.pix_mp;
    struct v4l2_requestbuffers req = {
        .count = G_N_ELEMENTS(buffers), .type = type, .memory = V4L2_MEMORY_MMAP
    };
    camera = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (camera < 0 || camera_ioctl(VIDIOC_G_FMT, &fmt)) return FALSE;
    if (pix->pixelformat != BAYER_FORMAT || pix->width != width ||
        pix->height != height || pix->num_planes != 1 ||
        pix->plane_fmt[0].bytesperline != width) {
        errno = EINVAL;
        return FALSE;
    }
    if (camera_ioctl(VIDIOC_REQBUFS, &req)) return FALSE;
    if (req.count < 2 || req.count > G_N_ELEMENTS(buffers)) {
        errno = ENOBUFS;
        return FALSE;
    }
    for (unsigned i = 0; i < req.count; i++) {
        struct v4l2_plane plane = {0};
        struct v4l2_buffer buf = { .type = type, .memory = V4L2_MEMORY_MMAP,
            .index = i, .length = 1, .m.planes = &plane };
        if (camera_ioctl(VIDIOC_QUERYBUF, &buf)) return FALSE;
        buffers[i].length = plane.length;
        buffers[i].ptr = mmap(NULL, plane.length, PROT_READ | PROT_WRITE,
                              MAP_SHARED, camera, plane.m.mem_offset);
        if (buffers[i].ptr == MAP_FAILED || camera_ioctl(VIDIOC_QBUF, &buf))
            return FALSE;
    }
    return camera_ioctl(VIDIOC_STREAMON, &type) == 0;
}

static void release_camera(void)
{
    if (camera < 0) return;
    camera_ioctl(VIDIOC_STREAMOFF, &type);
    for (unsigned i = 0; i < G_N_ELEMENTS(buffers); i++)
        if (buffers[i].length && buffers[i].ptr != MAP_FAILED)
            munmap(buffers[i].ptr, buffers[i].length);
    memset(buffers, 0, sizeof(buffers));
    close(camera);
    camera = -1;
}

#ifdef F11_REAR
#include "photo.inc"
#endif

static gboolean receive(gint fd, GIOCondition condition, gpointer unused)
{
    struct v4l2_plane plane = {0};
    struct v4l2_buffer buf = { .type = type, .memory = V4L2_MEMORY_MMAP,
        .length = 1, .m.planes = &plane };
    if (camera_ioctl(VIDIOC_DQBUF, &buf)) {
        if (errno == EAGAIN && !(condition & (G_IO_ERR | G_IO_HUP))) return TRUE;
        goto fail;
    }
    // Select the newest completed buffer without waiting for a future one.
    for (unsigned i = 1; i < G_N_ELEMENTS(buffers); i++) {
        struct v4l2_plane p = {0};
        struct v4l2_buffer next = { .type = type, .memory = V4L2_MEMORY_MMAP,
            .length = 1, .m.planes = &p };
        if (camera_ioctl(VIDIOC_DQBUF, &next)) {
            if (errno == EAGAIN) break;
            goto fail;
        }
        if (camera_ioctl(VIDIOC_QBUF, &buf)) goto fail;
        dropped++;
        plane = p;
        buf = next;
        buf.m.planes = &plane;
    }
    if (buf.index >= G_N_ELEMENTS(buffers) || plane.data_offset ||
        plane.bytesused < sizeof(raw) || plane.bytesused > buffers[buf.index].length) {
        errno = EINVAL;
        goto fail;
    }
    if (!(buf.flags & V4L2_BUF_FLAG_ERROR)) {
        last_frame = g_get_monotonic_time();
        if (!frames) start_time = last_frame;
        memcpy(raw, buffers[buf.index].ptr, sizeof(raw));
#ifdef F11_REAR
        focus_frame();
#endif
        convert();
        conversion_us += g_get_monotonic_time() - last_frame;
        frames++;
        g_mutex_lock(&lock);
        memcpy(ready, rgb, sizeof(rgb));
        if (!pending) {
            pending = TRUE;
            g_idle_add_full(G_PRIORITY_DEFAULT, present, NULL, NULL);
        }
        g_mutex_unlock(&lock);
    }
    if (camera_ioctl(VIDIOC_QBUF, &buf)) goto fail;
    if (limit && frames >= limit) {

        return FALSE;
    }
    return TRUE;
fail:
    perror("CAMSV capture");

    return FALSE;
}

static gboolean finish(gpointer unused)
{
    gtk_main_quit();
    return G_SOURCE_REMOVE;
}

static gpointer capture_loop(gpointer unused)
{
    struct pollfd f = { .fd = camera, .events = POLLIN };
    while (!stopping) {
#ifdef F11_REAR
        if (atomic_load(&photo_request) && atomic_load(&af_state) != SWEEP &&
            frames > 3 && !atomic_load(&target)) {
            photo_request = FALSE;
            if (!capture_photo()) {
                g_idle_add(finish, NULL);
                break;
            }
            f.fd = camera;
            continue;
        }
#endif
        int n = poll(&f, 1, 150);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || (n && !receive(camera, f.revents, NULL))) {
            g_idle_add(finish, NULL);
            break;
        }
    }
    return NULL;
}
