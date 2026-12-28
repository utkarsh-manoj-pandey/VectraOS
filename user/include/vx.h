// SPDX-License-Identifier: GPL-3.0-or-later
// User-space view of the VectraOS specific kernel interface. Must match the end of kernel/include/abi.h.
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#define VECTRA_VERSION "1.1"
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;
#define LEN(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define MIN(a, b)               \
    ({                          \
        __typeof__(a) _a = (a); \
        __typeof__(b) _b = (b); \
        _a < _b ? _a : _b;      \
    })
#define MAX(a, b)               \
    ({                          \
        __typeof__(a) _a = (a); \
        __typeof__(b) _b = (b); \
        _a > _b ? _a : _b;      \
    })
#define CLAMP(x, lo, hi) MIN(MAX(x, lo), hi)

struct vx_input {
    u64 time_ns;
    u16 type, code;
    i32 value;
};

enum { VX_KEY = 1, VX_REL = 2, VX_ABS = 3, VX_TOUCH = 4, VX_TOUCH_END = 5, VX_LED = 17 };

// cameras, microphones: how many are switched on right now
struct vx_hotplug {
    u32 block, net, input, audio, video, cameras, microphones;
};

struct vx_master {
    u32 volume, muted, mic_gain, headphones;
    char name[48];
};

enum { VXAU_DELAY = 0x5701, VXAU_VOLUME, VXAU_FLUSH, VXAU_PAUSE, VXAU_DRAIN, VXAU_MASTER_GET, VXAU_MASTER_SET };
enum { VX_CAM_JPEG = 1, VX_CAM_YUYV, VX_CAM_NV12 };  // /dev/video0 and so on: see kernel/include/abi.h

enum {
    VX_CAM_BRIGHTNESS,
    VX_CAM_CONTRAST,
    VX_CAM_SATURATION,
    VX_CAM_HUE,
    VX_CAM_SHARPNESS,
    VX_CAM_GAMMA,
    VX_CAM_BACKLIGHT,
    VX_CAM_GAIN,
    VX_CAM_FLICKER,
    VX_CAM_WHITE_AUTO,
    VX_CAM_WHITE,
    VX_CAM_EXPOSURE_AUTO,
    VX_CAM_EXPOSURE,
    VX_CAM_FOCUS_AUTO,
    VX_CAM_FOCUS,
    VX_CAM_ZOOM,
    VX_CAM_CONTROLS
};

struct vx_cam_mode {
    u16 w, h;
    u8 format, fps;
    u16 pad;
};

struct vx_cam_info {
    char name[64];
    u32 nmodes, controls;
    struct vx_cam_mode mode[64];
};

struct vx_cam_frame {
    u32 size, seq;
    u16 w, h;
    u8 format, damaged;
    u16 pad;
    u64 time_ns;
};

struct vx_cam_control {
    u32 id;
    i32 min, max, step, def, value;
};

enum { VXCAM_INFO = 0x5801, VXCAM_START, VXCAM_STOP, VXCAM_GET, VXCAM_SET };

struct vx_fbinfo {
    u32 width, height, pitch, bpp;
    u8 rs, gs, bs, rsz, gsz, bsz, can_modeset, needs_flush;
    u32 pad;
};

enum { VXFB_INFO = 0x5601, VXFB_SETMODE, VXFB_MODES, VXFB_FLUSH };

// ---- /dev/acpi (root): what the firmware's own code needs ---------------------------------------
enum { VXACPI_TABLE = 0x5901, VXACPI_ACCESS, VXACPI_PAD };
struct vx_acpi_table {
    u32 index, size;
    u64 data;
};

struct vx_acpi_access {
    u32 space, bytes, what, expect;
    u64 addr, value;
};

struct vx_i2c_hid {
    char name[40];
    u64 regs;
    i32 irq, irq_flags;
    u32 clock;
    u16 high, low, hold;
    u16 address, descriptor;
    u16 pin;
    u64 pins;
    i32 news, news_flags;
    u32 pad;
};

struct vx_procinfo {
    i32 pid, ppid, threads, state;
    u32 uid;
    i32 nice;
    u64 rss, vsize, cpu_ns, start_ns;
    char name[32];
    u32 flags, pad;
};

struct vx_sysstat {
    u64 mem_total, mem_free, mem_cached, mem_anon, mem_kernel, zram_orig, zram_comp, net_rx, net_tx, disk_read,
        disk_write, uptime_ns, ctxsw, irqs;
    u32 ncpu, nproc, nthread, pad;
    struct {
        u64 busy_ns, idle_ns;
    } cpu[64];
};

struct vx_blkinfo {
    char name[32], model[48];
    u64 sectors;
    u32 sector_size, is_part;
    u64 start_lba;
    char parent[32];
    u8 type_guid[16], part_guid[16];
    char label[40];
    u32 removable, readonly;
    char fstype[16], mountpoint[64];
};

// 37 bytes
static inline void vx_guid_str(const u8 *g, char *o) {
    sprintf(o, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", g[3], g[2], g[1], g[0], g[5],
        g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
}

// sectors are counted in units of sector_size
static inline u64 vx_bytes(const struct vx_blkinfo *b) { return b->sectors * b->sector_size; }

struct vx_netif {
    char name[16], driver[16];
    u8 mac[6];
    u8 link, up, dhcp, loopback;
    u16 mtu;
    u32 ip, mask, gateway, dns;
    u64 rx, tx;
};

struct vx_netset {
    char name[16];
    u32 up, dhcp, ip, mask, gateway, dns;
};

struct vx_firewall {
    u32 enabled, nports;
    u16 ports[32];
    u64 dropped;
};

struct vx_conn {
    u32 laddr, raddr;
    u16 lport, rport;
    u8 proto, state;
    u16 pad;
};

enum { VX_NET_LIST, VX_NET_SET, VX_NET_FW_GET, VX_NET_FW_SET, VX_NET_PING, VX_NET_WAIT, VX_NET_CONNS };

static inline int vx_proclist(struct vx_procinfo *p, int max) { return syscall(1000, p, max); }
static inline int vx_sysstat(struct vx_sysstat *s) { return syscall(1001, s); }
static inline int vx_blklist(struct vx_blkinfo *b, int max) { return syscall(1002, b, max); }
static inline int vx_pledge(const char *promises) { return syscall(1003, promises); }
static inline int vx_unveil(const char *path, const char *perms) { return syscall(1004, path, perms); }
static inline long vx_klog(char *buf, size_t n, size_t off) { return syscall(1005, buf, n, off); }

static inline int vx_cryptunlock(const char *dev, const char *pass, size_t len, const char *map) {
    return syscall(1006, dev, pass, len, map);
}

static inline int vx_cryptformat(const char *dev, const char *pass, size_t len) {
    return syscall(1007, dev, pass, len);
}

static inline int vx_rescan(const char *dev) { return syscall(1008, dev); }

static inline int vx_kdf(const void *pass, size_t len, const void *salt16, void *out32) {
    return syscall(1009, pass, len, salt16, out32);
}

static inline long vx_netcfg(int op, void *a, long b) {
#ifdef VX_HOST  // tests on the build machine: two invented network cards
    if (getenv("VX_NET") && op == VX_NET_LIST && b > 1) {
        struct vx_netif *n = (struct vx_netif *)a;
        memset(n, 0, 2 * sizeof(*n));
        strcpy(n[0].name, "eth0");
        strcpy(n[0].driver, "e1000");
        n[0].link = n[0].up = n[0].dhcp = 1;
        n[0].ip = 0x0F02000A;
        n[0].mask = 0x00FFFFFF;
        n[0].gateway = n[0].dns = 0x0202000A;
        strcpy(n[1].name, "usb0");
        strcpy(n[1].driver, "cdc-ecm");
        return 2;
    }
    if (getenv("VX_NET") && op == VX_NET_FW_GET) {
        struct vx_firewall f = { .enabled = 1, .nports = 2, .ports = { 22, 8080 }, .dropped = 7 };
        memcpy(a, &f, sizeof(f));
        return 0;
    }
#endif
    return syscall(1010, op, a, b);
}
// 0: the disk image with descriptor a becomes /dev/loopN, returns N; 1: takes loop a away
static inline int vx_loop(int op, long a, int readonly) { return syscall(1013, op, a, readonly); }
static inline int vx_cryptlock(const char *map) { return syscall(1014, map); }

static inline int vx_cryptchpass(const char *dev, const char *old, const char *fresh) {
    return syscall(1012, dev, old, fresh);
}

// Requests to vsysd, the only privileged service: NUL-separated words in one packet, answered by "ok\0text" or
// "error\0text".
#include <sys/socket.h>
#include <sys/un.h>

static inline int vsys_connect(void) {
    struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = "/run/sys.sock" };
    int s = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (s >= 0 && connect(s, (struct sockaddr *)&a, sizeof(a)) < 0) {
        close(s);
        return -1;
    }
    return s;
}

// vsys(answer, size, "word", "word", ..., NULL) returns 0 on success; the answer or the error message is stored as
// text.
__attribute__((sentinel)) static inline int vsys(char *out, size_t n, ...) {
    char b[8192];
    size_t l = 0;
    va_list ap;
    const char *w;
#ifdef VX_HOST  // tests on the build machine: the request goes into a file
    if (getenv("VSYS_LOG")) {
        FILE *f = fopen(getenv("VSYS_LOG"), "a");
        va_start(ap, n);
        for (int i = 0; (w = va_arg(ap, const char *)); i++) fprintf(f, "%s%s", i ? "\t" : "", w);
        va_end(ap);
        fputc('\n', f);
        fclose(f);
        const char *bad = getenv("VSYS_ERROR"), *good = getenv("VSYS_ANSWER");
        if (out && n) snprintf(out, n, "%s", bad ? bad : good ? good : "");
        return bad ? -1 : 0;
    }
#endif
    int s = vsys_connect(), r = -1;
    if (out && n) snprintf(out, n, "the system service is not running");
    if (s < 0) return -1;
    va_start(ap, n);
    while ((w = va_arg(ap, const char *))) {
        size_t k = strlen(w) + 1;
        if (l + k > sizeof(b)) break;
        memcpy(b + l, w, k);
        l += k;
    }
    va_end(ap);
    if (send(s, b, l, MSG_NOSIGNAL) == (ssize_t)l) {
        ssize_t g = recv(s, b, sizeof(b) - 1, 0);
        if (g > 0) {
            b[g] = 0;
            r = strcmp(b, "ok") ? -1 : 0;
            if (out && n) {
                size_t o = strlen(b) + 1;
                snprintf(out, n, "%s", (ssize_t)o < g ? b + o : "");
            }
        }
    }
    memset(b, 0, sizeof(b));
    __asm__ volatile("" ::: "memory");
    close(s);
    return r;
}
