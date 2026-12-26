// SPDX-License-Identifier: GPL-3.0-or-later
// Archives, compression and checksums.
#include "box.h"
#include <bearssl_hash.h>
#include <libgen.h>
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "../../third_party/miniz/miniz.h"

// ---- streams that are gzip or plain -------------------------------------------------------------
struct zs {
    int fd, gz, out, eof, err;
    mz_stream z;
    u8 buf[65536];
    size_t n, pos;
    mz_ulong crc;
    u64 total;
    pid_t helper;
};

static ssize_t full_read(int fd, void *b, size_t n) {
    size_t k = 0;
    while (k < n) {
        ssize_t r = read(fd, (char *)b + k, n - k);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return r < 0 ? -1 : (ssize_t)k;
        k += r;
    }
    return k;
}

static int full_write(int fd, const void *b, size_t n) {
    while (n) {
        ssize_t r = write(fd, b, n);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        b = (const char *)b + r;
        n -= r;
    }
    return 0;
}

static int zfill(struct zs *z) {
    if (z->pos < z->n) return 1;
    ssize_t r;
    do r = read(z->fd, z->buf, sizeof(z->buf));
    while (r < 0 && errno == EINTR);
    z->pos = 0;
    z->n = r > 0 ? r : 0;
    if (r < 0) z->err = 1;
    return r > 0;
}

static int zbyte(struct zs *z) { return zfill(z) ? z->buf[z->pos++] : -1; }

static int gz_header(struct zs *z) {  // 1 ok, 0 end of file, -1 not gzip
    int a = zbyte(z);
    if (a < 0) return 0;
    if (a != 0x1f || zbyte(z) != 0x8b || zbyte(z) != 8) return -1;
    int f = zbyte(z);
    for (int i = 0; i < 6; i++) zbyte(z);
    if (f & 4) {
        int l = zbyte(z);
        l |= zbyte(z) << 8;
        while (l-- > 0) zbyte(z);
    }
    if (f & 8)
        while (zbyte(z) > 0);
    if (f & 16)
        while (zbyte(z) > 0);
    if (f & 2) {
        zbyte(z);
        zbyte(z);
    }
    memset(&z->z, 0, sizeof(z->z));
    mz_inflateInit2(&z->z, -15);
    z->crc = MZ_CRC32_INIT;
    z->total = 0;
    return 1;
}

static struct zs *zopen_read(int fd, int force) {  // detects the compression
    struct zs *z = xmalloc(sizeof(*z));
    memset(z, 0, sizeof(*z));
    z->fd = fd;
    ssize_t r = full_read(fd, z->buf, 512);
    z->n = MAX(r, 0);
    const u8 *b = z->buf;
    if (z->n > 2 && b[0] == 0x1f && b[1] == 0x8b) {
        z->gz = 1;
        if (gz_header(z) != 1) z->err = 1;
        return z;
    }
    if (force) {
        z->err = 2;
        return z;
    }
    const char *h = z->n > 6 &&
            !memcmp(b,
                "\xfd"
                "7zXZ",
                6)
        ? "xz"
        : z->n > 4 && !memcmp(b, "\x28\xb5\x2f\xfd", 4) ? "zstd"
        : z->n > 3 && !memcmp(b, "BZh", 3)              ? "bzip2"
                                                        : NULL;
    if (h) {
        int p[2], q[2];
        if (pipe(p) || pipe(q)) die("cannot create a pipe");
        pid_t feed = fork();
        if (!feed) {
            close(p[0]);
            close(q[0]);
            close(q[1]);
            full_write(p[1], b, z->n);
            copy_fd(fd, p[1]);
            _exit(0);
        }
        z->helper = fork();
        if (!z->helper) {
            dup2(p[0], 0);
            dup2(q[1], 1);
            close(p[0]);
            close(p[1]);
            close(q[0]);
            close(q[1]);
            execlp(h, h, "-dc", NULL);
            fprintf(stderr, "%s: this archive needs the program '%s'\n", prog, h);
            _exit(127);
        }
        close(p[0]);
        close(p[1]);
        close(q[1]);
        z->fd = q[0];
        z->n = z->pos = 0;
    }
    return z;
}

static ssize_t zread(struct zs *z, void *out, size_t n) {
    size_t k = 0;
    if (!z->gz) {
        while (k < n && zfill(z)) {
            size_t m = MIN(n - k, z->n - z->pos);
            memcpy((char *)out + k, z->buf + z->pos, m);
            z->pos += m;
            k += m;
        }
        return z->err ? -1 : (ssize_t)k;
    }
    while (k < n && !z->eof) {
        if (!zfill(z)) {
            z->err = 1;
            return -1;
        }
        z->z.next_in = z->buf + z->pos;
        z->z.avail_in = z->n - z->pos;
        z->z.next_out = (u8 *)out + k;
        z->z.avail_out = n - k;
        int e = mz_inflate(&z->z, MZ_SYNC_FLUSH);
        size_t got = n - k - z->z.avail_out;
        z->pos = z->n - z->z.avail_in;
        z->crc = mz_crc32(z->crc, (u8 *)out + k, got);
        z->total += got;
        k += got;
        if (e == MZ_STREAM_END) {
            mz_inflateEnd(&z->z);
            u32 t[2] = { 0 };
            for (int i = 0; i < 8; i++) {
                int c = zbyte(z);
                if (c < 0) {
                    z->err = 1;
                    return -1;
                }
                ((u8 *)t)[i] = c;
            }
            if (t[0] != (u32)z->crc || t[1] != (u32)z->total) {
                z->err = 1;
                return -1;
            }
            int h = gz_header(z);
            if (h != 1) z->eof = 1;
        } else if (e != MZ_OK && e != MZ_BUF_ERROR) {
            z->err = 1;
            return -1;
        }
    }
    return k;
}

static struct zs *zopen_write(int fd, int gz, int level, const char *name) {
    struct zs *z = xmalloc(sizeof(*z));
    memset(z, 0, sizeof(*z));
    z->fd = fd;
    z->gz = gz;
    z->out = 1;
    if (gz) {
        u8 h[10] = { 0x1f, 0x8b, 8, name ? 8 : 0, 0, 0, 0, 0, level == 9 ? 2 : level == 1 ? 4 : 0, 3 };
        z->err = full_write(fd, h, 10) != 0;
        if (name) z->err |= full_write(fd, name, strlen(name) + 1) != 0;
        mz_deflateInit2(&z->z, level, MZ_DEFLATED, -15, 9, MZ_DEFAULT_STRATEGY);
        z->crc = MZ_CRC32_INIT;
    }
    return z;
}

static int zwrite(struct zs *z, const void *p, size_t n) {
    if (!z->gz) return full_write(z->fd, p, n);
    z->crc = mz_crc32(z->crc, p, n);
    z->total += n;
    z->z.next_in = p;
    z->z.avail_in = n;
    while (z->z.avail_in) {
        z->z.next_out = z->buf;
        z->z.avail_out = sizeof(z->buf);
        if (mz_deflate(&z->z, MZ_NO_FLUSH) != MZ_OK) return -1;
        if (full_write(z->fd, z->buf, sizeof(z->buf) - z->z.avail_out)) return -1;
    }
    return 0;
}

static int zclose(struct zs *z) {
    int r = z->err != 0;
    if (z->out && z->gz) {
        for (int e = MZ_OK; e == MZ_OK;) {
            z->z.next_out = z->buf;
            z->z.avail_out = sizeof(z->buf);
            e = mz_deflate(&z->z, MZ_FINISH);
            if (e != MZ_OK && e != MZ_STREAM_END) r = 1;
            if (full_write(z->fd, z->buf, sizeof(z->buf) - z->z.avail_out)) r = 1;
        }
        mz_deflateEnd(&z->z);
        u32 t[2] = { z->crc, z->total };
        if (full_write(z->fd, t, 8)) r = 1;
    }
    if (z->helper) {
        int st;
        close(z->fd);
        if (waitpid(z->helper, &st, 0) > 0 && (!WIFEXITED(st) || (WEXITSTATUS(st) && WEXITSTATUS(st) != 128 + SIGPIPE)))
            r = 1;
    }
    free(z);
    return r;
}

// ---- gzip ---------------------------------------------------------------------------------------
int gzip_main(int argc, char **argv) {
    int o, d = !strcmp(prog, "gunzip") || !strcmp(prog, "zcat"), c = !strcmp(prog, "zcat"), k = 0, f = 0, t = 0, lv = 6,
           r = 0, nm = 1;
    static const struct option L[] = { { "decompress", 0, 0, 'd' }, { "stdout", 0, 0, 'c' }, { "keep", 0, 0, 'k' },
        { "force", 0, 0, 'f' }, { "test", 0, 0, 't' }, { "best", 0, 0, '9' }, { "fast", 0, 0, '1' },
        { "no-name", 0, 0, 'n' }, { 0 } };
    while ((o = getopt_long(argc, argv, "dckftvqnN123456789", L, NULL)) != -1) switch (o) {
        case 'd': d = 1; break;
        case 'c': c = 1; break;
        case 'k': k = 1; break;
        case 'f': f = 1; break;
        case 't': t = d = 1; break;
        case 'n': nm = 0; break;
        case 'v':
        case 'q':
        case 'N': break;
        case '?': return usage();
        default: lv = o - '0';
        }
    int n = argc - optind;
    char *dash[] = { "-" }, **a = n ? argv + optind : dash;
    if (!n) n = 1;
    static char b[1 << 16];
    for (int i = 0; i < n; i++) {
        int std = !strcmp(a[i], "-"), in = std ? 0 : open(a[i], O_RDONLY | O_CLOEXEC), out = 1;
        struct stat s = { 0 };
        if (in < 0) {
            r = warn("%s", a[i]);
            continue;
        }
        char to[PATH_MAX] = "";
        fstat(in, &s);
        if (!std && S_ISDIR(s.st_mode)) {
            r = warnx("%s is a directory", a[i]);
            close(in);
            continue;
        }
        if (!std && !c && !t) {
            size_t l = strlen(a[i]);
            if (d) {
                if (l > 3 && !strcmp(a[i] + l - 3, ".gz")) snprintf(to, sizeof(to), "%.*s", (int)l - 3, a[i]);
                else if (l > 4 && !strcmp(a[i] + l - 4, ".tgz")) snprintf(to, sizeof(to), "%.*s.tar", (int)l - 4, a[i]);
                else {
                    r = warnx("%s: the name does not end in .gz", a[i]);
                    close(in);
                    continue;
                }
            } else snprintf(to, sizeof(to), "%s.gz", a[i]);
            if (!f && !access(to, F_OK)) {
                r = warnx("%s exists already", to);
                close(in);
                continue;
            }
            out = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, s.st_mode & 0777);
            if (out < 0) {
                r = warn("%s", to);
                close(in);
                continue;
            }
        }
        int bad = 0;
        ssize_t m;
        if (d) {
            struct zs *z = zopen_read(in, 1);
            if (z->err == 2 && f && c) {
                full_write(1, z->buf, z->n);
                copy_fd(in, 1);
                free(z);
                z = NULL;
            } else if (z->err) {
                bad = warnx("%s is not compressed with gzip", a[i]);
                free(z);
                z = NULL;
            }
            if (z) {
                while ((m = zread(z, b, sizeof(b))) > 0)
                    if (!t && full_write(out, b, m)) {
                        bad = warn("cannot write");
                        break;
                    }
                if (zclose(z)) bad = warnx("%s is damaged", a[i]);
            }
        } else {
            char *base = std || !nm ? NULL : basename(a[i]);
            if (out == 1 && isatty(1) && !f) return warnx("compressed data does not belong on a terminal");
            struct zs *z = zopen_write(out, 1, lv, base);
            while ((m = full_read(in, b, sizeof(b))) > 0)
                if (zwrite(z, b, m)) {
                    bad = warn("cannot write");
                    break;
                }
            if (zclose(z)) bad = warn("cannot write");
        }
        if (!std) close(in);
        if (*to) {
            struct timespec ts[2] = { s.st_atim, s.st_mtim };
            futimens(out, ts);
            if (close(out)) bad = warn("%s", to);
            if (bad) unlink(to);
            else if (!k) unlink(a[i]);
        }
        r |= bad;
    }
    return r;
}

// ---- tar ----------------------------------------------------------------------------------------
struct thdr {
    char name[100], mode[8], uid[8], gid[8], size[12], mtime[12], sum[8], type, link[100], magic[8], uname[32],
        gname[32], major[8], minor[8], prefix[155], pad[12];
};

static struct {
    int v, p, strip, k, o, keep, num, deref, out;
    char *ex[32];
    int nex;
    char *want[64];
    int nw;
} T;

static struct {
    dev_t d;
    ino_t i;
    char *n;
} *hl;

static int nhl;

static struct {
    char *to, *at;
} *late;

static int nlate;

static u64 tnum(const char *p, int n) {
    u64 v = 0;
    if ((u8)*p & 0x80) {
        v = *p & 0x7f;
        for (int i = 1; i < n; i++) v = v << 8 | (u8)p[i];
        return v;
    }
    while (n && *p == ' ') {
        p++;
        n--;
    }
    while (n-- && *p >= '0' && *p <= '7') v = v * 8 + *p++ - '0';
    return v;
}

static void tput(char *p, int n, u64 v) {
    if (n > 8 && v >> (3 * (n - 1))) {
        for (int i = n - 1; i > 0; i--) {
            p[i] = v;
            v >>= 8;
        }
        *p = (char)0x80;
    } else snprintf(p, n, "%0*llo", n - 1, (unsigned long long)v & (n > 8 ? ~0ull : (1ull << (3 * (n - 1))) - 1));
}

static int excluded(const char *n) {
    for (int i = 0; i < T.nex; i++) {
        if (!fnmatch(T.ex[i], n, FNM_LEADING_DIR)) return 1;
        for (const char *p = n; (p = strchr(p, '/'));)
            if (!fnmatch(T.ex[i], ++p, FNM_LEADING_DIR)) return 1;
    }
    return 0;
}

static int tblock(struct zs *z, struct thdr *h) {
    memset(h->sum, ' ', 8);
    unsigned s = 0;
    for (int i = 0; i < 512; i++) s += ((u8 *)h)[i];
    snprintf(h->sum, 8, "%06o", s);
    h->sum[7] = ' ';
    return zwrite(z, h, 512);
}

static int tlong(struct zs *z, char type, const char *s) {
    struct thdr h = { 0 };
    static const char zero[512];
    size_t n = strlen(s) + 1;
    strcpy(h.name, "././@LongLink");
    tput(h.mode, 8, 0);
    tput(h.uid, 8, 0);
    tput(h.gid, 8, 0);
    tput(h.size, 12, n);
    tput(h.mtime, 12, 0);
    h.type = type;
    memcpy(h.magic, "ustar  ", 8);
    return tblock(z, &h) || zwrite(z, s, n) || (n % 512 && zwrite(z, zero, 512 - n % 512));
}

static int tar_add(struct zs *z, const char *path) {
    struct stat s;
    if (T.deref ? stat(path, &s) : lstat(path, &s)) return warn("%s", path);
    if (excluded(path)) return 0;
    if (S_ISSOCK(s.st_mode)) return 0;
    struct thdr h = { 0 };
    char n[PATH_MAX], l[PATH_MAX] = "";
    const char *p = path;
    while (*p == '/') p++;
    if (!*p) p = ".";
    snprintf(n, sizeof(n), "%s%s", p, S_ISDIR(s.st_mode) && p[strlen(p) - 1] != '/' ? "/" : "");
    int r = 0;
    tput(h.mode, 8, s.st_mode & 07777);
    tput(h.uid, 8, s.st_uid);
    tput(h.gid, 8, s.st_gid);
    tput(h.size, 12, 0);
    tput(h.mtime, 12, MAX(s.st_mtime, 0));
    memcpy(h.magic, "ustar  ", 8);
    snprintf(h.uname, 32, "%s", user_name(s.st_uid));
    snprintf(h.gname, 32, "%s", group_name(s.st_gid));
    h.type = S_ISDIR(s.st_mode) ? '5'
        : S_ISLNK(s.st_mode)    ? '2'
        : S_ISCHR(s.st_mode)    ? '3'
        : S_ISBLK(s.st_mode)    ? '4'
        : S_ISFIFO(s.st_mode)   ? '6'
                                : '0';
    if (h.type == '2') {
        ssize_t k = readlink(path, l, sizeof(l) - 1);
        if (k < 0) return warn("%s", path);
        l[k] = 0;
    }
    if (h.type == '3' || h.type == '4') {
        tput(h.major, 8, major(s.st_rdev));
        tput(h.minor, 8, minor(s.st_rdev));
    }
    if (h.type == '0' && s.st_nlink > 1) {
        for (int i = 0; i < nhl; i++)
            if (hl[i].i == s.st_ino && hl[i].d == s.st_dev) {
                h.type = '1';
                snprintf(l, sizeof(l), "%s", hl[i].n);
            }
        if (h.type == '0') {
            hl = xrealloc(hl, (nhl + 1) * sizeof(*hl));
            hl[nhl].d = s.st_dev;
            hl[nhl].i = s.st_ino;
            hl[nhl++].n = xstrdup(n);
        }
    }
    int f = -1;
    if (h.type == '0') {
        if ((f = open(path, O_RDONLY | O_CLOEXEC)) < 0) return warn("%s", path);
        tput(h.size, 12, s.st_size);
    }
    if (strlen(n) > 100 && tlong(z, 'L', n)) die("cannot write");
    if (strlen(l) > 100 && tlong(z, 'K', l)) die("cannot write");
    memcpy(h.name, n, MIN(strlen(n), (size_t)100));
    memcpy(h.link, l, MIN(strlen(l), (size_t)100));
    if (tblock(z, &h)) die("cannot write: %s", strerror(errno));
    if (T.v) fprintf(T.out ? stderr : stdout, "%s\n", n);
    if (f >= 0) {
        static char b[65536];
        long long left = s.st_size;
        while (left > 0) {
            ssize_t k = read(f, b, MIN(left, (long long)sizeof(b)));
            if (k <= 0) {
                memset(b, 0, sizeof(b));
                k = MIN(left, (long long)sizeof(b));
                r = warnx("%s became shorter while it was read", path);
            }
            if (zwrite(z, b, k)) die("cannot write: %s", strerror(errno));
            left -= k;
        }
        close(f);
        static const char zero[512];
        if (s.st_size % 512) zwrite(z, zero, 512 - s.st_size % 512);
    }
    if (h.type == '5') {
        DIR *d = opendir(path);
        struct dirent *e;
        char **v = NULL;
        int c = 0;
        if (!d) return warn("%s", path);
        while ((e = readdir(d)))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
                v = xrealloc(v, (c + 1) * sizeof(char *));
                v[c++] = xstrdup(e->d_name);
            }
        closedir(d);
        for (int i = 0; i < c; i++) {
            char *q = joinpath(path, v[i]);
            r |= tar_add(z, q);
            free(q);
            free(v[i]);
        }
        free(v);
    }
    return r;
}

static int safe_path(char *n) {
    while (*n == '/') memmove(n, n + 1, strlen(n));
    for (char *p = n; *p; p += *p != 0) {
        size_t l = strcspn(p, "/");
        if (l == 2 && p[0] == '.' && p[1] == '.') return 0;
        p += l;
        if (!*p) break;
    }
    return 1;
}

static void parents(const char *n) {
    char b[PATH_MAX];
    snprintf(b, sizeof(b), "%s", n);
    for (char *p = b + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(b, 0777);
            *p = '/';
        }
}

static int tar_read(struct zs *z, int list) {
    struct thdr h;
    char name[PATH_MAX] = "", link[PATH_MAX] = "", raw[PATH_MAX];
    int r = 0, zeros = 0;
    static char b[65536];
    long long psize = -1, pmtime = -1;
    char *hit = xmalloc(T.nw + 1);
    memset(hit, 0, T.nw + 1);
    struct {
        char *n;
        time_t t;
        mode_t m;
    } *dirs = NULL;
    int nd = 0;
    for (;;) {
        ssize_t k = zread(z, &h, 512);
        if (k != 512) {
            if (k || z->err) { r = warnx("the archive is damaged or incomplete"); }
            break;
        }
        int empty = 1;
        for (int i = 0; i < 512; i++)
            if (((u8 *)&h)[i]) {
                empty = 0;
                break;
            }
        if (empty) {
            if (++zeros == 2) break;
            continue;
        }
        zeros = 0;
        unsigned s = 0, want = tnum(h.sum, 8);
        for (int i = 0; i < 512; i++) s += i >= 148 && i < 156 ? ' ' : ((u8 *)&h)[i];
        if (s != want) {
            r = warnx("this is not a tar archive, or it is damaged");
            break;
        }
        long long size = tnum(h.size, 12), pad;
        if (h.type == 'L' || h.type == 'K' || h.type == 'x' || h.type == 'g') {
            char *t = xmalloc(size + 1);
            if (size > 1 << 20 || zread(z, t, size) != size) {
                r = warnx("the archive is damaged");
                break;
            }
            t[size] = 0;
            pad = (512 - size % 512) % 512;
            zread(z, b, pad);
            if (h.type == 'L') snprintf(name, sizeof(name), "%s", t);
            else if (h.type == 'K') snprintf(link, sizeof(link), "%s", t);
            else if (h.type == 'x')
                for (char *p = t; p < t + size;) {
                    char *e;
                    long l = strtol(p, &e, 10);
                    if (l <= 0 || p + l > t + size) break;
                    p[l - 1] = 0;
                    e++;
                    if (!strncmp(e, "path=", 5)) snprintf(name, sizeof(name), "%s", e + 5);
                    else if (!strncmp(e, "linkpath=", 9)) snprintf(link, sizeof(link), "%s", e + 9);
                    else if (!strncmp(e, "size=", 5)) psize = atoll(e + 5);
                    else if (!strncmp(e, "mtime=", 6)) pmtime = atoll(e + 6);
                    p += l;
                }
            free(t);
            continue;
        }
        if (!*name) {
            if (*h.prefix && !memcmp(h.magic, "ustar", 6))
                snprintf(name, sizeof(name), "%.155s/%.100s", h.prefix, h.name);
            else snprintf(name, sizeof(name), "%.100s", h.name);
        }
        if (!*link) snprintf(link, sizeof(link), "%.100s", h.link);
        if (psize >= 0) size = psize;
        time_t mt = pmtime >= 0 ? pmtime : (time_t)tnum(h.mtime, 12);
        mode_t mode = tnum(h.mode, 8);
        snprintf(raw, sizeof(raw), "%s", name);
        char *n = name;
        for (int i = 0; i < T.strip && *n; i++) {
            n += strcspn(n, "/");
            while (*n == '/') n++;
        }
        int take = !excluded(raw) && *n;
        if (T.nw) {
            int any = 0;
            for (int i = 0; i < T.nw; i++)
                if (!fnmatch(T.want[i], raw, FNM_LEADING_DIR) ||
                    !strncmp(raw, T.want[i], strlen(T.want[i]) + (T.want[i][strlen(T.want[i]) - 1] == '/' ? 0 : 1))) {
                    any = hit[i] = 1;
                }
            take &= any;
        }
        char type = h.type ? h.type : '0';
        if (type == '0' && n[0] && n[strlen(n) - 1] == '/') type = '5';
        int has = type == '0' || type == '7' || type == 'S';
        long long left = has ? size : 0;
        if (take && list) {
            if (T.v) {
                char m[12], t[32];
                mode_str(mode |
                        (type == '5'          ? S_IFDIR
                                : type == '2' ? S_IFLNK
                                : type == '3' ? S_IFCHR
                                : type == '4' ? S_IFBLK
                                              : S_IFREG),
                    m);
                strftime(t, sizeof(t), "%Y-%m-%d %H:%M", localtime(&mt));
                printf(
                    "%s %.31s/%.31s %10lld %s %s", m, *h.uname ? h.uname : "-", *h.gname ? h.gname : "-", size, t, raw);
                if (type == '2') printf(" -> %s", link);
                else if (type == '1') printf(" link to %s", link);
                putchar('\n');
            } else puts(raw);
        } else if (take && T.o) {
            while (left > 0) {
                ssize_t g2 = zread(z, b, MIN(left, (long long)sizeof(b)));
                if (g2 <= 0) break;
                fwrite(b, 1, g2, stdout);
                left -= g2;
            }
        } else if (take && !safe_path(n)) r = warnx("%s: skipped, it points outside of the target directory", raw);
        else if (take && *n) {
            if (T.v) puts(raw);
            size_t nl = strlen(n);
            while (nl > 1 && n[nl - 1] == '/') n[--nl] = 0;
            if (strcmp(n, ".")) parents(n);
            struct stat st;
            int there = !lstat(n, &st);
            if (there && type != '5' && !T.keep && !S_ISDIR(st.st_mode)) {
                unlink(n);
                there = 0;
            }
            if (there && T.keep && type != '5')
                ;
            else if (type == '5') {
                if (mkdir(n, 0700) && (errno != EEXIST || stat(n, &st) || !S_ISDIR(st.st_mode))) r = warn("%s", n);
                else {
                    dirs = xrealloc(dirs, (nd + 1) * sizeof(*dirs));
                    dirs[nd].n = xstrdup(n);
                    dirs[nd].t = mt;
                    dirs[nd++].m = mode;
                }
            } else if (type ==
                '2') {  // links that leave the directory are created last, so nothing is written through them
                char x[PATH_MAX];
                snprintf(x, sizeof(x), "%s", link);
                if (*link == '/' || !safe_path(x)) {
                    late = xrealloc(late, (nlate + 1) * sizeof(*late));
                    late[nlate].to = xstrdup(link);
                    late[nlate++].at = xstrdup(n);
                } else if (symlink(link, n)) r = warn("%s", n);
            } else if (type == '1') {
                char *q = link;
                for (int i = 0; i < T.strip && *q; i++) {
                    q += strcspn(q, "/");
                    while (*q == '/') q++;
                }
                if (!safe_path(q) || linkat(AT_FDCWD, q, AT_FDCWD, n, 0)) r = warn("%s", n);
            } else if (type == '3' || type == '4' || type == '6') {
                if (mknod(n,
                        (mode & 0777) |
                            (type == '3'          ? S_IFCHR
                                    : type == '4' ? S_IFBLK
                                                  : S_IFIFO),
                        makedev(tnum(h.major, 8), tnum(h.minor, 8))))
                    r = warn("%s", n);
            } else {
                int f = open(n, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
                if (f < 0) r = warn("%s", n);
                else {
                    while (left > 0) {
                        ssize_t g2 = zread(z, b, MIN(left, (long long)sizeof(b)));
                        if (g2 <= 0) {
                            r = warnx("the archive ends too early");
                            break;
                        }
                        if (full_write(f, b, g2)) {
                            r = warn("%s", n);
                            break;
                        }
                        left -= g2;
                    }
                    if (!geteuid() && !T.num) fchown(f, tnum(h.uid, 8), tnum(h.gid, 8));
                    mode_t um = umask(0);
                    umask(um);
                    fchmod(f, T.p || !geteuid() ? mode & 07777 : mode & 0777 & ~um);
                    struct timespec ts[2] = { { mt, 0 }, { mt, 0 } };
                    futimens(f, ts);
                    if (close(f)) r = warn("%s", n);
                }
            }
        }
        while (left > 0) {
            ssize_t g2 = zread(z, b, MIN(left, (long long)sizeof(b)));
            if (g2 <= 0) {
                r = warnx("the archive ends too early");
                goto out;
            }
            left -= g2;
        }
        if (has && size % 512) zread(z, b, 512 - size % 512);
        *name = *link = 0;
        psize = pmtime = -1;
    }

out:
    for (int i = nd - 1; i >= 0; i--) {
        mode_t um = umask(0);
        umask(um);
        chmod(dirs[i].n, T.p || !geteuid() ? dirs[i].m & 07777 : dirs[i].m & 0777 & ~um);
        struct timespec ts[2] = { { dirs[i].t, 0 }, { dirs[i].t, 0 } };
        utimensat(AT_FDCWD, dirs[i].n, ts, 0);
    }
    for (int i = 0; i < nlate; i++)
        if (symlink(late[i].to, late[i].at)) r = warn("%s", late[i].at);
    for (int i = 0; i < T.nw; i++)
        if (!hit[i]) r = warnx("%s is not in the archive", T.want[i]);
    return r;
}

int tar_main(int argc, char **argv) {
    static const struct option L[] = { { "create", 0, 0, 'c' }, { "extract", 0, 0, 'x' }, { "get", 0, 0, 'x' },
        { "list", 0, 0, 't' }, { "file", 1, 0, 'f' }, { "gzip", 0, 0, 'z' }, { "verbose", 0, 0, 'v' },
        { "directory", 1, 0, 'C' }, { "strip-components", 1, 0, 1 }, { "exclude", 1, 0, 2 }, { "to-stdout", 0, 0, 'O' },
        { "preserve-permissions", 0, 0, 'p' }, { "keep-old-files", 0, 0, 'k' }, { "no-same-owner", 0, 0, 'o' },
        { "dereference", 0, 0, 'h' }, { "no-same-permissions", 0, 0, 3 }, { "overwrite", 0, 0, 3 },
        { "numeric-owner", 0, 0, 3 }, { "warning", 1, 0, 3 }, { "auto-compress", 0, 0, 'a' }, { "xz", 0, 0, 'J' },
        { "zstd", 0, 0, 'Z' }, { "bzip2", 0, 0, 'j' }, { "files-from", 1, 0, 'T' }, { 0 } };
    if (argc > 1 && argv[1][0] != '-') {
        char *a = xmalloc(strlen(argv[1]) + 2);
        sprintf(a, "-%s", argv[1]);
        size_t l = strlen(a);
        char *fx = strchr(a, 'f');
        if (fx && fx[1]) {
            memmove(fx, fx + 1, strlen(fx));
            a[l - 1] = 'f';
        }
        argv[1] = a;
    }
    int o, op = 0, gz = 0, xz = 0;
    const char *f = NULL, *C = NULL, *from = NULL;
    while ((o = getopt_long(argc, argv, "cxtf:zvC:OpkohajJmT:", L, NULL)) != -1) switch (o) {
        case 'c':
        case 'x':
        case 't': op = o; break;
        case 'f': f = optarg; break;
        case 'z': gz = 1; break;
        case 'a': gz = 2; break;
        case 'v': T.v++; break;
        case 'C': C = optarg; break;
        case 'O': T.o = 1; break;
        case 'p': T.p = 1; break;
        case 'k': T.keep = 1; break;
        case 'o': T.num = 1; break;
        case 'h': T.deref = 1; break;
        case 1: T.strip = atoi(optarg); break;
        case 2:
            if (T.nex < 32) T.ex[T.nex++] = optarg;
            break;
        case 'T': from = optarg; break;
        case 'J':
        case 'j':
        case 'Z': xz = o; break;
        case 3:
        case 'm': break;
        default: return usage();
        }
    if (!op) return usage();
    if (op == 'c') {
        if (optind == argc && !from) return warnx("nothing to put into the archive");
        if (gz == 2) {
            gz = f && (strstr(f, ".gz") || strstr(f, ".tgz"));
            if (f && (strstr(f, ".xz") || strstr(f, ".txz"))) xz = 'J';
            if (f && strstr(f, ".zst")) xz = 'Z';
            if (f && strstr(f, ".bz2")) xz = 'j';
        }
        int fd = f && strcmp(f, "-") ? open(f, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666) : 1;
        if (fd < 0) return warn("%s", f);
        if (fd == 1 && isatty(1)) return warnx("an archive does not belong on a terminal, use -f FILE");
        T.out = fd == 1;
        pid_t hp = 0;
        int file = fd;
        if (xz) {
            const char *hn = xz == 'J' ? "xz" : xz == 'j' ? "bzip2" : "zstd";
            int pp[2];
            if (pipe2(pp, O_CLOEXEC)) return warn("pipe");
            if (!(hp = fork())) {
                dup2(pp[0], 0);
                dup2(fd, 1);
                execlp(hn, hn, "-cq", (char *)NULL);
                warn("%s", hn);
                _exit(127);
            }
            close(pp[0]);
            fd = pp[1];
            gz = 0;
        }
        if (C && chdir(C)) return warn("%s", C);
        struct zs *z = zopen_write(fd, gz, 6, NULL);
        int r = 0;
        for (int i = optind; i < argc; i++) {
            if (!strcmp(argv[i], "-C") && i + 1 < argc) {
                if (chdir(argv[++i])) return warn("%s", argv[i]);
                continue;
            }
            r |= tar_add(z, argv[i]);
        }
        if (from) {
            FILE *l = open_in(from);
            char b[PATH_MAX];
            if (!l) return 1;
            while (fgets(b, sizeof(b), l)) {
                b[strcspn(b, "\n")] = 0;
                if (*b) r |= tar_add(z, b);
            }
        }
        static const char end[1024];
        if (zwrite(z, end, 1024)) r = warn("cannot write");
        if (zclose(z)) r = warn("cannot write");
        if (hp) {
            int st;
            close(fd);
            fd = file;
            if (waitpid(hp, &st, 0) < 0 || st) r = warnx("the archive could not be compressed");
        }
        if (fd != 1 && close(fd)) r = warn("%s", f);
        return r;
    }
    int fd = f && strcmp(f, "-") ? open(f, O_RDONLY | O_CLOEXEC) : 0;
    if (fd < 0) return warn("%s", f);
    if (C && chdir(C)) return warn("%s", C);
    for (int i = optind; i < argc && T.nw < 64; i++) T.want[T.nw++] = argv[i];
    struct zs *z = zopen_read(fd, 0);
    int r = tar_read(z, op == 't');
    while (zread(z, (char[4096]){ 0 }, 4096) > 0);
    return r | zclose(z);
}

// ---- zip ----------------------------------------------------------------------------------------
static int zip_add(mz_zip_archive *z, const char *p, int rec, int quiet, int lv) {
    struct stat s;
    if (stat(p, &s)) return warn("%s", p);
    const char *n = p;
    while (*n == '/' || !strncmp(n, "./", 2)) n += *n == '/' ? 1 : 2;
    if (S_ISDIR(s.st_mode)) {
        int r = 0;
        if (*n && strcmp(n, ".")) {
            char *d = joinpath(n, "");
            mz_zip_writer_add_mem(z, d, "", 0, 0);
            free(d);
        }
        if (!rec) return 0;
        DIR *d = opendir(p);
        struct dirent *e;
        if (!d) return warn("%s", p);
        while ((e = readdir(d)))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
                char *q = joinpath(p, e->d_name);
                r |= zip_add(z, q, rec, quiet, lv);
                free(q);
            }
        closedir(d);
        return r;
    }
    if (!S_ISREG(s.st_mode)) return 0;
    if (!quiet) printf("  adding: %s\n", n);
    FILE *f = fopen(p, "rb");
    if (!f) return warn("%s", p);
    time_t t = s.st_mtime;
    int ok = mz_zip_writer_add_cfile(z, n, f, s.st_size, &t, NULL, 0, lv, NULL, 0, NULL, 0);
    fclose(f);
    return ok ? 0 : warnx("%s: %s", p, mz_zip_get_error_string(mz_zip_get_last_error(z)));
}

int zip_main(int argc, char **argv) {
    int o, r = 0, rec = 0, q = 0, lv = 6;
    while ((o = getopt(argc, argv, "+rqj0123456789")) != -1)
        if (o == 'r') rec = 1;
        else if (o == 'q') q = 1;
        else if (isdigit(o)) lv = o - '0';
        else if (o != 'j') return usage();
    if (argc - optind < 2) return usage();
    char name[PATH_MAX];
    snprintf(name, sizeof(name), "%s%s", argv[optind], strchr(basename_of(argv[optind]), '.') ? "" : ".zip");
    mz_zip_archive z = { 0 };
    if (!mz_zip_writer_init_file(&z, name, 0)) return warnx("%s: cannot be created", name);
    for (int i = optind + 1; i < argc; i++) r |= zip_add(&z, argv[i], rec, q, lv);
    if (!mz_zip_writer_finalize_archive(&z) || !mz_zip_writer_end(&z)) r = warnx("%s: cannot be written", name);
    return r;
}

int unzip_main(int argc, char **argv) {
    int o, l = 0, q = 0, ov = 0, nv = 0, p = 0, r = 0;
    const char *dir = NULL;
    for (int pass = 0; pass < 2; pass++)
        while ((o = getopt(argc, argv, "loqd:pntv")) != -1) switch (o) {
            case 'l':
            case 'v': l = 1; break;
            case 'o': ov = 1; break;
            case 'n': nv = 1; break;
            case 'q': q = 1; break;
            case 'd': dir = optarg; break;
            case 'p': p = 1; break;
            case 't': l = 2; break;
            default: return usage();
            }
    if (optind == argc) return usage();
    mz_zip_archive z = { 0 };
    if (!mz_zip_reader_init_file(&z, argv[optind], 0)) {
        warnx("%s: %s", argv[optind], mz_zip_get_error_string(mz_zip_get_last_error(&z)));
        return 9;
    }
    if (dir) {
        mkdir(dir, 0777);
        if (chdir(dir)) return warn("%s", dir);
    }
    int n = mz_zip_reader_get_num_files(&z);
    u64 tot = 0;
    if (l == 1) puts("    Length      Date    Time    Name\n---------  ---------- -----   ----");
    for (int i = 0; i < n; i++) {
        mz_zip_archive_file_stat s;
        if (!mz_zip_reader_file_stat(&z, i, &s)) {
            r = warnx("entry %d is damaged", i);
            continue;
        }
        char *nm = s.m_filename;
        if (optind + 1 < argc) {
            int hit = 0;
            for (int k = optind + 1; k < argc; k++) hit |= !fnmatch(argv[k], nm, 0);
            if (!hit) continue;
        }
        if (l == 1) {
            char t[32];
            strftime(t, sizeof(t), "%Y-%m-%d %H:%M", localtime(&s.m_time));
            printf("%9llu  %s   %s\n", (unsigned long long)s.m_uncomp_size, t, nm);
            tot += s.m_uncomp_size;
            continue;
        }
        if (l == 2) {
            if (!mz_zip_validate_file(&z, i, 0)) r = warnx("%s is damaged", nm);
            continue;
        }
        if (p) {
            mz_zip_reader_extract_to_cfile(&z, i, stdout, 0);
            continue;
        }
        if (!safe_path(nm)) {
            r = warnx("%s: skipped, it points outside of the target directory", nm);
            continue;
        }
        parents(nm);
        if (s.m_is_directory) {
            mkdir(nm, 0777);
            continue;
        }
        struct stat st;
        if (!lstat(nm, &st)) {
            if (nv) continue;
            if (!ov && !ask("replace %s? ", nm)) continue;
            unlink(nm);
        }
        if (!q) printf("  extracting: %s\n", nm);
        if (!mz_zip_reader_extract_to_file(&z, i, nm, 0)) {
            r = warnx("%s: %s", nm, mz_zip_get_error_string(mz_zip_get_last_error(&z)));
            continue;
        }
        u32 m = s.m_external_attr >> 16;
        if ((s.m_version_made_by >> 8) == 3 && m) {
            if (S_ISLNK(m)) {
                char b[PATH_MAX];
                int f = open(nm, O_RDONLY);
                ssize_t k = f < 0 ? -1 : read(f, b, sizeof(b) - 1);
                if (f >= 0) close(f);
                if (k > 0) {
                    b[k] = 0;
                    unlink(nm);
                    late = xrealloc(late, (nlate + 1) * sizeof(*late));
                    late[nlate].to = xstrdup(b);
                    late[nlate++].at = xstrdup(nm);
                }
            } else {
                mode_t um = umask(0);
                umask(um);
                chmod(nm, m & 0777 & ~um);
            }
        }
    }
    for (int i = 0; i < nlate; i++)
        if (symlink(late[i].to, late[i].at)) r = warn("%s", late[i].at);
    if (l == 1)
        printf(
            "---------                     -------\n%9llu                     %d files\n", (unsigned long long)tot, n);
    mz_zip_reader_end(&z);
    return r;
}

// ---- checksums ----------------------------------------------------------------------------------
static const br_hash_class *hc;

static int hash_fd(int f, u8 *o) {
    br_hash_compat_context c;
    static u8 b[65536];
    ssize_t n;
    hc->init(&c.vtable);
    while ((n = read(f, b, sizeof(b))) > 0) hc->update(&c.vtable, b, n);
    hc->out(&c.vtable, o);
    return n < 0 ? -1 : (int)((hc->desc >> BR_HASHDESC_OUT_OFF) & BR_HASHDESC_OUT_MASK);
}

int sum_main(int argc, char **argv) {
    hc = !strcmp(prog, "md5sum")     ? &br_md5_vtable
        : !strcmp(prog, "sha1sum")   ? &br_sha1_vtable
        : !strcmp(prog, "sha224sum") ? &br_sha224_vtable
        : !strcmp(prog, "sha384sum") ? &br_sha384_vtable
        : !strcmp(prog, "sha512sum") ? &br_sha512_vtable
                                     : &br_sha256_vtable;
    int o, c = 0, q = 0, r = 0, bad = 0, bm = 0;
    static const struct option L[] = { { "check", 0, 0, 'c' }, { "quiet", 0, 0, 'q' }, { "status", 0, 0, 's' },
        { "binary", 0, 0, 'b' }, { "text", 0, 0, 't' }, { "ignore-missing", 0, 0, 'w' }, { "strict", 0, 0, 'w' },
        { 0 } };
    while ((o = getopt_long(argc, argv, "cbtsw", L, NULL)) != -1)
        if (o == 'c') c = 1;
        else if (o == 'q') q = 1;
        else if (o == 's') q = 2;
        else if (o == 'b') bm = 1;
        else if (o == '?') return usage();
    int n = argc - optind;
    char *dash[] = { "-" }, **a = n ? argv + optind : dash;
    if (!n) n = 1;
    u8 h[64];
    char x[129];
    for (int i = 0; i < n; i++) {
        if (c) {
            FILE *f = open_in(a[i]);
            char l[PATH_MAX + 200];
            int lines = 0;
            if (!f) return 1;
            while (fgets(l, sizeof(l), f)) {
                l[strcspn(l, "\r\n")] = 0;
                size_t k = strspn(l, "0123456789abcdefABCDEF");
                if (k < 32 || k > 128 || l[k] != ' ') continue;
                char *nm = l + k + 1;
                if (*nm == ' ' || *nm == '*') nm++;
                l[k] = 0;
                lines++;
                int g = open(nm, O_RDONLY), m = g < 0 ? -1 : hash_fd(g, h);
                if (g >= 0) close(g);
                for (int j = 0; j < m; j++) sprintf(x + j * 2, "%02x", h[j]);
                int ok = m > 0 && !strcasecmp(x, l);
                if (m < 0) warn("%s", nm);
                if (!q || (!ok && q < 2)) printf("%s: %s\n", nm, ok ? "OK" : "FAILED");
                if (!ok) {
                    r = 1;
                    bad++;
                }
            }
            if (bad && q < 2) warnx("%d of the files do not match", bad);
            if (!lines) r = warnx("%s: there are no checksums in this file", a[i]);
            continue;
        }
        int f = strcmp(a[i], "-") ? open(a[i], O_RDONLY) : 0, m = f < 0 ? -1 : hash_fd(f, h);
        if (m < 0) {
            r = warn("%s", a[i]);
            if (f > 0) close(f);
            continue;
        }
        if (f) close(f);
        for (int j = 0; j < m; j++) printf("%02x", h[j]);
        printf(bm ? " *%s\n" : "  %s\n", a[i]);
    }
    return r;
}

static int crc_one(FILE *f, const char *n) {
    static u8 b[65536];
    size_t k;
    mz_ulong c = MZ_CRC32_INIT;
    while ((k = fread(b, 1, sizeof(b), f)) > 0) c = mz_crc32(c, b, k);
    printf("%08lx  %s\n", (unsigned long)c, n);
    return 0;
}

int crc32_main(int argc, char **argv) { return each_file(argc - 1, argv + 1, crc_one); }
