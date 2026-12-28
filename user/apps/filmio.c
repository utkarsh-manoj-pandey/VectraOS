// SPDX-License-Identifier: GPL-3.0-or-later
// The other side of the program "film", see filmio.h
#include "filmio.h"

#include <sys/syscall.h>

struct proc {
    pid_t pid;
    int in, out;  // of the program
    int mem;
    u8 *map;
    size_t n;
    bool dead;
};

struct film {
    struct proc p;
    struct film_info i;
};
struct fsound {
    struct proc p;
};
struct filmout {
    struct proc p;
    struct film_out o;
    int at;  // which of the two places in the memory
    bool waits;
    char err[160];
};

static const char *program(void) {
    static char p[PATH_MAX];
    const char *d = getenv("AURA_EXTRA");
    snprintf(p, sizeof(p), "%s/bin/film", d ? d : "/packs/extra");
    return p;
}

bool film_there(void) { return !access(program(), X_OK); }

static bool put(struct proc *p, const void *b, size_t n) {
    for (size_t i = 0; i < n && !p->dead;) {
        ssize_t k = write(p->in, (const u8 *)b + i, n - i);
        if (k < 0 && errno != EINTR) p->dead = true;
        if (k > 0) i += k;
    }
    return !p->dead;
}

static bool get(struct proc *p, void *b, size_t n) {
    for (size_t i = 0; i < n && !p->dead;) {
        ssize_t k = read(p->out, (u8 *)b + i, n - i);
        if (!k || (k < 0 && errno != EINTR)) p->dead = true;
        if (k > 0) i += k;
    }
    return !p->dead;
}

static bool begin(struct proc *p, const char *what, const char *path, bool shared) {
    int a[2], b[2];
    *p = (struct proc){ .in = -1, .out = -1, .mem = -1 };
    signal(SIGPIPE, SIG_IGN);
    if (pipe2(a, O_CLOEXEC)) return false;
    if (pipe2(b, O_CLOEXEC)) return close(a[0]), close(a[1]), false;
    if (shared) p->mem = syscall(SYS_memfd_create, "film", 1u);
    char prog[PATH_MAX], fd[16] = "9";
    snprintf(prog, sizeof(prog), "%s", program());
    const char *argv[] = { "film", what, path ? path : fd, path && shared ? fd : NULL, NULL };
    pid_t pid = fork();
    if (!pid) {
        // Number 9 may be one of the pipes: those are put in place first.
        dup2(a[0], 0), dup2(b[1], 1);
        if (p->mem >= 0) dup2(p->mem, 9), fcntl(9, F_SETFD, 0);
        for (int i = 3; i < 200; i++)
            if (i != 9 || p->mem < 0) close(i);
        signal(SIGPIPE, SIG_DFL);
        nice(what[0] == 'w' ? 3 : 0);
        execv(prog, (char *const *)argv);
        _exit(127);
    }
    close(a[0]), close(b[1]);
    p->pid = pid, p->in = a[1], p->out = b[0];
    if (pid < 0) return close(p->in), close(p->out), false;
    return true;
}

static void end(struct proc *p) {
    if (p->in >= 0) close(p->in);
    if (p->out >= 0) close(p->out);
    if (p->map) munmap(p->map, p->n);
    if (p->mem >= 0) close(p->mem);
    if (p->pid > 0) kill(p->pid, SIGKILL), waitpid(p->pid, NULL, 0);
    *p = (struct proc){ .in = -1, .out = -1, .mem = -1 };
}

static bool room(struct proc *p, size_t n) {  // the memory for pictures
    if (p->n >= n) return true;
    if (p->map) munmap(p->map, p->n), p->map = NULL, p->n = 0;
    n = (n + 65535) & ~65535ul;
    if (ftruncate(p->mem, n)) return false;
    p->map = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, p->mem, 0);
    if (p->map == MAP_FAILED) return p->map = NULL, false;
    p->n = n;
    struct film_cmd c = { .op = 'M', .a = 1, .c = n };
    struct film_ack a;
    return put(p, &c, sizeof(c)) && get(p, &a, sizeof(a)) && a.ok;
}

static bool hello(
    struct proc *p, const char *what, const char *path, bool shared, struct film_info *i, char *err, int en) {
    struct film_info t;
    if (!i) i = &t;
    if (!film_there()) return snprintf(err, en, "The part of VectraOS that reads such films is missing."), false;
    if (access(path, R_OK)) return snprintf(err, en, "%s", strerror(errno)), false;
    if (!begin(p, what, path, shared)) return snprintf(err, en, "%s", strerror(errno)), false;
    if (get(p, i, sizeof(*i)) && i->magic == FILM_MAGIC && i->ok) return true;
    snprintf(err, en, "%s", i->magic == FILM_MAGIC && !p->dead && *i->err ? i->err : "The film cannot be read.");
    end(p);
    return false;
}

bool film_info(const char *path, struct film_info *i) {
    struct proc p;
    char err[200];
    *i = (struct film_info){ 0 };
    if (!hello(&p, "info", path, false, i, err, sizeof(err))) return i->ok = 0, false;
    end(&p);
    return true;
}

struct film *film_open(const char *path, struct film_info *i, char *err, int en) {
    struct film *f = calloc(1, sizeof(*f));
    if (!hello(&f->p, "pictures", path, true, &f->i, err, en)) return free(f), NULL;
    if (i) *i = f->i;
    return f;
}

int film_next(struct film *f, int w, int h, struct image **m, double *at, double *len) {
    w = CLAMP(w, 16, 8192), h = CLAMP(h, 16, 8192);
    struct film_cmd c = { .op = 'N', .a = w, .b = h };
    struct film_ack a;
    float k = MIN(1, MIN((float)w / f->i.w, (float)h / f->i.h));
    if (!room(&f->p, (size_t)(f->i.w * k + 2) * (size_t)(f->i.h * k + 2) * 4) || !put(&f->p, &c, sizeof(c)) ||
        !get(&f->p, &a, sizeof(a)) || !a.ok)
        return 0;
    if (a.w < 1 || a.h < 1 || (size_t)a.w * a.h * 4 > f->p.n || !(*m = image_new(a.w, a.h))) return 0;
    memcpy((*m)->px, f->p.map, (size_t)a.w * a.h * 4);
    if (at) *at = a.at;
    if (len) *len = a.len;
    return 1;
}

void film_seek(struct film *f, double t, int how) {
    struct film_cmd c = { .op = 'S', .a = how, .t = t };
    struct film_ack a;
    if (put(&f->p, &c, sizeof(c))) get(&f->p, &a, sizeof(a));
}

void film_close(struct film *f) {
    if (f) end(&f->p);
    free(f);
}

struct fsound *fsound_open(const char *path, struct film_info *i, char *err, int en) {
    struct fsound *f = calloc(1, sizeof(*f));
    if (!hello(&f->p, "sound", path, false, i, err, en)) return free(f), NULL;
    return f;
}

int fsound_read(struct fsound *f, i16 *out, int n) {
    struct film_cmd c = { .op = 'R', .a = MIN(n, 8192) };
    struct film_ack a;
    if (!put(&f->p, &c, sizeof(c)) || !get(&f->p, &a, sizeof(a)) || a.ok < 0 || a.ok > c.a ||
        !get(&f->p, out, (size_t)a.ok * 4))
        return 0;
    return a.ok;
}

void fsound_seek(struct fsound *f, double t) {
    struct film_cmd c = { .op = 'S', .t = t };
    struct film_ack a;
    if (put(&f->p, &c, sizeof(c))) get(&f->p, &a, sizeof(a));
}

void fsound_close(struct fsound *f) {
    if (f) end(&f->p);
    free(f);
}

// ---- writing
// ------------------------------------------------------------------------------------------------------------------
struct filmout *filmout_open(const struct film_out *o, char *err, int en) {
    struct filmout *f = calloc(1, sizeof(*f));
    struct film_ack a;
    f->o = *o;
    if (!film_there()) return snprintf(err, en, "The part of VectraOS that writes films is missing."), free(f), NULL;
    if (!begin(&f->p, "write", NULL, true)) return snprintf(err, en, "%s", strerror(errno)), free(f), NULL;
    if (!put(&f->p, o, sizeof(*o)) || !get(&f->p, &a, sizeof(a)) || !a.ok) {
        snprintf(err, en, "%s", f->p.dead ? "The program that writes films has stopped." : a.err);
        end(&f->p), unlink(o->path), free(f);
        return NULL;
    }
    if (!o->w || room(&f->p, (size_t)o->w * o->h * 8)) return f;
    snprintf(err, en, "There is not enough memory.");
    end(&f->p), unlink(o->path), free(f);
    return NULL;
}

static bool answered(struct filmout *f) {  // to the picture before
    struct film_ack a;
    if (!f->waits) return !*f->err && !f->p.dead;
    f->waits = false;
    if (!get(&f->p, &a, sizeof(a)))
        return snprintf(f->err, sizeof(f->err), "The program that writes films has stopped."), false;
    if (!a.ok) snprintf(f->err, sizeof(f->err), "%s", *a.err ? a.err : "The film cannot be written.");
    return a.ok;
}

int filmout_picture(struct filmout *f, const struct image *m) {  // while it packs one, the next can be painted
    size_t n = (size_t)f->o.w * f->o.h * 4;
    if (m->w != f->o.w || m->h != f->o.h) return -1;
    memcpy(f->p.map + n * f->at, m->px, n);
    if (!answered(f)) return -1;
    struct film_cmd c = { .op = 'F', .c = n * f->at };
    if (!put(&f->p, &c, sizeof(c))) return -1;
    f->at ^= 1, f->waits = true;
    return 0;
}

int filmout_sound(struct filmout *f, const i16 *pcm, int n) {
    while (n > 0) {
        struct film_cmd c = { .op = 'A', .a = MIN(n, 8192) };
        if (!answered(f) || !put(&f->p, &c, sizeof(c)) || !put(&f->p, pcm, (size_t)c.a * 4)) return -1;
        pcm += c.a * 2, n -= c.a;
    }
    return 0;
}

int filmout_close(struct filmout *f, bool keep, char *err, int en) {
    bool ok = keep && answered(f);
    if (ok) {
        struct film_cmd c = { .op = 'E' };
        struct film_ack a = { 0 };
        ok = put(&f->p, &c, sizeof(c)) && get(&f->p, &a, sizeof(a)) && a.ok;
        if (!ok)
            snprintf(f->err, sizeof(f->err), "%s",
                f->p.dead || !*a.err ? "The program that writes films has stopped." : a.err);
    }
    if (!ok && err) snprintf(err, en, "%s", *f->err ? f->err : "Stopped");
    end(&f->p);
    if (!ok) unlink(f->o.path);
    free(f);
    return ok ? 0 : -1;
}
