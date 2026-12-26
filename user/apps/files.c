// SPDX-License-Identifier: GPL-3.0-or-later
// Files: the file manager.
#include "apps.h"
#include "proto.h"
#include <grp.h>

struct ent {
    char *name;
    bool dir, link, sel;
    off_t size;
    time_t mtime;
    mode_t mode;
};

static struct win *win;
static struct ui *U;
static char dir[PATH_MAX], hist[40][PATH_MAX];
static int nh, hp;
static struct ent *E;
static int n, cur = -1, anchor, *view, nview;
static time_t dir_m;
static long dir_mn;
static struct scroll sc, ss;
static int list_view, sort_by, sort_desc;
static char find[128], error[200], edit_path[PATH_MAX];
static bool editing, finding;
static bool in_trash(void) { return strstr(dir, "/.local/share/Trash/files") != NULL; }

static const char *full(const char *name) {
    static char b[4][PATH_MAX];
    static int k;
    char *o = b[k++ & 3];
    if (*name == '/') snprintf(o, PATH_MAX, "%s", name);
    else snprintf(o, PATH_MAX, "%s%s%s", dir, strcmp(dir, "/") ? "/" : "", name);
    return o;
}

// ---- reading a folder ---------------------------------------------------------------------------
static int cmp(const void *a, const void *b) {
    const struct ent *x = &E[*(const int *)a], *y = &E[*(const int *)b];
    if (x->dir != y->dir) return y->dir - x->dir;
    int r = 0;
    if (sort_by == 1) r = (x->size > y->size) - (x->size < y->size);
    else if (sort_by == 2) r = (x->mtime > y->mtime) - (x->mtime < y->mtime);
    else if (sort_by == 3) r = strcasecmp(file_ext(x->name), file_ext(y->name));
    if (!r) {
        r = strverscmp(x->name, y->name);
        int c = strcasecmp(x->name, y->name);
        if (c && !isdigit((u8)*x->name)) r = c;
        if (!sort_by && sort_desc) return -r;
        return r;
    }
    return sort_desc ? -r : r;
}

static void make_view(void) {
    free(view);
    view = malloc(MAX(n, 1) * sizeof(int));
    nview = 0;
    for (int i = 0; i < n; i++) {
        if (!P.show_hidden && *E[i].name == '.' && !strchr(E[i].name, '/')) {
            E[i].sel = false;
            continue;
        }
        if (*find && !finding && !strcasestr(base_name(E[i].name), find)) {
            E[i].sel = false;
            continue;
        }
        view[nview++] = i;
    }
    qsort(view, nview, sizeof(int), cmp);
    cur = MIN(cur, nview - 1);  // the list may be shorter now
    anchor = CLAMP(anchor, 0, MAX(nview - 1, 0));
}

static int loads;  // how often the list was made anew

// Others change the folder as well. The kernel tells about it; without that the time of the folder is looked at.
static int eye = -1;
static bool news;
static double look, pause_ = 0.15;  // a large folder is not read over and over while somebody fills it

static void eye_moves(int fd, void *data) {
    (void)data;
    if (folder_news(fd)) news = true;
    if (win) win_redraw(win);
}

static void eye_on(const char *path) {
    static char at[PATH_MAX];
    if (eye >= 0 && !strcmp(at, path)) return;
    if (eye >= 0) {
        app_watch(eye, NULL, NULL);
        close(eye);
    }
    snprintf(at, sizeof(at), "%s", path);
    if ((eye = folder_eye(-1, path)) >= 0) app_watch(eye, eye_moves, NULL);
}

static void drop_list(void) {
    loads++;
    for (int i = 0; i < n; i++) free(E[i].name);
    free(E);
    E = NULL;
    n = 0;
}

static void add(const char *name, const struct stat *l, const char *path) {
    static int cap;
    if (!E) cap = 0;
    if (n == cap) E = realloc(E, (cap = cap * 2 + 64) * sizeof(*E));
    struct stat s = *l;
    bool link = S_ISLNK(l->st_mode);
    if (link && stat(path, &s)) s = *l;
    E[n++] = (struct ent){ strdup(name), S_ISDIR(s.st_mode), link, false, s.st_size, l->st_mtime, s.st_mode };
}

static void load(bool keep) {
    char *was = NULL;
    size_t wl = 0;
    int nsel = 0;
    if (keep) {
        for (int i = 0; i < n; i++)
            if (E[i].sel) wl += strlen(E[i].name) + 1;
        was = malloc(wl + 1);
        char *p = was;
        for (int i = 0; i < n; i++)
            if (E[i].sel) {
                strcpy(p, E[i].name);
                p += strlen(p) + 1;
                nsel++;
            }
    }
    char cn[256] = "";
    if (keep && cur >= 0 && cur < nview) snprintf(cn, sizeof(cn), "%s", E[view[cur]].name);
    drop_list();
    *error = 0;
    eye_on(dir);  // before reading: nothing that happens from now on is missed
    news = false;
    double t = now_s();
    struct stat s;
    if (!stat(dir, &s)) {
        dir_m = s.st_mtime;
        dir_mn = s.st_mtim.tv_nsec;
    }
    DIR *d = opendir(dir);
    if (!d)
        snprintf(error, sizeof(error), "%s",
            errno == EACCES       ? "You are not allowed to look into this folder."
                : errno == ENOENT ? "This folder does not exist any more."
                                  : strerror(errno));
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        struct stat l;
        if (fstatat(dirfd(d), e->d_name, &l, AT_SYMLINK_NOFOLLOW)) continue;
        add(e->d_name, &l, full(e->d_name));
    }
    if (d) closedir(d);
    if (nsel) {
        char *p = was;
        for (int k = 0; k < nsel; k++, p += strlen(p) + 1)
            for (int i = 0; i < n; i++)
                if (!strcmp(E[i].name, p)) {
                    E[i].sel = true;
                    break;
                }
    }
    free(was);
    make_view();
    pause_ = clampf(5 * (now_s() - t), 0.15, 3);
    cur = -1;
    if (*cn)
        for (int i = 0; i < nview; i++)
            if (!strcmp(E[view[i]].name, cn)) cur = i;
    if (win) win_redraw(win);
}

static void go(const char *p, bool remember) {
    char a[PATH_MAX];
    if (!realpath(p, a)) snprintf(a, sizeof(a), "%s", p);
    snprintf(dir, sizeof(dir), "%s", a);
    if (remember) {
        if (hp < nh - 1) nh = hp + 1;
        if (nh == LEN(hist)) {
            memmove(hist[0], hist[1], sizeof(hist) - sizeof(hist[0]));
            nh--;
        }
        snprintf(hist[nh], PATH_MAX, "%s", dir);
        hp = nh++;
    }
    *find = 0;
    finding = editing = false;
    sc = (struct scroll){ 0 };
    load(false);
    if (win) win_title(win, sfmt("%s", !strcmp(dir, "/") ? "Computer" : in_trash() ? "Trash" : base_name(dir)));
}

static void reveal(const char *name) {
    for (int i = 0; i < nview; i++) {
        bool on = !strcmp(E[view[i]].name, name);
        E[view[i]].sel = on;
        if (on) cur = i;
    }
}

static int nsel(void) {
    int k = 0;
    for (int i = 0; i < nview; i++) k += E[view[i]].sel;
    return k;
}

static void none(void) {
    for (int i = 0; i < n; i++) E[i].sel = false;
}

// ---- search in all folders below ----------------------------------------------------------------
static struct task search;

static struct hit {
    char *p;
    struct stat s;
} *H;

static volatile int nH;
static char search_for[128], search_in[PATH_MAX];

static void walk(const char *p, int depth, struct task *t) {
    DIR *d = opendir(p);
    struct dirent *e;
    while (d && !t->stop && nH < 2000 && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || (*e->d_name == '.' && !P.show_hidden)) continue;
        char a[PATH_MAX];
        if (snprintf(a, sizeof(a), "%s/%s", strcmp(p, "/") ? p : "", e->d_name) >= (int)sizeof(a)) continue;
        struct stat s;
        if (lstat(a, &s)) continue;
        if (strcasestr(e->d_name, search_for)) {
            H[nH].p = strdup(a);
            H[nH].s = s;
            nH++;
            task_wake(t);
        }
        if (S_ISDIR(s.st_mode) && depth < 24 && strcmp(a, "/proc") && strcmp(a, "/dev")) walk(a, depth + 1, t);
    }
    if (d) closedir(d);
}

static void search_work(struct task *t) { walk(search_in, 0, t); }

static void search_done(struct task *t) {
    (void)t;
    if (!finding || strcmp(search_in, dir)) {
        for (int i = 0; i < nH; i++) free(H[i].p);
        nH = 0;
        return;
    }
    drop_list();
    for (int i = 0; i < nH; i++) {
        add(H[i].p, &H[i].s, H[i].p);
        free(H[i].p);
    }
    nH = 0;
    make_view();
}

static void search_start(void) {
    if (search.state) {
        search.stop = true;
        return;
    }
    if (!H) H = malloc(2000 * sizeof(*H));
    finding = true;
    nH = 0;
    snprintf(search_for, sizeof(search_for), "%s", find);
    snprintf(search_in, sizeof(search_in), "%s", dir);
    task_start(&search, search_work, search_done, NULL);
}

// ---- small pictures -----------------------------------------------------------------------------

// ---- jobs: copy, move, delete, pack -------------------------------------------------------------
enum { J_COPY = 1, J_MOVE, J_TRASH, J_DELETE, J_PACK, J_UNPACK, J_RESTORE };

static struct {
    int op, n, replace;
    char **src, dst[PATH_MAX], out[PATH_MAX], err[256];
} job;

static struct task work;
static int ask_conflict;

static void job_free(void) {
    for (int i = 0; i < job.n; i++) free(job.src[i]);
    free(job.src);
    job.src = NULL;
    job.n = 0;
}

static const char *note_of(const char *trashed) {  // the file that remembers where something in the trash comes from
    const char *k = strstr(trashed, "/Trash/files/");
    return k ? sfmt("%.*s/Trash/info/%s.trashinfo", (int)(k - trashed), trashed, base_name(trashed)) : NULL;
}

static void job_work(struct task *t) {
    for (int i = 0; i < job.n && !t->stop; i++) {
        const char *s = job.src[i];
        char to[PATH_MAX];
        int r = 0;
        errno = 0;
        snprintf(t->note, sizeof(t->note), "%s", base_name(s));
        if (job.op == J_COPY || job.op == J_MOVE) {
            snprintf(to, sizeof(to), "%s/%s", strcmp(job.dst, "/") ? job.dst : "", base_name(s));
            if (!strcmp(to, s) && job.op == J_MOVE) continue;
            struct stat x;
            if (!lstat(to, &x) && job.replace && strcmp(to, s)) r = replace_file(s, to, t, job.op == J_COPY);
            else {
                snprintf(to, sizeof(to), "%s", free_name(job.dst, base_name(s)));
                r = job.op == J_COPY ? copy_file(s, to, t) : move_file(s, to, t);
            }
            char note[PATH_MAX];
            if (!r && job.op == J_MOVE && note_of(s)) {
                snprintf(note, sizeof(note), "%s", note_of(s));
                unlink(note);
            }
            snprintf(job.out, sizeof(job.out), "%s", base_name(to));
        } else if (job.op == J_TRASH) r = trash_file(s);
        else if (job.op == J_DELETE) {
            char note[PATH_MAX] = "";
            if (note_of(s)) snprintf(note, sizeof(note), "%s", note_of(s));
            if (!(r = remove_tree(s)) && *note) unlink(note);
        } else if (job.op == J_RESTORE) {
            char inf[PATH_MAX], *txt;
            snprintf(inf, sizeof(inf), "%s", note_of(s) ? note_of(s) : "");
            txt = read_file(inf, NULL);
            char *p = txt ? strstr(txt, "Path=") : NULL;
            if (!p) snprintf(to, sizeof(to), "%s/%s", home_dir(), base_name(s));
            else snprintf(to, sizeof(to), "%.*s", (int)strcspn(p + 5, "\n"), p + 5);
            free(txt);
            char par[PATH_MAX];
            snprintf(par, sizeof(par), "%s", to);
            char *sl = strrchr(par, '/');
            if (sl) *sl = 0;
            mkdirs(par);
            if (!access(to, F_OK)) snprintf(to, sizeof(to), "%s", free_name(par, base_name(to)));
            r = move_file(s, to, NULL);
            if (!r) unlink(inf);
        }
        if (r) {
            snprintf(job.err, sizeof(job.err), "“%s”: %s", base_name(s),
                r == -2               ? "it lies in the folder that it would replace"
                    : errno == EINVAL ? "a folder cannot be put into itself"
                    : errno           ? strerror(errno)
                                      : "did not work");
            if (errno == ECANCELED || errno == ENOSPC) break;
        }
        if (job.op > J_MOVE) {
            t->progress = (float)(i + 1) / job.n;
            task_wake(t);
        }
    }
    if (job.op == J_PACK || job.op == J_UNPACK) {
        char **av = calloc(job.n + 8, sizeof(*av));
        int k = 0, st;
        if (job.op == J_PACK) {
            bool zip = !strcmp(file_ext(job.out), "zip");
            av[k++] = zip ? "zip" : "tar";
            av[k++] = zip ? "-qr" : "-czf";
            av[k++] = job.out;
            if (!zip) av[k++] = "--";  // names may begin with "-"; zip takes no options after the first name
            size_t l = strcmp(dir, "/") ? strlen(dir) + 1 : 1;
            for (int i = 0; i < job.n; i++) av[k++] = job.src[i] + l;  // from a search they may lie deeper
        } else {
            bool zip = ext_in(job.src[0], "zip");
            if (zip) {
                av[k++] = "unzip";
                av[k++] = "-qo";
                av[k++] = job.src[0];
                av[k++] = "-d";
                av[k++] = job.dst;
            } else {
                av[k++] = "tar";
                av[k++] = "-xf";
                av[k++] = job.src[0];
                av[k++] = "-C";
                av[k++] = job.dst;
            }
        }
        av[k] = NULL;
        pid_t c = fork();
        if (!c) {
            if (chdir(job.op == J_PACK ? dir : job.dst)) _exit(1);
            int z = open("/dev/null", O_RDWR);
            dup2(z, 0);
            dup2(z, 1);
            dup2(z, 2);
            execvp(av[0], av);
            _exit(127);
        }
        while (waitpid(c, &st, WNOHANG) == 0) {
            usleep(40000);
            task_wake(t);
            if (t->stop) kill(c, SIGTERM);
        }
        if (!WIFEXITED(st) || WEXITSTATUS(st))
            snprintf(job.err, sizeof(job.err), "The archive could not be %s.", job.op == J_PACK ? "written" : "opened");
        free(av);
    }
}

static void job_done(struct task *t) {
    (void)t;
    if (*job.err) {
        say(job.err, true);
        play_sound("error");
    } else if (job.op == J_TRASH || job.op == J_DELETE) play_sound("trash");
    char o[PATH_MAX];
    snprintf(o, sizeof(o), "%s", base_name(job.out));
    bool sel = job.op != J_TRASH && job.op != J_DELETE && job.op != J_RESTORE && *o && !finding;
    job_free();
    if (!finding) load(true);
    else search_start();  // some of what was found is somewhere else now
    if (sel) reveal(o);
}

static void job_run(void) {
    *job.err = 0;
    if (job.op != J_PACK && job.op != J_UNPACK) *job.out = 0;
    task_start(&work, job_work, job_done, NULL);
}

static bool job_new(int op) {
    if (work.state) {
        say("Please wait until the current task is finished.", true);
        return false;
    }
    job_free();
    job.op = op;
    job.replace = ask_conflict = 0;
    return true;
}

static void job_add(const char *p) {
    job.src = realloc(job.src, (job.n + 1) * sizeof(char *));
    job.src[job.n++] = strdup(p);
}

static bool job_sel(int op) {
    if (!nsel() || !job_new(op)) return false;
    for (int i = 0; i < nview; i++)
        if (E[view[i]].sel) job_add(full(E[view[i]].name));
    return true;
}

static void job_to(const char *dst) {
    if (!realpath(dst, job.dst))
        snprintf(job.dst, sizeof(job.dst), "%s", dst);  // it may be a link to the folder they are in
    for (int i = 0; i < job.n; i++) {
        char to[PATH_MAX];
        snprintf(to, sizeof(to), "%s/%s", strcmp(job.dst, "/") ? job.dst : "", base_name(job.src[i]));
        if (strcmp(to, job.src[i]) && !faccessat(AT_FDCWD, to, F_OK, AT_SYMLINK_NOFOLLOW)) {
            ask_conflict = 1;
            win_redraw(win);
            return;
        }
    }
    job_run();
}

#define CLIP CLIP_FILES

static void clip_sel(bool cut) {
    size_t l = 64;
    int k = nsel();
    if (!k) return;
    for (int i = 0; i < nview; i++)
        if (E[view[i]].sel) l += strlen(full(E[view[i]].name)) + 1;
    char *b = malloc(l);
    int o = sprintf(b, CLIP "%s", cut ? "cut" : "copy");
    for (int i = 0; i < nview; i++)
        if (E[view[i]].sel) o += sprintf(b + o, "\n%s", full(E[view[i]].name));
    clipboard_set(b, o);
    free(b);
    say(sfmt("%d %s %s", k, k == 1 ? "item" : "items", cut ? "ready to be moved" : "copied"), false);
}

static void paste(void) {
    const char *c = clipboard_get();
    if (strncmp(c, CLIP, strlen(CLIP))) {
        say("There are no files on the clipboard.", true);
        return;
    }
    bool cut = !strncmp(c + strlen(CLIP), "cut", 3);
    if (!job_new(cut ? J_MOVE : J_COPY)) return;
    char *b = strdup(c), *s;
    strtok_r(b, "\n", &s);
    for (char *p; (p = strtok_r(NULL, "\n", &s));) job_add(p);
    free(b);
    if (cut) clipboard_set("", 0);
    job_to(dir);
}

// ---- actions ------------------------------------------------------------------------------------
// dlg: 1 rename, 2 new folder, 3 new file, 4 delete for good, 5 properties, 6 open with, 7 pack, 8 empty the trash
static int dlg;
static char name[256], old[256];

static struct {
    char path[PATH_MAX];
    struct stat s;
    u64 bytes;
    int files;
    volatile bool ready;
} prop;

static struct task ptask;
static int perm[9];

static void psize(const char *p, int d) {
    struct stat s;
    if (lstat(p, &s) || d > 60 || ptask.stop) return;
    if (!S_ISDIR(s.st_mode)) {
        prop.bytes += s.st_size;
        prop.files++;
        return;
    }
    DIR *q = opendir(p);
    struct dirent *e;
    while (q && (e = readdir(q))) {
        char a[PATH_MAX];
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..") &&
            snprintf(a, sizeof(a), "%s/%s", p, e->d_name) < (int)sizeof(a))
            psize(a, d + 1);
    }
    if (q) closedir(q);
    task_wake(&ptask);
}

static void prop_work(struct task *t) {
    prop.bytes = prop.files = 0;
    psize(prop.path, 0);
    prop.ready = !t->stop;
}

static void prop_done(struct task *t) {
    if (dlg == 5 && !prop.ready) task_start(t, prop_work, prop_done, NULL);  // another item was chosen meanwhile
}

static void act(int a) {  // everything a menu, button or key can start
    int k = nsel();
    struct ent *e = NULL;
    for (int i = 0; i < nview && !e; i++)
        if (E[view[i]].sel) e = &E[view[i]];
    switch (a) {
    case 'o':
        if (!e) break;
        if (in_trash()) {
            dlg = 5;
            act('i');
            break;
        }
        if (e->dir && k == 1) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%s", full(e->name));
            go(p, true);
            break;
        }
        for (int i = 0, m = 0; i < nview && m < 12; i++)
            if (E[view[i]].sel) {
                const char *p = full(E[view[i]].name);
                if (E[view[i]].dir) launch(sfmt("files %s", shell_quote(p)));
                else {
                    if (E[view[i]].mode & 0111 && !*file_ext(p)) launch(sfmt("terminal -e %s", shell_quote(p)));
                    else open_file(p);
                }
                m++;
            }
        break;
    case 'w':
        if (e && e->dir) launch(sfmt("files %s", shell_quote(full(e->name))));
        else launch(sfmt("files %s", shell_quote(dir)));
        break;
    case 'c': clip_sel(false); break;
    case 'x': clip_sel(true); break;
    case 'v': paste(); break;
    case 'd':
        if (!k) break;
        if (in_trash() || !strncmp(dir, "/run/media/", 11)) dlg = 4;
        else if (job_sel(J_TRASH)) job_run();
        break;
    case 'D':
        if (k) dlg = 4;
        break;
    case 'r':
        if (e && k == 1) {
            dlg = 1;
            snprintf(name, sizeof(name), "%s", base_name(e->name));
            snprintf(old, sizeof(old), "%s", e->name);
        }
        break;
    case 'n':
        dlg = 2;
        snprintf(name, sizeof(name), "New folder");
        break;
    case 'f':
        dlg = 3;
        snprintf(name, sizeof(name), "New text.txt");
        break;
    case 'i':
        snprintf(prop.path, PATH_MAX, "%s", e ? full(e->name) : dir);
        if (stat(prop.path, &prop.s) && lstat(prop.path, &prop.s)) break;
        prop.bytes = prop.files = 0;
        prop.ready = false;
        dlg = 5;
        for (int i = 0; i < 9; i++) perm[i] = prop.s.st_mode >> (8 - i) & 1;
        if (ptask.state) ptask.stop = true;
        else task_start(&ptask, prop_work, prop_done, NULL);
        break;
    case 'a':
        none();
        for (int i = 0; i < nview; i++) E[view[i]].sel = true;
        break;
    case 'O':
        if (e && !e->dir) {
            dlg = 6;
            snprintf(old, sizeof(old), "%s", e->name);
        }
        break;
    case 'z':
        if (e) {
            dlg = 7;
            char b[200];
            snprintf(b, sizeof(b), "%s", k == 1 ? base_name(e->name) : base_name(dir));
            char *q = strrchr(b, '.');
            if (q && q != b && !e->dir) *q = 0;
            snprintf(name, sizeof(name), "%s.zip", b);
        }
        break;
    case 'u':
        if (e && job_sel(J_UNPACK)) {
            char b[256];
            snprintf(b, sizeof(b), "%s", base_name(e->name));
            char *q = strstr(b, ".tar");
            if (!q) q = strrchr(b, '.');
            if (q && q != b) *q = 0;
            snprintf(job.dst, sizeof(job.dst), "%s", free_name(dir, b));
            snprintf(job.out, sizeof(job.out), "%s", job.dst);
            mkdir(job.dst, 0755);
            job_run();
        }
        break;
    case 't': launch(sfmt("terminal %s", shell_quote(e && e->dir ? full(e->name) : dir))); break;
    case 'R':
        if (job_sel(J_RESTORE)) job_run();
        break;
    case 'E': dlg = 8; break;
    case 'W':
        if (e) {
            snprintf(P.wallpaper, sizeof(P.wallpaper), "%s", full(e->name));
            prefs_save();
            say("This picture is the new wallpaper.", false);
        }
        break;
    case 'l':
        clipboard_set(e ? full(e->name) : dir, -1);
        say("The path is on the clipboard.", false);
        break;
    }
    win_redraw(win);
}

static void dialogs(struct ui *u) {
    if (dlg == 1 || dlg == 2 || dlg == 3) {
        static const char *T_[] = { "", "Rename", "New folder", "New file" },
                          *Y_[] = { "", "Rename", "Create", "Create" };
        int k = ask_text(u, T_[dlg], "Name", name, sizeof(name), Y_[dlg]);
        if (k == 1) {
            char to[PATH_MAX], par[PATH_MAX];
            snprintf(par, sizeof(par), "%s", full(dlg == 1 ? old : "x"));
            char *q = strrchr(par, '/');
            if (q) *q = 0;
            snprintf(to, sizeof(to), "%s/%s", par, name);
            int r = 0;
            if (!*name || strchr(name, '/')) {
                say("A name cannot be empty or contain a slash.", true);
                return;
            }
            struct stat s;
            if (!lstat(to, &s) && !(dlg == 1 && !strcmp(base_name(old), name))) {
                say("This name is already taken.", true);
                return;
            }
            if (dlg == 1) r = rename(full(old), to);
            else if (dlg == 2) r = mkdir(to, 0755);
            else {
                int f = open(to, O_CREAT | O_EXCL | O_WRONLY, 0644);
                r = f < 0 ? -1 : close(f);
            }
            if (r)
                say(errno == EACCES || errno == EPERM ? "You are not allowed to change this folder." : strerror(errno),
                    true);
            dlg = 0;
            load(false);
            none();
            reveal(name);
        } else if (k) dlg = 0;
    } else if (dlg == 4) {
        int c = nsel(),
            k = confirm(u, "Delete for good?",
                c == 1 ? "This item cannot be brought back afterwards."
                       : sfmt("%d items cannot be brought back afterwards.", c),
                "Delete", "Keep", B_DANGER);
        if (k) dlg = 0;
        if (k == 1 && job_sel(J_DELETE)) job_run();
    } else if (dlg == 8) {
        int k =
            confirm(u, "Empty the trash?", "Everything in the trash is deleted for good.", "Empty", "Keep", B_DANGER);
        if (k) dlg = 0;
        if (k == 1) {
            act('a');
            if (job_sel(J_DELETE)) job_run();
        }
    } else if (dlg == 7) {
        struct rect r = modal(u, 420, 214, "Compress");
        bool ok = textbox(u, cut_top(&r, 34), name, sizeof(name), "Name of the archive", E_FOCUS) == 2;
        cut_top(&r, 12);
        int z = strcmp(file_ext(name), "zip") != 0;
        if (segmented(u, cut_top(&r, 32), "zip|tar.gz", &z)) {
            char *q = strstr(name, ".tar.gz");
            if (!q) q = strrchr(name, '.');
            if (!q) q = name + strlen(name);
            snprintf(q, sizeof(name) - (q - name), z ? ".tar.gz" : ".zip");
            u->tb.id = 0;
        }
        struct rect b = cut_bottom(&r, 34);
        ok |= button(u, cut_right(&b, 110), "Compress", B_PRIMARY);
        if (ok && *name && !strchr(name, '/')) {
            dlg = 0;
            u->again = true;
            if (job_sel(J_PACK)) {
                snprintf(job.out, sizeof(job.out), "%s", free_name(dir, name));
                job_run();
            }
        }
        cut_right(&b, 10);
        if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) dlg = 0;
        modal_end(u);
    } else if (dlg == 6) {
        static struct scroll as;
        struct rect r = modal(u, 380, 430, "Open with"), b = cut_bottom(&r, 34);
        cut_bottom(&r, 10);
        static const char *const CAN[] = { "editor", "writer", "sheets", "slides", "notes", "images", "video", "music",
            "paint", "browser", "archiver", "terminal", "calendar" };
        struct rect c = scroll_begin(u, r, &as);
        for (int i = 0; i < LEN(CAN); i++) {
            const struct app *a = app_find(CAN[i]);
            struct rect w = R(c.x, c.y + i * 44, c.w - 12, 42);
            if (list_row(u, w, a, false) & H_CLICK) {
                launch(sfmt("%s %s%s", a->id, strcmp(a->id, "terminal") ? "" : "-e ", shell_quote(full(old))));
                dlg = 0;
                u->again = true;
            }
            app_icon(u->c, a->id, R(w.x + 8, w.y + 6, 30, 30));
            text_in(u->c, R(w.x + 48, w.y, w.w - 50, 42), A_LEFT, F_MED, T.fs, a->name, T.text);
        }
        scroll_end(u, r, &as, LEN(CAN) * 44);
        if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) dlg = 0;
        modal_end(u);
    } else if (dlg == 5) {
        struct rect r = modal(u, 440, 420, NULL), h = cut_top(&r, 60);
        bool d = S_ISDIR(prop.s.st_mode);
        file_icon(u->c, prop.path, d, R(h.x, h.y, 48, 48));
        text_in(u->c, R(h.x + 62, h.y + 2, h.w - 62, 24), A_LEFT, F_BOLD, T.fs + 2, base_name(prop.path), T.text);
        const char *x = file_ext(prop.path);
        char kind[80];
        snprintf(kind, sizeof(kind), d ? "Folder" : *x ? "%s file" : "File", x);
        for (char *q = kind; *q && *q != ' ' && !d && *x; q++) *q = toupper(*q);
        text_in(u->c, R(h.x + 62, h.y + 26, h.w - 62, 20), A_LEFT, F_REG, T.fs, kind, T.dim);
        struct passwd *pw = getpwuid(prop.s.st_uid);
        struct group *gr = getgrgid(prop.s.st_gid);
        char own_[80];
        snprintf(own_, sizeof(own_), "%s, group %s", pw ? pw->pw_name : sfmt("%d", prop.s.st_uid),
            gr ? gr->gr_name : sfmt("%d", prop.s.st_gid));
        char where[PATH_MAX];
        snprintf(where, sizeof(where), "%s", prop.path);
        char *sl = strrchr(where, '/');
        if (sl) sl[sl == where] = 0;
        const char *L[][2] = { { "Location", where },
            { "Size",
                sfmt(d ? "%s in %d files%s" : "%s", size_str(d ? prop.bytes : (u64)prop.s.st_size), prop.files,
                    prop.ready ? "" : "…") },
            { "Changed", when_str(prop.s.st_mtime) }, { "Owner", own_ } };
        for (int i = 0; i < 4; i++) {
            struct rect w = cut_top(&r, 26);
            text_in(u->c, cut_left(&w, 96), A_LEFT, F_REG, T.fs, L[i][0], T.dim);
            text_in(u->c, w, A_LEFT, F_REG, T.fs, L[i][1], T.text);
        }
        cut_top(&r, 10);
        text_in(u->c, cut_top(&r, 26), A_LEFT, F_BOLD, T.fs, "Who may do what", T.text);
        static const char *W[] = { "Owner", "Group", "Others" }, *Q[] = { "Read", "Change", "Run" };
        bool ch = false;
        for (int i = 0; i < 3; i++) {
            struct rect w = cut_top(&r, 30);
            text_in(u->c, cut_left(&w, 96), A_LEFT, F_REG, T.fs, W[i], T.dim);
            for (int k = 0; k < 3; k++) ch |= checkbox(u, cut_left(&w, 100), Q[k], &perm[i * 3 + k]);
        }
        if (ch) {
            mode_t m = 0;
            for (int i = 0; i < 9; i++) m |= perm[i] << (8 - i);
            if (chmod(prop.path, m)) say("Only the owner can change this.", true);
            stat(prop.path, &prop.s);
            for (int i = 0; i < 9; i++) perm[i] = prop.s.st_mode >> (8 - i) & 1;
            load(true);
        }
        struct rect b = cut_bottom(&r, 34);
        if (button(u, cut_right(&b, 90), "Close", B_PRIMARY) || ui_key(u, 0, KEY_ESC)) {
            dlg = 0;
            ptask.stop = true;
        }
        modal_end(u);
    }
    if (ask_conflict) {
        struct rect r = modal(u, 460, 172, "Some names are already taken");
        text_wrap(u->c, cut_top(&r, 50), 0, F_REG, T.fs,
            "Files with the same names are already in this folder. Replace them, or keep both under different names?",
            T.dim);
        struct rect b = cut_bottom(&r, 34);
        int k = 0;
        if (button(u, cut_right(&b, 100), "Keep both", B_PRIMARY)) k = 1;
        cut_right(&b, 10);
        if (button(u, cut_right(&b, 90), "Replace", B_DANGER)) k = 2;
        cut_right(&b, 10);
        if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) k = 3;
        modal_end(u);
        if (k) {
            ask_conflict = 0;
            job.replace = k == 2;
            if (k < 3) job_run();
            u->again = true;
        }
    }
}

// ---- side bar -----------------------------------------------------------------------------------
static struct vx_blkinfo *disks;
static int ndisks;
static double disks_t;
static const char *drag_to;
static char drag_buf[PATH_MAX];
static bool dragging;

static bool place(struct rect *l, const char *ic, const char *label, const char *path, bool dev) {
    struct rect r = cut_top(l, 32);
    cut_top(l, 2);
    bool on = path && !strcmp(path, dir);
    int h = list_row(U, r, label, on);
    if (dragging && path && !dev && inside(r, U->mx, U->my)) {
        round_line(U->c, r, T.rad_s, 2, T.accent);
        snprintf(drag_buf, sizeof(drag_buf), "%s", path);
        drag_to = drag_buf;
    }
    icon(U->c, ic, R(r.x + 9, r.y + 7, 18, 18), on ? T.accent : T.dim);
    text_in(U->c, R(r.x + 36, r.y, r.w - 40, 32), A_LEFT, on ? F_MED : F_REG, T.fs, label, T.text);
    return h & H_CLICK;
}

static void plugged(int fd, void *a) {
    (void)a;
    struct vx_hotplug h;
    read(fd, &h, sizeof(h));
    disks_t = 0;
    all_dirty();
}

static bool locked_drive(const char *dev) {
    const char *n = !strncmp(dev, "/dev/", 5) ? dev + 5 : dev;
    struct vx_blkinfo *b = calloc(64, sizeof(*b));
    int c = vx_blklist(b, 64);
    bool r = false;
    for (int i = 0; i < c; i++) r |= !strcmp(b[i].name, n) && !strcmp(b[i].fstype, "veccrypt");
    free(b);
    return r;
}

static char want_mount[40];

static void mount_go(void) {
    char a[256];
    disks_t = 0;
    if (!vsys(a, sizeof(a), "mount", want_mount, NULL)) {
        if (*a == '/') go(a, true);
    } else if (strstr(a, "administrator")) admin_do("Opening a built-in drive needs administrator rights.", mount_go);
    else say(*a ? a : "This disk cannot be opened.", true);
}

static void mount_dev(const char *dev) {
    if (locked_drive(dev)) {
        launch(sfmt("disks --unlock %s", dev));
        return;
    }
    snprintf(want_mount, sizeof(want_mount), "%s", dev);
    mount_go();
}

static void sidebar(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    r = inset(r, 8);
    struct rect l = scroll_begin(u, r, &ss);
    float y0 = l.y;
    l.w -= 6;
    l.h = 1e6;
    static const char *PL[][3] = { { "home", "Home", "" }, { "display", "Desktop", "/Desktop" },
        { "file-text", "Documents", "/Documents" }, { "download", "Downloads", "/Downloads" },
        { "image", "Pictures", "/Pictures" }, { "music", "Music", "/Music" }, { "video", "Videos", "/Videos" } };
    for (int i = 0; i < LEN(PL); i++) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s%s", home_dir(), PL[i][2]);
        if (place(&l, PL[i][0], PL[i][1], p, false)) {
            mkdirs(p);
            go(p, true);
        }
    }
    {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/.local/share/Trash/files", home_dir());
        if (place(&l, "trash", "Trash", p, false)) {
            mkdirs(p);
            go(p, true);
        }
    }
    text_in(u->c, cut_top(&l, 30), A_LEFT, F_BOLD, T.fs - 2, "  COMPUTER", T.faint);
    if (place(&l, is_live() ? "memory" : "disk", is_live() ? "Live session" : "VectraOS", "/", false)) go("/", true);
    if (!disks) disks = calloc(64, sizeof(*disks));
    static int hot = -2;
    if (hot == -2 && (hot = headless ? -1 : open("/dev/hotplug", O_RDONLY | O_CLOEXEC)) >= 0)
        app_watch(hot, plugged, NULL);
    if (disks_t == 0) {
        disks_t = 1;
        ndisks = MAX(0, vx_blklist(disks, 64));
    }
    for (int i = 0; i < ndisks; i++) {
        struct vx_blkinfo *b = &disks[i];
        bool lock_ = !strcmp(b->fstype, "veccrypt"), opened = false;
        for (int k = 0; lock_ && k < ndisks; k++) opened |= !strcmp(disks[k].parent, b->name);
        if (!*b->fstype || opened || (lock_ && !b->removable) ||
            (!strncmp(b->name, "loop", 4) && strncmp(b->mountpoint, "/run/media/", 11)) || !strcmp(b->name, "system") ||
            !strcmp(b->mountpoint, "/") || !strncmp(b->mountpoint, "/system", 7) ||
            !strncmp(b->mountpoint, "/packs", 6) || !strcmp(b->mountpoint, "/boot"))
            continue;
        char nm[80];
        snprintf(nm, sizeof(nm), "%s", *b->label ? b->label : size_str(vx_bytes(b)));
        struct rect q = R(l.x, l.y, l.w, 32), ej = R(q.x + q.w - 30, q.y + 3, 26, 26);
        bool m = *b->mountpoint;
        if (m && icon_button(u, ej, "eject", "Eject", B_SMALL)) {
            char a[256];
            if (!strncmp(dir, b->mountpoint, strlen(b->mountpoint))) go(home_dir(), true);
            if (vsys(a, sizeof(a), "unmount", b->name, NULL)) say(*a ? a : "The disk is still in use.", true);
            else {
                say("You can take it out now.", false);
                play_sound("unplug");
            }
            disks_t = 0;
        }
        char lab[90];
        snprintf(lab, sizeof(lab), "%s", nm);
        static char keepl[64][90];
        snprintf(keepl[i], 90, "%s", lab);
        if (place(&l,
                lock_                                                          ? "lock"
                    : !strncmp(b->name, "loop", 4)                             ? "file"
                    : b->removable                                             ? "usb"
                    : !strncmp(b->name, "sr", 2) || !strncmp(b->name, "cd", 2) ? "record"
                                                                               : "disk",
                keepl[i], m ? b->mountpoint : NULL, true)) {
            if (m) go(b->mountpoint, true);
            else mount_dev(b->name);
        }
    }
    if (P.show_hidden && place(&l, "settings", "System files", "/system", false)) go("/system", true);
    scroll_end(u, r, &ss, l.y - y0);
}

// ---- the files ----------------------------------------------------------------------------------
static void name_two(struct canvas *c, struct rect r, const char *s, color col) {
    float w = text_w(F_REG, T.fs - 0.5f, s);
    if (w <= r.w) {
        text_in(c, R(r.x, r.y, r.w, 18), A_CENTER, F_REG, T.fs - 0.5f, s, col);
        return;
    }
    int k = text_fit(F_REG, T.fs - 0.5f, s, strlen(s), r.w), b = k;
    while (b > k / 2 && s[b - 1] != ' ' && s[b - 1] != '-' && s[b - 1] != '_') b--;
    if (b > k / 2) k = b;
    char a[256];
    snprintf(a, sizeof(a), "%.*s", k, s);
    text_in(c, R(r.x, r.y, r.w, 18), A_CENTER, F_REG, T.fs - 0.5f, a, col);
    text_in(c, R(r.x, r.y + 17, r.w, 18), A_CENTER, F_REG, T.fs - 0.5f, s + k, col);
}

static bool menu_new;  // opened in this frame: it belongs to what is selected now
static void open_menu(void) {
    menu_open(U, "files");
    menu_new = true;
}

static void click(struct ui *u, int i, int h) {
    struct ent *e = &E[view[i]];
    if (h & H_PRESS) {
        if (u->mods & M_CTRL) {
            e->sel = !e->sel;
            anchor = cur = i;
        } else if (u->mods & M_SHIFT && anchor < nview) {
            none();
            for (int k = MIN(anchor, i); k <= MAX(anchor, i); k++) E[view[k]].sel = true;
            cur = i;
        } else {
            if (!e->sel) {
                none();
                e->sel = true;
            }
            anchor = cur = i;
        }
        editing = false;
    } else if (h & H_CLICK && !dragging && !(u->mods & (M_CTRL | M_SHIFT)) && nsel() > 1) {
        none();
        e->sel = true;
    }
    if (h & H_DBL) {
        none();
        e->sel = true;
        act('o');
        return;  // the list may be another one now
    }
    if (h & H_RCLICK) {
        if (!e->sel) {
            none();
            e->sel = true;
        }
        cur = i;
        open_menu();
    }
}

static void body(struct ui *u, struct rect r) {
    pix_thumb_tick();
    static float bx, by;
    static bool band;
    static int press_at = -1;
    float per_w = 112, per_h = 116;
    int cols = MAX(1, (int)((r.w - 20) / per_w));
    per_w = (r.w - 20) / cols;
    int visible = 0;
    if (!list_view) {
        visible = (int)(r.h / per_h) * cols;
    } else visible = r.h / 34;
    if (*error) {
        empty_state(u, r, "warning", "This folder cannot be shown", error);
        return;
    }
    if (!nview) {
        if (search.state) spinner(u, center(r, 30, 30));
        else
            empty_state(u, r,
                in_trash()  ? "trash"
                    : *find ? "search"
                            : "folder-open",
                in_trash()  ? "The trash is empty"
                    : *find ? "Nothing found"
                            : "This folder is empty",
                *find && !finding ? "Press Enter to search in all folders below." : NULL);
    }
    if (list_view) {
        struct rect h = cut_top(&r, 30);
        fill(u->c, h, T.side);
        struct {
            const char *n;
            float w;
            int al, by;
        } C[] = { { "Name", 0, A_LEFT, 0 }, { "Size", 90, A_RIGHT, 1 }, { "Changed", 150, A_LEFT, 2 },
            { "Type", 80, A_LEFT, 3 } };
        float x = r.x + r.w - 18;
        for (int i = 3; i >= 0; i--) {
            float w = i ? C[i].w : x - r.x - 12;
            x -= w;
            struct rect q = R(x, h.y, w - 10, 30);
            if (ui_hit(u, 500 + i, q) & H_CLICK) {
                if (sort_by == C[i].by) sort_desc = !sort_desc;
                else {
                    sort_by = C[i].by;
                    sort_desc = 0;
                }
                make_view();
            }
            text_in(u->c, q, C[i].al, F_MED, T.fs - 1.5f, C[i].n, sort_by == C[i].by ? T.text : T.dim);
            if (sort_by == C[i].by)
                icon(u->c, sort_desc ? "chevron-down" : "chevron-up",
                    R(C[i].al ? q.x + q.w - text_w(F_MED, T.fs - 1.5f, C[i].n) - 16
                              : q.x + text_w(F_MED, T.fs - 1.5f, C[i].n) + 4,
                        q.y + 9, 12, 12),
                    T.dim);
        }
    }
    struct rect c = scroll_begin(u, r, &sc);
    int over = -1;
    drag_to = NULL;
    float content = list_view ? nview * 34 + 8 : ((nview + cols - 1) / cols) * per_h + 16;
    if (u->pressed && inside(r, u->mx, u->my)) press_at = -1;
    struct box bandb = { 0 };
    struct rect band_r = { 0 };
    if (band) {
        band_r = R(MIN(bx, u->mx), MIN(by + c.y, u->my), fabsf(u->mx - bx), fabsf(u->my - by - c.y));
        (void)bandb;
    }
    u64 bg = ui_id(u, "body", 1, 1);
    int bh = ui_hit(u, bg, R(r.x, r.y, r.w - 12, r.h));
    for (int i = 0; i < nview; i++) {
        struct ent *e = &E[view[i]];
        struct rect w = list_view ? R(c.x + 8, c.y + 4 + i * 34, c.w - 22, 33)
                                  : R(c.x + 8 + i % cols * per_w, c.y + 8 + i / cols * per_h, per_w - 6, per_h - 6);
        if (band) {
            bool hit =
                w.x < band_r.x + band_r.w && w.x + w.w > band_r.x && w.y < band_r.y + band_r.h && w.y + w.h > band_r.y;
            if (!(u->mods & M_CTRL)) e->sel = hit;
            else if (hit) e->sel = true;
        }
        if (w.y > r.y + r.h || w.y + w.h < r.y) continue;
        const char *p = full(e->name);
        int h = list_row(u, w, e->name, e->sel);
        if (h & H_PRESS) press_at = i;
        if (i == cur && !u->mx) round_line(u->c, w, T.rad_s, 1, alpha(T.accent, 0.6f));
        int was = loads;
        click(u, i, h);
        if (loads != was || nview <= i) {  // another folder: the list is not the one of this loop any more
            u->again = true;
            break;
        }
        if (dragging && e->dir && !e->sel && inside(w, u->mx, u->my)) {
            round_line(u->c, w, T.rad_s, 2, T.accent);
            snprintf(drag_buf, sizeof(drag_buf), "%s", p);
            drag_to = drag_buf;
            over = i;
        }
        struct image *th = e->dir ? NULL : pix_thumb(p, e->mtime, e->size);
        float a = *base_name(e->name) == '.' ? 0.55f : 1;
        if (list_view) {
            if (th)
                draw_image(u->c, th,
                    center(R(w.x + 6, w.y + 4, 30, 25), MIN(30, 25.0f * th->w / th->h), MIN(25, 30.0f * th->h / th->w)),
                    2, a);
            else file_icon(u->c, p, e->dir, R(w.x + 8, w.y + 4, 25, 25));
            float x = w.x + w.w;
            text_in(u->c, R(x - 80, w.y, 74, 33), A_LEFT, F_REG, T.fs - 1,
                e->dir                   ? "Folder"
                    : *file_ext(e->name) ? file_ext(e->name)
                                         : "File",
                T.dim);
            x -= 80;
            text_in(u->c, R(x - 150, w.y, 144, 33), A_LEFT, F_REG, T.fs - 1, when_str(e->mtime), T.dim);
            x -= 150;
            text_in(u->c, R(x - 90, w.y, 80, 33), A_RIGHT, F_REG, T.fs - 1, e->dir ? "" : size_str(e->size), T.dim);
            x -= 90;
            text_in(u->c, R(w.x + 44, w.y, x - w.x - 50, 33), A_LEFT, F_REG, T.fs,
                finding ? e->name + strlen(strcmp(dir, "/") ? dir : "") + 1 : e->name, alpha(T.text, a));
            if (e->link) icon(u->c, "link", R(w.x + 26, w.y + 19, 11, 11), T.accent);
        } else {
            struct rect ic = R(w.x, w.y + 8, w.w, 58);
            if (th) {
                float k = MIN(92.0f / th->w, 58.0f / th->h);
                struct rect q = center(ic, th->w * k, th->h * k);
                shadow(u->c, q, 4, 6, 2, 0x50000000);
                draw_image(u->c, th, q, 4, a);
            } else file_icon(u->c, p, e->dir, center(ic, 54, 54));
            if (e->link) {
                disc(u->c, w.x + w.w / 2 + 20, w.y + 56, 9, T.card);
                icon(u->c, "link", R(w.x + w.w / 2 + 13, w.y + 49, 14, 14), T.accent);
            }
            name_two(u->c, R(w.x + 4, w.y + 71, w.w - 8, 36), base_name(e->name), alpha(T.text, a));
        }
    }
    if (bh & H_PRESS) {
        if (!(u->mods & (M_CTRL | M_SHIFT))) none();
        band = true;
        bx = u->mx;
        by = u->my - c.y;
        editing = false;
    }
    if (band) {
        if (!u->down) band = false;
        else {
            fill(u->c, band_r, alpha(T.accent, 0.16f));
            round_line(u->c, band_r, 2, 1, T.accent);
            if (u->my > r.y + r.h - 12) {
                sc.to += 14;
                ui_wake(u, 0.02);
            } else if (u->my < r.y + 12) {
                sc.to -= 14;
                ui_wake(u, 0.02);
            }
        }
    }
    if (bh & H_RCLICK) {
        none();
        open_menu();
    }
    if (u->down && press_at >= 0 && !dragging && !band && hypotf(u->mx - u->press_x, u->my - u->press_y) > 8 && nsel())
        dragging = true;
    (void)over;
    scroll_end(u, r, &sc, content);
    // keys: arrows, first letters
    if (!u->was_typing && nview && u->key && !u->key_used && !u->pop.id && !dlg && !(u->mods & (M_ALT | M_SUPER))) {
        int o = cur, step = list_view ? 1 : cols;
        switch (u->key) {
        case KEY_DOWN: cur = cur < 0 ? 0 : MIN(cur + step, nview - 1); break;
        case KEY_UP: cur = cur < 0 ? 0 : MAX(cur - step, 0); break;
        case KEY_RIGHT:
            if (!list_view) cur = MIN(cur + 1, nview - 1);
            break;
        case KEY_LEFT:
            if (!list_view) cur = MAX(cur - 1, 0);
            break;
        case KEY_HOME: cur = 0; break;
        case KEY_END: cur = nview - 1; break;
        case KEY_PGDN: cur = MIN(cur + MAX(visible, 1), nview - 1); break;
        case KEY_PGUP: cur = MAX(cur - MAX(visible, 1), 0); break;
        }
        if (cur != o || (u->key >= KEY_HOME && u->key <= KEY_PGDN)) {
            u->key_used = true;
            if (!(u->mods & M_SHIFT)) {
                none();
                anchor = cur;
            } else {
                none();
                for (int k = MIN(anchor, cur); k <= MAX(anchor, cur); k++) E[view[k]].sel = true;
            }
            if (cur >= 0) {
                E[view[cur]].sel = true;
                float y = list_view ? cur * 34 : cur / cols * per_h, hh = list_view ? 40 : per_h + 10;
                if (y < sc.to) sc.to = y;
                if (y + hh > sc.to + r.h) sc.to = y + hh - r.h;
            }
            u->again = true;
        } else if (u->ch > 32 && !(u->mods & M_CTRL)) {
            static char pre[64];
            static double pt;
            if (u->t - pt > 0.9) *pre = 0;
            pt = u->t;
            int l = strlen(pre);
            if (l < 60) {
                l += utf8_put(pre + l, u->ch);
                pre[l] = 0;
            }
            for (int k = 0; k < nview; k++)
                if (!strncasecmp(E[view[k]].name, pre, l)) {
                    none();
                    cur = anchor = k;
                    E[view[k]].sel = true;
                    float y = list_view ? k * 34 : k / cols * per_h;
                    if (y < sc.to || y > sc.to + r.h - 60) sc.to = y;
                    break;
                }
            u->key_used = true;
            u->again = true;
        }
    }
}

static void crumbs(struct ui *u, struct rect r) {
    round_fill(u->c, r, T.rad_s, T.field);
    if (T.style != ST_FLAT) round_line(u->c, r, T.rad_s, 1, T.line);
    if (editing) {
        int k = textbox(u, r, edit_path, sizeof(edit_path), "/", E_FOCUS | E_PLAIN);
        if (k == 2) {
            struct stat s;
            if (!stat(edit_path, &s) && S_ISDIR(s.st_mode)) go(edit_path, true);
            else if (!stat(edit_path, &s)) open_file(edit_path);
            else say("There is no such folder.", true);
            editing = false;
        }
        if (ui_key(u, 0, KEY_ESC)) editing = false;
        return;
    }
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s", dir);
    const char *home = home_dir();
    struct {
        char name[160], path[PATH_MAX];
    } *c = calloc(40, sizeof(*c));
    int k = 0;
    char *rest = p;
    if (in_trash()) {
        snprintf(c[k].name, 160, "Trash");
        snprintf(c[k++].path, PATH_MAX, "%.*s", (int)(strstr(p, "/Trash/files") + 12 - p), p);
        rest = strstr(p, "/Trash/files") + 12;
    } else if (!strncmp(p, home, strlen(home)) && (p[strlen(home)] == '/' || !p[strlen(home)]) && strcmp(home, "/")) {
        snprintf(c[k].name, 160, "Home");
        snprintf(c[k++].path, PATH_MAX, "%s", home);
        rest = p + strlen(home);
    } else {
        snprintf(c[k].name, 160, "Computer");
        strcpy(c[k++].path, "/");
    }
    char *s, *base = strdup(k ? c[0].path : "");
    if (!strcmp(base, "/")) *base = 0;
    for (char *t = strtok_r(rest, "/", &s); t && k < 40; t = strtok_r(NULL, "/", &s)) {
        snprintf(c[k].name, 160, "%s", t);
        snprintf(c[k].path, PATH_MAX, "%s/%s", k ? strcmp(c[k - 1].path, "/") ? c[k - 1].path : "" : base, t);
        k++;
    }
    free(base);
    float tot = 0;
    int first = k;
    while (first > 0) {
        float w = text_w(F_MED, T.fs, c[first - 1].name) + 34;
        if (tot + w > r.w - 40 && first < k) break;
        tot += w;
        first--;
    }
    int hb = ui_hit(u, 611, r);
    float x = r.x + 6;
    const char *to = NULL;
    for (int i = first; i < k; i++) {
        float w = MIN(text_w(F_MED, T.fs, c[i].name) + 16, r.x + r.w - x - 10);
        struct rect q = R(x, r.y + 3, w, r.h - 6);
        int h = ui_hit(u, 620 + i, q);
        if (h & H_HOVER) round_fill(u->c, q, 6, T.hover);
        text_in(u->c, q, A_CENTER, i == k - 1 ? F_BOLD : F_REG, T.fs, c[i].name, i == k - 1 ? T.text : T.dim);
        if (h & H_CLICK && i < k - 1) to = c[i].path;
        if (dragging && inside(q, u->mx, u->my) && i < k - 1) {
            snprintf(drag_buf, sizeof(drag_buf), "%s", c[i].path);
            drag_to = drag_buf;
        }
        x += w;
        if (i < k - 1) {
            icon(u->c, "chevron-right", R(x + 1, r.y + r.h / 2 - 6, 12, 12), T.faint);
            x += 14;
        }
    }
    if (to) go(to, true);
    if (hb & H_CLICK) {
        editing = true;
        snprintf(edit_path, sizeof(edit_path), "%s", dir);
    }
    free(c);
}

static void frame(struct ui *u, void *d) {
    (void)d;
    U = u;
    struct stat st;
    if (!finding && !work.state && u->t - look > (news ? pause_ : 1)) {
        look = u->t;
        if (news || (!stat(dir, &st) && (st.st_mtime != dir_m || st.st_mtim.tv_nsec != dir_mn))) load(true);
    }
    if (!headless) ui_wake(u, news ? pause_ : 1.2);
    struct rect b, r = header_bar(u, 48, &b);
    cut_left(&b, 2);
    if (icon_button(u, center(cut_left(&b, 34), 32, 32), "arrow-left", "Back", hp > 0 ? 0 : B_OFF) ||
        ui_key(u, M_ALT, KEY_LEFT)) {
        if (hp > 0) go(hist[--hp], false);
    }
    if (icon_button(u, center(cut_left(&b, 34), 32, 32), "arrow-right", "Forward", hp < nh - 1 ? 0 : B_OFF) ||
        ui_key(u, M_ALT, KEY_RIGHT)) {
        if (hp < nh - 1) go(hist[++hp], false);
    }
    if (icon_button(u, center(cut_left(&b, 34), 32, 32), "arrow-up", "Parent folder", strcmp(dir, "/") ? 0 : B_OFF) ||
        ui_key(u, M_ALT, KEY_UP) || (!u->was_typing && !dlg && ui_key(u, 0, KEY_BACKSPACE))) {
        char p[PATH_MAX], was[256];
        snprintf(was, sizeof(was), "%s", base_name(dir));
        snprintf(p, sizeof(p), "%s", dir);
        char *q = strrchr(p, '/');
        if (q) q[q == p] = 0;
        go(p, true);
        reveal(was);
    }
    cut_left(&b, 6);
    if (icon_button(u, center(cut_right(&b, 34), 32, 32), "more", "More", 0)) {
        none();
        open_menu();
    }
    if (icon_button(u, center(cut_right(&b, 34), 32, 32), list_view ? "grid" : "list",
            list_view ? "Show as pictures" : "Show as a list", 0)) {
        list_view = !list_view;
        sc = (struct scroll){ 0 };
    }
    if (icon_button(u, center(cut_right(&b, 34), 32, 32), "folder-plus", "New folder (Ctrl+Shift+N)", 0)) act('n');
    cut_right(&b, 6);
    struct rect f = center(cut_right(&b, b.w > 420 ? 180 : 120), b.w > 420 ? 180 : 120, 32);
    cut_right(&b, 8);
    static bool focus_find;
    int k = textbox(u, f, find, sizeof(find), "Search", focus_find ? E_FOCUS : 0);
    focus_find = false;
    if (k == 1) {
        if (finding) {
            finding = false;
            search.stop = true;
            load(false);
        }
        make_view();
        cur = -1;
    }
    if (k == 2 && *find) search_start();
    if (*find && ui_key(u, 0, KEY_ESC)) {
        *find = 0;
        finding = false;
        search.stop = true;
        load(false);
        u->focus = 0;
    }
    crumbs(u, center(b, b.w, 32));
    fill(u->c, r, T.bg);
    struct rect side = cut_left(&r, u->w < 700 ? 150 : 190);
    sidebar(u, side);
    struct rect foot = cut_bottom(&r, 28);
    fill(u->c, foot, T.side);
    fill(u->c, R(foot.x, foot.y, foot.w, 1 / u->c->s), T.line);
    if (in_trash() && nview) {
        struct rect t = cut_top(&r, 46);
        fill(u->c, t, alpha(T.accent, 0.10f));
        t = inset2(t, 12, 7);
        if (button(u, cut_right(&t, 110), "Empty trash", B_DANGER)) act('E');
        cut_right(&t, 8);
        if (button(u, cut_right(&t, 90), "Restore", nsel() ? 0 : B_OFF)) act('R');
        caption(u, t, "Files stay here until the trash is emptied.", 0);
    }
    body(u, r);
    struct rect ft = inset2(foot, 12, 0);
    if (work.state) {
        if (icon_button(u, center(cut_right(&ft, 26), 22, 22), "close", "Stop", B_SMALL)) work.stop = true;
        cut_right(&ft, 8);
        progress(u, center(cut_right(&ft, 160), 160, 6), work.progress);
        cut_right(&ft, 10);
        static const char *V[] = { "", "Copying", "Moving", "Moving to the trash:", "Deleting", "Compressing",
            "Extracting", "Restoring" };
        text_in(u->c, ft, A_LEFT, F_REG, T.fs - 1, sfmt("%s %s", V[job.op], work.note), T.text);
        ui_wake(u, 0.1);
    } else {
        struct statvfs v;
        int s = nsel();
        off_t z = 0;
        for (int i = 0; i < nview; i++)
            if (E[view[i]].sel && !E[view[i]].dir) z += E[view[i]].size;
        if (s)
            text_in(u->c, ft, A_LEFT, F_REG, T.fs - 1,
                z ? sfmt("%d selected, %s", s, size_str(z)) : sfmt("%d selected", s), T.dim);
        else
            text_in(u->c, ft, A_LEFT, F_REG, T.fs - 1,
                sfmt("%d %s%s", nview, nview == 1 ? "item" : "items",
                    search.state                   ? ", still searching…"
                        : nview == 2000 && finding ? " (more were not listed)"
                                                   : ""),
                T.dim);
        if (!statvfs(dir, &v))
            text_in(
                u->c, ft, A_RIGHT, F_REG, T.fs - 1, sfmt("%s free", size_str((double)v.f_bavail * v.f_frsize)), T.dim);
    }
    if (!dlg && !ask_conflict && !u->was_typing && !u->pop.id) {
        static const struct {
            int m, k, a;
        } K[] = { { M_CTRL, 'C', 'c' }, { M_CTRL, 'X', 'x' }, { M_CTRL, 'V', 'v' }, { M_CTRL, 'A', 'a' },
            { 0, KEY_DELETE, 'd' }, { M_SHIFT, KEY_DELETE, 'D' }, { 0, KEY_F2, 'r' }, { 0, KEY_ENTER, 'o' },
            { M_CTRL | M_SHIFT, 'N', 'n' }, { M_CTRL, 'N', 'w' }, { M_CTRL, 'I', 'i' }, { M_ALT, KEY_ENTER, 'i' } };
        for (int i = 0; i < LEN(K); i++)
            if (ui_key(u, K[i].m, K[i].k)) act(K[i].a);
        if (ui_key(u, 0, KEY_F5)) load(true);
        if (ui_key(u, M_CTRL, 'H')) {
            P.show_hidden = !P.show_hidden;
            prefs_save();
            make_view();
        }
        if (ui_key(u, M_CTRL, 'L')) {
            editing = true;
            snprintf(edit_path, sizeof(edit_path), "%s", dir);
            u->again = true;
        }
        if (ui_key(u, 0, KEY_ESC)) none();
    }
    if (ui_key(u, M_CTRL, 'F')) {
        focus_find = true;
        u->again = true;
    }
    int s = nsel();
    struct ent *e = NULL;
    for (int i = 0; i < nview && !e; i++)
        if (E[view[i]].sel) e = &E[view[i]];
    bool arch = e && s == 1 && ext_in(e->name, "zip tar gz tgz"),
         pic = e && s == 1 && ext_in(e->name, "png jpg jpeg bmp"), sums = !strncmp(clipboard_get(), CLIP, strlen(CLIP));
    char m[900];
    if (in_trash())
        snprintf(m, sizeof(m),
            s ? "undo:Restore\t|trash:Delete for good\tDel|-|info:Properties\tCtrl+I" : "trash:%sEmpty the trash",
            nview ? "" : "!");
    else if (s)
        snprintf(m, sizeof(m),
            "folder-open:Open\tEnter|external:%sOpen with…|window:%sOpen in a new window|-|cut:Cut\tCtrl+X|copy:Copy\tCtrl+C|paste:%sPaste\tCtrl+V|-|edit:%sRename…\tF2|archive:Compress…|package:%sExtract here|wallpaper:%sUse as wallpaper|-|trash:Move to the trash\tDel|terminal:Terminal here|link:Copy the path|info:Properties\tCtrl+I",
            s == 1 && !e->dir ? "" : "!", e->dir ? "" : "!", sums ? "" : "!", s == 1 ? "" : "!", arch ? "" : "!",
            pic ? "" : "!");
    else
        snprintf(m, sizeof(m),
            "folder-plus:New folder…\tCtrl+Shift+N|file-plus:New file…|-|paste:%sPaste\tCtrl+V|check:Select all\tCtrl+A|-|sort:%sSort by name|sort:%sSort by size|sort:%sSort by date|sort:%sSort by type|eye:%sShow hidden files\tCtrl+H|-|window:New window\tCtrl+N|terminal:Terminal here|info:Properties\tCtrl+I",
            sums ? "" : "!", sort_by == 0 ? "*" : "", sort_by == 1 ? "*" : "", sort_by == 2 ? "*" : "",
            sort_by == 3 ? "*" : "", P.show_hidden ? "*" : "");
    static char shown[900];  // what the open menu offers does not change under the pointer
    static const char *does = "";
    if (u->pop.id == 0 || menu_new) {
        strcpy(shown, m);
        does = in_trash() ? s ? "RD-i" : "E" : s ? "oOw-xcv-rzuW-dtli" : "nf-va-0123h-wti";
        menu_new = false;
    }
    int q = menu(u, "files", shown);
    if (q >= 0) {
        char a = does[q];
        if (isdigit((u8)a)) {
            if (sort_by == a - '0') sort_desc = !sort_desc;
            else {
                sort_by = a - '0';
                sort_desc = 0;
            }
            make_view();
        } else if (a == 'h') {
            P.show_hidden = !P.show_hidden;
            prefs_save();
            make_view();
        } else act(a);
        u->again = true;
    }
    if (dragging) {
        u->cursor = drag_to ? CUR_HAND : CUR_MOVE;
        int c = nsel();
        struct rect t = R(u->mx + 14, u->my + 10, 130, 30);
        shadow(u->c, t, 8, 10, 3, 0x60000000);
        round_fill(u->c, t, 8, T.accent);
        text_in(u->c, inset2(t, 10, 0), A_CENTER, F_MED, T.fs - 1,
            sfmt("%s %d %s", u->mods & M_CTRL ? "Copy" : "Move", c, c == 1 ? "item" : "items"), T.on_accent);
        if (!u->down) {
            dragging = false;
            if (u->mx < 0 || u->my < 0 || u->mx >= u->w || u->my >= u->h) {
                char b[12000];  // the desktop hands them on
                int k = 0;
                for (int i = 0; i < nview; i++) {
                    if (!E[view[i]].sel) continue;
                    const char *p = full(E[view[i]].name);
                    int l = strlen(p);
                    if (k + l + 2 > (int)sizeof(b)) desktop_call(C_DROP, 0, 0, b, k + 1, -1), k = 0;
                    k += sprintf(b + k, "%s\n", p);
                }
                if (k) desktop_call(C_DROP, 0, 0, b, k + 1, -1);
            } else if (drag_to) {
                char to[PATH_MAX];
                snprintf(to, sizeof(to), "%s", drag_to);
                bool tr = strstr(to, "/Trash/files") != NULL;
                if (job_sel(tr ? J_TRASH : u->mods & M_CTRL ? J_COPY : J_MOVE)) {
                    if (tr) job_run();
                    else job_to(to);
                }
            }
            u->again = true;
        }
    }
    static char **came;  // files from other windows arrive one by one
    static int ncame;
    static double came_t;
    if (u->dropped) {
        came = realloc(came, (ncame + 1) * sizeof(*came));
        came[ncame++] = strdup(u->dropped);
        came_t = u->t;
    }
    if (ncame && u->t - came_t < 0.08) ui_wake(u, 0.09);
    else if (ncame && !work.state && !ask_conflict && !dlg && job_new(in_trash() ? J_TRASH : J_COPY)) {
        for (int i = 0; i < ncame; i++) {
            job_add(came[i]);
            free(came[i]);
        }
        ncame = 0;
        if (in_trash()) job_run();
        else job_to(dir);
    }
    dialogs(u);
    admin_frame(u);
    say_frame(u);
}

int app_files(int c, char **v) {
    if (c > 3 && !strcmp(v[1], "--copy-to")) {
        int r = 0;
        mkdirs(v[2]);
        for (int i = 3; i < c; i++) {
            char to[PATH_MAX];
            snprintf(to, sizeof(to), "%s", free_name(v[2], base_name(v[i])));
            char w[PATH_MAX];
            snprintf(w, sizeof(w), "%s/%s", v[2], base_name(v[i]));
            if (strcmp(w, v[i])) r |= copy_file(v[i], to, NULL);
        }
        if (r) notify("Files", "Not everything could be copied.", "warning");
        return r ? 1 : 0;
    }
    if (c > 2 && !strcmp(v[1], "--trash")) {
        int r = 0;
        for (int i = 2; i < c; i++) r |= trash_file(v[i]);
        play_sound(r ? "error" : "trash");
        return r ? 1 : 0;
    }
    char start[PATH_MAX];
    snprintf(start, sizeof(start), "%s", home_dir());
    for (int i = 1; i < c; i++) {
        if (!strcmp(v[i], "--mount") && i + 1 < c) {
            if (locked_drive(v[++i])) {
                char dv[40];
                snprintf(dv, sizeof(dv), "%s", v[i]);
                return execlp("disks", "disks", "--unlock", dv, NULL);
            }
            snprintf(want_mount, sizeof(want_mount), "%s", v[i]);
        } else if (!strcmp(v[i], "trash:")) {
            snprintf(start, sizeof(start), "%s/.local/share/Trash/files", home_dir());
            mkdirs(start);
        } else if (!strcmp(v[i], "--list")) list_view = 1;
        else snprintf(start, sizeof(start), "%s", v[i]);
    }
    prefs_load();
    struct stat s;
    char sel[256] = "";
    if (!stat(start, &s) && !S_ISDIR(s.st_mode)) {
        snprintf(sel, sizeof(sel), "%s", base_name(start));
        char *q = strrchr(start, '/');
        if (q) q[q == start] = 0;
    }
    win = win_open("Files", "files", 940, 600, 0, frame, NULL);
    go(start, true);
    if (*sel) reveal(sel);
    if (*want_mount) mount_go();
    return app_run();
}
