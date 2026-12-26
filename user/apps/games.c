// SPDX-License-Identifier: GPL-3.0-or-later
// Three small games: 2048, Mines and Snake. Best results are kept in ~/.config/aura/games, one "name value" per line.
#include "apps.h"

static struct win *win;
static void games_file(char *b, size_t n) { snprintf(b, n, "%s/.config/aura/games", home_dir()); }

static int best_get(const char *k) {
    char p[PATH_MAX];
    games_file(p, sizeof(p));
    char *b = read_file(p, NULL), *sv;
    int v = 0;
    size_t n = strlen(k);
    for (char *l = b ? strtok_r(b, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv))
        if (!strncmp(l, k, n) && l[n] == ' ') v = atoi(l + n);
    free(b);
    return v;
}

static void best_set(const char *k, int v) {
    char p[PATH_MAX], out[4096];
    int o = 0;
    games_file(p, sizeof(p));
    mkdirs(sfmt("%s/.config/aura", home_dir()));
    char *b = read_file(p, NULL), *sv;
    size_t n = strlen(k);
    for (char *l = b ? strtok_r(b, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv))
        if (strncmp(l, k, n) || l[n] != ' ') o += snprintf(out + o, sizeof(out) - o, "%.200s\n", l), o = MIN(o, 4000);
    free(b);
    o += snprintf(out + o, sizeof(out) - o, "%s %d\n", k, v);
    FILE *f = fopen(p, "we");
    if (f) {
        fwrite(out, 1, o, f);
        fclose(f);
    }
}

static void seed(void) {
    const char *s = getenv("AURA_SEED");
    srandom(s ? atoi(s) : (int)(time(NULL) ^ getpid() << 8));
}

static void box_num(struct ui *u, struct rect r, const char *name, const char *v) {
    round_fill(u->c, r, 10, T.field);
    text_in(u->c, R(r.x, r.y + 6, r.w, 14), A_CENTER, F_REG, 11, name, T.dim);
    text_in(u->c, R(r.x, r.y + 20, r.w, 22), A_CENTER, F_BOLD, 16, v, T.text);
}

// on top of the board when a round has ended
static bool over_panel(struct ui *u, struct rect r, const char *title, const char *text, const char *again,
    const char *other, int *which) {
    float a = ui_anim(u, ui_id(u, title, 0, 0), 1, 7);
    round_fill(u->c, r, 14, alpha(T.dark ? 0xFF101218 : 0xFFF4F5F9, 0.82f * a));
    struct rect c = center(r, 300, 150);
    text_in(u->c, cut_top(&c, 44), A_CENTER, F_BOLD, 28, title, alpha(T.text, a));
    text_in(u->c, cut_top(&c, 30), A_CENTER, F_REG, T.fs + 1, text, alpha(T.dim, a));
    cut_top(&c, 16);
    c = center(c, other ? 260 : 130, 38);
    *which = 0;
    if (button(u, other ? cut_left(&c, 126) : c, again, B_PRIMARY) || ui_key(u, 0, KEY_ENTER)) *which = 1;
    if (other && button(u, cut_right(&c, 126), other, 0)) *which = 2;
    return *which;
}

// ---- 2048 ---------------------------------------------------------------------------------------
struct tile {
    int v, x, y, fx, fy;
    bool gone, born, merged;
};

static struct tile t_[48];
static int nt, g[4][4], score, best, hist[64][18], nh;
static double moved;
static bool won, going_on;

static void t_flush(void) {
    nt = 0;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            if (g[y][x]) t_[nt++] = (struct tile){ g[y][x], x, y, x, y, false, false, false };
}

static void t_spawn(void) {
    int f[16], n = 0;
    for (int i = 0; i < 16; i++)
        if (!g[i / 4][i % 4]) f[n++] = i;
    if (!n) return;
    int k = f[random() % n], v = random() % 10 ? 1 : 2;
    g[k / 4][k % 4] = v;
    t_[nt++] = (struct tile){ v, k % 4, k / 4, k % 4, k / 4, false, true, false };
}

static void t_save(void) {
    char s[256];
    int n = snprintf(s, sizeof(s), "%d", score);
    (void)n;
    best_set("2048-score", score);
    for (int i = 0; i < 16; i += 4) {
        best_set(sfmt("2048-row%d", i / 4), g[i / 4][0] | g[i / 4][1] << 5 | g[i / 4][2] << 10 | g[i / 4][3] << 15);
    }
    best_set("2048-won", going_on);
}

static void t_new(void) {
    memset(g, 0, sizeof(g));
    nt = nh = score = 0;
    won = going_on = false;
    moved = now_s();
    t_spawn();
    t_spawn();
}

static bool t_load(void) {
    score = best_get("2048-score");
    int n = 0;
    for (int y = 0; y < 4; y++) {
        int r = best_get(sfmt("2048-row%d", y));
        for (int x = 0; x < 4; x++) {
            g[y][x] = MIN(r >> x * 5 & 31, 17);
            n += g[y][x] > 0;
        }
    }
    going_on = best_get("2048-won");
    t_flush();
    return n > 1;
}

static bool t_stuck(void) {
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            if (!g[y][x] || (x < 3 && g[y][x] == g[y][x + 1]) || (y < 3 && g[y][x] == g[y + 1][x])) return false;
    return true;
}

static void t_move(int dx, int dy) {
    int old[18];
    for (int i = 0; i < 16; i++) old[i] = g[i / 4][i % 4];
    old[16] = score;
    old[17] = going_on;
    int o[4][4];
    memset(o, 0, sizeof(o));
    struct tile n[48];
    int k = 0;
    bool any = false;
    for (int l = 0; l < 4; l++) {
        int at = 0, last = -1;
        for (int i = 0; i < 4; i++) {
            int x = dx ? (dx > 0 ? 3 - i : i) : l, y = dy ? (dy > 0 ? 3 - i : i) : l, v = g[y][x];
            if (!v) continue;
            int tx, ty;
            if (last >= 0 && n[last].v == v && !n[last].merged) {
                tx = n[last].x;
                ty = n[last].y;
                n[last].gone = true;
                n[k++] = (struct tile){ v, tx, ty, x, y, true, false, false };
                n[k] = (struct tile){ v + 1, tx, ty, tx, ty, false, false, true };
                last = k++;
                o[ty][tx] = v + 1;
                score += 2 << v;
                any = true;
                if (v + 1 == 11 && !going_on) won = true;
            } else {
                tx = dx ? (dx > 0 ? 3 - at : at) : l;
                ty = dy ? (dy > 0 ? 3 - at : at) : l;
                at++;
                n[k] = (struct tile){ v, tx, ty, x, y, false, false, false };
                last = k++;
                o[ty][tx] = v;
                any |= tx != x || ty != y;
            }
        }
    }
    if (!any) return;
    if (nh == LEN(hist)) memmove(hist, hist + 1, sizeof(hist) - sizeof(*hist)), nh--;
    memcpy(hist[nh++], old, sizeof(old));
    memcpy(g, o, sizeof(g));
    memcpy(t_, n, sizeof(n));
    nt = k;
    moved = now_s();
    t_spawn();
    if (score > best) best_set("2048", best = score);
    t_save();
}

static color t_col(int v) {
    static const u32 C[] = { 0x7B8AA8, 0x8FA3C9, 0x5B9DF0, 0x3F7DE8, 0x6A5CF0, 0x8E4DF0, 0xB63FE0, 0xDB3FB0, 0xF0457E,
        0xF5663F, 0xF59E2A, 0xE8B923 };
    return RGB(C[CLAMP(v - 1, 0, 11)]);
}

static void frame_2048(struct ui *u, void *d) {
    (void)d;
    struct rect r = header(u, "2048", "");
    r = inset2(r, 20, 16);
    struct rect top = cut_top(&r, 48);
    box_num(u, cut_left(&top, 96), "Score", sfmt("%d", score));
    cut_left(&top, 8);
    box_num(u, cut_left(&top, 96), "Best", sfmt("%d", best));
    top = center(top, top.w, 34);
    if (button(u, cut_right(&top, 78), "New", B_PRIMARY)) {
        t_new();
        t_save();
    }
    cut_right(&top, 8);
    if (icon_button(u, cut_right(&top, 34), "undo", "Take back (Ctrl+Z)", nh ? 0 : B_OFF) ||
        (nh && ui_key(u, M_CTRL, 'Z'))) {
        nh--;
        for (int i = 0; i < 16; i++) g[i / 4][i % 4] = hist[nh][i];
        score = hist[nh][16];
        going_on = hist[nh][17];
        won = false;
        t_flush();
        t_save();
    }
    cut_top(&r, 14);
    struct rect cap = cut_bottom(&r, 22);
    text_in(
        u->c, cap, A_CENTER, F_REG, T.fs - 1, "Arrow keys, or pull with the mouse. Equal tiles become one.", T.faint);
    float s = MIN(r.w, r.h - 6);
    struct rect b = R(r.x + (r.w - s) / 2, r.y, s, s);
    round_fill(u->c, b, 14, T.field);
    float gap = s * 0.026f, k = (s - gap * 5) / 4;
    for (int i = 0; i < 16; i++)
        round_fill(u->c, R(b.x + gap + i % 4 * (k + gap), b.y + gap + i / 4 * (k + gap), k, k), 9,
            T.dark ? RGB(0x262A37) : RGB(0xD9DDE8));
    double e = P.anim ? u->t - moved : 9;
    float p = clampf(e / 0.1, 0, 1);
    p = 1 - (1 - p) * (1 - p);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < nt; i++) {
            struct tile *t = &t_[i];
            if ((t->merged || t->born) != pass) continue;
            if (t->gone && p >= 1) continue;
            if (pass && p < 1) continue;
            float z = 1;
            if (pass) {
                float q = clampf((e - 0.1) / 0.13, 0, 1);
                z = t->born ? 0.4f + 0.6f * q : 1 + 0.14f * sinf(q * 3.1416f);
            }
            float x = b.x + gap + (t->fx + (t->x - t->fx) * p) * (k + gap),
                  y = b.y + gap + (t->fy + (t->y - t->fy) * p) * (k + gap);
            struct rect q = center(R(x, y, k, k), k * z, k * z);
            round_grad(u->c, q, 9, mix(t_col(t->v), 0xFFFFFFFF, 0.12f), t_col(t->v));
            int n = 1 << t->v;
            text_in(u->c, q, A_CENTER, F_BOLD,
                k * z *
                    (n < 100            ? 0.42f
                            : n < 1000  ? 0.36f
                            : n < 10000 ? 0.29f
                                        : 0.23f),
                sfmt("%d", n), 0xFFFFFFFF);
        }
    if (e < 0.25) ui_wake(u, 0.01);
    int h = ui_hit(u, ui_id(u, "board", 0, 0), b);
    static bool swiped;
    if (h & H_PRESS) swiped = false;
    int dx = 0, dy = 0;
    if (h & H_DOWN && !swiped) {
        float mx = u->mx - u->press_x, my = u->my - u->press_y;
        if (MAX(fabsf(mx), fabsf(my)) > 34) {
            swiped = true;
            if (fabsf(mx) > fabsf(my)) dx = mx > 0 ? 1 : -1;
            else dy = my > 0 ? 1 : -1;
        }
    }
    if (ui_key(u, 0, KEY_LEFT) || ui_key(u, 0, 'A')) dx = -1;
    else if (ui_key(u, 0, KEY_RIGHT) || ui_key(u, 0, 'D')) dx = 1;
    else if (ui_key(u, 0, KEY_UP) || ui_key(u, 0, 'W')) dy = -1;
    else if (ui_key(u, 0, KEY_DOWN) || ui_key(u, 0, 'S')) dy = 1;
    int w;
    if (won && !going_on) {
        if (e > 0.3) {
            if (over_panel(u, b, "2048!", "You did it.", "Go on", "New game", &w)) {
                if (w == 1) {
                    going_on = true;
                    won = false;
                } else {
                    t_new();
                }
                t_save();
            }
        } else ui_wake(u, 0.05);
    } else if (t_stuck()) {
        if (e > 0.5) {
            if (over_panel(u, b, "No move left", sfmt("%d points", score), "Try again", nh ? "Take back" : NULL, &w)) {
                if (w == 1) t_new();
                else {
                    nh--;
                    for (int i = 0; i < 16; i++) g[i / 4][i % 4] = hist[nh][i];
                    score = hist[nh][16];
                    t_flush();
                }
                t_save();
            }
        } else ui_wake(u, 0.05);
    } else if (dx || dy) {
        t_move(dx, dy);
        ui_wake(u, 0.001);
    }
}

int app_g2048(int argc, char **argv) {
    (void)argc;
    (void)argv;
    prefs_load();
    seed();
    best = best_get("2048");
    if (!t_load() || t_stuck()) t_new();
    win = win_open("2048", "g2048", 440, 570, 0, frame_2048, NULL);
    return app_run();
}

// ---- Mines --------------------------------------------------------------------------------------
// state: 0 waiting for the first click, 1 running, 2 won, 3 lost
enum { M_OPEN = 1, M_FLAG = 2, M_MINE = 4 };
static u8 f_[16][30];
static int mw = 9, mh = 9, mines = 10, level, left_, state;
static double m_t0, m_time, m_end;
static int m_best;
static int cx = -1, cy, hitx, hity;

static const struct {
    const char *name, *key;
    int w, h, n;
} LV[] = { { "Easy", "mines-easy", 9, 9, 10 }, { "Medium", "mines-medium", 16, 16, 40 },
    { "Hard", "mines-hard", 30, 16, 99 } };

static int around(int x, int y, int what) {
    int n = 0;
    for (int j = MAX(0, y - 1); j <= MIN(mh - 1, y + 1); j++)
        for (int i = MAX(0, x - 1); i <= MIN(mw - 1, x + 1); i++) n += (i != x || j != y) && f_[j][i] & what;
    return n;
}

static void m_new(int l) {
    level = l;
    mw = LV[l].w;
    mh = LV[l].h;
    mines = LV[l].n;
    memset(f_, 0, sizeof(f_));
    state = 0;
    left_ = mw * mh - mines;
    cx = -1;
    m_time = 0;
    m_best = best_get(LV[l].key);
}

static void m_end_(int s) {
    state = s;
    m_time = now_s() - m_t0;
    m_end = now_s();
    if (s == 2) {
        int v = MAX(1, (int)(m_time * 10));
        if (!m_best || v < m_best) best_set(LV[level].key, m_best = v);
    }
}

static void m_open(int x, int y) {
    if (state > 1 || f_[y][x] & (M_OPEN | M_FLAG)) return;
    if (!state) {
        int n = 0;
        while (n < mines) {
            int i = random() % mw, j = random() % mh;
            if (f_[j][i] & M_MINE || (abs(i - x) < 2 && abs(j - y) < 2)) continue;
            f_[j][i] |= M_MINE;
            n++;
        }
        state = 1;
        m_t0 = now_s();
    }
    if (f_[y][x] & M_MINE) {
        f_[y][x] |= M_OPEN;
        hitx = x;
        hity = y;
        m_end_(3);
        return;
    }
    static short st[16 * 30 * 9][2];
    int n = 0;
    st[n][0] = x;
    st[n++][1] = y;
    while (n) {
        int i = st[--n][0], j = st[n][1];
        if (f_[j][i] & (M_OPEN | M_FLAG)) continue;
        f_[j][i] |= M_OPEN;
        left_--;
        if (!around(i, j, M_MINE))
            for (int b = MAX(0, j - 1); b <= MIN(mh - 1, j + 1); b++)
                for (int a = MAX(0, i - 1); a <= MIN(mw - 1, i + 1); a++)
                    if (!(f_[b][a] & (M_OPEN | M_FLAG)) && n < LEN(st)) {
                        st[n][0] = a;
                        st[n++][1] = b;
                    }
    }
    if (!left_) m_end_(2);
}

static void m_chord(int x, int y) {
    if (state != 1 || !(f_[y][x] & M_OPEN) || around(x, y, M_FLAG) != around(x, y, M_MINE)) return;
    for (int j = MAX(0, y - 1); j <= MIN(mh - 1, y + 1); j++)
        for (int i = MAX(0, x - 1); i <= MIN(mw - 1, x + 1); i++) m_open(i, j);
}

static void m_flag(int x, int y) {
    if (state < 2 && !(f_[y][x] & M_OPEN)) f_[y][x] ^= M_FLAG;
}

static void mine_pic(struct ui *u, struct rect r) {
    float x = r.x + r.w / 2, y = r.y + r.h / 2, k = r.w * 0.24f;
    for (int i = 0; i < 4; i++) {
        float a = i * 0.7854f, c = cosf(a) * k * 1.5f, s = sinf(a) * k * 1.5f;
        line(u->c, x - c, y - s, x + c, y + s, 1.8f, T.dark ? 0xFFE6E8F0 : 0xFF20242E);
    }
    disc(u->c, x, y, k, T.dark ? 0xFFE6E8F0 : 0xFF20242E);
    disc(u->c, x - k * 0.3f, y - k * 0.3f, k * 0.25f, T.dark ? 0xFF9AA0B2 : 0xFFFFFFFF);
}

static void frame_mines(struct ui *u, void *d) {
    (void)d;
    struct rect bar, r = header_bar(u, 46, &bar);
    int nf = 0;
    for (int y = 0; y < mh; y++)
        for (int x = 0; x < mw; x++) nf += (f_[y][x] & M_FLAG) != 0;
    double t = state == 1 ? u->t - m_t0 : m_time;
    struct rect q = center(bar, MIN(bar.w, 400), 30);
    int l = level;
    if (segmented(u, cut_left(&q, 190), "Easy|Medium|Hard", &l) && l != level) {
        m_new(l);
        best_set("mines-level", l);
    }
    cut_left(&q, 12);
    icon(u->c, "flag", R(q.x, q.y + 7, 16, 16), T.bad);
    text_in(u->c, R(q.x + 20, q.y, 34, 30), A_LEFT, F_MED, T.fs + 1, sfmt("%d", mines - nf), T.text);
    icon(u->c, "clock", R(q.x + 58, q.y + 7, 16, 16), T.dim);
    text_in(u->c, R(q.x + 78, q.y, 44, 30), A_LEFT, F_MED, T.fs + 1, sfmt("%d", (int)t), T.text);
    if (icon_button(u, R(q.x + q.w - 32, q.y, 30, 30), "restart", "New game (N)", 0) || ui_key(u, 0, 'N') ||
        ui_key(u, 0, KEY_F2))
        m_new(level);
    struct rect cap = cut_bottom(&r, 28);
    text_in(u->c, cap, A_CENTER, F_REG, T.fs - 1,
        m_best ? sfmt("Best time: %.1f s", m_best / 10.0)
               : "Click opens, right-click sets a flag, a click on a number opens around it.",
        T.faint);
    r = inset2(r, 14, 10);
    float k = floorf(MIN(r.w / mw, r.h / mh) * u->c->s) / u->c->s;
    struct rect o = center(r, k * mw, k * mh);
    int h = ui_hit(u, ui_id(u, "field", 0, 0), o), mx = (int)((u->mx - o.x) / k), my = (int)((u->my - o.y) / k);
    bool in = h & (H_HOVER | H_DOWN) && inside(o, u->mx, u->my) && mx >= 0 && my >= 0 && mx < mw && my < mh;
    for (int y = 0; y < mh; y++)
        for (int x = 0; x < mw; x++) {
            struct rect c = inset(R(o.x + x * k, o.y + y * k, k, k), k * 0.035f + 0.4f);
            u8 f = f_[y][x];
            bool open = f & M_OPEN, show = state == 3 && f & M_MINE && !(f & M_FLAG),
                 hov = in && mx == x && my == y && state < 2;
            float rad = k * 0.16f;
            if (open || show) round_fill(u->c, c, rad, state == 3 && x == hitx && y == hity ? T.bad : T.field);
            else {
                color a = T.dark ? RGB(0x39405A) : RGB(0xC2CBE4);
                if (hov) a = mix(a, T.accent, h & H_DOWN ? 0.5f : 0.25f);
                round_grad(u->c, c, rad, mix(a, 0xFFFFFFFF, 0.1f), a);
            }
            if (state == 2 && f & M_MINE) round_fill(u->c, c, rad, alpha(T.good, 0.35f));
            if (show) mine_pic(u, c);
            else if (open) {
                int n = around(x, y, M_MINE);
                static const u32 NC[] = { 0, 0x4C8DF6, 0x2FA36B, 0xEF5350, 0x8E5BF0, 0xD07A1C, 0x18A5B5, 0xC2418A,
                    0x808898 };
                if (n && !(f & M_MINE)) text_in(u->c, c, A_CENTER, F_BOLD, k * 0.52f, sfmt("%d", n), RGB(NC[n]));
            } else if (f & M_FLAG || (state == 2 && f & M_MINE)) {
                icon(u->c, "flag", center(c, k * 0.55f, k * 0.55f), T.bad);
                if (state == 3 && !(f & M_MINE)) line(u->c, c.x + 4, c.y + 4, c.x + c.w - 4, c.y + c.h - 4, 2, T.text);
            }
            if (x == cx && y == cy) round_line(u->c, c, rad, 2, T.accent);
        }
    if (in) {
        if (h & H_CLICK) {
            cx = -1;
            if (f_[my][mx] & M_OPEN) m_chord(mx, my);
            else m_open(mx, my);
        } else if (h & H_RCLICK) {
            cx = -1;
            m_flag(mx, my);
        }
    }
    int dx = ui_key(u, 0, KEY_RIGHT) - ui_key(u, 0, KEY_LEFT), dy = ui_key(u, 0, KEY_DOWN) - ui_key(u, 0, KEY_UP);
    if (dx || dy) {
        if (cx < 0) cx = mw / 2, cy = mh / 2;
        else {
            cx = CLAMP(cx + dx, 0, mw - 1);
            cy = CLAMP(cy + dy, 0, mh - 1);
        }
    }
    if (cx >= 0 && state < 2) {
        if (ui_key(u, 0, 'F')) m_flag(cx, cy);
        if (ui_key(u, 0, ' ') || ui_key(u, 0, KEY_ENTER)) {
            if (f_[cy][cx] & M_OPEN) m_chord(cx, cy);
            else m_open(cx, cy);
        }
    }
    if (state > 1) {
        int w;
        if (u->t - m_end > 0.9) {
            if (over_panel(u, o, state == 2 ? "Well done" : "Boom",
                    state == 2 ? sfmt("%s, %.1f seconds", LV[level].name, m_time) : "That was a mine.", "Play again",
                    NULL, &w))
                m_new(level);
        } else ui_wake(u, 0.05);
    } else if (state == 1) ui_wake(u, 1);
}

int app_mines(int argc, char **argv) {
    (void)argc;
    (void)argv;
    prefs_load();
    seed();
    m_new(CLAMP(best_get("mines-level"), 0, 2));
    win = win_open("Mines", "mines", level == 2 ? 900 : 540, 600, 0, frame_mines, NULL);
    return app_run();
}

// ---- Snake --------------------------------------------------------------------------------------
// state: 0 ready, 1 runs, 2 pause, 3 over
enum { SW = 24, SH = 16 };

static struct {
    i8 x, y;
} sn[SW * SH + 1];

static int sl, sdx, sdy, sq[3][2], nsq, fx, fy, s_score, s_best, s_state, tailx, taily;
static double s_next, s_dead;
static int walls = 1;
static double s_step(void) { return MAX(0.065, 0.15 - sl * 0.0016); }

static void s_food(void) {
    for (int tries = 0; tries < 9999; tries++) {
        fx = random() % SW;
        fy = random() % SH;
        bool ok = true;
        for (int i = 0; i < sl; i++) ok &= sn[i].x != fx || sn[i].y != fy;
        if (ok) return;
    }
}

static void s_new(void) {
    sl = 4;
    for (int i = 0; i < sl; i++) {
        sn[i].x = SW / 2 - i;
        sn[i].y = SH / 2;
    }
    tailx = sn[3].x;
    taily = sn[3].y;
    sdx = 1;
    sdy = nsq = s_score = s_state = 0;
    s_food();
}

static void s_turn(int dx, int dy) {
    int lx = nsq ? sq[nsq - 1][0] : sdx, ly = nsq ? sq[nsq - 1][1] : sdy;
    if (s_state == 0) {
        s_state = 1;
        s_next = now_s() + s_step();
    }
    if (s_state != 1 || (dx == lx && dy == ly) || (dx == -lx && dy == -ly) || nsq == 3) return;
    sq[nsq][0] = dx;
    sq[nsq++][1] = dy;
}

static void s_tick(void) {
    if (nsq) {
        sdx = sq[0][0];
        sdy = sq[0][1];
        memmove(sq, sq + 1, sizeof(sq) - sizeof(*sq));
        nsq--;
    }
    int x = sn[0].x + sdx, y = sn[0].y + sdy;
    bool dead = false;
    if (walls) dead = x < 0 || y < 0 || x >= SW || y >= SH;
    else x = (x + SW) % SW, y = (y + SH) % SH;
    bool eat = x == fx && y == fy;
    for (int i = 0; i < sl - !eat; i++) dead |= sn[i].x == x && sn[i].y == y;
    if (dead) {
        s_state = 3;
        s_dead = now_s();
        play_sound("error");
        if (s_score > s_best) best_set("snake", s_best = s_score);
        return;
    }
    tailx = sn[sl - 1].x;
    taily = sn[sl - 1].y;
    if (eat && sl < SW * SH) sl++;
    memmove(sn + 1, sn, (sl - 1) * sizeof(*sn));
    sn[0].x = x;
    sn[0].y = y;
    if (eat) {
        s_score += 10;
        s_food();
    }
}

static void frame_snake(struct ui *u, void *d) {
    (void)d;
    struct rect bar, r = header_bar(u, 46, &bar), q = center(bar, MIN(bar.w, 380), 30);
    text_in(u->c, cut_left(&q, 100), A_LEFT, F_MED, T.fs + 1, sfmt("Score %d", s_score), T.text);
    text_in(u->c, cut_left(&q, 90), A_LEFT, F_REG, T.fs, sfmt("Best %d", MAX(s_best, s_score)), T.dim);
    if (checkbox(u, cut_left(&q, 100), "Walls", &walls)) best_set("snake-open", !walls);
    if (icon_button(u, cut_right(&q, 32), "restart", "New game (N)", 0) || ui_key(u, 0, 'N')) s_new();
    if (icon_button(u, cut_right(&q, 32), s_state == 1 ? "pause" : "play", "Pause (Space)",
            s_state == 1 || s_state == 2 ? 0 : B_OFF) ||
        (s_state < 3 && ui_key(u, 0, ' '))) {
        if (s_state == 0) s_turn(1, 0);
        else {
            s_state = 3 - s_state;
            s_next = now_s() + s_step();
        }
    }
    if (ui_key(u, 0, KEY_LEFT) || ui_key(u, 0, 'A')) s_turn(-1, 0);
    if (ui_key(u, 0, KEY_RIGHT) || ui_key(u, 0, 'D')) s_turn(1, 0);
    if (ui_key(u, 0, KEY_UP) || ui_key(u, 0, 'W')) s_turn(0, -1);
    if (ui_key(u, 0, KEY_DOWN) || ui_key(u, 0, 'S')) s_turn(0, 1);
    if (s_state == 1 && !(u->state & 1) && !headless) s_state = 2;
    double now = u->t;
    for (int i = 0; i < 4 && s_state == 1 && now >= s_next; i++) {
        s_tick();
        s_next += s_step();
    }
    if (now > s_next + 1) s_next = now;
    r = inset2(r, 14, 12);
    float k = floorf(MIN(r.w / SW, r.h / SH) * u->c->s) / u->c->s;
    struct rect o = center(r, k * SW, k * SH);
    round_fill(u->c, inset(o, -4), 12, T.field);
    if (walls) round_line(u->c, inset(o, -4), 12, 2, alpha(T.accent, 0.6f));
    for (int y = 0; y < SH; y++)
        for (int x = y & 1; x < SW; x += 2) fill(u->c, R(o.x + x * k, o.y + y * k, k, k), alpha(T.text, 0.025f));
    float z = 1 + 0.08f * sinf(u->t * 5);
    disc(u->c, o.x + (fx + 0.5f) * k, o.y + (fy + 0.52f) * k, k * 0.36f * z, RGB(0xF0454F));
    disc(u->c, o.x + (fx + 0.38f) * k, o.y + (fy + 0.4f) * k, k * 0.1f, 0xB0FFFFFF);
    round_fill(u->c, R(o.x + (fx + 0.5f) * k, o.y + (fy + 0.02f) * k, k * 0.26f, k * 0.15f), k * 0.07f, RGB(0x3FAE5A));
    float p = s_state == 1 && P.anim ? clampf(1 - (s_next - now) / s_step(), 0, 1) : 1;
    for (int pass = 0; pass < 2; pass++)
        for (int i = sl - 1; i >= 0; i--) {
            float ax = i + 1 < sl ? sn[i + 1].x : tailx, ay = i + 1 < sl ? sn[i + 1].y : taily, bx = sn[i].x,
                  by = sn[i].y;
            bool jump = fabsf(ax - bx) + fabsf(ay - by) > 1.5f;
            float x = jump ? bx : ax + (bx - ax) * p, y = jump ? by : ay + (by - ay) * p,
                  w = k * (0.43f - 0.13f * i / MAX(sl, 12));
            color c = mix(RGB(0x35C46B), RGB(0x1C8FA8), (float)i / MAX(sl, 14));
            if (s_state == 3) c = mix(c, 0xFF808080, 0.6f);
            x = o.x + (x + 0.5f) * k;
            y = o.y + (y + 0.5f) * k;
            if (!pass) {
                disc(u->c, x, y, w, c);
                if (i && !jump) {
                    float qx = sn[i - 1].x, qy = sn[i - 1].y, rx = sn[i].x, ry = sn[i].y;
                    if (fabsf(qx - rx) + fabsf(qy - ry) < 1.5f) {
                        float hx = rx + (qx - rx) * p, hy = ry + (qy - ry) * p;
                        line(u->c, x, y, o.x + (rx + 0.5f) * k, o.y + (ry + 0.5f) * k, w * 2, c);
                        line(u->c, o.x + (rx + 0.5f) * k, o.y + (ry + 0.5f) * k, o.x + (hx + 0.5f) * k,
                            o.y + (hy + 0.5f) * k, w * 2, c);
                    }
                }
            } else if (!i) {
                disc(u->c, x, y, k * 0.46f, c);
                for (int e = -1; e < 2; e += 2) {
                    float ex = x + sdx * k * 0.12f - sdy * e * k * 0.18f,
                          ey = y + sdy * k * 0.12f + sdx * e * k * 0.18f;
                    disc(u->c, ex, ey, k * 0.12f, 0xFFFFFFFF);
                    disc(u->c, ex + sdx * k * 0.04f, ey + sdy * k * 0.04f, k * 0.06f, 0xFF10131A);
                }
            }
        }
    int w;
    if (s_state == 0 || s_state == 2) {
        struct rect c = center(o, 300, 40);
        round_fill(u->c, c, 20, alpha(T.dark ? 0xFF0E1016 : 0xFFFFFFFF, 0.8f));
        text_in(u->c, c, A_CENTER, F_MED, T.fs + 1, s_state ? "Pause. Space goes on." : "Press an arrow key to start",
            T.text);
    }
    if (s_state == 3) {
        if (now - s_dead > 0.6) {
            if (over_panel(u, inset(o, -4), "The end",
                    sfmt("%d points%s", s_score, s_score && s_score == s_best ? ", your best so far" : ""),
                    "Play again", NULL, &w))
                s_new();
        } else ui_wake(u, 0.05);
    }
    if (s_state == 1) ui_wake(u, P.anim ? 0.012 : MAX(0.005, s_next - now));
    else if (s_state == 0) ui_wake(u, 0.05);
}

int app_snake(int argc, char **argv) {
    (void)argc;
    (void)argv;
    prefs_load();
    seed();
    s_best = best_get("snake");
    walls = !best_get("snake-open");
    s_new();
    win = win_open("Snake", "snake", 780, 590, 0, frame_snake, NULL);
    return app_run();
}
