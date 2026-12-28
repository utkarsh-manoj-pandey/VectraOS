// SPDX-License-Identifier: GPL-3.0-or-later
// Login screen, lock screen, the question for the disk passphrase, and the short splash when a session starts.
// Passwords are checked by vsysd (or the kernel for disks) in a second thread, because that takes a moment on purpose.
#include "server.h"
#include <pthread.h>
#include <sys/reboot.h>

enum { M_NONE, M_LOGIN, M_LOCK, M_UNLOCK, M_SPLASH };
static struct surf *g;
static int mode;
static char pw[256], msg[160], disk[64], disk_name[128];
static double shake, splash_t;

static struct {
    char name[64], full[96];
} users[24];

static int nusers, who;

// state: 1 running, 2 right, 3 wrong
static struct {
    volatile int state;
    int kind;
    char user[64], pw[256], err[160];
} job;

bool greet_active(void) { return mode == M_LOGIN || mode == M_UNLOCK; }

static const char *base(const char *p) {
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static void *check(void *a) {
    (void)a;
    int r = -1;
    *job.err = 0;
    if (D.test) {
        usleep(200000);
        r = strcmp(job.pw, "vectra") ? -1 : 0;
        snprintf(job.err, sizeof(job.err), "Wrong password");
    } else if (job.kind == M_LOGIN) r = vsys(job.err, sizeof(job.err), "login", job.user, job.pw, NULL);
    else if (job.kind == M_LOCK) r = vsys(job.err, sizeof(job.err), "verify", job.pw, NULL);
    else {
        r = vx_cryptunlock(disk, job.pw, strlen(job.pw), "cryptroot");
        snprintf(job.err, sizeof(job.err),
            errno == EACCES || errno == EPERM || errno == EKEYREJECTED ? "Wrong passphrase" : "%s", strerror(errno));
    }
    explicit_bzero(job.pw, sizeof(job.pw));
    job.state = r ? 3 : 2;
    return NULL;
}

static void try_it(void) {
    if (job.state) return;
    job.kind = mode;
    job.state = 1;
    snprintf(job.user, sizeof(job.user), "%s", nusers ? users[who].name : "");
    snprintf(job.pw, sizeof(job.pw), "%s", pw);
    explicit_bzero(pw, sizeof(pw));
    *msg = 0;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    if (pthread_create(&t, &at, check, NULL)) check(NULL);
    pthread_attr_destroy(&at);
}

static void users_read(void) {
    nusers = 0;
    setpwent();
    struct passwd *p;
    while ((p = getpwent()) && nusers < LEN(users))
        if (p->pw_uid >= 1000 && p->pw_uid < 60000) {
            snprintf(users[nusers].name, 64, "%s", p->pw_name);
            snprintf(users[nusers].full, 96, "%s", p->pw_gecos && *p->pw_gecos ? p->pw_gecos : p->pw_name);
            users[nusers].full[strcspn(users[nusers].full, ",")] = 0;
            nusers++;
        }
    endpwent();
    if (D.test && !nusers) {
        snprintf(users[0].name, 64, "test");
        snprintf(users[0].full, 96, "Test User");
        nusers = 1;
    }
}

// for the automatic tests, which read the serial line
static void report(const char *what) {
    if (!D.test) { fprintf(stderr, "aura: %s\n", what); }
}

static void home_dirs(void) {
    static const char *const d[] = { "Desktop", "Documents", "Pictures", "Music", "Videos", "Downloads" };
    for (int i = 0; i < LEN(d); i++) mkdir(sfmt("%s/%s", home_dir(), d[i]), 0755);
}

static void begin(const char *user) {  // from here on everything belongs to the user
    if (!getuid()) {
        struct passwd *p = getpwnam(user);
        int f = open("/run/aura.state", O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0600);
        if (f >= 0) {
            if (p) fchown(f, p->pw_uid, p->pw_gid);
            close(f);
        }
    }
    drop_root(user);
    unsetenv(getenv("AURA_SCREEN") ? "AURA_NOTHING" : "AURA_CONF");
    mode = P.splash == 4 ? M_NONE : M_SPLASH;
    home_dirs();
    prefs_load();
    mode = M_SPLASH;
    if (P.splash >= 4 || (D.test && !getenv("AURA_SPLASH"))) {
        mode = M_NONE;
        if (g->on) surf_show(g, false);
        D.locked = false;
    } else {
        splash_t = D.t;
        surf_place(g, 0, 0, D.w / D.s, D.h / D.s);
        surf_show(g, true);
        surf_touch(g);
        D.locked = true;
        g->keys = true;
        D.cursor = CUR_NONE;  // until the mouse is moved
    }
    report("session started");
    session_start();
    shell_start();
    shell_layout();
    sound_play("startup");
    if (P.welcome && (!D.test || getenv("AURA_WELCOME"))) launch_cmd("welcome");
    if (P.guard && !D.test) launch_cmd("antivirus --guard");
    char *t = read_file(config_path("autostart"), NULL), *sv = NULL;
    for (char *l = t ? strtok_r(t, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv))
        if (*l && *l != '#') launch_cmd(l);
    free(t);
    D.busy = 0;
}

static void done(void) {
    job.state = 0;
    if (mode == M_UNLOCK) {
        D.t = now_s();
        exit(0);
    }
    if (mode == M_LOCK) {
        mode = M_NONE;
        D.locked = false;
        surf_show(g, false);
        sound_play("unlock");
        damage_all();
        return;
    }
    begin(users[who].name);
}

// ---- drawing ------------------------------------------------------------------------------------
static void white_text(struct canvas *c, struct rect r, int al, int f, float s, const char *t) {
    text_in(c, R(r.x, r.y + 1.5f, r.w, r.h), al, f, s, t, 0x50000000);
    text_in(c, r, al, f, s, t, RGB(0xFFFFFF));
}

static const char *clock_str(void) {
    time_t t = time(NULL);
    struct tm m;
    localtime_r(&t, &m);
    return sfmt("%02d:%02d", P.clock24 ? m.tm_hour : (m.tm_hour + 11) % 12 + 1, m.tm_min);
}

static const char *day_str(void) {
    time_t t = time(NULL);
    static char b[64];
    strftime(b, sizeof(b), "%A, %e %B", localtime(&t));
    return b;
}

static void face_of(struct ui *u, float cx, float cy, float r) {
    if (mode == M_UNLOCK) {
        disc(u->c, cx, cy, r, alpha(T.accent, 0.9f));
        icon(u->c, "lock", center(R(cx - r, cy - r, 2 * r, 2 * r), r, r), T.on_accent);
        return;
    }
    const char *n = nusers ? users[who].full : D.user;
    disc(u->c, cx, cy, r + 3, 0x50FFFFFF);
    disc(u->c, cx, cy, r, mix(hsv((n[0] * 37 % 100) / 100.0f, 0.55f, 0.85f), T.accent, 0.5f));
    char b[8];
    u32 cp;
    int k = utf8_get(n, &cp);
    snprintf(b, sizeof(b), "%.*s", k, n);
    if (cp < 128) *b = toupper(*b);
    text_in(u->c, R(cx - r, cy - r, 2 * r, 2 * r), A_CENTER, F_BOLD, r * 0.9f, b, RGB(0xFFFFFF));
}

static void choose(int i) {  // another person
    who = (i + nusers) % nusers;
    explicit_bzero(pw, sizeof(pw));
    *msg = 0;
}

// the people, at most five at a time; Tab and the arrow keys go through all of them
static void faces(struct ui *u, float cx, float y) {
    float uw = 116, room = 2 * cx - 20;
    int shown = MIN(nusers, 5);
    if (shown < nusers || shown * uw > room) shown = CLAMP((int)((room - 72) / uw), 1, shown);
    int first = CLAMP(who - shown / 2, 0, nusers - shown);
    float x = cx - shown * uw / 2;
    for (int i = first; i < first + shown; i++) {
        struct rect c = R(x + (i - first) * uw, y, uw - 6, 34);
        int h = ui_hit(u, 60 + i, c);
        round_fill(u->c, c, 17, i == who ? 0x50FFFFFF : h & H_HOVER ? 0x30FFFFFF : 0x18FFFFFF);
        text_in(u->c, inset2(c, 8, 0), A_CENTER, F_MED, 12.5f, users[i].full, RGB(0xFFFFFF));
        if (h & H_CLICK) choose(i);
    }
    for (int side = 0; side < 2 && shown < nusers; side++) {
        struct rect c = R(side ? x + shown * uw + 2 : x - 40, y, 34, 34);
        int h = ui_hit(u, 93 + side, c);
        icon(u->c, side ? "chevron-right" : "chevron-left", center(c, 18, 18), h & H_HOVER ? 0xFFFFFFFF : 0xB0FFFFFF);
        if (h & H_CLICK) choose(who + (side ? 1 : -1));
    }
}

static void form(struct ui *u, float cx, float y, float w, bool big) {  // picture, name, password, message
    float dx = 0;
    if (u->t - shake < 0.45) {
        dx = sinf((u->t - shake) * 42) * 9 * (1 - (u->t - shake) / 0.45f);
        ui_wake(u, 0.016);
    }
    cx += dx;
    float r = big ? 44 : 34;
    face_of(u, cx, y + r, r);
    y += 2 * r + 12;
    const char *name = mode == M_UNLOCK ? "This disk is encrypted" : nusers ? users[who].full : D.user;
    white_text(u->c, R(cx - w / 2 - 60, y, w + 120, 30), A_CENTER, F_BOLD, 19, name);
    y += 40;
    struct rect f = R(cx - w / 2, y, w, 40);
    round_fill(u->c, f, 12, T.dark ? 0x90101218 : 0xD8FFFFFF);
    if (job.state == 1) {
        spinner(u, R(cx - 11, y + 9, 22, 22));
        ui_wake(u, 0.03);
    } else {
        struct rect t = f;
        cut_left(&t, 14);
        struct rect b = cut_right(&t, 40);
        if (textbox(u, t, pw, sizeof(pw), mode == M_UNLOCK ? "Passphrase" : "Password",
                E_PASSWORD | E_PLAIN | E_FOCUS) == 2)
            try_it();
        int h = ui_hit(u, 91, b);
        disc(u->c, b.x + 19, b.y + 20, 14, h & H_HOVER ? mix(T.accent, RGB(0xFFFFFF), 0.15f) : T.accent);
        icon(u->c, "arrow-right", center(R(b.x + 5, b.y + 6, 28, 28), 16, 16), T.on_accent);
        if (h & H_CLICK) try_it();
    }
    y += 50;
    const char *m = *msg   ? msg
        : D.mods & M_CAPS  ? "Caps Lock is on"
        : mode == M_UNLOCK ? sfmt("Keyboard: %s", keymap_title(P.keymap))
                           : "";
    if (*m) white_text(u->c, R(cx - 200, y, 400, 22), A_CENTER, F_MED, 13, m);
    if (mode == M_LOGIN && nusers > 1) { faces(u, cx - dx, y + 34); }
}

static bool pill(struct ui *u, struct rect r, const char *t, int id) {
    int h = ui_hit(u, id, r);
    round_fill(u->c, r, r.h / 2, h & H_HOVER ? 0x60FFFFFF : 0x34FFFFFF);
    text_in(u->c, r, A_CENTER, F_MED, 14, t, RGB(0xFFFFFF));
    return h & H_CLICK;
}

static void ring_note(struct ui *u) {  // an alarm can be stopped without the password
    struct window *w = NULL;
    for (int i = 0; i < D.nwin; i++)
        if (D.win[i]->flags & W_RINGS && D.win[i]->cl && D.win[i]->shown) w = D.win[i];
    if (!w) return;
    bool later = w->flags & W_LATER;
    struct rect r = center(R(0, 14, u->w, 56), MIN(u->w - 20, later ? 460 : 370), 56), b;
    round_fill(u->c, r, 28, 0xB0101218);
    b = cut_left(&r, 56);
    b.x += sinf((float)u->t * 18) * 2.5f * (fmod(u->t, 2.8) < 1.6);
    icon(u->c, "bell", center(b, 24, 24), RGB(0xFFFFFF));
    cut_right(&r, 10);
    b = cut_right(&r, 80);
    if (pill(u, center(b, 80, 36), "Stop", 96) || u->key == KEY_ESC) win_ask_close(w);
    if (later) {
        cut_right(&r, 6);
        b = cut_right(&r, 80);
        if (pill(u, center(b, 80, 36), "Later", 97)) win_key(w, 38, 'l');
    }
    cut_right(&r, 8);
    text_in(u->c, r, A_LEFT, F_MED, 15, w->title, RGB(0xFFFFFF));
    ui_wake(u, 0.03);
}

static void splash(struct ui *u) {
    float t = u->t - splash_t, end = 1.15f;
    splash_draw(u->c, u->w, u->h, P.splash, t, end);
    ui_wake(u, 0.016);
    if (t > end) {
        mode = M_NONE;
        D.locked = false;
        D.cursor = CUR_ARROW;
        surf_show(g, false);
        damage_all();
    }
}

static void power_row(int off) {
    char m[160];
    if (mode != M_UNLOCK) vsys(m, sizeof(m), off ? "poweroff" : "reboot", NULL);
    else if (!D.test)
        reboot(off ? RB_POWER_OFF : RB_AUTOBOOT);  // no disk is in use and the system service not there yet
}

static void frame(struct ui *u, void *d) {
    (void)d;
    if (mode == M_SPLASH) {
        splash(u);
        return;
    }
    if (job.state >= 2) {
        if (job.state == 2) {
            done();
            return;
        }
        snprintf(msg, sizeof(msg), "%s", *job.err ? job.err : "Wrong password");
        *msg = toupper((u8)*msg);
        job.state = 0;
        shake = u->t;
        sound_play("error");
        ui_wake(u, 0.016);
    }
    if (mode == M_LOGIN && nusers > 1 && job.state != 1) {
        int step = (u->key == KEY_DOWN || (u->key == KEY_TAB && !(u->mods & M_SHIFT))) -
            (u->key == KEY_UP || (u->key == KEY_TAB && u->mods & M_SHIFT));
        if (step) {
            choose(who + step);
            u->key = 0;
        }
    }
    g->glass[0] = R(0, 0, u->w, u->h);
    g->glass_rad[0] = 0;
    g->nglass = mode != M_NONE;
    int st = mode == M_UNLOCK ? 0 : CLAMP(P.login, 0, 3);
    fill(u->c, R(0, 0, u->w, u->h), 0x38000000);
    float W = u->w, H = u->h;
    // no clock: the time zone is not known yet
    if (mode == M_UNLOCK) {
        logo(u->c, center(R(0, H * 0.12f, W, 96), 96, 96), RGB(0xFFFFFF), 0xB0FFFFFF);
        white_text(u->c, R(0, H * 0.12f + 108, W, 30), A_CENTER, F_MED, 20, "VectraOS");
        form(u, W / 2, H * 0.44f, 290, true);
    } else if (st == 0) {
        white_text(u->c, R(0, H * 0.13f, W, 84), A_CENTER, F_MED, 76, clock_str());
        white_text(u->c, R(0, H * 0.13f + 88, W, 28), A_CENTER, F_MED, 18, day_str());
        form(u, W / 2, H * 0.44f, 290, true);
    } else if (st == 1) {
        float w = 380;
        fill(u->c, R(0, 0, w, H), T.dark ? 0x90080A10 : 0x60101420);
        logo(u->c, R(40, 40, 44, 44), RGB(0xFFFFFF), 0xB0FFFFFF);
        white_text(u->c, R(40, H * 0.2f, w - 60, 70), A_LEFT, F_MED, 60, clock_str());
        white_text(u->c, R(42, H * 0.2f + 72, w - 60, 26), A_LEFT, F_REG, 16, day_str());
        form(u, w / 2, H * 0.46f, 290, true);
    } else if (st == 2) {
        white_text(u->c, R(40, H - 130, 400, 66), A_LEFT, F_MED, 58, clock_str());
        white_text(u->c, R(42, H - 66, 400, 26), A_LEFT, F_REG, 16, day_str());
        form(u, W / 2, H * 0.36f, 260, false);
    } else {
        white_text(u->c, R(0, H * 0.10f, W, H * 0.34f), A_CENTER, F_BOLD, H * 0.27f, clock_str());
        white_text(u->c, R(0, H * 0.45f, W, 30), A_CENTER, F_MED, 20, day_str());
        form(u, W / 2, H * 0.56f, 280, false);
    }
    if (mode == M_LOCK) ring_note(u);
    struct rect p = R(W - 58, H - 58, 40, 40);
    int h = ui_hit(u, 95, p);
    disc(u->c, p.x + 20, p.y + 20, 20, h & H_HOVER ? 0x50FFFFFF : 0x28FFFFFF);
    icon(u->c, "power", center(p, 20, 20), RGB(0xFFFFFF));
    if (h & H_CLICK) {
        if (menu(u, "pw", "") < 0) menu_open(u, "pw");
    }
    int k = menu(u, "pw", "restart:Restart|power:Power off");
    if (k >= 0) power_row(k);
    if (mode == M_UNLOCK) white_text(u->c, R(24, H - 52, W - 120, 24), A_LEFT, F_REG, 13, disk_name);
    if (u->key == KEY_ESC) {
        explicit_bzero(pw, sizeof(pw));
        *msg = 0;
    }
    time_t t = time(NULL);
    ui_wake(u, 60 - t % 60 + 0.05);
}

void greet_touch(void) {
    if (g) surf_touch(g);
}

static void open_it(int m) {
    report(m == M_UNLOCK ? "asking for the passphrase" : m == M_LOGIN ? "login screen" : "locked");
    if (!g) {
        g = surf_new("greeter", Z_LOCK, frame, NULL);
        g->keys = true;
    }
    mode = m;
    job.state = 0;
    *msg = 0;
    explicit_bzero(pw, sizeof(pw));
    surf_place(g, 0, 0, D.w / D.s, D.h / D.s);
    surf_show(g, true);
    g->fade = 0;
    surf_touch(g);
    D.locked = true;
    D.cursor = CUR_ARROW;
}

void lock_screen(void) {
    if (D.locked) return;
    shell_popups_off();
    struct passwd *p = getpwnam(D.user);
    nusers = 1;
    who = 0;
    snprintf(users[0].name, 64, "%s", D.user);
    snprintf(users[0].full, 96, "%s", p && p->pw_gecos && *p->pw_gecos ? p->pw_gecos : D.user);
    open_it(M_LOCK);
    sound_play("lock");
    damage_all();
}

// the settings are still locked in: the keyboard layout comes from the boot configuration
void greet_unlock(const char *dev) {
    snprintf(disk, sizeof(disk), "%s", dev);
    static struct vx_blkinfo b[64];
    char id[40];
    snprintf(disk_name, sizeof(disk_name), "%s", dev);
    for (int i = 0, n = vx_blklist(b, 64); i < n; i++) {
        vx_guid_str(b[i].part_guid, id);
        if (!b[i].is_part ||
            (strcasecmp(dev + (strncmp(dev, "PARTUUID=", 9) ? 0 : 9), id) && strcmp(base(dev), b[i].name)))
            continue;
        for (int k = 0; k < n; k++)
            if (!strcmp(b[k].name, b[i].parent))
                snprintf(disk_name, sizeof(disk_name), "%s, %s", b[k].model, size_str(vx_bytes(&b[k])));
    }
    char *c = read_file("/proc/cmdline", NULL), *k = c ? strstr(c, "keymap=") : NULL;
    if (k) {
        k += 7;
        k[strcspn(k, " \n")] = 0;
        snprintf(P.keymap, sizeof(P.keymap), "%s", k);
        keymap_set(k);
    }
    free(c);
    open_it(M_UNLOCK);
    damage_all();
}

void greet_start(void) {
    if (!g) {
        g = surf_new("greeter", Z_LOCK, frame, NULL);
        g->keys = true;
    }
    if (D.test && !getenv("AURA_LOGIN")) {
        begin(getenv("USER") ? getenv("USER") : "");
        return;
    }
    if (!D.test && getuid()) {
        struct passwd *p = getpwuid(getuid());
        begin(p ? p->pw_name : "");
        return;
    }
    if (!D.test) setenv("AURA_CONF", "/etc/aura-greeter.conf", 1);
    prefs_load();
    screen_start();
    users_read();
    char *st = read_file("/run/aura.state", NULL), *al = read_file("/etc/autologin", NULL), name[64];
    snprintf(name, sizeof(name), "%.*s", al ? (int)strcspn(al, "\n") : 0, al ? al : "");
    if (D.live) snprintf(name, sizeof(name), "live");
    bool out = st && !strncmp(st, "logout", 6);
    free(st);
    free(al);
    unlink("/run/aura.state");
    if (*name && !out && getpwnam(name)) {
        begin(name);
        return;
    }
    for (int i = 0; i < nusers; i++)
        if (!strcmp(users[i].name, name)) who = i;
    open_it(M_LOGIN);
    damage_all();
}
