// SPDX-License-Identifier: GPL-3.0-or-later
// vecfs: create, inspect, check and extract VecFS filesystems. Runs on VectraOS and on any POSIX build host.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>
#include "../../kernel/include/vecfs_format.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#define MIN(a, b) ((a) < (b) ? (a) : (b))
static int fd = -1;
static struct vecfs_super sb;

static void die(const char *f, const char *a) {
    fprintf(stderr, "vecfs: ");
    fprintf(stderr, f, a);
    if (errno) fprintf(stderr, ": %s", strerror(errno));
    fputc('\n', stderr);
    exit(1);
}

static void *xalloc(size_t n) {
    void *p = calloc(1, n ? n : 1);
    if (!p) die("out of memory%s", "");
    return p;
}

// ---- checksums and compression ------------------------------------------------------------------
static u32 crc_tab[8][256];

static void crc_init(void) {
    for (u32 i = 0; i < 256; i++) {
        u32 c = i;
        for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0x82F63B78 : c >> 1;
        crc_tab[0][i] = c;
    }
    for (u32 i = 0; i < 256; i++)
        for (int t = 1; t < 8; t++) crc_tab[t][i] = (crc_tab[t - 1][i] >> 8) ^ crc_tab[0][crc_tab[t - 1][i] & 255];
}

static u32 crc32c(u32 crc, const void *b, size_t n) {
    const u8 *p = b;
    crc = ~crc;
    for (; n >= 8; n -= 8, p += 8) {
        u32 a, c;
        memcpy(&a, p, 4);
        memcpy(&c, p + 4, 4);
        a ^= crc;
        crc = crc_tab[7][a & 255] ^ crc_tab[6][a >> 8 & 255] ^ crc_tab[5][a >> 16 & 255] ^ crc_tab[4][a >> 24] ^
            crc_tab[3][c & 255] ^ crc_tab[2][c >> 8 & 255] ^ crc_tab[1][c >> 16 & 255] ^ crc_tab[0][c >> 24];
    }
    while (n--) crc = (crc >> 8) ^ crc_tab[0][(crc ^ *p++) & 255];
    return ~crc;
}

static int lz4_decompress(const u8 *s, int slen, u8 *dst, int cap) {
    const u8 *end = s + slen;
    u8 *d = dst, *dend = dst + cap;
    while (s < end) {
        u32 tok = *s++, len = tok >> 4;
        u8 b;
        if (len == 15) do {
                if (s >= end) return -1;
                b = *s++;
                len += b;
            } while (b == 255);
        if (len > (u64)(end - s) || len > (u64)(dend - d)) return -1;
        memcpy(d, s, len);
        d += len;
        s += len;
        if (s >= end) break;
        if (end - s < 2) return -1;
        u32 off = s[0] | s[1] << 8;
        s += 2;
        if (!off || off > (u64)(d - dst)) return -1;
        len = tok & 15;
        if (len == 15) do {
                if (s >= end) return -1;
                b = *s++;
                len += b;
            } while (b == 255);
        len += 4;
        if (len > (u64)(dend - d)) return -1;
        for (const u8 *m = d - off; len--;) *d++ = *m++;
    }
    return d - dst;
}

// Optimal parsing over hash chains: slow to write, exactly as fast to read. Returns 0 if the result exceeds cap.
struct lzctx {
    int head[65536];
    int prev[65536];
    u32 cost[65537];
    u32 len[65537], off[65537];
};

static int lz4_pack(struct lzctx *c, const u8 *src, int n, u8 *dst, int cap, int depth) {
    memset(c->head, 0xff, sizeof(c->head));
    int last = n - 12, mend = n - 5;
    static const int maxl = 65535;
    for (int i = 0; i < n; i++) {
        c->len[i] = 0;
        c->off[i] = 0;
        if (i >= last) continue;
        u32 v;
        memcpy(&v, src + i, 4);
        u32 h = (v * 2654435761u) >> 16;
        int best = 3, at = c->head[h];
        for (int d = depth; at >= 0 && d > 0; d--, at = c->prev[at]) {
            if (src[at + best] != src[i + best] || memcmp(src + at, src + i, 4)) continue;
            int l = 4;
            while (i + l < mend && src[at + l] == src[i + l]) l++;
            if (l > best) {
                best = l;
                c->len[i] = l;
                c->off[i] = i - at;
                if (i + l >= mend || l >= maxl) break;
            }
        }
        c->prev[i] = c->head[h];
        c->head[h] = i;
    }
    // Shortest path from the end; literal runs cost one byte each plus length bytes, approximated per literal.
    c->cost[n] = 0;
    for (int i = n - 1; i >= 0; i--) {
        u32 bc = c->cost[i + 1] + 257, bl = 1, bo = 0;  // 1 byte + 1/256 for run-length bytes
        if (c->len[i]) {
            u32 L = c->len[i];
            for (u32 l = L; l >= 4; l = l > 64 ? l - (l - 64 > 16 ? 16 : l - 64) : l - 1) {
                u32 x = c->cost[i + l] + 3 * 256 + (l - 4 >= 15 ? (1 + (l - 19) / 255) * 256 : 0);
                if (x < bc) {
                    bc = x;
                    bl = l;
                    bo = c->off[i];
                }
            }
        }
        c->cost[i] = bc;
        c->len[i] = bl;
        c->off[i] = bo;
    }
    u8 *op = dst, *oend = dst + cap;
    int anchor = 0, i = 0;
#define PUTLEN(x)                     \
    do {                              \
        u32 _l = (x);                 \
        while (_l >= 255) {           \
            if (op >= oend) return 0; \
            *op++ = 255;              \
            _l -= 255;                \
        }                             \
        if (op >= oend) return 0;     \
        *op++ = _l;                   \
    } while (0)
    while (i < n) {
        if (!c->off[i]) {
            i++;
            continue;
        }
        u32 lit = i - anchor, ml = c->len[i] - 4;
        if (op + 1 + lit + 2 >= oend) return 0;
        *op++ = (lit >= 15 ? 15 : lit) << 4 | (ml >= 15 ? 15 : ml);
        if (lit >= 15) PUTLEN(lit - 15);
        if (op + lit + 2 > oend) return 0;
        memcpy(op, src + anchor, lit);
        op += lit;
        *op++ = c->off[i];
        *op++ = c->off[i] >> 8;
        if (ml >= 15) PUTLEN(ml - 15);
        i += c->len[i];
        anchor = i;
    }
    u32 lit = n - anchor;
    if (op + 1 >= oend) return 0;
    *op++ = (lit >= 15 ? 15 : lit) << 4;
    if (lit >= 15) PUTLEN(lit - 15);
    if (op + lit > oend) return 0;
    memcpy(op, src + anchor, lit);
    return op + lit - dst;
}

// ---- device access ------------------------------------------------------------------------------
// a pending journal, applied virtually
static u64 *ov_blk;
static u8 *ov_data;
static u32 ov_n;

static void wr(u64 blk, const void *b, u32 n) {
    const u8 *p = b;
    u64 at = blk * 4096, left = (u64)n * 4096;
    while (left) {
        ssize_t r = pwrite(fd, p, left, at);
        if (r <= 0) die("write failed%s", "");
        p += r;
        at += r;
        left -= r;
    }
}

static bool rd(u64 blk, void *b) {
    for (u32 i = ov_n; i-- > 0;)
        if (ov_blk[i] == blk) {
            memcpy(b, ov_data + (u64)i * 4096, 4096);
            return true;
        }
    ssize_t r = pread(fd, b, 4096, blk * 4096);
    if (r < 0) return false;
    memset((u8 *)b + r, 0, 4096 - r);
    return true;
}

static u64 dev_size(const char *path) {
    struct stat st;
    u64 n = 0;
    if (fstat(fd, &st)) die("%s", path);
    if (S_ISBLK(st.st_mode)) {
        if (ioctl(fd, 0x80081272, &n)) die("cannot read the size of %s", path);
        return n;
    }
    return st.st_size;
}

static void seal(struct vecfs_inode *d) {
    d->crc = 0;
    d->crc = crc32c(0, d, 512);
}

// ---- mkfs ---------------------------------------------------------------------------------------
struct node {
    char *path, *name;
    struct stat st;
    struct node *kids, *next;
    u64 ino;
    struct node *link;
    u32 nlink;
    int nkids;
};

static u64 nextblk, ninode = 2, limit_blocks;
static struct node **inodes;
static u64 inode_cap;
static bool compress_on = true;
static int depth = 96;
static u64 fixed_time;

static struct {
    char *path;
    u32 mode, uid, gid;
} *perms;

static int nperms;

static u64 alloc_seq(u32 n) {
    if (nextblk / VECFS_GROUP_BLOCKS != (nextblk + n - 1) / VECFS_GROUP_BLOCKS)
        nextblk = (nextblk / VECFS_GROUP_BLOCKS + 1) * VECFS_GROUP_BLOCKS;
    u64 b = nextblk;
    nextblk += n;
    if (limit_blocks && nextblk >= limit_blocks) {
        errno = 0;
        die("the filesystem is too small for its contents%s", "");
    }
    return b;
}

static void add_inode(struct node *n) {
    if (ninode >= inode_cap) {
        inode_cap = inode_cap ? inode_cap * 2 : 4096;
        inodes = realloc(inodes, inode_cap * sizeof(*inodes));
        if (!inodes) die("out of memory%s", "");
    }
    inodes[ninode] = n;
    n->ino = ninode++;
}

static int by_name(const void *a, const void *b) {
    return strcmp((*(struct node *const *)a)->name, (*(struct node *const *)b)->name);
}

struct hl {
    dev_t dev;
    ino_t ino;
    struct node *n;
};

static struct hl *hls;
static int nhl;

static struct node *scan(const char *path, const char *name, const char *rel) {
    struct node *n = xalloc(sizeof(*n));
    n->path = strdup(path);
    n->name = strdup(name);
    if (lstat(path, &n->st)) die("%s", path);
    if (S_ISSOCK(n->st.st_mode)) return NULL;
    n->st.st_uid = n->st.st_gid = 0;
    for (int i = 0; i < nperms; i++)
        if (!strcmp(perms[i].path, rel)) {
            n->st.st_mode = (n->st.st_mode & S_IFMT) | perms[i].mode;
            n->st.st_uid = perms[i].uid;
            n->st.st_gid = perms[i].gid;
        }
    if (S_ISREG(n->st.st_mode) && n->st.st_nlink > 1) {
        for (int i = 0; i < nhl; i++)
            if (hls[i].dev == n->st.st_dev && hls[i].ino == n->st.st_ino) {
                n->link = hls[i].n;
                n->ino = n->link->ino;
                n->link->nlink++;
                return n;
            }
        hls = realloc(hls, (nhl + 1) * sizeof(*hls));
        hls[nhl++] = (struct hl){ n->st.st_dev, n->st.st_ino, n };
    }
    n->nlink = S_ISDIR(n->st.st_mode) ? 2 : 1;
    if (*rel) add_inode(n);
    else {
        n->ino = VECFS_ROOT_INO;
        inodes[1] = n;
    }
    if (S_ISDIR(n->st.st_mode)) {
        DIR *d = opendir(path);
        struct dirent *e;
        if (!d) die("%s", path);
        struct node **v = NULL;
        int c = 0;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char p[4200], r[4200];
            snprintf(p, sizeof(p), "%s/%s", path, e->d_name);
            snprintf(r, sizeof(r), "%s/%s", rel, e->d_name);
            struct node *k = xalloc(sizeof(*k));
            k->path = strdup(p);
            k->name = strdup(r);
            v = realloc(v, (c + 1) * sizeof(*v));
            v[c++] = k;
        }
        closedir(d);
        qsort(v, c, sizeof(*v), by_name);
        struct node **tail = &n->kids;
        for (int i = 0; i < c; i++) {
            struct node *k = scan(v[i]->path, strrchr(v[i]->path, '/') + 1, v[i]->name);
            free(v[i]->path);
            free(v[i]->name);
            free(v[i]);
            if (!k) continue;
            *tail = k;
            tail = &k->next;
            n->nkids++;
            if (S_ISDIR(k->st.st_mode)) n->nlink++;
        }
        free(v);
    }
    return n;
}

static void put_map(struct vecfs_inode *d, const u64 *ent, u64 n) {  // direct entries, then indirect trees
    for (u64 i = 0; i < n && i < VECFS_DIRECT; i++) d->map[i] = ent[i];
    if (n <= VECFS_DIRECT) return;
    ent += VECFS_DIRECT;
    n -= VECFS_DIRECT;
    u64 span = 512;
    for (int lvl = 1; lvl <= 3 && n; lvl++, span *= 512) {
        u64 c = MIN(n, span), cnt = c;
        u64 *cur = xalloc(c * 8);
        memcpy(cur, ent, c * 8);
        for (int k = 0; k < lvl; k++) {
            u64 nb = (cnt + 511) / 512, *up = xalloc(nb * 8);
            for (u64 i = 0; i < nb; i++) {
                u64 b[512] = { 0 };
                memcpy(b, cur + i * 512, MIN(cnt - i * 512, 512UL) * 8);
                up[i] = alloc_seq(1);
                wr(up[i], b, 1);
                d->blocks++;
            }
            free(cur);
            cur = up;
            cnt = nb;
        }
        d->map[VECFS_DIRECT + lvl - 1] = cur[0];
        free(cur);
        ent += c;
        n -= c;
    }
    if (n) {
        errno = 0;
        die("file too large%s", "");
    }
}

struct job {
    u8 *in, *out;
    int len, blocks;
    bool comp, zero;
};

#define BATCH 256
static struct job jobs[BATCH];
static int njobs, nextjob;

static void *pack_worker(void *a) {
    struct lzctx *c = xalloc(sizeof(*c));
    (void)a;
    for (;;) {
        int i = __atomic_fetch_add(&nextjob, 1, __ATOMIC_SEQ_CST);
        if (i >= njobs) break;
        struct job *j = &jobs[i];
        int n = (j->len + 4095) / 4096;
        j->comp = false;
        j->blocks = n;
        j->zero = true;
        for (int k = 0; k < j->len; k++)
            if (j->in[k]) {
                j->zero = false;
                break;
            }
        if (j->zero || n < 2 || !compress_on) continue;
        struct vecfs_zhdr *z = (void *)j->out;
        int l = lz4_pack(c, j->in, j->len, (u8 *)(z + 1), (n - 1) * 4096 - 8, depth);
        if (l <= 0) continue;
        z->clen = l;
        z->crc = crc32c(0, z + 1, l);
        j->blocks = (l + 8 + 4095) / 4096;
        j->comp = true;
        memset(j->out + 8 + l, 0, j->blocks * 4096 - 8 - l);
    }
    free(c);
    return NULL;
}

static void write_file(struct node *n, struct vecfs_inode *d) {
    u64 size = n->st.st_size, ncl = (size + VECFS_CLUSTER - 1) / VECFS_CLUSTER;
    int f = open(n->path, O_RDONLY);
    if (f < 0) die("%s", n->path);
    if (size <= VECFS_INLINE_MAX) {
        d->flags = VI_INLINE;
        if (read(f, d->data, size) != (ssize_t)size) die("%s changed while reading", n->path);
        close(f);
        return;
    }
    u64 *ent = xalloc(ncl * 8);
    int ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    if (ncpu > 32) ncpu = 32;
    if (ncpu < 1) ncpu = 1;
    for (u64 at = 0; at < ncl; at += njobs) {
        njobs = MIN(ncl - at, (u64)BATCH);
        for (int i = 0; i < njobs; i++) {
            struct job *j = &jobs[i];
            if (!j->in) {
                j->in = xalloc(VECFS_CLUSTER);
                j->out = xalloc(VECFS_CLUSTER + 4096);
            }
            j->len = MIN(size - (at + i) * VECFS_CLUSTER, (u64)VECFS_CLUSTER);
            memset(j->in, 0, VECFS_CLUSTER);
            for (int o = 0; o < j->len;) {
                ssize_t r = read(f, j->in + o, j->len - o);
                if (r <= 0) die("%s changed while reading", n->path);
                o += r;
            }
        }
        nextjob = 0;
        int nt = njobs < 4 ? 1 : MIN(ncpu, njobs / 2);
        pthread_t t[32];
        if (nt > 1) {
            for (int i = 0; i < nt; i++)
                if (pthread_create(&t[i], NULL, pack_worker, NULL)) {
                    nt = i;
                    break;
                }
            for (int i = 0; i < nt; i++) pthread_join(t[i], NULL);
        }
        pack_worker(NULL);  // finishes whatever is left (all of it if nt == 1)
        for (int i = 0; i < njobs; i++) {
            struct job *j = &jobs[i];
            if (j->zero) continue;
            u64 b = alloc_seq(j->blocks);
            wr(b, j->comp ? j->out : j->in, j->blocks);
            ent[at + i] = VE_MAKE(b, j->blocks) | (j->comp ? VE_COMP : 0);
            d->blocks += j->blocks;
        }
    }
    close(f);
    put_map(d, ent, ncl);
    free(ent);
}

// uncompressed contents (directories, inode table)
static void write_raw(struct vecfs_inode *d, const u8 *data, u64 blocks) {
    u64 ncl = (blocks + 15) / 16, *ent = xalloc(ncl * 8);
    for (u64 i = 0; i < ncl; i++) {
        u32 n = MIN(blocks - i * 16, 16UL);
        u64 b = alloc_seq(n);
        wr(b, data + i * VECFS_CLUSTER, n);
        ent[i] = VE_MAKE(b, n);
        d->blocks += n;
    }
    put_map(d, ent, ncl);
    free(ent);
}

static void write_dir(struct node *n, struct vecfs_inode *d) {
    u8 *buf = NULL;
    u64 blocks = 0;
    u32 o = 4096;
    struct vecfs_dirent *last = NULL;
    for (struct node *k = n->kids; k; k = k->next) {
        int l = strlen(k->name);
        u32 need = VECFS_DIRENT_SIZE(l);
        if (o + need > 4096) {
            if (last) last->reclen += 4096 - o;
            buf = realloc(buf, (blocks + 1) * 4096);
            if (!buf) die("out of memory%s", "");
            memset(buf + blocks * 4096, 0, 4096);
            blocks++;
            o = 0;
        }
        struct vecfs_dirent *e = (void *)(buf + (blocks - 1) * 4096 + o);
        e->ino = k->ino;
        e->reclen = need;
        e->namelen = l;
        e->type = (k->st.st_mode & S_IFMT) >> 12;
        e->hash = vecfs_hash(k->name, l);
        memcpy(e->name, k->name, l);
        o += need;
        last = e;
    }
    if (last) last->reclen += 4096 - o;
    d->size = blocks * 4096;
    if (blocks) write_raw(d, buf, blocks);
    free(buf);
}

static int cmd_mkfs(int argc, char **argv) {
    const char *dir = NULL, *label = "VectraOS", *pfile = NULL;
    u64 size = 0;
    bool ro = false;
    int c;
    while ((c = getopt(argc, argv, "L:s:d:rp:ne:t:")) != -1) switch (c) {
        case 'L': label = optarg; break;
        case 's': {
            char *e;
            size = strtoull(optarg, &e, 0);
            if (*e == 'K') size <<= 10;
            if (*e == 'M') size <<= 20;
            if (*e == 'G') size <<= 30;
            break;
        }
        case 'd': dir = optarg; break;
        case 'r': ro = true; break;
        case 'p': pfile = optarg; break;
        case 'n': compress_on = false; break;
        case 'e': depth = atoi(optarg); break;
        case 't': fixed_time = strtoull(optarg, NULL, 0) * 1000000000UL; break;
        default: return 2;
        }
    if (optind >= argc) return 2;
    const char *path = argv[optind];
    if (pfile) {
        FILE *f = fopen(pfile, "r");
        char p[1024];
        u32 m, u, g;
        if (!f) die("%s", pfile);
        while (fscanf(f, "%1023s %o %u %u", p, &m, &u, &g) == 4) {
            perms = realloc(perms, (nperms + 1) * sizeof(*perms));
            perms[nperms].path = strdup(p);
            perms[nperms].mode = m;
            perms[nperms].uid = u;
            perms[nperms++].gid = g;
        }
        fclose(f);
    }
    struct stat st;
    bool isdev = !stat(path, &st) && S_ISBLK(st.st_mode);
    // an existing image keeps its size
    if (!isdev && !ro && !size && !stat(path, &st) && S_ISREG(st.st_mode)) size = st.st_size;
    fd = open(path, O_RDWR | (isdev ? 0 : O_CREAT | O_TRUNC), 0644);
    if (fd < 0) die("%s", path);
    if (isdev && !size) size = dev_size(path);
    if (!ro && size < 8 << 20) {
        errno = 0;
        die("%s: at least 8 MiB is needed", path);
    }
    if (!isdev && size && ftruncate(fd, size)) die("%s", path);
    u64 now = fixed_time ? fixed_time : (u64)time(NULL) * 1000000000UL;
    memset(&sb, 0, sizeof(sb));
    memcpy(sb.magic, VECFS_MAGIC, 8);
    sb.version = 1;
    sb.block_size = 4096;
    sb.created = now;
    sb.flags = (ro ? VECFS_SB_READONLY : 0) | (compress_on ? 0 : VECFS_SB_NOCOMPRESS);
    strncpy(sb.label, label, 31);
    if (fixed_time) {
        u32 h = vecfs_hash(label, strlen(label));
        memcpy(sb.uuid, &h, 4);
        memcpy(sb.uuid + 4, &fixed_time, 8);
    } else {
        int r = open("/dev/urandom", O_RDONLY);
        if (r < 0 || read(r, sb.uuid, 16) != 16) die("no random numbers%s", "");
        close(r);
    }
    nextblk = 1;
    if (!ro) {
        sb.nblocks = size / 4096;
        sb.journal_start = 1;
        sb.journal_len = MIN(sb.nblocks / 32, 16384UL);
        if (sb.journal_len < 256) sb.journal_len = 256;
        u64 z[512] = { 0 };
        wr(1, z, 1);  // no stale transaction
        sb.bitmap_start = 1 + sb.journal_len;
        sb.bitmap_len = (sb.nblocks + VECFS_GROUP_BLOCKS - 1) / VECFS_GROUP_BLOCKS;
        nextblk = sb.data_start = sb.bitmap_start + sb.bitmap_len;
        limit_blocks = sb.nblocks - 1;
    } else sb.data_start = 1;
    inode_cap = 4096;
    inodes = xalloc(inode_cap * sizeof(*inodes));
    struct node *root;
    if (dir) root = scan(dir, "", "");
    else {
        root = xalloc(sizeof(*root));
        root->st.st_mode = S_IFDIR | 0755;
        root->st.st_mtime = now / 1000000000UL;
        root->nlink = 2;
        root->ino = 1;
        root->name = "";
        inodes[1] = root;
    }
    root->st.st_mode = S_IFDIR | (dir && nperms ? root->st.st_mode & 07777 : 0755);
    u64 total = (ninode + 127) / 128 * 128;
    struct vecfs_inode *tab = xalloc(total * 512);
    u64 fcount = 0, bytes = 0;
    for (u64 i = 1; i < ninode; i++) {
        struct node *n = inodes[i];
        struct vecfs_inode *d = &tab[i];
        d->mode = n->st.st_mode;
        d->uid = n->st.st_uid;
        d->gid = n->st.st_gid;
        d->nlink = n->nlink;
        d->size = n->st.st_size;
        d->mtime = d->ctime = d->atime = fixed_time ? (int64_t)fixed_time : n->st.st_mtime * 1000000000L;
        d->btime = now;
        d->gen = 1;
        fcount++;
        if (S_ISREG(d->mode)) {
            bytes += d->size;
            write_file(n, d);
        } else if (S_ISDIR(d->mode)) write_dir(n, d);
        else if (S_ISLNK(d->mode)) {
            char t[VECFS_INLINE_MAX + 1];
            ssize_t l = readlink(n->path, t, sizeof(t));
            if (l < 0 || l > VECFS_INLINE_MAX) die("bad symbolic link %s", n->path);
            d->flags = VI_INLINE;
            d->size = l;
            memcpy(d->data, t, l);
        } else {
            d->rdev = makedev(major(n->st.st_rdev), minor(n->st.st_rdev));
            d->size = 0;
            d->flags = VI_INLINE;
        }
        seal(d);
    }
    // inode 0 is never used
    tab[0].mode = 0;
    tab[0].nlink = 1;
    seal(&tab[0]);
    for (u64 i = total; i-- > ninode;) {
        tab[i].flags = VI_FREE;
        tab[i].next = sb.free_inode_head;
        sb.free_inode_head = i;
        sb.free_inodes++;
        seal(&tab[i]);
    }
    sb.ninodes = total;
    sb.itab.size = total * 512;
    sb.itab.nlink = 1;
    write_raw(&sb.itab, (u8 *)tab, total / 8);
    // Block bitmap: everything below nextblk is in use, except the holes left at group boundaries.
    if (ro) {
        u64 n = nextblk + 1;
        for (;;) {
            sb.bitmap_len = (n + sb.bitmap_len + VECFS_GROUP_BLOCKS - 1) / VECFS_GROUP_BLOCKS;
            if (nextblk + sb.bitmap_len + 1 <= sb.bitmap_len * VECFS_GROUP_BLOCKS) break;
        }
        sb.bitmap_start = nextblk;
        nextblk += sb.bitmap_len;
        sb.nblocks = nextblk + 1;
    }
    u8 *bm = xalloc(sb.bitmap_len * 4096);
#define SETB(b) (bm[(b) >> 3] |= 1 << ((b) & 7))
    for (u64 b = 0; b < (ro ? nextblk : sb.data_start); b++)
        if (!ro || b == 0 || b >= sb.bitmap_start) SETB(b);
    u64 ib[512];
    for (u64 i = 0; i <= ninode; i++) {  // mark what every inode references
        struct vecfs_inode *d = i == ninode ? &sb.itab : &tab[i];
        if ((d->flags & VI_INLINE) || (d->mode && !S_ISREG(d->mode) && !S_ISDIR(d->mode))) continue;
        for (int k = 0; k < VECFS_NMAP; k++) {
            if (!d->map[k]) continue;
            if (k < VECFS_DIRECT) {
                for (u32 q = 0; q < VE_COUNT(d->map[k]); q++) SETB(VE_BLOCK(d->map[k]) + q);
                continue;
            }
            // iterative walk of the indirect tree
            u64 stack[4], pos[4];
            int lvl = k - VECFS_DIRECT, dep = 0;
            stack[0] = d->map[k];
            pos[0] = 0;
            SETB(stack[0]);
            while (dep >= 0) {
                if (pos[dep] == 512) {
                    dep--;
                    continue;
                }
                if (!rd(stack[dep], ib)) die("read failed%s", "");
                u64 e = ib[pos[dep]++];
                if (!e) continue;
                if (dep == lvl) {
                    for (u32 q = 0; q < VE_COUNT(e); q++) SETB(VE_BLOCK(e) + q);
                } else {
                    SETB(e);
                    dep++;
                    stack[dep] = e;
                    pos[dep] = 0;
                }
            }
        }
    }
    SETB(sb.nblocks - 1);
    u64 used = 0;
    for (u64 b = 0; b < sb.nblocks; b++) used += bm[b >> 3] >> (b & 7) & 1;
    for (u64 b = sb.nblocks; b < sb.bitmap_len * VECFS_GROUP_BLOCKS; b++) SETB(b);
    sb.free_blocks = sb.nblocks - used;
    for (u64 i = 0; i < sb.bitmap_len; i++) wr(sb.bitmap_start + i, bm + i * 4096, 1);
    sb.crc = crc32c(0, &sb, 4092);
    wr(sb.nblocks - 1, &sb, 1);
    fsync(fd);
    wr(0, &sb, 1);
    if (fsync(fd)) die("%s", path);
    printf("%s: %llu files, %.1f MiB of data in %.1f MiB, filesystem %.1f MiB\n", path, (unsigned long long)fcount,
        bytes / 1048576.0, used / 256.0, sb.nblocks / 256.0);
    return 0;
}

// ---- reading an existing filesystem -------------------------------------------------------------
static void load(const char *path, bool write) {
    fd = open(path, write ? O_RDWR : O_RDONLY);
    if (fd < 0) die("%s", path);
    u64 size = dev_size(path);
    errno = 0;
#define SB_OK (!memcmp(sb.magic, VECFS_MAGIC, 8) && sb.version == 1 && crc32c(0, &sb, 4092) == sb.crc)
    rd(0, &sb);
    if (!SB_OK) {
        fprintf(stderr, "primary superblock is damaged, trying the backup\n");
        rd(size / 4096 - 1, &sb);
        if (!SB_OK) die("%s is not a VecFS filesystem", path);
    }
    if (sb.journal_len) {
        u8 h[4096];
        rd(sb.journal_start, h);
        struct vecfs_journal *j = (void *)h;
        u32 n = j->count, tb = VECFS_JTARGETS(n);
        if (!memcmp(j->magic, VECFS_JMAGIC, 8) && n && 1 + tb + n <= sb.journal_len) {
            u64 *t = xalloc((u64)tb * 4096);
            u8 *d = xalloc((u64)n * 4096);
            for (u32 i = 0; i < tb; i++) rd(sb.journal_start + 1 + i, (u8 *)t + i * 4096);
            for (u32 i = 0; i < n; i++) rd(sb.journal_start + 1 + tb + i, d + (u64)i * 4096);
            u32 crc = crc32c(crc32c(0, t, (u64)tb * 4096), d, (u64)n * 4096);
            if (crc == j->crc) {
                if (write) {
                    for (u32 i = 0; i < n; i++) wr(t[i], d + (u64)i * 4096, 1);
                    memset(h, 0, 4096);
                    fsync(fd);
                    wr(sb.journal_start, h, 1);
                    fsync(fd);
                } else {
                    ov_blk = t;
                    ov_data = d;
                    ov_n = n;
                }
                rd(0, &sb);
            }
        }
    }
}

static u64 map_lookup(const struct vecfs_inode *d, u64 cl) {
    if (cl < VECFS_DIRECT) return d->map[cl];
    cl -= VECFS_DIRECT;
    u64 span = 512, b[512];
    int lvl = 1;
    while (cl >= span) {
        cl -= span;
        span *= 512;
        if (++lvl > 3) return 0;
    }
    u64 e = d->map[VECFS_DIRECT + lvl - 1];
    while (lvl-- > 0 && e) {
        if (!rd(e, b)) return 0;
        span /= 512;
        e = b[cl / span % 512];
    }
    return e;
}

static bool get_inode(u64 ino, struct vecfs_inode *d) {
    u8 b[4096];
    if (ino >= sb.ninodes) return false;
    u64 e = map_lookup(&sb.itab, ino / 128);
    if (!e || !rd(VE_BLOCK(e) + ino / 8 % 16, b)) return false;
    memcpy(d, b + ino % 8 * 512, 512);
    u32 c = d->crc;
    d->crc = 0;
    bool ok = crc32c(0, d, 512) == c;
    d->crc = c;
    return ok;
}

static int read_cluster(u64 e, u8 *out) {  // valid bytes, or -1
    static u8 z[VECFS_CLUSTER + 4096];
    int n = 0;
    memset(out, 0, VECFS_CLUSTER);
    if (!e) return 0;
    if (e & VE_FRAG) {
        u64 l[512];
        if (!rd(VE_BLOCK(e), l)) return -1;
        for (int i = 0; i < 16; i++)
            if (l[i]) rd(l[i], out + i * 4096);
        return VECFS_CLUSTER;
    }
    for (u32 i = 0; i < VE_COUNT(e); i++)
        if (!rd(VE_BLOCK(e) + i, ((e & VE_COMP) ? z : out) + i * 4096)) return -1;
    n = VE_COUNT(e) * 4096;
    if (e & VE_COMP) {
        struct vecfs_zhdr *h = (void *)z;
        if (h->clen > (u32)n - 8 || crc32c(0, h + 1, h->clen) != h->crc) return -1;
        n = lz4_decompress((u8 *)(h + 1), h->clen, out, VECFS_CLUSTER);
    }
    return n;
}

typedef void (*ent_fn)(const struct vecfs_dirent *e, void *arg);

static int each_entry(const struct vecfs_inode *d, ent_fn fn, void *arg) {  // number of corrupt blocks
    int bad = 0;
    u8 b[4096];
    for (u64 n = 0; n < d->size / 4096; n++) {
        u64 e = map_lookup(d, n / 16);
        if (!e || n % 16 >= VE_COUNT(e) || !rd(VE_BLOCK(e) + n % 16, b)) {
            bad++;
            continue;
        }
        for (u32 o = 0; o < 4096;) {
            struct vecfs_dirent *x = (void *)(b + o);
            if (x->reclen < 16 || o + x->reclen > 4096 || x->reclen & 7 || 16u + x->namelen > x->reclen) {
                bad++;
                break;
            }
            if (x->ino) fn(x, arg);
            o += x->reclen;
        }
    }
    return bad;
}

struct find {
    const char *name;
    int len;
    u64 ino;
};

static void find_fn(const struct vecfs_dirent *e, void *a) {
    struct find *f = a;
    if (e->namelen == f->len && !memcmp(e->name, f->name, f->len)) f->ino = e->ino;
}

static u64 resolve(const char *p, struct vecfs_inode *d) {
    u64 ino = 1;
    if (!get_inode(1, d)) die("root directory is damaged%s", "");
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        struct find f = { p, strcspn(p, "/"), 0 };
        each_entry(d, find_fn, &f);
        if (!f.ino || !get_inode(f.ino, d)) return 0;
        ino = f.ino;
        p += f.len;
    }
    return ino;
}

static void copy_out(const struct vecfs_inode *d, int out) {
    static u8 b[VECFS_CLUSTER];
    if (d->flags & VI_INLINE) {
        if (write(out, d->data, d->size) != (ssize_t)d->size) die("write failed%s", "");
        return;
    }
    for (u64 at = 0; at < d->size; at += VECFS_CLUSTER) {
        if (read_cluster(map_lookup(d, at / VECFS_CLUSTER), b) < 0) {
            errno = 0;
            die("damaged data%s", "");
        }
        u64 n = MIN(d->size - at, (u64)VECFS_CLUSTER);
        if (write(out, b, n) != (ssize_t)n) die("write failed%s", "");
    }
}

static void ls_fn(const struct vecfs_dirent *e, void *a) {
    struct vecfs_inode d;
    (void)a;
    if (!get_inode(e->ino, &d)) {
        printf("?????????? %.*s\n", e->namelen, e->name);
        return;
    }
    char t = S_ISDIR(d.mode) ? 'd' : S_ISLNK(d.mode) ? 'l' : S_ISREG(d.mode) ? '-' : '?';
    printf("%c%04o %4u %4u %10llu  %.*s", t, d.mode & 07777, d.uid, d.gid, (unsigned long long)d.size, e->namelen,
        e->name);
    if (t == 'l') printf(" -> %.*s", (int)d.size, (char *)d.data);
    putchar('\n');
}

static void extract(const struct vecfs_inode *d, const char *to);

static void ex_fn(const struct vecfs_dirent *e, void *a) {
    struct vecfs_inode d;
    char p[4200];
    snprintf(p, sizeof(p), "%s/%.*s", (const char *)a, e->namelen, e->name);
    if (get_inode(e->ino, &d)) extract(&d, p);
    else fprintf(stderr, "%s: damaged, skipped\n", p);
}

static void extract(const struct vecfs_inode *d, const char *to) {
    if (S_ISDIR(d->mode)) {
        if (mkdir(to, 0755) && errno != EEXIST) die("%s", to);
        each_entry(d, ex_fn, (void *)to);
    } else if (S_ISLNK(d->mode)) {
        char t[VECFS_INLINE_MAX + 1] = { 0 };
        memcpy(t, d->data, d->size);
        unlink(to);
        if (symlink(t, to)) die("%s", to);
    } else if (S_ISREG(d->mode)) {
        int o = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (o < 0) die("%s", to);
        copy_out(d, o);
        fchmod(o, d->mode & 0777);
        close(o);
    }
}

// ---- check --------------------------------------------------------------------------------------
static u8 *seen;
static u32 *links;
static u8 *visited;
static u64 errors, ndup;

static void bad(const char *f, u64 a, u64 b) {
    if (errors++ < 40) {
        fprintf(stderr, "  ");
        fprintf(stderr, f, (unsigned long long)a, (unsigned long long)b);
        fputc('\n', stderr);
    }
}

static bool use(u64 b, u64 n, u64 ino) {
    if (!b || b + n > sb.nblocks) {
        bad("inode %llu points outside the filesystem (block %llu)", ino, b);
        return false;
    }
    for (; n--; b++) {
        if (seen[b >> 3] >> (b & 7) & 1) {
            ndup++;
            bad("inode %llu: block %llu is used twice", ino, b);
        }
        seen[b >> 3] |= 1 << (b & 7);
    }
    return true;
}

static u64 walk(u64 e, int lvl, u64 ino, bool deep) {  // returns blocks used
    u64 t[512], n = 0;
    static u8 b[VECFS_CLUSTER];
    if (!e) return 0;
    if (lvl) {
        if (!use(e, 1, ino) || !rd(e, t)) return 0;
        n = 1;
        for (int i = 0; i < 512; i++) n += walk(t[i], lvl - 1, ino, deep);
        return n;
    }
    if (e & VE_FRAG) {
        if (!use(VE_BLOCK(e), 1, ino) || !rd(VE_BLOCK(e), t)) return 0;
        n = 1;
        for (int i = 0; i < 16; i++)
            if (t[i]) {
                use(t[i], 1, ino);
                n++;
            }
        return n;
    }
    if (!VE_COUNT(e) || VE_COUNT(e) > 16) {
        bad("inode %llu: bad map entry %llx", ino, e);
        return 0;
    }
    if (use(VE_BLOCK(e), VE_COUNT(e), ino) && deep && (e & VE_COMP) && read_cluster(e, b) < 0)
        bad("inode %llu: damaged data at block %llu", ino, VE_BLOCK(e));
    return VE_COUNT(e);
}

struct cdir {
    u64 ino;
    u32 subdirs;
    u64 *stack;
    u64 n, cap;
};

static void chk_fn(const struct vecfs_dirent *e, void *a) {
    struct cdir *c = a;
    struct vecfs_inode d;
    if (e->ino >= sb.ninodes || !get_inode(e->ino, &d) || (d.flags & VI_FREE)) {
        bad("directory %llu has an entry for missing inode %llu", c->ino, e->ino);
        return;
    }
    if (e->hash != vecfs_hash(e->name, e->namelen))
        bad("directory %llu: wrong name hash for inode %llu", c->ino, e->ino);
    if (e->type != (d.mode & S_IFMT) >> 12) bad("directory %llu: wrong type for inode %llu", c->ino, e->ino);
    links[e->ino]++;
    if (S_ISDIR(d.mode)) {
        c->subdirs++;
        if (visited[e->ino]) {
            bad("directory %llu is linked twice (from %llu)", e->ino, c->ino);
            return;
        }
        visited[e->ino] = 1;
        if (c->n == c->cap) {
            c->cap = c->cap ? c->cap * 2 : 256;
            c->stack = realloc(c->stack, c->cap * 8);
            if (!c->stack) die("out of memory%s", "");
        }
        c->stack[c->n++] = e->ino;
    }
}

static int cmd_check(int argc, char **argv) {
    bool fix = false, quick = false;
    int c;
    while ((c = getopt(argc, argv, "rq")) != -1)
        if (c == 'r') fix = true;
        else if (c == 'q') quick = true;
        else return 2;
    if (optind >= argc) return 2;
    load(argv[optind], fix);
    if (ov_n) printf("journal: %u blocks pending\n", ov_n);
    u64 bmb = (sb.nblocks + 7) / 8 + 8;
    seen = xalloc(bmb);
    links = xalloc(sb.ninodes * 4);
    visited = xalloc(sb.ninodes);
    seen[0] |= 1;
    if (sb.journal_len) use(sb.journal_start, sb.journal_len, 0);
    use(sb.bitmap_start, sb.bitmap_len, 0);
    use(sb.nblocks - 1, 1, 0);
    u64 n = 0;
    for (int k = 0; k < VECFS_NMAP; k++)
        n += walk(sb.itab.map[k], k < VECFS_DIRECT ? 0 : k - VECFS_DIRECT + 1, 0, false);
    if (n != sb.itab.blocks) bad("inode table uses %llu blocks but records %llu", n, sb.itab.blocks);
    struct cdir cd = { 0 };
    struct vecfs_inode d;
    // Names: walk the tree from the root and count references.
    visited[1] = 1;
    links[1] = 0;
    cd.cap = 256;
    cd.stack = xalloc(256 * 8);
    cd.stack[cd.n++] = 1;
    u32 *want_dir = xalloc(sb.ninodes * 4);
    while (cd.n) {
        u64 ino = cd.stack[--cd.n];
        if (!get_inode(ino, &d)) {
            bad("directory inode %llu is damaged", ino, 0);
            continue;
        }
        cd.ino = ino;
        cd.subdirs = 0;
        int b = each_entry(&d, chk_fn, &cd);
        if (b) bad("directory %llu has %llu damaged blocks", ino, b);
        want_dir[ino] = 2 + cd.subdirs;
    }
    u8 *orphan = xalloc(sb.ninodes);
    u64 norph = 0;
    for (u64 o = sb.orphan_head; o && norph <= sb.ninodes; norph++) {
        if (!get_inode(o, &d)) {
            bad("orphan %llu is damaged", o, 0);
            break;
        }
        orphan[o] = 1;
        o = d.next;
    }
    u64 nfree = 0, files = 0, dirs = 0;
    for (u64 i = 1; i < sb.ninodes; i++) {
        if (!get_inode(i, &d)) {
            bad("inode %llu has a bad checksum", i, 0);
            continue;
        }
        if (d.flags & VI_FREE) {
            nfree++;
            if (links[i]) bad("free inode %llu is referenced", i, 0);
            continue;
        }
        if (S_ISDIR(d.mode)) dirs++;
        else files++;
        u32 want = S_ISDIR(d.mode) ? want_dir[i] : links[i];
        if (!orphan[i] && want != d.nlink) {
            bad("inode %llu: link count is wrong (should be %llu)", i, want);
            if (fix && want) {
                d.nlink = want;
                seal(&d);
                u8 b[4096];
                u64 e = map_lookup(&sb.itab, i / 128), at = VE_BLOCK(e) + i / 8 % 16;
                rd(at, b);
                memcpy(b + i % 8 * 512, &d, 512);
                wr(at, b, 1);
            }
        }
        if ((d.flags & VI_INLINE) || (!S_ISREG(d.mode) && !S_ISDIR(d.mode))) continue;
        n = 0;
        for (int k = 0; k < VECFS_NMAP; k++)
            n += walk(d.map[k], k < VECFS_DIRECT ? 0 : k - VECFS_DIRECT + 1, i, !quick);
        if (n != d.blocks && !orphan[i]) bad("inode %llu: block count is wrong (found %llu)", i, n);
    }
    u64 fl = 0;
    for (u64 o = sb.free_inode_head; o && fl <= sb.ninodes; fl++) {
        if (!get_inode(o, &d) || !(d.flags & VI_FREE)) {
            bad("free inode list is broken at %llu", o, 0);
            break;
        }
        o = d.next;
    }
    if (fl != nfree || nfree != sb.free_inodes) bad("free inodes: list has %llu, table has %llu", fl, nfree);
    u64 leaked = 0, lost = 0, freeb = 0;
    u8 b[4096];
    for (u64 g = 0; g < sb.bitmap_len; g++) {
        rd(sb.bitmap_start + g, b);
        bool ch = false;
        for (u64 k = 0; k < VECFS_GROUP_BLOCKS && g * VECFS_GROUP_BLOCKS + k < sb.nblocks; k++) {
            u64 at = g * VECFS_GROUP_BLOCKS + k;
            bool u = b[k >> 3] >> (k & 7) & 1, s = seen[at >> 3] >> (at & 7) & 1;
            if (u && !s) {
                leaked++;
                ch = true;
                if (fix) b[k >> 3] &= ~(1 << (k & 7));
            }
            if (!u && s) {
                if (lost++ < 5) bad("block %llu is in use but marked free", at, 0);
                ch = true;
                if (fix) b[k >> 3] |= 1 << (k & 7);
            }
            if (fix ? !s : !u) freeb++;
        }
        if (fix && ch) wr(sb.bitmap_start + g, b, 1);
    }
    if (leaked) bad("%llu blocks are marked used but belong to nothing", leaked, 0);
    if (freeb != sb.free_blocks) bad("free block count is %llu, should be %llu", sb.free_blocks, freeb);
    if (fix) {
        sb.free_blocks = freeb;
        sb.crc = crc32c(0, &sb, 4092);
        wr(0, &sb, 1);
        wr(sb.nblocks - 1, &sb, 1);
        fsync(fd);
    }
    printf("%s: %llu files, %llu directories, %llu of %llu blocks free, %llu orphans: %s\n", argv[optind],
        (unsigned long long)files, (unsigned long long)dirs, (unsigned long long)sb.free_blocks,
        (unsigned long long)sb.nblocks, (unsigned long long)norph,
        !errors   ? "clean"
            : fix ? "repaired"
                  : "ERRORS FOUND");
    return errors ? (fix ? 1 : 4) : 0;
}

int main(int argc, char **argv) {
    crc_init();
    if (argc < 3) goto usage;
    const char *cmd = argv[1];
    argc--;
    argv++;
    int r = 2;
    if (!strcmp(cmd, "mkfs")) r = cmd_mkfs(argc, argv);
    else if (!strcmp(cmd, "check")) r = cmd_check(argc, argv);
    else {
        struct vecfs_inode d;
        load(argv[1], false);
        if (!strcmp(cmd, "info")) {
            printf(
                "label %s\nblocks %llu (free %llu)\ninodes %llu (free %llu)\njournal %llu blocks\nmounted %u times\n",
                sb.label, (unsigned long long)sb.nblocks, (unsigned long long)sb.free_blocks,
                (unsigned long long)sb.ninodes, (unsigned long long)sb.free_inodes, (unsigned long long)sb.journal_len,
                sb.mount_count);
            r = 0;
        } else if (!strcmp(cmd, "ls") || !strcmp(cmd, "cat") || (!strcmp(cmd, "extract") && argc > 3)) {
            const char *p = argc > 2 ? argv[2] : "/";
            if (!resolve(p, &d)) {
                errno = ENOENT;
                die("%s", p);
            }
            if (cmd[0] == 'l') each_entry(&d, ls_fn, NULL);
            else if (cmd[0] == 'c') copy_out(&d, 1);
            else extract(&d, argv[3]);
            r = 0;
        }
    }
    if (r != 2) return r;

usage:
    fprintf(stderr,
        "usage: vecfs mkfs [-L label] [-s size] [-d directory] [-p permissions] [-r] [-n] [-e effort] device\n"
        "       vecfs check [-r] [-q] device\n       vecfs info|ls|cat|extract device [path] [destination]\n");
    return 2;
}
