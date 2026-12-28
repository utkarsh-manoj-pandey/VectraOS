// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Antivirus: looks for harmful files with rules (assets/antivirus/rules.txt), a list of fingerprints and a few
// checks of its own, watches the folders where new files arrive, and keeps what it has found behind bars. The rules are
// scrambled in the system, so that they are not found themselves.
#include <sys/mman.h>
#include "apps.h"
#include <bearssl.h>
#include "http.h"
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"

// ---- rules --------------------------------------------------------------------------------------
enum {
    K_ELF = 1,
    K_PE = 2,
    K_SCRIPT = 4,
    K_PHP = 8,
    K_PDF = 16,
    K_OFFICE = 32,
    K_TEXT = 64,
    K_ZIP = 128,
    K_OTHER = 256
};

static struct rule {
    const char *name, *about;
    u8 harm, need;
    u16 kinds, first, n, must;
} rules[96];

static struct pat {
    const char *s;
    u16 rule, next;
    u8 len, must;
} pats[640];

static int nrules, npats;
static u16 *heads;  // by the first two letters
static char *rules_text;

static int kinds_of(const char *s) {
    static const char *const N[] = { "elf", "pe", "script", "php", "pdf", "office", "text" };
    int k = 0;
    if (strstr(s, "any")) return 511;
    for (int i = 0; i < LEN(N); i++)
        if (strstr(s, N[i])) k |= 1 << i;
    return k;
}

static bool rules_load(void) {
    if (nrules) return true;
    size_t n;
    char *t = read_file(share("antivirus/rules"), &n), *sv;
    if (!t) return false;
    for (size_t i = 0; i < n; i++) t[i] ^= 0x2A;
    rules_text = t;
    heads = calloc(65536, sizeof(*heads));
    npats = 1;
    for (char *l = strtok_r(t, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
        if (*l == '#') continue;
        if (*l == '@' && nrules < LEN(rules)) {
            char *f[5], *p = l + 1;
            for (int i = 0; i < 5; i++) {
                f[i] = p ? p : "";
                p = p && i < 4 ? strchr(p, '|') : NULL;
                if (p) *p++ = 0;
            }
            rules[nrules++] = (struct rule){ f[0], f[4], atoi(f[1]), atoi(f[3]), kinds_of(f[2]), npats, 0, 0 };
        } else if (nrules && npats < LEN(pats)) {
            struct rule *r = &rules[nrules - 1];
            bool must = *l == '+';
            l += must;
            int k = strlen(l);
            if (k < 3 || k > 200) continue;
            u16 *h = &heads[(u8)l[0] | (u8)l[1] << 8];
            pats[npats] = (struct pat){ l, nrules - 1, *h, k, must };
            *h = npats++;
            r->n++;
            r->must += must;
        }
    }
    return true;
}

// ---- fingerprints -------------------------------------------------------------------------------
static struct {
    const u8 *p;  // the first eight bytes of each SHA-256, in order
    size_t n, size;
} prints;

static const char *store_dir(void) { return sfmt("%s/.local/share/antivirus", home_dir()); }

static void prints_load(void) {
    if (prints.p) munmap((void *)prints.p, prints.size);
    prints.p = NULL;
    prints.n = 0;
    int f = open(sfmt("%s/fingerprints", store_dir()), O_RDONLY | O_CLOEXEC);
    struct stat s;
    if (f >= 0 && !fstat(f, &s) && s.st_size >= 8) {
        void *p = mmap(NULL, s.st_size, PROT_READ, MAP_PRIVATE, f, 0);
        if (p != MAP_FAILED) prints.p = p, prints.size = s.st_size, prints.n = s.st_size / 8;
    }
    if (f >= 0) close(f);
}

static bool print_known(const u8 *h) {
    size_t a = 0, b = prints.n;
    while (a < b) {
        size_t m = (a + b) / 2;
        int c = memcmp(prints.p + m * 8, h, 8);
        if (!c) return true;
        if (c < 0) a = m + 1;
        else b = m;
    }
    return false;
}

static int by8(const void *a, const void *b) { return memcmp(a, b, 8); }

static long prints_add(
    const char *t) {  // from a text with SHA-256 sums in it, one per line; returns how many there are now
    size_t n = prints.n, cap = n + 1024;
    u8 *all = malloc(cap * 8);
    if (n) memcpy(all, prints.p, n * 8);
    for (const char *p = t; *p;) {
        int k = 0;
        while (isxdigit((u8)p[k])) k++;
        if (k == 64) {
            if (n == cap) all = realloc(all, (cap *= 2) * 8);
            for (int i = 0; i < 8; i++) {
                char b[3] = { p[i * 2], p[i * 2 + 1], 0 };
                all[n * 8 + i] = strtoul(b, NULL, 16);
            }
            n++;
            p += strcspn(p, "\n");  // the other sums of this line are of the same file
        } else p += MAX(k, 1);
    }
    if (n) qsort(all, n, 8, by8);
    size_t m = 0;
    for (size_t i = 0; i < n; i++)
        if (!i || memcmp(all + i * 8, all + (m - 1) * 8, 8)) memmove(all + m++ * 8, all + i * 8, 8);
    mkdirs(store_dir());
    bool ok = !write_file(sfmt("%s/fingerprints", store_dir()), (char *)all, m * 8);
    free(all);
    prints_load();
    return ok ? (long)m : -1;
}

// ---- looking into a file ------------------------------------------------------------------------
struct find {
    int harm;
    char name[48], about[160];
};

struct probe {
    u8 seen[LEN(pats)], tail[256];
    u8 hits[LEN(rules)], must[LEN(rules)];
    int kinds, ntail;
    br_sha256_context sha;
    bool hash;
    u8 b[256 + 32768];
};

static void feed(struct probe *q, const u8 *p, size_t n) {
    u8 *b = q->b;
    while (n) {
        int k = MIN(n, 32768), t = q->ntail;
        memcpy(b, q->tail, t);
        for (int i = 0; i < k; i++) b[t + i] = p[i] >= 'A' && p[i] <= 'Z' ? p[i] | 32 : p[i];
        int all = t + k;
        for (int i = 0; i + 1 < all; i++)
            for (int j = heads[b[i] | b[i + 1] << 8]; j; j = pats[j].next)
                if (!q->seen[j] && i + pats[j].len <= all && !memcmp(b + i, pats[j].s, pats[j].len)) {
                    q->seen[j] = 1;
                    q->hits[pats[j].rule]++;
                    q->must[pats[j].rule] += pats[j].must;
                }
        q->ntail = MIN(all, 200);
        memcpy(q->tail, b + all - q->ntail, q->ntail);
        p += k;
        n -= k;
    }
}

static void take(struct probe *q, const u8 *p, size_t n) {
    if (q->hash) br_sha256_update(&q->sha, p, n);
    feed(q, p, n);
}

// Macros are stored compressed ([MS-OVBA] 2.4.1). Every module begins with the word Attribute, and its first letters
// are readable even so. Returns how many modules there are, their text goes through the rules.
static int macros(struct probe *q, const u8 *p, size_t size) {
    int found = 0;
    const u8 *end = p + size;
    for (const u8 *a = p; a < end && (a = memmem(a, end - a, "\0Attribut\0e ", 12)); a++) {
        if (a - p < 3 || a[-3] != 1) continue;
        found++;
        for (const u8 *s = a - 2; end - s > 2;) {
            int h = s[0] | s[1] << 8, m = 0;
            const u8 *e = s + MIN((h & 0xFFF) + 3, end - s);
            u8 o[4096];
            if ((h >> 12 & 7) != 3) break;
            s += 2;
            if (!(h & 0x8000)) memcpy(o, s, m = MIN(e - s, 4096)), s = e;
            while (s < e && m < 4096)
                for (int i = 0, flags = *s++; i < 8 && s < e && m < 4096; i++, flags >>= 1) {
                    if (!(flags & 1)) {
                        o[m++] = *s++;
                        continue;
                    }
                    int t = e - s < 2 ? 0 : s[0] | s[1] << 8, bits = 4;
                    s = e - s < 2 ? e : s + 2;
                    while (1 << bits < m) bits++;
                    int n = (t & (0xFFFF >> bits)) + 3, back = (t >> (16 - bits)) + 1;
                    if (back > m) return found;
                    for (; n-- && m < 4096; m++) o[m] = o[m - back];
                }
            feed(q, o, m);
            s = e;
        }
    }
    return found;
}

static int kind_of(const char *path, const u8 *b, int n) {
    if (n > 4 && !memcmp(b, "\177ELF", 4)) return K_ELF;
    if (n > 64 && b[0] == 'M' && b[1] == 'Z') return K_PE;
    if (n > 4 && !memcmp(b, "%PDF", 4)) return K_PDF;
    if (n > 8 && !memcmp(b, "\xD0\xCF\x11\xE0", 4)) return K_OFFICE;
    if (n > 4 && !memcmp(b, "PK\3\4", 4)) return K_ZIP;
    if (ext_in(path, "php php3 php5 phtml inc") || (n > 5 && !memcmp(b, "<?php", 5))) return K_PHP;
    if ((n > 2 && b[0] == '#' && b[1] == '!') ||
        ext_in(path, "sh bash zsh py pl rb js mjs vbs vbe jse wsf hta bat cmd ps1 lua desktop"))
        return K_SCRIPT;
    for (int i = 0; i < n; i++)
        if (!b[i]) return K_OTHER;
    return K_TEXT;
}

static bool set(struct find *f, int harm, const char *name, const char *about) {
    if (harm > f->harm) {
        f->harm = harm;
        snprintf(f->name, sizeof(f->name), "%s", name);
        snprintf(f->about, sizeof(f->about), "%s", about);
    }
    return true;
}

static void judge(struct probe *q, struct find *f) {
    for (int i = 0; i < nrules; i++) {
        const struct rule *r = &rules[i];
        if (r->kinds & q->kinds && q->must[i] == r->must && q->hits[i] - q->must[i] >= r->need)
            set(f, r->harm, r->name, r->about);
    }
    if (q->hash) {
        u8 h[32];
        br_sha256_out(&q->sha, h);
        if (print_known(h)) set(f, 3, "Known.File", "This file is on the list of harmful files");
    }
}

#define HAS_MACROS "Contains macros. VectraOS never runs them, other computers may"

static size_t unzip_feed(void *a, mz_uint64 at, const void *p, size_t n) {
    (void)at;
    take(a, p, n);
    return n;
}

static void look_zip(const char *path, struct find *f) {
    mz_zip_archive z = { 0 };
    if (!mz_zip_reader_init_file(&z, path, 0)) return;
    int n = MIN((int)mz_zip_reader_get_num_files(&z), 4000);
    u64 sum = 0;
    for (int i = 0; i < n && f->harm < 3; i++) {
        mz_zip_archive_file_stat s;
        if (!mz_zip_reader_file_stat(&z, i, &s) || s.m_is_directory || s.m_is_encrypted) continue;
        if (s.m_uncomp_size > 200ull << 20 || (sum += s.m_uncomp_size) > 600ull << 20) {
            if (s.m_uncomp_size > s.m_comp_size * 500) set(f, 2, "Bomb.Archive", "Unpacks to an enormous size");
            break;
        }
        if (strstr(s.m_filename, "../")) set(f, 2, "Archive.Path", "Wants to put files outside of its folder");
        struct probe *q = calloc(1, sizeof(*q));
        q->kinds = kind_of(s.m_filename, NULL, 0);
        if (q->kinds == K_TEXT) q->kinds |= K_ELF | K_PE;  // the name does not tell
        if (prints.n) q->hash = true, br_sha256_init(&q->sha);
        size_t n = 0;
        u8 *t = strstr(s.m_filename, "vbaProject.bin") && s.m_uncomp_size < 4 << 20
            ? mz_zip_reader_extract_to_heap(&z, i, &n, 0)
            : NULL;
        if (t) {
            q->kinds = K_OFFICE;
            take(q, t, n);
            macros(q, t, n);
            set(f, 1, "Macro.Present", HAS_MACROS);
            mz_free(t);
        } else mz_zip_reader_extract_to_callback(&z, i, unzip_feed, q, 0);
        judge(q, f);
        free(q);
    }
    mz_zip_reader_end(&z);
}

static bool double_name(const char *n) {  // "invoice.pdf.exe"
    const char *e = strrchr(n, '.');
    if (!e || e == n || !ext_in(n, "exe scr com pif bat cmd vbs js jar lnk hta ps1 desktop")) return false;
    char s[256];
    snprintf(s, sizeof(s), "%.*s", (int)(e - n), n);
    return ext_in(s, "pdf doc docx xls xlsx jpg jpeg png gif mp3 mp4 avi txt zip");
}

// 1 when something was found, 0 when not, -1 when the file cannot be read
static int look_at(const char *path, struct find *f, volatile bool *stop) {
    *f = (struct find){ 0 };
    struct stat s;
    int d = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (d < 0 || fstat(d, &s) || !S_ISREG(s.st_mode)) {
        if (d >= 0) close(d);
        return -1;
    }
    u8 *b = malloc(65536);
    struct probe *q = calloc(1, sizeof(*q));
    ssize_t n = read(d, b, 65536);
    u64 got = 0;
    int k = kind_of(path, b, MAX(n, 0));
    q->kinds = k;
    if (prints.n && (k & (K_ELF | K_PE | K_SCRIPT | K_PDF | K_OFFICE | K_ZIP | K_PHP)))
        q->hash = true, br_sha256_init(&q->sha);
    while (n > 0 && !(stop && *stop) && (q->hash || got < 48 << 20)) {
        take(q, b, n);
        got += n;
        n = read(d, b, 65536);
    }
    if (k == K_OFFICE) {
        u8 *m = mmap(NULL, s.st_size, PROT_READ, MAP_PRIVATE, d, 0);
        if (m != MAP_FAILED) {
            if (macros(q, m, s.st_size)) set(f, 1, "Macro.Present", HAS_MACROS);
            munmap(m, s.st_size);
        }
    }
    close(d);
    judge(q, f);
    const char *nm = base_name(path);
    if (double_name(nm)) set(f, 2, "Name.Misleading", "The name looks like a document, but it is a program");
    if (k == K_ELF && s.st_mode & S_ISUID && !strncmp(path, "/home/", 6))
        set(f, 3, "Rights.Setuid", "A program in your folder that runs with the rights of the administrator");
    if (k == K_ELF && *nm == '.' && s.st_mode & 0111) set(f, 2, "Hidden.Program", "A program with a hidden name");
    free(q);
    free(b);
    if (k == K_ZIP && f->harm < 3) look_zip(path, f);
    return f->harm > 0;
}

// ---- quarantine and history ---------------------------------------------------------------------
static struct held {
    char id[40], from[PATH_MAX], name[48];
    time_t at;
    int mode;
} *held;

static int nheld;
static const char *cell_dir(void) { return sfmt("%s/quarantine", store_dir()); }

static int by_when(const void *a, const void *b) {
    const struct held *x = a, *y = b;
    return x->at < y->at ? 1 : x->at > y->at ? -1 : strcmp(x->id, y->id);
}

static void held_load(void) {
    nheld = 0;
    DIR *d = opendir(cell_dir());
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (!ext_in(e->d_name, "info")) continue;
        char *t = read_file(sfmt("%s/%s", cell_dir(), e->d_name), NULL);
        held = realloc(held, (nheld + 1) * sizeof(*held));
        struct held *h = &held[nheld];
        long at = 0;
        *h = (struct held){ 0 };
        char *a = t ? strchr(t, '\n') : NULL, *b = a ? strchr(a + 1, '\n') : NULL;
        if (b && sscanf(t, "%ld %o", &at, &h->mode) == 2) {
            *a = *b = 0;
            h->at = at;
            snprintf(h->name, sizeof(h->name), "%s", a + 1);
            snprintf(h->from, sizeof(h->from), "%.*s", (int)strcspn(b + 1, "\n"), b + 1);
            snprintf(h->id, sizeof(h->id), "%.*s", (int)(strrchr(e->d_name, '.') - e->d_name), e->d_name);
            nheld++;
        }
        free(t);
    }
    if (d) closedir(d);
    if (nheld) qsort(held, nheld, sizeof(*held), by_when);
}

static int pass(const char *from, const char *to, int mode) {  // scrambles, or makes it readable again
    int a = open(from, O_RDONLY | O_CLOEXEC | O_NOFOLLOW),
        b = a < 0 ? -1 : open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    u8 *t = malloc(65536);
    ssize_t n = 0;
    bool ok = b >= 0;
    while (ok && (n = read(a, t, 65536)) > 0) {
        for (ssize_t i = 0; i < n; i++) t[i] ^= 0x5C;
        ok = write(b, t, n) == n;
    }
    free(t);
    if (a >= 0) close(a);
    if (b >= 0) {
        ok = !fchmod(b, mode) && ok && n == 0;
        if (close(b) || !ok) unlink(to), ok = false;
    }
    return ok ? 0 : -1;
}

static int lock_up(const char *path, const char *name) {
    struct stat s;
    static int serial;
    if (lstat(path, &s)) return -1;
    mkdirs(cell_dir());
    chmod(cell_dir(), 0700);
    char id[40], cell[PATH_MAX], info[PATH_MAX + 256];
    snprintf(id, sizeof(id), "%lx-%x-%x", (long)time(NULL), getpid(), serial++);
    snprintf(cell, sizeof(cell), "%s/%s", cell_dir(), id);
    if (pass(path, cell, 0600)) return -1;
    int n = snprintf(info, sizeof(info), "%ld %o\n%s\n%s\n", (long)time(NULL), s.st_mode & 0777, name, path);
    if (write_file(sfmt("%s/%s.info", cell_dir(), id), info, n) || unlink(path)) {
        int e = errno;
        unlink(cell);
        unlink(sfmt("%s/%s.info", cell_dir(), id));
        errno = e;
        return -1;
    }
    return 0;
}

static void note_line(const char *s) {  // the history
    mkdirs(store_dir());
    FILE *f = fopen(sfmt("%s/history", store_dir()), "ae");
    if (!f) return;
    fprintf(f, "%ld\t%s\n", (long)time(NULL), s);
    fclose(f);
}

// files that somebody has allowed: path and time of change
static bool allowed(const char *path) {
    struct stat s;
    if (stat(path, &s)) return false;
    char *t = read_file(sfmt("%s/allowed", store_dir()), NULL), *sv;
    const char *want = sfmt("%ld %s", (long)s.st_mtime, path);
    bool ok = false;
    for (char *l = t ? strtok_r(t, "\n", &sv) : NULL; l && !ok; l = strtok_r(NULL, "\n", &sv)) ok = !strcmp(l, want);
    free(t);
    return ok;
}

static void allow(const char *path) {
    struct stat s;
    if (stat(path, &s)) return;
    mkdirs(store_dir());
    FILE *f = fopen(sfmt("%s/allowed", store_dir()), "ae");
    if (!f) return;
    fprintf(f, "%ld %s\n", (long)s.st_mtime, path);
    fclose(f);
}

// ---- a scan -------------------------------------------------------------------------------------
struct hit {
    char *path;
    struct find f;
    int done;  // 1 quarantine, 2 allowed, 3 deleted
};

static struct {
    struct task t;
    pthread_mutex_t m;
    char now[PATH_MAX], **dir;
    int ndir, mode;
    volatile int files, unread;
    struct hit *hit;
    int nhit;
    bool over;
    double t0, took;
} S = { .m = PTHREAD_MUTEX_INITIALIZER };

static void last_find(void);

static void one_file(const char *p) {
    struct find f;
    pthread_mutex_lock(&S.m);
    snprintf(S.now, sizeof(S.now), "%s", p);
    pthread_mutex_unlock(&S.m);
    int r = look_at(p, &f, &S.t.stop);
    S.files++;
    if (r < 0) S.unread++;
    if (r > 0 && !allowed(p)) {
        pthread_mutex_lock(&S.m);
        S.hit = realloc(S.hit, (S.nhit + 1) * sizeof(*S.hit));
        S.hit[S.nhit++] = (struct hit){ strdup(p), f, 0 };
        pthread_mutex_unlock(&S.m);
    }
}

static bool skip_dir(const char *p) {
    return !strcmp(p, "/proc") || !strcmp(p, "/sys") || !strcmp(p, "/dev") ||
        !strncmp(p, cell_dir(), strlen(cell_dir()));
}

static void scan_dir(char *p, int depth) {
    int n = strlen(p);
    DIR *d = opendir(p);
    struct dirent *e;
    while (d && !S.t.stop && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") ||
            snprintf(p + n, PATH_MAX - n, "%s%s", n && p[n - 1] == '/' ? "" : "/", e->d_name) >= PATH_MAX - n)
            continue;
        struct stat s;
        if (lstat(p, &s)) continue;
        if (S_ISDIR(s.st_mode)) {
            if (depth < 40 && !skip_dir(p)) scan_dir(p, depth + 1);
        } else if (S_ISREG(s.st_mode)) one_file(p);
    }
    if (d) closedir(d);
    p[n] = 0;
}

static void scan_fn(struct task *t) {
    (void)t;
    for (int i = 0; i < S.ndir && !S.t.stop; i++) {
        char p[PATH_MAX];
        struct stat s;
        snprintf(p, sizeof(p), "%s", S.dir[i]);
        if (lstat(p, &s)) continue;
        if (S_ISDIR(s.st_mode)) scan_dir(p, 0);
        else one_file(p);
    }
}

static void scan_done(struct task *t) {
    (void)t;
    S.t.state = 0;
    S.over = true;
    S.took = now_s() - S.t0;
    static const char *const M[] = { "Quick scan", "Full scan", "Chosen files" };
    note_line(sfmt("%s%s: %d files, %d found", M[S.mode], S.t.stop ? " (stopped)" : "", S.files, S.nhit));
    last_find();
    if (S.nhit) play_sound("error");
    else play_sound("done");
}

static void scan_add(const char *p) {
    if (access(p, R_OK)) return;
    S.dir = realloc(S.dir, (S.ndir + 1) * sizeof(*S.dir));
    S.dir[S.ndir++] = strdup(p);
}

static void scan_start(int mode, const char *path) {
    if (S.t.state) return;
    for (int i = 0; i < S.ndir; i++) free(S.dir[i]);
    for (int i = 0; i < S.nhit; i++) free(S.hit[i].path);
    S.ndir = S.nhit = S.files = S.unread = 0;
    S.mode = mode;
    S.over = false;
    S.t0 = now_s();
    const char *h = home_dir();
    if (mode == 0) {  // where harmful files arrive, and where they would be started from
        static const char *const Q[] = { "Downloads", "Desktop", ".config", ".local/bin", "bin", ".bashrc", ".profile",
            ".shrc" };
        for (int i = 0; i < LEN(Q); i++) scan_add(sfmt("%s/%s", h, Q[i]));
        scan_add("/tmp");
        scan_add("/run/media");
        scan_add("/etc");
    } else if (mode == 1) {
        scan_add(h);
        scan_add("/tmp");
        scan_add("/etc");
        scan_add("/opt");
        scan_add("/usr/local");
        scan_add("/run/media");
        scan_add("/mnt");
    } else scan_add(path);
    S.t = (struct task){ 0 };
    task_start(&S.t, scan_fn, scan_done, NULL);
}

// ---- the guard: a small process that looks at new files -----------------------------------------
static bool guard_look(const char *dir, time_t since) {
    DIR *d = opendir(dir);
    struct dirent *e;
    bool any = false;
    while (d && (e = readdir(d))) {
        char p[PATH_MAX];
        struct stat s;
        struct find f;
        if (*e->d_name == '.' && (!e->d_name[1] || e->d_name[1] == '.')) continue;
        if (snprintf(p, sizeof(p), "%s/%s", dir, e->d_name) >= (int)sizeof(p) || lstat(p, &s) || !S_ISREG(s.st_mode))
            continue;
        if (MAX(s.st_mtime, s.st_ctime) < since || ext_in(p, "part crdownload")) continue;
        if (look_at(p, &f, NULL) <= 0 || f.harm < 2 || allowed(p)) continue;
        any = true;
        if (f.harm == 3 && !lock_up(p, f.name)) {
            notify("Harmful file locked away", sfmt("%s: %s. Open Vectra Antivirus to see it.", base_name(p), f.about),
                "antivirus");
            note_line(sfmt("Guard: %s in %s, locked away", f.name, short_path(p)));
        } else {
            notify("Be careful with this file", sfmt("%s: %s.", base_name(p), f.about), "antivirus");
            note_line(sfmt("Guard: %s in %s", f.name, short_path(p)));
        }
    }
    if (d) closedir(d);
    return any;
}

static int guard(void) {
    char run[64];
    snprintf(run, sizeof(run), "%s", sfmt("/tmp/.vectra-guard-%d", getuid()));
    int l = open(run, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    struct flock k = { .l_type = F_WRLCK };
    if (l < 0 || fcntl(l, F_SETLK, &k)) return 0;  // there is one already
    ftruncate(l, 0);
    dprintf(l, "%d\n", getpid());
    if (!rules_load()) return 1;
    prints_load();
    app_connect("antivirus");
    char dir[2][PATH_MAX];
    snprintf(dir[0], PATH_MAX, "%s/Downloads", home_dir());
    snprintf(dir[1], PATH_MAX, "%s/Desktop", home_dir());
    int eye = -1;
    for (int i = 0; i < 2; i++) {
        mkdirs(dir[i]);
        int f = folder_eye(eye, dir[i]);
        if (eye < 0) eye = f;
    }
    if (eye < 0) return 1;
    time_t last = time(NULL);
    for (;;) {
        struct pollfd p = { eye, POLLIN, 0 };
        if (poll(&p, 1, -1) < 0 && errno != EINTR) return 1;
        usleep(400000);  // whoever writes a file is not finished at the first message
        folder_news(eye);
        time_t now = time(NULL);
        for (int i = 0; i < 2; i++) guard_look(dir[i], last);
        last = now - 1;
        prefs_load();
        if (!P.guard) return 0;
    }
}

static bool guard_runs(void) {
    int l = open(sfmt("/tmp/.vectra-guard-%d", getuid()), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    struct flock k = { .l_type = F_WRLCK };
    bool on = l >= 0 && !fcntl(l, F_GETLK, &k) && k.l_type != F_UNLCK;
    if (l >= 0) close(l);
    return on;
}

// ---- the window ---------------------------------------------------------------------------------
enum { G_HOME, G_SCAN, G_CELL, G_HISTORY, G_LISTS };
static int page;
static struct win *win;
static struct scroll sc[5];
static struct picker pick;
static struct task fetch;
static char key_[80];

static char last_scan[160];

static void last_find(void) {  // the last scan in the history
    char *t = read_file(sfmt("%s/history", store_dir()), NULL), *sv;
    for (char *l = t ? strtok_r(t, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv)) {
        char *a = strchr(l, '\t');
        if (a && (strstr(a, " scan") || strstr(a, "Chosen files")) && strstr(a, " found"))
            snprintf(last_scan, sizeof(last_scan), "%s, %s", when_str(atol(l)), a + 1);
    }
    free(t);
}

static void done_all(int what) {
    int n = 0, bad = 0;
    for (int i = 0; i < S.nhit; i++) {
        struct hit *h = &S.hit[i];
        if (h->done || (h->f.harm < 2 && what == 1)) continue;
        if (what == 1 && !lock_up(h->path, h->f.name)) h->done = 1, n++;
        else bad++;
    }
    held_load();
    if (n) note_line(sfmt("%d files locked away", n));
    say(bad ? sfmt("%d files could not be moved: %s", bad, strerror(errno)) : sfmt("%d files are locked away now", n),
        bad > 0);
}

static struct rect tile(
    struct ui *u, struct rect r, const char *ic, bool good, const char *name, const char *text, float right) {
    card(u, r);
    struct rect in = inset(r, 14);
    color c = good ? T.good : T.warn;
    round_fill(u->c, R(in.x, in.y, 34, 34), 10, alpha(c, 0.18f));
    icon(u->c, ic, R(in.x + 8, in.y + 8, 18, 18), c);
    text_in(u->c, R(in.x + 46, in.y - 2, in.w - 46 - right, 20), 0, F_MED, T.fs, name, T.text);
    text_wrap(u->c, R(in.x + 46, in.y + 18, in.w - 46 - right, 40), 0, F_REG, T.fs - 1.5f, text, T.dim);
    return in;
}

static void home_page(struct ui *u, struct rect r) {
    static double looked;
    static bool guards, wall;
    static int crypt;
    if (!looked || u->t - looked > 2) {
        looked = u->t;
        guards = guard_runs();
        struct vx_firewall f = { 0 };
        wall = !vx_netcfg(VX_NET_FW_GET, &f, 0) && f.enabled;
        static struct vx_blkinfo b[64];
        int n = vx_blklist(b, 64);
        crypt = -1;
        for (int i = 0; i < n; i++)
            if (!strcmp(b[i].mountpoint, "/"))
                crypt = !strncmp(b[i].name, "crypt", 5) || !strcmp(b[i].fstype, "veccrypt") ||
                    strstr(b[i].name, "root") != NULL;
    }
    int left = 0;
    for (int i = 0; i < S.nhit; i++) left += !S.hit[i].done && S.hit[i].f.harm > 1;
    bool ok = !left && (guards || !P.guard);
    struct rect t = cut_top(&r, 128);
    round_fill(u->c, t, T.rad, alpha(left ? T.bad : ok ? T.good : T.warn, 0.14f));
    color c = left ? T.bad : ok ? T.good : T.warn;
    disc(u->c, t.x + 66, t.y + 64, 40, alpha(c, 0.22f));
    icon(u->c, left ? "warning" : "shield", R(t.x + 44, t.y + 42, 44, 44), c);
    text_in(u->c, R(t.x + 126, t.y + 24, t.w - 140, 30), 0, F_BOLD, 20,
        left     ? sfmt("%d harmful %s found", left, left == 1 ? "file was" : "files were")
            : ok ? "This computer looks clean"
                 : "The guard is not running",
        T.text);
    text_in(u->c, R(t.x + 126, t.y + 52, t.w - 140, 20), 0, F_REG, T.fs,
        *last_scan ? last_scan : "Nothing has been looked at yet", T.dim);
    struct rect b = R(t.x + 126, t.y + 80, 130, 34);
    if (left) {
        if (button(u, b, "Show them", B_PRIMARY)) page = G_SCAN;
    } else if (!ok) {
        if (button(u, b, "Start the guard", B_PRIMARY)) launch("antivirus --guard"), looked = u->t - 1.5;
    } else if (button(u, b, "search|Quick scan", B_PRIMARY)) scan_start(0, NULL), page = G_SCAN;
    if (button(u, R(b.x + 140, b.y, 116, 34), left || ok ? "disk|Full scan" : "search|Quick scan", 0))
        scan_start(left || ok, NULL), page = G_SCAN;
    cut_top(&r, 14);
    float w = (r.w - 14) / 2, h = 82;
    struct rect a = tile(u, R(r.x, r.y, w, h), "eye", P.guard && guards, "Guard",
        P.guard ? "Looks at new files in Downloads and on the desktop" : "Off: new files are not looked at", 50);
    if (toggle(u, R(a.x + a.w - 42, a.y + 5, 44, 24), &P.guard)) {
        prefs_save();
        if (P.guard) launch("antivirus --guard");
        looked = 0;
    }
    a = tile(u, R(r.x + w + 14, r.y, w, h), "globe", wall, "Firewall",
        wall ? "Nobody can connect from outside" : "Off: other computers can reach your programs", wall ? 0 : 78);
    if (!wall && button(u, R(a.x + a.w - 70, a.y + 3, 72, 28), "Settings", B_SMALL)) launch("settings security");
    a = tile(u, R(r.x, r.y + h + 14, w, h), "lock", crypt > 0 || is_live(), "Encryption",
        is_live()       ? "Nothing is kept on this computer in a live session"
            : crypt > 0 ? "Your disk cannot be read without the passphrase"
                        : "Whoever has the disk can read your files",
        0);
    a = tile(u, R(r.x + w + 14, r.y + h + 14, w, h), "list-check", true, "Rules",
        sfmt("%d rules, %zu fingerprints", nrules, prints.n), 0);
    text_wrap(u->c, R(r.x, r.y + 2 * h + 34, r.w, 60), 0, F_REG, T.fs - 1,
        "No scanner finds everything. VectraOS does not run Windows programs, keeps the browser in a sandbox and asks for a password before anything changes the system: that is the larger part of the protection.",
        T.dim);
}

static void scan_page(struct ui *u, struct rect r) {
    struct rect t = cut_top(&r, 40);
    bool on = S.t.state;
    if (button(u, cut_left(&t, 118), "search|Quick scan", on ? B_OFF : B_PRIMARY)) scan_start(0, NULL);
    cut_left(&t, 8);
    if (button(u, cut_left(&t, 104), "disk|Full scan", on ? B_OFF : 0)) scan_start(1, NULL);
    cut_left(&t, 8);
    if (button(u, cut_left(&t, 130), "folder-open|Choose files…", on ? B_OFF : 0))
        pick = (struct picker){ .open = true, .dirs = true, .title = "What should be looked at?" };
    int left = 0;
    for (int i = 0; i < S.nhit; i++) left += !S.hit[i].done && S.hit[i].f.harm > 1;
    if (left && !on && button(u, cut_right(&t, 130), "lock|Lock all away", B_DANGER)) done_all(1);
    cut_top(&r, 10);
    if (on) {
        struct rect k = cut_top(&r, 86);
        card(u, k);
        k = inset2(k, 16, 12);
        spinner(u, R(k.x, k.y + 6, 28, 28));
        text_in(u->c, R(k.x + 44, k.y, k.w - 150, 22), 0, F_MED, T.fs + 1,
            sfmt("%d files looked at, %d found", S.files, S.nhit), T.text);
        pthread_mutex_lock(&S.m);
        text_in(u->c, R(k.x + 44, k.y + 22, k.w - 150, 20), 0, F_REG, T.fs - 1, short_path(S.now), T.dim);
        pthread_mutex_unlock(&S.m);
        text_in(
            u->c, R(k.x + 44, k.y + 40, k.w - 150, 20), 0, F_REG, T.fs - 1, sfmt("%.0f seconds", u->t - S.t0), T.dim);
        if (button(u, R(k.x + k.w - 84, k.y + 14, 84, 32), "Stop", 0)) S.t.stop = true;
        cut_top(&r, 10);
        ui_wake(u, 0.1);
    }
    pthread_mutex_lock(&S.m);
    if (!S.nhit) {
        if (S.over)
            empty_state(u, r, "shield", S.t.stop ? "Stopped" : "Nothing harmful found",
                sfmt("%d files in %.1f seconds%s", S.files, S.took,
                    S.unread ? sfmt(", %d could not be read", S.unread) : ""));
        else if (!on)
            empty_state(u, r, "search", "Ready to look",
                "The quick scan takes the places where new files arrive. You can also drop files on this window.");
    }
    struct rect c = scroll_begin(u, r, &sc[G_SCAN]);
    int act = 0, which = -1;
    for (int i = 0; i < S.nhit; i++) {
        struct hit *h = &S.hit[i];
        struct rect w = R(c.x, c.y + i * 72, c.w - 10, 66);
        if (w.y > r.y + r.h || w.y + w.h < r.y) continue;
        card(u, w);
        color k = h->f.harm == 3 ? T.bad : h->f.harm == 2 ? T.warn : T.dim;
        icon(u->c,
            h->done == 1         ? "lock"
                : h->done == 2   ? "check"
                : h->f.harm == 1 ? "info"
                                 : "warning",
            R(w.x + 14, w.y + 21, 24, 24), h->done ? T.dim : k);
        NOTE("row\t%s", base_name(h->path));
        text_in(u->c, R(w.x + 52, w.y + 7, w.w - 258, 20), 0, F_MED, T.fs,
            sfmt("%s   %s", base_name(h->path), h->f.name), h->done ? T.dim : T.text);
        text_in(u->c, R(w.x + 52, w.y + 25, w.w - 258, 18), 0, F_REG, T.fs - 1, h->f.about, T.dim);
        text_in(u->c, R(w.x + 52, w.y + 42, w.w - 258, 18), 0, F_REG, T.fs - 1.5f, short_path(h->path), T.faint);
        struct rect b = R(w.x + w.w - 200, w.y + 17, 192, 32);
        if (h->done)
            text_in(u->c, b, A_RIGHT, F_MED, T.fs,
                h->done == 1       ? "Locked away"
                    : h->done == 2 ? "Allowed"
                                   : "Deleted",
                T.dim);
        else if (!on) {
            if (button(u, cut_left(&b, 114), "lock|Lock away", 0)) act = 1, which = i;
            cut_left(&b, 6);
            if (button(u, b, "Allow", B_GHOST)) act = 2, which = i;
        }
    }
    scroll_end(u, r, &sc[G_SCAN], S.nhit * 72);
    pthread_mutex_unlock(&S.m);
    if (act == 1) {
        if (lock_up(S.hit[which].path, S.hit[which].f.name))
            say(sfmt("The file cannot be moved: %s", strerror(errno)), true);
        else
            S.hit[which].done = 1,
            note_line(sfmt("%s locked away: %s", S.hit[which].f.name, short_path(S.hit[which].path)));
        held_load();
    } else if (act == 2) {
        allow(S.hit[which].path);
        S.hit[which].done = 2;
        note_line(sfmt("Allowed: %s", short_path(S.hit[which].path)));
    }
}

static void cell_page(struct ui *u, struct rect r) {
    static int sure = -1;
    if (!nheld) {
        empty_state(u, r, "lock", "Nothing is locked away",
            "Harmful files are kept here where they cannot be opened by mistake.");
        return;
    }
    struct rect c = scroll_begin(u, r, &sc[G_CELL]);
    int act = 0, which = 0;
    for (int i = 0; i < nheld; i++) {
        struct held *h = &held[i];
        struct rect w = R(c.x, c.y + i * 60, c.w - 10, 54);
        card(u, w);
        NOTE("row\t%s", base_name(h->from));
        icon(u->c, "lock", R(w.x + 14, w.y + 16, 22, 22), T.dim);
        text_in(u->c, R(w.x + 50, w.y + 7, w.w - 260, 20), 0, F_MED, T.fs, sfmt("%s   %s", base_name(h->from), h->name),
            T.text);
        text_in(u->c, R(w.x + 50, w.y + 27, w.w - 260, 18), 0, F_REG, T.fs - 1.5f,
            sfmt("%s, from %s", when_str(h->at), short_path(h->from)), T.dim);
        struct rect b = R(w.x + w.w - 200, w.y + 11, 192, 32);
        if (button(u, cut_left(&b, 96), "Put back", B_GHOST)) act = 1, which = i;
        cut_left(&b, 6);
        if (button(u, b, "trash|Delete", 0)) act = 2, which = i;
    }
    scroll_end(u, r, &sc[G_CELL], nheld * 60);
    if (act == 2) {
        unlink(sfmt("%s/%s", cell_dir(), held[which].id));
        unlink(sfmt("%s/%s.info", cell_dir(), held[which].id));
        held_load();
    } else if (act == 1) sure = which;
    if (sure >= 0) {
        int q = confirm(u, "Put a harmful file back?",
            "It will not be reported again until it changes. Do this only when you know the file.", "Put it back",
            "Cancel", B_DANGER);
        if (q == 1 && sure < nheld) {
            char cell[PATH_MAX];
            snprintf(cell, sizeof(cell), "%s/%s", cell_dir(), held[sure].id);
            if (pass(cell, held[sure].from, held[sure].mode & 0777))
                say(sfmt("This did not work: %s", strerror(errno)), true);
            else {
                allow(held[sure].from);
                unlink(cell);
                unlink(sfmt("%s/%s.info", cell_dir(), held[sure].id));
                note_line(sfmt("Put back: %s", short_path(held[sure].from)));
                held_load();
            }
        }
        if (q) sure = -1;
    }
}

static void history_page(struct ui *u, struct rect r) {
    static char *t;
    static double at;
    if (!at || u->t - at > 1) {
        free(t);
        t = read_file(sfmt("%s/history", store_dir()), NULL);
        at = u->t;
    }
    if (!t || !*t) {
        empty_state(u, r, "clock", "Nothing has happened yet", "Scans and finds are written down here.");
        return;
    }
    struct rect b = cut_top(&r, 36);
    if (button(u, cut_right(&b, 90), "Clear", B_GHOST)) {
        unlink(sfmt("%s/history", store_dir()));
        at = 0;
        return;
    }
    int n = 0;
    for (const char *p = t; *p; p++) n += *p == '\n';
    struct rect c = scroll_begin(u, r, &sc[G_HISTORY]);
    int i = n;
    for (char *p = t; *p; p = strchr(p, '\n') + 1) {
        struct rect w = R(c.x, c.y + --i * 30, c.w - 10, 28);
        char *e, *nl = strchr(p, '\n');
        time_t k = strtol(p, &e, 10);
        if (!nl) break;
        if (w.y < r.y + r.h && w.y + 30 > r.y) {
            text_in(u->c, w, 0, F_REG, T.fs, when_str(k), T.dim);
            text_in(
                u->c, R(w.x + 150, w.y, w.w - 150, 28), 0, F_REG, T.fs, sfmt("%.*s", (int)(nl - e - 1), e + 1), T.text);
        }
    }
    scroll_end(u, r, &sc[G_HISTORY], n * 30);
}

static long fetched;

static void fetch_fn(struct task *t) {
    struct http_opts o = { .max_size = 24 << 20, .timeout = 60 };
    struct http_result h = { 0 };
    const char *base =
        getenv("AV_SERVER") ? getenv("AV_SERVER") : "https://mb-api.abuse.ch/v2/files/exports";  // tests have their own
    fetched = -1;
    if (http_get(sfmt("%s/%s/recent.csv", base, key_), &o, &h)) snprintf(t->note, sizeof(t->note), "%s", h.error);
    else if (h.status != 200)
        snprintf(t->note, sizeof(t->note),
            h.status == 401 || h.status == 403 ? "This key was not accepted" : "The server answered %d", h.status);
    else if (h.body) fetched = prints_add(h.body);
    http_free(&h);
}

static void fetch_done(struct task *t) {
    t->state = 0;
    if (fetched < 0) say(*t->note ? t->note : "The list could not be stored", true);
    else {
        say(sfmt("%ld fingerprints", fetched), false);
        note_line(sfmt("List updated: %ld fingerprints", fetched));
        mkdirs(store_dir());
        write_file(sfmt("%s/key", store_dir()), key_, strlen(key_));
        chmod(sfmt("%s/key", store_dir()), 0600);
    }
}

static void lists_page(struct ui *u, struct rect r) {
    struct rect k = cut_top(&r, 66);
    card(u, k);
    k = inset2(k, 16, 12);
    text_in(u->c, R(k.x, k.y, k.w, 20), 0, F_MED, T.fs,
        sfmt("%d rules and %zu fingerprints of harmful files", nrules, prints.n), T.text);
    text_in(u->c, R(k.x, k.y + 21, k.w, 18), 0, F_REG, T.fs - 1,
        "The rules are part of VectraOS. Fingerprints (SHA-256) can be added.", T.dim);
    cut_top(&r, 14);
    k = cut_top(&r, 150);
    card(u, k);
    k = inset2(k, 16, 12);
    text_in(u->c, cut_top(&k, 20), 0, F_MED, T.fs, "The newest finds from MalwareBazaar", T.text);
    text_wrap(u->c, cut_top(&k, 40), 0, F_REG, T.fs - 1,
        "A free service of abuse.ch. It asks for a personal key, which you get at auth.abuse.ch. Nothing about your files is sent, only the list is fetched.",
        T.dim);
    cut_top(&k, 6);
    struct rect l = cut_top(&k, 34);
    if (button(
            u, cut_right(&l, 96), fetch.state ? "One moment…" : "Update", fetch.state || !*key_ ? B_OFF : B_PRIMARY)) {
        fetch = (struct task){ 0 };
        task_start(&fetch, fetch_fn, fetch_done, NULL);
    }
    cut_right(&l, 8);
    if (button(u, cut_right(&l, 112), "globe|Get a key", B_GHOST)) launch("browser https://auth.abuse.ch/");
    cut_right(&l, 8);
    textbox(u, l, key_, sizeof(key_), "Your key", E_PASSWORD);
    cut_top(&r, 14);
    k = cut_top(&r, 66);
    card(u, k);
    k = inset2(k, 16, 14);
    text_in(u->c, R(k.x, k.y, k.w - 220, 20), 0, F_MED, T.fs, "A list from a file", T.text);
    text_in(
        u->c, R(k.x, k.y + 20, k.w - 220, 18), 0, F_REG, T.fs - 1, "A text with SHA-256 sums, one on each line", T.dim);
    if (button(u, R(k.x + k.w - 100, k.y + 3, 100, 32), "Choose…", 0))
        pick = (struct picker){ .open = true, .title = "A list with SHA-256 sums", .exts = "txt csv" };
    if (prints.n && button(u, R(k.x + k.w - 206, k.y + 3, 98, 32), "Forget all", B_GHOST)) {
        unlink(sfmt("%s/fingerprints", store_dir()));
        prints_load();
    }
}

static void frame(struct ui *u, void *data) {
    (void)data;
    struct rect r = header(u, "Vectra Antivirus", NULL), s = cut_left(&r, 170);
    fill(u->c, s, T.side);
    s = inset2(s, 10, 12);
    static const char *const N[] = { "shield|Protection", "search|Scan", "lock|Quarantine", "clock|History",
        "list|Lists" };
    for (int i = 0; i < LEN(N); i++) {
        if (button(u, cut_top(&s, 36), N[i], B_LEFT | (page == i ? B_ON : B_GHOST))) {
            page = i;
            if (i == G_CELL) held_load();
        }
        cut_top(&s, 4);
    }
    r = inset2(r, 20, 16);
    void (*const F[])(struct ui *, struct rect) = { home_page, scan_page, cell_page, history_page, lists_page };
    if (!nrules) empty_state(u, r, "warning", "The rules are missing", "This copy of VectraOS is damaged.");
    else F[page](u, r);
    if (filepick(u, &pick)) {
        if (page == G_LISTS) {
            char *t = read_file(pick.path, NULL);
            size_t was = prints.n;
            long n = t ? prints_add(t) : -1;
            free(t);
            say(n < 0                  ? strerror(errno)
                    : (size_t)n == was ? "There was nothing new in this file"
                                       : sfmt("%ld fingerprints", n),
                n < 0);
        } else scan_start(2, pick.path);
    }
    if (u->dropped) {
        page = G_SCAN;
        scan_start(2, u->dropped);
    }
    if (page == G_HOME) ui_wake(u, 2);
    say_frame(u);
}

static int on_terminal(int n, char **p) {  // antivirus --scan FILE...: 0 clean, 1 found something, 2 error
    int bad = 0;
    if (!rules_load()) return 2;
    prints_load();
    for (int i = 0; i < n; i++) {
        struct stat s;
        if (lstat(p[i], &s)) {
            fprintf(stderr, "%s: %s\n", p[i], strerror(errno));
            bad |= 2;
        } else if (S_ISDIR(s.st_mode)) {
            char d[PATH_MAX];
            snprintf(d, sizeof(d), "%s", p[i]);
            scan_dir(d, 0);
        } else one_file(p[i]);
    }
    for (int i = 0; i < S.nhit; i++)
        printf("%s: %s, %s\n", S.hit[i].path, S.hit[i].f.name, S.hit[i].f.about), bad |= S.hit[i].f.harm > 1;
    if (!S.nhit) printf("%d files, nothing harmful\n", S.files);
    return bad & 2 ? 2 : bad;
}

int app_antivirus(int c, char **v) {
    prefs_load();
    if (c > 1 && !strcmp(v[1], "--guard")) return guard();
    if (c > 2 && !strcmp(v[1], "--scan")) return on_terminal(c - 2, v + 2);
    rules_load();
    prints_load();
    held_load();
    last_find();
    char *k = read_file(sfmt("%s/key", store_dir()), NULL);
    if (k) snprintf(key_, sizeof(key_), "%s", k);
    free(k);
    win = win_open("Vectra Antivirus", "antivirus", 820, 560, 0, frame, NULL);
    if (c > 1 && *v[1] != '-') {
        page = G_SCAN;
        scan_start(2, v[1]);
    } else if (c > 1 && !strcmp(v[1], "--quarantine")) page = G_CELL;
    int r = app_run();
    S.t.stop = true;
    return r;
}
