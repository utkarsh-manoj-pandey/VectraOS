// SPDX-License-Identifier: GPL-3.0-or-later
// Small helpers shared by the desktop and its apps: UTF-8, files, formatting.
#include "aura.h"
#include <sys/inotify.h>

double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

int utf8_get(const char *s, u32 *cp) {
    u8 c = *s;
    if (!c) {
        *cp = 0;
        return 0;
    }
    if (c < 0x80) {
        *cp = c;
        return 1;
    }
    int n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 ? 2 : 0;
    u32 v = n ? c & (0xFF >> (n + 1)) : 0;
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            n = 0;
            break;
        }
        v = v << 6 | (s[i] & 0x3F);
    }
    if (!n) {
        *cp = 0xFFFD;
        return 1;
    }
    *cp = v;
    return n;
}

int utf8_put(char *s, u32 c) {
    if (c < 0x80) {
        s[0] = c;
        return 1;
    }
    if (c < 0x800) {
        s[0] = 0xC0 | c >> 6;
        s[1] = 0x80 | (c & 63);
        return 2;
    }
    if (c < 0x10000) {
        s[0] = 0xE0 | c >> 12;
        s[1] = 0x80 | (c >> 6 & 63);
        s[2] = 0x80 | (c & 63);
        return 3;
    }
    s[0] = 0xF0 | c >> 18;
    s[1] = 0x80 | (c >> 12 & 63);
    s[2] = 0x80 | (c >> 6 & 63);
    s[3] = 0x80 | (c & 63);
    return 4;
}

int utf8_prev(const char *s, int i) {
    if (i <= 0) return 0;
    i--;
    for (int k = 0; k < 3 && i > 0 && (s[i] & 0xC0) == 0x80; k++) i--;
    return i;
}

char *sfmt(const char *f, ...) {
    static _Thread_local char b[16][1024];
    static _Thread_local int k;
    char *p = b[k++ & 15];
    va_list a;
    va_start(a, f);
    vsnprintf(p, 1024, f, a);
    va_end(a);
    return p;
}

const char *size_str(double n) {
    static const char *const u[] = { "bytes", "KB", "MB", "GB", "TB", "PB" };
    int i = 0;
    while (n >= 1000 && i < 5) {
        n /= 1024;
        i++;
    }
    return !i ? sfmt("%.0f %s", n, n == 1 ? "byte" : "bytes") : sfmt(n < 10 ? "%.1f %s" : "%.0f %s", n, u[i]);
}

char *read_file(const char *path, size_t *len) {
    int f = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (len) *len = 0;
    if (f < 0) return NULL;
    if (fstat(f, &st) || S_ISDIR(st.st_mode) || st.st_size > 1L << 30) {
        close(f);
        return NULL;
    }
    size_t cap = st.st_size + 1, n = 0;
    if (cap < 4096) cap = 4096;
    char *b = malloc(cap);
    ssize_t r = 0;
    while (b && (r = read(f, b + n, cap - n - 1)) > 0) {
        n += r;
        if (n + 1 >= cap) {
            cap *= 2;
            char *t = realloc(b, cap);
            if (!t) {
                free(b);
                b = NULL;
            } else b = t;
        }
    }
    close(f);
    if (!b || r < 0) {
        free(b);
        return NULL;
    }
    b[n] = 0;
    if (len) *len = n;
    return b;
}

static int settling;

static void *settle(void *f) {
    fsync((int)(intptr_t)f);
    close((int)(intptr_t)f);
    __atomic_fetch_sub(&settling, 1, __ATOMIC_RELAXED);
    return NULL;
}

int write_file(const char *path, const void *d, size_t n) {
    char t[PATH_MAX + 16];
    snprintf(t, sizeof(t), "%s.%d~", path, getpid());
    struct stat st;
    bool there = !stat(path, &st);
    if (there && access(path, W_OK)) return -1;
    int f = open(t, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, there ? st.st_mode & 0777 : 0644), direct = 0;
    if (f < 0) {
        f = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        direct = 1;
    }
    if (f < 0) return -1;
    size_t o = 0;
    while (o < n) {
        ssize_t r = write(f, (const char *)d + o, n - o);
        if (r <= 0) {
            if (r < 0 && errno == EINTR) continue;
            int e = errno;
            close(f);
            if (!direct) unlink(t);
            errno = e;
            return -1;
        }
        o += r;
    }
    if (!direct && strstr(path, "/.config/aura/")) {
        // What the apps remember: the window does not wait until a slow disk has it. The kernel writes the contents
        // before the new name (v_rename in vecfs.c), so there is always the old or the new file, even without power.
        pthread_t th;
        pthread_attr_t at;
        if (rename(t, path)) {
            close(f);
            unlink(t);
            return -1;
        }
        pthread_attr_init(&at);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&at, 32 << 10);
        bool full = __atomic_fetch_add(&settling, 1, __ATOMIC_RELAXED) > 1;
        if (full || pthread_create(&th, &at, settle, (void *)(intptr_t)f)) {
            __atomic_fetch_sub(&settling, 1, __ATOMIC_RELAXED);
            close(f);
        }
        pthread_attr_destroy(&at);
        return 0;
    }
    if (fsync(f) && errno != EINVAL) {
        close(f);
        if (!direct) unlink(t);
        return -1;
    }
    if (close(f)) return -1;
    return direct || !rename(t, path) ? 0 : (unlink(t), -1);
}

const char *home_dir(void) {
    const char *h = getenv("HOME");
    if (h && *h) return h;
    struct passwd *p = getpwuid(getuid());
    return p ? p->pw_dir : "/";
}

const char *short_path(const char *path) {
    const char *h = home_dir();
    size_t n = strlen(h);
    return n > 1 && !strncmp(path, h, n) && (path[n] == '/' || !path[n]) ? sfmt("~%s", path + n) : path;
}

int folder_eye(int fd, const char *dir) {
    bool own = fd < 0;
    if (own) fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0) return -1;
    int what = IN_CREATE | IN_DELETE | IN_MOVE | IN_CLOSE_WRITE | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF;
    if (inotify_add_watch(fd, dir, what | IN_ONLYDIR) >= 0) return fd;
    if (own) close(fd);
    return -1;
}

bool folder_news(int fd) {
    char b[4096];
    bool any = false;
    while (read(fd, b, sizeof(b)) > 0) any = true;
    return any;
}

int mkdirs(const char *path) {
    char b[PATH_MAX];
    snprintf(b, sizeof(b), "%s", path);
    for (char *p = b + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(b, 0755);
            *p = '/';
        }
    return mkdir(b, 0755) && errno != EEXIST ? -1 : 0;
}

const char *config_path(const char *name) {
    static char b[PATH_MAX];
    snprintf(b, sizeof(b), "%s/.config/aura", home_dir());
    static bool made;
    if (!made) {
        mkdirs(b);
        made = true;
    }
    if (*name) {
        strncat(b, "/", sizeof(b) - strlen(b) - 1);
        strncat(b, name, sizeof(b) - strlen(b) - 1);
    }
    return b;
}

const char *file_ext(const char *p) {
    const char *b = strrchr(p, '/'), *d = strrchr(b ? b + 1 : p, '.');
    return d && d != (b ? b + 1 : p) ? d + 1 : "";
}

bool ext_in(const char *path, const char *list) {
    const char *e = file_ext(path);
    size_t l = strlen(e);
    if (!l || !list) return false;
    for (const char *p = list; *p;) {
        size_t n = strcspn(p, " ");
        if (n == l && !strncasecmp(p, e, n)) return true;
        p += n;
        p += strspn(p, " ");
    }
    return false;
}
