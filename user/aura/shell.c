// SPDX-License-Identifier: GPL-3.0-or-later
// Everything around the windows: panel, dock, launcher, quick settings, calendar, notifications, menus, widgets,
// desktop icons, Alt+Tab, overview.
#include "server.h"
#include "calc.h"

static struct surf *panel, *dock, *pop, *menu_s, *toast[4], *osd, *snapv, *sw, *over_, *icons_s, *ask, *wid[NWIDGETS];
static float SW, SH;
static double now_;
static struct vx_sysstat st0, st1;
static float cpu_hist[60], mem_hist[60];
static int hist_n;
static struct vx_netif net[16];
static int nnet;
struct vx_master vol;
bool have_audio;
static float bar_h(void) { return P.panel == 1 ? 46 : P.panel == 4 ? 26 : 30; }
static float dock_h(void) { return CLAMP(P.dock_size, 32, 80) + 14; }
static bool has_dock(void) { return P.panel == 0 || P.panel == 2 || P.panel == 3; }
static struct rect row(struct rect *r, float h) { return cut_top(r, h); }

// ---- time and numbers ---------------------------------------------------------------------------
static const char *MON[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September",
    "October", "November", "December" },
                  *DAY[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };

struct tm tm_now(void) {
    time_t t = time(NULL);
    struct tm m;
    localtime_r(&t, &m);
    return m;
}

static const char *time_str(bool sec) {
    struct tm m = tm_now();
    int h = P.clock24 ? m.tm_hour : (m.tm_hour + 11) % 12 + 1;
    return sec ? sfmt("%02d:%02d:%02d%s", h, m.tm_min, m.tm_sec,
                     P.clock24            ? ""
                         : m.tm_hour < 12 ? " AM"
                                          : " PM")
               : sfmt(P.clock24 ? "%02d:%02d" : "%d:%02d%s", h, m.tm_min, m.tm_hour < 12 ? " AM" : " PM");
}

static const char *date_str(int kind) {
    struct tm m = tm_now();
    return P.date_fmt == 1 ? sfmt("%.3s %d/%d", DAY[m.tm_wday], m.tm_mon + 1, m.tm_mday)
        : P.date_fmt == 2  ? sfmt("%04d-%02d-%02d", m.tm_year + 1900, m.tm_mon + 1, m.tm_mday)
        : kind             ? sfmt("%s, %d %s", DAY[m.tm_wday], m.tm_mday, MON[m.tm_mon])
                           : sfmt("%.3s %d %.3s", DAY[m.tm_wday], m.tm_mday, MON[m.tm_mon]);
}

static void net_read(void) { nnet = MAX(0, (int)vx_netcfg(VX_NET_LIST, net, LEN(net))); }

static const struct vx_netif *net_best(void) {
    const struct vx_netif *b = NULL;
    for (int i = 0; i < nnet; i++)
        if (!net[i].loopback && (!b || net[i].link * 2 + !!net[i].ip > b->link * 2 + !!b->ip)) b = &net[i];
    return b;
}

static const char *ip_str(u32 ip) {
    u8 b[4];
    memcpy(b, &ip, 4);
    return sfmt("%d.%d.%d.%d", b[0], b[1], b[2], b[3]);
}

int audio_ctl(int cmd) {
#ifdef VX_HOST
    if (getenv("VX_SOUND")) {  // tests: an invented sound card
        if (cmd == VXAU_MASTER_GET && !vol.volume) vol.volume = 60;
        if (cmd == VXAU_MASTER_SET) fprintf(stderr, "sound: %u %u\n", vol.volume, vol.muted);
        return 0;
    }
#endif
    static int f = -1;
    if (f < 0) f = open("/dev/audio", O_RDWR | O_CLOEXEC | O_NONBLOCK);
    return f < 0 ? -1 : ioctl(f, cmd, &vol);
}

const char *vol_icon(void) {
    return vol.muted || !vol.volume ? "volume-mute" : vol.volume < 45 ? "volume-low" : "volume";
}

// ---- little message in the middle of the lower screen -------------------------------------------
static char osd_icon[24], osd_text[96];
static float osd_val;
static double osd_until;

static void osd_frame(struct ui *u, void *d) {
    (void)d;
    osd->glass[0] = R(0, 0, u->w, u->h);
    osd->glass_rad[0] = 18;
    osd->nglass = 1;
    struct rect r = inset2(R(0, 0, u->w, u->h), 18, 0);
    if (*osd_icon) {
        icon(u->c, osd_icon, center(cut_left(&r, 24), 22, 22), T.text);
        cut_left(&r, 12);
    }
    if (osd_val >= 0) {
        text_in(u->c, cut_right(&r, 44), A_RIGHT, F_MED, 13, sfmt("%d%%", (int)(osd_val * 100 + .5f)), T.text);
        progress(u, center(r, r.w, 7), osd_val);
    } else text_in(u->c, r, A_CENTER, F_MED, 14, osd_text, T.text);
    ui_wake(u, MAX(osd_until - u->t, 0.01));
    if (u->t >= osd_until) surf_show(osd, false);
}

void osd_show(const char *ic, const char *txt, float v) {
    snprintf(osd_icon, sizeof(osd_icon), "%s", ic);
    snprintf(osd_text, sizeof(osd_text), "%s", txt ? txt : "");
    osd_val = v;
    osd_until = D.t + 1.3;
    float w = v >= 0 ? 270 : text_w(F_MED, 14, osd_text) + (*ic ? 80 : 44);
    surf_place(osd, (SW - w) / 2, SH - 170, w, 54);
    surf_show(osd, true);
    surf_touch(osd);
}

int volume_change(int d) {
    if (audio_ctl(VXAU_MASTER_GET)) return -1;
    if (!d) vol.muted = !vol.muted;
    else {
        vol.volume = CLAMP((int)vol.volume + d, 0, 100);
        vol.muted = 0;
    }
    audio_ctl(VXAU_MASTER_SET);
    osd_show(vol_icon(), NULL, vol.muted ? 0 : vol.volume / 100.0f);
    if (d) sound_play("volume");
    parts_touch();
    return vol.volume;
}

// ---- menu at the pointer ------------------------------------------------------------------------
static int pop_shut, menu_tag, menu_shut;  // what the press that is being handled has closed already
static float menu_x, menu_y;               // set while a menu is to hang from the panel instead of the pointer
static char menu_items[2048];
static void (*menu_fn)(int, void *);
static void *menu_data;
static bool menu_fresh;

static void menu_frame(struct ui *u, void *d) {
    (void)d;
    if (menu_fresh) {
        menu_open_at(u, menu_items, 24, 16);
        menu_fresh = false;
    }
    menu_s->hit[0] = R(24, 16, u->w - 48, u->h - 56);
    menu_s->nhit = 1;
    int k = menu(u, menu_items, menu_items);
    if (k >= 0) {
        surf_show(menu_s, false);
        if (menu_fn) menu_fn(k, menu_data);
    } else if (!u->pop.id && !u->again) surf_show(menu_s, false);
}

void shell_menu(int px, int py, const char *items, void (*fn)(int, void *), void *data) {
    float w, h, x = menu_y ? menu_x : px / D.s, y = menu_y ? menu_y : py / D.s;
    if (menu_s->on) surf_show(menu_s, false);
    menu_measure(items, &w, &h);
    h = MIN(h, SH - 12);
    if (x + w + 6 > SW) x = MAX(4, x - w);
    if (y + h + 6 > SH) y = MAX(4, y - h);
    snprintf(menu_items, sizeof(menu_items), "%s", items);
    menu_fn = fn;
    menu_data = data;
    menu_fresh = true;
    menu_tag = 0;
    surf_place(menu_s, x - 24, y - 16, w + 48, h + 56);
    surf_show(menu_s, true);
}

// ---- notifications ------------------------------------------------------------------------------
struct note {
    char title[128], text[512], icon[24], app[32];
    time_t at;
    double until;
    bool used;
};

static struct note notes[24];
static int nnotes, unseen;
static struct note shown[4];

static void toast_places(void) {
    float y = (P.panel == 1 ? (P.panel_side ? 46 : 0) : P.panel == 3 ? 0 : P.panel == 2 ? 44 : bar_h()) + 12;
    for (int i = 0; i < 4; i++)
        if (shown[i].used) {
            float th = text_wrap(NULL, R(0, 0, 262, 1000), 0, F_REG, 12.5f, shown[i].text, 0),
                  h = 42 + MIN(th, 52) + (*shown[i].text ? 4 : 0);
            surf_place(toast[i], SW - 352 - (P.panel == 3 && P.panel_side ? 70 : 0), y, 340, MAX(h, 60));
            y += MAX(h, 60) + 10;
        }
}

static void toast_off(int i) {
    shown[i].used = false;
    surf_show(toast[i], false);
    toast_places();
}

static void note_open(const struct note *n) {
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s%s", n->text[0] == '~' ? home_dir() : "", n->text + (n->text[0] == '~'));
    if (*p == '/' && !access(p, F_OK)) open_file(p);
    else if (!strncmp(n->app, "mount:", 6)) launch_cmd(sfmt("files --mount %s", n->app + 6));
    else {
        for (int i = D.nwin - 1; i >= 0; i--)
            if (!strcmp(D.win[i]->app, n->app)) {
                win_focus(D.win[i]);
                return;
            }
        if (app_find(n->app)) launch_cmd(n->app);
    }
}

static void toast_frame(struct ui *u, void *d) {
    int i = (int)(long)d;
    struct note *n = &shown[i];
    struct surf *s = toast[i];
    struct rect r = R(0, 0, u->w, u->h);
    s->glass[0] = r;
    s->glass_rad[0] = 14;
    s->nglass = 1;
    round_line(u->c, r, 14, 1, T.line);
    bool hov = inside(r, u->mx, u->my);
    struct rect x = R(u->w - 32, 8, 24, 24);
    if (app_find(n->icon)) app_icon(u->c, n->icon, R(14, 14, 34, 34));
    else {
        round_fill(u->c, R(14, 14, 34, 34), 10, alpha(T.accent, 0.22f));
        icon(u->c, n->icon, R(21, 21, 20, 20), T.accent);
    }
    text_in(u->c, R(60, 9, u->w - 60 - (hov ? 38 : 14), 22), A_LEFT, F_BOLD, 13.5f, n->title, T.text);
    struct rect t = R(60, 32, 262, u->h - 38);
    struct box o = clip_to(u->c, t);
    text_wrap(u->c, t, 0, F_REG, 12.5f, n->text, T.dim);
    u->c->clip = o;
    bool cl = hov && icon_button(u, x, "close", NULL, 0);
    if (hov) n->until = MAX(n->until, u->t + 1.5);
    if (cl) toast_off(i);
    else if (ui_hit(u, 77, r) & H_CLICK && !inside(x, u->mx, u->my)) {
        note_open(n);
        toast_off(i);
    } else if (u->t >= n->until) toast_off(i);
    else ui_wake(u, n->until - u->t);
}

void shell_notify(const char *title, const char *txt, const char *ic, const char *app) {
    if (nnotes == LEN(notes)) memmove(&notes[0], &notes[1], sizeof(notes) - sizeof(notes[0]));
    else nnotes++;
    struct note *n = &notes[nnotes - 1];
    memset(n, 0, sizeof(*n));
    snprintf(n->title, sizeof(n->title), "%s", title);
    snprintf(n->text, sizeof(n->text), "%s", txt ? txt : "");
    snprintf(n->icon, sizeof(n->icon), "%s", ic && (*ic) ? ic : "info");
    snprintf(n->app, sizeof(n->app), "%s", app);
    n->at = time(NULL);
    unseen++;
    surf_touch(panel);
    if (P.dnd || D.locked) return;
    int k = -1;
    for (int i = 0; i < 4; i++)
        if (!shown[i].used) {
            k = i;
            break;
        }
    if (k < 0) {
        memmove(&shown[0], &shown[1], sizeof(shown) - sizeof(shown[0]));
        k = 3;
        for (int i = 0; i < 4; i++) surf_touch(toast[i]);
    }
    shown[k] = *n;
    shown[k].used = true;
    shown[k].until = D.t + 5.5;
    toast_places();
    surf_show(toast[k], true);
    surf_touch(toast[k]);
    sound_play("notify");
}

// ---- which apps are running ---------------------------------------------------------------------
struct entry {
    char id[32];
    int count;
    bool focused, pinned;
};

static int entries(struct entry *e, int max) {
    int n = 0;
    char p[512], *sv;
    snprintf(p, sizeof(p), "%s", P.pinned);
    for (char *w = strtok_r(p, " ", &sv); w && n < max; w = strtok_r(NULL, " ", &sv))
        if (app_find(w)) {
            e[n] = (struct entry){ .pinned = true };
            snprintf(e[n++].id, 32, "%s", w);
        }
    for (int i = 0; i < D.nwin; i++) {
        struct window *w = D.win[i];
        if (!w->shown || w->closing || w->flags & W_DIALOG) continue;
        int k = 0;
        while (k < n && strcmp(e[k].id, w->app)) k++;
        if (k == n) {
            if (n == max) continue;
            e[n] = (struct entry){ 0 };
            snprintf(e[n++].id, 32, "%s", w->app);
        }
        e[k].count++;
        e[k].focused |= D.focus == w;
    }
    return n;
}

static void app_click(const char *id) {  // start, bring to the front, next window, or minimise
    struct window *l[64];
    int n = 0;
    for (int i = D.nwin - 1; i >= 0 && n < 64; i--)
        if (D.win[i]->shown && !D.win[i]->closing && !strcmp(D.win[i]->app, id) && !(D.win[i]->flags & W_DIALOG))
            l[n++] = D.win[i];
    if (!n) {
        launch_cmd(id);
        return;
    }
    if (n == 1) {
        if (D.focus == l[0] && !l[0]->min) win_minimize(l[0], true);
        else win_focus(l[0]);
        return;
    }
    win_focus(D.focus && !strcmp(D.focus->app, id) ? l[n - 1] : l[0]);
}

static void pin_toggle(const char *id) {
    char o[512] = "", p[512], *sv;
    bool was = false;
    snprintf(p, sizeof(p), "%s", P.pinned);
    for (char *w = strtok_r(p, " ", &sv); w; w = strtok_r(NULL, " ", &sv)) {
        if (!strcmp(w, id)) {
            was = true;
            continue;
        }
        if (*o) strcat(o, " ");
        strcat(o, w);
    }
    if (!was && strlen(o) + strlen(id) + 2 < sizeof(o)) {
        if (*o) strcat(o, " ");
        strcat(o, id);
    }
    snprintf(P.pinned, sizeof(P.pinned), "%s", o);
    prefs_save();
}

static bool is_pinned(const char *id) {
    struct entry e[64];
    int n = entries(e, 64);
    for (int i = 0; i < n; i++)
        if (!strcmp(e[i].id, id)) return e[i].pinned;
    return false;
}

static char menu_app[32];

static void app_menu_do(int k, void *d) {
    (void)d;
    if (k == 0) launch_cmd(menu_app);
    else if (k == 1) pin_toggle(menu_app);
    else if (k == 3) {
        for (int i = D.nwin - 1; i >= 0; i--)
            if (!strcmp(D.win[i]->app, menu_app)) win_ask_close(D.win[i]);
    }
}

static void app_menu(const char *id) {
    snprintf(menu_app, sizeof(menu_app), "%s", id);
    struct entry e[64];
    int n = entries(e, 64), c = 0;
    for (int i = 0; i < n; i++)
        if (!strcmp(e[i].id, id)) c = e[i].count;
    shell_menu(D.mx, D.my,
        sfmt("plus:%s|pin:%s%s", c ? "New window" : "Open", is_pinned(id) ? "Remove from the dock" : "Keep in the dock",
            c ? c > 1 ? "|-|close:Close all windows" : "|-|close:Close" : ""),
        app_menu_do, NULL);
}

// ---- popups: launcher, quick settings, calendar -------------------------------------------------
static int pop_kind;
static char query[128];
static int pick;
static struct scroll lsc, nsc;
static char files_q[128], (*hits)[PATH_MAX];
static int nhits, cal_off;

static void pop_place(void);
static float tray(struct ui *u, struct rect r, bool vertical);

void pop_close(void) {
    if (!pop->on) return;
    surf_show(pop, false);
    surf_touch(panel);
}

void pop_open(int kind) {
    if (pop->on && pop_kind == kind) {
        pop_close();
        return;
    }
    surf_drop(pop);
    if (menu_s->on) surf_show(menu_s, false);
    pop_kind = kind;
    net_read();
    have_audio = !audio_ctl(VXAU_MASTER_GET);
    if (kind == POP_LAUNCH) {
        *query = 0;
        pick = 0;
        lsc = (struct scroll){ 0 };
    } else if (kind == POP_CAL) {
        cal_off = 0;
        unseen = 0;
    } else parts_opened(kind);
    pop_place();
    pop->keys = true;
    surf_show(pop, true);
    surf_touch(panel);
}

// a click on the place that opened a popup closes it
static void pop_click(int kind) {
    if (pop_shut == kind) pop_shut = 0;
    else pop_open(kind);
}

static void pop_place(void) {
    int kind = pop_kind, st = P.panel;
    float gap = 8, x, y, w, h;
    if (kind == POP_LAUNCH) {
        w = MIN(720, SW - 24);
        h = MIN(548, SH - 110);
    } else if (kind == POP_CAL) {
        w = MIN(660, SW - 24);
        h = 392;
    } else if (kind == POP_QUICK) {
        w = 344;
        h = 336 + quick_rows(NULL, R(0, 0, 0, 0));
    } else parts_size(kind, &w, &h);
    if (kind == POP_LAUNCH) {
        x = st == 1 ? gap : st == 3 ? (P.panel_side ? SW - w - 72 : 72) : (SW - w) / 2;
        y = st == 1   ? (P.panel_side ? 46 + gap : SH - 46 - gap - h)
            : st == 3 ? gap
            : st == 4 ? bar_h() + gap + 20
                      : MAX(bar_h() + gap, SH - dock_h() - 22 - h);
    } else {
        x = kind != POP_CAL ? SW - w - gap : (st == 0 || st == 2 || st == 4) ? (SW - w) / 2 : SW - w - gap;
        y = st == 1   ? (P.panel_side ? 46 + gap : SH - 46 - gap - h)
            : st == 3 ? SH - h - gap
                      : (st == 2 ? 46 : bar_h()) + gap;
        if (st == 3) x = P.panel_side ? SW - w - 72 : 72;
        if (st == 2) x = (SW - w) / 2;
    }
    pop->slide_y = y > SH / 2 ? 14 : -14;
    if (st == 1 && !P.panel_side) pop->slide_y = 14;
    surf_place(pop, x, y, w, h);
}

void shell_popups_off(void) {
    pop_shut = pop && pop->on ? pop_kind : 0;
    menu_shut = menu_s && menu_s->on ? menu_tag : 0;
    if (pop && pop->on) {
        surf_show(pop, false);
        surf_touch(panel);
    }
    if (menu_s && menu_s->on) surf_show(menu_s, false);
    if (over_ && over_->on) surf_show(over_, false);
}

void shell_super(void) {
    if (over_->on) surf_show(over_, false);
    pop_open(POP_LAUNCH);
}

static const struct {
    const char *name, *page, *words;
} PAGES[] = {
    { "Wallpaper", "wallpaper", "background picture desktop" },
    { "Themes", "themes", "look global dark light" },
    { "Colours and style", "look",
        "accent dark mode light application style radius font size animation window buttons" },
    { "Icons and pointer", "icons", "cursor mouse icon theme size" },
    { "Panel and dock", "panel", "taskbar island dock workspaces pinned apps clipboard battery caps lock player" },
    { "Widgets", "widgets",
        "clock calendar desktop note player battery clipboard network speed world quote water tasks photo moon" },
    { "Sound", "sound", "volume audio system sounds speaker microphone" },
    { "Splash and login", "splash", "boot start loading login lock screen" },
    { "Terminal", "terminal", "colours scheme shell" },
    { "Display", "display", "resolution scale night light screen brightness lid" },
    { "Network", "network", "ethernet ip dns wifi internet phone" },
    { "Keyboard and mouse", "input", "layout language repeat speed left handed shortcuts touchpad" },
    { "Date and time", "time", "clock timezone format" },
    { "Apps", "apps", "autostart startup notifications do not disturb" },
    { "Users", "users", "password account login" },
    { "Security and privacy", "security", "firewall encryption lock tracker" },
    { "Storage", "storage", "disk space drives trash" },
    { "Languages", "languages", "programming python java rust compiler micro" },
    { "About", "about", "version hardware computer processor memory" },
};
static bool has_ci(const char *h, const char *n) { return strcasestr(h, n) != NULL; }

static void find_files(const char *dir, const char *q, int depth, int *left) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while (nhits < 6 && *left > 0 && (e = readdir(d))) {
        if (*e->d_name == '.') continue;
        --*left;
        char p[PATH_MAX];
        if (snprintf(p, sizeof(p), "%s/%s", dir, e->d_name) >= (int)sizeof(p)) continue;
        if (has_ci(e->d_name, q)) snprintf(hits[nhits++], PATH_MAX, "%s", p);
        struct stat s;
        if (depth < 5 && nhits < 6 && !lstat(p, &s) && S_ISDIR(s.st_mode)) find_files(p, q, depth + 1, left);
    }
    closedir(d);
}

// 0 app, 1 settings, 2 number, 3 file, 4 web, 5 command
struct res {
    int kind;
    const char *title, *sub;
    char act[PATH_MAX + 32], icon[24];
};

static int results(struct res *o, int max) {
    static char num[80];
    int n = 0;
    const char *q = query;
    while (*q == ' ') q++;
    if (!*q) return 0;
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < napps && n < max - 4; i++) {
            bool pre = !strncasecmp(apps[i].name, q, strlen(q)) || !strncasecmp(apps[i].id, q, strlen(q)),
                 in = has_ci(apps[i].name, q);
            if (pass == 0       ? !pre
                    : pass == 1 ? pre || !in
                                : pre || in || strlen(q) < 3 || !(has_ci(apps[i].about, q) || has_ci(apps[i].cat, q)))
                continue;
            if (!strcmp(apps[i].id, "installer") && !D.live) continue;
            o[n] = (struct res){ 0, apps[i].name, apps[i].about };
            snprintf(o[n].act, sizeof(o[n].act), "%s", apps[i].id);
            snprintf(o[n++].icon, 24, "%s", apps[i].id);
        }
    if (strpbrk(q, "0123456789") && strpbrk(q, "+-*/^%(")) {
        struct calc c = { 0 };
        double v = calc_eval(&c, q);
        if (!c.error && n < max) {
            char b[48];
            calc_format(v, b, sizeof(b));
            snprintf(num, sizeof(num), "= %s", b);
            o[n] = (struct res){ 2, num, "Enter copies the result" };
            snprintf(o[n].act, sizeof(o[n].act), "%s", b);
            snprintf(o[n++].icon, 24, "calculator");
        }
    }
    if (strlen(q) > 1)
        for (int i = 0; i < LEN(PAGES) && n < max - 3; i++)
            if (has_ci(PAGES[i].name, q) || has_ci(PAGES[i].words, q)) {
                o[n] = (struct res){ 1, PAGES[i].name, "Settings" };
                snprintf(o[n].act, sizeof(o[n].act), "settings %s", PAGES[i].page);
                snprintf(o[n++].icon, 24, "settings");
            }
    if (strlen(q) > 1) {
        if (strcmp(files_q, q)) {
            if (!hits) hits = malloc(6 * PATH_MAX);
            snprintf(files_q, sizeof(files_q), "%s", q);
            nhits = 0;
            int left = 4000;
            if (hits) find_files(home_dir(), q, 0, &left);
        }
        for (int i = 0; i < nhits && n < max - 2; i++) {
            const char *b = strrchr(hits[i], '/');
            o[n] = (struct res){ 3, b ? b + 1 : hits[i], hits[i] };
            snprintf(o[n].act, sizeof(o[n].act), "%s", hits[i]);
            n++;
        }
    }
    char w[64];
    snprintf(w, sizeof(w), "%.*s", (int)strcspn(q, " "), q);
    static char title[3][200];
    if (n < max && !strchr(w, '/') && (!access(sfmt("/bin/%s", w), X_OK) || !access(sfmt("/usr/bin/%s", w), X_OK))) {
        snprintf(title[0], 200, "Run “%s”", q);
        o[n] = (struct res){ 5, title[0], "In a terminal" };
        snprintf(o[n].act, sizeof(o[n].act), "%s", q);
        snprintf(o[n++].icon, 24, "terminal");
    }
    if (n < max && strlen(q) > 2) {
        snprintf(title[2], 200, "Ask the assistant: “%s”", q);
        o[n] = (struct res){ 6, title[2], "Vectra OS Assistant" };
        snprintf(o[n].act, sizeof(o[n].act), "%s", q);
        snprintf(o[n++].icon, 24, "assistant");
    }
    if (n < max) {
        snprintf(title[1], 200, "Search the web for “%s”", q);
        o[n] = (struct res){ 4, title[1], "Veil" };
        snprintf(o[n].act, sizeof(o[n].act), "%s", q);
        snprintf(o[n++].icon, 24, "browser");
    }
    return n;
}

static const char *shq(const char *s) {
    static char b[PATH_MAX * 2];
    int n = 0;
    b[n++] = '\'';
    for (; *s && n < (int)sizeof(b) - 6; s++)
        if (*s == '\'') {
            memcpy(b + n, "'\\''", 4);
            n += 4;
        } else b[n++] = *s;
    b[n++] = '\'';
    b[n] = 0;
    return b;
}

static void res_go(const struct res *r) {
    switch (r->kind) {
    case 0:
    case 1: launch_cmd(r->act); break;
    case 2:
        clipboard_set(r->act, -1);
        osd_show("copy", "Copied", -1);
        break;
    case 3: launch_cmd(sfmt("open %s", shq(r->act))); break;
    case 4: launch_cmd(sfmt("browser %s", shq(sfmt("?%s", r->act)))); break;
    case 5: launch_cmd(sfmt("terminal -e %s", shq(r->act))); break;
    case 6: launch_cmd(sfmt("assistant %s", shq(r->act))); break;
    }
    surf_show(pop, false);
}

static void session_menu_do(int k, void *d) {
    (void)d;
    static const int w[] = { 1, 2, 0, 3, 4 };
    if (k == 0) lock_screen();
    else if (k > 0 && k < 5 && w[k]) shell_ask_session(w[k]);
}

static void session_menu(void) {
    shell_menu(
        D.mx, D.my, "lock:Lock\tSuper+L|logout:Log out|-|restart:Restart|power:Power off", session_menu_do, NULL);
}

static void avatar(struct ui *u, struct rect r, const char *name) {
    color a = hsv((name[0] * 37 % 100) / 100.0f, 0.55f, 0.85f);
    disc(u->c, r.x + r.w / 2, r.y + r.h / 2, r.w / 2, mix(a, T.accent, 0.5f));
    char c[8] = "";
    u32 cp;
    int n = utf8_get(name, &cp);
    snprintf(c, sizeof(c), "%.*s", n, name);
    if (cp < 128) *c = toupper(*c);
    text_in(u->c, r, A_CENTER, F_BOLD, r.h * 0.45f, c, RGB(0xFFFFFF));
}

static const char *full_name(void) {
    static char n[96];
    struct passwd *p = getpwnam(D.user);
    snprintf(n, sizeof(n), "%s", p && p->pw_gecos && *p->pw_gecos ? p->pw_gecos : D.user);
    n[strcspn(n, ",")] = 0;
    return n;
}

static void name_under(struct ui *u, struct rect r, const char *s) {  // in two lines when it is long
    struct box o = clip_to(u->c, r);
    text_wrap(u->c, r, A_CENTER, F_REG, 12, s, T.text);
    u->c->clip = o;
}

static void launcher(struct ui *u, struct rect r) {
    struct rect in = inset(r, 18), b = row(&in, 42), foot = cut_bottom(&in, 40);
    icon(u->c, "search", R(b.x + 12, b.y + 12, 18, 18), T.dim);
    round_fill(u->c, b, 12, T.dark ? 0x30000000 : 0x60FFFFFF);
    round_line(u->c, b, 12, 1, T.line);
    icon(u->c, "search", R(b.x + 12, b.y + 12, 18, 18), T.dim);
    struct rect q = b;
    cut_left(&q, 38);
    int ch = textbox(u, q, query, sizeof(query), "Search apps, files, settings, or calculate", E_PLAIN | E_FOCUS);
    if (ch == 1) {
        pick = 0;
        lsc.to = 0;
    }
    row(&in, 12);
    if (*query) {
        static struct res o[16];
        int n = results(o, 16);
        pick = CLAMP(pick, 0, MAX(n - 1, 0));
        struct rect c = scroll_begin(u, in, &lsc);
        if (u->key == KEY_DOWN && n) pick = (pick + 1) % n;
        if (u->key == KEY_UP && n) pick = (pick + n - 1) % n;
        for (int i = 0; i < n; i++) {
            struct rect w = R(c.x, c.y + i * 50, c.w, 47);
            int h = list_row(u, w, (void *)(long)(i + 900), i == pick);
            if (h & H_HOVER && (u->dx || u->dy)) pick = i;
            struct rect ic = R(w.x + 9, w.y + 7, 33, 33);
            if (*o[i].icon) app_icon(u->c, o[i].icon, ic);
            else {
                struct stat s;
                file_icon(u->c, o[i].act, !stat(o[i].act, &s) && S_ISDIR(s.st_mode), ic);
            }
            text_in(u->c, R(w.x + 54, w.y + 4, w.w - 66, 21), A_LEFT, F_MED, 13.5f, o[i].title, T.text);
            text_in(u->c, R(w.x + 54, w.y + 23, w.w - 66, 18), A_LEFT, F_REG, 11.5f, o[i].sub, T.dim);
            if (h & H_CLICK || (ch == 2 && i == pick)) {
                scroll_end(u, in, &lsc, n * 50);
                res_go(&o[i]);
                return;
            }
        }
        scroll_end(u, in, &lsc, n * 50);
    } else {
        static const char *cats[] = { "Internet", "Office", "Productivity", "Media", "Development", "Utilities",
            "System", "Games" };
        struct rect c = scroll_begin(u, in, &lsc);
        float y = 0, cw = c.w / floorf(c.w / 98);
        int per = (int)(c.w / cw + 0.5f);
        for (int k = -1; k < LEN(cats); k++) {
            struct entry e[64];
            int n = 0;
            if (k < 0) {
                struct entry all[64];
                int m = entries(all, 64);
                for (int i = 0; i < m && n < per * 2; i++)
                    if (all[i].pinned) e[n++] = all[i];
            } else
                for (int i = 0; i < napps; i++)
                    if (!strcmp(apps[i].cat, cats[k]) && (strcmp(apps[i].id, "installer") || D.live))
                        snprintf(e[n++].id, 32, "%s", apps[i].id);
            if (!n) continue;
            text_in(u->c, R(c.x + 8, c.y + y, 200, 26), A_LEFT, F_BOLD, 12, k < 0 ? "Pinned" : cats[k], T.dim);
            y += 28;
            for (int i = 0; i < n; i++) {
                struct rect w = R(c.x + i % per * cw, c.y + y + i / per * 102, cw - 4, 98);
                int h = list_row(u, w, (void *)(long)((k + 2) * 100 + i), false);
                app_icon(u->c, e[i].id, R(w.x + (w.w - 46) / 2, w.y + 9, 46, 46));
                const struct app *a = app_find(e[i].id);
                name_under(u, R(w.x + 2, w.y + 59, w.w - 4, 34), a ? a->name : e[i].id);
                if (h & H_CLICK) {
                    launch_cmd(e[i].id);
                    surf_show(pop, false);
                }
                if (h & H_RCLICK) app_menu(e[i].id);
            }
            y += (n + per - 1) / per * 102 + 8;
        }
        scroll_end(u, in, &lsc, y);
        if (ch == 2) {}
    }
    fill(u->c, R(r.x, foot.y - 2, r.w, 1 / u->c->s), T.line);
    foot.y += 6;
    foot.h -= 4;
    avatar(u, R(foot.x, foot.y + 2, 30, 30), full_name());
    text_in(u->c, R(foot.x + 40, foot.y, 300, 34), A_LEFT, F_MED, 13, full_name(), T.text);
    if (icon_button(u, cut_right(&foot, 34), "power", "Power", 0)) session_menu();
    if (icon_button(u, cut_right(&foot, 34), "gear", "Settings", 0)) {
        launch_cmd("settings");
        surf_show(pop, false);
    }
    if (icon_button(u, cut_right(&foot, 34), "folder", "Files", 0)) {
        launch_cmd("files");
        surf_show(pop, false);
    }
}

static bool tile(struct ui *u, struct rect r, const char *ic, const char *name, const char *sub, bool on) {
    int h = ui_hit(u, ui_id(u, name, r.x, r.y), r);
    round_fill(u->c, r, 13, on ? alpha(T.accent, 0.92f) : T.dark ? 0x1CFFFFFF : 0x70FFFFFF);
    if (h & H_HOVER) round_fill(u->c, r, 13, T.hover);
    color c = on ? T.on_accent : T.text;
    icon(u->c, ic, R(r.x + 13, r.y + (r.h - 20) / 2, 20, 20), c);
    text_in(u->c, R(r.x + 43, r.y + 9, r.w - 50, 18), A_LEFT, F_MED, 12.5f, name, c);
    text_in(u->c, R(r.x + 43, r.y + 27, r.w - 50, 16), A_LEFT, F_REG, 11, sub, on ? alpha(T.on_accent, 0.8f) : T.dim);
    return h & H_CLICK;
}

static void quick(struct ui *u, struct rect r) {
    struct rect in = inset(r, 16), h = row(&in, 36);
    avatar(u, R(h.x, h.y + 1, 34, 34), full_name());
    text_in(u->c, R(h.x + 44, h.y, 150, 20), A_LEFT, F_BOLD, 13.5f, full_name(), T.text);
    struct utsname_ {
        int x;
    } unused;
    (void)unused;
    text_in(u->c, R(h.x + 44, h.y + 18, 150, 16), A_LEFT, F_REG, 11.5f,
        D.live ? "Live session" : "VectraOS " VECTRA_VERSION, T.dim);
    if (icon_button(u, cut_right(&h, 34), "power", "Power", 0)) session_menu();
    if (icon_button(u, cut_right(&h, 34), "lock", "Lock", 0)) lock_screen();
    if (icon_button(u, cut_right(&h, 34), "gear", "Settings", 0)) {
        launch_cmd("settings");
        surf_show(pop, false);
    }
    row(&in, 14);
    const struct vx_netif *n = net_best();
    float w = (in.w - 10) / 2;
    for (int i = 0; i < 6; i++) {
        struct rect t = R(in.x + i % 2 * (w + 10), in.y + i / 2 * 64, w, 54);
        switch (i) {
        case 0:
            if (tile(u, t, "ethernet", "Network",
                    !n ? "No adapter"
                        : !n->link ? "Cable unplugged"
                        : n->ip    ? ip_str(n->ip)
                                   : "Connecting…",
                    n && n->link && n->ip)) {
                launch_cmd("settings network");
                surf_show(pop, false);
            }
            break;
        case 1:
            if (tile(u, t, P.dnd ? "bell-off" : "bell", "Do not disturb", P.dnd ? "On" : "Off", P.dnd)) {
                P.dnd = !P.dnd;
                prefs_save();
            }
            break;
        case 2:
            if (tile(u, t, "moon", "Night light", P.night == 1 ? "On" : P.night == 2 ? "At night" : "Off", P.night)) {
                P.night = P.night ? 0 : 1;
                prefs_save();
            }
            break;
        case 3:
            if (tile(u, t, P.dark ? "moon" : "sun", "Dark mode", P.dark ? "On" : "Off", P.dark)) {
                set_dark(!P.dark);
                prefs_save();
            }
            break;
        case 4:
            if (tile(u, t, "g-shot", "Screenshot", "Print", false)) {
                surf_show(pop, false);
                launch_cmd("screenshot");
            }
            break;
        case 5:
            if (tile(u, t, "palette", "Themes", P.theme, false)) {
                surf_show(pop, false);
                launch_cmd("settings themes");
            }
            break;
        }
    }
    in.y += 3 * 64 + 6;
    in.h -= 3 * 64 + 6;
    row(&in, quick_rows(u, in) + 12);
    struct rect s = row(&in, 44);
    float used = st1.mem_total ? (float)(st1.mem_total - st1.mem_free - st1.mem_cached) / st1.mem_total : 0,
          cpu = hist_n ? cpu_hist[(hist_n - 1) % 60] : 0;
    struct rect a = cut_left(&s, s.w / 2 - 8), b;
    cut_left(&s, 16);
    b = s;
    caption(u, R(a.x, a.y, a.w, 18), "Processor", 0);
    caption(u, R(a.x, a.y, a.w, 18), sfmt("%d%%", (int)(cpu * 100 + .5f)), A_RIGHT);
    progress(u, R(a.x, a.y + 24, a.w, 6), cpu);
    caption(u, R(b.x, b.y, b.w, 18), "Memory", 0);
    caption(u, R(b.x, b.y, b.w, 18), size_str(used * (double)st1.mem_total), A_RIGHT);
    progress(u, R(b.x, b.y + 24, b.w, 6), used);
    ui_wake(u, 1);
}

static void month(struct ui *u, struct rect r, int off, bool title) {
    struct tm m = tm_now();
    int today = off ? -1 : m.tm_mday;
    m.tm_mday = 1;
    m.tm_mon += off;
    m.tm_hour = 12;
    m.tm_isdst = -1;
    mktime(&m);
    int first = (m.tm_wday + 6) % 7, days = 31;
    struct tm e = m;
    e.tm_mday = 32;
    mktime(&e);
    days = 32 - e.tm_mday;
    if (title) text_in(u->c, row(&r, 28), A_LEFT, F_BOLD, 14, sfmt("%s %d", MON[m.tm_mon], m.tm_year + 1900), T.text);
    static const char *W[] = { "Mo", "Tu", "We", "Th", "Fr", "Sa", "Su" };
    float cw = r.w / 7, rh = MIN(32, (r.h - 22) / 6);
    for (int i = 0; i < 7; i++) text_in(u->c, R(r.x + i * cw, r.y, cw, 20), A_CENTER, F_MED, 11, W[i], T.faint);
    for (int d = 1; d <= days; d++) {
        int k = first + d - 1;
        struct rect c = R(r.x + k % 7 * cw, r.y + 22 + k / 7 * rh, cw, rh);
        if (d == today) disc(u->c, c.x + cw / 2, c.y + rh / 2, MIN(cw, rh) / 2 - 1, T.accent);
        text_in(u->c, c, A_CENTER, d == today ? F_BOLD : F_REG, 12.5f, sfmt("%d", d),
            d == today      ? T.on_accent
                : k % 7 > 4 ? T.dim
                            : T.text);
    }
}

static void calendar(struct ui *u, struct rect r) {
    struct rect in = inset(r, 18), l = cut_left(&in, in.w - 262), t;
    cut_left(&in, 20);
    t = row(&l, 26);
    text_in(u->c, t, A_LEFT, F_BOLD, 14, "Notifications", T.text);
    if (nnotes && button(u, cut_right(&t, 74), "Clear", B_SMALL | B_GHOST)) nnotes = 0;
    row(&l, 8);
    if (!nnotes) empty_state(u, l, "bell", "All quiet", "New messages show up here.");
    else {
        struct rect c = scroll_begin(u, l, &nsc);
        for (int i = 0; i < nnotes; i++) {
            struct note *n = &notes[nnotes - 1 - i];
            struct rect w = R(c.x, c.y + i * 66, c.w - 8, 60);
            int h = ui_hit(u, 5000 + i, w);
            round_fill(u->c, w, 12, h & H_HOVER ? T.press : T.hover);
            if (app_find(n->icon)) app_icon(u->c, n->icon, R(w.x + 10, w.y + 13, 34, 34));
            else icon(u->c, n->icon, R(w.x + 16, w.y + 19, 22, 22), T.accent);
            struct tm m;
            localtime_r(&n->at, &m);
            text_in(u->c, R(w.x + 54, w.y + 8, w.w - 108, 20), A_LEFT, F_MED, 13, n->title, T.text);
            caption(u, R(w.x + w.w - 58, w.y + 8, 48, 20), sfmt("%02d:%02d", m.tm_hour, m.tm_min), A_RIGHT);
            text_in(u->c, R(w.x + 54, w.y + 29, w.w - 64, 20), A_LEFT, F_REG, 12, n->text, T.dim);
            if (h & H_CLICK) {
                note_open(n);
                surf_show(pop, false);
            }
        }
        scroll_end(u, l, &nsc, nnotes * 66);
    }
    struct tm m = tm_now();
    text_in(u->c, row(&in, 44), A_LEFT, F_MED, 36, time_str(false), T.text);
    text_in(u->c, row(&in, 24), A_LEFT, F_REG, 13, sfmt("%s, %d %s", DAY[m.tm_wday], m.tm_mday, MON[m.tm_mon]), T.dim);
    row(&in, 12);
    struct rect nav = R(in.x + in.w - 60, in.y, 60, 26);
    if (icon_button(u, cut_left(&nav, 28), "chevron-left", NULL, 0)) cal_off--;
    if (icon_button(u, cut_left(&nav, 28), "chevron-right", NULL, 0)) cal_off++;
    struct rect mo = cut_top(&in, 226);
    month(u, mo, cal_off, true);
    if (button(u, R(in.x, in.y + 4, in.w, 30), "calendar|Open Calendar", 0)) {
        launch_cmd("calendar");
        surf_show(pop, false);
    }
}

static void pop_frame(struct ui *u, void *d) {
    (void)d;
    struct rect r = R(0, 0, u->w, u->h);
    pop->glass[0] = r;
    pop->glass_rad[0] = MAX(T.rad + 4, 8);
    pop->nglass = 1;
    if (pop_kind == POP_LAUNCH) launcher(u, r);
    else if (pop_kind == POP_QUICK) quick(u, r);
    else if (pop_kind == POP_CAL) calendar(u, r);
    else parts_page(u, r, pop_kind);
    round_line(u->c, r, MAX(T.rad + 4, 8), 1, T.dark ? 0x30FFFFFF : 0x28000000);
    if (u->key == KEY_ESC && !u->key_used) {
        if (pop_kind == POP_LAUNCH && *query) {
            *query = 0;
            u->tb.id = 0;
            u->focus = 0;
            u->again = true;
            u->key_used = true;
        } else surf_show(pop, false);
    }
}

// ---- panel --------------------------------------------------------------------------------------
static int spot(struct ui *u, struct rect r, const char *id, bool on) {
    int h = ui_hit(u, ui_id(u, id, 0, 0), r);
    if (h & (H_HOVER | H_DOWN) || on) round_fill(u->c, inset2(r, 0, 3), MIN(T.rad_s, 8), on ? T.press : T.hover);
    return h;
}

static int cameras_on, mics_on;  // programs that see or hear the user right now

static void desk_toggle(void) {  // all windows out of the way, and back
    static struct window *l[256];
    static int k;
    bool any = false;
    for (int i = 0; i < D.nwin; i++) any |= win_here(D.win[i]) && !(D.win[i]->flags & W_DIALOG);
    if (any) {
        k = 0;
        for (int i = 0; i < D.nwin; i++)
            if (win_here(D.win[i]) && !(D.win[i]->flags & W_DIALOG)) l[k++] = D.win[i];
        for (int i = 0; i < k; i++) win_minimize(l[i], true);
    } else {
        for (int i = 0; i < k; i++)
            for (int j = 0; j < D.nwin; j++)
                if (D.win[j] == l[i] && l[i]->min) {
                    win_focus(l[i]);
                    break;
                }
        k = 0;
    }
}

static void bars(struct ui *u, struct rect c) {  // processor and memory, two little columns
    float used = st1.mem_total ? (float)(st1.mem_total - st1.mem_free - st1.mem_cached) / st1.mem_total : 0,
          v[2] = { hist_n ? cpu_hist[(hist_n - 1) % 60] : 0, used };
    struct rect b = center(c, 18, 16);
    for (int i = 0; i < 2; i++) {
        struct rect k = R(b.x + i * 11, b.y, 7, 16);
        round_fill(u->c, k, 2, alpha(T.dim, 0.3f));
        float h = 16 * clampf(v[i], 0.06f, 1);
        round_fill(u->c, R(k.x, k.y + 16 - h, 7, h), 2, v[i] > 0.9f ? T.bad : i ? T.good : T.accent);
    }
    tooltip(u, c, sfmt("Processor %d%%, memory %d%%", (int)(v[0] * 100 + 0.5f), (int)(v[1] * 100 + 0.5f)));
}

// from the right (or the bottom); returns the used length, which is all that it does without u
static float tray(struct ui *u, struct rect r, bool vertical) {
    float used = 0, sz = vertical ? 34 : 30;
    int h, open = pop->on ? pop_kind : 0;
    const struct vx_netif *n = net_best();
    struct rect c;
#define CELL(k)                                                                                                       \
    (used += (k), c = vertical ? R(r.x + (r.w - 40) / 2, r.y + r.h - used, 40, k) : R(r.x + r.w - used, r.y, k, r.h), \
        u != NULL)
#define SIGN(name, col) icon(u->c, name, center(c, 16, 16), col)
    if (P.parts & PART_BELL && CELL(sz)) {
        h = spot(u, c, "bell", false);
        SIGN(P.dnd ? "bell-off" : "bell", T.text);
        if (unseen && !P.dnd) disc(u->c, c.x + c.w / 2 + 6, c.y + c.h / 2 - 6, 4, T.accent);
        if (h & H_PRESS) pop_click(POP_CAL);
        tooltip(u, c, unseen ? "New messages" : "Notifications");
    }
    if (P.parts & PART_POWER && power.percent >= 0 && CELL(vertical ? 34 : P.battery_text ? 68 : 36)) {
        h = spot(u, c, "battery", open == POP_POWER);
        bool t = P.battery_text && !vertical;
        battery_draw(u->c, t ? R(c.x + 7, c.y, 24, c.h) : center(c, 24, c.h), T.text);
        if (t) text_in(u->c, R(c.x + 34, c.y, 32, c.h), A_LEFT, F_MED, 12, sfmt("%d%%", power.percent), T.text);
        if (h & H_PRESS) pop_click(POP_POWER);
        if (h & H_HOVER && u->wheel) brightness_change(u->wheel < 0 ? 5 : -5);
        tooltip(u, c, power_text());
    }
    if (CELL(34)) {
        h = spot(u, c, "quick", open == POP_QUICK);
        SIGN(n && n->link ? "ethernet" : "globe", n && n->link && n->ip ? T.text : T.faint);
        if (h & H_PRESS) pop_click(POP_QUICK);
        tooltip(u, c, n && n->link && n->ip ? "Connected" : "Not connected");
    }
    if (P.parts & PART_SOUND && have_audio && CELL(sz)) {
        h = spot(u, c, "sound", open == POP_SOUND);
        SIGN(vol_icon(), T.text);
        if (h & H_PRESS) pop_click(POP_SOUND);
        if (h & H_HOVER && u->wheel) volume_change(u->wheel < 0 ? 5 : -5);
        tooltip(u, c, vol.muted ? "Muted" : sfmt("Volume %u%%", vol.volume));
    }
    if (P.parts & PART_CLIP && CELL(sz)) {
        h = spot(u, c, "clips", open == POP_CLIP);
        SIGN("paste", T.text);
        if (h & H_PRESS) pop_click(POP_CLIP);
        tooltip(u, c, "Clipboard   Super+V");
    }
    if (P.parts & PART_NIGHT && CELL(sz)) {
        h = spot(u, c, "night", P.night);
        SIGN("moon", P.night ? T.accent : T.text);
        if (h & H_CLICK) {
            P.night = !P.night;
            prefs_save();
        }
        tooltip(u, c, "Night light");
    }
    if (P.parts & PART_SHOT && CELL(sz)) {
        h = spot(u, c, "shot", false);
        SIGN("g-shot", T.text);
        if (h & H_CLICK) launch_cmd("screenshot");
        tooltip(u, c, "Screenshot");
    }
    if (P.parts & PART_DESK && CELL(sz)) {
        h = spot(u, c, "desk", false);
        SIGN("display", T.text);
        if (h & H_CLICK) desk_toggle();
        tooltip(u, c, "Show the desktop   Super+D");
    }
    if (strchr(P.keymaps, ' ') && CELL(34)) {
        h = spot(u, c, "keys", false);
        char id[16];
        snprintf(id, sizeof(id), "%s", P.keymap);
        for (char *p = id; *p; p++) *p = toupper(*p);
        text_in(u->c, c, A_CENTER, F_MED, 11.5f, id, T.text);
        if (h & H_CLICK) shell_key(57, M_SUPER, ' ', true);
        tooltip(u, c, keymap_title(P.keymap));
    }
    if (P.parts & PART_CAPS && D.mods & M_CAPS && CELL(28)) {
        struct rect k = center(c, 18, 18);
        round_fill(u->c, k, 5, T.accent);
        text_in(u->c, k, A_CENTER, F_BOLD, 11.5f, "A", T.on_accent);
        tooltip(u, c, "Caps Lock is on");
    }
    struct client *m = P.parts & PART_PLAYER ? player_now() : NULL;
    if (m && CELL(sz)) {
        h = spot(u, c, "player", false);
        SIGN(m->med == 1 ? "pause" : "play", T.text);
        if (h & H_CLICK) media_send(m, MEDIA_PLAY, 0);
        if (h & H_RCLICK) pop_click(POP_SOUND);
        if (h & H_HOVER && u->wheel && m->med_tracks) media_send(m, u->wheel < 0 ? MEDIA_NEXT : MEDIA_PREV, 0);
        tooltip(u, c, m->med_title);
    }
    if (P.parts & PART_METER && CELL(32)) {
        if (spot(u, c, "meter", false) & H_CLICK) launch_cmd("monitor");
        bars(u, c);
    }
    // somebody is looking at the screen, sees or hears
    if (D.captured > 0 && D.t - D.captured < 2 && CELL(28)) {
        h = spot(u, c, "rec", false);
        disc(u->c, c.x + c.w / 2, c.y + c.h / 2, 5, T.bad);
        ring(u->c, c.x + c.w / 2, c.y + c.h / 2, 8, 1.2f, alpha(T.bad, 0.5f));
        if (h & H_CLICK) launch_cmd("recorder");
        tooltip(u, c, "The screen is being recorded");
        ui_wake(u, 1);
    }
    if (cameras_on && CELL(28)) {
        spot(u, c, "cam", false);
        SIGN("camera", T.good);
        tooltip(u, c, "The camera is on");
    }
    if (mics_on && CELL(28)) {
        spot(u, c, "mic", false);
        SIGN("mic", T.good);
        tooltip(u, c, "The microphone is on");
    }
#undef CELL
#undef SIGN
    return used;
}

static float pills(struct ui *u, float x, float cy, bool vertical) {  // workspaces
    float at = x;
    if (P.workspaces < 2) return 0;
    for (int i = 0; i < P.workspaces; i++) {
        bool on = i == D.ws, busy = false;
        for (int k = 0; k < D.nwin; k++) busy |= D.win[k]->ws == i && D.win[k]->shown;
        float a = ui_anim(u, 7000 + i, on ? 1 : 0, 14), l = 8 + 12 * a;
        struct rect r = vertical ? R(cy - 4, at, 8, l) : R(at, cy - 4, l, 8),
                    hit = vertical ? R(cy - 14, at - 4, 28, l + 8) : R(at - 4, cy - 14, l + 8, 28);
        round_fill(u->c, r, 4, on ? T.accent : busy ? T.dim : alpha(T.dim, 0.35f));
        NOTE("card\t%d workspace %d", on, i + 1);
        if (ui_hit(u, 7100 + i, hit) & H_CLICK) ws_go(i);
        at += l + 7;
    }
    return at - x;
}

static bool clock_spot(struct ui *u, struct rect r, const char *t, int font, float size) {
    int h = spot(u, r, "clock", pop->on && pop_kind == POP_CAL);
    text_in(u->c, r, A_CENTER, font, size, t, T.text);
    if (h & H_PRESS) pop_click(POP_CAL);
    return h;
}

static void task_buttons(struct ui *u, struct rect r) {
    struct entry e[64];
    int n = entries(e, 64);
    float w = MIN(46, r.w / MAX(n, 1));
    for (int i = 0; i < n; i++) {
        struct rect c = R(r.x + i * w, r.y, w, r.h);
        int h = ui_hit(u, ui_id(u, e[i].id, 0, 0), c);
        float hv = ui_anim(u, ui_id(u, e[i].id, 1, 0), h & H_HOVER ? 1 : 0, 18);
        struct rect k = inset2(c, 2, 4);
        if (e[i].focused) round_fill(u->c, k, MIN(T.rad_s, 9), T.press);
        if (hv > 0) round_fill(u->c, k, MIN(T.rad_s, 9), alpha(T.hover, hv));
        app_icon(u->c, e[i].id, center(c, 30 + hv * 2, 30 + hv * 2));
        if (e[i].count)
            round_fill(u->c,
                R(c.x + c.w / 2 - (e[i].focused ? 9 : 3), P.panel_side ? c.y + 1 : c.y + c.h - 4, e[i].focused ? 18 : 6,
                    3),
                1.5f, e[i].focused ? T.accent : T.dim);
        if (h & H_CLICK) app_click(e[i].id);
        if (h & H_RCLICK) app_menu(e[i].id);
    }
}

static void panel_frame(struct ui *u, void *d) {
    (void)d;
    struct rect r = R(0, 0, u->w, u->h);
    struct surf *s = panel;
    s->nglass = 1;
    s->glass[0] = r;
    s->glass_rad[0] = 0;
    float H = u->h;
    bool sec = P.clock_sec;
    color edge = T.dark ? 0x18FFFFFF : 0x18000000;
    bool lon = pop->on && pop_kind == POP_LAUNCH;
    if (P.panel == 1) {  // taskbar
        fill(u->c, R(0, P.panel_side ? H - 1 / u->c->s : 0, u->w, 1 / u->c->s), edge);
        struct rect b = R(6, 0, 46, H);
        if (spot(u, b, "start", lon) & H_PRESS) pop_click(POP_LAUNCH);
        logo(u->c, center(b, 24, 24), T.accent, mix(T.accent, RGB(0x22D3EE), 0.7f));
        float x = 60 + pills(u, 64, H / 2, false) + 8;
        float c = MAX(text_w(F_MED, 13, time_str(sec)), text_w(F_REG, 11.5f, date_str(0))) + 22;
        struct rect k = R(u->w - c - 6, 0, c, H);
        int h = spot(u, k, "clock", pop->on && pop_kind == POP_CAL);
        text_in(u->c, R(k.x, k.y + 5, c, 18), A_CENTER, F_MED, 13, time_str(sec), T.text);
        text_in(u->c, R(k.x, k.y + 23, c, 16), A_CENTER, F_REG, 11.5f, date_str(0), T.dim);
        if (h & H_PRESS) pop_click(POP_CAL);
        float t = tray(u, R(0, 0, k.x - 4, H), false);
        task_buttons(u, R(x, 0, k.x - 4 - t - x - 8, H));
    } else if (P.panel == 2) {  // island
        s->glass_rad[0] = H / 2;
        round_line(u->c, r, H / 2, 1, edge);
        struct rect b = R(6, 0, 34, H);
        if (spot(u, b, "start", lon) & H_PRESS) pop_click(POP_LAUNCH);
        logo(u->c, center(b, 17, 17), T.accent, mix(T.accent, RGB(0x22D3EE), 0.7f));
        float x = 50 + pills(u, 50, H / 2, false) + 8, t = tray(u, R(0, 0, u->w - 10, H), false);
        clock_spot(u, R(x, 0, u->w - 10 - t - x - 6, H), sfmt("%s   %s", date_str(0), time_str(sec)), F_MED, 13);
    } else if (P.panel == 3) {  // everything in one column
        fill(u->c, R(P.panel_side ? 0 : u->w - 1 / u->c->s, 0, 1 / u->c->s, H), edge);
        struct rect b = R(6, 8, u->w - 12, 44);
        if (spot(u, b, "start", lon) & H_PRESS) pop_click(POP_LAUNCH);
        logo(u->c, center(b, 26, 26), T.accent, mix(T.accent, RGB(0x22D3EE), 0.7f));
        float y = 62 + pills(u, 62, u->w / 2, true) + 6;
        struct rect k = R(4, H - 52, u->w - 8, 46);
        struct tm m = tm_now();
        int h = spot(u, k, "clock", pop->on && pop_kind == POP_CAL);
        text_in(u->c, R(k.x, k.y + 5, k.w, 19), A_CENTER, F_BOLD, 14,
            sfmt("%02d", P.clock24 ? m.tm_hour : (m.tm_hour + 11) % 12 + 1), T.text);
        text_in(u->c, R(k.x, k.y + 22, k.w, 19), A_CENTER, F_REG, 14, sfmt("%02d", m.tm_min), T.text);
        if (h & H_PRESS) pop_click(POP_CAL);
        float t = tray(u, R(0, 0, u->w, H - 56), true);
        struct entry e[64];
        int n = entries(e, 64);
        float room = H - 56 - t - y - 8, sz = MIN(CLAMP(P.dock_size, 32, u->w - 16), room / MAX(n, 1) - 8);
        for (int i = 0; i < n; i++) {
            struct rect c = R(0, y + i * (sz + 8), u->w, sz + 8);
            int g = ui_hit(u, ui_id(u, e[i].id, 0, 0), c);
            float hv = ui_anim(u, ui_id(u, e[i].id, 1, 0), g & H_HOVER ? 1 : 0, 18);
            app_icon(u->c, e[i].id, center(c, sz + hv * 4 - 2, sz + hv * 4 - 2));
            if (e[i].count)
                round_fill(u->c,
                    R(P.panel_side ? u->w - 5 : 2, c.y + c.h / 2 - (e[i].focused ? 9 : 3), 3, e[i].focused ? 18 : 6),
                    1.5f, e[i].focused ? T.accent : T.dim);
            if (g & H_CLICK) app_click(e[i].id);
            if (g & H_RCLICK) app_menu(e[i].id);
        }
    } else {  // thin bar at the top
        fill(u->c, R(0, H - 1 / u->c->s, u->w, 1 / u->c->s), edge);
        struct rect b = R(6, 0, 34, H);
        if (spot(u, b, "start", lon) & H_PRESS) pop_click(POP_LAUNCH);
        logo(u->c, center(b, 16, 16), T.accent, mix(T.accent, RGB(0x22D3EE), 0.7f));
        float x = 50 + pills(u, 50, H / 2, false) + 10;
        const struct app *a = D.focus ? app_find(D.focus->app) : NULL;
        const char *t = a ? a->name : D.focus ? D.focus->title : "Desktop";
        float w = text_w(F_BOLD, 13, t) + 16;
        struct rect n = R(x, 0, w, H);
        int h = spot(u, n, "appname", false);
        text_in(u->c, n, A_CENTER, F_BOLD, 13, t, T.text);
        if (h & H_CLICK && menu_shut) menu_shut = 0;
        else if (h & (H_CLICK | H_RCLICK)) {
            menu_x = n.x;
            menu_y = H + 5;
            if (D.focus) shell_window_menu(D.focus);
            else shell_desktop_click(2, false);
            menu_y = 0;
            menu_tag = 1;
        }
        const char *cl = sfmt("%s   %s", date_str(0), time_str(sec));
        float cw = text_w(F_MED, 13, cl) + 24;
        clock_spot(u, R((u->w - cw) / 2, 0, cw, H), cl, F_MED, 13);
        tray(u, R(0, 0, u->w - 8, H), false);
    }
}

// ---- dock ---------------------------------------------------------------------------------------
static bool dock_out = true;
static float dock_y;

static struct {
    char id[32];
    float x;
} dspot[64];

static int ndspot;

static void dock_frame(struct ui *u, void *d) {
    (void)d;
    struct entry e[64];
    int n = entries(e, 64);
    float sz = CLAMP(P.dock_size, 32, 80), pad = 7, gap = 6, H = sz + 14, top = u->h - H - 8;
    bool in = inside(R(dock->hit[0].x, top - 4, dock->hit[0].w, H + 12), u->mx, u->my);
    static struct rect last;
    in = inside(R(last.x, last.y - 4, last.w, last.h + 12), u->mx, u->my);
    float amp = P.dock_zoom ? ui_anim(u, 9001, in && !menu_s->on ? 1 : 0, 14) : 0;
    int first = -1;
    for (int i = 0; i < n; i++)
        if (!e[i].pinned) {
            first = i;
            break;
        }
    int total = n + 1;
    float base = total * (sz + gap) - gap + (first >= 0 ? 13 : 0), k[65], w = 0, bx = (u->w - base) / 2;
    for (int i = 0; i < total; i++) {
        float cx = bx + i * (sz + gap) + sz / 2 + (first >= 0 && i > first ? 13 : 0),
              dist = fabsf(u->mx - cx) / (sz * 2.1f);
        k[i] = 1 + 0.42f * amp * smooth(1 - dist);
        w += sz * k[i] + (i ? gap : 0);
    }
    if (first >= 0) w += 13;
    float x = (u->w - w) / 2;
    struct rect bar = R(x - pad, top, w + 2 * pad, H);
    last = bar;
    dock->glass[0] = bar;
    dock->glass_rad[0] = MIN(T.rad + 8, H / 2);
    dock->nglass = 1;
    dock->hit[0] = R(bar.x, bar.y, bar.w, bar.h + 8);
    dock->nhit = 1;
    round_line(u->c, bar, MIN(T.rad + 8, H / 2), 1, T.dark ? 0x26FFFFFF : 0x40FFFFFF);
    ndspot = 0;
    const char *tip = NULL;
    float tipx = 0, tipy = 0;
    for (int i = 0; i < total; i++) {
        bool start = i == 0;
        struct entry *a = start ? NULL : &e[i - 1];
        if (a && i - 1 == first) {
            fill(u->c, R(x + 6, top + 12, 1, H - 24), T.line);
            x += 13;
        }
        float s = sz * k[i];
        struct rect c = R(x, top + H - 7 - s, s, s);
        u64 id = ui_id(u, start ? "start" : a->id, 0, 0);
        int h = ui_hit(u, id, R(x - gap / 2, MIN(c.y, top), s + gap, u->h - MIN(c.y, top)));
        if (a && ndspot < 64) {
            snprintf(dspot[ndspot].id, 32, "%s", a->id);
            dspot[ndspot++].x = c.x + s / 2;
        }
        if (h & H_DOWN && h & H_HOVER) c = inset(c, s * 0.04f);
        if (start) {
            squircle(u->c, c, 4.6f, T.dark ? RGB(0x2B2F3D) : RGB(0xFFFFFF), T.dark ? RGB(0x171923) : RGB(0xE4E8F2));
            logo(u->c, center(c, s * 0.56f, s * 0.56f), T.accent, mix(T.accent, RGB(0x22D3EE), 0.7f));
        } else app_icon(u->c, a->id, c);
        if (a && a->count) {
            int m = MIN(a->count, 3);
            for (int j = 0; j < m; j++)
                disc(u->c, x + s / 2 + (j - (m - 1) / 2.0f) * 6, top + H - 3.2f, 1.9f, a->focused ? T.accent : T.dim);
        }
        if (h & H_HOVER && !menu_s->on) {
            const struct app *p = a ? app_find(a->id) : NULL;
            tip = start ? "Apps" : p ? p->name : a->id;
            tipx = x + s / 2;
            tipy = MIN(c.y, top);
        }
        if (h & H_CLICK) {
            if (start) pop_click(POP_LAUNCH);
            else app_click(a->id);
        }
        if (h & H_RCLICK && a) app_menu(a->id);
        x += s + gap;
    }
    if (tip) {
        float tw = text_w(F_MED, 12.5f, tip) + 20;
        struct rect t = R(tipx - tw / 2, tipy - 34, tw, 26);
        round_fill(u->c, t, 8, T.dark ? RGB(0x2B2F3C) : RGB(0x262B38));
        text_in(u->c, t, A_CENTER, F_MED, 12.5f, tip, RGB(0xFFFFFF));
    }
    dock->vis = R(bar.x - 60, 0, bar.w + 120, u->h);
}

struct rect shell_dock_spot(const char *app) {
    float cx = SW / 2, y = SH - 40;
    if (has_dock() && P.panel != 3)
        for (int i = 0; i < ndspot; i++)
            if (!strcmp(dspot[i].id, app)) cx = dock->x / D.s + dspot[i].x;
    if (P.panel == 1 && P.panel_side) y = 10;
    if (P.panel == 3) {
        cx = P.panel_side ? SW - 30 : 30;
        y = SH / 2;
    }
    float z = 40;
    return R((cx - z / 2) * D.s, (y - z / 2) * D.s, z * D.s, z * D.s);
}

static void dock_place(void) {
    float H = dock_h() + 8 + 56, w = SW;
    dock_y = SH - H;
    surf_place(dock, 0, dock_y + (dock_out ? 0 : dock_h() + 14), w, H);
}

static bool dock_covered(void) {
    float top = (SH - dock_h() - 8) * D.s;
    for (int i = 0; i < D.nwin; i++)
        if (win_here(D.win[i]) && D.win[i]->ws == D.ws && D.win[i]->y + D.win[i]->h > top) return true;
    return false;
}

void shell_pointer(void) {
    static bool in_corner;
    bool c = P.hot_corner && D.mx < 2 && D.my < 2;
    if (c && !in_corner && !D.locked && !(D.focus && D.focus->full)) {
        if (over_->on) surf_show(over_, false);
        else shell_key(17, M_SUPER, 'w', true);
    }
    in_corner = c;
    if (!has_dock() || P.panel == 3) return;
    bool want = !P.panel_hide || !dock_covered() || D.my >= D.h - 2 ||
        (dock_out && D.my > (SH - dock_h() - 14) * D.s &&
            inside(dock->hit[0], (D.mx - dock->x) / D.s, dock->hit[0].y + 1)) ||
        (pop->on && pop_kind == POP_LAUNCH);
    if (want != dock_out) {
        dock_out = want;
        surf_show(dock, want);
    }
}

// ---- desktop: icons and widgets -----------------------------------------------------------------
struct dicon {
    char name[128], path[PATH_MAX], icon[24];
};

static struct dicon *di;
static int ndi, di_sel = -1;
static struct timespec di_seen;
static int eye = -1;  // looks at the folders that the desktop shows something of

int shell_eye(void) { return eye; }

static struct timespec changed_at(const char *path) {
    struct stat s;
    return stat(path, &s) ? (struct timespec){ 0 } : s.st_mtim;
}

static bool same_time(struct timespec a, struct timespec b) { return a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec; }

static void icons_read(void) {
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/Desktop", home_dir());
    free(di);
    di = calloc(64, sizeof(*di));
    ndi = 0;
    di_seen = changed_at(dir);
    int f = folder_eye(eye, dir);
    if (eye < 0) eye = f;
    snprintf(di[ndi].name, 128, "Home");
    snprintf(di[ndi].path, PATH_MAX, "%s", home_dir());
    snprintf(di[ndi++].icon, 24, "home");
    if (D.live) {
        snprintf(di[ndi].name, 128, "Install VectraOS");
        snprintf(di[ndi].path, PATH_MAX, "installer");
        snprintf(di[ndi++].icon, 24, "@installer");
    }
    snprintf(di[ndi].name, 128, "Trash");
    snprintf(di[ndi].path, PATH_MAX, "files trash:");
    snprintf(di[ndi++].icon, 24, "trash");
    struct dirent **e;
    int n = scandir(dir, &e, NULL, alphasort);
    for (int i = 0; i < n; i++) {
        if (*e[i]->d_name != '.' && ndi < 64) {
            snprintf(di[ndi].name, 128, "%s", e[i]->d_name);
            snprintf(di[ndi++].path, PATH_MAX, "%s/%s", dir, e[i]->d_name);
        }
        free(e[i]);
    }
    if (n >= 0) free(e);
}

static void icon_open(int i) {
    if (i < 0 || i >= ndi) return;
    if (di[i].path[0] == '/') launch_cmd(sfmt("open %s", shq(di[i].path)));
    else launch_cmd(di[i].path);
}

static void icon_menu_do(int k, void *d) {
    int i = (int)(long)d;
    if (k == 0) icon_open(i);
    else if (k == 2 && i < ndi && di[i].path[0] == '/') { launch_cmd(sfmt("files --trash %s", shq(di[i].path))); }
}

static void soft_text(struct canvas *c, struct rect r, int al, int font, float size, const char *s) {
    for (int i = 0; i < 4; i++)
        text_in(
            c, R(r.x + (i & 1 ? 1 : -1) * 0.7f, r.y + (i & 2 ? 1.6f : 0.2f), r.w, r.h), al, font, size, s, 0x50000000);
    text_in(c, r, al, font, size, s, RGB(0xFFFFFF));
}

static void icons_frame(struct ui *u, void *d) {
    (void)d;
    int per = MAX(1, (int)(u->h / 96));
    icons_s->nhit = 0;
    bool any = false;
    for (int i = 0; i < ndi; i++) {
        struct rect c = R(i / per * 96, i % per * 96, 92, 92);
        if (i % per == 0) {
            if (icons_s->nhit < LEN(icons_s->hit))
                icons_s->hit[icons_s->nhit++] = R(c.x, 0, 92, MIN(ndi - i, per) * 96 - 4);
            else icons_s->hit[LEN(icons_s->hit) - 1].w = c.x + 92 - icons_s->hit[LEN(icons_s->hit) - 1].x;
        }
        NOTE("icon\t%s", di[i].name);
        int h = ui_hit(u, 100 + i, c);
        if (di_sel == i) round_fill(u->c, c, 10, alpha(T.accent, 0.38f));
        if (h & H_HOVER) round_fill(u->c, c, 10, 0x26FFFFFF);
        struct rect q = R(c.x + 22, c.y + 8, 48, 48);
        if (*di[i].icon == '@') app_icon(u->c, di[i].icon + 1, q);
        else if (*di[i].icon) {
            if (!strcmp(di[i].icon, "home")) file_icon(u->c, di[i].path, true, q);
            else {
                round_fill(u->c, inset(q, 4), 11, 0x70101218);
                icon(u->c, di[i].icon, inset(q, 12), RGB(0xFFFFFF));
            }
        } else {
            struct stat s;
            file_icon(u->c, di[i].path, !stat(di[i].path, &s) && S_ISDIR(s.st_mode), q);
        }
        soft_text(u->c, R(c.x + 2, c.y + 60, 88, 24), A_CENTER, F_MED, 12, di[i].name);
        if (h & H_PRESS) {
            di_sel = i;
            any = true;
        }
        if (h & H_DBL) icon_open(i);
        if (h & H_RCLICK) {
            di_sel = i;
            any = true;
            bool f = di[i].path[0] == '/' && strcmp(di[i].path, home_dir());
            shell_menu(D.mx, D.my, f ? "external:Open|-|trash:Move to the trash" : "external:Open", icon_menu_do,
                (void *)(long)i);
        }
    }
    if (u->pressed && !any) di_sel = -1;
    if (u->rpressed && !any) shell_desktop_click(2, false);
}

static void desk_menu_do(int k, void *d) {
    (void)d;
    switch (k) {
    case 0: launch_cmd("settings wallpaper"); break;
    case 1: launch_cmd("settings themes"); break;
    case 2: launch_cmd("settings widgets"); break;
    case 3: launch_cmd("settings display"); break;
    case 5: {
        char p[PATH_MAX];
        for (int i = 0; i < 100; i++) {
            snprintf(p, sizeof(p), i ? "%s/Desktop/New folder %d" : "%s/Desktop/New folder", home_dir(), i + 1);
            if (!mkdirs(sfmt("%s/Desktop", home_dir())) && !mkdir(p, 0755)) break;
        }
        icons_read();
        shell_layout();
        surf_touch(icons_s);
        break;
    }
    case 6: launch_cmd(sfmt("terminal %s", shq(sfmt("%s", home_dir())))); break;
    case 7: launch_cmd("files"); break;
    }
}

void shell_desktop_click(int b, bool dbl) {
    (void)dbl;
    if (di_sel >= 0) {
        di_sel = -1;
        surf_touch(icons_s);
    }
    if (b == 2)
        shell_menu(D.mx, D.my,
            "wallpaper:Change wallpaper|palette:Themes|grid:Widgets|display:Display settings|-|folder-plus:New folder|terminal:Open terminal|folder:Open files",
            desk_menu_do, NULL);
}

static const struct {
    float w, h;
    const char *id;
} WID[] = { { 300, 118, "clock" }, { 260, 250, "calendar" }, { 260, 132, "system" }, { 190, 190, "analog" },
    { 260, 170, "note" }, { 260, 84, "disk" }, { 300, 108, "player" }, { 260, 92, "battery" }, { 260, 190, "clips" },
    { 260, 132, "speed" }, { 260, 152, "world" }, { 300, 128, "quote" }, { 260, 112, "water" }, { 260, 190, "tasks" },
    { 260, 176, "photo" }, { 260, 96, "moon" }, { 260, 128, "passed" } };

static struct {
    int k;
    float dx, dy;
    bool moved;
} drag = { -1 };

static void wid_save(int k, float x, float y) {
    char o[sizeof(P.widget_pos) + 40] = "", p[sizeof(P.widget_pos)], *sv;
    snprintf(p, sizeof(p), "%s", P.widget_pos);
    for (char *w = strtok_r(p, " ", &sv); w; w = strtok_r(NULL, " ", &sv))
        if (strncmp(w, WID[k].id, strlen(WID[k].id))) {
            strcat(o, w);
            strcat(o, " ");
        }
    snprintf(o + strlen(o), sizeof(o) - strlen(o), "%s:%d,%d", WID[k].id, (int)x, (int)y);
    snprintf(P.widget_pos, sizeof(P.widget_pos), "%s", o);
}

static void wid_menu_do(int k, void *d) {
    if (k == 0) {
        P.widgets &= ~(1 << (int)(long)d);
        prefs_save();
    } else launch_cmd("settings widgets");
}

// h: what ui_hit() said of the widget or of a part of it. True: it was moved, so this is not a click
bool widget_drag(struct ui *u, int k, int h) {
    struct surf *s = wid[k];
    if (h & H_PRESS) {
        drag.k = k;
        drag.dx = u->mx;
        drag.dy = u->my;
        drag.moved = false;
    }
    if (h & H_DOWN && drag.k == k) {
        float nx = clampf(D.mx / D.s - drag.dx, 0, SW - u->w), ny = clampf(D.my / D.s - drag.dy, 0, SH - u->h);
        drag.moved |= fabsf(nx - s->x / D.s) > 3 || fabsf(ny - s->y / D.s) > 3;
        if (drag.moved) surf_place(s, nx, ny, u->w, u->h);
    }
    if (h & H_CLICK && drag.k == k) {
        drag.k = -1;
        if (drag.moved) {  // from now on all of them stay where they are
            for (int i = 0; i < LEN(WID); i++)
                if (wid[i]->on) wid_save(i, wid[i]->x / D.s, wid[i]->y / D.s);
            prefs_save();
        }
        return drag.moved;
    }
    return false;
}

static void widget_frame(struct ui *u, void *d) {
    int k = (int)(long)d;
    struct surf *s = wid[k];
    struct rect r = R(0, 0, u->w, u->h);
    NOTE("widget\t%s", WID[k].id);
    int h = ui_hit(u, 1, r);
    struct tm m = tm_now();
    widget_drag(u, k, h);
    if (h & H_RCLICK) shell_menu(D.mx, D.my, "close:Remove this widget|grid:Widget settings", wid_menu_do, d);
    if (k == W_CLOCK) {
        soft_text(u->c, R(0, 0, u->w, 80), A_RIGHT, F_MED, 68, time_str(false));
        soft_text(u->c, R(0, 82, u->w - 3, 26), A_RIGHT, F_MED, 17, date_str(1));
        return;
    }
    if (k == W_ANALOG) {
        float c = u->w / 2, rr = c - 4, a;
        s->glass[0] = R(4, 4, 2 * rr, 2 * rr);
        s->glass_rad[0] = rr;
        s->nglass = 1;
        ring(u->c, c, c, rr, 1.5f, 0x40FFFFFF);
        for (int i = 0; i < 12; i++) {
            a = i * (float)M_PI / 6;
            line(u->c, c + sinf(a) * (rr - 8), c - cosf(a) * (rr - 8), c + sinf(a) * (rr - (i % 3 ? 13 : 18)),
                c - cosf(a) * (rr - (i % 3 ? 13 : 18)), i % 3 ? 1.5f : 3, T.text);
        }
        a = (m.tm_hour % 12 + m.tm_min / 60.0f) * (float)M_PI / 6;
        line(u->c, c, c, c + sinf(a) * rr * 0.5f, c - cosf(a) * rr * 0.5f, 5, T.text);
        a = (m.tm_min + m.tm_sec / 60.0f) * (float)M_PI / 30;
        line(u->c, c, c, c + sinf(a) * rr * 0.75f, c - cosf(a) * rr * 0.75f, 3.5f, T.text);
        a = m.tm_sec * (float)M_PI / 30;
        line(
            u->c, c - sinf(a) * 12, c + cosf(a) * 12, c + sinf(a) * rr * 0.8f, c - cosf(a) * rr * 0.8f, 1.5f, T.accent);
        disc(u->c, c, c, 4.5f, T.accent);
        ui_wake(u, 1);
        return;
    }
    s->glass[0] = r;
    s->glass_rad[0] = 18;
    s->nglass = 1;
    round_line(u->c, r, 18, 1, T.dark ? 0x20FFFFFF : 0x30FFFFFF);
    struct rect in = inset(r, 16);
    if (k == W_CALENDAR) month(u, in, 0, true);
    else if (k == W_SYSTEM) {
        float used = st1.mem_total ? (float)(st1.mem_total - st1.mem_free - st1.mem_cached) / st1.mem_total : 0,
              cpu = hist_n ? cpu_hist[(hist_n - 1) % 60] : 0;
        struct rect a = cut_left(&in, in.w / 2 - 8), b;
        cut_left(&in, 16);
        b = in;
        int st = hist_n > 60 ? hist_n % 60 : 0;
        caption(u, row(&a, 18), "Processor", 0);
        text_in(u->c, row(&a, 30), A_LEFT, F_BOLD, 22, sfmt("%d%%", (int)(cpu * 100 + .5f)), T.text);
        graph(u, R(a.x, a.y + 6, a.w, a.h - 6), cpu_hist, MIN(hist_n, 60), st, 1, T.accent);
        caption(u, row(&b, 18), "Memory", 0);
        text_in(u->c, row(&b, 30), A_LEFT, F_BOLD, 22, size_str(used * (double)st1.mem_total), T.text);
        graph(u, R(b.x, b.y + 6, b.w, b.h - 6), mem_hist, MIN(hist_n, 60), st, 1, T.good);
    } else if (k == W_NOTE) {
        static char *t;
        static struct timespec at;
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/Documents/Notes", home_dir());
        struct stat q;
        struct timespec best = { 0 };
        char bp[PATH_MAX] = "";
        DIR *dd = opendir(p);
        struct dirent *e;
        while (dd && (e = readdir(dd))) {
            char f[PATH_MAX];
            if (*e->d_name == '.' || snprintf(f, sizeof(f), "%s/%s", p, e->d_name) >= (int)sizeof(f) || stat(f, &q) ||
                !S_ISREG(q.st_mode))
                continue;
            if (q.st_mtim.tv_sec > best.tv_sec ||
                (q.st_mtim.tv_sec == best.tv_sec && q.st_mtim.tv_nsec > best.tv_nsec)) {
                best = q.st_mtim;
                snprintf(bp, sizeof(bp), "%s", f);
            }
        }
        if (dd) closedir(dd);
        if (!same_time(best, at)) {
            free(t);
            t = *bp ? read_file(bp, NULL) : NULL;
            at = best;
        }
        struct rect ti = row(&in, 22);
        icon(u->c, "note", R(ti.x, ti.y + 2, 16, 16), T.accent);
        text_in(u->c, R(ti.x + 24, ti.y, ti.w - 24, 20), A_LEFT, F_BOLD, 13, "Latest note", T.text);
        row(&in, 6);
        struct box o = clip_to(u->c, in);
        text_wrap(u->c, in, 0, F_REG, 12.5f, t && *t ? t : "Your notes from the Notes app show up here.", T.dim);
        u->c->clip = o;
        if (h & H_DBL) launch_cmd("notes");
        ui_wake(u, 5);
    } else if (k == W_DISK) {
        struct statvfs v;
        double all = 0, fr = 0;
        if (!statvfs(home_dir(), &v)) {
            all = (double)v.f_blocks * v.f_frsize;
            fr = (double)v.f_bavail * v.f_frsize;
        }
        text_in(u->c, R(in.x, in.y, in.w, 20), A_LEFT, F_BOLD, 13, "Storage", T.text);
        caption(u, R(in.x, in.y, in.w, 20), sfmt("%s free", size_str(fr)), A_RIGHT);
        progress(u, R(in.x, in.y + 32, in.w, 8), all > 0 ? (all - fr) / all : 0);
        ui_wake(u, 10);
    } else parts_widget(u, in, k);
}

static void widgets_place(void) {
    struct box a = shell_work();
    float top = a.y0 / D.s + 26, bottom = a.y1 / D.s - 10, y = top, x1 = a.x1 / D.s - 28, wide = 0;
    struct rect at[LEN(WID)] = { 0 };  // where somebody has put them
    for (int k = 0; k < LEN(WID); k++) {
        const char *p = strstr(P.widget_pos, WID[k].id);
        int x, y1;
        if (P.widgets & 1 << k && p && sscanf(p + strlen(WID[k].id), ":%d,%d", &x, &y1) == 2)
            at[k] = R(clampf(x, 0, SW - WID[k].w), clampf(y1, 0, SH - WID[k].h), WID[k].w, WID[k].h);
    }
    for (int k = 0; k < LEN(WID); k++) {
        bool on = P.widgets & 1 << k;
        float w = WID[k].w, h = WID[k].h;
        while (on && !at[k].w) {  // the next free place at the right edge, then in the column beside it
            struct rect r = R(x1 - w, y, w, h), *hit = NULL;
            for (int i = 0; i < LEN(WID); i++)
                if (at[i].w && at[i].x < x1 && r.x < at[i].x + at[i].w && at[i].y < y + h && y < at[i].y + at[i].h)
                    hit = &at[i];
            if (hit) y = hit->y + hit->h + 18;
            else if (y == top || y + h <= bottom) {
                at[k] = r;
                y += h + 18;
                wide = MAX(wide, w);
            }
            if (!at[k].w && y + h > bottom) {
                x1 -= MAX(wide, 260) + 18;
                wide = 0;
                y = top;
                on = x1 - w > a.x0 / D.s + 120;
            }
        }
        if (on) surf_place(wid[k], at[k].x, at[k].y, w, h);
        surf_show(wid[k], on);
    }
}

// ---- switching between windows ------------------------------------------------------------------
static struct window *swl[32];
static int nsw, swi;
static struct image *swt[32];

static void sw_end(bool go);

static void sw_frame(struct ui *u, void *d) {
    (void)d;
    struct rect r = R(0, 0, u->w, u->h);
    sw->glass[0] = r;
    sw->glass_rad[0] = 20;
    sw->nglass = 1;
    round_line(u->c, r, 20, 1, T.line);
    float cw = (u->w - 24) / nsw;
    for (int i = 0; i < nsw; i++) {
        struct rect c = R(12 + i * cw, 12, cw, u->h - 24);
        if (i == swi) {
            round_fill(u->c, c, 12, alpha(T.accent, 0.35f));
            round_line(u->c, c, 12, 2, T.accent);
        }
        struct rect t = R(c.x + 10, c.y + 10, c.w - 20, c.h - 48);
        if (swt[i]) {
            struct rect q = center(t, swt[i]->w / D.s, swt[i]->h / D.s);
            draw_image(u->c, swt[i], q, 6, 1);
            round_line(u->c, q, 6, 1, T.line);
        }
        app_icon(u->c, swl[i]->app, R(c.x + 10, c.y + c.h - 32, 22, 22));
        text_in(u->c, R(c.x + 38, c.y + c.h - 32, c.w - 46, 22), A_LEFT, F_MED, 12, swl[i]->title, T.text);
        NOTE("window\t%s", swl[i]->title);
        int h = ui_hit(u, 300 + i, c);
        if (h & H_HOVER && (u->dx || u->dy)) swi = i;
        if (h & H_CLICK) {
            swi = i;
            sw_end(true);
            return;
        }
    }
}

static void sw_end(bool go) {
    if (!sw->on) return;
    surf_show(sw, false);
    struct window *w = go && swi < nsw ? swl[swi] : NULL;
    for (int i = 0; i < nsw; i++) {
        image_free(swt[i]);
        swt[i] = NULL;
    }
    nsw = 0;
    if (w)
        for (int i = 0; i < D.nwin; i++)
            if (D.win[i] == w) {
                win_focus(w);
                return;
            }
}

static void sw_step(int dir) {
    if (!sw->on) {
        nsw = 0;
        int max = MIN(8, (int)((SW - 60) / 150));
        for (int i = D.nwin - 1; i >= 0 && nsw < max; i--)
            if (D.win[i]->shown && !D.win[i]->closing && D.win[i]->ws == D.ws && !(D.win[i]->flags & W_DIALOG))
                swl[nsw++] = D.win[i];
        if (!nsw) return;
        swi = 0;
        float cw = clampf((SW - 60) / nsw, 150, 220);
        for (int i = 0; i < nsw; i++) swt[i] = win_thumb(swl[i], (cw - 20) * D.s, 118 * D.s);
        float w = cw * nsw + 24;
        surf_place(sw, (SW - w) / 2, (SH - 200) / 2, w, 200);
        surf_show(sw, true);
    }
    swi = (swi + dir + nsw) % nsw;
    surf_touch(sw);
}

void shell_mods(int m) {
    if (sw->on && !(m & M_ALT)) sw_end(true);
}

// ---- overview of all windows and workspaces -----------------------------------------------------
static struct {
    struct window *w;
    struct rect at;
} ov[64];

static int nov, ov_drag = -1;

static void over_layout(void) {
    nov = 0;
    for (int i = 0; i < D.nwin && nov < 64; i++) {
        struct window *w = D.win[i];
        if (w->shown && !w->closing && w->ws == D.ws && !(w->flags & W_DIALOG)) ov[nov++].w = w;
    }
    if (!nov) return;
    float W = SW - 120, H = SH - 230, best = 0;
    int cols = 1;
    for (int c = 1; c <= nov; c++) {
        int rows = (nov + c - 1) / c;
        float k = MIN(W / c / 1.6f, H / rows);
        if (k > best) {
            best = k;
            cols = c;
        }
    }
    int rows = (nov + cols - 1) / cols;
    float cw = W / cols, ch = H / rows;
    for (int i = 0; i < nov; i++) {
        int r = i / cols, n = r == rows - 1 ? nov - r * cols : cols;
        float x0 = 60 + (W - n * cw) / 2 + i % cols * cw;
        struct window *w = ov[i].w;
        float ww = w->w / D.s, wh = w->h / D.s, k = MIN(MIN((cw - 40) / ww, (ch - 60) / wh), 1);
        ov[i].at = R(x0 + (cw - ww * k) / 2, 170 + r * ch + (ch - 30 - wh * k) / 2, ww * k, wh * k);
        image_free(w->thumb);
        w->thumb = win_thumb(w, ov[i].at.w * D.s + 1, ov[i].at.h * D.s + 1);
    }
}

static void over_frame(struct ui *u, void *d) {
    (void)d;
    struct rect r = R(0, 0, u->w, u->h);
    over_->glass[0] = r;
    over_->glass_rad[0] = 0;
    over_->nglass = 1;
    fill(u->c, r, T.dark ? 0x30000000 : 0x18FFFFFF);
    int nw = P.workspaces;
    float tw = MIN(170, (u->w - 60) / nw - 14), th = tw * SH / SW, x0 = (u->w - nw * (tw + 14) + 14) / 2;
    int target = -1;
    for (int i = 0; i < nw; i++) {
        struct rect c = R(x0 + i * (tw + 14), 24, tw, th);
        NOTE("workspace\t%d", i + 1);
        int h = ui_hit(u, 400 + i, c);
        struct canvas *cv = u->c;
        struct image *wl = D.wall;
        struct box o = clip_to(cv, c);
        if (wl && D.blur) draw_image(cv, D.blur, c, 8, 1);
        for (int k = 0; k < D.nwin; k++)
            if (D.win[k]->ws == i && D.win[k]->shown && !D.win[k]->min && !D.win[k]->closing) {
                float q = tw / SW;
                struct rect m = R(c.x + D.win[k]->x / D.s * q, c.y + D.win[k]->y / D.s * q, D.win[k]->w / D.s * q,
                    D.win[k]->h / D.s * q);
                round_fill(cv, m, 3, T.card);
                round_line(cv, m, 3, 1, T.line);
                app_icon(cv, D.win[k]->app, center(m, 18, 18));
            }
        cv->clip = o;
        bool in = inside(c, u->mx, u->my);
        if (in) target = i;
        round_line(cv, inset(c, -2), 10, i == D.ws ? 2.5f : in ? 2 : 1, i == D.ws ? T.accent : in ? T.text : T.line);
        if (h & H_CLICK && ov_drag < 0) {
            if (i == D.ws) surf_show(over_, false);
            else {
                ws_go(i);
                over_layout();
                u->again = true;
            }
        }
    }
    if (!nov)
        empty_state(
            u, R(0, 160, u->w, u->h - 220), "window", "Nothing open here", "Press Super and type to find an app.");
    int sel = -1;
    for (int i = 0; i < nov; i++) {
        struct window *w = ov[i].w;
        struct rect at = ov[i].at;
        NOTE("window\t%s", w->title);
        int h = ui_hit(u, 500 + i, at);
        if (h & H_DOWN && hypotf(u->mx - u->press_x, u->my - u->press_y) > 8) ov_drag = i;
        if (ov_drag == i) {
            float q = 0.45f;
            at = R(u->mx - at.w * q / 2, u->my - at.h * q / 2, at.w * q, at.h * q);
        }
        shadow(u->c, at, 10, 22, 8, 0x70000000);
        if (w->thumb) draw_image(u->c, w->thumb, at, 10, 1);
        float a = ui_anim(u, 600 + i, h & H_HOVER ? 1 : 0, 16);
        round_line(u->c, inset(at, -3 * a), 10 + 3 * a, 1 + 2 * a, mix(T.line, T.accent, a));
        if (ov_drag == i) {
            if (u->released) {
                if (target >= 0) {
                    win_to_ws(w, target);
                    over_layout();
                }
                ov_drag = -1;
                u->again = true;
            }
            continue;
        }
        float lw = MIN(text_w(F_MED, 13, w->title) + 40, at.w + 40);
        struct rect l = R(at.x + (at.w - lw) / 2, at.y + at.h + 8, lw, 26);
        app_icon(u->c, w->app, R(l.x + 4, l.y + 2, 22, 22));
        text_in(u->c, R(l.x + 32, l.y, l.w - 36, 26), A_LEFT, F_MED, 13, w->title, T.text);
        if (h & H_HOVER || inside(R(at.x + at.w - 14, at.y - 14, 28, 28), u->mx, u->my)) {
            struct rect x = R(at.x + at.w - 14, at.y - 14, 28, 28);
            NOTE("close\t%s", w->title);
            int g = ui_hit(u, 700 + i, x);
            disc(u->c, x.x + 14, x.y + 14, 13, g & H_HOVER ? T.bad : T.card);
            icon(u->c, "close", center(x, 14, 14), g & H_HOVER ? RGB(0xFFFFFF) : T.text);
            if (g & H_CLICK) {
                win_ask_close(w);
                continue;
            }
        }
        if (h & H_CLICK) sel = i;
        if (h & H_RCLICK) shell_window_menu(w);
    }
    if (sel >= 0) {
        surf_show(over_, false);
        win_focus(ov[sel].w);
    } else if ((u->pressed && !u->hot) || u->key == KEY_ESC) surf_show(over_, false);
    else if (u->ch > 32 && !(u->mods & 14)) {
        surf_show(over_, false);
        pop_open(POP_LAUNCH);
        utf8_put(query, u->ch);
        query[utf8_put(query, u->ch)] = 0;
    }
}

// ---- window menu, end of the session ------------------------------------------------------------
static struct window *mw;

static bool mw_ok(void) {
    for (int i = 0; i < D.nwin; i++)
        if (D.win[i] == mw) return true;
    return false;
}

static void win_menu_do(int k, void *d) {
    (void)d;
    if (!mw_ok()) return;
    switch (k) {
    case 0: win_minimize(mw, true); break;
    case 1: win_maximize(mw, -1); break;
    case 2: win_snap(mw, 1); break;
    case 3: win_snap(mw, 2); break;
    case 4: win_full(mw, -1); break;
    case 6: win_to_ws(mw, mw->ws - 1); break;
    case 7: win_to_ws(mw, mw->ws + 1); break;
    case 8:
        mw->flags ^= W_ONTOP;
        win_focus(mw);
        break;
    case 10: win_ask_close(mw); break;
    }
}

void shell_window_menu(struct window *w) {
    mw = w;
    bool f = w->flags & (W_FIXED | W_DIALOG);
    shell_menu(D.mx, D.my,
        sfmt(
            "minus:Minimise|%s:%s%s|layout:%sLeft half\tSuper+Left|layout:%sRight half\tSuper+Right|fullscreen:%sFull screen\tF11|-|arrow-left:%sTo the previous workspace|arrow-right:%sTo the next workspace|pin:%sAlways on top|-|close:Close\tAlt+F4",
            w->max ? "restore" : "maximize", f ? "!" : "", w->max ? "Restore" : "Maximise", f ? "!" : "", f ? "!" : "",
            f ? "!" : "", w->ws ? "" : "!", w->ws < P.workspaces - 1 ? "" : "!", w->flags & W_ONTOP ? "*" : ""),
        win_menu_do, NULL);
}

static int asking, ending;
static double end_t, ask_t;

static void end_now(int what) {
    sound_play("logout");
    if (what == 2) {
        FILE *f = fopen("/run/aura.state", "w");
        if (f) {
            fputs("logout", f);
            fclose(f);
        }
        usleep(250000);
        exit(0);
    }
    char m[256];
    int r = vsys(m, sizeof(m), what == 3 ? "reboot" : "poweroff", NULL);
    if (r) shell_notify("This did not work", m, "warning", "aura");
    ending = 0;
}

void session_end(int what) {
    ending = what;
    end_t = D.tick = D.t;
    surf_show(ask, false);
    for (int i = D.nwin - 1; i >= 0; i--)
        if (D.win[i]->cl && !D.win[i]->closing) win_ask_close(D.win[i]);
}

void shell_ask_session(int what) {
    shell_popups_off();
    asking = what;
    ask_t = D.t;
    surf_place(ask, 0, 0, SW, SH);
    surf_show(ask, true);
    surf_touch(ask);
}

static void ask_frame(struct ui *u, void *d) {
    (void)d;
    struct rect r = R(0, 0, u->w, u->h);
    ask->glass[0] = r;
    ask->glass_rad[0] = 0;
    ask->nglass = 1;
    fill(u->c, r, 0x50000000);
    static const struct {
        const char *ic, *name;
        int what;
    } B[] = { { "lock", "Lock", 1 }, { "logout", "Log out", 2 }, { "restart", "Restart", 3 },
        { "power", "Power off", 4 } };
    float y = u->h / 2 - 90;
    if (ending) {
        char list[256] = "";
        for (int i = 0; i < D.nwin; i++)
            if (!D.win[i]->closing && strlen(list) + strlen(D.win[i]->title) < 240) {
                if (*list) strcat(list, ", ");
                strcat(list, D.win[i]->title);
            }
        text_in(u->c, R(0, y, u->w, 40), A_CENTER, F_BOLD, 24, "Some apps are still open", RGB(0xFFFFFF));
        text_in(u->c, R(60, y + 44, u->w - 120, 26), A_CENTER, F_REG, 14, list, 0xD0FFFFFF);
        struct rect b = center(R(0, y + 100, u->w, 40), 380, 38);
        if (button(u, cut_left(&b, 185), "Go back", 0) || u->key == KEY_ESC) {
            ending = 0;
            surf_show(ask, false);
        }
        cut_left(&b, 10);
        if (button(u, b,
                ending == 2       ? "Log out anyway"
                    : ending == 3 ? "Restart anyway"
                                  : "Power off anyway",
                B_DANGER))
            end_now(ending);
        return;
    }
    text_in(u->c, R(0, y - 60, u->w, 40), A_CENTER, F_BOLD, 26,
        asking == 2       ? "Log out?"
            : asking == 3 ? "Restart the computer?"
                          : "Power off the computer?",
        RGB(0xFFFFFF));
    float x = u->w / 2 - 2 * 124;
    for (int i = 0; i < 4; i++) {
        struct rect c = R(x + i * 124 + 7, y, 110, 126);
        NOTE("button\t%s", B[i].name);
        int h = ui_hit(u, 800 + i, c);
        bool sel = asking == B[i].what;
        float a = ui_anim(u, 820 + i, h & H_HOVER ? 1 : 0, 16);
        round_fill(u->c, c, 20, sel ? T.accent : mix(0x28FFFFFF, 0x50FFFFFF, a));
        icon(u->c, B[i].ic, R(c.x + 37, c.y + 28, 36, 36), sel ? T.on_accent : RGB(0xFFFFFF));
        text_in(u->c, R(c.x, c.y + 84, c.w, 22), A_CENTER, F_MED, 13.5f, B[i].name, sel ? T.on_accent : RGB(0xFFFFFF));
        if (h & H_CLICK || (sel && (u->key == KEY_ENTER || u->key == KEY_KPENTER))) {
            if (B[i].what == 1) {
                surf_show(ask, false);
                lock_screen();
            } else session_end(B[i].what);
            return;
        }
    }
    if (u->key == KEY_LEFT) asking = asking > 1 ? asking - 1 : 4;
    if (u->key == KEY_RIGHT) asking = asking % 4 + 1;
    text_in(u->c, R(0, y + 150, u->w, 24), A_CENTER, F_REG, 13, "Enter to confirm, Esc to go back", 0xB0FFFFFF);
    if (u->key == KEY_ESC || (u->pressed && !u->hot && u->t - ask_t > 0.3)) surf_show(ask, false);
}

static struct box snap_at;

static void snap_frame(struct ui *u, void *d) {
    (void)d;
    struct rect r = R(0, 0, u->w, u->h);
    round_fill(u->c, r, T.rad, alpha(T.accent, 0.26f));
    round_line(u->c, r, T.rad, 2, alpha(T.accent, 0.8f));
}

void shell_snap(struct box b) {
    snap_at = b;
    if (b.x1 <= b.x0) {
        surf_show(snapv, false);
        return;
    }
    surf_place(snapv, b.x0 / D.s, b.y0 / D.s, (b.x1 - b.x0) / D.s, (b.y1 - b.y0) / D.s);
    surf_show(snapv, true);
    surf_touch(snapv);
}

// ---- keys ---------------------------------------------------------------------------------------
static void next_keymap(void) {
    char p[64], *l[8], *sv;
    int n = 0, at = 0;
    snprintf(p, sizeof(p), "%s", P.keymaps);
    for (char *w = strtok_r(p, " ", &sv); w && n < 8; w = strtok_r(NULL, " ", &sv)) {
        if (!strcmp(w, P.keymap)) at = n;
        l[n++] = w;
    }
    if (n < 2) return;
    snprintf(P.keymap, sizeof(P.keymap), "%s", l[(at + 1) % n]);
    prefs_save();
    osd_show("keyboard", keymap_title(P.keymap), -1);
}

bool shell_key(int code, int m, u32 ch, bool down) {
    if (!down) return false;
    ch = ch < 128 ? toupper(ch) : 0;
    struct window *f = D.focus;
    bool typing = pop->on || ask->on;
    switch (code) {
    case 99:
        if (m & M_SHIFT) launch_cmd("screenshot");
        else if (m & M_ALT && f)
            desk_shot(
                MAX(f->x, 0), MAX(f->y, 0), MIN(f->x + f->w, D.w) - MAX(f->x, 0), MIN(f->y + f->h, D.h) - MAX(f->y, 0));
        else desk_shot(0, 0, D.w, D.h);
        return true;
    case 113: volume_change(0); return true;
    case 114: volume_change(-5); return true;
    case 115: volume_change(5); return true;
    case 224: brightness_change(-10); return true;
    case 225: brightness_change(10); return true;
    case 116: shell_ask_session(4); return true;
    case 142: lock_screen(); return true;
    case 140: launch_cmd("calculator"); return true;
    case 172: launch_cmd("browser"); return true;
    case 163:
    case 164:
    case 165:
    case 166: {
        struct client *c = player_now();
        if (c && code == 163) media_send(c, MEDIA_NEXT, 0);
        else if (c && code == 165) media_send(c, MEDIA_PREV, 0);
        else if (c && (code == 164 || c->med == 1)) media_send(c, MEDIA_PLAY, 0);
        else if (!c && code == 164) launch_cmd("music");
        return true;
    }
    }
    if (sw->on) {
        if (code == 15) sw_step(m & M_SHIFT ? -1 : 1);
        else if (code == 105) sw_step(-1);
        else if (code == 106) sw_step(1);
        else if (code == 1) sw_end(false);
        else if (code == 28) sw_end(true);
        return true;
    }
    if (code == 15 && m & M_ALT && !(m & (M_CTRL | M_SUPER)) && !typing) {
        sw_step(m & M_SHIFT ? -1 : 1);
        return true;
    }
    if (code == 62 && m == M_ALT) {
        if (f) win_ask_close(f);
        return true;
    }
    if (code == 111 && m == (M_CTRL | M_ALT)) {
        shell_ask_session(4);
        return true;
    }
    if (code == 1 && m == (M_CTRL | M_SHIFT)) {
        launch_cmd("monitor");
        return true;
    }
    if (m == (M_CTRL | M_ALT) && ch == 'T') {
        launch_cmd("terminal");
        return true;
    }
    if (m == (M_CTRL | M_ALT) && (code == 105 || code == 106)) {
        ws_go(D.ws + (code == 105 ? -1 : 1));
        return true;
    }
    if (!(m & M_SUPER)) return false;
    int n = m & ~M_SUPER;
    if (code >= 2 && code <= 10) {
        if (n & M_SHIFT) {
            if (f) win_to_ws(f, code - 2);
        } else {
            struct entry e[64];
            int k = entries(e, 64);
            if (code - 2 < k) app_click(e[code - 2].id);
        }
        return true;
    }
    switch (code) {
    case 105:
        if (n & M_CTRL) ws_go(D.ws - 1);
        else if (n & M_SHIFT) {
            if (f) { win_to_ws(f, f->ws - 1); }
        } else if (f) win_snap(f, 1);
        return true;
    case 106:
        if (n & M_CTRL) ws_go(D.ws + 1);
        else if (n & M_SHIFT) {
            if (f) win_to_ws(f, f->ws + 1);
        } else if (f) win_snap(f, 2);
        return true;
    case 103:
        if (f) win_maximize(f, 1);
        return true;
    case 108:
        if (f) {
            if (f->max) win_maximize(f, 0);
            else win_minimize(f, true);
        }
        return true;
    case 104: ws_go(D.ws - 1); return true;
    case 109: ws_go(D.ws + 1); return true;
    case 15: shell_overview(!over_->on); return true;
    case 57: next_keymap(); return true;
    case 28: launch_cmd("terminal"); return true;
    }
    switch (ch) {
    case 'L': lock_screen(); return true;
    case 'E': launch_cmd("files"); return true;
    case 'T': launch_cmd("terminal"); return true;
    case 'B': launch_cmd("browser"); return true;
    case 'I': launch_cmd("settings"); return true;
    case 'A': pop_open(POP_QUICK); return true;
    case 'N': pop_open(POP_CAL); return true;
    case 'S':
        if (n & M_SHIFT) launch_cmd("screenshot");
        else pop_open(POP_LAUNCH);
        return true;
    case 'R': launch_cmd("recorder"); return true;
    case 'Q':
        if (f) win_ask_close(f);
        return true;
    case 'F':
        if (f) win_full(f, -1);
        return true;
    case 'M':
        if (f) win_minimize(f, true);
        return true;
    case 'D': desk_toggle(); return true;
    case 'V': pop_open(POP_CLIP); return true;
    case 'W': shell_overview(true); return true;
    }
    return false;
}

void shell_overview(bool on) {
    if (!over_ || D.locked || on == over_->on) return;
    if (on) {
        shell_popups_off();
        over_layout();
        ov_drag = -1;
        surf_place(over_, 0, 0, SW, SH);
    }
    surf_show(over_, on);
}

// ---- life cycle ---------------------------------------------------------------------------------
void shell_windows(void) {
    if (D.locked) greet_touch();
    if (!panel) return;
    surf_touch(panel);
    if (dock) surf_touch(dock);
    if (over_->on) {
        over_layout();
        surf_touch(over_);
    }
    shell_pointer();
}

void shell_hotplug(const struct vx_hotplug *o, const struct vx_hotplug *n) {
    if (o->net != n->net) {
        net_read();
        surf_touch(panel);
        if (pop->on) surf_touch(pop);
    }
    if (o->audio != n->audio) {
        have_audio = !audio_ctl(VXAU_MASTER_GET);
        parts_touch();
    }
    if (n->cameras != (u32)cameras_on || n->microphones != (u32)mics_on) {
        cameras_on = n->cameras;
        mics_on = n->microphones;
        shell_layout();
        surf_touch(panel);
    }
    if (o->block == n->block) return;
    static char known[32][32];
    static int nk = -1;
    static struct vx_blkinfo b[64];
    int c = vx_blklist(b, 64);
    bool first = nk < 0;
    char now[32][32];
    int m = 0;
    for (int i = 0; i < c && m < 32; i++)
        if (b[i].removable && *b[i].fstype && strcmp(b[i].fstype, "iso9660") && (b[i].is_part || !*b[i].parent)) {
            snprintf(now[m], 32, "%s", b[i].name);
            bool old = false;
            for (int k = 0; k < nk; k++) old |= !strcmp(known[k], now[m]);
            if (!old && !first) {
                shell_notify(*b[i].label ? b[i].label : "New drive",
                    sfmt("%s connected. Click to open it.", size_str(vx_bytes(&b[i]))), "usb",
                    sfmt("mount:%s", b[i].name));
                sound_play("plug");
            }
            m++;
        }
    if (nk > m) sound_play("unplug");
    memcpy(known, now, sizeof(now));
    nk = m;
}

// Alarms and timers (written by Clock) and reminders (written by Calendar) also work while these apps are closed: the
// desktop looks into their files.
static double dues(double t) {  // seconds until the next one
    static time_t last, next;
    static struct timespec seen[3];
    static bool begun;
    time_t now = time(NULL);
    if (!begun || now < last - 5) {
        begun = true;
        last = now - 1;
        next = 0;
    }
    char p[3][PATH_MAX];
    static const char *const FILES[] = { "alarms", "reminders", "nudges" };
    bool fresh = next && now >= next;
    for (int i = 0; i < 3; i++) {
        snprintf(p[i], sizeof(p[i]), "%s/.config/aura/%s", home_dir(), FILES[i]);
        struct stat s;
        struct timespec m = stat(p[i], &s) ? (struct timespec){ 0, 0 } : s.st_mtim;
        if (memcmp(&m, &seen[i], sizeof(m))) {
            seen[i] = m;
            fresh = true;
        }
    }
    if (!fresh) return next ? MAX(0.01, next - now) : 1e9;
    (void)t;
    next = 0;
    bool ring_ = false;
    for (int i = 0; i < 3; i++) {
        char *b = read_file(p[i], NULL), *sv;
        for (char *l = b ? strtok_r(b, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv)) {
            long at = 0;
            if (i == 2) {
                at = nudge_time(l, last);
                if (at > last && at <= now) {
                    char *f[5] = { l, "", "", "bell", "" };
                    for (int k = 0; k < 5 && l; k++) f[k] = strsep(&l, "\t");
                    if (now - at < 90) shell_notify(f[1], f[2], f[3], f[4]);  // not all of them after a long sleep
                    at = nudge_time(f[0], now);
                }
            } else if (i) {
                char *txt;
                at = strtol(l, &txt, 10);
                if (*txt != '\t') continue;
                if (at > last && at <= now) {
                    char *b2 = strchr(++txt, '\t');
                    if (b2) *b2++ = 0;
                    shell_notify(txt, b2 ? b2 : "", "calendar", "calendar");
                }
            } else at = alarm_time(l, last);
            if (!i && at > last && at <= now) {
                ring_ = true;
                at = alarm_time(l, now);
            }
            if (at > now && (!next || at < next)) next = at;
        }
        free(b);
    }
    if (ring_) {
        if (power.lid) {  // somebody may want to see what rings
            D.last_input = D.t;
            if (D.blank) damage_all();
            D.blank = false;
        }
        launch_cmd(sfmt("clock --ring %ld", (long)now));
    }
    last = now;
    return next ? MAX(0.01, next - now) : 1e9;
}

double shell_tick(double t) {
    now_ = t;
    static double sys_t;
    static int min = -1;
    struct tm m = tm_now();
    bool minute = m.tm_min != min;
    min = m.tm_min;
    if (!panel || !panel->frame) return t + 60;
    bool live = D.t - D.last_input < 600 && !D.blank;
    bool load = P.widgets & 1 << W_SYSTEM || P.parts & PART_METER || (pop->on && pop_kind == POP_QUICK),
         speed = P.widgets & 1 << W_SPEED;
    if (speed && live) {
        static double at;
        static u64 rx, tx;
        if (t - at >= 0.95) {
            u64 r = 0, s = 0;
            net_read();
            for (int i = 0; i < nnet; i++)
                if (!net[i].loopback) r += net[i].rx, s += net[i].tx;
            if (at && r >= rx && s >= tx) speed_note((r - rx) / (t - at), (s - tx) / (t - at));
            at = t;
            rx = r;
            tx = s;
            if (wid[W_SPEED]->on) surf_touch(wid[W_SPEED]);
        }
    }
    if (t - sys_t >= 0.95 && live && load) {
        sys_t = t;
        st0 = st1;
        if (vx_sysstat(&st1)) memset(&st1, 0, sizeof(st1));
        u64 b = 0, a = 0;
        for (int i = 0; i < (int)MIN(st1.ncpu, 64u); i++) {
            b += st1.cpu[i].busy_ns - st0.cpu[i].busy_ns;
            a += st1.cpu[i].busy_ns + st1.cpu[i].idle_ns - st0.cpu[i].busy_ns - st0.cpu[i].idle_ns;
        }
        if (st0.ncpu) {
            cpu_hist[hist_n % 60] = a ? clampf((float)b / a, 0, 1) : 0;
            mem_hist[hist_n % 60] =
                st1.mem_total ? (float)(st1.mem_total - st1.mem_free - st1.mem_cached) / st1.mem_total : 0;
            hist_n++;
        }
        if (wid[W_SYSTEM]->on) surf_touch(wid[W_SYSTEM]);
        if (P.parts & PART_METER) surf_touch(panel);
    }
    if (minute || P.clock_sec) {
        parts_touch();
        if (pop->on && pop_kind == POP_CAL) surf_touch(pop);
    }
    if (minute)
        for (int i = 0; i < NWIDGETS; i++)
            if (wid[i]->on) surf_touch(wid[i]);
    static double net_t;
    if (t - net_t > 5) {
        net_t = t;
        if (getenv("AURA_POWER")) power_read();
        struct vx_netif old[16];
        memcpy(old, net, sizeof(net));
        net_read();
        bool ch = false;
        for (int i = 0; i < nnet; i++) ch |= old[i].ip != net[i].ip || old[i].link != net[i].link;
        if (ch) {
            surf_touch(panel);
            if (pop->on) surf_touch(pop);
        }
    }
    if (icons_s->on && !same_time(changed_at(sfmt("%s/Desktop", home_dir())), di_seen)) {
        icons_read();
        shell_layout();
        surf_touch(icons_s);
    }
    if (!D.locked && !greet_active()) {
        bool busy = D.focus && D.focus->full;
        double idle = D.t - D.last_input;
        if (P.lock_min && idle > P.lock_min * 60 && !busy && !D.live) lock_screen();
    }
    if (P.blank_min && D.t - D.last_input > P.blank_min * 60 && !(D.focus && D.focus->full) && !D.blank && !D.test) {
        D.blank = true;
        damage_all();
    }
    if (ending) {
        int open = 0;
        for (int i = 0; i < D.nwin; i++)
            if (!D.win[i]->closing) open++;
        if (!open) end_now(ending);
        else if (D.t - end_t > 1.5 && !ask->on) {
            surf_place(ask, 0, 0, SW, SH);
            surf_show(ask, true);
        }
        return t + 0.2;
    }
    struct timespec w;
    clock_gettime(CLOCK_REALTIME, &w);
    double frac = 1 - w.tv_nsec / 1e9, due = greet_active() ? 5 : dues(t);
    return t + MIN(due, P.clock_sec || (live && (load || speed)) ? frac : MIN(5, 60 - m.tm_sec - 1 + frac)) + 0.005;
}

struct box shell_work(void) {
    float t = 0, b = SH, l = 0, r = SW;
    bool hide = P.panel_hide;
    if (P.panel == 0) {
        t = 30;
        if (!hide) b -= dock_h() + 14;
    } else if (P.panel == 1) {
        if (P.panel_side) t = 46;
        else b -= 46;
    } else if (P.panel == 2) {
        t = 46;
        if (!hide) b -= dock_h() + 14;
    } else if (P.panel == 3) {
        if (P.panel_side) r -= 60;
        else l = 60;
    } else t = 26;
    return (struct box){ (int)roundf(l * D.s), (int)roundf(t * D.s), (int)roundf(r * D.s), (int)roundf(b * D.s) };
}

static void panel_place(void) {
    if (P.panel == 2) {  // as long as what is in it
        float w = 74 + (P.workspaces > 1 ? P.workspaces * 15 + 12 : 0) + tray(NULL, R(0, 0, 0, 0), false) +
            text_w(F_MED, 13, sfmt("%s   %s", date_str(0), time_str(P.clock_sec))) + 34;
        w = MIN(ceilf(w / 8) * 8, SW - 16);
        surf_place(panel, (SW - w) / 2, 8, w, 34);
    } else if (P.panel == 1) surf_place(panel, 0, P.panel_side ? 0 : SH - 46, SW, 46);
    else if (P.panel == 3) surf_place(panel, P.panel_side ? SW - 60 : 0, 0, 60, SH);
    else surf_place(panel, 0, 0, SW, bar_h());
}

void parts_touch(void) {
    if (!panel) return;
    if (P.panel == 2 && panel->on) panel_place();
    surf_touch(panel);
    if (pop->on && pop_kind != POP_LAUNCH) {
        if (pop_kind != POP_CAL) pop_place();
        surf_touch(pop);
    }
    static const u8 W[] = { W_PLAYER, W_BATTERY, W_CLIPS };
    for (int i = 0; i < LEN(W); i++)
        if (wid[W[i]]->on) surf_touch(wid[W[i]]);
}

void shell_layout(void) {
    if (!panel) return;
    SW = D.w / D.s;
    SH = D.h / D.s;
    panel_place();
    if (!di) icons_read();
    struct box a = shell_work();
    float h = (a.y1 - a.y0) / D.s - 20;
    int per = MAX(1, (int)(h / 96));
    surf_place(icons_s, a.x0 / D.s + 12, a.y0 / D.s + 14, ((ndi + per - 1) / per) * 96, h);
    if (greet_active()) return;
    surf_show(panel, true);
    bool dk = has_dock() && P.panel != 3;
    dock_out = dk;
    if (dk) dock_place();
    surf_show(dock, dk);
    surf_show(icons_s, P.desktop_icons);
    widgets_place();
    toast_places();
    if (over_->on) surf_show(over_, false);
    if (pop->on && pop_kind != POP_QUICK) surf_show(pop, false);
    shell_pointer();
}

void shell_init(void) {
    SW = D.w / D.s;
    SH = D.h / D.s;
    icons_s = surf_new("icons", Z_DESKTOP, icons_frame, NULL);
    for (int i = 0; i < NWIDGETS; i++) wid[i] = surf_new(WID[i].id, Z_WIDGET, widget_frame, (void *)(long)i);
    snapv = surf_new("snap", Z_PANEL - 1, snap_frame, NULL);
    panel = surf_new("panel", Z_PANEL, panel_frame, NULL);
    dock = surf_new("dock", Z_DOCK, dock_frame, NULL);
    dock->slide_y = 90;
    for (int i = 0; i < 4; i++) {
        toast[i] = surf_new("toast", Z_TOAST, toast_frame, (void *)(long)i);
        toast[i]->slide_x = 60;
    }
    osd = surf_new("osd", Z_TOAST + 1, osd_frame, NULL);
    pop = surf_new("popup", Z_POPUP, pop_frame, NULL);
    sw = surf_new("switcher", Z_OVER, sw_frame, NULL);
    over_ = surf_new("overview", Z_OVER, over_frame, NULL);
    over_->keys = true;
    menu_s = surf_new("menu", Z_OVER + 1, menu_frame, NULL);
    menu_s->keys = true;
    ask = surf_new("session", Z_OVER + 2, ask_frame, NULL);
    ask->keys = true;
    vx_sysstat(&st1);
    net_read();
    have_audio = !audio_ctl(VXAU_MASTER_GET);
}

void shell_news(void) {
    folder_news(eye);
    power_read();
    if (wid[W_NOTE]->on) surf_touch(wid[W_NOTE]);
    if (wid[W_WORLD]->on) surf_touch(wid[W_WORLD]);
    if (wid[W_WATER]->on) surf_touch(wid[W_WATER]);
    if (wid[W_TASKS]->on) surf_touch(wid[W_TASKS]);
    D.tick = MIN(D.tick, D.t + 0.1);  // not at once: whoever unpacks an archive on the desktop makes many changes
}

void shell_start(void) {
    if (eye >= 0) close(eye);
    eye = -1;
    icons_read();
    if (eye >= 0) {  // the notes for the widget; alarms and reminders
        folder_eye(eye, sfmt("%s/Documents/Notes", home_dir()));
        folder_eye(eye, sfmt("%s/.config/aura", home_dir()));
        folder_eye(eye, "/run");  // the battery and the lid
    }
    clips_load();
    power_read();
    struct vx_hotplug a = { 0 }, b = { .block = 1 };
    shell_hotplug(&a, &b);
}
