// SPDX-License-Identifier: GPL-3.0-or-later
// A make-believe camera with a microphone, for the tests of the Camera app on the build machine: a red, a green and a
// blue third, and a white spot that moves below them; a tone of 440 Hz. It takes the place of cam_open() and so on in
// user/apps/camera.c. Words in AURA_CAMERA say what is special:
//   yuyv, nv12   only this format         busy    another program has it for the first second      late    plugged in
//   after one second pulled       gone after 45 pictures   slow    large pictures do not fit through the port      mute
//   without a microphone      two     two cameras
#include "media.h"

static bool is(const char *word) {
    const char *e = getenv("AURA_CAMERA");
    return e && strstr(e, word);
}

static double began;

static struct cam {
    int end, no, mode;
    volatile int run;
    pthread_t t;
    int value[VX_CAM_CONTROLS];
} C[2] = { { .end = -1 }, { .end = -1, .no = 1 } };

static struct cam *of_fd[1024];
static struct vx_cam_mode modes[] = { { 320, 240, VX_CAM_YUYV, 30, 0 }, { 640, 360, VX_CAM_YUYV, 15, 0 },
    { 640, 360, VX_CAM_JPEG, 30, 0 }, { 1280, 720, VX_CAM_JPEG, 30, 0 }, { 1920, 1080, VX_CAM_JPEG, 15, 0 } };
static int first(void) { return 0; }
static int count(void) { return is("yuyv") ? 1 : is("nv12") ? 1 : LEN(modes); }

static u8 *make(const struct vx_cam_mode *m, int n, size_t *len) {
    struct image *p = image_new(m->w, m->h);
    struct canvas c = image_canvas(p, 1);
    static const u32 COL[] = { 0xFFC81E1E, 0xFF1EAA28, 0xFF283CD2 };
    for (int i = 0; i < 3; i++) fill(&c, R(m->w * i / 3.0f, 0, m->w / 3.0f + 1, m->h), COL[i]);
    fill(&c, R((m->w - 40) * (n % 30) / 30.0f, m->h * 0.85f, 40, m->h * 0.1f), 0xFFFFFFFF);
    if (m->format == VX_CAM_JPEG) {  // without the Huffman tables, as real cameras send them
        u8 *d = image_jpeg(p, 90, len);
        image_free(p);
        for (size_t i = 2; i + 4 < *len && d[i + 1] != 0xDA;) {
            size_t k = 2 + (d[i + 2] << 8 | d[i + 3]);
            if (d[i + 1] == 0xC4) {
                memmove(d + i, d + i + k, *len - i - k);
                *len -= k;
            } else i += k;
        }
        return d;
    }
    int w = m->w, h = m->h;
    bool nv = m->format == VX_CAM_NV12;
    *len = (size_t)w * h * (nv ? 3 : 4) / 2;
    u8 *d = malloc(*len);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            u32 v = p->px[y * w + x];
            double r = v >> 16 & 255, g = v >> 8 & 255, b = v & 255, Y = 0.299 * r + 0.587 * g + 0.114 * b,
                   U = (b - Y) / 1.772, V = (r - Y) / 1.402;
            u8 cy = lround(16 + Y * 219 / 255), cc = lround(128 + (x & 1 ? V : U) * 224 / 255);
            if (nv) {
                d[y * w + x] = cy;
                if (!(y & 1)) { d[w * h + y / 2 * w + x] = cc; }
            } else {
                d[(y * w + x) * 2] = cy;
                d[(y * w + x) * 2 + 1] = cc;
            }
        }
    image_free(p);
    return d;
}

static void *play(void *a) {
    struct cam *c = a;
    const struct vx_cam_mode *m = &modes[c->mode];
    u8 *pic[3];
    size_t len[3];
    for (int i = 0; i < 3; i++) pic[i] = make(m, i * 10, &len[i]);
    double t0 = now_s();
    u8 *b = malloc(sizeof(struct vx_cam_frame) + 1920 * 1080 * 2);
    for (int n = 0; c->run && !(is("pulled") && n == 45); n++) {
        double d = t0 + n / (double)m->fps - now_s();
        if (d > 0) usleep(d * 1e6);
        struct vx_cam_frame h = { .size = len[n / 10 % 3],
            .seq = n + 1,
            .w = m->w,
            .h = m->h,
            .format = m->format,
            .time_ns = (u64)((t0 + n / (double)m->fps) * 1e9) };
        memcpy(b, &h, sizeof(h));
        memcpy(b + sizeof(h), pic[n / 10 % 3], h.size);
        send(c->end, b, sizeof(h) + h.size, MSG_NOSIGNAL | MSG_DONTWAIT);
    }
    for (int i = 0; i < 3; i++) free(pic[i]);
    free(b);
    if (is("pulled")) {
        close(c->end);
        c->end = -1;
    }
    return NULL;
}

static void stop(struct cam *c) {
    if (c->run) {
        c->run = 0;
        pthread_join(c->t, NULL);
    }
}

int cam_open(int no) {
    if (!began) began = now_s();
    if (!getenv("AURA_CAMERA") || no > is("two") || (is("late") && now_s() - began < 1) ||
        (is("pulled") && C[no].run)) {
        errno = ENOENT;
        return -1;
    }
    struct cam *c = &C[no];
    int s[2], big = 4 << 20;
    stop(c);
    if (c->end >= 0) {
        close(c->end);
        c->end = -1;
    }
    if (is("busy") && now_s() - began < 1) {
        errno = EBUSY;
        return -1;
    }
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, s)) return -1;
    setsockopt(s[1], SOL_SOCKET, SO_SNDBUF, &big, sizeof(big));
    c->end = s[1];
    of_fd[s[0]] = c;
    return s[0];
}

int cam_call(int f, int what, void *arg) {
    struct cam *c = of_fd[f];
    struct vx_cam_control *k = arg;
    static const int AUTO = VX_CAM_EXPOSURE_AUTO;
    errno = EINVAL;
    if (what == VXCAM_INFO) {
        struct vx_cam_info i = { .nmodes = count(),
            .controls = 1 << VX_CAM_BRIGHTNESS | 1 << AUTO | 1 << VX_CAM_EXPOSURE | 1 << VX_CAM_FLICKER };
        snprintf(i.name, sizeof(i.name), "%s", c->no ? "Second Camera" : "Test Camera");
        if (is("yuyv")) modes[0].format = VX_CAM_YUYV;
        else if (is("nv12")) modes[0].format = VX_CAM_NV12;
        memcpy(i.mode, modes + first(), count() * sizeof(*modes));
        memcpy(arg, &i, sizeof(i));
        return 0;
    }
    if (what == VXCAM_START) {
        int m = (int)(intptr_t)arg;
        if (m >= count()) return -1;
        if (is("slow") && modes[m].w > 700) {
            errno = ENOSPC;
            return -1;
        }
        stop(c);
        c->mode = m;
        c->run = 1;
        fprintf(stderr, "camera %d: %d x %d\n", c->no, modes[m].w, modes[m].h);
        return pthread_create(&c->t, NULL, play, c);
    }
    if (what == VXCAM_STOP) {
        stop(c);
        return 0;
    }
    if (what == VXCAM_GET) {
        u32 id = k->id;
        *k = id == VX_CAM_BRIGHTNESS ? (struct vx_cam_control){ id, -64, 64, 1, 0, c->value[id] }
            : id == VX_CAM_EXPOSURE
            ? (struct vx_cam_control){ id, 3, 2047, 1, 250, c->value[id] ? c->value[id] : 250 }
            : (struct vx_cam_control){ id, 0, id == VX_CAM_FLICKER ? 2 : 1, 1, 1, c->value[id] ? c->value[id] - 1 : 1 };
        return 0;
    }
    if (what == VXCAM_SET) {
        if (k->id == VX_CAM_EXPOSURE && c->value[AUTO] != 1) return -1;
        fprintf(stderr, "camera %d: control %u is %d\n", c->no, k->id, k->value);
        c->value[k->id] = k->id == AUTO || k->id == VX_CAM_FLICKER ? k->value + 1 : k->value;
        return 0;
    }
    return -1;
}

static int plug_pipe[2];

static void *plug(void *a) {
    (void)a;
    struct vx_hotplug h = { .video = 1 };
    usleep(1100000);
    (void)!write(plug_pipe[1], &h, sizeof(h));
    return NULL;
}

int cam_plugs(void) {
    struct vx_hotplug h = { 0 };
    pthread_t t;
    if (!is("late") || pipe2(plug_pipe, O_CLOEXEC)) return -1;
    began = now_s();
    (void)!write(plug_pipe[1], &h, sizeof(h));
    pthread_create(&t, NULL, plug, NULL);
    pthread_detach(t);
    return plug_pipe[0];
}

static void *hum(void *a) {
    int f = (int)(intptr_t)a;
    double t0 = now_s();
    i16 b[480 * 2];
    signal(SIGPIPE, SIG_IGN);
    for (u64 n = 0;; n++) {
        double d = t0 + n / 100.0 - now_s();
        if (d > 0) usleep(d * 1e6);
        for (int i = 0; i < 480; i++)
            b[i * 2] = b[i * 2 + 1] = (i16)(sin(2 * M_PI * 440 * (double)(n * 480 + i) / RATE) * 12000);
        if (write(f, b, sizeof(b)) < 0) break;
    }
    close(f);
    return NULL;
}

int cam_ear(void) {
    int p[2];
    pthread_t t;
    if (is("mute") || pipe2(p, O_CLOEXEC)) {
        errno = ENODEV;
        return -1;
    }
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    pthread_create(&t, NULL, hum, (void *)(intptr_t)p[1]);
    pthread_detach(t);
    return p[0];
}
