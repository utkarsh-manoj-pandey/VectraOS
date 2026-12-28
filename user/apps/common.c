// SPDX-License-Identifier: GPL-3.0-or-later
// Helpers used by several apps: background tasks, copying and deleting files, the trash, asking for a password.
#include "apps.h"

const char *base_name(const char *p) {
    const char *s = strrchr(p, '/');
    return s && s[1] ? s + 1 : p;
}

const char *shell_quote(const char *s) {
    static char b[4][PATH_MAX * 2];
    static int k;
    char *o = b[k++ & 3];
    int n = 0;
    o[n++] = '\'';
    for (; *s && n < PATH_MAX * 2 - 6; s++)
        if (*s == '\'') {
            memcpy(o + n, "'\\''", 4);
            n += 4;
        } else o[n++] = *s;
    o[n++] = '\'';
    o[n] = 0;
    return o;
}

char *run_capture(const char *const *argv, int *status) {
    int p[2];
    if (pipe2(p, O_CLOEXEC)) return NULL;
    pid_t c = fork();
    if (!c) {
        dup2(p[1], 1);
        dup2(p[1], 2);
        int z = open("/dev/null", O_RDONLY);
        dup2(z, 0);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(p[1]);
    size_t n = 0, cap = 4096;
    char *b = malloc(cap);
    ssize_t r;
    while ((r = read(p[0], b + n, cap - n - 1)) > 0 || (r < 0 && errno == EINTR)) {
        if (r > 0) n += r;
        if (cap - n < 1024) b = realloc(b, cap *= 2);
        if (n > 32 << 20) break;
    }
    b[n] = 0;
    close(p[0]);
    int st = -1;
    if (c > 0)
        while (waitpid(c, &st, 0) < 0 && errno == EINTR);
    if (status) *status = c > 0 && WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    return b;
}

const char *share(const char *name) {
    return sfmt("%s/%s", getenv("AURA_SHARE") ? getenv("AURA_SHARE") : "/system/share", name);
}

// ---- background work ----------------------------------------------------------------------------
static void *task_main(void *a) {
    struct task *t = a;
    t->fn(t);
    t->state = 2;
    char c = 1;
    write(t->pipe[1], &c, 1);
    return NULL;
}

static void task_event(int fd, void *a) {
    struct task *t = a;
    char b[64];
    read(fd, b, sizeof(b));
    if (t->state == 2) {
        t->state = 0;
        app_watch(fd, NULL, NULL);
        pthread_join(t->t, NULL);
        close(t->pipe[0]);
        close(t->pipe[1]);
        if (t->done) t->done(t);
    }
    all_dirty();
}

void task_finish(struct task *t) {
    while (t->state == 1) nanosleep(&(struct timespec){ .tv_nsec = 500000 }, NULL);
    if (t->state) task_event(t->pipe[0], t);
}

void task_wake(struct task *t) {
    static double last;
    double n = now_s();
    if (n - last < 0.05) return;
    last = n;
    char c = 0;
    write(t->pipe[1], &c, 1);
}

void task_start(struct task *t, void (*fn)(struct task *), void (*done)(struct task *), void *arg) {
    if (t->state) return;
    t->fn = fn;
    t->done = done;
    t->arg = arg;
    t->progress = -1;
    t->stop = false;
    *t->note = 0;
    if (pipe2(t->pipe, O_CLOEXEC | O_NONBLOCK)) return;
    t->state = 1;
    app_watch(t->pipe[0], task_event, t);
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 1 << 20);
    if (pthread_create(&t->t, &a, task_main, t)) {
        t->state = 0;
        app_watch(t->pipe[0], NULL, NULL);
        fn(t);
        if (done) done(t);
    }
    pthread_attr_destroy(&a);
}

void textbox_insert(struct ui *u, char *buf, int size, const char *s) {
    int n = strlen(buf), l = strlen(s), a = u->tb.id ? MIN(MIN(u->tb.cur, u->tb.sel), n) : n,
        b = u->tb.id ? MIN(MAX(u->tb.cur, u->tb.sel), n) : n;
    if (n - (b - a) + l >= size) return;
    memmove(buf + a + l, buf + b, n - b + 1);
    memcpy(buf + a, s, l);
    u->tb.cur = u->tb.sel = a + l;
    u->tb.blink = u->t;
}

// ---- files --------------------------------------------------------------------------------------
static u64 done_bytes, all_bytes;

// Is PATH, which may not exist yet, somewhere below the folder DIR? It does not matter which links lead there.
static bool lies_in(const char *path, const char *dir) {
    struct stat d, s;
    char p[PATH_MAX], a[PATH_MAX];
    snprintf(p, sizeof(p), "%s", path);
    char *q = strrchr(p, '/');
    if (!q || lstat(dir, &d) || !S_ISDIR(d.st_mode)) return false;
    q[q == p] = 0;
    if (!realpath(p, a)) return false;
    for (;;) {
        if (!stat(a, &s) && s.st_dev == d.st_dev && s.st_ino == d.st_ino) return true;
        if (!a[1]) return false;
        q = strrchr(a, '/');
        q[q == a] = 0;
    }
}

static int copy_one(const char *from, const char *to, struct task *t, int depth) {
    struct stat s;
    if (lstat(from, &s) || depth > 60) return -1;
    if (t && t->stop) {
        errno = ECANCELED;
        return -1;
    }
    if (S_ISLNK(s.st_mode)) {
        char l[PATH_MAX];
        ssize_t n = readlink(from, l, sizeof(l) - 1);
        if (n < 0) return -1;
        l[n] = 0;
        return symlink(l, to);
    }
    if (S_ISDIR(s.st_mode)) {
        if (mkdir(to, 0755) && errno != EEXIST) return -1;
        DIR *d = opendir(from);
        if (!d) return -1;
        struct dirent *e;
        int r = 0;
        while (!r && (e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char a[PATH_MAX], b[PATH_MAX];
            if (snprintf(a, sizeof(a), "%s/%s", from, e->d_name) >= (int)sizeof(a) ||
                snprintf(b, sizeof(b), "%s/%s", to, e->d_name) >= (int)sizeof(b)) {
                r = -1;
                break;
            }
            r = copy_one(a, b, t, depth + 1);
        }
        closedir(d);
        chmod(to, s.st_mode & 0777);
        return r;
    }
    if (S_ISFIFO(s.st_mode)) return mkfifo(to, s.st_mode & 0777);
    if (!S_ISREG(s.st_mode)) return 0;
    int i = open(from, O_RDONLY | O_CLOEXEC);
    if (i < 0) return -1;
    int o = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, s.st_mode & 0777);
    if (o < 0) {
        close(i);
        return -1;
    }
    char *b = malloc(256 << 10);
    int r = 0;
    ssize_t n;
    if (t) snprintf(t->note, sizeof(t->note), "%s", base_name(from));
    while (!r && (n = read(i, b, 256 << 10)) > 0) {
        for (ssize_t w = 0, k; w < n; w += k)
            if ((k = write(o, b + w, n - w)) <= 0) {
                r = -1;
                break;
            }
        done_bytes += n;
        if (t) {
            if (all_bytes) t->progress = (float)done_bytes / all_bytes;
            if (t->stop) {
                errno = ECANCELED;
                r = -1;
            }
            task_wake(t);
        }
    }
    if (n < 0) r = -1;
    int e = errno;
    free(b);
    close(i);
    if (close(o)) r = -1;
    if (r) {
        unlink(to);
        errno = e;
    } else {
        struct timespec ts[2] = { s.st_atim, s.st_mtim };
        utimensat(AT_FDCWD, to, ts, 0);
    }
    return r;
}

static u64 tree_size(const char *p, int depth) {
    struct stat s;
    if (lstat(p, &s) || depth > 60) return 0;
    if (!S_ISDIR(s.st_mode)) return s.st_size;
    u64 n = 0;
    DIR *d = opendir(p);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char a[PATH_MAX];
        if (snprintf(a, sizeof(a), "%s/%s", p, e->d_name) < (int)sizeof(a)) n += tree_size(a, depth + 1);
    }
    if (d) closedir(d);
    return n;
}

int copy_file(const char *from, const char *to, struct task *t) {
    if (lies_in(to, from)) {  // it would never end
        errno = EINVAL;
        return -1;
    }
    done_bytes = 0;
    all_bytes = t ? tree_size(from, 0) : 0;
    return copy_one(from, to, t, 0);
}

int remove_tree(const char *p) {
    struct stat s;
    if (lstat(p, &s)) return -1;
    if (!S_ISDIR(s.st_mode)) return unlink(p);
    DIR *d = opendir(p);
    if (!d) return -1;
    struct dirent *e;
    int r = 0;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char a[PATH_MAX];
        if (snprintf(a, sizeof(a), "%s/%s", p, e->d_name) >= (int)sizeof(a) || remove_tree(a)) r = -1;
    }
    closedir(d);
    return rmdir(p) || r ? -1 : 0;
}

int move_file(const char *from, const char *to, struct task *t) {
    if (!rename(from, to)) return 0;
    if (errno != EXDEV) return -1;
    if (copy_file(from, to, t)) return -1;
    return remove_tree(from);
}

static int put_over(const char *from, const char *to, struct task *t, bool copy) {
    struct stat a, b;
    if (lstat(from, &a)) return -1;
    if (lstat(to, &b)) return copy ? copy_file(from, to, t) : move_file(from, to, t);
    if (a.st_dev == b.st_dev && a.st_ino == b.st_ino) return 0;  // the same file, reached on two ways
    if (S_ISDIR(a.st_mode) && S_ISDIR(b.st_mode)) {
        char **e = NULL, p[PATH_MAX], q[PATH_MAX];
        int n = 0, r = 0;
        DIR *d = opendir(from);  // the names first: moving changes the folder
        if (!d) return -1;
        for (struct dirent *x; (x = readdir(d));) {
            if (!strcmp(x->d_name, ".") || !strcmp(x->d_name, "..")) continue;
            if (!(n & 63)) e = realloc(e, (n + 64) * sizeof(*e));
            e[n++] = strdup(x->d_name);
        }
        closedir(d);
        for (int i = 0; i < n; i++) {
            if (!r && t && t->stop) errno = ECANCELED, r = -1;
            if (!r &&
                (snprintf(p, sizeof(p), "%s/%s", from, e[i]) >= (int)sizeof(p) ||
                    snprintf(q, sizeof(q), "%s/%s", to, e[i]) >= (int)sizeof(q)))
                errno = ENAMETOOLONG, r = -1;
            if (!r) r = put_over(p, q, t, copy);
        }
        int k = errno;
        for (int i = 0; i < n; i++) free(e[i]);
        free(e);
        errno = k;
        return r ? r : copy ? 0 : rmdir(from);
    }
    // the old one steps aside until the new one is complete
    char old[PATH_MAX];
    if (snprintf(old, sizeof(old), "%.*s/.replaced-%d-%ld", (int)(strrchr(to, '/') - to), to, getpid(),
            (long)b.st_ino) >= (int)sizeof(old)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (rename(to, old)) return -1;
    int r = copy ? copy_file(from, to, t) : move_file(from, to, t);
    if (!r) return remove_tree(old), 0;
    int k = errno;
    if (!lstat(from, &a)) remove_tree(to);  // what there is of it so far
    rename(old, to);
    errno = k;
    return -1;
}

int replace_file(const char *from, const char *to, struct task *t, bool copy) {
    if (lies_in(from, to)) return -2;
    if (lies_in(to, from)) {
        errno = EINVAL;
        return -1;
    }
    return put_over(from, to, t, copy);
}

char *free_name(const char *dir, const char *name) {
    static char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/%s", dir, name);
    const char *dot = strrchr(name, '.');
    if (dot == name) dot = NULL;
    int bl = dot ? (int)(dot - name) : (int)strlen(name);
    for (int i = 2; i < 10000 && !faccessat(AT_FDCWD, p, F_OK, AT_SYMLINK_NOFOLLOW); i++)
        snprintf(p, sizeof(p), "%s/%.*s %d%s", dir, bl, name, i, dot ? dot : "");
    return p;
}

int trash_file(const char *path) {
    char t[PATH_MAX], abs[PATH_MAX];
    snprintf(t, sizeof(t), "%s/.local/share/Trash", home_dir());
    if (*path == '/') snprintf(abs, sizeof(abs), "%s", path);
    else {
        char w[PATH_MAX];
        if (!getcwd(w, sizeof(w))) return -1;
        snprintf(abs, sizeof(abs), "%s/%s", w, path);
    }
    size_t l = strlen(t);
    if (!strncmp(abs, t, l) && abs[l] == '/') return remove_tree(abs);  // it is in there already
    char files[PATH_MAX], info[PATH_MAX];
    snprintf(files, sizeof(files), "%s/files", t);
    snprintf(info, sizeof(info), "%s/info", t);
    mkdirs(files);
    mkdirs(info);
    char to[PATH_MAX];
    snprintf(to, sizeof(to), "%s", free_name(files, base_name(abs)));
    if (move_file(abs, to, NULL)) return -1;
    char b[PATH_MAX + 128], d[64], ip[PATH_MAX];
    time_t n = time(NULL);
    strftime(d, sizeof(d), "%Y-%m-%dT%H:%M:%S", localtime(&n));
    snprintf(b, sizeof(b), "[Trash Info]\nPath=%s\nDeletionDate=%s\n", abs, d);
    snprintf(ip, sizeof(ip), "%s/%s.trashinfo", info, base_name(to));
    return write_file(ip, b, strlen(b));
}

const char *when_str(time_t t) {
    static const char *M[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    time_t n = time(NULL);
    struct tm a, b;
    localtime_r(&t, &a);
    localtime_r(&n, &b);
    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) return sfmt("Today %02d:%02d", a.tm_hour, a.tm_min);
    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday - 1) return sfmt("Yesterday %02d:%02d", a.tm_hour, a.tm_min);
    return a.tm_year == b.tm_year ? sfmt("%d %s %02d:%02d", a.tm_mday, M[a.tm_mon], a.tm_hour, a.tm_min)
                                  : sfmt("%d %s %d", a.tm_mday, M[a.tm_mon], a.tm_year + 1900);
}

// ---- administrator rights -----------------------------------------------------------------------
bool elevating;

bool elevate(struct ui *u, const char *why) {  // call every frame while something waits for permission
    static char pw[128], err[128];
    static bool asked;
    char a[128];
    if (!elevating) {
        elevating = true;
        asked = false;
        *pw = *err = 0;
        if (headless || !vsys(a, sizeof(a), "authorized", NULL)) {
            elevating = false;
            return true;
        }
    }
    // accounts without a password
    if (!asked) {
        asked = true;
        if (!vsys(a, sizeof(a), "authorize", "", NULL)) {
            elevating = false;
            return true;
        }
    }
    struct rect r = modal(u, 420, 208, "Administrator password");
    text_wrap(u->c, cut_top(&r, 42), 0, F_REG, T.fs, why, T.dim);
    int k = textbox(u, cut_top(&r, 34), pw, sizeof(pw), "Password", E_PASSWORD | E_FOCUS);
    if (*err) text_in(u->c, cut_top(&r, 24), 0, F_REG, T.fs - 1, err, T.bad);
    struct rect b = cut_bottom(&r, 34);
    bool ok = button(u, cut_right(&b, 100), "Allow", B_PRIMARY) || k == 2;
    cut_right(&b, 10);
    bool no = button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC);
    modal_end(u);
    if (no) {
        elevating = false;
        explicit_bzero(pw, sizeof(pw));
        u->again = true;
        return false;
    }
    if (ok) {
        int bad = vsys(err, sizeof(err), "authorize", pw, NULL);
        explicit_bzero(pw, sizeof(pw));
        u->again = true;
        if (!bad) {
            elevating = false;
            return true;
        }
        if (!*err) snprintf(err, sizeof(err), "This password is not right.");
    }
    return false;
}

static void (*adm_fn)(void);
static char adm_why[240];

void admin_do(const char *why, void (*fn)(void)) {
    if (adm_fn) return;
    adm_fn = fn;
    snprintf(adm_why, sizeof(adm_why), "%s", why);
    all_dirty();
}

void admin_frame(struct ui *u) {
    if (!adm_fn) return;
    if (elevate(u, adm_why)) {
        void (*f)(void) = adm_fn;
        adm_fn = NULL;
        f();
        u->again = true;
    } else if (!elevating) adm_fn = NULL;
}

// ---- small things -------------------------------------------------------------------------------
static char said[256];
static bool said_bad;
static double said_t;

void say(const char *t, bool bad) {
    snprintf(said, sizeof(said), "%s", t);
    said_bad = bad;
    said_t = now_s();
    all_dirty();
}

void say_frame(struct ui *u) {
    double a = u->t - said_t;
    if (!*said || a > 4.5) return;
    ui_wake(u, 4.6 - a);
    float w = MIN(text_w(F_MED, T.fs, said) + 56, u->w - 24);
    struct rect r = R((u->w - w) / 2, u->h - 58, w, 38);
    struct box k = u->c->clip;
    u->c->clip = (struct box){ 0, 0, u->c->w, u->c->h };
    shadow(u->c, r, 10, 18, 5, 0x60000000);
    round_fill(u->c, r, 10, T.dark ? RGB(0x363B4A) : RGB(0x262B38));
    icon(u->c, said_bad ? "warning" : "check", R(r.x + 13, r.y + 10, 18, 18), said_bad ? RGB(0xF87171) : RGB(0x4ADE80));
    text_in(u->c, R(r.x + 40, r.y, r.w - 52, r.h), A_LEFT, F_MED, T.fs, said, RGB(0xFFFFFF));
    u->c->clip = k;
}

#ifdef VX_HOST  // tests on the build machine: an invented sound card
static struct vx_master card_ = { 60, 0, 50, 1, "Test card" };

static bool audio_test(void) {
    const char *f = getenv("VSYS_LOG");
    return getenv("VX_SOUND") && f;
}
#endif

bool audio_get(struct vx_master *m) {
#ifdef VX_HOST
    if (audio_test()) {
        *m = card_;
        return true;
    }
#endif
    int f = open("/dev/audio", O_RDWR | O_NONBLOCK | O_CLOEXEC), r = f < 0 ? -1 : ioctl(f, VXAU_MASTER_GET, m);
    if (f >= 0) close(f);
    return !r;
}

void audio_set(const struct vx_master *m) {
#ifdef VX_HOST
    if (audio_test()) {
        card_ = *m;
        FILE *g = fopen(getenv("VSYS_LOG"), "a");
        fprintf(g, "sound\t%u\t%u\t%u\n", m->volume, m->muted, m->mic_gain);
        fclose(g);
        return;
    }
#endif
    int f = open("/dev/audio", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (f >= 0) {
        ioctl(f, VXAU_MASTER_SET, m);
        close(f);
    }
}

const char *first_line(const char *path) {
    static char b[4][256];
    static int k;
    char *o = b[k++ & 3];
    *o = 0;
    int f = open(path, O_RDONLY | O_CLOEXEC);
    if (f < 0) return o;
    ssize_t n = read(f, o, 255);
    close(f);
    o[n > 0 ? n : 0] = 0;
    o[strcspn(o, "\n")] = 0;
    return o;
}

bool is_live(void) {
    static int l = -1;
    if (l < 0) {
        l = !access("/run/live", F_OK);
        if (headless) l = getenv("AURA_LIVE") != NULL;
    }
    return l;
}

// ---- one program for all starts -----------------------------------------------------------------
static void (*alone_fn)(char *words);

static void alone_visit(int fd, void *d) {
    (void)d;
    int c = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
    if (c < 0) return;
    struct timeval t = { 1, 0 };
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof(t));
    char b[4096];
    int n = 0, k;
    while (n < (int)sizeof(b) - 1 && (k = read(c, b + n, sizeof(b) - 1 - n)) > 0) n += k;
    b[n] = 0;
    close(c);
    alone_fn(b);
}

bool app_alone(const char *name, const char *words, void (*fn)(char *words)) {
    if (headless) return true;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof(a.sun_path), "/tmp/.vectra-%s-%d", name, (int)getuid());
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (!connect(s, (void *)&a, sizeof(a))) {
        if (write(s, words, strlen(words)) < 0) {}
        close(s);
        return false;
    }
    unlink(a.sun_path);
    alone_fn = fn;
    if (!bind(s, (void *)&a, sizeof(a)) && !chmod(a.sun_path, 0600) && !listen(s, 8)) app_watch(s, alone_visit, NULL);
    return true;
}
