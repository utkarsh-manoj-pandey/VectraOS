// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Wellbeing: a journal, plans for the day and for meals, tasks, habits, water, focus and what comes of it all.
// The journal is a folder of text files (Documents/Journal), the rest one file: ~/.config/aura/wellbeing.
#include <sys/timerfd.h>
#include "edit.h"
#include "well.h"

struct well W = { .goal = 2000, .every = 90, .from = 540, .to = 1260, .breath = 0, .breaths = 3, .sound = 1 };
int today;
struct win *well_win;
const color WCOL[8] = { 0xFF5B8DEF, 0xFF2FA36B, 0xFFE5726B, 0xFFE9A23B, 0xFF8E6BF0, 0xFF35B4C6, 0xFFD6609F,
    0xFF7E8AA0 };
const color MOOD[6] = { 0xFF7E8AA0, 0xFFE5726B, 0xFFEE9A4D, 0xFFE3C34A, 0xFF9CC85A, 0xFF43B581 };
static const char *const MOOD_NAME[] = { "", "Awful", "Not good", "All right", "Good", "Great" };
enum {
    PG_TODAY,
    PG_JOURNAL,
    PG_PLAN,
    PG_MEALS,
    PG_TASKS,
    PG_HABITS,
    PG_WATER,
    PG_BREATHE,
    PG_GAMES,
    PG_QUOTES,
    PG_TRENDS,
    NPG
};
static const struct {
    const char *id, *icon, *name;
} PG[] = { { "today", "sun", "Today" }, { "journal", "book", "Journal" }, { "planner", "calendar", "Day planner" },
    { "meals", "meal", "Meals" }, { "tasks", "check-circle", "Tasks" }, { "habits", "repeat", "Habits" },
    { "water", "droplet", "Water" }, { "breathe", "wind", "Breathe" }, { "games", "brain", "Memory games" },
    { "quotes", "quote", "Quotes" }, { "trends", "chart-line", "Trends" } };
static int page, now_min;

// ---- the file -----------------------------------------------------------------------------------
static int by_day(const void *a, const void *b) { return ((const struct wday_ *)a)->d - ((const struct wday_ *)b)->d; }

struct wday_ *day_get(int d, bool make) {
    int lo = 0, hi = W.ndays;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (W.day[m].d < d) lo = m + 1;
        else hi = m;
    }
    if (lo < W.ndays && W.day[lo].d == d) return &W.day[lo];
    if (!make) return NULL;
    W.day = realloc(W.day, (W.ndays + 1) * sizeof(*W.day));
    memmove(W.day + lo + 1, W.day + lo, (W.ndays++ - lo) * sizeof(*W.day));
    W.day[lo] = (struct wday_){ .d = d };
    return &W.day[lo];
}

static void line_end(char *o, size_t n, const char *s) {  // text to the end of the line, tabs become blanks
    snprintf(o, n, "%s", s);
    for (char *p = o; *p; p++)
        if ((u8)*p < ' ') *p = ' ';
}

#define GROW(a, n) (a = realloc(a, ((n) + 1) * sizeof(*(a))), &(a)[(n)++])

static char *data_path(void) { return sfmt("%s/.config/aura/wellbeing", home_dir()); }

static void load(void) {
    char *b = read_file(data_path(), NULL), *sv;
    size_t no = 0, nf = 0;
    for (char *l = b ? strtok_r(b, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv)) {
        char k[16];
        int v[7] = { 0 }, n = 0;
        if (sscanf(l, "%15s%n", k, &n) != 1) continue;
        const char *a = l + n;
#define IS(w) (!strcmp(k, w))
        if (IS("day") && sscanf(a, "%d %d %d %d %d %d %d", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6) == 7 &&
            v[0] > 0) {
            struct wday_ *d = day_get(v[0], true);
            *d = (struct wday_){ v[0], CLAMP(v[1], 0, 20000), CLAMP(v[2], 0, 5), CLAMP(v[3], 0, 5), CLAMP(v[4], 0, 48),
                CLAMP(v[5], 0, 1440), v[6] };
        } else if (IS("habit") && W.nhabits < LEN(W.habit)) {
            struct habit *h = &W.habit[W.nhabits];
            char ic[16];
            if (sscanf(a, "%d %d %d %15s %n", v, v + 1, v + 2, ic, &n) != 4 || v[0] < 0 || v[0] > 31) continue;
            *h = (struct habit){ .id = v[0], .days = v[1] & 127, .col = v[2] & 7 };
            strcpy(h->icon, ic);
            line_end(h->name, sizeof(h->name), a + n);
            W.nhabits++;
        } else if (IS("task")) {
            if (sscanf(a, "%d %d %d %d %d %n", v, v + 1, v + 2, v + 3, v + 4, &n) != 5) continue;
            struct todo *t = GROW(W.todo, W.ntodos);
            *t = (struct todo){ v[0], v[1] & 3, MAX(v[2], 0), CLAMP(v[3], 0, 3), MAX(v[4], 0) };
            line_end(t->title, sizeof(t->title), a + n);
            W.last_id = MAX(W.last_id, v[0]);
        } else if (IS("plan")) {
            if (sscanf(a, "%d %d %d %d %d %d %n", v, v + 1, v + 2, v + 3, v + 4, v + 5, &n) != 6) continue;
            struct block *t = GROW(W.block, W.nblocks);
            *t = (struct block){ v[0], v[1], CLAMP(v[2], 0, 1425), CLAMP(v[3], 15, 1440), v[4] & 7, v[5] != 0 };
            if (t->to <= t->from) t->to = t->from + 15;
            line_end(t->title, sizeof(t->title), a + n);
            W.last_id = MAX(W.last_id, v[0]);
        } else if (IS("meal")) {
            if (sscanf(a, "%d %d %n", v, v + 1, &n) != 2) continue;
            struct meal *t = GROW(W.meal, W.nmeals);
            *t = (struct meal){ v[0], v[1] & 3 };
            line_end(t->text, sizeof(t->text), a + n);
        } else if (IS("buy")) {
            if (sscanf(a, "%d %n", v, &n) != 1) continue;
            struct buy *t = GROW(W.buy, W.nbuys);
            t->got = v[0];
            line_end(t->text, sizeof(t->text), a + n);
        } else if (IS("water") && sscanf(a, "%d %d %d %d %d", v, v + 1, v + 2, v + 3, v + 4) == 5) {
            W.goal = CLAMP(v[0], 500, 6000), W.every = CLAMP(v[1], 15, 480), W.from = CLAMP(v[2], 0, 1380),
            W.to = CLAMP(v[3], W.from, 1439), W.remind = v[4];
        } else if (IS("evening")) W.evening = atoi(a);
        else if (IS("still")) W.still = atoi(a);
        else if (IS("sound")) W.sound = atoi(a);
        else if (IS("breath") && sscanf(a, "%d %d", v, v + 1) == 2)
            W.breath = CLAMP(v[0], 0, 5), W.breaths = CLAMP(v[1], 1, 30);
        else if (IS("best") && sscanf(a, "%d %d", v, v + 1) == 2 && v[0] >= 0 && v[0] < NBEST) W.best[v[0]] = v[1];
        else if (IS("fav") && nf + strlen(a) + 2 < sizeof(W.fav))
            nf += snprintf(W.fav + nf, sizeof(W.fav) - nf, "%s", a);
        else if (IS("quote") && *a && no + strlen(a) + 2 < sizeof(W.own))
            no += snprintf(W.own + no, sizeof(W.own) - no, "%s\n", a + 1);
#undef IS
    }
    free(b);
    if (W.ndays) qsort(W.day, W.ndays, sizeof(*W.day), by_day);
}

static bool written(int d);

static void nudges(void) {  // the messages that the desktop shows, also when this window is closed
    char p[PATH_MAX], *o = NULL, *b, *sv;
    size_t n;
    snprintf(p, sizeof(p), "%s/.config/aura/nudges", home_dir());
    FILE *f = open_memstream(&o, &n);
    b = read_file(p, NULL);
    for (char *l = b ? strtok_r(b, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv))
        if (!strstr(l, "\twellbeing")) fprintf(f, "%s\n", l);
    struct wday_ *d = day_get(today, false);
    int have = d ? d->water : 0;
    if (W.remind)
        fprintf(f, "%d %d %d 127 %ld\tTime for some water\t%s\tdroplet\twellbeing water\n", W.every, W.from, W.to,
            have >= W.goal ? (long)moment(today + 1, 0) : 0,
            have ? sfmt("%d of %d ml so far today.", have, W.goal) : "Nothing yet today. A glass is a good start.");
    if (W.evening)
        fprintf(f, "0 %d %d 127 %ld\tHow was your day?\tTwo or three sentences are enough.\tbook\twellbeing journal\n",
            W.evening, W.evening, written(today) ? (long)moment(today + 1, 0) : 0);
    fclose(f);
    size_t m = b ? strlen(b) : 0;
    free(b);
    b = read_file(p, &m);
    if (n && (!b || strcmp(b, o))) write_file(p, o, n);
    else if (!n && b) unlink(p);
    free(b);
    free(o);
}

static u64 saved_at;

static u64 stamp(void) {
    struct stat s;
    return stat(data_path(), &s) ? 0 : (u64)s.st_mtim.tv_sec * 1000000000 + s.st_mtim.tv_nsec + s.st_size;
}

static bool refresh(void) {  // true when another program (a widget, the terminal) has added something
    u64 t = stamp();
    if (W.changed || !t || t == saved_at) return false;
    free(W.day), free(W.todo), free(W.block), free(W.meal), free(W.buy);
    W = (struct well){ .goal = 2000, .every = 90, .from = 540, .to = 1260, .breaths = 3, .sound = 1 };
    load();
    saved_at = t;
    return true;
}

static void save(void) {
    W.changed = false;
    char *o = NULL, *sv;
    size_t n;
    FILE *f = open_memstream(&o, &n);
    fprintf(f, "water %d %d %d %d %d\nevening %d\nstill %d\nsound %d\nbreath %d %d\n", W.goal, W.every, W.from, W.to,
        W.remind, W.evening, W.still, W.sound, W.breath, W.breaths);
    for (int i = 0; i < W.nhabits; i++)
        fprintf(f, "habit %d %d %d %s %s\n", W.habit[i].id, W.habit[i].days, W.habit[i].col, W.habit[i].icon,
            W.habit[i].name);
    for (int i = 0; i < W.ndays; i++) {
        struct wday_ *d = &W.day[i];
        if (d->water || d->mood || d->energy || d->sleep || d->focus || d->habits)
            fprintf(f, "day %d %d %d %d %d %d %d\n", d->d, d->water, d->mood, d->energy, d->sleep, d->focus,
                (int)d->habits);
    }
    for (int i = 0; i < W.ntodos; i++) {
        struct todo *t = &W.todo[i];
        fprintf(f, "task %d %d %d %d %d %s\n", t->id, t->prio, t->due, t->rep, t->done, t->title);
    }
    for (int i = 0; i < W.nblocks; i++) {
        struct block *t = &W.block[i];
        fprintf(f, "plan %d %d %d %d %d %d %s\n", t->id, t->day, t->from, t->to, t->col, t->done, t->title);
    }
    for (int i = 0; i < W.nmeals; i++)
        if (*W.meal[i].text) fprintf(f, "meal %d %d %s\n", W.meal[i].day, W.meal[i].kind, W.meal[i].text);
    for (int i = 0; i < W.nbuys; i++) fprintf(f, "buy %d %s\n", W.buy[i].got, W.buy[i].text);
    for (int i = 0; i < NBEST; i++)
        if (W.best[i]) fprintf(f, "best %d %d\n", i, W.best[i]);
    if (*W.fav) fprintf(f, "fav%s\n", W.fav);
    char *q = strdup(W.own);
    for (char *l = strtok_r(q, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) fprintf(f, "quote %s\n", l);
    free(q);
    fclose(f);
    mkdirs(sfmt("%s/.config/aura", home_dir()));
    if (write_file(data_path(), o, n)) say(sfmt("This cannot be saved: %s", strerror(errno)), true);
    free(o);
    saved_at = stamp();
    nudges();
}

// ---- small parts --------------------------------------------------------------------------------
void well_card(struct ui *u, struct rect r) {
    round_fill(u->c, r, T.rad, T.card);
    round_line(u->c, r, T.rad, 1, T.line);
}

struct rect well_title(struct ui *u, struct rect *r, const char *title, const char *text) {
    struct rect t = cut_top(r, 62);
    text_in(u->c, R(t.x + 24, t.y + 12, t.w * 0.6f, 26), 0, F_BOLD, 19, title, T.text);
    text_in(u->c, R(t.x + 24, t.y + 37, t.w * 0.66f, 18), 0, F_REG, T.fs - 0.5f, text, T.dim);
    return R(t.x + t.w * 0.55f, t.y + 16, t.w * 0.45f - 24, 32);
}

static struct rect card_title(
    struct ui *u, struct rect *r, const char *ic, const char *title) {  // returns room at the right
    struct rect t = cut_top(r, 34);
    icon(u->c, ic, R(t.x + 14, t.y + 12, 16, 16), T.accent);
    text_in(u->c, R(t.x + 38, t.y + 9, t.w - 50, 22), 0, F_BOLD, T.fs, title, T.text);
    return R(t.x + t.w * 0.5f, t.y + 6, t.w * 0.5f - 10, 28);
}

static void face(struct canvas *c, float x, float y, float r, int mood, color bg, color ink) {
    disc(c, x, y, r, bg);
    disc(c, x - r * 0.34f, y - r * 0.2f, r * 0.11f, ink);
    disc(c, x + r * 0.34f, y - r * 0.2f, r * 0.11f, ink);
    float k = (mood - 3) * 0.24f * r, w = r * 0.45f, m = y + r * 0.34f;
    p_begin(c);
    p_move(x - w, m - k * 0.45f);
    p_quad(x, m + k * 1.15f, x + w, m - k * 0.45f);
    p_stroke(r * 0.13f, ink);
}

static bool faces(struct ui *u, struct rect r, int *mood, float q) {  // true when one was chosen
    float gap = r.w / 5;
    bool ch = false;
    u64 first = ptr_id(u, mood);
    for (int i = 1; i <= 5; i++) {
        struct rect b = R(r.x + gap * (i - 1), r.y, gap, r.h);
        NOTE("mood\t%s", MOOD_NAME[i]);
        u64 id = first + i * 2;
        int h = ui_hit(u, id, b);
        float a = ui_anim(u, id + 50, h & H_HOVER || *mood == i ? 1 : 0, 14);
        bool on = *mood == i;
        face(u->c, b.x + gap / 2, b.y + r.h / 2, q * (1 + 0.12f * a), i,
            on || !*mood ? mix(T.card, MOOD[i], on ? 1 : 0.55f + 0.45f * a) : mix(T.card, MOOD[i], 0.25f + 0.4f * a),
            on || !*mood ? 0xFF2B2A33 : mix(T.card, 0xFF2B2A33, 0.6f));
        tooltip(u, b, MOOD_NAME[i]);
        if (h & H_CLICK) *mood = on ? 0 : i, ch = true;
    }
    return ch;
}

static bool tick(struct ui *u, struct rect r, bool on, color col, u64 id) {  // a round box to check
    NOTE("tick\t%s", on ? "done" : "to do");
    int h = ui_hit(u, id, inset(r, -4));
    float a = ui_anim(u, id + 1, on ? 1 : 0, 14), x = r.x + r.w / 2, y = r.y + r.h / 2, q = r.w / 2;
    ring(u->c, x, y, q - 0.75f, 1.6f, mix(h & H_HOVER ? col : T.faint, col, a));
    if (a > 0.02f) {
        disc(u->c, x, y, q * a, col);
        p_begin(u->c);
        p_move(x - q * 0.42f, y + q * 0.04f), p_line(x - q * 0.1f, y + q * 0.36f), p_line(x + q * 0.46f, y - q * 0.32f);
        p_stroke(q * 0.2f, alpha(0xFFFFFFFF, a));
    }
    return h & H_CLICK;
}

// a glass with water that moves; fill 0 to 1
static void glass(struct canvas *c, struct rect r, float fill_, double t, bool big) {
    float w0 = r.w * 0.5f, w1 = r.w * 0.38f, cx = r.x + r.w / 2, y0 = r.y, y1 = r.y + r.h;
#define SIDE(y) (w1 + (w0 - w1) * (y1 - (y)) / (y1 - y0))
    p_begin(c);
    p_move(cx - w0, y0), p_line(cx + w0, y0), p_line(cx + w1, y1 - 4), p_quad(cx + w1, y1, cx + w1 - 5, y1),
        p_line(cx - w1 + 5, y1), p_quad(cx - w1, y1, cx - w1, y1 - 4), p_close();
    p_fill(alpha(0xFF6FB7E8, T.dark ? 0.16f : 0.2f));
    float top = y1 - (y1 - y0) * 0.94f * clampf(fill_, 0, 1), a = r.h * (big ? 0.016f : 0.022f);
    if (fill_ > 0.005f)
        for (int k = 0; k < 2; k++) {
            float s = SIDE(top) - 2;
            p_begin(c);
            p_move(cx - w1 + 3, y1 - 5);
            for (int i = 0; i <= 16; i++) {
                float x = cx - s + 2 * s * i / 16;
                p_line(x,
                    top + a * sinf((float)fmod(t * (k ? 1.9 : 1.3), 6.2831853) + i * (k ? 0.55f : 0.4f) + k * 2) +
                        (k ? 0 : -a));
            }
            p_line(cx + w1 - 3, y1 - 5), p_quad(cx + w1 - 3, y1 - 3, cx + w1 - 6, y1 - 3), p_line(cx - w1 + 6, y1 - 3),
                p_quad(cx - w1 + 3, y1 - 3, cx - w1 + 3, y1 - 5);
            p_close();
            p_fill_grad(k ? 0xFF4AA8EC : 0xFF8ACBF6, k ? 0xFF2B7FD0 : 0xFF6CB6EE, 0, top, 0, y1);
        }
    if (fill_ > 0.1f && big) {
        p_begin(c);
        for (int i = 0; i < 9; i++) {
            float f = (float)fmod(t * (0.09 + 0.013 * i) + i * 0.37, 1), y = y1 - 8 - (y1 - 8 - top) * f,
                  s = SIDE(y) * 0.8f, x = cx + s * sinf(i * 2.4f), q = 1.5f + (i % 3);
            p_move(x + q, y), p_arc(x, y, q, q, 0, 6.2831853f), p_close();
        }
        p_fill(0x66FFFFFF);
    }
    p_begin(c);
    p_move(cx - w0, y0), p_line(cx - w1, y1 - 4), p_quad(cx - w1, y1, cx - w1 + 5, y1), p_line(cx + w1 - 5, y1),
        p_quad(cx + w1, y1, cx + w1, y1 - 4), p_line(cx + w0, y0);
    p_stroke(big ? 3 : 2, mix(T.faint, 0xFF6FB7E8, 0.5f));
    line(c, cx - w0 * 0.72f, y0 + r.h * 0.12f, cx - w1 * 0.76f, y0 + r.h * 0.62f, big ? 5 : 2.5f, 0x44FFFFFF);
#undef SIDE
}

static bool moving(struct ui *u, double secs) {  // pictures move only in the window that is used
    if (W.still || !(u->state & 1)) return false;
    ui_wake(u, secs);
    return true;
}

static double pic_time(struct ui *u) {
    static double t, last;
    if (!W.still && u->state & 1) t += clampf(u->t - last, 0, 0.2);
    last = u->t;
    return t;
}

// ---- tasks --------------------------------------------------------------------------------------
static bool open_today(const struct todo *t) { return !t->done && t->due && t->due <= today; }

static struct todo *task_add(const char *s, int due, int prio) {
    if (!*s) return NULL;
    struct todo *t = GROW(W.todo, W.ntodos);
    *t = (struct todo){ .id = ++W.last_id, .due = due, .prio = prio };
    line_end(t->title, sizeof(t->title), s);
    W.changed = true;
    return t;
}

static bool word_is(const char *w, int n, const char *s) { return (int)strlen(s) == n && !strncasecmp(w, s, n); }

static int day_word(const char *w, int n) {  // "friday", "fri" … as the next such day, or 0
    for (int i = 0; i < 7; i++)
        if (word_is(w, n, WD[i]) ||
            (n == 3 && !strncasecmp(w, WD[i], 3) && strncasecmp(w, "sun", 3) && strncasecmp(w, "sat", 3)))
            return today + ((i - wday(today) + 6) % 7) + 1;
    return 0;
}

// "Pay the rent every month 1 jan !!": the words about time and weight are taken out of the title
static struct todo *task_parse(const char *s) {
    struct todo t = { 0 };
    char out[160] = "";
    int n = 0;
    while (*s) {
        while (*s == ' ') s++;
        int k = strcspn(s, " "), day, len = 0;
        const char *next = s + k;
        while (*next == ' ') next++;
        int nk = strcspn(next, " ");
        if (!k) break;
        if (word_is(s, k, "!") || word_is(s, k, "!!")) t.prio |= k == 2 ? 3 : 1, len = k;
        else if (word_is(s, k, "today")) t.due = today, len = k;
        else if (word_is(s, k, "tomorrow")) t.due = today + 1, len = k;
        else if (word_is(s, k, "every") && nk) {
            int rep = word_is(next, nk, "day") ? 1
                : word_is(next, nk, "week")    ? 2
                : word_is(next, nk, "month")   ? 3
                : day_word(next, nk)           ? 2
                                               : 0;
            if (rep) {
                t.rep = rep;
                if (day_word(next, nk)) t.due = day_word(next, nk);
                else if (!t.due) t.due = today;
                len = (int)(next - s) + nk;
            }
        } else if ((day = day_word(s, k))) t.due = day, len = k;
        else if (isdigit((u8)*s) && k <= 2 && nk >= 3) {
            for (int m = 0; m < 12; m++)
                if (!strncasecmp(next, MN[m], 3) && (nk == 3 || word_is(next, nk, MN[m]))) {
                    int y, mo, d;
                    from_day(today, &y, &mo, &d);
                    if (atoi(s) < 1 || atoi(s) > mdays(y, m + 1)) break;
                    t.due = to_day(y, m + 1, atoi(s));
                    if (t.due < today) t.due = to_day(y + 1, m + 1, atoi(s));
                    len = (int)(next - s) + nk;
                }
        }
        if (!len && n + k + 2 < (int)sizeof(out)) n += snprintf(out + n, sizeof(out) - n, "%s%.*s", n ? " " : "", k, s);
        s += len ? len : k;
    }
    struct todo *r = task_add(n ? out : "", t.due, t.prio);
    if (r) r->rep = t.rep;
    return r;
}

static void task_done(struct todo *t) {
    W.changed = true;
    if (t->done) {
        t->done = 0;
        return;
    }
    t->done = today;
    if (t->rep) {  // the next one
        struct todo k = *t;
        k.id = ++W.last_id;
        k.done = 0;
        k.due = MAX(k.due, 1);
        do {
            if (k.rep == 3) {
                int y, m, d;
                from_day(k.due, &y, &m, &d);
                if (++m > 12) m = 1, y++;
                k.due = to_day(y, m, MIN(d, mdays(y, m)));
            } else k.due += k.rep == 1 ? 1 : 7;
        } while (k.due <= today);
        t->rep = 0;
        *GROW(W.todo, W.ntodos) = k;
    }
}

static const char *due_str(int d) {
    int k = d - today;
    if (k == 0) return "Today";
    if (k == 1) return "Tomorrow";
    if (k == -1) return "Yesterday";
    if (k > 1 && k < 7) return WD[wday(d)];
    int y, m, q, y0, m0, d0;
    from_day(d, &y, &m, &q);
    from_day(today, &y0, &m0, &d0);
    return y == y0 ? sfmt("%d %.3s", q, MN[m - 1]) : sfmt("%d %.3s %d", q, MN[m - 1], y);
}

// ---- time to concentrate ------------------------------------------------------------------------
static struct {
    double end;
    int len, task, fd;
} F = { .fd = -1, .len = 25 };

static void focus_go(int task) {
    F.end = F.end ? 0 : now_s() + F.len * 60;
    F.task = F.end ? task : 0;
    if (F.fd < 0) return;
    struct itimerspec s = { 0 };
    if (F.end) s.it_value.tv_sec = F.len * 60;
    timerfd_settime(F.fd, 0, &s, NULL);
}

static void focus_end(int fd, void *d) {
    (void)d;
    u64 n;
    if (read(fd, &n, 8) != 8 || !F.end) return;
    F.end = 0;
    today = now_day(NULL);
    refresh();
    day_get(today, true)->focus += F.len;
    save();
    play_sound("done");
    notify(
        "Well done", sfmt("%d minutes of concentration. Stand up for a moment, drink something.", F.len), "wellbeing");
    if (!well_win) app_quit(0);
    else win_redraw(well_win);
}

static void focus_card(struct ui *u, struct rect r) {
    struct rect in = r, t = card_title(u, &in, "target", "Concentrate");
    int sum = 0;
    struct wday_ *d = day_get(today, false);
    if (d) sum = d->focus;
    if (sum) text_in(u->c, t, A_RIGHT, F_REG, T.fs - 1, sfmt("%d min today", sum), T.dim);
    float q = MIN(in.h - 14, 78) / 2, x = in.x + 18 + q, y = in.y + in.h / 2 - 2;
    double left = F.end ? F.end - now_s() : F.len * 60;
    ring(u->c, x, y, q - 3, 5, T.hover);
    if (F.end) {
        arc(u->c, x, y, q - 3, -1.5708f, -1.5708f + 6.2831853f * (float)(1 - left / (F.len * 60)), 5, T.accent);
        ui_wake(u, 0.5);
    }
    text_in(u->c, R(x - q, y - 12, 2 * q, 24), A_CENTER, F_MED, 16,
        F.end ? sfmt("%d:%02d", (int)left / 60, (int)left % 60) : sfmt("%d", F.len), T.text);
    struct rect b = R(x + q + 14, y - 34, in.x + in.w - x - q - 28, 32);
    if (F.end) {
        const char *n = "One thing at a time";
        for (int i = 0; i < W.ntodos; i++)
            if (W.todo[i].id == F.task) n = W.todo[i].title;
        text_wrap(u->c, R(b.x, b.y, b.w, 34), 0, F_REG, T.fs - 0.5f, n, T.dim);
        b.y += 38;
        if (button(u, b, "stop|Stop", 0)) focus_go(0);
        return;
    }
    static const int M[] = { 15, 25, 45, 60 };
    int s = 1;
    for (int i = 0; i < 4; i++)
        if (F.len == M[i]) s = i;
    if (segmented(u, b, "15|25|45|60", &s)) F.len = M[s];
    b.y += 38;
    if (button(u, b, "play|Start", B_PRIMARY)) focus_go(0);
}

// ---- habits -------------------------------------------------------------------------------------
static bool habit_due(const struct habit *h, int d) { return h->days >> wday(d) & 1; }

static bool habit_on(const struct habit *h, int d) {
    struct wday_ *k = day_get(d, false);
    return k && k->habits >> h->id & 1;
}

static int streak(const struct habit *h) {  // days in a row; a day that is not over yet does no harm
    int n = 0, d = today;
    if (!habit_on(h, d)) d--;
    for (int i = 0; i < 3650; i++, d--) {
        if (habit_on(h, d)) n++;
        else if (habit_due(h, d)) break;
    }
    return n;
}

static void habit_flip(const struct habit *h, int d) {
    day_get(d, true)->habits ^= 1u << h->id;
    W.changed = true;
}

static void water_add(int ml) {
    struct wday_ *d = day_get(today, true);
    bool was = d->water >= W.goal;
    d->water = CLAMP(d->water + ml, 0, 20000);
    W.changed = true;
    if (ml > 0) tone(520 + d->water % 700, 0.12f, 0.25f);
    if (!was && d->water >= W.goal) say("That is all the water for today. Very good!", false);
}

// ---- today --------------------------------------------------------------------------------------
static const char *my_name(void) {
    static char n[64];
    if (!*n) {
        struct passwd *p = getpwuid(getuid());
        snprintf(n, sizeof(n), "%s", p && *p->pw_gecos ? p->pw_gecos : p ? p->pw_name : "");
        n[strcspn(n, " ,")] = 0;
        *n = toupper((u8)*n);
    }
    return n;
}

static struct scenery sky_now(void) {
    int h = now_min / 60, y, m, d;
    from_day(today, &y, &m, &d);
    struct scenery s = { .sky = h < 6 || h >= 21 ? SKY_NIGHT
            : h < 8 || h >= 18                   ? SKY_DUSK
            : h < 11                             ? SKY_FOREST
                                                 : SKY_DAY,
        .trees = 0.7f,
        .birds = 0.3f,
        .wind = 0.15f };
    if (s.sky == SKY_NIGHT) s.birds = 0, s.flies = 0.5f;
    if ((m == 12 || m == 1) && h >= 8 && h < 18) s.sky = SKY_WINTER, s.snow = 0.3f, s.birds = 0;
    return s;
}

static void go(int p) {
    if (page != p) play_end();
    page = p;
}

static void add_line(struct ui *u, struct rect r, const char *hint) {  // a task in one line
    static char b[160];
    if (textbox(u, r, b, sizeof(b), hint, 0) == 2 && task_parse(b)) *b = 0;
}

static void page_today(struct ui *u, struct rect r) {
    double t = pic_time(u);
    struct rect h = cut_top(&r, CLAMP(r.h * 0.25f, 120, 178));
    struct scenery s = sky_now();
    scenery_draw(u->c, h, &s, t);
    moving(u, 0.06);
    round_grad(u->c, h, 0, 0x22000000, 0x99000000);
    int hr = now_min / 60;
    const char *hi = sfmt("Good %s",
                   hr < 5        ? "night"
                       : hr < 12 ? "morning"
                       : hr < 18 ? "afternoon"
                                 : "evening"),
               *whole = *my_name() ? sfmt("%s, %s", hi, my_name()) : hi;
    text_in(u->c, R(h.x + 24, h.y + h.h - 74, h.w * 0.46f, 32), 0, F_BOLD, 24,
        text_w(F_BOLD, 24, whole) < h.w * 0.46f ? whole : hi, 0xFFFFFFFF);
    text_in(u->c, R(h.x + 24, h.y + h.h - 40, h.w * 0.46f, 20), 0, F_REG, T.fs + 0.5f, day_str(today), 0xE8FFFFFF);
    const char *by, *q = quote_of_day(today, &by);
    struct rect qr = R(h.x + h.w * 0.5f, h.y + 16, h.w * 0.5f - 24, h.h - 32);
    float qh = text_wrap(NULL, R(0, 0, qr.w, 200), A_RIGHT, F_SERIFITALIC, 15, q, 0);
    if (qh < qr.h - 18) {
        NOTE("quote\t%s", by);
        int k = ui_hit(u, 41, qr);
        text_wrap(u->c, R(qr.x, qr.y + qr.h - qh - 20, qr.w, qh + 4), A_RIGHT, F_SERIFITALIC, 15, q, 0xFFFFFFFF);
        text_in(u->c, R(qr.x, qr.y + qr.h - 16, qr.w, 18), A_RIGHT, F_REG, T.fs - 1, by, 0xD8FFFFFF);
        if (k & H_HOVER) u->cursor = CUR_HAND;
        if (k & H_CLICK) go(PG_QUOTES);
    }
    static struct scroll sc;
    bool two = r.w < 720;
    float need = two ? 650 : 470;
    struct rect c = scroll_begin(u, r, &sc), at[6], b;
    c = R(c.x + 20, c.y + 16, c.w - 40, MAX(need, r.h) - 32);
    float g = 14, w = two ? (c.w - g) / 2 : (c.w - 2 * g) / 3;
    for (int i = 0; i < 6; i++) {  // mood, water, focus; tasks, habits, the plan
        if (!two)
            at[i] =
                i < 3 ? R(c.x + i * (w + g), c.y, w, 142) : R(c.x + (i - 3) * (w + g), c.y + 142 + g, w, c.h - 142 - g);
        else at[i] = i < 2 ? R(c.x + i * (w + g), c.y, w, 142) : R(0, 0, 0, 0);
    }
    if (two) {
        float y = c.y + 142 + g, rest = c.h - 142 - g;
        at[2] = R(c.x, y, w, 142), at[4] = R(c.x, y + 142 + g, w, rest - 142 - g);
        at[3] = R(c.x + w + g, y, w, (rest - g) / 2), at[5] = R(c.x + w + g, y + (rest + g) / 2, w, (rest - g) / 2);
    }
    // how it goes
    b = at[0];
    well_card(u, b);
    struct wday_ *d = day_get(today, false);
    int mood = d ? d->mood : 0;
    card_title(u, &b, "smile", mood ? "Today is" : "How are you today?");
    if (mood) text_in(u->c, R(b.x + 104, b.y - 25, 100, 22), 0, F_BOLD, T.fs, MOOD_NAME[mood], MOOD[mood]);
    if (faces(u, R(b.x + 12, b.y + 2, b.w - 24, 56), &mood, 19)) day_get(today, true)->mood = mood, W.changed = true;
    if (button(u, R(b.x + 12, b.y + 66, b.w - 24, 30), written(today) ? "book|Go on writing" : "book|Write about it",
            B_GHOST | B_SMALL))
        go(PG_JOURNAL);
    // water
    b = at[1];
    well_card(u, b);
    int have = d ? d->water : 0;
    struct rect wr = card_title(u, &b, "droplet", "Water");
    if (icon_button(u, cut_right(&wr, 28), "gear", "Goal and reminders", B_SMALL)) go(PG_WATER);
    static float level;
    level += (clampf((float)have / W.goal, 0, 1) - level) * 0.18f;
    if (fabsf(level - clampf((float)have / W.goal, 0, 1)) > 0.004f) ui_wake(u, 0.03);
    glass(u->c, R(b.x + 20, b.y + 6, 62, 84), level, t, false);
    text_in(u->c, R(b.x + 100, b.y + 6, b.w - 110, 26), 0, F_BOLD, 19, sfmt("%d ml", have), T.text);
    text_in(u->c, R(b.x + 100, b.y + 32, b.w - 110, 18), 0, F_REG, T.fs - 1,
        have >= W.goal ? "Goal reached" : sfmt("of %d", W.goal), have >= W.goal ? T.good : T.dim);
    if (button(u, R(b.x + 100, b.y + 58, MIN(b.w - 114, 118), 32), "plus|250 ml", B_PRIMARY)) water_add(250);
    b = at[2];
    well_card(u, b);
    focus_card(u, b);
    // tasks
    b = at[3];
    well_card(u, b);
    struct rect in = b, k = card_title(u, &in, "check-circle", "To do today");
    int n = 0, more = 0;
    for (int i = 0; i < W.ntodos; i++) n += open_today(&W.todo[i]);
    if (n) text_in(u->c, k, A_RIGHT, F_REG, T.fs - 1, sfmt("%d left", n), T.dim);
    struct rect add = cut_bottom(&in, 46);
    add_line(u, inset2(add, 12, 7), "Another task …");
    float y = in.y + 2;
    for (int i = 0; i < W.ntodos; i++) {
        struct todo *e = &W.todo[i];
        if (!open_today(e) && e->done != today) continue;
        if (y + 34 > in.y + in.h) {
            more++;
            continue;
        }
        struct rect l = R(in.x + 8, y, in.w - 16, 32);
        y += 33;
        if (tick(u, R(l.x + 7, l.y + 7, 18, 18), e->done, e->prio & 1 ? T.bad : T.accent, 5000 + e->id * 4)) {
            task_done(e);
            u->again = true;
            break;
        }
        text_in(u->c, R(l.x + 34, l.y, l.w - 38, l.h), 0, F_REG, T.fs, e->title,
            e->done                          ? T.faint
                : e->due < today && !e->done ? T.bad
                                             : T.text);
    }
    if (y == in.y + 2)
        text_wrap(u->c, R(in.x + 20, in.y + 22, in.w - 40, 60), A_CENTER, F_REG, T.fs,
            "Nothing for today. Enjoy it, or write something down below.", T.dim);
    if (more)
        text_in(u->c, R(in.x, in.y + in.h - 6, in.w, 16), A_CENTER, F_REG, T.fs - 2, sfmt("and %d more", more), T.dim);
    // habits
    b = at[4];
    well_card(u, b);
    in = b;
    k = card_title(u, &in, "repeat", "Habits");
    if (icon_button(u, cut_right(&k, 28), "chart-line", "All of them", B_SMALL)) go(PG_HABITS);
    y = in.y + 2;
    for (int i = 0; i < W.nhabits; i++) {
        struct habit *e = &W.habit[i];
        if (!habit_due(e, today) || y + 38 > in.y + in.h) continue;
        struct rect l = R(in.x + 8, y, in.w - 16, 36);
        y += 38;
        bool on = habit_on(e, today);
        NOTE("habit\t%s", e->name);
        int hh = ui_hit(u, 6000 + e->id, l);
        round_fill(u->c, l, T.rad_s, on ? alpha(WCOL[e->col], 0.2f) : hh & H_HOVER ? T.hover : 0);
        disc(u->c, l.x + 19, l.y + 18, 13, on ? WCOL[e->col] : T.hover);
        icon(u->c, on ? "check" : e->icon, R(l.x + 11.5f, l.y + 10.5f, 15, 15), on ? 0xFFFFFFFF : WCOL[e->col]);
        text_in(u->c, R(l.x + 42, l.y, l.w - 90, l.h), 0, F_MED, T.fs, e->name, T.text);
        int st = streak(e);
        if (st > 1) {
            icon(u->c, "flame", R(l.x + l.w - 42, l.y + 11, 14, 14), 0xFFEE8A3C);
            text_in(u->c, R(l.x + l.w - 30, l.y, 26, l.h), A_LEFT, F_MED, T.fs - 1, sfmt("%d", st), T.dim);
        }
        if (hh & H_CLICK) {
            habit_flip(e, today);
            if (!on) tone(660, 0.1f, 0.2f), tone(990, 0.16f, 0.2f);
        }
    }
    if (!W.nhabits) {
        text_wrap(u->c, R(in.x + 20, in.y + 22, in.w - 40, 60), A_CENTER, F_REG, T.fs, "Small things, done every day.",
            T.dim);
        if (button(u, R(in.x + in.w / 2 - 70, in.y + 62, 140, 32), "plus|Begin one", 0)) go(PG_HABITS);
    }
    // the plan
    b = at[5];
    well_card(u, b);
    in = b;
    k = card_title(u, &in, "calendar", "My day");
    if (icon_button(u, cut_right(&k, 28), "edit", "Plan the day", B_SMALL)) go(PG_PLAN);
    y = in.y + 2;
    static const char *const MEAL[] = { "Breakfast", "Lunch", "Dinner", "Snack" };
    for (int pass = 0; pass < 2; pass++) {
        int last = -1;
        for (int z = 0; pass == 0 && z < W.nblocks; z++) {
            struct block *e = NULL;
            for (int i = 0; i < W.nblocks; i++)
                if (W.block[i].day == today && W.block[i].from * 2000 + i > last && (!e || W.block[i].from < e->from))
                    e = &W.block[i];
            if (!e) break;
            last = e->from * 2000 + (int)(e - W.block);
            if (e->to < now_min - 30 || y + 36 > in.y + in.h) continue;
            bool nowb = e->from <= now_min && e->to > now_min;
            struct rect l = R(in.x + 10, y, in.w - 20, 34);
            y += 38;
            round_fill(u->c, l, T.rad_s, alpha(WCOL[e->col], nowb ? 0.3f : 0.14f));
            round_fill(u->c, R(l.x, l.y + 5, 3, l.h - 10), 1.5f, WCOL[e->col]);
            text_in(u->c, R(l.x + 11, l.y, 50, l.h), 0, F_REG, T.fs - 1, hm(e->from), T.dim);
            text_in(u->c, R(l.x + 62, l.y, l.w - 68, l.h), 0, F_MED, T.fs, *e->title ? e->title : "Untitled", T.text);
        }
        for (int i = 0; pass && i < 4; i++)
            for (int j = 0; j < W.nmeals; j++)
                if (W.meal[j].day == today && W.meal[j].kind == i && *W.meal[j].text && y + 26 < in.y + in.h) {
                    icon(u->c, i == 3 ? "gift" : i ? "meal" : "cup", R(in.x + 18, y + 5, 14, 14), T.dim);
                    text_in(u->c, R(in.x + 40, y, in.w - 50, 24), 0, F_REG, T.fs - 0.5f,
                        sfmt("%s: %s", MEAL[i], W.meal[j].text), T.dim);
                    y += 26;
                }
    }
    if (y == in.y + 2)
        text_wrap(u->c, R(in.x + 20, in.y + 22, in.w - 40, 60), A_CENTER, F_REG, T.fs,
            "No plans yet for the rest of the day.", T.dim);
    scroll_end(u, r, &sc, need);
}

// ---- the journal --------------------------------------------------------------------------------
static struct edit ed;
static int jday, jy, jm;  // the page that is open, the month that is shown
static double typed;
static bool jfocus;
static char jsearch[64];
static struct entry {
    int day;
    char line[100];
} *ents;
static int nents;
static bool stale = true;

static const char *PROMPTS[] = { "What went well today?", "What am I grateful for?", "What did I learn?",
    "Who made me smile, and why?", "What would I do differently?", "What has been on my mind?",
    "What gave me energy, and what took it?", "What do I want to remember about today?",
    "What did I do for somebody else?", "What did I do only for myself?", "What am I looking forward to?",
    "Which small thing was beautiful?", "What was difficult, and how did I deal with it?", "What can I let go of?",
    "How did my body feel today?", "What did I put off, and why?", "What would I tell a friend in my place?",
    "What am I proud of?", "What surprised me?", "What is one thing that I can do better tomorrow?",
    "What does a good day look like for me?", "What made me laugh?", "Which habit helps me at the moment?",
    "What do I need more of? What less?", "If today had a title, what would it be?" };

static const char *jdir(void) { return sfmt("%s/Documents/Journal", home_dir()); }

static const char *jpath(int d) {
    int y, m, k;
    from_day(d, &y, &m, &k);
    return sfmt("%s/%04d-%02d-%02d.md", jdir(), y, m, k);
}

static bool written(int d) {
    struct stat s;
    return !stat(jpath(d), &s) && s.st_size > 0;
}

static void jload(int d) {
    jday = d;
    from_day(d, &jy, &jm, &(int){ 0 });
    if (access(jpath(d), F_OK) || ed_load(&ed, jpath(d))) ed_set(&ed, "", 0);
    ed_goto(&ed, ed.nl - 1, 1 << 20);
    jfocus = true;
}

static void jstore(void) {
    if (!jday || !ed_dirty(&ed)) return;
    size_t n;
    char *t = ed_text(&ed, &n), p[PATH_MAX];
    snprintf(p, sizeof(p), "%s", jpath(jday));
    bool empty = strspn(t, " \n\r\t") == n;
    free(t);
    if (empty) unlink(p), ed.saved = ed.at;
    else {
        mkdirs(jdir());
        if (ed_save(&ed, p)) say(sfmt("The page cannot be saved: %s", strerror(errno)), true);
    }
    stale = true;
    if (jday == today) nudges();
}

static int newest(const void *a, const void *b) {
    return ((const struct entry *)b)->day - ((const struct entry *)a)->day;
}

static void jlist(void) {
    stale = false;
    nents = 0;
    DIR *d = opendir(jdir());
    struct dirent *e;
    while (d && (e = readdir(d))) {
        int y, m, k, n = 0;
        if (sscanf(e->d_name, "%4d-%2d-%2d.md%n", &y, &m, &k, &n) != 3 || !n || e->d_name[n] || m < 1 || m > 12 ||
            k < 1 || k > 31)
            continue;
        char *t = read_file(sfmt("%s/%s", jdir(), e->d_name), NULL);
        if (!t) continue;
        const char *hit = *jsearch ? strcasestr(t, jsearch) : t;
        if (hit) {
            while (hit > t && hit[-1] != '\n' && *jsearch) hit--;
            hit += strspn(hit, " \n\r\t#*-");
            struct entry *x = GROW(ents, nents);
            x->day = to_day(y, m, k);
            line_end(x->line, sizeof(x->line), sfmt("%.*s", (int)MIN(strcspn(hit, "\n"), 90), hit));
        }
        free(t);
    }
    if (d) closedir(d);
    if (nents) qsort(ents, nents, sizeof(*ents), newest);
}

static void page_journal(struct ui *u, struct rect r) {
    if (!jday) jload(today);
    if (stale) jlist();
    struct rect l = cut_left(&r, MIN(246, r.w * 0.34f));
    fill(u->c, l, T.side);
    fill(u->c, R(l.x + l.w - 1, l.y, 1, l.h), T.line);
    struct rect m = cut_top(&l, 40);
    if (icon_button(u, R(m.x + 8, m.y + 6, 28, 28), "chevron-left", "The month before", 0) && --jm < 1) jm = 12, jy--;
    if (icon_button(u, R(m.x + m.w - 38, m.y + 6, 28, 28), "chevron-right", "The next month", 0) && ++jm > 12)
        jm = 1, jy++;
    text_in(u->c, m, A_CENTER, F_BOLD, T.fs, sfmt("%s %d", MN[jm - 1], jy), T.text);
    float cw = (l.w - 20) / 7;
    int first = to_day(jy, jm, 1), off = (wday(first) + 6) % 7, nd = mdays(jy, jm), open = 0;
    for (int i = 0; i < 7; i++)
        text_in(u->c, R(l.x + 10 + i * cw, l.y, cw, 18), A_CENTER, F_REG, T.fs - 2.5f, sfmt("%.2s", WD[(i + 1) % 7]),
            T.faint);
    for (int i = 0; i < nd; i++) {
        int d = first + i, at = off + i;
        struct rect b = R(l.x + 10 + at % 7 * cw, l.y + 20 + at / 7 * 30, cw, 30);
        struct wday_ *k = day_get(d, false);
        bool has = false;
        for (int j = 0; j < nents && !*jsearch; j++) has |= ents[j].day == d;
        NOTE("day\t%d", i + 1);
        int h = d > today ? 0 : ui_hit(u, 7000 + d, b);
        if (k && k->mood) disc(u->c, b.x + cw / 2, b.y + 14, 13, alpha(MOOD[k->mood], 0.75f));
        if (d == jday) ring(u->c, b.x + cw / 2, b.y + 14, 13.5f, 2, T.accent);
        else if (h & H_HOVER) ring(u->c, b.x + cw / 2, b.y + 14, 13.5f, 1, T.dim);
        text_in(u->c, R(b.x, b.y, b.w, 28), A_CENTER, d == today ? F_BOLD : F_REG, T.fs - 1, sfmt("%d", i + 1),
            d > today          ? T.faint
                : k && k->mood ? 0xFF24232B
                : d == today   ? T.accent
                               : T.text);
        if (has) disc(u->c, b.x + cw / 2, b.y + 26, 1.8f, k && k->mood ? 0xFF24232B : T.accent);
        if (h & H_CLICK) open = d;
    }
    cut_top(&l, 20 + (off + nd + 6) / 7 * 30 + 8);
    if (textbox(u, inset2(cut_top(&l, 40), 10, 4), jsearch, sizeof(jsearch), "Search the journal", 0)) stale = true;
    static struct scroll sc;
    struct rect c = scroll_begin(u, l, &sc);
    for (int i = 0; i < nents; i++) {
        struct rect b = R(c.x + 6, c.y + 4 + i * 48, c.w - 14, 46);
        if (b.y > l.y + l.h || b.y + b.h < l.y) continue;
        NOTE("row\t%s", ents[i].line);
        if (list_row(u, b, (void *)(long)(9000 + ents[i].day), ents[i].day == jday) & H_CLICK) open = ents[i].day;
        text_in(u->c, R(b.x + 10, b.y + 5, b.w - 20, 18), 0, F_MED, T.fs - 0.5f, due_str(ents[i].day), T.text);
        text_in(u->c, R(b.x + 10, b.y + 23, b.w - 20, 18), 0, F_REG, T.fs - 1.5f, ents[i].line, T.dim);
    }
    if (!nents)
        text_wrap(u->c, R(l.x + 16, l.y + 16, l.w - 32, 60), A_CENTER, F_REG, T.fs - 0.5f,
            *jsearch ? "Nothing found" : "Your pages will be listed here.", T.dim);
    scroll_end(u, l, &sc, nents * 48 + 10);
    // the page
    struct rect t = cut_top(&r, 56);
    text_in(u->c, R(t.x + 24, t.y + 14, t.w - 160, 28), 0, F_SERIFBOLD, t.w < 400 ? 17 : 20, day_str(jday), T.text);
    struct rect z = cut_right(&t, 132);
    if (icon_button(u, R(z.x + 92, z.y + 12, 32, 32), "folder", "The pages are text files in Documents/Journal", 0))
        mkdirs(jdir()), launch(sfmt("files %s", shell_quote(jdir())));
    if (icon_button(u, R(z.x + 56, z.y + 12, 32, 32), "chevron-right", "The next day", jday >= today ? B_OFF : 0))
        open = jday + 1;
    if (icon_button(u, R(z.x + 22, z.y + 12, 32, 32), "chevron-left", "The day before", 0)) open = jday - 1;
    struct rect f = cut_top(&r, 44);
    struct wday_ *k = day_get(jday, false), e = k ? *k : (struct wday_){ .d = jday };
    bool ch = faces(u, R(f.x + 18, f.y, 180, 40), &e.mood, 14);
    float x = f.x + 216;
    text_in(u->c, R(x, f.y, 52, 40), 0, F_REG, T.fs - 0.5f, "Energy", T.dim);
    for (int i = 1; i <= 5; i++) {
        struct rect b = R(x + 50 + (i - 1) * 20, f.y + 10, 20, 20);
        NOTE("energy\t%d", i);
        int h = ui_hit(u, 7700 + i, b);
        icon(u->c, "zap", inset(b, 1.5f), i <= e.energy ? 0xFFE9A23B : h & H_HOVER ? T.dim : T.faint);
        tooltip(u, b, sfmt("%d of 5", i));
        if (h & H_CLICK) e.energy = e.energy == i ? 0 : i, ch = true;
    }
    x += 172;
    if (r.x + r.w - x > 190) {
        text_in(u->c, R(x, f.y, 40, 40), 0, F_REG, T.fs - 0.5f, "Slept", T.dim);
        float s = e.sleep / 2.0f;
        if (slider(u, R(x + 40, f.y + 4, MIN(120, r.x + r.w - x - 110), 32), &s, 0, 12))
            e.sleep = (int)(s * 2 + 0.5f), ch = true;
        text_in(u->c, R(x + 48 + MIN(120, r.x + r.w - x - 110), f.y, 50, 40), 0, F_MED, T.fs - 0.5f,
            e.sleep ? sfmt("%.1f h", e.sleep / 2.0f) : "–", T.text);
    }
    if (ch) *day_get(jday, true) = e, W.changed = true;
    struct rect foot = cut_bottom(&r, 46);
    int words = 0;
    for (int i = 0; i < ed.nl; i++)
        for (int j = 0, in = 0; j < ed.ln[i].n; j++) {
            bool sp_ = isspace((u8)ed.ln[i].s[j]);
            words += !sp_ && !in;
            in = !sp_;
        }
    text_in(u->c, R(foot.x + 24, foot.y, 200, 46), 0, F_REG, T.fs - 1,
        sfmt("%d %s%s", words, words == 1 ? "word" : "words",
            ed_dirty(&ed) ? ""
                : words   ? "  ·  saved"
                          : ""),
        T.dim);
    struct rect qb = R(foot.x + foot.w - 212, foot.y + 7, 192, 32);
    if (button(u, qb, "sparkle|Ask me something", 0)) {
        const char *q = PROMPTS[rand() % LEN(PROMPTS)];
        bool empty = ed.nl == 1 && !ed.ln[0].n;
        ed_goto(&ed, ed.nl - 1, 1 << 20);
        const char *ins = sfmt("%s%s\n", empty ? "" : ed.ln[ed.nl - 1].n ? "\n\n" : "\n", q);
        ed_insert(&ed, ins, strlen(ins));
        jfocus = true;
        typed = u->t;
    }
    struct rect p = inset2(r, 16, 4);
    round_fill(u->c, p, T.rad, T.dark ? 0xFF1D1C22 : 0xFFFFFDF7);
    round_line(u->c, p, T.rad, 1, T.line);
    fill(u->c, R(p.x + 34, p.y + 1, 1, p.h - 2), alpha(0xFFE5726B, 0.35f));
    ed.font = F_SERIF;
    ed.size = P.font_size + 3;
    ed.wrap = ed.plain = true;
    ed.nums = ed.code = ed.complete = false;
    if (jfocus) u->focus = ptr_id(u, &ed), jfocus = false;
    struct rect tx = R(p.x + 46, p.y + 10, p.w - 56, p.h - 18);
    if (ed_view(u, tx, &ed)) typed = u->t;
    if (ed.nl == 1 && !ed.ln[0].n)
        text_in(u->c, R(tx.x + 15, tx.y + 1, tx.w - 20, 26), 0, F_SERIFITALIC, ed.size,
            jday == today ? "Dear journal …" : "Nothing was written on this day.", T.faint);
    if (ed_dirty(&ed)) {
        if (u->t - typed > 1.2) jstore();
        else ui_wake(u, 1.3);
    }
    if (open) {
        jstore();
        jload(open);
        u->again = true;
    }
}

// ---- the day, hour by hour ----------------------------------------------------------------------
enum { H0 = 5 };                                         // the first hour that is shown
static int pday, held = -1, hold, hold_off, bedit = -1;  // hold: 1 moves, 2 longer or shorter, 3 new
static bool held_moved;

static int by_from(const void *a, const void *b) {
    const struct block *x = a, *y = b;
    return x->day != y->day ? x->day - y->day : x->from != y->from ? x->from - y->from : x->id - y->id;
}

static struct block *block_of(int id) {
    for (int i = 0; i < W.nblocks; i++)
        if (W.block[i].id == id) return &W.block[i];
    return NULL;
}

static struct block *block_add(int day, int from, int to, const char *title) {
    struct block *b = GROW(W.block, W.nblocks);
    *b = (struct block){ .id = ++W.last_id, .day = day, .from = from, .to = to, .col = W.last_id % 7 };
    snprintf(b->title, sizeof(b->title), "%s", title);
    W.changed = true;
    return b;
}

static void block_drop(int id) {
    struct block *b = block_of(id);
    if (!b) return;
    memmove(b, b + 1, (W.block + --W.nblocks - b) * sizeof(*b));
    W.changed = true;
}

static int free_slot(int day, int len) {  // where the next LEN minutes are free
    int at = day == today ? MAX(480, (now_min + 14) / 15 * 15) : 540;
    for (bool hit = true; hit && at + len <= 1440;) {
        hit = false;
        for (int i = 0; i < W.nblocks; i++)
            if (W.block[i].day == day && W.block[i].from < at + len && W.block[i].to > at)
                at = W.block[i].to, hit = true;
    }
    return MIN(at, 1440 - len);
}

static void colours(struct ui *u, struct rect r, int *col) {
    u64 id = ptr_id(u, col);
    for (int i = 0; i < 8; i++) {
        struct rect b = R(r.x + i * (r.h + 6), r.y, r.h, r.h);
        NOTE("colour\t%d", i + 1);
        int h = ui_hit(u, id + 20 + i, b);
        disc(u->c, b.x + r.h / 2, b.y + r.h / 2, r.h / 2 - (*col == i ? 4 : h & H_HOVER ? 2 : 3), WCOL[i]);
        if (*col == i) ring(u->c, b.x + r.h / 2, b.y + r.h / 2, r.h / 2 - 1, 2, WCOL[i]);
        if (h & H_CLICK) *col = i, W.changed = true;
    }
}

static void page_plan(struct ui *u, struct rect r) {
    if (!pday) pday = today;
    struct rect b = well_title(u, &r, day_str(pday),
        "Drag over the hours for something new. Drag a block to another time, or its lower edge.");
    if (icon_button(u, cut_right(&b, 32), "chevron-right", "The next day", 0)) pday++;
    if (button(u, cut_right(&b, 70), "Today", pday == today ? B_OFF : 0)) pday = today;
    if (icon_button(u, cut_right(&b, 32), "chevron-left", "The day before", 0)) pday--;
    struct rect s = cut_right(&r, r.w > 620 ? 236 : 0);
    static struct scroll sc;
    static int placed;
    float ph = 52, x0 = r.x + 74;
    if (sc.h && placed != pday)
        placed = pday, sc.to = sc.y = ((pday == today ? now_min : 11 * 60) - H0 * 60) * ph / 60 - r.h * 0.38f;
    struct rect v = R(r.x, r.y, r.w, r.h), c = scroll_begin(u, v, &sc);
#define YOF(m) (c.y + 8 + ((m) - H0 * 60) * ph / 60)
    for (int h = H0; h <= 24; h++) {
        fill(u->c, R(x0, YOF(h * 60), r.w - 90, 1), T.line);
        text_in(u->c, R(r.x, YOF(h * 60) - 9, 64, 18), A_RIGHT, F_REG, T.fs - 1.5f, hm(h * 60 % 1440), T.faint);
    }
    if (W.nblocks) qsort(W.block, W.nblocks, sizeof(*W.block), by_from);
    int at = CLAMP((int)((u->my - c.y - 8) * 60 / ph) + H0 * 60, H0 * 60, 1440), snap = (at + 7) / 15 * 15;
    struct rect area = R(x0, YOF(H0 * 60), r.w - 90, 19 * ph);
    int hb = bedit >= 0 ? 0 : ui_hit(u, 8800, area), col = 0, busy[8] = { 0 };
    for (int i = 0; i < W.nblocks; i++) {
        struct block *e = &W.block[i];
        if (e->day != pday) continue;
        for (col = 0; col < 7 && busy[col] > e->from; col++) {}
        busy[col] = e->to;
        int share_ = 0;
        for (int j = 0; j < W.nblocks; j++)
            if (W.block[j].day == pday && W.block[j].from < e->to && W.block[j].to > e->from) share_++;
        float w = area.w / MAX(share_, col + 1);
        struct rect k = R(area.x + 4 + col * w, YOF(e->from) + 1.5f, w - 6, MAX((e->to - e->from) * ph / 60 - 3, 12));
        NOTE("block\t%s", e->title);
        int h = ui_hit(u, 8900 + e->id, k);
        round_fill(u->c, k, 7, mix(T.bg, WCOL[e->col], e->done ? 0.16f : h & H_HOVER || held == e->id ? 0.42f : 0.32f));
        round_fill(u->c, R(k.x + 4, k.y + 4, 3, k.h - 8), 1.5f, WCOL[e->col]);
        bool slim = k.h < 42;
        text_in(u->c, R(k.x + 14, k.y + (slim ? 0 : 5), k.w - 44 - (slim ? 90 : 0), slim ? k.h : 18), 0, F_MED,
            T.fs - (k.h < 18 ? 2 : 0), *e->title ? e->title : "Untitled", e->done ? T.dim : T.text);
        text_in(u->c, slim ? R(k.x + k.w - 126, k.y, 94, k.h) : R(k.x + 14, k.y + 23, k.w - 44, 16), slim ? A_RIGHT : 0,
            F_REG, T.fs - 2, sfmt("%s – %s", hm(e->from), hm(e->to % 1440)), T.dim);
        if (k.h > 18 &&
            tick(u, R(k.x + k.w - 26, k.y + (slim ? k.h / 2 - 8 : 7), 16, 16), e->done, WCOL[e->col],
                8700 + e->id * 7919))
            e->done = !e->done, W.changed = true;
        bool edge = u->my > k.y + k.h - 7;
        if (h & H_HOVER) u->cursor = edge ? CUR_NS : CUR_HAND;
        if (h & H_PRESS) held = e->id, hold = edge ? 2 : 1, hold_off = at - e->from, held_moved = false;
    }
    if (hb & H_PRESS) {
        int from = MIN(at / 15 * 15, 1425);
        held = block_add(pday, from, from + 30, "")->id;
        hold = 3;
        held_moved = false;
    }
    struct block *e = held >= 0 ? block_of(held) : NULL;
    if (e && u->down) {
        if (fabsf(u->my - u->press_y) > 4) held_moved = true;
        if (held_moved && hold == 1) {
            int len = e->to - e->from, f = CLAMP((at - hold_off + 7) / 15 * 15, H0 * 60, 1440 - len);
            if (f != e->from) e->from = f, e->to = f + len, W.changed = true;
        } else if (held_moved && snap > e->from) e->to = MIN(MAX(snap, e->from + 15), 1440), W.changed = true;
        u->cursor = hold == 1 ? CUR_MOVE : CUR_NS;
    } else if (e) {
        if (hold == 3 || !held_moved) bedit = e->id;
        held = -1;
    }
    if (pday == today) {
        float y = YOF(now_min);
        fill(u->c, R(x0 - 4, y - 1, area.w + 4, 2), T.bad);
        disc(u->c, x0 - 4, y, 4.5f, T.bad);
    }
    scroll_end(u, v, &sc, 19 * ph + 24);
#undef YOF
    if (s.w > 0) {  // what is not planned yet
        s = R(s.x, s.y, s.w - 16, s.h - 16);
        well_card(u, s);
        card_title(u, &s, "list-check", "Put into the day");
        struct rect bt = cut_bottom(&s, 44);
        if (button(u, inset2(bt, 12, 6), "copy|Like the day before", 0)) {
            int n = W.nblocks, k = 0;
            for (int i = 0; i < n; i++)
                if (W.block[i].day == pday - 1) {
                    struct block q = W.block[i];
                    block_add(pday, q.from, q.to, q.title)->col = q.col;
                    k++;
                }
            say(k ? sfmt("%d copied", k) : "There was nothing on the day before.", !k);
        }
        float y = s.y + 2;
        for (int i = 0; i < W.ntodos; i++) {
            struct todo *t = &W.todo[i];
            if (t->done || (t->due && t->due > pday) || y + 32 > s.y + s.h) continue;
            bool in = false;
            for (int j = 0; j < W.nblocks; j++)
                in |= W.block[j].day == pday && !strncmp(W.block[j].title, t->title, sizeof(W.block[j].title) - 1);
            if (in) continue;
            struct rect l = R(s.x + 8, y, s.w - 16, 30);
            y += 32;
            NOTE("row\t%s", t->title);
            int h = list_row(u, l, (void *)(long)(8600 + t->id), false);
            text_in(u->c, R(l.x + 8, l.y, l.w - 36, l.h), 0, F_REG, T.fs - 0.5f, t->title, T.text);
            icon(u->c, "plus", R(l.x + l.w - 24, l.y + 8, 14, 14), T.accent);
            if (h & H_CLICK) {
                int f = free_slot(pday, 45);
                block_add(pday, f, f + 45, t->title);
            }
        }
        if (y == s.y + 2)
            text_wrap(u->c, R(s.x + 14, s.y + 16, s.w - 28, 80), A_CENTER, F_REG, T.fs - 0.5f,
                "All tasks have found their time.", T.dim);
    }
    if (bedit >= 0) {
        struct block *k = block_of(bedit);
        if (!k) {
            bedit = -1;
            return;
        }
        struct rect m = modal(u, 380, 200, sfmt("%s – %s", hm(k->from), hm(k->to % 1440)));
        int q = textbox(u, cut_top(&m, 34), k->title, sizeof(k->title), "What is it?", E_FOCUS);
        if (q) W.changed = true;
        cut_top(&m, 14);
        colours(u, cut_top(&m, 26), &k->col);
        struct rect z = cut_bottom(&m, 34);
        bool gone = button(u, cut_left(&z, 100), "trash|Remove", B_DANGER);
        bool ok = button(u, cut_right(&z, 90), "Done", B_PRIMARY) || q == 2 || ui_accept(u) || ui_key(u, 0, KEY_ESC);
        modal_end(u);
        if (gone) block_drop(bedit);
        if (gone || ok) bedit = -1, u->again = true;
    }
}

// ---- meals --------------------------------------------------------------------------------------
static const struct {
    int kind;
    const char *name, *needs;
} IDEAS[] = { { 0, "Porridge with fruit", "oats, milk, apples" },
    { 0, "Yoghurt, nuts and honey", "yoghurt, nuts, honey" }, { 0, "Eggs on toast", "eggs, bread" },
    { 0, "Poha with peanuts", "flattened rice, peanuts, onions, curry leaves" },
    { 0, "Idli and sambar", "idli batter, lentils, vegetables" }, { 0, "Muesli with milk", "muesli, milk" },
    { 0, "Vegetable omelette", "eggs, peppers, onions" }, { 0, "Upma", "semolina, carrots, peas" },
    { 0, "Banana pancakes", "bananas, eggs, flour" }, { 0, "Avocado on bread", "avocados, bread, lemons" },
    { 1, "Lentil soup", "lentils, carrots, onions" }, { 1, "Rice, dal and vegetables", "rice, lentils, vegetables" },
    { 1, "Tomato pasta", "pasta, tomatoes, garlic" }, { 1, "Chickpea salad", "chickpeas, cucumbers, tomatoes, lemons" },
    { 1, "Roti with paneer", "wheat flour, paneer, spinach" },
    { 1, "Baked potatoes and quark", "potatoes, quark, chives" }, { 1, "Vegetable wraps", "wraps, peppers, beans" },
    { 1, "Curd rice", "rice, curd, mustard seeds" }, { 1, "Fried rice with egg", "rice, eggs, peas, spring onions" },
    { 1, "Rajma with rice", "kidney beans, rice, tomatoes" },
    { 2, "Vegetable curry", "vegetables, coconut milk, rice" }, { 2, "Fish with potatoes", "fish, potatoes, lemons" },
    { 2, "Vegetable soup and bread", "vegetables, bread" }, { 2, "Khichdi", "rice, moong dal, ghee" },
    { 2, "Stir-fried noodles", "noodles, cabbage, carrots, soy sauce" },
    { 2, "Pizza at home", "flour, yeast, tomatoes, cheese" },
    { 2, "Chicken with vegetables", "chicken, vegetables, rice" },
    { 2, "Bean chilli", "kidney beans, tomatoes, corn, rice" },
    { 2, "Oven vegetables with feta", "vegetables, feta, olive oil" },
    { 2, "Dal and roti", "lentils, wheat flour, onions" }, { 3, "An apple", "apples" },
    { 3, "A handful of nuts", "nuts" }, { 3, "Carrots and hummus", "carrots, hummus" }, { 3, "Banana", "bananas" },
    { 3, "Roasted chickpeas", "chickpeas" }, { 3, "Buttermilk", "buttermilk" } };

static char mtext[7][4][120];
static int mweek;

static void meals_load(void) {
    memset(mtext, 0, sizeof(mtext));
    for (int i = 0; i < W.nmeals; i++)
        if (W.meal[i].day >= mweek && W.meal[i].day < mweek + 7)
            strcpy(mtext[W.meal[i].day - mweek][W.meal[i].kind], W.meal[i].text);
}

static void meals_store(void) {
    int n = 0;
    for (int i = 0; i < W.nmeals; i++)
        if (W.meal[i].day < mweek || W.meal[i].day >= mweek + 7) W.meal[n++] = W.meal[i];
    W.nmeals = n;
    for (int d = 0; d < 7; d++)
        for (int k = 0; k < 4; k++)
            if (*mtext[d][k]) {
                struct meal *m = GROW(W.meal, W.nmeals);
                *m = (struct meal){ mweek + d, k };
                strcpy(m->text, mtext[d][k]);
            }
    W.changed = true;
}

static void buy_add(const char *s, int n) {
    while (n && *s == ' ') s++, n--;
    if (n < 1) return;
    for (int i = 0; i < W.nbuys; i++)
        if ((int)strlen(W.buy[i].text) == n && !strncasecmp(W.buy[i].text, s, n)) {
            W.buy[i].got = false;
            return;
        }
    struct buy *b = GROW(W.buy, W.nbuys);
    b->got = false;
    snprintf(b->text, sizeof(b->text), "%.*s", n, s);
    W.changed = true;
}

static void page_meals(struct ui *u, struct rect r) {
    int mon = today - (wday(today) + 6) % 7;
    if (!mweek) mweek = mon, meals_load();
    int y, m, d;
    from_day(mweek, &y, &m, &d);
    struct rect b = well_title(u, &r,
        mweek == mon           ? "Meals of this week"
            : mweek == mon + 7 ? "Meals of next week"
                               : sfmt("Meals from %d %s", d, MN[m - 1]),
        "Write down what there will be, and what has to be bought for it.");
    int week = mweek;
    if (icon_button(u, cut_right(&b, 32), "chevron-right", "The next week", 0)) week += 7;
    if (icon_button(u, cut_right(&b, 32), "chevron-left", "The week before", 0)) week -= 7;
    if (button(u, inset2(cut_right(&b, 136), 4, 0), "dice|Fill the gaps", 0)) {
        for (int i = 0; i < 28; i++)
            if (!*mtext[i / 4][i % 4]) {
                int k, tries = 0;
                bool twice;
                do {
                    k = rand() % LEN(IDEAS);
                    twice = false;
                    for (int j = 0; j < 7; j++) twice |= !strcmp(mtext[j][i % 4], IDEAS[k].name);
                } while ((IDEAS[k].kind != i % 4 || (twice && tries < 300)) && ++tries < 600);
                if (IDEAS[k].kind == i % 4) strcpy(mtext[i / 4][i % 4], IDEAS[k].name);
            }
        meals_store();
    }
    struct rect s = cut_right(&r, r.w > 640 ? 226 : 0), g = inset2(r, 20, 0);
    g.h -= 16;
    float dw = 62, cw = (g.w - dw) / 4, rh = MIN((g.h - 26) / 7, 64);
    static const char *const K[] = { "Breakfast", "Lunch", "Dinner", "Snack" };
    for (int k = 0; k < 4; k++)
        text_in(u->c, R(g.x + dw + k * cw + 4, g.y, cw - 8, 22), 0, F_MED, T.fs - 1, K[k], T.dim);
    bool ch = false;
    for (int i = 0; i < 7; i++) {
        struct rect l = R(g.x, g.y + 26 + i * rh, g.w, rh - 6);
        bool now_ = mweek + i == today;
        if (now_) round_fill(u->c, inset2(l, -8, -2), T.rad_s, alpha(T.accent, 0.12f));
        from_day(mweek + i, &y, &m, &d);
        text_in(u->c, R(l.x, l.y + l.h / 2 - 17, dw - 6, 18), 0, F_BOLD, T.fs, sfmt("%.3s", WD[(i + 1) % 7]),
            now_ ? T.accent : T.text);
        text_in(u->c, R(l.x, l.y + l.h / 2 + 1, dw - 6, 16), 0, F_REG, T.fs - 2, sfmt("%d %.3s", d, MN[m - 1]), T.dim);
        for (int k = 0; k < 4; k++)
            ch |= textbox(u, R(l.x + dw + k * cw + 2, l.y + (l.h - 34) / 2, cw - 6, 34), mtext[i][k],
                      sizeof(mtext[i][k]), "", 0) == 1;
    }
    if (ch) meals_store();
    if (s.w > 0) {
        s = R(s.x, s.y, s.w - 20, s.h - 16);
        well_card(u, s);
        struct rect tr = card_title(u, &s, "list-check", "Shopping");
        int got = 0;
        for (int i = 0; i < W.nbuys; i++) got += W.buy[i].got;
        if (got && icon_button(u, cut_right(&tr, 28), "trash", "Remove what is ticked", B_SMALL)) {
            int n = 0;
            for (int i = 0; i < W.nbuys; i++)
                if (!W.buy[i].got) W.buy[n++] = W.buy[i];
            W.nbuys = n;
            W.changed = true;
        }
        struct rect f = cut_bottom(&s, 84);
        static char nb[80];
        if (textbox(u, inset2(cut_top(&f, 42), 10, 4), nb, sizeof(nb), "Add …", 0) == 2)
            buy_add(nb, strlen(nb)), *nb = 0;
        if (button(u, inset2(f, 10, 4), "meal|For the ideas of this week", B_SMALL)) {
            int n0 = W.nbuys;
            for (int i = 0; i < 28; i++)
                for (int k = 0; k < LEN(IDEAS); k++)
                    if (!strcmp(mtext[i / 4][i % 4], IDEAS[k].name))
                        for (const char *p = IDEAS[k].needs; *p;) {
                            int n = strcspn(p, ",");
                            buy_add(p, n);
                            p += n + (p[n] == ',');
                        }
            say(W.nbuys > n0 ? sfmt("%d things added", W.nbuys - n0)
                             : "There is nothing new. Only the meals from “Fill the gaps” are known.",
                false);
        }
        static struct scroll sc;
        struct rect c = scroll_begin(u, s, &sc);
        for (int i = 0; i < W.nbuys; i++) {
            struct rect l = R(c.x + 10, c.y + 2 + i * 30, c.w - 20, 28);
            if (tick(u, R(l.x + 2, l.y + 6, 16, 16), W.buy[i].got, T.good, 8400 + i))
                W.buy[i].got = !W.buy[i].got, W.changed = true;
            text_in(
                u->c, R(l.x + 28, l.y, l.w - 30, l.h), 0, F_REG, T.fs, W.buy[i].text, W.buy[i].got ? T.faint : T.text);
        }
        scroll_end(u, s, &sc, W.nbuys * 30 + 8);
    }
    if (week != mweek) mweek = week, meals_load(), u->focus = 0;
}

// ---- tasks --------------------------------------------------------------------------------------
static int tview, tedit = -1;
static char tname[160], tdate[16];

static void task_edit(const struct todo *t) {
    tedit = t->id;
    strcpy(tname, t->title);
    int y, m, d;
    *tdate = 0;
    if (t->due) from_day(t->due, &y, &m, &d), snprintf(tdate, sizeof(tdate), "%04d-%02d-%02d", y, m, d);
}

static void task_menu(struct ui *u, struct todo *t) {
    int k = menu(u, (void *)(long)(100000 + t->id),
        sfmt(
            "edit:Change …|play:Concentrate on it|-|sun:Today|chevron-right:Tomorrow|calendar:Next week|close:No date|-|%sflag:Important|%szap:Urgent|-|trash:Remove",
            t->prio & 1 ? "*" : "", t->prio & 2 ? "*" : ""));
    if (k < 0) return;
    if (k == 0) task_edit(t);
    else if (k == 1) {
        F.end = 0;
        focus_go(t->id);
        go(PG_TODAY);
    } else if (k == 3) t->due = today;
    else if (k == 4) t->due = today + 1;
    else if (k == 5) t->due = today + 7;
    else if (k == 6) t->due = 0, t->rep = 0;
    else if (k == 8) t->prio ^= 1;
    else if (k == 9) t->prio ^= 2;
    else if (k == 11) t->id = -1;
    W.changed = true;
}

static void task_row(struct ui *u, struct rect l, int i, bool small) {
    struct todo *t = &W.todo[i];
    NOTE("row\t%s", t->title);
    int h = list_row(u, l, (void *)(long)(300000 + t->id), false);
    if (tick(u, R(l.x + 9, l.y + l.h / 2 - 9, 18, 18), t->done, t->prio & 1 ? T.bad : T.accent, 400000 + t->id * 4)) {
        task_done(t);  // this may move the list
        u->again = true;
        return;
    }
    float x = l.x + l.w - 8;
    if (!small) {
        if (icon_button(u, R(x -= 28, l.y + l.h / 2 - 14, 28, 28), "more", "More", B_SMALL))
            menu_open(u, (void *)(long)(100000 + t->id));
        if (t->due && !t->done) {
            const char *s = sfmt("%s%s", due_str(t->due), t->rep ? "  ↻" : "");
            float w = text_w(F_REG, T.fs - 1, s) + 16;
            struct rect p = R(x -= w + 6, l.y + l.h / 2 - 11, w, 22);
            round_fill(u->c, p, 11, alpha(t->due < today ? T.bad : t->due == today ? T.accent : T.dim, 0.16f));
            text_in(u->c, p, A_CENTER, F_REG, T.fs - 1, s, t->due < today ? T.bad : t->due == today ? T.accent : T.dim);
        }
        if (t->prio & 2 && !t->done) icon(u->c, "zap", R(x -= 22, l.y + l.h / 2 - 7, 14, 14), T.warn);
    }
    text_in(u->c, R(l.x + 38, l.y, x - l.x - 44, l.h), 0, F_REG, T.fs, t->title, t->done ? T.faint : T.text);
    if (h & H_RCLICK) menu_open(u, (void *)(long)(100000 + t->id));
    if (h & H_DBL) task_edit(t);
    task_menu(u, t);
}

static void page_tasks(struct ui *u, struct rect r) {
    int open = 0;
    for (int i = 0; i < W.ntodos; i++) open += !W.todo[i].done;
    struct rect b = well_title(u, &r, "Tasks", open ? sfmt("%d open", open) : "Nothing is open");
    if (segmented(u, cut_right(&b, 200), "List|Matrix", &tview)) {}
    struct rect a = cut_top(&r, 48);
    add_line(
        u, inset2(a, 20, 5), "Water the plants tomorrow    ·    Pay the rent every month !    ·    Call Mum sunday");
    if (tview) {  // what is important, what is urgent
        static const char *const Q[] = { "Do it now", "Plan it", "Give it away, or be quick", "Leave it" },
                                 *const S[] = { "important and urgent", "important, not urgent",
                                     "urgent, not important", "neither" };
        static const int PR[] = { 3, 1, 2, 0 }, QC[] = { 2, 0, 3, 7 };
        static int drag = -1;
        struct rect g = inset2(r, 20, 6);
        g.h -= 8;
        float w = (g.w - 12) / 2, h = (g.h - 12) / 2;
        int over = -1;
        for (int q = 0; q < 4; q++) {
            struct rect c = R(g.x + q % 2 * (w + 12), g.y + q / 2 * (h + 12), w, h);
            bool in = inside(c, u->mx, u->my);
            if (in) over = q;
            round_fill(u->c, c, T.rad, alpha(WCOL[QC[q]], drag >= 0 && in ? 0.24f : 0.12f));
            text_in(u->c, R(c.x + 14, c.y + 9, c.w - 28, 20), 0, F_BOLD, T.fs, Q[q], WCOL[QC[q]]);
            text_in(u->c, R(c.x + 14, c.y + 9, c.w - 28, 20), A_RIGHT, F_REG, T.fs - 2, S[q], T.dim);
            float y = c.y + 36;
            for (int i = 0; i < W.ntodos; i++) {
                struct todo *t = &W.todo[i];
                if (t->done || t->prio != PR[q] || y + 32 > c.y + c.h) continue;
                struct rect l = R(c.x + 6, y, c.w - 12, 31);
                y += 32;
                if (t->id == drag) continue;
                if (u->pressed && inside(R(l.x + 34, l.y, l.w - 34, l.h), u->mx, u->my) && !u->top_layer) drag = t->id;
                task_row(u, l, i, true);
            }
        }
        for (int i = 0; i < W.ntodos && drag >= 0; i++)
            if (W.todo[i].id == drag) {
                if (u->down) {
                    struct rect l = R(u->mx - 60, u->my - 15, w * 0.7f, 30);
                    round_fill(u->c, l, 8, T.press);
                    text_in(u->c, inset2(l, 12, 0), 0, F_MED, T.fs, W.todo[i].title, T.text);
                    u->cursor = CUR_MOVE;
                } else {
                    if (over >= 0 && W.todo[i].prio != PR[over]) W.todo[i].prio = PR[over], W.changed = true;
                    drag = -1;
                }
                break;
            }
    } else {
        static struct scroll sc;
        static bool show_done;
        static const char *const G[] = { "Overdue", "Today", "In the next seven days", "Later", "Some day", "Done" };
        struct rect c = scroll_begin(u, r, &sc);
        float y = c.y + 4;
        for (int g = 0; g < 6; g++) {
            int n = 0;
#define GROUP(t) \
    ((t)->done ? 5 : !(t)->due ? 4 : (t)->due < today ? 0 : (t)->due == today ? 1 : (t)->due <= today + 7 ? 2 : 3)
            for (int i = 0; i < W.ntodos; i++) n += GROUP(&W.todo[i]) == g;
            if (!n) continue;
            struct rect q = R(c.x + 20, y, c.w - 40, 26);
            text_in(u->c, q, 0, F_BOLD, T.fs - 1, sfmt("%s  %d", G[g], n), g ? T.dim : T.bad);
            if (g == 5) {
                if (button(u, R(q.x + q.w - 190, q.y, 90, 24), show_done ? "Hide" : "Show", B_GHOST | B_SMALL))
                    show_done = !show_done;
                if (button(u, R(q.x + q.w - 94, q.y, 94, 24), "trash|Remove all", B_GHOST | B_SMALL)) {
                    for (int i = 0; i < W.ntodos; i++)
                        if (W.todo[i].done) W.todo[i].id = -1;
                    W.changed = true;
                }
            }
            y += 30;
            for (int k = 3; k >= 0; k--)
                for (int i = 0; i < W.ntodos; i++) {
                    struct todo *t = &W.todo[i];
                    if (GROUP(t) != g || t->prio != k || (g == 5 && !show_done)) continue;
                    struct rect l = R(c.x + 16, y, c.w - 32, 38);
                    y += 40;
                    if (l.y < r.y + r.h && l.y + l.h > r.y) task_row(u, l, i, false);
                }
#undef GROUP
            y += 8;
        }
        if (!W.ntodos)
            empty_state(u, R(r.x, r.y, r.w, r.h - 40), "check-circle", "Nothing to do",
                "Write a task above. Words such as tomorrow, friday, 3 jan, every week and ! are understood.");
        scroll_end(u, r, &sc, y - c.y + 20);
    }
    int n = 0;
    for (int i = 0; i < W.ntodos; i++)
        if (W.todo[i].id >= 0) W.todo[n++] = W.todo[i];
    W.ntodos = n;
    if (tedit >= 0) {
        struct todo *t = NULL;
        for (int i = 0; i < W.ntodos; i++)
            if (W.todo[i].id == tedit) t = &W.todo[i];
        if (!t) {
            tedit = -1;
            return;
        }
        struct rect m = modal(u, 440, 268, "Change the task");
        int q = textbox(u, cut_top(&m, 34), tname, sizeof(tname), "What has to be done?", E_FOCUS);
        cut_top(&m, 12);
        struct rect l = cut_top(&m, 34);
        label(u, R(l.x, l.y, 110, l.h), "On the day", 0);
        textbox(u, R(l.x + 120, l.y, 140, 32), tdate, sizeof(tdate), "2027-01-31", 0);
        cut_top(&m, 8);
        l = cut_top(&m, 34);
        label(u, R(l.x, l.y, 110, l.h), "Again", 0);
        if (dropdown(u, R(l.x + 120, l.y, 170, 32), "Never|Every day|Every week|Every month", &t->rep))
            W.changed = true;
        l = cut_bottom(&m, 34);
        bool ok = button(u, cut_right(&l, 90), "Save", B_PRIMARY) || q == 2 || ui_accept(u);
        cut_right(&l, 8);
        bool no = button(u, cut_right(&l, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC);
        modal_end(u);
        if (ok && *tname) {
            int y, mo, d;
            if (!*tdate) t->due = 0;
            else if (sscanf(tdate, "%d-%d-%d", &y, &mo, &d) == 3 && y > 1970 && y < 3000 && mo >= 1 && mo <= 12 &&
                d >= 1 && d <= mdays(y, mo))
                t->due = to_day(y, mo, d);
            else {
                say("A day looks like this: 2027-01-31", true);
                return;
            }
            line_end(t->title, sizeof(t->title), tname);
            if (t->rep && !t->due) t->due = today;
            W.changed = true;
        }
        if (ok || no) tedit = -1, u->again = true;
    }
}

// ---- habits -------------------------------------------------------------------------------------
static const struct {
    const char *icon, *name;
} GOOD[] = { { "book", "Read ten pages" }, { "walk", "Go for a walk" }, { "droplet", "Drink enough" },
    { "moon", "In bed before eleven" }, { "heart", "Ten minutes of sport" }, { "wind", "Breathe quietly" },
    { "leaf", "Eat vegetables" }, { "music", "Practise the instrument" }, { "keyboard", "Write some code" },
    { "clock", "An hour without the phone" }, { "smile", "Say thank you" }, { "home", "Tidy up for ten minutes" },
    { "sun", "Up before seven" }, { "users", "Call somebody" }, { "brain", "Learn five words" } };
static const char *const HICON[] = { "book", "walk", "droplet", "moon", "heart", "wind", "leaf", "music", "keyboard",
    "smile", "home", "sun", "users", "brain", "flame", "star", "bike", "cup", "meal", "edit", "camera", "globe", "gift",
    "zap" };
static int hedit = -2;  // -1 a new one
static struct habit hnew;

static void page_habits(struct ui *u, struct rect r) {
    struct rect b = well_title(u, &r, "Habits", "Small things, done often. A click on a day marks it.");
    if (button(u, cut_right(&b, 130), "plus|New habit", W.nhabits < LEN(W.habit) ? B_PRIMARY : B_OFF))
        hedit = -1, hnew = (struct habit){ .days = 127, .col = W.nhabits % 7, .icon = "star" };
    if (!W.nhabits && hedit == -2) {
        struct rect g = center(r, MIN(r.w - 40, 560), 330);
        text_in(u->c, cut_top(&g, 26), A_CENTER, F_BOLD, 17, "What would you like to do every day?", T.text);
        text_in(u->c, cut_top(&g, 34), A_CENTER, F_REG, T.fs, "One or two are enough to begin with.", T.dim);
        float w = (g.w - 24) / 3;
        for (int i = 0; i < LEN(GOOD); i++) {
            struct rect c = R(g.x + i % 3 * (w + 12), g.y + i / 3 * 48, w, 40);
            if (button(u, c, sfmt("%s|%s", GOOD[i].icon, GOOD[i].name), 0)) {
                struct habit *h = &W.habit[W.nhabits];
                *h = (struct habit){ .id = W.nhabits, .days = 127, .col = i % 7 };
                snprintf(h->icon, sizeof(h->icon), "%s", GOOD[i].icon);
                snprintf(h->name, sizeof(h->name), "%s", GOOD[i].name);
                W.nhabits++;
                W.changed = true;
            }
        }
        return;
    }
    static struct scroll sc;
    struct rect c = scroll_begin(u, r, &sc);
    float x7 = c.x + c.w - 20 - 7 * 36, y = c.y;
    bool wide = r.w > 700;
    float nw = wide ? 250 : x7 - c.x - 40;
    int weeks = wide ? MIN(26, (int)((x7 - c.x - nw - 60) / 9)) : 0;
    for (int i = 0; i < 7; i++) {
        int d = today - 6 + i;
        text_in(u->c, R(x7 + i * 36, y, 36, 18), A_CENTER, F_REG, T.fs - 2,
            i == 6 ? "Today" : sfmt("%.2s", WD[wday(d)]), i == 6 ? T.accent : T.faint);
    }
    y += 22;
    for (int i = 0; i < W.nhabits; i++, y += 76) {
        struct habit *h = &W.habit[i];
        struct rect l = R(c.x + 20, y, c.w - 40, 68);
        well_card(u, l);
        disc(u->c, l.x + 32, l.y + 34, 18, alpha(WCOL[h->col], 0.22f));
        icon(u->c, h->icon, R(l.x + 22, l.y + 24, 20, 20), WCOL[h->col]);
        text_in(u->c, R(l.x + 62, l.y + 14, nw - 62, 20), 0, F_MED, T.fs + 0.5f, h->name, T.text);
        int st = streak(h), done = 0, due = 0;
        for (int d = today - 29; d <= today; d++) due += habit_due(h, d), done += habit_on(h, d);
        text_in(u->c, R(l.x + 62, l.y + 35, nw - 62, 18), 0, F_REG, T.fs - 1.5f,
            sfmt(
                "%s%d %% in 30 days", st > 1 ? sfmt("%d in a row  ·  ", st) : "", due ? MIN(100, done * 100 / due) : 0),
            T.dim);
        for (int w = 0; w < weeks; w++)  // half a year at a glance
            for (int k = 0; k < 7; k++) {
                int d = today - (wday(today) + 6) % 7 - (weeks - 1 - w) * 7 + k;
                if (d > today) continue;
                round_fill(u->c, R(l.x + nw + 14 + w * 9, l.y + 5 + k * 8.4f, 7, 7), 2,
                    habit_on(h, d) ? WCOL[h->col] : alpha(T.dim, habit_due(h, d) ? 0.16f : 0.06f));
            }
        for (int k = 0; k < 7; k++) {
            int d = today - 6 + k;
            struct rect q = R(x7 + k * 36 + 6, l.y + 22, 24, 24);
            if (tick(u, q, habit_on(h, d), WCOL[h->col], 500000 + h->id * 100 + k * 2)) habit_flip(h, d);
        }
        NOTE("row\t%s", h->name);
        int g = ui_hit(u, 550000 + h->id, R(l.x, l.y, nw, l.h));
        if (g & H_HOVER) u->cursor = CUR_HAND;
        if (g & (H_CLICK | H_RCLICK)) hedit = i, hnew = *h;
    }
    scroll_end(u, r, &sc, y - c.y + 16);
    if (hedit >= -1) {
        struct rect m = modal(u, 480, 356, hedit < 0 ? "New habit" : "Change the habit");
        int q = textbox(u, cut_top(&m, 34), hnew.name, sizeof(hnew.name), "For example: Read ten pages", E_FOCUS);
        cut_top(&m, 12);
        struct rect ic = cut_top(&m, 76);
        for (int i = 0; i < LEN(HICON); i++) {
            struct rect k = R(ic.x + i % 12 * 36, ic.y + i / 12 * 38, 34, 34);
            if (icon_button(u, k, HICON[i], HICON[i], !strcmp(hnew.icon, HICON[i]) ? B_ON : 0))
                snprintf(hnew.icon, sizeof(hnew.icon), "%s", HICON[i]);
        }
        cut_top(&m, 8);
        colours(u, cut_top(&m, 26), &hnew.col);
        cut_top(&m, 14);
        struct rect l = cut_top(&m, 32);
        for (int i = 0; i < 7; i++) {
            int k = (i + 1) % 7;
            if (button(u, R(l.x + i * 62, l.y, 57, 32), sfmt("%.3s", WD[k]), hnew.days >> k & 1 ? B_PRIMARY : 0))
                hnew.days ^= 1 << k;
        }
        l = cut_bottom(&m, 34);
        bool gone = hedit >= 0 && button(u, cut_left(&l, 100), "trash|Remove", B_DANGER);
        bool ok = button(u, cut_right(&l, 90), "Save", *hnew.name && hnew.days ? B_PRIMARY : B_OFF) ||
            ((q == 2 || ui_accept(u)) && *hnew.name && hnew.days);
        cut_right(&l, 8);
        bool no = button(u, cut_right(&l, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC);
        modal_end(u);
        if (ok) {
            for (char *p = hnew.name; *p; p++)
                if ((u8)*p < ' ') *p = ' ';
            if (hedit < 0) {
                u32 used = 0;
                for (int i = 0; i < W.nhabits; i++) used |= 1u << W.habit[i].id;
                hnew.id = __builtin_ctz(~used);
                for (int i = 0; i < W.ndays; i++) W.day[i].habits &= ~(1u << hnew.id);  // of one that was removed
                W.habit[W.nhabits++] = hnew;
            } else W.habit[hedit] = hnew;
            W.changed = true;
        }
        if (gone)
            memmove(W.habit + hedit, W.habit + hedit + 1, (--W.nhabits - hedit) * sizeof(*W.habit)), W.changed = true;
        if (ok || no || gone) hedit = -2, u->again = true;
    }
}

// ---- water --------------------------------------------------------------------------------------
static void bars(struct ui *u, struct rect r, const float *v, int n, float goal, color col, const char *(*tip)(int i)) {
    float top = goal * 1.15f;
    for (int i = 0; i < n; i++) top = MAX(top, v[i]);
    if (top <= 0) top = 1;
    float w = r.w / n;
    if (goal) {
        p_begin(u->c);
        p_move(r.x, r.y + r.h * (1 - goal / top)), p_line(r.x + r.w, r.y + r.h * (1 - goal / top));
        p_dash(4, 4);
        p_stroke(1, T.faint);
    }
    for (int i = 0; i < n; i++) {
        float h = MAX(v[i] > 0 ? 3 : 1.5f, r.h * v[i] / top);
        struct rect b = R(r.x + i * w + w * 0.18f, r.y + r.h - h, w * 0.64f, h);
        round_fill(u->c, b, MIN(4, b.w / 2), v[i] > 0 ? goal && v[i] < goal ? alpha(col, 0.55f) : col : T.line);
        if (tip) tooltip(u, R(r.x + i * w, r.y, w, r.h), tip(i));
    }
}

static const char *water_tip(int i) {
    struct wday_ *d = day_get(today - 13 + i, false);
    return sfmt("%s: %d ml", due_str(today - 13 + i), d ? d->water : 0);
}

static void page_water(struct ui *u, struct rect r) {
    struct wday_ *d = day_get(today, false);
    int have = d ? d->water : 0;
    well_title(u, &r, "Water",
        have >= W.goal ? "The goal of today is reached." : sfmt("%d ml are left for today.", W.goal - have));
    double t = pic_time(u);
    moving(u, 0.05);
    struct rect l = cut_left(&r, r.w * 0.42f),
                g = center(R(l.x, l.y, l.w, l.h - 130), MIN(210, l.w - 60), MIN(280, l.h - 160));
    static float level;
    float want = clampf((float)have / W.goal, 0, 1);
    level += (want - level) * 0.12f;
    if (fabsf(level - want) > 0.003f) ui_wake(u, 0.03);
    glass(u->c, g, level, t, true);
    text_in(u->c, R(l.x, g.y + g.h * 0.4f, l.w, 44), A_CENTER, F_BOLD, 34, sfmt("%d", have),
        level > 0.55f ? 0xFFFFFFFF : T.text);
    text_in(u->c, R(l.x, g.y + g.h * 0.4f + 42, l.w, 20), A_CENTER, F_REG, T.fs, sfmt("of %d ml", W.goal),
        level > 0.42f ? 0xE6FFFFFF : T.dim);
    static const int ML[] = { 100, 200, 250, 330, 500 };
    static const char *const IC[] = { "cup", "cup", "droplet", "droplet", "droplet" };
    float bw = MIN(86, (l.w - 50) / 5);
    for (int i = 0; i < 5; i++) {
        struct rect b = R(l.x + (l.w - 5 * bw) / 2 + i * bw + 3, l.y + l.h - 112, bw - 6, 56);
        NOTE("button\t%d ml", ML[i]);
        int h = ui_hit(u, 8300 + i, b);
        round_fill(u->c, b, T.rad_s, h & H_DOWN ? T.press : h & H_HOVER ? mix(T.card, WCOL[0], 0.3f) : T.card);
        round_line(u->c, b, T.rad_s, 1, T.line);
        float s = 12 + i * 2;
        icon(u->c, IC[i], R(b.x + b.w / 2 - s / 2, b.y + 18 - s / 2, s, s), 0xFF4AA8EC);
        text_in(
            u->c, R(b.x, b.y + 32, b.w, 18), A_CENTER, F_MED, T.fs - 1, sfmt(bw < 64 ? "%d" : "%d ml", ML[i]), T.text);
        if (h & H_CLICK) water_add(ML[i]);
    }
    if (button(u, R(l.x + l.w / 2 - 75, l.y + l.h - 46, 150, 30), "undo|One glass less", (have ? 0 : B_OFF) | B_GHOST))
        water_add(-MIN(250, have));
    r = R(r.x, r.y, r.w - 20, r.h - 16);
    struct rect c = cut_top(&r, 156);
    well_card(u, c);
    card_title(u, &c, "target", "Goal");
    float v = W.goal;
    struct rect k = cut_top(&c, 38);
    text_in(u->c, R(k.x + k.w - 96, k.y, 80, k.h), A_RIGHT, F_MED, T.fs + 1, sfmt("%d ml", W.goal), T.text);
    if (slider(u, R(k.x + 14, k.y, k.w - 116, k.h), &v, 1000, 4000))
        W.goal = (int)(v / 50 + 0.5f) * 50, W.changed = true;
    text_wrap(u->c, R(c.x + 16, c.y + 4, c.w - 32, 70), 0, F_REG, T.fs - 1,
        "Adults need about 1.5 to 2 litres to drink a day, more with sport and in the heat. If a doctor has told you something else, that counts.",
        T.dim);
    cut_top(&r, 12);
    c = cut_top(&r, 158);
    well_card(u, c);
    k = card_title(u, &c, "bell", "Reminder");
    if (toggle(u, cut_right(&k, 44), &W.remind)) W.changed = true;
    static const int EV[] = { 30, 60, 90, 120, 180 };
    int s = 2;
    for (int i = 0; i < LEN(EV); i++)
        if (W.every == EV[i]) s = i;
    k = cut_top(&c, 40);
    label(u, R(k.x + 16, k.y, 90, k.h), "Every", 0);
    if (dropdown(u, R(k.x + k.w - 176, k.y + 4, 160, 32), "30 minutes|hour|90 minutes|2 hours|3 hours", &s))
        W.every = EV[s], W.changed = true;
    k = cut_top(&c, 40);
    label(u, R(k.x + 16, k.y, 90, k.h), "Between", 0);
    char hrs[400] = "";
    for (int i = 0; i < 24; i++)
        snprintf(hrs + strlen(hrs), sizeof(hrs) - strlen(hrs), "%s%s", i ? "|" : "", hm(i * 60));
    int a = W.from / 60, z = W.to / 60;
    if (dropdown(u, R(k.x + k.w - 176, k.y + 4, 76, 32), hrs, &a))
        W.from = a * 60, W.to = MAX(W.to, W.from), W.changed = true;
    if (dropdown(u, R(k.x + k.w - 92, k.y + 4, 76, 32), hrs, &z)) W.to = MAX(z * 60, W.from), W.changed = true;
    text_in(u->c, R(c.x + 16, c.y + 4, c.w - 32, 20), 0, F_REG, T.fs - 1.5f,
        "Works when this window is closed, and is silent once the goal is reached.", T.dim);
    cut_top(&r, 12);
    well_card(u, r);
    c = r;
    card_title(u, &c, "chart-bar", "The last two weeks");
    float w[14];
    for (int i = 0; i < 14; i++) {
        struct wday_ *q = day_get(today - 13 + i, false);
        w[i] = q ? q->water : 0;
    }
    if (c.h > 40) bars(u, inset2(c, 16, 10), w, 14, W.goal, 0xFF4AA8EC, water_tip);
}

// ---- what comes of it ---------------------------------------------------------------------------
static int span = 1;

static const char *day_tip(int i) { return due_str(today - (span == 0 ? 6 : span == 1 ? 29 : 89) + i); }

static bool compare(
    char *o, size_t n, const char *what, bool (*is)(const struct wday_ *d, int k), int k) {  // how the mood differs
    float a = 0, b = 0;
    int na = 0, nb = 0;
    for (int i = 0; i < W.ndays; i++) {
        struct wday_ *d = &W.day[i];
        if (!d->mood || d->d < today - 180) continue;
        if (is(d, k)) a += d->mood, na++;
        else b += d->mood, nb++;
    }
    if (na < 5 || nb < 5) return false;
    float diff = a / na - b / nb;
    if (fabsf(diff) < 0.25f) return false;
    snprintf(o, n, "On days with %s your mood was %.1f points %s (%d days with, %d without).", what, fabsf(diff),
        diff > 0 ? "better" : "worse", na, nb);
    return true;
}

static bool is_habit(const struct wday_ *d, int k) { return d->habits >> k & 1; }
static bool is_rested(const struct wday_ *d, int k) { return d->sleep >= k; }
static bool is_watered(const struct wday_ *d, int k) { return d->water >= k; }
static bool is_focused(const struct wday_ *d, int k) { return d->focus >= k; }

static void page_trends(struct ui *u, struct rect r) {
    struct rect b = well_title(u, &r, "Trends", "All of this stays on this computer.");
    segmented(u, cut_right(&b, 250), "Week|Month|Quarter", &span);
    int n = span == 0 ? 7 : span == 1 ? 30 : 90;
    static struct scroll sc;
    struct rect c = scroll_begin(u, r, &sc), all = c;
    c = R(c.x + 20, c.y, c.w - 40, 0);
    struct rect m = R(c.x, c.y, c.w, 190);
    well_card(u, m);
    struct rect in = m;
    card_title(u, &in, "smile", "Mood");
    in = R(in.x + 48, in.y + 14, in.w - 64, in.h - 34);
    for (int i = 1; i <= 5; i++) {
        float y = in.y + in.h * (5 - i) / 4;
        fill(u->c, R(in.x, y, in.w, 1), T.line);
        face(u->c, in.x - 20, y, 9, i, MOOD[i], 0xFF2B2A33);
    }
    float px = 0, py = 0;
    int known = 0;
    for (int i = 0; i < n; i++) {
        struct wday_ *d = day_get(today - n + 1 + i, false);
        if (!d || !d->mood) continue;
        float x = in.x + in.w * (i + 0.5f) / n, y = in.y + in.h * (5 - d->mood) / 4;
        if (known++) line(u->c, px, py, x, y, 2, alpha(T.accent, 0.6f));
        px = x, py = y;
    }
    for (int i = 0; i < n; i++) {
        struct wday_ *d = day_get(today - n + 1 + i, false);
        if (!d || !d->mood) continue;
        float x = in.x + in.w * (i + 0.5f) / n, y = in.y + in.h * (5 - d->mood) / 4;
        disc(u->c, x, y, span == 2 ? 3 : 5, MOOD[d->mood]);
        tooltip(u, R(x - 8, y - 8, 16, 16), sfmt("%s: %s", due_str(d->d), MOOD_NAME[d->mood]));
    }
    if (known < 2)
        text_in(u->c, R(in.x, in.y + in.h * 0.25f, in.w, in.h * 0.25f), A_CENTER, F_REG, T.fs,
            "Choose a face on some days, then there is something to see here.", T.dim);
    float y = m.y + m.h + 14, w = (c.w - 14) / 2;
    static const char *const NAME[] = { "Sleep", "Water", "Concentration", "Habits" },
                             *const IC[] = { "moon", "droplet", "target", "repeat" };
    static const color CO[] = { 0xFF8E6BF0, 0xFF4AA8EC, 0xFFE9A23B, 0xFF2FA36B };
    for (int k = 0; k < 4; k++) {
        float v[90], sum = 0;
        int cnt = 0;
        for (int i = 0; i < n; i++) {
            struct wday_ *d = day_get(today - n + 1 + i, false);
            int due = 0, done = 0;
            for (int h = 0; h < W.nhabits; h++)
                due += habit_due(&W.habit[h], today - n + 1 + i), done += habit_on(&W.habit[h], today - n + 1 + i);
            v[i] = !d    ? 0
                : k == 0 ? d->sleep / 2.0f
                : k == 1 ? d->water / 1000.0f
                : k == 2 ? d->focus
                : due    ? MIN(100, 100.0f * done / due)
                         : 0;
            if (v[i] > 0) sum += v[i], cnt++;
        }
        struct rect q = R(c.x + k % 2 * (w + 14), y + k / 2 * 144, w, 130), a;
        well_card(u, q);
        a = card_title(u, &q, IC[k], NAME[k]);
        float av = cnt ? sum / cnt : 0;
        text_in(u->c, a, A_RIGHT, F_REG, T.fs - 1,
            cnt ? k == 0     ? sfmt("%.1f h a day", av)
                    : k == 1 ? sfmt("%.1f l a day", av)
                    : k == 2 ? sfmt("%d min in all", (int)sum)
                             : sfmt("%d %%", (int)av)
                : "no entries",
            T.dim);
        bars(u, inset2(q, 14, 10), v, n, k == 0 ? 8 : k == 1 ? W.goal / 1000.0f : 0, CO[k], day_tip);
    }
    y += 2 * 144;
    struct rect f = R(c.x, y, c.w, 0);
    char say_[8][200];
    int ns = 0;
    ns += compare(say_[ns], 200, "seven hours of sleep or more", is_rested, 14);
    ns += compare(say_[ns], 200, "enough water", is_watered, W.goal);
    ns += compare(say_[ns], 200, "time for concentrated work", is_focused, 25);
    for (int i = 0; i < W.nhabits && ns < 7; i++)
        ns += compare(say_[ns], 200, sfmt("“%s”", W.habit[i].name), is_habit, W.habit[i].id);
    f.h = 44 + MAX(ns, 1) * 26;
    well_card(u, f);
    struct rect q = f;
    card_title(u, &q, "sparkle", "What goes together");
    for (int i = 0; i < ns; i++)
        text_in(u->c, R(q.x + 16, q.y + 2 + i * 26, q.w - 32, 24), 0, F_REG, T.fs, say_[i], T.text);
    if (!ns)
        text_in(u->c, R(q.x + 16, q.y + 2, q.w - 32, 24), 0, F_REG, T.fs,
            "This needs at least five days with and five days without something, each with a mood.", T.dim);
    scroll_end(u, r, &sc, f.y + f.h - all.y + 20);
}

// ---- the window ---------------------------------------------------------------------------------
static void sidebar(struct ui *u, struct rect r, bool narrow) {
    fill(u->c, r, T.side);
    fill(u->c, R(r.x + r.w - 1, r.y, 1, r.h), T.line);
    float y = r.y + 10;
    for (int i = 0; i < NPG; i++) {
        if (i == PG_BREATHE || i == PG_TRENDS || i == PG_PLAN) y += 9;
        struct rect b = R(r.x + 8, y, r.w - 17, 36);
        y += 38;
        NOTE("page\t%s", PG[i].name);
        int h = ui_hit(u, 100 + i, b);
        if (page == i || h & H_HOVER) round_fill(u->c, b, T.rad_s, page == i ? T.sel : T.hover);
        icon(u->c, PG[i].icon, narrow ? center(b, 18, 18) : R(b.x + 11, b.y + 9, 18, 18), page == i ? T.accent : T.dim);
        if (narrow) tooltip(u, b, PG[i].name);
        else text_in(u->c, R(b.x + 40, b.y, b.w - 44, b.h), 0, page == i ? F_MED : F_REG, T.fs, PG[i].name, T.text);
        if (h & H_CLICK) go(i);
        if (i < 9 && ui_key(u, M_CTRL, '1' + i)) go(i);
    }
}

static void frame(struct ui *u, void *d) {
    (void)d;
    int day = now_day(&now_min);
    if (day != today) today = day, W.changed |= W.remind || W.evening;
    if (u->state & 1 && refresh()) mweek = 0;
    struct rect b, r = header_bar(u, 42, &b);
    text_in(u->c, inset2(b, 8, 0), A_LEFT, F_BOLD, T.fs, "Vectra Wellbeing", u->state & 1 ? T.text : T.dim);
    if (F.end && page != PG_TODAY) {
        int left = MAX(0, (int)(F.end - now_s()));
        if (button(u, inset2(cut_right(&b, 104), 4, 7), sfmt("target|%d:%02d", left / 60, left % 60), B_GHOST))
            go(PG_TODAY);
        ui_wake(u, 1);
    }
    struct rect k = cut_right(&b, 40);
    if (icon_button(u, center(k, 32, 32), "gear", "Settings", 0)) menu_open_at(u, "set", k.x - 250, k.y + 38);
    int m = menu(u, "set",
        sfmt(
            "%sbook:Remind me of the journal at %s|%simage:The pictures stand still|%svolume:Sounds|-|folder:Show the journal in Files|help:Help",
            W.evening ? "*" : "", hm(W.evening ? W.evening : 1260), W.still ? "*" : "", W.sound ? "*" : ""));
    if (m == 0) W.evening = W.evening ? 0 : 1260, W.changed = true;
    if (m == 1) W.still = !W.still, W.changed = true;
    if (m == 2) W.sound = !W.sound, W.changed = true;
    if (m == 4) mkdirs(jdir()), launch(sfmt("files %s", shell_quote(jdir())));
    if (m == 5) launch("help wellbeing");
    bool narrow = u->w < 760;
    sidebar(u, cut_left(&r, narrow ? 52 : 184), narrow);
    static void (*const RUN[])(struct ui *, struct rect) = { page_today, page_journal, page_plan, page_meals,
        page_tasks, page_habits, page_water, page_breathe, page_games, page_quotes, page_trends };
    int was = page;
    RUN[page](u, r);
    if (was != page) {
        if (was == PG_JOURNAL) jstore();
        u->again = true;
    }
    say_frame(u);
    if (W.changed && !u->down) save();
    ui_wake(u, 30);
}

static bool closing(void *d) {
    (void)d;
    jstore();
    if (W.changed) save();
    play_end();
    well_win = NULL;
    app_hold(F.end > 0);
    if (F.end && !headless)
        notify(
            "The time goes on", sfmt("Vectra Wellbeing tells you when the %d minutes are over.", F.len), "wellbeing");
    return true;
}

static void show(char *words) {
    char *nl = strchr(words, '\n');
    if (nl) *nl = 0;
    for (int i = 0; i < NPG; i++)
        if (!strcmp(words, PG[i].id)) go(i);
    if (well_win) {
        win_state(well_win, 5);
        win_redraw(well_win);
        return;
    }
    well_win = win_open("Vectra Wellbeing", "wellbeing", 1040, 700, 0, frame, NULL);
    well_win->may_close = closing;
    app_hold(false);
}

static const char USAGE[] =
    "usage: wellbeing [today|journal|planner|meals|tasks|habits|water|breathe|games|quotes|trends]\n"
    "       wellbeing --drink ML       notes a glass of water\n"
    "       wellbeing --task \"TEXT\"    adds a task, for example \"Pay the rent every month !\"\n"
    "       wellbeing --tasks          prints what has to be done today\n"
    "       wellbeing --done NUMBER    ticks off a task (the numbers are in ~/.config/aura/wellbeing)\n"
    "       wellbeing --quote          prints the quote of the day\n";

int app_wellbeing(int c, char **v) {
    prefs_load();
    srand(getenv("AURA_HEADLESS") ? 7 : time(NULL) ^ getpid());
    today = now_day(&now_min);
    load();
    if (c > 1 && v[1][0] == '-') {
        if (!strcmp(v[1], "--drink") && c > 2 && atoi(v[2])) {
            struct wday_ *d = day_get(today, true);
            d->water = CLAMP(d->water + atoi(v[2]), 0, 20000);
            save();
            printf("%d of %d ml today\n", d->water, W.goal);
            return 0;
        }
        if (!strcmp(v[1], "--task") && c > 2) {
            struct todo *t = task_parse(v[2]);
            if (!t) return fputs("wellbeing: there is no text in it\n", stderr), 1;
            save();
            printf("%s%s%s\n", t->title, t->due ? ", " : "", t->due ? due_str(t->due) : "");
            return 0;
        }
        if (!strcmp(v[1], "--tasks")) {
            for (int i = 0; i < W.ntodos; i++)
                if (open_today(&W.todo[i]))
                    printf("%s %s%s\n", W.todo[i].prio & 1 ? "!" : "-", W.todo[i].title,
                        W.todo[i].due < today ? sfmt(" (%s)", due_str(W.todo[i].due)) : "");
            return 0;
        }
        if (!strcmp(v[1], "--done") && c > 2) {
            for (int i = 0; i < W.ntodos; i++)
                if (W.todo[i].id == atoi(v[2])) {
                    if (!W.todo[i].done) task_done(&W.todo[i]);
                    save();
                    return 0;
                }
            return fputs("wellbeing: there is no such task\n", stderr), 1;
        }
        if (!strcmp(v[1], "--quote-file")) {  // for the widget on the desktop
            const char *by, *q = quote_of_day(today, &by), *t = sfmt("%s\n    %s\n", q, by);
            mkdirs(sfmt("%s/.cache/aura", home_dir()));
            return write_file(sfmt("%s/.cache/aura/quote", home_dir()), t, strlen(t)) != 0;
        }
        if (!strcmp(v[1], "--quote")) {
            const char *by, *q = quote_of_day(today, &by);
            printf("%s\n    %s\n", q, by);
            return 0;
        }
        bool help = !strcmp(v[1], "--help");
        fputs(USAGE, help ? stdout : stderr);
        return help ? 0 : 2;
    }
    app_connect("wellbeing");
    char words[64];
    snprintf(words, sizeof(words), "%s\n", c > 1 ? v[1] : "");
    if (!app_alone("wellbeing", words, show)) return 0;
    F.fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    if (F.fd >= 0) app_watch(F.fd, focus_end, NULL);
    ed_init(&ed);
    saved_at = stamp();
    show(words);
    int r = app_run();
    jstore();
    play_end();
    return r;
}
