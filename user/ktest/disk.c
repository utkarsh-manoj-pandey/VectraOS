// SPDX-License-Identifier: GPL-3.0-or-later
// Part of the kernel self test: what only shows with a real disk. Mounting twice, images inside images, files with gaps
// after mounting again, unmounting while others write everything back, and copying into memory that has to be read from
// the disk first.

#include <sys/ioctl.h>

#define SEED(n) ((uint32_t)(n) * 2654435761u + 12345)
static uint32_t dice(uint32_t *s) {
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return *s;
}

static bool pattern_ok(const uint32_t *b, size_t bytes, uint32_t from) {
    for (size_t i = 0; i < bytes / 4; i++)
        if (b[i] != from + i) return false;
    return true;
}
static void pattern(uint32_t *b, size_t bytes, uint32_t from) {
    for (size_t i = 0; i < bytes / 4; i++) b[i] = from + i;
}

// ---- mounting -----------------------------------------------------------------------------------
static bool again_mounted(const char *dev, const char *at) { return !umount(at) && !mount(dev, at, "vecfs", 0, NULL); }

static void d_twice(const char *dev, const char *at) {
    section = "disk: mounted twice";
    mkdir("/mnt/u", 0755);
    CHECK(mount(dev, "/mnt/u", "vecfs", 0, NULL) < 0 && errno == EBUSY);
    CHECK(mount(dev, "/mnt/u", "vecfs", MS_RDONLY, NULL) < 0 && errno == EBUSY);
    CHECK(open(dev, O_WRONLY) < 0 && errno == EBUSY);  // nobody writes past the file system
    CHECK(umount(at) == 0);
    CHECK(mount(dev, at, "vecfs", MS_RDONLY, NULL) == 0);
    CHECK(mount(dev, "/mnt/u", "vecfs", 0, NULL) < 0 && errno == EBUSY);
    CHECK(umount(at) == 0 && mount(dev, at, "vecfs", 0, NULL) == 0);
}

static bool copy_sparse(const char *from, const char *to) {
    static char b[4096];
    static const char zero[4096];
    int f = open(from, O_RDONLY), t = open(to, O_RDWR | O_CREAT | O_TRUNC, 0600);
    struct stat s;
    bool ok = f >= 0 && t >= 0 && !fstat(f, &s) && !ftruncate(t, s.st_size);
    for (off_t o = 0; ok && o < s.st_size; o += sizeof(b))
        ok = pread(f, b, sizeof(b), o) == sizeof(b) &&
            (!memcmp(b, zero, sizeof(b)) || pwrite(t, b, sizeof(b), o) == sizeof(b));
    if (f >= 0) close(f);
    if (t >= 0) close(t);
    return ok;
}

static void d_nested(const char *at) {
    section = "disk: images inside images";
    char dir[80], img[100], dev[32];
    int no[8], n = 0;
    snprintf(dir, sizeof(dir), "%s", at);
    for (; n < 8; n++) {
        snprintf(img, sizeof(img), "%s/inner.img", dir);
        if (!copy_sparse("/system/empty.img", img)) break;
        int f = open(img, O_RDWR);
        no[n] = syscall(1013, 0L, (long)f, 0L);
        close(f);
        if (no[n] < 0) break;
        snprintf(dev, sizeof(dev), "/dev/loop%d", no[n]);
        snprintf(dir, sizeof(dir), "/mnt/in%d", n);
        mkdir(dir, 0755);
        if (mount(dev, dir, "vecfs", 0, NULL)) break;
    }
    CHECK(n == 4);  // the fifth one is refused: every level needs its share of the stack
    static uint32_t b[16384], c[16384];
    pattern(b, sizeof(b), 7);
    snprintf(img, sizeof(img), "%s/deep", dir);
    int f = open(img, O_RDWR | O_CREAT, 0600);
    CHECK(f >= 0 && write(f, b, sizeof(b)) == sizeof(b) && fsync(f) == 0);
    close(f);
    while (n-- > 0) {
        snprintf(dir, sizeof(dir), "/mnt/in%d", n);
        snprintf(dev, sizeof(dev), "/dev/loop%d", no[n]);
        if (n == 3) {
            CHECK(again_mounted(dev, dir));
            f = open(img, O_RDONLY);
            CHECK(f >= 0 && read(f, c, sizeof(c)) == sizeof(c) && !memcmp(b, c, sizeof(b)));
            close(f);
        }
        CHECK(umount(dir) == 0);
        CHECK(syscall(1013, 1L, (long)no[n], 0L) == 0);
        rmdir(dir);
    }
    snprintf(img, sizeof(img), "%s/inner.img", at);
    CHECK(unlink(img) == 0);
}

// ---- contents after mounting again --------------------------------------------------------------
static void d_gaps(const char *dev, const char *at) {
    section = "disk: files with gaps";
    enum { N = 240 };
    static uint32_t page[N], b[1024];
    static const uint32_t zero[1024];
    char p[100];
    uint32_t s = SEED(time(NULL));
    snprintf(p, sizeof(p), "%s/gaps", at);
    int f = open(p, O_RDWR | O_CREAT | O_TRUNC, 0600), bad = 0;
    for (int i = 0; i < N; i++) {  // near each other, far apart, and on the borders of the page tree
        page[i] = i % 3 == 0 ? dice(&s) % 600 : i % 3 == 1 ? dice(&s) % 200000 : (dice(&s) % 48) * 4096 + dice(&s) % 2;
        for (int k = 0; k < i; k++)
            if (page[k] == page[i]) page[i]++, k = -1;
        pattern(b, 4096, page[i] * 1024);
        bad += pwrite(f, b, 4096, (off_t)page[i] * 4096) != 4096;
    }
    CHECK(!bad);
    close(f);
    CHECK(again_mounted(dev, at));
    f = open(p, O_RDONLY);
    for (int r = 0; r < 2 * N; r++) {
        uint32_t want = page[dice(&s) % N] + r % 2;  // the page itself, or the one behind it
        bool data = false;
        for (int k = 0; k < N; k++) data |= page[k] == want;
        ssize_t n = pread(f, b, 4096, (off_t)want * 4096);
        if (n) bad += n != 4096 || (data ? !pattern_ok(b, 4096, want * 1024) : memcmp(b, zero, 4096) != 0);
        else bad += data;
    }
    CHECK(!bad);
    close(f);
    CHECK(unlink(p) == 0);
}

static volatile bool d_stop;
static void *d_sync(void *x) {
    while (!d_stop) sync();
    return x;
}

static void d_unmount(const char *dev, const char *at) {
    section = "disk: unmounted while others write back";
    static uint32_t b[65536], c[65536];
    pthread_t t[2];
    char p[100];
    int bad = 0;
    d_stop = false;
    for (int i = 0; i < 2; i++) pthread_create(&t[i], NULL, d_sync, NULL);
    for (int round = 0; round < 12; round++) {
        for (int k = 0; k < 4; k++) {
            snprintf(p, sizeof(p), "%s/busy%d", at, k);
            int f = open(p, O_RDWR | O_CREAT | O_TRUNC, 0600);
            pattern(b, sizeof(b), round * 1000003 + k);
            for (int i = 0; i < 3; i++) bad += write(f, b, sizeof(b)) != sizeof(b);
            close(f);
        }
        if (!again_mounted(dev, at)) {
            bad++;
            break;
        }
        for (int k = 0; k < 4; k++) {
            snprintf(p, sizeof(p), "%s/busy%d", at, k);
            int f = open(p, O_RDONLY);
            for (int i = 0; i < 3; i++)
                bad += read(f, c, sizeof(c)) != sizeof(c) || !pattern_ok(c, sizeof(c), round * 1000003 + k);
            bad += read(f, c, 1) != 0;
            close(f);
            unlink(p);
        }
    }
    d_stop = true;
    for (int i = 0; i < 2; i++) pthread_join(t[i], NULL);
    CHECK(!bad);
}

// ---- copying into memory that is not there yet --------------------------------------------------
// The kernel sleeps in the middle of the copy, and others go on meanwhile. Nobody may see mixed-up data because of
// that.
static char *cold;
static size_t cold_at, cold_size;
static void *cold_page(void) {
    cold_at += 65536;
    return cold_at + 65536 > cold_size ? NULL : cold + cold_at;
}

static int c_out, c_pair[2], c_maps;
static void *c_feed(void *x) {
    uint32_t b[1024];
    for (uint32_t n = 0; !d_stop; n += 1024) {
        pattern(b, sizeof(b), n);
        for (size_t d = 0; d < sizeof(b);) {
            ssize_t r = write(c_out, (char *)b + d, sizeof(b) - d);
            if (r <= 0) return x;
            d += r;
        }
    }
    return x;
}

static bool c_stream(int in, int out) {
    pthread_t t;
    size_t have = 0;
    bool ok = true;
    c_out = out;
    d_stop = false;
    pthread_create(&t, NULL, c_feed, NULL);
    for (int i = 0; i < 100 && ok; i++) {
        unsigned char *p = cold_page();
        ssize_t r = p ? read(in, p, 4096) : 0;
        ok = r > 0;
        for (ssize_t k = 0; k < r; k++, have++) ok &= p[k] == (unsigned char)((uint32_t)(have / 4) >> (8 * (have & 3)));
    }
    d_stop = true;
    close(in);
    close(out);
    pthread_join(t, NULL);
    return ok;
}

static void *c_send(void *x) {
    char b[4096];
    for (unsigned n = 1; !d_stop; n++) {
        memset(b, n % 255 + 1, sizeof(b));
        if (send(c_pair[0], b, sizeof(b), MSG_NOSIGNAL) <= 0) break;
    }
    return x;
}
static void *c_take(void *x) {
    char b[4096];
    while (!d_stop) recv(c_pair[1], b, sizeof(b), 0);
    return x;
}

static bool c_look(int type) {
    pthread_t t, u;
    bool ok = !socketpair(AF_UNIX, type, 0, c_pair);
    if (!ok) return false;
    d_stop = false;
    pthread_create(&t, NULL, c_send, NULL);
    pthread_create(&u, NULL, c_take, NULL);
    for (int i = 0; i < 100; i++) {
        char *p = cold_page();
        ssize_t r = p ? recv(c_pair[1], p, 4096, MSG_PEEK) : -1;
        ok &= r > 0;
        for (ssize_t k = 1; k < r && type == SOCK_DGRAM; k++) ok &= p[k] == p[0];
        for (ssize_t k = 1; k < r && type == SOCK_STREAM; k++)  // a look may start in one message and end in the next
            ok &= p[k] == p[k - 1] || (unsigned char)p[k] == (unsigned char)p[k - 1] % 255 + 1;
    }
    d_stop = true;
    shutdown(c_pair[0], SHUT_RDWR);
    shutdown(c_pair[1], SHUT_RDWR);
    pthread_join(t, NULL);
    pthread_join(u, NULL);
    close(c_pair[0]);
    close(c_pair[1]);
    return ok;
}

static void *c_read(void *x) {
    char b[8192];
    while (!d_stop) pread(c_maps, b, sizeof(b), 0);
    return x;
}

static bool c_proc(void) {
    pthread_t t;
    bool ok = (c_maps = open("/proc/self/maps", O_RDONLY)) >= 0;
    d_stop = false;
    pthread_create(&t, NULL, c_read, NULL);
    for (int i = 0; i < 100; i++) {
        char *p = cold_page();
        ssize_t r = p ? pread(c_maps, p, 4096, 0) : -1;
        ok &= r > 0;
        for (ssize_t k = 0; k < r; k++) ok &= p[k] == '\n' || (p[k] >= 32 && p[k] < 127);
    }
    d_stop = true;
    pthread_join(t, NULL);
    close(c_maps);
    return ok;
}

static void d_cold(const char *dev, const char *at) {
    section = "disk: copying into memory that is not there";
    static uint32_t b[16384];
    char p[100];
    int f, bad = 0, pi[2], one = 0, k = 0;
    snprintf(p, sizeof(p), "%s/cold", at);
    cold_at = 0;
    cold_size = 520 * 65536;
    f = open(p, O_RDWR | O_CREAT | O_TRUNC, 0600);
    uint32_t s = SEED(5);
    for (size_t i = 0; i < cold_size / sizeof(b); i++) {
        for (int j = 0; j < 16384; j += 16) b[j] = dice(&s);
        bad += write(f, b, sizeof(b)) != sizeof(b);
    }
    close(f);
    CHECK(!bad && again_mounted(dev, at));
    f = open(p, O_RDONLY);
    cold = mmap(NULL, cold_size, PROT_READ | PROT_WRITE, MAP_PRIVATE, f, 0);
    close(f);
    CHECK(cold != MAP_FAILED && pipe(pi) == 0);
    if (cold == MAP_FAILED) return;
    CHECK(c_stream(pi[0], pi[1]));
    int m = open("/dev/ptmx", O_RDWR | O_NOCTTY);
    char nm[32];
    ioctl(m, TIOCSPTLCK, &one);
    ioctl(m, TIOCGPTN, &k);
    snprintf(nm, sizeof(nm), "/dev/pts/%d", k);
    int t = open(nm, O_RDWR | O_NOCTTY);
    struct termios tio;
    tcgetattr(t, &tio);
    cfmakeraw(&tio);
    tcsetattr(t, TCSANOW, &tio);
    CHECK(c_stream(m, t));
    CHECK(c_look(SOCK_STREAM));
    CHECK(c_look(SOCK_DGRAM));
    CHECK(c_proc());
    munmap(cold, cold_size);
    CHECK(unlink(p) == 0);
}

static long meminfo(const char *what) {  // KiB
    char b[2048], *p;
    int f = open("/proc/meminfo", O_RDONLY);
    ssize_t n = read(f, b, sizeof(b) - 1);
    close(f);
    b[n > 0 ? n : 0] = 0;
    return (p = strstr(b, what)) ? strtol(p + strlen(what), NULL, 10) : -1;
}

// What waits to be written must not fill the memory: nothing could be dropped then, and everybody would get slow. The
// own memory of this program cannot be compressed, which has made that much worse once.
static void d_limit(const char *at) {
    section = "disk: a large file in small pieces";
    char p[100];
    snprintf(p, sizeof(p), "%s/large", at);
    sync();
    long room = meminfo("MemAvailable:"), most = 0, own = room / 6 * 1024, size = MIN(room * 3 / 4, 380 * 1024L) / 64;
    uint32_t s = SEED(6), *m = mmap(NULL, own, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(room > 0 && m != MAP_FAILED && meminfo("Dirty:") < 1024);
    if (m == MAP_FAILED) return;
    for (long i = 0; i < own / 4; i++) m[i] = dice(&s);
    int f = open(p, O_RDWR | O_CREAT | O_TRUNC, 0600), bad = 0;
    double t = now();
    for (long i = 0; i < size; i++) {
        bad += write(f, (char *)m + (i % 16 << 16), 65536) != 65536;
        if (i % 32 == 0) most = MAX(most, meminfo("Dirty:"));
    }
    t = now() - t;
    printf("  %ld MiB in small pieces: %.0f MiB/s, at most %ld of %ld MiB waited\n", size / 16, size / 16 / t,
        most / 1024, room / 1024);
    CHECK(!bad && most > 0 && most < room / 3);
    s = SEED(6);
    for (long i = 0; i < own / 4; i++) bad += m[i] != dice(&s);  // it was away and came back
    CHECK(!bad);
    CHECK(fsync(f) == 0 && meminfo("Dirty:") < 1024);
    char *b = malloc(65536);
    for (long i = 0; i < size; i += 7)
        bad += pread(f, b, 65536, i << 16) != 65536 || memcmp(b, (char *)m + (i % 16 << 16), 65536);
    CHECK(!bad);
    free(b);
    close(f);
    munmap(m, own);
    CHECK(unlink(p) == 0);
}

static void t_disk(const char *dev, const char *at) {
    double t = now();
    signal(SIGPIPE, SIG_IGN);
    d_twice(dev, at), printf("  twice %.1f s\n", now() - t);
    d_nested(at), printf("  nested %.1f s\n", now() - t);
    d_gaps(dev, at), printf("  gaps %.1f s\n", now() - t);
    d_unmount(dev, at), printf("  unmount %.1f s\n", now() - t);
    d_cold(dev, at), printf("  cold %.1f s\n", now() - t);
    d_limit(at), printf("  limit %.1f s\n", now() - t);
    signal(SIGPIPE, SIG_DFL);
}
