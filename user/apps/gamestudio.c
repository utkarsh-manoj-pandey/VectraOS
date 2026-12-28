// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Game Studio: one window for all games. The games themselves are in gs_*.c.
#include "gs.h"

static const struct game OTHERS[] = { { "g2048", "2048", "Push equal tiles together", G_PUZZLE, 0xFFF3C77B, 0xFFE08A3C,
                                          .res = RES_NONE, .app = "g2048" },
    { "mines", "Minesweeper", "Find all mines without stepping on one", G_PUZZLE, 0xFF9FB3D9, 0xFF566A9C,
        .res = RES_NONE, .app = "mines" },
    { "snake", "Snake", "Eat, grow, and do not bite yourself", G_ARCADE, 0xFF9ADB8C, 0xFF3C8F4E, .res = RES_NONE,
        .app = "snake" },
    { 0 } };
static const struct game *const SETS[] = { GS_ARCADE, GS_ACTION, GS_PUZZLE, GS_CHESS, GS_BOARD, GS_CARDS, GS_TABLE,
    GS_SPORT, OTHERS };
static const char *const GROUP[] = { "Arcade", "Puzzles", "Board games", "Cards", "Sport" };
static const char *const GICON[] = { "rocket", "puzzle", "grid", "cards", "target" };

struct play G;
float VX, VY;
bool VCLICK;

static struct win *win;
static struct entry {
    const struct game *g;
    int played, won, secs, best[4], mode;
    bool fav;
    long last;
} E[64];
static int ne, group = -1;
static struct entry *cur;
static bool paused, ready, help;
static double last_t, end_t;
static int sound = 1, music;
static char find_[40];

// ---- helpers for the games ----------------------------------------------------------------------
int rnd(int n) { return n > 1 ? (int)(((long)rand() * n) / ((long)RAND_MAX + 1)) : 0; }
float rndf(float a, float b) { return a + (b - a) * (rand() / (float)RAND_MAX); }

struct view view_begin(struct ui *u, struct rect r, float w, float h) {
    struct view v = { *u->c };
    float k = MIN(r.w / w, r.h / h);
    v.k = k;
    v.x = r.x + (r.w - w * k) / 2;
    v.y = r.y + (r.h - h * k) / 2;
    clip_to(u->c, R(v.x, v.y, w * k, h * k));
    u->c->ox = (v.x + u->c->ox) / k;
    u->c->oy = (v.y + u->c->oy) / k;
    u->c->s *= k;
    VX = (u->mx - v.x) / k;
    VY = (u->my - v.y) / k;
    VCLICK = u->pressed && G.dt > 0 && VX >= 0 && VY >= 0 && VX < w && VY < h;
    return v;
}

void view_end(struct ui *u, const struct view *v) {
    u->c->ox = v->c.ox;
    u->c->oy = v->c.oy;
    u->c->s = v->c.s;
    u->c->clip = v->c.clip;
}

void vtext(struct canvas *c, float x, float y, float size, int font, const char *s, color col) {
    text_in(c, R(x - 400, y - size, 800, size * 2), A_CENTER, font, size, s, col);
}

static struct bit {
    float x, y, vx, vy, age, life, size;
    color c;
    char s[12];
} bit[260];
static int nbits;

void bits_clear(void) { nbits = 0; }
bool bits_busy(void) { return nbits > 0; }

void bits(float x, float y, int n, float speed, float size, float secs, color c) {
    for (int i = 0; i < n && nbits < LEN(bit); i++) {
        float a = rndf(0, 6.2832f), v = speed * rndf(0.25f, 1);
        bit[nbits++] = (struct bit){ x, y, cosf(a) * v, sinf(a) * v, 0, secs * rndf(0.5f, 1), size * rndf(0.5f, 1.2f),
            rnd(3) ? c : LIGHTER(c, 0.4f) };
    }
}

void bits_pop(float x, float y, const char *s, color c) {
    if (nbits == LEN(bit)) return;
    bit[nbits] = (struct bit){ x, y, 0, -42, 0, 0.9f, 17, c };
    snprintf(bit[nbits++].s, 12, "%s", s);
}

void bits_draw(struct canvas *c, float fall) {
    for (int i = 0; i < nbits; i++) {
        struct bit *b = &bit[i];
        b->age += G.dt;
        if (b->age >= b->life) {
            bit[i--] = bit[--nbits];
            continue;
        }
        if (!*b->s) b->vy += fall * G.dt;
        b->x += b->vx * G.dt;
        b->y += b->vy * G.dt;
        float k = 1 - b->age / b->life;
        if (*b->s) vtext(c, b->x, b->y, b->size, F_BOLD, b->s, alpha(b->c, MIN(1, k * 2)));
        else disc(c, b->x, b->y, b->size * (0.3f + 0.7f * k), alpha(b->c, k));
    }
}

void ball3d(struct canvas *c, float x, float y, float r, color col) {
    p_begin(c);
    p_move(x + r, y), p_arc(x, y, r, r, 0, 6.2831853f), p_close();
    p_fill_grad(LIGHTER(col, 0.28f), DARKER(col, 0.3f), x, y - r, x, y + r);
    p_begin(c);
    p_move(x - r * 0.3f + r * 0.34f, y - r * 0.42f),
        p_arc(x - r * 0.3f, y - r * 0.42f, r * 0.34f, r * 0.22f, 0, 6.2831853f), p_close();
    p_fill(0x80FFFFFF);
}

void panel3d(struct canvas *c, struct rect r, float rad, color col) {
    round_fill(c, R(r.x, r.y + r.h * 0.08f, r.w, r.h), rad, DARKER(col, 0.45f));
    round_grad(c, r, rad, LIGHTER(col, 0.22f), col);
    round_fill(c, R(r.x + rad * 0.6f, r.y + r.h * 0.08f, r.w - rad * 1.2f, r.h * 0.16f), r.h * 0.08f, 0x40FFFFFF);
}

void haze(struct canvas *c, float x, float y, float rx, float ry, color col) {
    for (int i = 0; i < 7; i++) {
        float k = 1 - i * 0.125f;
        p_begin(c);
        p_move(x + rx * k, y), p_arc(x, y, rx * k, ry * k, 0, 6.2831853f), p_close();
        p_fill(alpha(col, 0.15f));
    }
}

#ifdef VX_HOST
static u8 bots[512];  // 1 down, 2 pressed just now
static int fast;      // so many pictures of the game for one of the window
void bot_key(int key, bool down) { bots[key & 511] = down ? bots[key & 511] & 1 ? 1 : 3 : 0; }
#define BOT_DOWN(k) (bots[(k) & 511] & 1)
#define BOT_KEY(k)  (bots[(k) & 511] & 2)
#else
#define BOT_DOWN(k) false
#define BOT_KEY(k)  false
#endif

bool game_key(struct ui *u, int key) {
    return G.dt > 0 && (ui_key(u, 0, key) || ui_key(u, M_SHIFT, key) || BOT_KEY(key));
}
bool game_down(struct ui *u, int key, int other) {
    return G.dt > 0 && (ui_held(u, key) || (other && ui_held(u, other)) || BOT_DOWN(key));
}

bool game_undo(struct ui *u) {
    return G.dt > 0 && (ui_key(u, M_CTRL, 'Z') || ui_key(u, 0, 'Z') || ui_key(u, 0, KEY_BACKSPACE));
}

// ---- beside a board -----------------------------------------------------------------------------
struct side game_side(struct ui *u, struct rect *r, float w) {
    struct side s = { .row = r->w < r->h + w * 0.6f || r->w < 560 };
    s.r = s.row ? cut_bottom(r, 58) : cut_right(r, w);
    fill(u->c, s.r, T.side);
    fill(u->c, s.row ? R(s.r.x, s.r.y, s.r.w, 1) : R(s.r.x, s.r.y, 1, s.r.h), T.line);
    s.r = s.row ? inset2(s.r, 12, 11) : inset2(s.r, 18, 18);
    return s;
}

bool side_button(struct ui *u, struct side *s, const char *label, int flags) {
    const char *t = strchr(label, '|');
    if (!s->row) {
        struct rect q = cut_top(&s->r, 36);
        cut_top(&s->r, 8);
        return q.y + q.h <= s->r.y + s->r.h + 8 && button(u, q, label, flags);
    }
    float w = s->r.w < 330 && t ? 38 : text_w(F_MED, T.fs, t ? t + 1 : label) + (t ? 46 : 24);
    if (w > s->r.w) return false;
    struct rect q = cut_left(&s->r, w);
    cut_left(&s->r, 8);
    return w == 38 ? icon_button(u, q, sfmt("%.*s", (int)(t - label), label), t + 1, flags)
                   : button(u, q, label, flags);
}

void side_fact(struct ui *u, struct side *s, const char *name, const char *value) {
    if (s->row) {
        float w = MAX(text_w(F_BOLD, T.fs + 2, value), text_w(F_REG, T.fs - 2, name)) + 14;
        if (w > s->r.w) return;
        struct rect q = cut_left(&s->r, w);
        text_in(u->c, cut_top(&q, 21), 0, F_BOLD, T.fs + 2, value, T.text);
        text_in(u->c, q, 0, F_REG, T.fs - 2, name, T.dim);
        return;
    }
    struct rect q = cut_top(&s->r, 26);
    if (q.y + q.h > s->r.y + s->r.h + 4) return;
    text_in(u->c, q, 0, F_REG, T.fs, name, T.dim);
    text_in(u->c, q, A_RIGHT, F_BOLD, T.fs, value, T.text);
}

void side_gap(struct side *s, float h) { s->row ? cut_left(&s->r, 6) : cut_top(&s->r, h); }

// ---- results ------------------------------------------------------------------------------------
static void store(void) {
    char *o;
    size_t n;
    FILE *f = open_memstream(&o, &n);
    fprintf(f, "sound %d\nmusic %d\n", sound, music);
    for (int i = 0; i < ne; i++) {
        struct entry *e = &E[i];
        if (e->fav || e->played)
            fprintf(f, "game %s %d %d %d %d %ld %d %d %d %d %d\n", e->g->id, e->fav, e->played, e->won, e->secs,
                e->last, e->mode, e->best[0], e->best[1], e->best[2], e->best[3]);
    }
    fclose(f);
    write_file(config_path("gamestudio"), o, n);
    free(o);
}

static void recall(void) {
    for (int s = 0; s < LEN(SETS); s++)
        for (const struct game *g = SETS[s]; g->id && ne < LEN(E); g++) E[ne++].g = g;
    char *b = read_file(config_path("gamestudio"), NULL), *sv;
    for (char *l = b ? strtok_r(b, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv)) {
        char id[24];
        int v[9];
        long t;
        sscanf(l, "sound %d", &sound);
        sscanf(l, "music %d", &music);
        if (sscanf(l, "game %23s %d %d %d %d %ld %d %d %d %d %d", id, v, v + 1, v + 2, v + 3, &t, v + 4, v + 5, v + 6,
                v + 7, v + 8) != 11)
            continue;
        for (int i = 0; i < ne; i++)
            if (!strcmp(E[i].g->id, id)) {
                E[i] = (struct entry){ E[i].g, v[1], v[2], v[3], { v[5], v[6], v[7], v[8] }, CLAMP(v[4], 0, 3),
                    v[0] != 0, t };
            }
    }
    free(b);
    blip_off = !sound;
}

static const char *save_path(const struct game *g) { return config_path(sfmt("game-%s", g->id)); }

static void keep(void) {  // the position of a game that is not over
    if (!cur || !cur->g->save) return;
    char b[8192];
    int n = G.over ? 0 : cur->g->save(b, sizeof(b));
    if (n > 0) {
        char *t = sfmt("%d %d %d\n", G.mode, G.score, (int)G.t), whole[8400];
        n = snprintf(whole, sizeof(whole), "%s%s", t, b);
        write_file(save_path(cur->g), whole, MIN(n, (int)sizeof(whole) - 1));
    } else unlink(save_path(cur->g));
}

static void begin(bool fresh) {
    int mode = cur->mode;
    memset(&G, 0, sizeof(G));
    G.mode = mode;
    paused = help = false;
    bits_clear();
    srand(getenv("AURA_HEADLESS") ? 11 : (unsigned)time(NULL) ^ (unsigned)(now_s() * 1000));
    char *b = fresh || !cur->g->load ? NULL : read_file(save_path(cur->g), NULL);
    int score = 0, secs = 0, n = 0;
    if (b && sscanf(b, "%d %d %d\n%n", &mode, &score, &secs, &n) == 3 && n) {
        G.mode = CLAMP(mode, 0, 3);
        cur->g->start();
        G.score = score;
        if (cur->g->load(b + n)) cur->mode = G.mode, G.t = secs;
        else memset(&G, 0, sizeof(G)), G.mode = cur->mode, cur->g->start();
    } else cur->g->start();
    free(b);
    last_t = now_s();
}

void game_again(void) { begin(true); }

static void count_time(void) {
    if (cur && G.t >= 1) cur->secs += (int)G.t;
}

void game_end(bool won, const char *title, const char *text) {
    if (G.over) return;
    G.over = true;
    G.won = won;
    end_t = now_s();
    snprintf(G.title, sizeof(G.title), "%s", title);
    snprintf(G.text, sizeof(G.text), "%s", text ? text : "");
    if (!cur) return;  // a test plays
    int *b = &cur->best[G.mode & 3], res = cur->g->res;
    int v = res == RES_LOW ? (won ? MAX(1, G.score ? G.score : (int)G.t) : 0) : res == RES_WINS ? 0 : G.score;
    if (won) cur->won++;
    if (res == RES_WINS && won) (*b)++;
    else if (v > 0 && res != RES_NONE && (!*b || (res == RES_LOW ? v < *b : v > *b))) *b = v, G.record = true;
    count_time();
    keep();
    store();
    blip_music(0);
    sfx(won || G.record ? SFX_WIN : SFX_LOSE);
}

static void play(struct entry *e) {
    if (e->g->app) {
        launch(e->g->app);
        e->played++;
        e->last = time(NULL);
        store();
        return;
    }
    cur = e;
    e->played++;
    e->last = time(NULL);
    ready = e->g->now || (e->g->load && e->played > 1);  // the first time it tells how it is played
    begin(false);
    store();
}

static void leave(void) {
    if (!G.over) keep(), count_time();
    blip_music(0);
    store();
    cur = NULL;
}

static const char *clock_(int s) {
    return s >= 3600 ? sfmt("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60) : sfmt("%d:%02d", s / 60, s % 60);
}

static const char *best_str(const struct entry *e, int mode) {
    int b = e->best[mode & 3];
    if (!b) return "";
    return e->g->res == RES_LOW && !e->g->unit ? clock_(b)
        : e->g->res == RES_WINS                ? sfmt("%d won", b)
                                               : sfmt("%d%s%s", b, e->g->unit ? " " : "", e->g->unit ? e->g->unit : "");
}

// ---- the page of one game -----------------------------------------------------------------------
static void keys_card(struct ui *u, struct rect r, bool start) {
    int n = 0;
    char b[512], *sv;
    float left = 100, right = 100;
    snprintf(b, sizeof(b), "%s", cur->g->keys);
    for (char *l = strtok_r(b, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv), n++) {
        char *t = strchr(l, '\t');
        if (t) *t++ = 0, right = MAX(right, text_w(F_REG, T.fs, t));
        left = MAX(left, text_w(F_MED, T.fs, l));
    }
    struct rect c = center(r, clampf(left + right + 68, 400, r.w - 24), 176 + n * 28);
    fill(u->c, r, 0x66000000);
    shadow(u->c, c, 18, 40, 12, 0x90000000);
    round_fill(u->c, c, 18, T.dark ? 0xFF20222E : 0xFFFFFFFF);
    c = inset(c, 24);
    text_in(u->c, cut_top(&c, 30), A_CENTER, F_BOLD, 22, cur->g->name, T.text);
    text_in(u->c, cut_top(&c, 24), A_CENTER, F_REG, T.fs, cur->g->about, T.dim);
    cut_top(&c, 16);
    float from = MAX(0, (c.w - left - right - 16) / 2);
    snprintf(b, sizeof(b), "%s", cur->g->keys);
    for (char *l = strtok_r(b, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
        struct rect q = cut_top(&c, 28);
        char *t = strchr(l, '\t');
        if (t) *t++ = 0;
        cut_left(&q, from);
        text_in(u->c, cut_left(&q, left + 1), A_RIGHT, F_MED, T.fs, l, T.text);
        cut_left(&q, 16);
        text_in(u->c, q, 0, F_REG, T.fs, t ? t : "", T.dim);
    }
    if (button(u, center(cut_bottom(&c, 40), 170, 40), start ? "play|Start" : "play|Go on", B_PRIMARY) ||
        ui_key(u, 0, ' ') || ui_key(u, 0, KEY_ENTER)) {
        ready = true;
        help = paused = false;
        last_t = now_s();
        u->again = true;
        if (music && cur->g->group == G_ARCADE) blip_music(1 + (int)(cur - E) % 3);
    }
}

static void end_card(struct ui *u, struct rect r) {
    float k = P.anim && !headless ? smooth((u->t - end_t - 0.5) / 0.3) : 1;
    if (k < 1) ui_wake(u, 0.016);
    if (k <= 0) return;
    struct rect c = center(r, 360, 236);
    c.y += 20 * (1 - k);
    fill(u->c, r, alpha(0x77000000, k));
    shadow(u->c, c, 18, 40, 12, alpha(0x90000000, k));
    round_fill(u->c, c, 18, alpha(T.dark ? 0xFF20222E : 0xFFFFFFFF, k));
    c = inset(c, 24);
    icon(u->c, G.won || G.record ? "trophy" : "flag", center(cut_top(&c, 40), 34, 34),
        alpha(G.won || G.record ? 0xFFE9B23B : T.dim, k));
    text_in(u->c, cut_top(&c, 32), A_CENTER, F_BOLD, 22, G.title, alpha(T.text, k));
    text_wrap(u->c, cut_top(&c, 44), A_CENTER, F_REG, T.fs + 0.5f,
        G.record ? sfmt("%s%sA new record!", G.text, *G.text ? " " : "") : G.text, alpha(T.dim, k));
    struct rect b = center(cut_bottom(&c, 38), 300, 38);
    if (button(u, cut_left(&b, 146), "restart|Once more", B_PRIMARY) ||
        (u->t - end_t > 0.8 && (ui_key(u, 0, KEY_ENTER) || ui_key(u, 0, ' ')))) {
        cur->played++;
        begin(true);
        u->again = true;
    } else if (button(u, cut_right(&b, 146), "grid|All games", 0)) leave();
}

static void play_page(struct ui *u) {
    const struct game *g = cur->g;
    struct rect b, r = header_bar(u, 46, &b);
    if (icon_button(u, R(b.x + 6, b.y + 7, 32, 32), "arrow-left", "All games", 0)) {
        leave();
        u->again = true;
        return;
    }
    cut_left(&b, 48);
    float w = text_w(F_BOLD, T.fs + 2, g->name) + 24;
    text_in(u->c, cut_left(&b, w), 0, F_BOLD, T.fs + 2, g->name, T.text);
    if (icon_button(u, center(cut_right(&b, 36), 32, 32), "help", "The keys", 0) && g->keys) help = true;
    if (icon_button(u, center(cut_right(&b, 36), 32, 32), sound ? "volume" : "volume-mute",
            sound ? "Sounds off (M)" : "Sounds on (M)", 0) ||
        ui_key(u, 0, 'M'))
        sound = !sound, blip_off = !sound, store();
    if (icon_button(u, center(cut_right(&b, 36), 32, 32), "restart", "A new game", 0)) {
        if (!G.over) count_time();
        cur->played++;
        begin(true);
    }
    bool stop = !g->now && ready && !G.over;
    if (stop &&
        icon_button(
            u, center(cut_right(&b, 36), 32, 32), paused ? "play" : "pause", paused ? "Go on (P)" : "Pause (P)", 0))
        paused = !paused, last_t = u->t;
    if (g->modes && b.w > 330) {
        int m = G.mode;
        if (dropdown(u, center(cut_right(&b, 128), 116, 30), g->modes, &m)) {
            count_time();
            cur->mode = m;
            begin(true);
        }
    }
    const char *bs = best_str(cur, G.mode);
    if (g->res == RES_HIGH || g->res == RES_LOW) {
        const char *s = g->res == RES_LOW && !g->unit ? clock_((int)G.t) : sfmt("%d", G.score);
        w = text_w(F_BOLD, T.fs + 2, s) + 18;
        text_in(u->c, cut_left(&b, MAX(w, 56)), 0, F_BOLD, T.fs + 2, s, T.accent);
    }
    if (*bs) text_in(u->c, cut_left(&b, 160), 0, F_REG, T.fs, g->res == RES_WINS ? bs : sfmt("Best %s", bs), T.dim);
    // time goes on only in the window that is used
    bool front = u->state & 1 || headless;
    if (!front && ready && !g->now && !G.over) paused = true;
    if (stop && !help && ui_key(u, 0, 'P')) paused = !paused, last_t = u->t;
    if (ui_key(u, 0, KEY_F11)) win_state(win, 3);
    bool runs = ready && !paused && !help && !G.over && front;
    double gone = u->t - last_t;
    G.dt = runs ? clampf(gone, 1e-5f, 0.1f) : 0;
    last_t = u->t;
    G.t += runs && g->now ? CLAMP(gone, 0, 2) : G.dt;  // quiet games draw themselves only once a second
    static float rest;
    rest += G.dt * 120;
    G.steps = (int)rest;
    rest -= G.steps;
    struct box old = clip_to(u->c, r);
#ifdef VX_HOST
    for (int i = 1; i < fast && runs && !G.over; i++) {
        G.dt = 1 / 60.0f;
        G.steps = 2;
        G.t += G.dt;
        if (g->bot) g->bot();
        g->frame(u, r);
    }
    if (fast && G.over && getenv("AURA_BOT_END"))
        printf("%s: %d points, %.0f s: %s %s\n", g->id, G.score, G.t, G.title, G.text), exit(0);
#endif
    g->frame(u, r);
    u->c->clip = old;
    if (runs && !g->now) ui_wake(u, 0.012);
    else if (runs) ui_wake(u, 1);
    if (!cur) return;
    if (!ready || help) keys_card(u, r, !ready);
    else if (G.over) end_card(u, r);
    else if (paused) {
        struct rect c = center(r, 240, 116);
        fill(u->c, r, 0x55000000);
        shadow(u->c, c, 18, 40, 12, 0x90000000);
        round_fill(u->c, c, 18, T.dark ? 0xFF20222E : 0xFFFFFFFF);
        text_in(u->c, R(c.x, c.y + 14, c.w, 30), A_CENTER, F_BOLD, 19, "Pause", T.text);
        if (button(u, center(R(c.x, c.y + 54, c.w, 40), 130, 38), "play|Go on", B_PRIMARY) || ui_key(u, 0, ' ') ||
            ui_key(u, 0, KEY_ENTER))
            paused = false, last_t = now_s(), u->again = true;
    }
    if (ui_key(u, 0, KEY_ESC)) {
        if (help) help = false;
        else if (stop && !paused) paused = true;
        else leave(), u->again = true;
    }
    static double kept;
    if (cur && g->save && u->t - kept > 20) kept = u->t, keep();
}

// ---- all games ----------------------------------------------------------------------------------
static void picture(struct ui *u, struct rect r, const struct game *g, float t, color around, color below) {
    struct view v = { *u->c };
    float k = r.w / 160;
    clip_to(u->c, r);
    round_grad(u->c, r, 0, g->a, g->b);
    if (g->tile) {
        u->c->ox = (r.x + u->c->ox) / k;
        u->c->oy = (r.y + (r.h - 100 * k) / 2 + u->c->oy) / k;
        u->c->s *= k;
        g->tile(u->c, t);
        view_end(u, &v);
    } else {
        view_end(u, &v);
        app_icon(u->c, g->app, center(r, r.h * 0.6f, r.h * 0.6f));
    }
    float q = T.rad;  // the corners
    p_begin(u->c);
    p_move(r.x - 1, r.y - 1), p_line(r.x + r.w + 1, r.y - 1), p_line(r.x + r.w + 1, r.y + r.h + 1),
        p_line(r.x - 1, r.y + r.h + 1), p_close();
    p_move(r.x + q, r.y), p_line(r.x + r.w - q, r.y), p_quad(r.x + r.w, r.y, r.x + r.w, r.y + q),
        p_line(r.x + r.w, r.y + r.h - q), p_quad(r.x + r.w, r.y + r.h, r.x + r.w - q, r.y + r.h);
    p_line(r.x + q, r.y + r.h), p_quad(r.x, r.y + r.h, r.x, r.y + r.h - q), p_line(r.x, r.y + q),
        p_quad(r.x, r.y, r.x + q, r.y), p_close();
    p_fill_grad_eo(around, below, 0, r.y, 0, r.y + r.h);
}

static int newest(const void *a, const void *b) {
    const struct entry *x = *(struct entry *const *)a, *y = *(struct entry *const *)b;
    return x->last != y->last ? (y->last > x->last ? 1 : -1) : (int)(x - y);
}

static void hub(struct ui *u) {
    struct rect b, r = header_bar(u, 46, &b);
    text_in(u->c, inset2(b, 10, 0), 0, F_BOLD, T.fs + 1, "Vectra Game Studio", u->state & 1 ? T.text : T.dim);
    struct rect k = cut_right(&b, 40);
    if (icon_button(u, center(k, 32, 32), "gear", "Settings", 0)) menu_open_at(u, "set", k.x - 160, k.y + 38);
    int m = menu(u, "set",
        sfmt("%svolume:Sounds|%smusic:Music in arcade games|-|trash:Forget all results …|help:Help", sound ? "*" : "",
            music ? "*" : ""));
    static int sure;
    if (m == 0) sound = !sound, blip_off = !sound, store();
    if (m == 1) music = !music, store();
    if (m == 3) sure = 1;
    if (m == 4) launch("help games");
    textbox(u, center(cut_right(&b, MIN(b.w - 170, 230)), MIN(b.w - 180, 216), 32), find_, sizeof(find_), "Search", 0);
    bool narrow = u->w < 760;
    struct rect s = cut_left(&r, narrow ? 54 : 184);
    fill(u->c, s, T.side);
    fill(u->c, R(s.x + s.w - 1, s.y, 1, s.h), T.line);
    int counts[NGROUPS] = { 0 }, favs = 0, secs = 0;
    for (int i = 0; i < ne; i++) counts[E[i].g->group]++, favs += E[i].fav, secs += E[i].secs;
    float y = s.y + 10;
    for (int i = -3; i < NGROUPS; i++) {  // -1 all, -2 favourites, -3 played before
        int g = i == -3 ? -1 : i == -2 ? -2 : i == -1 ? -3 : i;
        if (i == 0) y += 10;
        struct rect q = R(s.x + 8, y, s.w - 17, 36);
        y += 38;
        const char *n = g == -1 ? "All games" : g == -2 ? "Favourites" : g == -3 ? "Played lately" : GROUP[g];
        NOTE("group\t%s", n);
        int h = ui_hit(u, 100 + i + 3, q);
        if (group == g || h & H_HOVER) round_fill(u->c, q, T.rad_s, group == g ? T.sel : T.hover);
        const char *ic = g == -1 ? "gamepad" : g == -2 ? "star" : g == -3 ? "clock" : GICON[g];
        icon(u->c, ic, narrow ? center(q, 18, 18) : R(q.x + 11, q.y + 9, 18, 18), group == g ? T.accent : T.dim);
        if (narrow) tooltip(u, q, n);
        else {
            text_in(u->c, R(q.x + 40, q.y, q.w - 70, q.h), 0, group == g ? F_MED : F_REG, T.fs, n, T.text);
            int c = g == -1 ? ne : g == -2 ? favs : g == -3 ? 0 : counts[g];
            if (c) text_in(u->c, R(q.x, q.y, q.w - 12, q.h), A_RIGHT, F_REG, T.fs - 1.5f, sfmt("%d", c), T.faint);
        }
        if (h & H_CLICK) group = g, *find_ = 0;
    }
    if (secs >= 60 && !narrow)
        text_in(u->c, R(s.x + 18, s.y + s.h - 34, s.w - 30, 20), 0, F_REG, T.fs - 1.5f,
            secs >= 3600 ? sfmt("%d h %d min played", secs / 3600, secs / 60 % 60) : sfmt("%d min played", secs / 60),
            T.faint);
    struct entry *l[LEN(E)];
    int n = 0;
    for (int i = 0; i < ne; i++) {
        struct entry *e = &E[i];
        if (*find_            ? !strcasestr(e->g->name, find_) && !strcasestr(e->g->about, find_)
                : group == -2 ? !e->fav
                : group == -3 ? !e->last
                              : group >= 0 && e->g->group != group)
            continue;
        l[n++] = e;
    }
    if (group == -3 && !*find_) qsort(l, n, sizeof(*l), newest);
    static struct scroll sc;
    struct rect c = scroll_begin(u, r, &sc);
    c = R(c.x + 20, c.y + 16, c.w - 40, 0);
    y = c.y;
    if (group == -1 && !*find_) {  // the last one, or a suggestion for today
        struct entry *e = NULL;
        for (int i = 0; i < ne; i++)
            if (E[i].last && !E[i].g->app && (!e || E[i].last > e->last)) e = &E[i];
        bool again = e != NULL;
        if (!e) e = &E[time(NULL) / 86400 % (ne - 3)];
        struct rect p = R(c.x, y, c.w, 176);
        static float ht;
        int h = ui_hit(u, 90, p);
        if (h & H_HOVER && P.anim) ht += 0.03f, ui_wake(u, 0.03);
        round_grad(u->c, p, T.rad, e->g->a, e->g->b);
        round_fill(u->c, p, T.rad, 0x55000000);
        color a = mix(e->g->a, 0xFF000000, 1 / 3.0f), b = mix(e->g->b, 0xFF000000, 1 / 3.0f);
        struct rect pic = R(p.x + p.w - 14 - 148 * 1.6f, p.y + 14, 148 * 1.6f, 148);
        picture(u, pic, e->g, 1 + ht, mix(a, b, 14 / 176.0f), mix(a, b, 162 / 176.0f));
        text_in(u->c, R(p.x + 24, p.y + 24, p.w * 0.5f, 18), 0, F_MED, T.fs - 0.5f,
            again ? "PLAYED LAST" : "TODAY'S SUGGESTION", 0xCCFFFFFF);
        text_in(u->c, R(p.x + 24, p.y + 44, p.w * 0.5f, 36), 0, F_BOLD, 27, e->g->name, 0xFFFFFFFF);
        text_in(u->c, R(p.x + 24, p.y + 80, p.w * 0.5f, 20), 0, F_REG, T.fs + 0.5f, e->g->about, 0xDDFFFFFF);
        struct rect q = R(p.x + 24, p.y + 116, 124, 36);
        bool on = u->mx >= q.x && u->mx < q.x + q.w && u->my >= q.y && u->my < q.y + q.h && h & H_HOVER;
        round_fill(u->c, q, 18, on ? 0xFFFFFFFF : 0xE8FFFFFF);
        icon(u->c, "play", R(q.x + 20, q.y + 10, 16, 16), 0xFF20222E);
        text_in(u->c, R(q.x + 44, q.y, 80, q.h), 0, F_BOLD, T.fs, again ? "Go on" : "Play", 0xFF20222E);
        if (h & H_CLICK) play(e);
        y += 176 + 18;
    }
    int cols = MAX(2, (int)((c.w + 14) / 214));
    float w = (c.w - (cols - 1) * 14) / cols, ph = w * 0.62f, th = ph + 58;
    static struct entry *over;
    static float over_t;
    struct entry *go = NULL;
    for (int i = 0; i < n; i++) {
        struct entry *e = l[i];
        struct rect t = R(c.x + i % cols * (w + 14), y + i / cols * (th + 12), w, th), p = R(t.x, t.y, w, ph);
        if (t.y > r.y + r.h || t.y + t.h < r.y) continue;
        NOTE("game\t%s", e->g->name);
        int h = ui_hit(u, 1000 + (int)(e - E) * 2, t);
        if (h & H_HOVER) {
            if (over != e) over = e, over_t = 0;
            if (P.anim && e->g->tile) over_t += 0.03f, ui_wake(u, 0.03);
        }
        float a = ui_anim(u, 5000 + (e - E), h & H_HOVER ? 1 : 0, 12);
        if (a > 0.01f) round_fill(u->c, inset(t, -6), T.rad + 4, alpha(T.hover, a));
        picture(u, p, e->g, over == e ? 1 + over_t : 1, mix(T.bg, T.hover | 0xFF000000, a * (T.hover >> 24) / 255.0f),
            mix(T.bg, T.hover | 0xFF000000, a * (T.hover >> 24) / 255.0f));
        text_in(u->c, R(p.x + 4, p.y + ph + 7, w - 40, 20), 0, F_BOLD, T.fs + 0.5f, e->g->name, T.text);
        const char *bs = best_str(e, e->mode);
        text_in(u->c, R(p.x + 4, p.y + ph + 27, w - 36, 18), 0, F_REG, T.fs - 1,
            *bs ? (e->g->res == RES_WINS ? bs : sfmt("Best %s", bs)) : e->g->about, T.dim);
        if ((h & H_HOVER || e->fav) &&
            icon_button(u, R(p.x + w - 32, p.y + ph + 8, 28, 28), e->fav ? "star-fill" : "star",
                e->fav ? "Not a favourite" : "A favourite", B_SMALL))
            e->fav = !e->fav, store();
        else if (h & H_CLICK) go = e;
    }
    if (!n)
        empty_state(u, R(r.x, r.y, r.w, r.h - 40), group == -2 ? "star" : "gamepad",
            *find_            ? "No such game"
                : group == -2 ? "No favourites yet"
                              : "Nothing played yet",
            group == -2 ? "The star below a picture puts a game here." : "");
    scroll_end(u, r, &sc, y - c.y + 16 + (n + cols - 1) / cols * (th + 12) + 12);
    if (go) play(go), u->again = true;
    if (sure) {
        int a = confirm(
            u, "Forget all results?", "Best results, saved positions and favourites are removed.", "Forget", "Keep", 1);
        if (a) sure = 0;
        if (a == 1) {
            for (int i = 0; i < ne; i++) unlink(save_path(E[i].g)), E[i] = (struct entry){ .g = E[i].g };
            store();
        }
    }
}

static void frame(struct ui *u, void *d) {
    (void)d;
    if (cur) play_page(u);
    else hub(u);
}

static bool closing(void *d) {
    (void)d;
    if (cur) leave();
    return true;
}

int app_gamestudio(int c, char **v) {
    prefs_load();
    recall();
    if (c > 1 && !strcmp(v[1], "--list")) {
        for (int i = 0; i < ne; i++) printf("%-12s %s: %s\n", E[i].g->id, E[i].g->name, E[i].g->about);
        return 0;
    }
#ifdef VX_HOST
    if (c > 2 && !strcmp(v[1], "--check"))
        return *v[2] == 'p' ? gs_check() != 0
            : *v[2] == 'c'  ? (v[2][1] == 'a' ? cards_check() : chess_check()) != 0
            : *v[2] == 't'  ? table_check(c > 3 ? v[3] : "golf") != 0
                            : board_check() != 0;
#endif
    if (c > 1) {
        for (int i = 0; i < ne && !cur; i++)
            if (!strcasecmp(E[i].g->id, v[1]) || !strcasecmp(E[i].g->name, v[1])) {
                if (E[i].g->app) return execlp(E[i].g->app, E[i].g->app, (char *)NULL), 1;
                cur = &E[i];
            }
        if (!cur) return fprintf(stderr, "usage: gamestudio [GAME] | --list\nThere is no game called %s.\n", v[1]), 2;
    }
#ifdef VX_HOST
    if (getenv("AURA_BOT")) fast = atoi(getenv("AURA_BOT"));
#endif
    win = win_open("Vectra Game Studio", "gamestudio", 1060, 720, 0, frame, NULL);
    win->may_close = closing;
    win_keys(win);
    if (cur) play(cur);
    int r = app_run();
    store();
    return r;
}
