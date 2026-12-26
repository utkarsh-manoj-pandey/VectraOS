// SPDX-License-Identifier: GPL-3.0-or-later
// Runs inside VectraOS for tests/camera.py: reads pictures from /dev/video0 and compares them with the checksums that
// the make-believe camera puts into them.
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "vx.h"

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static u32 crc(const u8 *p, size_t n) {
    static u32 t[256];
    u32 c = ~0u;
    if (!t[1])
        for (u32 i = 0; i < 256; i++) {
            u32 v = i;
            for (int k = 0; k < 8; k++) v = v & 1 ? v >> 1 ^ 0xEDB88320u : v >> 1;
            t[i] = v;
        }
    while (n--) c = t[(c ^ *p++) & 255] ^ c >> 8;
    return ~c;
}

static int bad;

static void check(bool ok, const char *what) {
    printf("%s %s\n", ok ? "ok" : "BAD", what);
    bad += !ok;
}

static bool size_fits(const u8 *b, const struct vx_cam_frame *h) {  // the size that the JPEG itself has
    for (u32 i = 2; i + 9 < h->size && b[i] == 0xFF; i += 2 + (b[i + 2] << 8 | b[i + 3]))
        if (b[i + 1] >= 0xC0 && b[i + 1] <= 0xC2)
            return (b[i + 5] << 8 | b[i + 6]) == h->h && (b[i + 7] << 8 | b[i + 8]) == h->w;
    return false;
}

static bool whole(const u8 *b, const struct vx_cam_frame *h) {
    unsigned n, want;
    if (h->format == VX_CAM_YUYV) {
        memcpy(&want, b + 4, 4);
        return h->size == h->w * h->h * 2u && crc(b + 8, h->size - 8) == want;
    }
    return !memcmp(b, "\xff\xd8\xff\xfe", 4) && sscanf((const char *)b + 6, "%u %x", &n, &want) == 2 &&
        crc(b + 18, h->size - 18) == want && size_fits(b, h);
}

int main(int argc, char **argv) {
    static u8 b[4 << 20];
    static struct vx_cam_info i;
    struct vx_cam_frame h;
    int pictures = argc > 1 ? atoi(argv[1]) : 30;
    bool pull = argc > 2 && !strcmp(argv[2], "pull"), lossy = argc > 2 && !strcmp(argv[2], "lossy");
    struct vx_hotplug hp;
    int hf = open("/dev/hotplug", O_RDONLY | O_CLOEXEC), f = -1;
    for (int k = 0; k < 100 && (f = open("/dev/video0", O_RDONLY | O_CLOEXEC)) < 0; k++) usleep(100000);
    check(f >= 0, "open /dev/video0");
    if (f < 0) return 1;
    check(open("/dev/video0", O_RDONLY) < 0 && errno == EBUSY, "a second program is refused");
    check(read(f, b, sizeof(b)) < 0 && errno == EINVAL, "no picture before the start");
    check(!ioctl(f, VXCAM_INFO, &i) && i.nmodes == 5 && !strcmp(i.name, "Vectra Test Camera"),
        "name and number of modes");
    printf("%s, %u modes, controls %x\n", i.name, i.nmodes, i.controls);
    for (u32 m = 0; m < i.nmodes; m++) {
        int good = 0, broken = 0, lost = 0, flagged = 0;
        u32 last = 0;
        double t0 = 0;
        char what[100];
        if (ioctl(f, VXCAM_START, m)) {
            snprintf(what, sizeof(what), "start of mode %u: %s", m, strerror(errno));
            check(false, what);
            continue;
        }
        for (int k = 0; k < pictures; k++) {
            struct pollfd p = { f, POLLIN, 0 };
            if (poll(&p, 1, 3000) != 1) break;
            ssize_t n = read(f, b, sizeof(b));
            if (n < (ssize_t)sizeof(h)) {
                printf("read: %s\n", strerror(errno));
                break;
            }
            memcpy(&h, b, sizeof(h));
            if (!k) t0 = now();
            else lost += h.seq - last - 1;
            last = h.seq;
            if (n == (ssize_t)sizeof(h) + h.size && whole(b + sizeof(h), &h)) good++;
            else if (h.damaged) flagged++;
            else if (!broken++) {
                u32 want;
                memcpy(&want, b + sizeof(h) + 4, 4);
                printf("size %u of %d, sum %x, expected %x; at 59980:", h.size, h.w * h.h * 2,
                    crc(b + sizeof(h) + 8, h.size - 8), want);
                for (int q = 59980; q < 60010 && h.size > 60010; q++) printf(" %02x", b[sizeof(h) + q]);
                puts("");
            }
        }
        double fps = (good - 1) / (now() - t0);
        snprintf(what, sizeof(what),
            "%s %d x %d: %d whole, %d marked as damaged, %d broken, %d missed, %.1f per second",
            i.mode[m].format == VX_CAM_JPEG ? "JPEG" : "YUYV", i.mode[m].w, i.mode[m].h, good, flagged, broken, lost,
            fps);
        check(good + flagged >= pictures - 1 && !broken && (!flagged || (lossy && i.mode[m].format == VX_CAM_YUYV)) &&
                h.w == i.mode[m].w && h.h == i.mode[m].h && i.mode[m].fps == 30,
            what);
    }
    struct vx_cam_control c = { .id = VX_CAM_BRIGHTNESS };
    check(!ioctl(f, VXCAM_GET, &c) && c.min == -64 && c.max == 64 && !c.value, "brightness goes from -64 to 64");
    c.value = -20;
    check(!ioctl(f, VXCAM_SET, &c), "set brightness");
    c.value = 0;
    check(!ioctl(f, VXCAM_GET, &c) && c.value == -20, "brightness stays");
    c.id = VX_CAM_EXPOSURE_AUTO;
    check(!ioctl(f, VXCAM_GET, &c) && c.value == 1, "exposure is automatic");
    c.value = 0;
    check(!ioctl(f, VXCAM_SET, &c) && !ioctl(f, VXCAM_GET, &c) && !c.value, "exposure by hand");
    c.id = VX_CAM_SHARPNESS;
    check(ioctl(f, VXCAM_GET, &c) < 0 && errno == EINVAL, "no sharpness here");
    check(!ioctl(f, VXCAM_STOP, 0) && read(f, b, sizeof(b)) < 0 && errno == EINVAL, "stop");
    check(ioctl(f, VXCAM_START, 77) < 0, "there is no mode 77");
    if (pull) {
        check(!ioctl(f, VXCAM_START, 1), "start again");
        read(hf, &hp, sizeof(hp));
        u32 was = hp.video;
        puts("PULL");
        fflush(stdout);
        double end = now() + 8;
        ssize_t n = 0;
        while (now() < end && (n = read(f, b, sizeof(b))) > 0) {}
        check(n < 0 && errno == ENODEV, "pulled out while it films");
        close(f);
        usleep(200000);
        check(access("/dev/video0", F_OK) < 0, "/dev/video0 is gone");
        read(hf, &hp, sizeof(hp));
        check(hp.video > was, "the desktop is told");
        puts("PLUG");
        fflush(stdout);
        f = -1;
        for (int k = 0; k < 80 && f < 0; k++) {
            usleep(100000);
            f = open("/dev/video0", O_RDONLY | O_CLOEXEC);
        }
        check(f >= 0 && !ioctl(f, VXCAM_START, 0) && read(f, b, sizeof(b)) > 1000, "plugged in again, and it films");
    }
    close(f);
    printf("%d bad\n", bad);
    return !!bad;
}
