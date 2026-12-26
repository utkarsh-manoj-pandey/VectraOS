// SPDX-License-Identifier: GPL-3.0-or-later
// Clock: the time around the world, alarms, a timer and a stopwatch. Alarms and the timer are lines in
// ~/.config/aura/alarms (see aura.h); the desktop watches that file and starts "clock --ring TIME" when one is due, so
// they also work while this window is closed.
#include "apps.h"

static struct win *win;
static int tab;

static struct alarm {
    char kind;
    int h, m, days, on;
    long at, total;
    char label[80];
} A[64];

static int na;
static struct timespec seen;

static const char *conf(const char *n) {
    static char b[PATH_MAX];
    snprintf(b, sizeof(b), "%s/.config/aura/%s", home_dir(), n);
    return b;
}

static void load(void) {
    struct stat s;
    struct timespec m = stat(conf("alarms"), &s) ? (struct timespec){ 1, 0 } : s.st_mtim;
    if (!memcmp(&m, &seen, sizeof(m))) return;
    seen = m;
    na = 0;
    char *b = read_file(conf("alarms"), NULL), *sv;
    for (char *l = b ? strtok_r(b, "\n", &sv) : NULL; l && na < LEN(A); l = strtok_r(NULL, "\n", &sv)) {
        struct alarm a = { .kind = *l };
        int k = 0;
        if (*l == 'a' && sscanf(l + 1, "%d %d %d %d%n", &a.h, &a.m, &a.days, &a.on, &k) == 4 && k) {
        } else if ((*l == 't' || *l == 'p') && sscanf(l + 1, "%ld %ld%n", &a.at, &a.total, &k) == 2 && k) {
        } else if (*l == 's' && sscanf(l + 1, "%ld%n", &a.at, &k) == 1 && k) {
        } else continue;
        const char *t = l + 1 + k;
        while (*t == ' ') t++;
        snprintf(a.label, sizeof(a.label), "%s", t);
        A[na++] = a;
    }
    free(b);
}

static void save(void) {
    mkdirs(sfmt("%s/.config/aura", home_dir()));
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s.new", conf("alarms"));
    FILE *f = fopen(tmp, "we");
    if (!f) return;
    for (int i = 0; i < na; i++) {
        struct alarm *a = &A[i];
        if (a->kind == 'a') fprintf(f, "a %02d %02d %d %d %s\n", a->h, a->m, a->days, a->on, a->label);
        else if (a->kind == 's') fprintf(f, "s %ld %s\n", a->at, a->label);
        else fprintf(f, "%c %ld %ld %s\n", a->kind, a->at, a->total, a->label);
    }
    if (!fclose(f)) rename(tmp, conf("alarms"));
    struct stat s;
    if (!stat(conf("alarms"), &s)) seen = s.st_mtim;
}

static void drop(int i) {
    memmove(A + i, A + i + 1, (na - i - 1) * sizeof(*A));
    na--;
}

static void set_timer(char kind, long at, long total, const char *label) {
    load();
    for (int i = na - 1; i >= 0; i--)
        if (A[i].kind == 't' || A[i].kind == 'p') drop(i);
    if (kind && na < LEN(A)) {
        struct alarm a = { .kind = kind, .at = at, .total = total };
        snprintf(a.label, sizeof(a.label), "%s", label);
        A[na++] = a;
    }
    save();
}

static const char *hm(int h, int m) {
    return P.clock24 ? sfmt("%02d:%02d", h, m) : sfmt("%d:%02d %s", (h + 11) % 12 + 1, m, h < 12 ? "AM" : "PM");
}

static const char *hms(double t, bool frac) {
    int s = (int)t;
    return frac     ? s >= 3600 ? sfmt("%d:%02d:%02d.%02d", s / 3600, s / 60 % 60, s % 60, (int)(fmod(t, 1) * 100))
                                : sfmt("%02d:%02d.%02d", s / 60, s % 60, (int)(fmod(t, 1) * 100))
        : s >= 3600 ? sfmt("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60)
                    : sfmt("%d:%02d", s / 60, s % 60);
}

// ---- around the world ---------------------------------------------------------------------------
static int city[32], nc = -1;
static bool adding;
static char zq[100];
static struct scroll zs, sc[4];

static void cities_save(void) {
    mkdirs(sfmt("%s/.config/aura", home_dir()));
    FILE *f = fopen(conf("clocks"), "we");
    if (!f) return;
    for (int i = 0; i < nc; i++) fprintf(f, "%s\n", zones[city[i]].city);
    fclose(f);
}

static void cities_load(void) {
    nc = 0;
    char *b = read_file(conf("clocks"), NULL), *sv;
    if (!b) b = strdup("London\nNew York\nTokyo\n");
    for (char *l = strtok_r(b, "\n", &sv); l && nc < LEN(city); l = strtok_r(NULL, "\n", &sv))
        for (int i = 0; i < nzones; i++)
            if (!strcmp(zones[i].city, l)) {
                city[nc++] = i;
                break;
            }
    free(b);
}

static void face(struct ui *u, struct rect r, const struct tm *t, bool sec) {
    float x = r.x + r.w / 2, y = r.y + r.h / 2, k = r.w / 2;
    bool day = t->tm_hour >= 6 && t->tm_hour < 18;
    color bg = day ? 0xFFF6F7FB : 0xFF1C2136, fg = day ? 0xFF20242E : 0xFFE9ECF5;
    disc(u->c, x, y, k, bg);
    arc(u->c, x, y, k - 0.5f, 0, 6.2832f, 1, alpha(fg, 0.25f));
    for (int i = 0; i < 12; i++) {
        float a = i * 0.5236f, c = cosf(a), s = sinf(a), l = i % 3 ? 0.88f : 0.8f;
        line(u->c, x + c * k * l, y + s * k * l, x + c * k * 0.93f, y + s * k * 0.93f,
            i % 3 ? k * 0.02f + 0.5f : k * 0.03f + 0.8f, alpha(fg, 0.7f));
    }
    float h = (t->tm_hour % 12 + t->tm_min / 60.f) * 0.5236f - 1.5708f,
          m = (t->tm_min + t->tm_sec / 60.f) * 0.10472f - 1.5708f, s = t->tm_sec * 0.10472f - 1.5708f;
    line(u->c, x, y, x + cosf(h) * k * 0.5f, y + sinf(h) * k * 0.5f, k * 0.055f + 1, fg);
    line(u->c, x, y, x + cosf(m) * k * 0.74f, y + sinf(m) * k * 0.74f, k * 0.035f + 1, fg);
    if (sec)
        line(u->c, x - cosf(s) * k * 0.15f, y - sinf(s) * k * 0.15f, x + cosf(s) * k * 0.82f, y + sinf(s) * k * 0.82f,
            1.4f, T.accent);
    disc(u->c, x, y, k * 0.05f + 1.2f, sec ? T.accent : fg);
}

static void world(struct ui *u, struct rect r) {
    if (nc < 0) cities_load();
    time_t now = time(NULL);
    struct tm l = *localtime(&now);
    struct rect top = cut_top(&r, 190), f = center(cut_left(&top, 210), 160, 160);
    face(u, f, &l, true);
    char d[64];
    strftime(d, sizeof(d), "%A, %d %B %Y", &l);
    text_in(u->c, R(top.x, top.y + 44, top.w, 62), A_LEFT, F_BOLD, 52, hm(l.tm_hour, l.tm_min), T.text);
    text_in(u->c, R(top.x + 2, top.y + 108, top.w, 20), A_LEFT, F_REG, T.fs + 1, d, T.dim);
    text_in(u->c, R(top.x + 2, top.y + 128, top.w, 18), A_LEFT, F_REG, T.fs - 1, zone_offset(&l), T.faint);
    struct rect b = cut_top(&r, 36);
    caption(u, R(b.x + 22, b.y, 200, 30), "Other places", A_LEFT);
    if (button(u, R(b.x + b.w - 132, b.y, 112, 30), "plus|Add a city", B_SMALL)) {
        adding = true;
        *zq = 0;
        zs = (struct scroll){ 0 };
    }
    struct rect c = scroll_begin(u, r, &sc[0]);
    int cols = MAX(1, (int)((r.w - 20) / 250));
    float w = (r.w - 32) / cols;
    int gone = -1;
    for (int i = 0; i < nc; i++) {
        const struct zone *z = &zones[city[i]];
        struct tm t = zone_time(z->tz, now);
        struct rect k = inset(R(c.x + 16 + i % cols * w, c.y + i / cols * 92, w, 92), 5);
        card(u, k);
        bool hov = ui_hit(u, ptr_id(u, z), k) & H_HOVER;
        face(u, R(k.x + 12, k.y + 13, 56, 56), &t, false);
        struct rect x = R(k.x + 80, k.y + 12, k.w - 90, 18);
        text_in(u->c, x, A_LEFT, F_MED, T.fs, z->city, T.text);
        x.y += 18;
        x.h = 26;
        text_in(u->c, x, A_LEFT, F_BOLD, 20, hm(t.tm_hour, t.tm_min), T.text);
        x.y += 26;
        x.h = 16;
        long diff = (t.tm_gmtoff - l.tm_gmtoff) / 60;
        int dd = t.tm_yday - l.tm_yday;
        if (t.tm_year != l.tm_year) dd = t.tm_year > l.tm_year ? 1 : -1;
        text_in(u->c, x, A_LEFT, F_REG, T.fs - 1.5f,
            sfmt("%s%s",
                !diff ? "The same time"
                      : sfmt(labs(diff) % 60 ? "%ld:%02ld h %s" : "%ld h%.0ld %s", labs(diff) / 60, labs(diff) % 60,
                            diff > 0 ? "ahead" : "behind"),
                dd > 0       ? ", tomorrow"
                    : dd < 0 ? ", yesterday"
                             : ""),
            T.dim);
        if (hov)
            if (icon_button(u, R(k.x + k.w - 30, k.y + 4, 26, 26), "close", "Remove", 0)) gone = i;
    }
    scroll_end(u, r, &sc[0], (nc + cols - 1) / cols * 92 + 10);
    if (gone >= 0) {
        memmove(city + gone, city + gone + 1, (nc - gone - 1) * sizeof(*city));
        nc--;
        cities_save();
        u->again = true;
    }
    if (adding) {
        struct rect m = modal(u, 420, 440, "Add a city"), g = cut_bottom(&m, 34);
        cut_bottom(&m, 8);
        int k = zone_list(u, m, &zs, zq, sizeof(zq), NULL);
        if (k >= 0 && nc < LEN(city)) {
            bool have = false;
            for (int i = 0; i < nc; i++) have |= city[i] == k;
            if (!have) {
                city[nc++] = k;
                cities_save();
            }
            adding = false;
        }
        if (button(u, cut_right(&g, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) adding = false;
        modal_end(u);
    }
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ui_wake(u, 1.001 - ts.tv_nsec / 1e9);
}

// ---- alarms -------------------------------------------------------------------------------------
static int edit = -1;
static struct alarm E;

// a number with arrows above and below; the wheel works too
static int spin(struct ui *u, struct rect r, int v, int lo, int hi, const char *id, const char *shown) {
    int h = ui_hit(u, ui_id(u, id, 9, 9), r);
    int d = 0;
    if (h & H_HOVER && u->wheel) {
        d = u->wheel < 0 ? 1 : -1;
        u->wheel = 0;
    }
    struct rect a = cut_top(&r, 26), b = cut_bottom(&r, 26);
    if (button(u, center(a, r.w - 20, 26), "chevron-up|", B_GHOST | B_SMALL)) d = 1;
    round_fill(u->c, r, 10, T.field);
    text_in(u->c, r, A_CENTER, F_BOLD, 30, shown ? shown : sfmt("%02d", v), T.text);
    if (button(u, center(b, r.w - 20, 26), "chevron-down|", B_GHOST | B_SMALL)) d = -1;
    v += d;
    return v > hi ? lo : v < lo ? hi : v;
}

static const char *days_str(int d) {
    static char b[80];
    static const char *const N[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    if (!d) return "Once";
    if (d == 127) return "Every day";
    if (d == 62) return "Monday to Friday";
    if (d == 65) return "At the weekend";
    *b = 0;
    for (int i = 1; i < 8; i++)
        if (d >> i % 7 & 1) {
            if (*b) strcat(b, ", ");
            strcat(b, N[i % 7]);
        }
    return b;
}

static const char *in_str(long s) {
    s = (s + 59) / 60;
    return s < 60  ? sfmt("in %ld min", s)
        : s < 1440 ? sfmt("in %ld h %ld min", s / 60, s % 60)
                   : sfmt("in %ld day%s", s / 1440, s / 1440 == 1 ? "" : "s");
}

static void alarms(struct ui *u, struct rect r) {
    struct rect b = cut_top(&r, 52);
    int n = 0;
    for (int i = 0; i < na; i++) n += A[i].kind == 'a';
    long now = time(NULL), next = 0;
    for (int i = 0; i < na; i++)
        if (A[i].kind == 'a') {
            char l[64];
            snprintf(l, sizeof(l), "a %d %d %d %d", A[i].h, A[i].m, A[i].days, A[i].on);
            long t = alarm_time(l, now);
            if (t && (!next || t < next)) next = t;
        }
    text_in(u->c, R(b.x + 22, b.y + 10, 300, 32), A_LEFT, F_REG, T.fs,
        next    ? sfmt("The next one rings %s", in_str(next - now))
            : n ? "All alarms are off"
                : "",
        T.dim);
    if (button(u, R(b.x + b.w - 142, b.y + 10, 122, 32), "plus|New alarm", B_PRIMARY) || ui_key(u, M_CTRL, 'N')) {
        struct tm t = *localtime(&(time_t){ now });
        E = (struct alarm){ .kind = 'a', .h = (t.tm_hour + 1) % 24, .on = 1 };
        edit = na;
    }
    if (!n)
        empty_state(u, r, "bell", "No alarms",
            "An alarm rings even when this window is closed, as long as the computer is on.");
    struct rect c = scroll_begin(u, r, &sc[1]);
    int k = 0;
    for (int i = 0; i < na; i++) {
        struct alarm *a = &A[i];
        if (a->kind != 'a') continue;
        struct rect q = R(c.x + 20, c.y + k++ * 76, c.w - 40, 68);
        card(u, q);
        struct rect t = center(R(q.x + q.w - 70, q.y, 60, q.h), 44, 24);
        int was = a->on;
        toggle(u, t, &a->on);
        if (a->on != was) save();
        int h = ui_hit(u, ptr_id(u, a), R(q.x, q.y, q.w - 76, q.h));
        if (h & H_HOVER) round_line(u->c, q, T.rad_s, 1, T.accent);
        if (h & H_CLICK) {
            E = *a;
            edit = i;
        }
        color col = a->on ? T.text : T.faint;
        text_in(u->c, R(q.x + 18, q.y + 8, 170, 34), A_LEFT, F_BOLD, 27, hm(a->h, a->m), col);
        text_in(
            u->c, R(q.x + 18, q.y + 42, 220, 16), A_LEFT, F_REG, T.fs - 1, days_str(a->days), a->on ? T.dim : T.faint);
        text_in(u->c, R(q.x + 200, q.y, q.w - 290, q.h), A_LEFT, F_REG, T.fs, a->label, col);
    }
    scroll_end(u, r, &sc[1], k * 76 + 8);
    if (edit >= 0) {
        struct rect m = modal(u, 400, 360, edit < na ? "Change the alarm" : "New alarm"), f = cut_bottom(&m, 34),
                    t = center(cut_top(&m, 104), P.clock24 ? 190 : 270, 104);
        E.h = spin(u, cut_left(&t, 80), E.h, 0, 23, "h", P.clock24 ? NULL : sfmt("%d", (E.h + 11) % 12 + 1));
        text_in(u->c, cut_left(&t, 30), A_CENTER, F_BOLD, 28, ":", T.dim);
        E.m = spin(u, cut_left(&t, 80), E.m, 0, 59, "m", NULL);
        if (!P.clock24) {
            cut_left(&t, 10);
            if (button(u, center(t, 60, 40), E.h < 12 ? "AM" : "PM", 0)) E.h = (E.h + 12) % 24;
        }
        cut_top(&m, 14);
        struct rect d = center(cut_top(&m, 36), 7 * 46, 36);
        static const char *const N[] = { "Mo", "Tu", "We", "Th", "Fr", "Sa", "Su" };
        for (int i = 0; i < 7; i++) {
            int bit = 1 << (i + 1) % 7;
            if (button(u, inset(cut_left(&d, 46), 2), N[i], E.days & bit ? B_ON : 0)) E.days ^= bit;
        }
        cut_top(&m, 4);
        text_in(u->c, cut_top(&m, 20), A_CENTER, F_REG, T.fs - 1, days_str(E.days), T.dim);
        cut_top(&m, 10);
        textbox(u, cut_top(&m, 34), E.label, sizeof(E.label), "Label", 0);
        if (button(u, cut_right(&f, 90), "Save", B_PRIMARY) || ui_accept(u)) {
            E.on = 1;
            for (char *q = E.label; *q; q++)
                if (*q == '\n') *q = ' ';
            if (edit < na) A[edit] = E;
            else if (na < LEN(A)) A[na++] = E;
            save();
            edit = -1;
        }
        cut_right(&f, 8);
        if (button(u, cut_right(&f, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) edit = -1;
        if (edit >= 0 && edit < na && button(u, cut_left(&f, 90), "trash|Delete", 0)) {
            drop(edit);
            save();
            edit = -1;
        }
        modal_end(u);
    }
    ui_wake(u, 20);
}

// ---- the timer ----------------------------------------------------------------------------------
static void timer_tab(struct ui *u, struct rect r) {
    struct alarm *a = NULL;
    for (int i = 0; i < na; i++)
        if (A[i].kind == 't' || A[i].kind == 'p') a = &A[i];
    static int H, M = 5, S;
    static char label_[60];
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    double now = ts.tv_sec + ts.tv_nsec / 1e9;
    if (!a) {
        cut_top(&r, 34);
        struct rect t = center(cut_top(&r, 112), 330, 112);
        H = spin(u, cut_left(&t, 90), H, 0, 23, "th", NULL);
        text_in(u->c, cut_left(&t, 30), A_CENTER, F_BOLD, 28, ":", T.dim);
        M = spin(u, cut_left(&t, 90), M, 0, 59, "tm", NULL);
        text_in(u->c, cut_left(&t, 30), A_CENTER, F_BOLD, 28, ":", T.dim);
        S = spin(u, cut_left(&t, 90), S, 0, 59, "ts", NULL);
        struct rect n = center(cut_top(&r, 22), 330, 22);
        caption(u, R(n.x, n.y, 90, 22), "hours", A_CENTER);
        caption(u, R(n.x + 120, n.y, 90, 22), "minutes", A_CENTER);
        caption(u, R(n.x + 240, n.y, 90, 22), "seconds", A_CENTER);
        cut_top(&r, 18);
        static const int Q[] = { 1, 3, 5, 10, 15, 30, 60 };
        struct rect q = center(cut_top(&r, 34), MIN(r.w - 30, 7 * 66), 34);
        float w = q.w / 7;
        for (int i = 0; i < 7; i++)
            if (button(u, inset2(cut_left(&q, w), 3, 0), sfmt("%d min", Q[i]), 0)) {
                H = Q[i] / 60;
                M = Q[i] % 60;
                S = 0;
            }
        cut_top(&r, 16);
        textbox(u, center(cut_top(&r, 34), 330, 34), label_, sizeof(label_), "What is it for?", 0);
        cut_top(&r, 20);
        long k = H * 3600 + M * 60 + S;
        if (button(u, center(cut_top(&r, 40), 130, 40), "play|Start", k ? B_PRIMARY : B_OFF) || (k && ui_accept(u)))
            set_timer('t', (long)now + k, k, label_);
        return;
    }
    double left = a->kind == 't' ? a->at - now : a->at;
    left = clampf(left, 0, a->total);
    float k = MIN(r.w, r.h - 90) * 0.42f;
    k = MIN(k, 150);
    float x = r.x + r.w / 2, y = r.y + 24 + k;
    arc(u->c, x, y, k, 0, 6.2832f, 10, T.field);
    float f = a->total ? left / a->total : 0;
    if (f > 0) arc(u->c, x, y, k, -1.5708f, -1.5708f + 6.2832f * f, 10, T.accent);
    text_in(u->c, R(x - k, y - 34, 2 * k, 50), A_CENTER, F_BOLD, k * 0.34f, hms(ceil(left), false), T.text);
    text_in(u->c, R(x - k + 16, y + 18, 2 * k - 32, 20), A_CENTER, F_REG, T.fs,
        *a->label            ? a->label
            : a->kind == 'p' ? "Pause"
                             : sfmt("until %s", ({
                                   struct tm t = *localtime(&(time_t){ a->at });
                                   hm(t.tm_hour, t.tm_min);
                               })),
        T.dim);
    struct rect b = R(x - 130, y + k + 28, 260, 40);
    char l[80];
    snprintf(l, sizeof(l), "%s", a->label);
    long tot = a->total;
    if (button(u, cut_left(&b, 126), a->kind == 't' ? "pause|Pause" : "play|Continue", B_PRIMARY) ||
        ui_key(u, 0, ' ')) {
        if (a->kind == 't') set_timer('p', (long)ceil(left), tot, l);
        else set_timer('t', (long)now + a->at, tot, l);
    } else if (button(u, cut_right(&b, 126), "close|Stop", 0)) set_timer(0, 0, 0, "");
    if (na && a->kind == 't') ui_wake(u, left > 0 ? MIN(0.1, left) : 0.5);
}

// ---- the stopwatch ------------------------------------------------------------------------------
static void watch_tab(struct ui *u, struct rect r) {
    static double acc, t0, laps[200];
    static bool on;
    static int nl;
    double now = u->t, v = acc + (on ? now - t0 : 0);
    text_in(u->c, cut_top(&r, 150), A_CENTER, F_BOLD, 60, hms(v, true), T.text);
    struct rect b = center(cut_top(&r, 40), 270, 40);
    if (button(u, cut_left(&b, 131),
            on ? "pause|Stop"
                : v > 0 ? "play|Continue"
                        : "play|Start",
            B_PRIMARY) ||
        ui_key(u, 0, ' ')) {
        if (on) acc = v;
        else t0 = now;
        on = !on;
    }
    if (button(u, cut_right(&b, 131), on ? "flag|Lap" : "restart|Reset", v > 0 ? 0 : B_OFF) ||
        (v > 0 && ui_key(u, 0, on ? 'L' : 'R'))) {
        if (on) {
            if (nl < LEN(laps)) laps[nl++] = v;
        } else {
            acc = 0;
            nl = 0;
        }
    }
    cut_top(&r, 18);
    struct rect c = scroll_begin(u, r, &sc[3]);
    int best = -1, worst = -1;
    double lo = 1e18, hi = 0;
    for (int i = 0; i < nl; i++) {
        double d = laps[i] - (i ? laps[i - 1] : 0);
        if (d < lo) lo = d, best = i;
        if (d > hi) hi = d, worst = i;
    }
    for (int i = nl - 1, k = 0; i >= 0; i--, k++) {
        struct rect q = center(R(c.x, c.y + k * 32, c.w, 32), MIN(420, c.w - 40), 32);
        double d = laps[i] - (i ? laps[i - 1] : 0);
        color col = nl > 2 && i == best ? T.good : nl > 2 && i == worst ? T.bad : T.text;
        text_in(u->c, q, A_LEFT, F_REG, T.fs, sfmt("Lap %d", i + 1), T.dim);
        text_in(u->c, q, A_CENTER, F_MED, T.fs + 1, hms(d, true), col);
        text_in(u->c, q, A_RIGHT, F_REG, T.fs, hms(laps[i], true), T.dim);
        fill(u->c, R(q.x, q.y + 31, q.w, 1 / u->c->s), T.line);
    }
    scroll_end(u, r, &sc[3], nl * 32 + 8);
    if (on) ui_wake(u, 0.03);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    load();
    struct rect bar, r = header_bar(u, 46, &bar);
    segmented(u, center(bar, MIN(bar.w, 420), 32), "globe:World|bell:Alarms|clock:Timer|flag:Stopwatch", &tab);
    if (tab == 0) world(u, r);
    else if (tab == 1) alarms(u, r);
    else if (tab == 2) timer_tab(u, r);
    else watch_tab(u, r);
    for (int i = 0; i < 4; i++)
        if (ui_key(u, M_CTRL, '1' + i)) {
            tab = i;
            u->again = true;
        }
    say_frame(u);
}

// ---- it rings -----------------------------------------------------------------------------------
static char what[200];
static bool was_timer;
static double since, sound_at;

static void ring_frame(struct ui *u, void *d) {
    (void)d;
    if (!since) since = u->t;
    if (u->t >= sound_at) {
        play_sound("alarm");
        sound_at = u->t + 2.8;
    }
    if (u->t - since > 180) {
        notify(was_timer ? "The time was up" : "Missed alarm", what, "bell");
        win_close(win);
        return;
    }
    struct rect r = header(u, was_timer ? "Timer" : "Alarm", "");
    r = inset2(r, 20, 14);
    time_t n = time(NULL);
    struct tm t = *localtime(&n);
    struct rect i = cut_top(&r, 60);
    float a = sinf((float)(u->t - since) * 18) * 2.5f * (fmod(u->t - since, 2.8) < 1.6);
    disc(u->c, i.x + i.w / 2, i.y + 30, 28, alpha(T.accent, 0.18f));
    icon(u->c, was_timer ? "clock" : "bell", center(R(i.x + a, i.y, i.w, i.h), 30, 30), T.accent);
    text_in(u->c, cut_top(&r, 42), A_CENTER, F_BOLD, 30, hm(t.tm_hour, t.tm_min), T.text);
    text_in(u->c, cut_top(&r, 24), A_CENTER, F_MED, T.fs + 1,
        *what           ? what
            : was_timer ? "The time is up"
                        : "Alarm",
        T.dim);
    struct rect b = center(cut_bottom(&r, 40), 290, 40);
    if (button(u, cut_left(&b, 141), "restart|In 5 minutes", 0)) {
        load();
        if (na < LEN(A)) {
            struct alarm s = { .kind = 's', .at = time(NULL) + 300 };
            snprintf(s.label, sizeof(s.label), "%s", what);
            A[na++] = s;
            save();
        }
        win_close(win);
    }
    if (button(u, cut_right(&b, 141), "check|Stop", B_PRIMARY) || ui_accept(u) || ui_key(u, 0, KEY_ESC) ||
        ui_key(u, 0, ' '))
        win_close(win);
    ui_wake(u, 0.03);
}

static bool due(long now) {  // takes what is due out of the file
    bool any = false;
    load();
    for (int i = na - 1; i >= 0; i--) {
        struct alarm *a = &A[i];
        char l[64];
        if (a->kind == 'p') continue;
        if (a->kind == 'a') snprintf(l, sizeof(l), "a %d %d %d %d", a->h, a->m, a->days, a->on);
        else snprintf(l, sizeof(l), "%c %ld", a->kind, a->at);
        long t = alarm_time(l, now - 65);
        if (!t || t > now) continue;
        if (!any || a->kind == 'a') {
            was_timer = a->kind == 't';
            snprintf(what, sizeof(what), "%s", a->label);
        }
        any = true;
        if (a->kind == 'a') {
            if (!a->days) a->on = 0;
        } else drop(i);
    }
    if (any) save();
    return any;
}

int app_clock(int argc, char **argv) {
    prefs_load();
    if (argc > 2 && !strcmp(argv[1], "--ring")) {
        if (!due(atol(argv[2]))) return 0;
        win = win_open(was_timer ? "Timer" : "Alarm", "clock", 380, 260, W_FIXED | W_ONTOP, ring_frame, NULL);
        return app_run();
    }
    if (argc > 1) {
        static const char *const N[] = { "world", "alarms", "timer", "stopwatch" };
        for (int i = 0; i < 4; i++)
            if (!strcmp(argv[1], N[i])) tab = i;
    }
    win = win_open("Clock", "clock", 700, 560, 0, frame, NULL);
    return app_run();
}
