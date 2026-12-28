// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Wellbeing, the playful part: breathing, memory games and quotes.
#include "blip.h"
#include "well.h"

void tone(float freq, float secs, float vol) {
    if (W.sound) blip(W_SINE, freq, freq, secs * 1.3f, vol * 0.8f);
}

void breath_sound(bool on, float level) { blip_sea(on && W.sound ? level : 0); }

// ---- breathing ----------------------------------------------------------------------------------
static const struct {
    const char *name, *about;
    int in, hold, out, rest;
} BREATH[] = { { "Even", "calm and awake", 5, 0, 5, 0 }, { "Square", "against nerves", 4, 4, 4, 4 },
    { "4 – 7 – 8", "to wind down", 4, 7, 8, 0 }, { "Long out", "to fall asleep", 4, 0, 8, 0 },
    { "Triangle", "to concentrate", 5, 5, 5, 0 }, { "Fresh", "to wake up", 6, 0, 2, 0 } };
static double br_from, br_done;

static void breathe_stop(void) {
    br_from = 0;
    breath_sound(false, 0);
}

void page_breathe(struct ui *u, struct rect r) {
    static double t0;
    struct scenery s = { .sky = SKY_QUIET, .chords = 0.8f, .plain = true };
    if (!W.still && u->state & 1) t0 += 0.03;
    scenery_draw(u->c, r, &s, t0);
    int in = BREATH[W.breath].in, hold = BREATH[W.breath].hold, out = BREATH[W.breath].out,
        rest = BREATH[W.breath].rest, all = in + hold + out + rest;
    double t = br_from ? u->t - br_from - 3 : 0;
    float size = 0.32f, left = 0;
    const char *say_ = "Ready?";
    if (br_from && t < 0) say_ = "Get comfortable", left = -t;
    else if (br_from) {
        float k = fmod(t, all);
        static int phase = -1;
        int p = k < in ? 0 : k < in + hold ? 1 : k < in + hold + out ? 2 : 3;
        size = p == 0 ? lerpf(0.32f, 1, smooth(k / in))
            : p == 1  ? 1
            : p == 2  ? lerpf(1, 0.32f, smooth((k - in - hold) / out))
                      : 0.32f;
        say_ = p == 0 ? "Breathe in" : p == 2 ? "Breathe out" : "Hold";
        left = (p == 0 ? in : p == 1 ? in + hold : p == 2 ? in + hold + out : all) - k;
        if (p != phase) tone(p == 0 ? 392 : p == 2 ? 294 : 349, 0.9f, 0.1f);
        phase = p;
        breath_sound(true, 0.12f + 0.5f * (size - 0.32f) / 0.68f);
        if (t >= W.breaths * 60) {
            breathe_stop();
            br_done = u->t;
            tone(523, 1.6f, 0.2f), tone(784, 2, 0.16f);
        }
    }
    if (br_from) ui_wake(u, 0.033);
    else if (!W.still && u->state & 1) ui_wake(u, 0.06);
    float x = r.x + r.w / 2, y = r.y + (r.h - 126) / 2, q = MIN(r.w * 0.24f, (r.h - 160) * 0.3f);
    float turn = (float)fmod(t0 * 0.12, 6.2831853);
    static const color PET[] = { 0xFF7CF0C8, 0xFF8FA8FF, 0xFFB98CF0, 0xFF7FD4F5 };
    for (int layer = 0; layer < 2; layer++)
        for (int i = 0; i < 8; i++) {
            float a = turn * (layer ? -1 : 1) + i * 0.7854f + layer * 0.39f, d = q * size * (layer ? 0.5f : 0.82f);
            disc(u->c, x + cosf(a) * d, y + sinf(a) * d, q * size * (layer ? 0.52f : 0.6f),
                alpha(PET[(i + layer) & 3], layer ? 0.2f : 0.16f));
        }
    disc(u->c, x, y, q * 0.4f, 0x33FFFFFF);
    if (br_from && t >= 0) {
        ring(u->c, x, y, q * 1.6f, 3, 0x22FFFFFF);
        arc(u->c, x, y, q * 1.6f, -1.5708f, -1.5708f + 6.2831853f * (float)(t / (W.breaths * 60)), 3, 0xCCFFFFFF);
    }
    if (br_from) {
        text_in(u->c, R(x - 160, y - 17, 320, 36), A_CENTER, F_BOLD, 24, say_, 0xFFFFFFFF);
        text_in(u->c, R(x - 60, y + 16, 120, 24), A_CENTER, F_REG, 15, sfmt("%d", (int)ceilf(left)), 0xCCFFFFFF);
    } else {
        struct rect b = R(x - 34, y - 34, 68, 68);
        NOTE("button\tStart");
        int h = ui_hit(u, 9100, b);
        disc(u->c, x, y, h & H_HOVER ? 34 : 31, 0xF0FFFFFF);
        icon(u->c, "play", center(b, 26, 26), 0xFF35346A);
        if (h & H_CLICK || ui_key(u, 0, ' ')) br_from = u->t;
        text_in(u->c, R(r.x, r.y + 26, r.w, 34), A_CENTER, F_BOLD, 22,
            br_done && u->t - br_done < 60 ? "Well done. How do you feel now?" : "Breathe with the flower", 0xFFFFFFFF);
        text_in(u->c, R(r.x, r.y + 58, r.w, 22), A_CENTER, F_REG, T.fs,
            "It opens while you breathe in, and closes while you breathe out.", 0xCCFFFFFF);
    }
    struct rect f = R(r.x, r.y + r.h - 112, r.w, 112);
    if (br_from) {
        if (button(u, R(x - 60, f.y + 46, 120, 34), "stop|Stop", 0) || ui_key(u, 0, KEY_ESC) || ui_key(u, 0, ' '))
            breathe_stop();
        return;
    }
    float w = MIN((r.w - 40) / LEN(BREATH), 138), x0 = r.x + (r.w - w * LEN(BREATH)) / 2;
    for (int i = 0; i < LEN(BREATH); i++) {
        struct rect b = R(x0 + i * w + 4, f.y, w - 8, 56);
        NOTE("breath\t%s", BREATH[i].name);
        int h = ui_hit(u, 9110 + i, b);
        round_fill(u->c, b, T.rad_s, W.breath == i ? 0x66FFFFFF : h & H_HOVER ? 0x44FFFFFF : 0x26FFFFFF);
        text_in(u->c, R(b.x + 4, b.y + 9, b.w - 8, 20), A_CENTER, F_MED, T.fs, BREATH[i].name, 0xFFFFFFFF);
        text_in(u->c, R(b.x + 4, b.y + 29, b.w - 8, 18), A_CENTER, F_REG, T.fs - 2, BREATH[i].about, 0xCCFFFFFF);
        if (h & H_CLICK) W.breath = i, W.changed = true;
    }
    static const int M[] = { 1, 3, 5, 10 };
    for (int i = 0; i < 4; i++) {
        struct rect b = R(x - 4 * 41 + i * 82 + 3, f.y + 66, 76, 30);
        NOTE("minutes\t%d", M[i]);
        int h = ui_hit(u, 9130 + i, b);
        round_fill(u->c, b, 15, W.breaths == M[i] ? 0x66FFFFFF : h & H_HOVER ? 0x44FFFFFF : 0x26FFFFFF);
        text_in(u->c, b, A_CENTER, F_MED, T.fs - 0.5f, sfmt("%d min", M[i]), 0xFFFFFFFF);
        if (h & H_CLICK) W.breaths = M[i], W.changed = true;
    }
}

// ---- memory games -------------------------------------------------------------------------------
enum { PAIRS, PADS, NUMBER, TILES, WORDS, SHADE, REACT, SUMS, NGAMES };
static const struct {
    const char *icon, *name, *about, *unit;
    int col, best;
    bool low;  // fewer are better
} GAME[] = { { "cards", "Pairs", "Find the pictures that belong together", "turns", 4, G_PAIRS, true },
    { "music", "Follow me", "Play the tones that you have heard", "tones", 1, G_PADS, false },
    { "list-number", "Long numbers", "Look at a number, then type it", "digits", 0, G_NUMBER, false },
    { "grid", "Bright tiles", "Which tiles did light up?", "tiles", 5, G_TILES, false },
    { "text", "Word list", "Twelve words. Which of them were there?", "of 12", 3, G_WORDS, false },
    { "eye", "Odd one out", "One colour is a little different", "found", 6, G_SHADE, false },
    { "zap", "Reaction", "As soon as it turns green", "ms", 2, G_REACT, true },
    { "calculator", "Sums", "One minute of mental arithmetic", "right", 7, G_SUMS, false } };

static int game = -1;
static struct {
    int st, level, score, lives, n, size;
    double t, end;
    int v[64], a, b;
    bool on[64], off[64];
    char in[24], num[24];
    int first, second, record;
} G;

static int below(int n) { return n > 1 ? rand() % n : 0; }

static void shuffle(int *v, int n) {
    for (int i = n - 1; i > 0; i--) {
        int j = below(i + 1), t = v[i];
        v[i] = v[j], v[j] = t;
    }
}

static bool best(int k, int v, bool low) {  // true for a new record
    if (v <= 0 || (W.best[k] && (low ? v >= W.best[k] : v <= W.best[k]))) return false;
    W.best[k] = v;
    W.changed = true;
    return true;
}

static void pairs_new(int size) {
    G.size = size;
    G.n = size == 0 ? 12 : size == 1 ? 20 : 30;
    for (int i = 0; i < G.n; i++) G.v[i] = i / 2, G.on[i] = G.off[i] = false;
    shuffle(G.v, G.n);
    G.first = G.second = -1;
    G.score = 0;
    G.record = 0;
    G.st = 1;
    G.t = now_s();
}

static void begin(int g) {
    int size = G.size;
    game = g;
    memset(&G, 0, sizeof(G));
    G.first = G.second = -1;
    G.t = now_s();
    G.lives = 3;
    if (g == PAIRS) pairs_new(size);
}

static const char *const PICT[] = { "sun", "moon", "star-fill", "heart", "leaf", "bird", "flame", "droplet", "cloud",
    "cup", "bell", "key", "gift", "umbrella", "rocket" };

static void result(struct ui *u, struct rect r, const char *title, const char *text) {
    struct rect c = center(r, 380, 190);
    text_in(u->c, cut_top(&c, 40), A_CENTER, F_BOLD, 24, title, G.record ? T.good : T.text);
    text_wrap(u->c, cut_top(&c, 60), A_CENTER, F_REG, T.fs + 1,
        G.record ? sfmt("%s That is a new record!", text) : text, T.dim);
    if (button(u, center(cut_top(&c, 44), 150, 38), "refresh|Once more", B_PRIMARY) || ui_key(u, 0, KEY_ENTER))
        begin(game), u->again = true;
}

static void g_pairs(struct ui *u, struct rect r) {
    int cols = G.size == 0 ? 4 : G.size == 1 ? 5 : 6, rows = G.n / cols, left = 0;
    float s = MIN((r.w - 40) / cols, (r.h - 20) / rows);
    s = MIN(s, 120);
    struct rect a = center(r, s * cols, s * rows);
    if (G.second >= 0 && u->t - G.t > 0.75) G.on[G.first] = G.on[G.second] = false, G.first = G.second = -1;
    for (int i = 0; i < G.n; i++) {
        struct rect b = inset(R(a.x + i % cols * s, a.y + i / cols * s, s, s), 5);
        float k = ui_anim(u, 9200 + i, G.on[i] || G.off[i] ? 1 : 0, 11), w = fabsf(cosf(k * 3.14159f));
        NOTE("card\t%s", PICT[G.v[i]]);
        int h = ui_hit(u, 9240 + i, b);
        bool open = k > 0.5f;
        struct rect d = R(b.x + b.w * (1 - w) / 2, b.y, MAX(b.w * w, 2), b.h);
        color c = WCOL[G.v[i] % 7];
        round_grad(u->c, d, MIN(12, d.w / 2),
            open ? mix(T.card, c, G.off[i] ? 0.14f : 0.3f) : mix(T.accent, 0xFFFFFFFF, h & H_HOVER ? 0.18f : 0.06f),
            open ? mix(T.card, c, G.off[i] ? 0.1f : 0.2f) : mix(T.accent, 0xFF000000, 0.25f));
        if (open && w > 0.3f)
            icon(u->c, PICT[G.v[i]], center(b, s * 0.42f * w, s * 0.42f), G.off[i] ? alpha(c, 0.55f) : c);
        else if (!open && w > 0.3f) icon(u->c, "sparkle", center(b, s * 0.26f * w, s * 0.26f), 0x66FFFFFF);
        if (!G.off[i]) left++;
        if (h & H_CLICK && !G.on[i] && !G.off[i] && G.second < 0) {
            G.on[i] = true;
            tone(440 + 40 * (G.v[i] % 8), 0.14f, 0.14f);
            if (G.first < 0) G.first = i;
            else {
                G.score++;
                if (G.v[G.first] == G.v[i]) {
                    G.off[G.first] = G.off[i] = true;
                    G.first = -1;
                    tone(784, 0.3f, 0.16f);
                    if (left <= 2) {
                        int m = 0;
                        for (int j = 0; j < G.n; j++) m += !G.off[j];
                        if (!m) G.st = 2, G.record = best(G_PAIRS + G.size, G.score, true), G.t = u->t;
                    }
                } else G.second = i, G.t = u->t;
            }
        }
    }
    if (G.second >= 0) ui_wake(u, 0.1);
    if (G.st == 2) {
        if (u->t - G.t > 0.9) G.st = 3;
        ui_wake(u, 0.2);
    }
}

static void g_pads(struct ui *u, struct rect r) {  // st 0 plays, 1 waits for the user, 2 over
    static const float HZ[] = { 329.6f, 392, 493.9f, 587.3f };
    static const color COL[] = { 0xFF2FA36B, 0xFFE5726B, 0xFF5B8DEF, 0xFFE9A23B };
    static int lit = -1;
    static double lit_t;
    if (!G.n) {
        G.v[G.n++] = below(4);
        G.t = u->t + 0.8;
        G.a = 0;
        G.st = 0;
    }
    float step = MAX(0.32f, 0.62f - 0.02f * G.n);
    if (G.st == 0) {
        if (u->t >= G.t && G.a < G.n) {
            lit = G.v[G.a++];
            lit_t = u->t;
            G.t = u->t + step;
            tone(HZ[lit], step, 0.3f);
        } else if (G.a == G.n && u->t >= G.t) G.st = 1, G.a = 0;
        ui_wake(u, 0.03);
    }
    if (lit >= 0 && u->t - lit_t > step * 0.7f) lit = -1;
    float s = MIN(r.w - 60, r.h - 70) / 2;
    s = MIN(s, 190);
    struct rect a = center(R(r.x, r.y, r.w, r.h - 40), 2 * s, 2 * s);
    for (int i = 0; i < 4; i++) {
        struct rect b = inset(R(a.x + i % 2 * s, a.y + i / 2 * s, s, s), 7);
        NOTE("pad\t%d", i + 1);
        int h = G.st == 1 ? ui_hit(u, 9300 + i, b) : 0;
        float k = ui_anim(u, 9310 + i, lit == i ? 1 : 0, 18);
        round_fill(u->c, b, 26, mix(mix(T.bg, COL[i], h & H_HOVER ? 0.62f : 0.5f), mix(COL[i], 0xFFFFFFFF, 0.35f), k));
        if (h & H_PRESS || (G.st == 1 && ui_key(u, 0, '1' + i))) {
            lit = i;
            lit_t = u->t;
            tone(HZ[i], 0.4f, 0.3f);
            if (G.v[G.a] != i) {
                G.st = 2;
                G.score = G.n - 1;
                G.record = best(G_PADS, G.score, false);
                tone(140, 0.5f, 0.35f);
            } else if (++G.a == G.n) {
                if (G.n < 64) G.v[G.n++] = below(4);
                G.st = 0;
                G.a = 0;
                G.t = u->t + 0.95;
            }
            ui_wake(u, 0.05);
        }
    }
    if (lit >= 0) ui_wake(u, 0.05);
    text_in(u->c, R(r.x, a.y + 2 * s + 8, r.w, 24), A_CENTER, F_MED, T.fs + 1,
        G.st == 0 ? "Listen and watch …" : sfmt("Your turn: %d of %d", G.a + 1, G.n), T.dim);
}

static void g_number(struct ui *u, struct rect r) {  // st 0 shows, 1 asks, 2 over, 3 right
    if (!G.n) {
        G.n = 3 + G.level;
        for (int i = 0; i < G.n && i < 20; i++) G.num[i] = '0' + (i ? below(10) : 1 + below(9));
        G.num[MIN(G.n, 20)] = 0;
        *G.in = 0;
        G.st = 0;
        G.t = u->t;
    }
    float show = 0.9f + 0.55f * G.n;
    struct rect c = center(r, 460, 220);
    if (G.st == 0) {
        text_in(u->c, R(c.x - 60, c.y + 30, c.w + 120, 70), A_CENTER, F_MONOBOLD, G.n > 14 ? 36 : 50, G.num, T.text);
        float left = 1 - (float)(u->t - G.t) / show;
        progress(u, R(c.x + 100, c.y + 130, c.w - 200, 6), clampf(left, 0, 1));
        if (left <= 0) G.st = 1;
        ui_wake(u, 0.04);
        return;
    }
    text_in(u->c, R(c.x, c.y + 6, c.w, 26), A_CENTER, F_MED, T.fs + 2, "What was the number?", T.text);
    if (textbox(u, R(c.x + 60, c.y + 46, c.w - 120, 56), G.in, sizeof(G.in), "",
            E_CENTER | E_LARGE | E_MONO | E_FOCUS) == 2 ||
        button(u, R(c.x + c.w / 2 - 60, c.y + 122, 120, 38), "Check", B_PRIMARY)) {
        if (!strcmp(G.in, G.num)) {
            tone(660, 0.12f, 0.2f), tone(880, 0.3f, 0.2f);
            G.score = G.n;
            G.level = MIN(G.level + 1, 17);
            G.n = 0;
            u->again = true;
        } else {
            tone(150, 0.4f, 0.3f);
            G.st = 2;
            G.record = best(G_NUMBER, G.score, false);
        }
    }
}

static void g_tiles(struct ui *u, struct rect r) {  // st 0 shows, 1 asks, 2 over, 3 pause after a level
    int size = 3 + G.level / 3, want = 3 + G.level;
    size = MIN(size, 7);
    if (!G.n) {
        G.n = MIN(want, size * size / 2 + 1);
        int v[64];
        for (int i = 0; i < size * size; i++) v[i] = i, G.on[i] = G.off[i] = false;
        shuffle(v, size * size);
        for (int i = 0; i < G.n; i++) G.on[v[i]] = true;
        G.st = 0;
        G.a = 0;
        G.t = u->t + 0.5;
    }
    float show = 1 + 0.16f * G.n;
    if (G.st == 0 && u->t > G.t + show) G.st = 1;
    if (G.st == 3 && u->t > G.t) G.level++, G.n = 0, u->again = true;
    if (G.st != 1) ui_wake(u, 0.05);
    float s = MIN(MIN(r.w - 40, r.h - 60) / size, 92);
    struct rect a = center(R(r.x, r.y, r.w, r.h - 36), s * size, s * size);
    for (int i = 0; i < size * size; i++) {
        struct rect b = inset(R(a.x + i % size * s, a.y + i / size * s, s, s), 4);
        NOTE("tile\t%d", G.on[i]);
        int h = G.st == 1 ? ui_hit(u, 9400 + i, b) : 0;
        bool lit = (G.st == 0 && u->t > G.t && G.on[i]) || (G.off[i] && G.on[i]);
        float k = ui_anim(u, 9470 + i, lit ? 1 : 0, 16);
        round_fill(u->c, b, 10,
            G.off[i] && !G.on[i] ? mix(T.card, T.bad, 0.5f) : mix(h & H_HOVER ? T.press : T.hover, WCOL[5], k));
        if (h & H_PRESS && !G.off[i]) {
            G.off[i] = true;
            if (G.on[i]) {
                tone(500 + 60 * G.a, 0.12f, 0.16f);
                if (++G.a == G.n) G.st = 3, G.t = u->t + 0.7, G.score = MAX(G.score, G.n), tone(900, 0.35f, 0.2f);
            } else {
                tone(150, 0.25f, 0.3f);
                if (!--G.lives) G.st = 2, G.record = best(G_TILES, G.score, false);
            }
        }
    }
    text_in(u->c, R(r.x, a.y + s * size + 8, r.w, 22), A_CENTER, F_MED, T.fs + 1,
        G.st == 0 ? "Look closely …" : sfmt("%d of %d found", G.a, G.n), T.dim);
}

static const char *const WORD[] = { "apple", "bridge", "candle", "desert", "engine", "forest", "garden", "hammer",
    "island", "jacket", "kettle", "ladder", "mirror", "needle", "ocean", "pencil", "quilt", "river", "saddle", "tunnel",
    "umbrella", "valley", "window", "yellow", "zebra", "anchor", "basket", "carpet", "dolphin", "eagle", "feather",
    "guitar", "harbour", "insect", "jungle", "kitchen", "lantern", "market", "napkin", "orange", "parrot", "rabbit",
    "shadow", "thunder", "violin", "whistle", "acorn", "blanket", "compass", "dragon", "elbow", "flute", "glove",
    "honey", "igloo", "jewel", "koala", "lemon", "magnet", "nest", "oyster", "pillow", "rocket", "spoon", "tiger",
    "vase", "wagon", "castle", "button", "cloud", "drum", "envelope", "fountain" };

static void g_words(struct ui *u, struct rect r) {  // st 0 shows, 1 asks, 2 over
    if (!G.n) {
        int v[LEN(WORD)];
        for (int i = 0; i < LEN(WORD); i++) v[i] = i;
        shuffle(v, LEN(WORD));
        for (int i = 0; i < 24; i++) G.v[i] = v[i], G.on[i] = false;
        G.n = 24;
        G.t = u->t;
    }
    struct rect a = center(R(r.x, r.y, r.w, r.h - 50), MIN(r.w - 40, 620), MIN(r.h - 80, 330));
    if (G.st == 0) {
        float left = 1 - (float)(u->t - G.t) / 24;
        for (int i = 0; i < 12; i++) {
            struct rect b = inset(R(a.x + i % 3 * a.w / 3, a.y + i / 3 * a.h / 4, a.w / 3, a.h / 4), 6);
            well_card(u, b);
            text_in(u->c, b, A_CENTER, F_MED, 17, WORD[G.v[i]], T.text);
        }
        progress(u, R(a.x + a.w / 2 - 130, a.y + a.h + 18, 190, 6), clampf(left, 0, 1));
        if (left <= 0 || button(u, R(a.x + a.w / 2 + 76, a.y + a.h + 6, 90, 30), "Go on", 0)) {
            for (int i = 0; i < 24; i++) G.v[i + 24] = i;
            shuffle(G.v + 24, 24);
            G.st = 1;
        }
        ui_wake(u, 0.1);
        return;
    }
    int n = 0;
    for (int i = 0; i < 24; i++) {
        int k = G.v[24 + i];
        struct rect b = inset(R(a.x + i % 4 * a.w / 4, a.y + i / 4 * a.h / 6, a.w / 4, a.h / 6), 5);
        if (button(u, b, WORD[G.v[k]], G.on[k] ? B_ON : 0)) G.on[k] = !G.on[k];
        n += G.on[k];
    }
    if (button(u, R(a.x + a.w / 2 - 90, a.y + a.h + 10, 180, 36), sfmt("That is all: %d", n), n ? B_PRIMARY : B_OFF)) {
        G.a = G.b = 0;
        for (int i = 0; i < 24; i++)
            if (G.on[i]) *(i < 12 ? &G.a : &G.b) += 1;
        G.score = MAX(0, G.a - G.b);
        G.record = best(G_WORDS, G.score, false);
        G.st = 2;
    }
}

static void g_shade(struct ui *u, struct rect r) {
    if (!G.end) G.end = u->t + 45;
    int size = MIN(2 + G.score / 3, 8);
    if (!G.n) {
        G.n = 1;
        G.a = below(size * size);
        G.b = below(1000);
        G.size = below(2);
    }
    double left = G.end - u->t;
    if (left <= 0) {
        G.st = 2;
        G.record = best(G_SHADE, G.score, false);
        return;
    }
    ui_wake(u, 0.1);
    progress(u, R(r.x + r.w / 2 - 150, r.y + 4, 300, 6), (float)left / 45);
    float s = MIN(MIN(r.w - 40, r.h - 50) / size, 150), d = MAX(0.045f, 0.24f - 0.0105f * G.score);
    struct rect a = center(R(r.x, r.y + 20, r.w, r.h - 20), s * size, s * size);
    color c = hsv(G.b / 1000.0f, 0.55f, 0.72f),
          o = hsv(G.b / 1000.0f, 0.55f - (G.size ? 0 : d), G.size ? 0.72f + d : 0.72f + d * 0.4f);
    for (int i = 0; i < size * size; i++) {
        struct rect b = inset(R(a.x + i % size * s, a.y + i / size * s, s, s), size > 5 ? 3 : 5);
        NOTE("shade\t%d", i == G.a);
        int h = ui_hit(u, 9500 + i, b);
        round_fill(u->c, b, 10, i == G.a ? o : c);
        if (h & H_PRESS) {
            if (i == G.a) G.score++, G.n = 0, tone(600 + 15 * G.score, 0.12f, 0.16f);
            else G.end -= 3, tone(150, 0.2f, 0.25f);
            u->again = true;
            break;
        }
    }
}

static void g_react(struct ui *u, struct rect r) {  // st 0 begin, 1 wait, 4 green, 5 too early, 2 over
    struct rect b = inset2(r, 30, 14);
    if (G.st == 1 && u->t >= G.t) G.st = 4, G.t = u->t;
    color c = G.st == 4 ? 0xFF2FA36B : G.st == 1 ? 0xFFD0564E : G.st == 5 ? 0xFFE08A1E : 0xFF4C7DD8;
    NOTE("field\tReaction");
    int h = ui_hit(u, 9600, b);
    round_fill(u->c, b, 24, c);
    const char *t = G.st == 4 ? "Now!"
        : G.st == 1           ? "Wait for green …"
        : G.st == 5           ? "Too early"
        : G.level             ? sfmt("%d ms", G.v[G.level - 1])
                              : "Click as soon as it turns green";
    text_in(u->c, R(b.x, b.y + b.h / 2 - 34, b.w, 44), A_CENTER, F_BOLD, 32, t, 0xFFFFFFFF);
    text_in(u->c, R(b.x, b.y + b.h / 2 + 16, b.w, 24), A_CENTER, F_REG, 15,
        G.st == 1 || G.st == 4 ? sfmt("%d of 5", G.level + 1) : "Click to go on, or press the space bar", 0xDDFFFFFF);
    if (G.st == 1) ui_wake(u, MAX(0.001, G.t - u->t));
    if (h & H_PRESS || ui_key(u, 0, ' ')) {
        if (G.st == 4) {
            G.v[G.level++] = MAX(1, (int)((u->t - G.t) * 1000));
            tone(800, 0.1f, 0.2f);
            G.st = 0;
            if (G.level == 5) {
                int sum = 0;
                for (int i = 0; i < 5; i++) sum += G.v[i];
                G.score = sum / 5;
                G.record = best(G_REACT, G.score, true);
                G.st = 2;
            }
        } else if (G.st == 1) G.st = 5, tone(150, 0.3f, 0.3f);
        else G.st = 1, G.t = u->t + 1.2 + below(2600) / 1000.0;
        u->again = true;
    }
}

static void g_sums(struct ui *u, struct rect r) {
    if (!G.end) G.end = u->t + 60;
    if (!G.n) {
        int k = below(G.score < 4 ? 2 : 4), hard = 10 + G.score * 4;
        G.a = 2 + below(hard), G.b = 2 + below(hard);
        if (k == 1 && G.b > G.a) {
            int t = G.a;
            G.a = G.b, G.b = t;
        }
        if (k >= 2) G.a = 2 + below(6 + G.score / 2), G.b = 2 + below(9);
        if (k == 3) G.a *= G.b;
        G.size = k == 0 ? G.a + G.b : k == 1 ? G.a - G.b : k == 2 ? G.a * G.b : G.a / G.b;
        snprintf(G.num, sizeof(G.num), "%d %s %d", G.a, k == 0 ? "+" : k == 1 ? "−" : k == 2 ? "×" : "÷", G.b);
        *G.in = 0;
        G.n = 1;
    }
    double left = G.end - u->t;
    if (left <= 0) {
        G.st = 2;
        G.record = best(G_SUMS, G.score, false);
        return;
    }
    ui_wake(u, 0.1);
    struct rect c = center(r, 420, 220);
    progress(u, R(c.x + 40, c.y, c.w - 80, 6), (float)left / 60);
    text_in(u->c, R(c.x, c.y + 26, c.w, 64), A_CENTER, F_BOLD, 46, G.num, T.text);
    int k = textbox(u, R(c.x + 110, c.y + 108, c.w - 220, 54), G.in, sizeof(G.in), "=", E_CENTER | E_LARGE | E_FOCUS);
    if (k == 1 && *G.in && atoi(G.in) == G.size && strlen(G.in) == strlen(sfmt("%d", G.size))) k = 2;
    if (k == 2 && *G.in) {
        if (atoi(G.in) == G.size) G.score++, G.n = 0, tone(700 + 12 * G.score, 0.12f, 0.16f);
        else *G.in = 0, G.end -= 2, tone(150, 0.25f, 0.25f);
        u->again = true;
    }
    text_in(u->c, R(c.x, c.y + 176, c.w, 22), A_CENTER, F_REG, T.fs,
        "The next one comes by itself when the answer is right.", T.dim);
}

void page_games(struct ui *u, struct rect r) {
    if (game < 0) {
        well_title(u, &r, "Memory games", "Five minutes a day keep the head awake. Your best results stay here.");
        int cols = r.w < 720 ? 2 : 4;
        float w = (r.w - 40 - (cols - 1) * 14) / cols, h = cols == 2 ? 148 : CLAMP((r.h - 40) / 2, 172, 214);
        static struct scroll sc;
        struct rect all = r;
        r = scroll_begin(u, r, &sc);
        for (int i = 0; i < NGAMES; i++) {
            struct rect c = R(r.x + 20 + i % cols * (w + 14), r.y + 4 + i / cols * (h + 14), w, h);
            NOTE("game\t%s", GAME[i].name);
            int k = ui_hit(u, 9000 + i, c);
            float a = ui_anim(u, 9010 + i, k & H_HOVER ? 1 : 0, 12);
            color col = WCOL[GAME[i].col];
            round_grad(u->c, c, T.rad, mix(T.card, col, 0.26f + 0.12f * a), mix(T.card, col, 0.1f + 0.08f * a));
            float s = 44 + 4 * a;
            struct rect ic = R(c.x + 18, c.y + 18, 44, 44);
            round_fill(u->c, center(ic, s, s), 13, col);
            icon(u->c, icon_exists(GAME[i].icon) ? GAME[i].icon : "copy", center(ic, 23, 23), 0xFFFFFFFF);
            text_in(u->c, R(c.x + 18, c.y + 72, c.w - 30, 22), 0, F_BOLD, T.fs + 2, GAME[i].name, T.text);
            text_wrap(u->c, R(c.x + 18, c.y + 95, c.w - 30, 40), 0, F_REG, T.fs - 0.5f, GAME[i].about, T.dim);
            int b = W.best[GAME[i].best];
            if (b && h > 150)
                text_in(u->c, R(c.x + 18, c.y + c.h - 32, c.w - 30, 20), 0, F_MED, T.fs - 0.5f,
                    sfmt("Best: %d %s", b, GAME[i].unit), mix(T.text, col, 0.5f));
            if (k & H_CLICK) begin(i);
        }
        scroll_end(u, all, &sc, NGAMES / cols * (h + 14) + 14);
        return;
    }
    struct rect t = cut_top(&r, 58), b;
    if (icon_button(u, R(t.x + 14, t.y + 13, 32, 32), "arrow-left", "All games (Esc)", 0) || ui_key(u, 0, KEY_ESC)) {
        game = -1;
        u->focus = 0;
        return;
    }
    text_in(u->c, R(t.x + 58, t.y + 14, 260, 30), 0, F_BOLD, 18, GAME[game].name, T.text);
    b = R(t.x + t.w * 0.4f, t.y + 13, t.w * 0.6f - 20, 32);
    if (game == PAIRS) {
        int s = G.size;
        if (segmented(u, cut_right(&b, 210), "Small|Middle|Large", &s)) pairs_new(s);
        cut_right(&b, 14);
    }
    int bk = W.best[game == PAIRS ? G_PAIRS + G.size : GAME[game].best],
        sc = game == PADS ? MAX(G.n - 1, 0)
        : game == REACT   ? 0
                          : G.score;
    text_in(u->c, b, A_RIGHT, F_MED, T.fs,
        sfmt("%s%s%s",
            game == REACT ? ""
                : sc == 1 && GAME[game].unit[strlen(GAME[game].unit) - 1] == 's'
                ? sfmt("1 %.*s", (int)strlen(GAME[game].unit) - 1, GAME[game].unit)
                : sfmt("%d %s", sc, GAME[game].unit),
            bk ? sfmt("%sbest %d", game == REACT ? "" : "   ·   ", bk) : "",
            game == TILES && G.st != 2 ? sfmt("   ·   %d %s left", G.lives, G.lives == 1 ? "life" : "lives") : ""),
        T.dim);
    static void (*const RUN[])(
        struct ui *, struct rect) = { g_pairs, g_pads, g_number, g_tiles, g_words, g_shade, g_react, g_sums };
    if (game == PAIRS && G.st == 3) result(u, r, "All found!", sfmt("%d pairs in %d turns.", G.n / 2, G.score));
    else if (game != PAIRS && G.st == 2) {
        const char *s = game == PADS ? sfmt("You remembered %d tones in a row.", G.score)
            : game == NUMBER         ? sfmt("It was %s. You managed %d digits.", G.num, G.score)
            : game == TILES          ? sfmt("%d tiles at once.", G.score)
            : game == WORDS          ? sfmt("%d right, %d that were not there.", G.a, G.b)
            : game == SHADE          ? sfmt("You saw %d differences.", G.score)
            : game == REACT          ? sfmt("%d milliseconds on average.", G.score)
                                     : sfmt("%d right answers in a minute.", G.score);
        result(u, r, game == REACT ? "Done" : G.score ? "Well done" : "Once more?", s);
    } else RUN[game](u, r);
}

// ---- quotes -------------------------------------------------------------------------------------
static const struct {
    char tag;  // c courage, q calm, w work, p people, l learning, n nature
    const char *text, *by;
} QUOTE[] = {
    { 'q',
        "Such as are thy habitual thoughts, such also will be the character of thy mind; for the soul is dyed by the thoughts.",
        "Marcus Aurelius, Meditations V" },
    { 'p', "The best way of avenging thyself is not to become like the wrong-doer.",
        "Marcus Aurelius, Meditations VI" },
    { 'q', "Look within. Within is the fountain of good, and it will ever bubble up, if thou wilt ever dig.",
        "Marcus Aurelius, Meditations VII" },
    { 'w',
        "In the morning when thou risest unwillingly, let this thought be present: I am rising to the work of a human being.",
        "Marcus Aurelius, Meditations V" },
    { 'p', "If it is not right, do not do it: if it is not true, do not say it.", "Marcus Aurelius, Meditations XII" },
    { 'p', "Men exist for the sake of one another. Teach them then or bear with them.",
        "Marcus Aurelius, Meditations VIII" },
    { 'q', "We suffer more often in imagination than in reality.", "Seneca, Letters XIII" },
    { 'w', "While we are postponing, life speeds by.", "Seneca, Letters I" },
    { 'q',
        "It is with life as it is with a play: it matters not how long the action is spun out, but how good the acting is.",
        "Seneca, Letters LXXVII" },
    { 'q', "Men are disturbed not by things, but by the views which they take of things.", "Epictetus, Enchiridion" },
    { 'c', "First say to yourself who you wish to be: then do accordingly what you are doing.",
        "Epictetus, Discourses III" },
    { 'w', "We are what we repeatedly do. Excellence, then, is not an act but a habit.",
        "Will Durant, The Story of Philosophy" },
    { 'w', "One swallow does not make a summer, nor does one day.", "Aristotle, Nicomachean Ethics I" },
    { 'c', "The journey of a thousand li commenced with a single step.", "Lao Tzu, Tao Te Ching 64" },
    { 'l', "He who knows other men is discerning; he who knows himself is intelligent.", "Lao Tzu, Tao Te Ching 33" },
    { 'q', "He who is satisfied with his lot is rich.", "Lao Tzu, Tao Te Ching 33" },
    { 'n',
        "There is nothing in the world more soft and weak than water, and yet for attacking things that are firm and strong there is nothing that can take precedence of it.",
        "Lao Tzu, Tao Te Ching 78" },
    { 'l', "Learning without thought is labour lost; thought without learning is perilous.", "Confucius, Analects II" },
    { 'p', "What you do not want done to yourself, do not do to others.", "Confucius, Analects XV" },
    { 'w', "The superior man is modest in his speech, but exceeds in his actions.", "Confucius, Analects XIV" },
    { 'l',
        "When you know a thing, to hold that you know it; and when you do not know a thing, to allow that you do not know it; this is knowledge.",
        "Confucius, Analects II" },
    { 'q', "All that we are is the result of what we have thought.", "Dhammapada 1" },
    { 'p', "For hatred does not cease by hatred at any time: hatred ceases by love.", "Dhammapada 5" },
    { 'q', "As a solid rock is not shaken by the wind, wise people falter not amidst blame and praise.",
        "Dhammapada 81" },
    { 'w', "Your business is with action alone; not by any means with fruit.", "Bhagavad Gita 2.47" },
    { 'q', "Lead me from the unreal to the real! Lead me from darkness to light! Lead me from death to immortality!",
        "Brihadaranyaka Upanishad I.3" },
    { 'p',
        "Is this one of our tribe or a stranger? is the calculation of the narrow-minded; but to those of a noble disposition the world itself is but one family.",
        "Hitopadesha" },
    { 'l', "Let a man learn thoroughly whatever he may learn, and let his conduct be worthy of his learning.",
        "Thiruvalluvar, Tirukkural 391" },
    { 'w', "Consider, and then undertake a work; after having undertaken it, to say “We will consider” is folly.",
        "Thiruvalluvar, Tirukkural 467" },
    { 'q', "O servant, where dost thou seek Me? Lo! I am beside thee.", "Kabir, Songs of Kabir" },
    { 'q', "If you shed tears when you miss the sun, you also miss the stars.", "Rabindranath Tagore, Stray Birds" },
    { 'n', "The butterfly counts not months but moments, and has time enough.", "Rabindranath Tagore, Fireflies" },
    { 'n',
        "Do not linger to gather flowers to keep them, but walk on, for flowers will keep themselves blooming all your way.",
        "Rabindranath Tagore, Stray Birds" },
    { 'p', "We come nearest to the great when we are great in humility.", "Rabindranath Tagore, Stray Birds" },
    { 'c',
        "Where the mind is without fear and the head is held high; where knowledge is free … into that heaven of freedom, my Father, let my country awake.",
        "Rabindranath Tagore, Gitanjali 35" },
    { 'c', "Arise, awake, and stop not till the goal is reached.", "Swami Vivekananda" },
    { 'w', "Take up one idea. Make that one idea your life; think of it, dream of it, live on that idea.",
        "Swami Vivekananda, Raja Yoga" },
    { 'c', "All power is within you; you can do anything and everything.", "Swami Vivekananda" },
    { 'c', "Strength does not come from physical capacity. It comes from an indomitable will.",
        "Mahatma Gandhi, Young India, 1920" },
    { 'c',
        "A small body of determined spirits fired by an unquenchable faith in their mission can alter the course of history.",
        "Mahatma Gandhi, Harijan, 1938" },
    { 'p', "I measure the progress of a community by the degree of progress which women have achieved.",
        "B. R. Ambedkar, Nagpur, 1942" },
    { 'w', "Nothing great was ever achieved without enthusiasm.", "Ralph Waldo Emerson, Circles" },
    { 'p', "The only way to have a friend is to be one.", "Ralph Waldo Emerson, Friendship" },
    { 'c', "Trust thyself: every heart vibrates to that iron string.", "Ralph Waldo Emerson, Self-Reliance" },
    { 'q', "Write it on your heart that every day is the best day in the year.",
        "Ralph Waldo Emerson, Works and Days" },
    { 'c',
        "If one advances confidently in the direction of his dreams, and endeavors to live the life which he has imagined, he will meet with a success unexpected in common hours.",
        "Henry David Thoreau, Walden" },
    { 'q', "Our life is frittered away by detail. Simplify, simplify.", "Henry David Thoreau, Walden" },
    { 'n', "I went to the woods because I wished to live deliberately, to front only the essential facts of life.",
        "Henry David Thoreau, Walden" },
    { 'w', "As if you could kill time without injuring eternity.", "Henry David Thoreau, Walden" },
    { 'q', "Only that day dawns to which we are awake.", "Henry David Thoreau, Walden" },
    { 'w', "Well done is better than well said.", "Benjamin Franklin, Poor Richard’s Almanack" },
    { 'w', "Dost thou love life? Then do not squander time, for that is the stuff life is made of.",
        "Benjamin Franklin, The Way to Wealth" },
    { 'w', "Little strokes fell great oaks.", "Benjamin Franklin, Poor Richard’s Almanack" },
    { 'c', "Do what you can, with what you’ve got, where you are.",
        "Squire Bill Widener, quoted by Theodore Roosevelt" },
    { 'c', "It is not the critic who counts … The credit belongs to the man who is actually in the arena.",
        "Theodore Roosevelt, 1910" },
    { 'c', "Our doubts are traitors, and make us lose the good we oft might win, by fearing to attempt.",
        "William Shakespeare, Measure for Measure" },
    { 'p', "This above all: to thine own self be true.", "William Shakespeare, Hamlet" },
    { 'p', "Love all, trust a few, do wrong to none.", "William Shakespeare, All’s Well That Ends Well" },
    { 'q', "How poor are they that have not patience! What wound did ever heal but by degrees?",
        "William Shakespeare, Othello" },
    { 'w', "Wisely and slow; they stumble that run fast.", "William Shakespeare, Romeo and Juliet" },
    { 'w', "To climb steep hills requires slow pace at first.", "William Shakespeare, Henry VIII" },
    { 'l', "Knowing is not enough; we must apply. Willing is not enough; we must do.", "Johann Wolfgang von Goethe" },
    { 'c', "Although the world is full of suffering, it is full also of the overcoming of it.",
        "Helen Keller, Optimism" },
    { 'l', "If I have seen further it is by standing on the shoulders of giants.", "Isaac Newton, 1675" },
    { 'l', "In the fields of observation chance favours only the prepared mind.", "Louis Pasteur, 1854" },
    { 'w', "Genius is one per cent inspiration and ninety-nine per cent perspiration.", "Thomas Edison" },
    { 'w', "Great works are performed, not by strength, but perseverance.", "Samuel Johnson, Rasselas" },
    { 'c', "Fortune favours the bold.", "Virgil, Aeneid X" },
    { 'q', "Perhaps one day it will be pleasant to remember even this.", "Virgil, Aeneid I" },
    { 'c', "Endure and persist; this pain will turn to good by and by.", "Ovid, Amores III" },
    { 'q', "Seize the day, and put as little trust as you can in tomorrow.", "Horace, Odes I" },
    { 'w', "He who has begun has half done. Dare to be wise; begin!", "Horace, Epistles I" },
    { 'l', "If you have a garden in your library, nothing will be wanting.", "Cicero, Letters to Friends IX" },
    { 'l', "The unexamined life is not worth living.", "Socrates, in Plato’s Apology" },
    { 'n', "You could not step twice into the same rivers; for other waters are ever flowing on to you.",
        "Heraclitus" },
    { 'l', "The mind does not require filling like a bottle, but rather, like wood, it only requires kindling.",
        "Plutarch, On Listening" },
    { 'q', "The greatest thing in the world is to know how to belong to oneself.", "Michel de Montaigne, Essays I" },
    { 'q',
        "I have discovered that all the unhappiness of men arises from one single fact, that they cannot stay quietly in their own chamber.",
        "Blaise Pascal, Pensées" },
    { 'w', "We must cultivate our garden.", "Voltaire, Candide" },
    { 'l', "Have courage to use your own understanding!", "Immanuel Kant, 1784" },
    { 'c', "He who has a why to live for can bear almost any how.", "Friedrich Nietzsche, Twilight of the Idols" },
    { 'q', "Life must be understood backwards; but it must be lived forwards.", "Søren Kierkegaard, Journals" },
    { 'w', "Great things are not done by impulse, but by a series of small things brought together.",
        "Vincent van Gogh, letter to Theo, 1882" },
    { 'w', "A man who dares to waste one hour of time has not discovered the value of life.",
        "Charles Darwin, letter to his sister, 1836" },
    { 'w', "I attribute my success to this: I never gave or took an excuse.", "Florence Nightingale, 1861" },
    { 'p', "I would always rather be happy than dignified.", "Charlotte Brontë, Jane Eyre" },
    { 'p', "There is no charm equal to tenderness of heart.", "Jane Austen, Emma" },
    { 'p', "The growing good of the world is partly dependent on unhistoric acts.", "George Eliot, Middlemarch" },
    { 'p', "No one is useless in this world who lightens the burden of it for any one else.",
        "Charles Dickens, Our Mutual Friend" },
    { 'c', "Hope is the thing with feathers that perches in the soul.", "Emily Dickinson" },
    { 'q', "Forever is composed of nows.", "Emily Dickinson" },
    { 'l', "I dwell in possibility.", "Emily Dickinson" },
    { 'q', "Happiness, not in another place but this place, not for another hour but this hour.",
        "Walt Whitman, Leaves of Grass" },
    { 'l', "I am large, I contain multitudes.", "Walt Whitman, Song of Myself" },
    { 'p',
        "Life is short, and we have not too much time for gladdening the hearts of those who are travelling the dark journey with us. Oh, be swift to love, make haste to be kind!",
        "Henri-Frédéric Amiel, Journal" },
    { 'w', "Nothing is so fatiguing as the eternal hanging on of an uncompleted task.",
        "William James, letter to Carl Stumpf, 1886" },
    { 'w', "The chief beauty about time is that you cannot waste it in advance.",
        "Arnold Bennett, How to Live on 24 Hours a Day" },
    { 'w', "To travel hopefully is a better thing than to arrive, and the true success is to labour.",
        "Robert Louis Stevenson, El Dorado" },
    { 'q', "Be patient toward all that is unsolved in your heart and try to love the questions themselves.",
        "Rainer Maria Rilke, Letters to a Young Poet" },
    { 'c',
        "Success is to be measured not so much by the position that one has reached in life as by the obstacles which he has overcome while trying to succeed.",
        "Booker T. Washington, Up from Slavery" },
    { 'c', "If there is no struggle, there is no progress.", "Frederick Douglass, 1857" },
    { 'c', "Failure is impossible.", "Susan B. Anthony, 1906" },
    { 'c', "Courage is the price that life exacts for granting peace.", "Amelia Earhart, Courage" },
    { 'w', "Life is like riding a bicycle. To keep your balance you must keep moving.",
        "Albert Einstein, letter to his son, 1930" },
    { 'l', "The important thing is not to stop questioning. Curiosity has its own reason for existing.",
        "Albert Einstein, 1955" },
    { 'p', "Always do right. This will gratify some people, and astonish the rest.", "Mark Twain, 1901" },
    { 'c', "Courage is resistance to fear, mastery of fear, not absence of fear.", "Mark Twain, Pudd’nhead Wilson" },
    { 'c', "We are all in the gutter, but some of us are looking at the stars.", "Oscar Wilde, Lady Windermere’s Fan" },
    { 'p', "To love oneself is the beginning of a lifelong romance.", "Oscar Wilde, An Ideal Husband" },
    { 'n', "When we try to pick out anything by itself, we find it hitched to everything else in the Universe.",
        "John Muir, My First Summer in the Sierra" },
    { 'n', "In every walk with Nature one receives far more than he seeks.", "John Muir, 1877" },
    { 'n', "I go to nature to be soothed and healed, and to have my senses put in tune once more.",
        "John Burroughs, The Gospel of Nature" },
    { 'q', "An adventure is only an inconvenience rightly considered.",
        "G. K. Chesterton, On Running After One’s Hat" },
    { 'w', "Work is love made visible.", "Kahlil Gibran, The Prophet" },
    { 'p',
        "You give but little when you give of your possessions. It is when you give of yourself that you truly give.",
        "Kahlil Gibran, The Prophet" },
    { 'n', "And forget not that the earth delights to feel your bare feet and the winds long to play with your hair.",
        "Kahlil Gibran, The Prophet" },
    { 'q', "The deeper that sorrow carves into your being, the more joy you can contain.",
        "Kahlil Gibran, The Prophet" },
    { 'c', "I am the master of my fate, I am the captain of my soul.", "William Ernest Henley, Invictus" },
    { 'c', "To strive, to seek, to find, and not to yield.", "Alfred Tennyson, Ulysses" },
    { 'w',
        "The heights by great men reached and kept were not attained by sudden flight, but they, while their companions slept, were toiling upward in the night.",
        "Henry Wadsworth Longfellow" },
    { 'c', "Ah, but a man’s reach should exceed his grasp, or what’s a heaven for?",
        "Robert Browning, Andrea del Sarto" },
    { 'n', "A thing of beauty is a joy for ever.", "John Keats, Endymion" },
    { 'p', "That best portion of a good man’s life, his little, nameless, unremembered acts of kindness and of love.",
        "William Wordsworth, Tintern Abbey" },
    { 'n',
        "To see a World in a Grain of Sand and a Heaven in a Wild Flower, hold Infinity in the palm of your hand and Eternity in an hour.",
        "William Blake, Auguries of Innocence" },
    { 'n', "If Winter comes, can Spring be far behind?", "Percy Bysshe Shelley, Ode to the West Wind" },
    { 'p', "No act of kindness, no matter how small, is ever wasted.", "Aesop, The Lion and the Mouse" },
    { 'w', "Slow but steady wins the race.", "Aesop, The Hare and the Tortoise" },
    { 'c', "Fall seven times, stand up eight.", "Japanese proverb" },
    { 'n', "The best time to plant a tree was twenty years ago. The second best time is now.", "Proverb" },
};

const char *quote_of_day(int day, const char **author) {
    int i = (int)(((u32)day * 2654435761u >> 7) % LEN(QUOTE));
    *author = QUOTE[i].by;
    return QUOTE[i].text;
}

static int own_count(void) {
    int n = 0;
    for (const char *p = W.own; *p; p++) n += *p == '\n';
    return n;
}

static void own_get(int i, char *text, size_t n, char *by, size_t m) {
    const char *p = W.own;
    while (i-- && strchr(p, '\n')) p = strchr(p, '\n') + 1;
    int len = strcspn(p, "\n"), bar = 0;
    while (bar < len && p[bar] != '|') bar++;
    snprintf(text, n, "%.*s", bar, p);
    snprintf(by, m, "%.*s", MAX(len - bar - 1, 0), p + MIN(bar + 1, len));
}

static bool fav(int id, bool flip) {  // numbers from 1; own ones begin at 1000
    const char *k = sfmt(" %d ", id);
    char b[sizeof(W.fav) + 4];
    snprintf(b, sizeof(b), "%s ", W.fav);
    char *at = strstr(b, k);
    if (!flip) return at != NULL;
    if (at) memmove(at, at + strlen(k) - 1, strlen(at + strlen(k) - 1) + 1);
    else if (strlen(b) + strlen(k) < sizeof(W.fav)) strcat(b, k + 1);
    size_t n = strlen(b);
    while (n && b[n - 1] == ' ') b[--n] = 0;
    snprintf(W.fav, sizeof(W.fav), "%.*s", (int)sizeof(W.fav) - 1, b);
    W.changed = true;
    return !at;
}

static struct scenery quote_sky(int i) {
    static const struct scenery L[] = { { .sky = SKY_DUSK, .trees = 0.7f, .birds = 0.4f },
        { .sky = SKY_NIGHT, .trees = 0.8f, .flies = 0.6f },
        { .sky = SKY_FOREST, .trees = 0.8f, .birds = 0.5f, .stream = 1 },
        { .sky = SKY_DUSK, .sea = 0.5f, .boat = 1, .gulls = 0.4f }, { .sky = SKY_WINTER, .trees = 0.7f, .snow = 0.4f },
        { .sky = SKY_QUIET, .chords = 0.9f }, { .sky = SKY_NIGHT, .sea = 0.3f }, { .sky = SKY_SPACE },
        { .sky = SKY_DAY, .trees = 0.6f, .birds = 0.6f, .wind = 0.3f }, { .sky = SKY_DEEP, .bubbles = 0.6f } };
    return L[i % LEN(L)];
}

static void quote_card(
    struct canvas *c, struct rect r, const char *text, const char *by, int look, double t, float size) {
    struct scenery s = quote_sky(look);
    scenery_draw(c, r, &s, t);
    fill(c, r, 0x66000000);
    if (r.w < 700) r.h -= 34;  // there are buttons below
    float w = r.w * 0.76f, h;
    while ((h = text_wrap(NULL, R(0, 0, w, r.h), A_CENTER, F_SERIF, size, text, 0)) + size * 3.4f > r.h && size > 10)
        size *= 0.92f;
    float y = r.y + (r.h - h) / 2;
    text_in(c, R(r.x, y - size * 1.9f, r.w, size * 2.4f), A_CENTER, F_SERIFBOLD, size * 2.4f, "“", 0x66FFFFFF);
    text_wrap(c, R(r.x + (r.w - w) / 2, y + size * 0.3f, w, h + 4), A_CENTER, F_SERIF, size, text, 0xFFFFFFFF);
    text_in(c, R(r.x + 20, y + h + size * 0.8f, r.w - 40, size * 1.2f), A_CENTER, F_REG, size * 0.62f, by, 0xCCFFFFFF);
}

void page_quotes(struct ui *u, struct rect r) {
    static int cur = -1, only, asked;
    static char nt[400], nb[100];
    static struct scroll sc;
    static double t0;
    int own = own_count(), all = LEN(QUOTE) + own;
    if (cur < 0) cur = (int)(((u32)today * 2654435761u >> 7) % LEN(QUOTE));
    cur = MIN(cur, all - 1);
    static char ot[400], ob[100];
    const char *text, *by;
#define PICK(i)                                              \
    ((i) < LEN(QUOTE)                                        \
            ? (void)(text = QUOTE[i].text, by = QUOTE[i].by) \
            : (own_get((i) - LEN(QUOTE), ot, sizeof(ot), ob, sizeof(ob)), (void)(text = ot, by = *ob ? ob : "Mine")))
#define ID(i) ((i) < LEN(QUOTE) ? (i) + 1 : 1000 + (i) - LEN(QUOTE))
    if (!W.still && u->state & 1) t0 += 0.06, ui_wake(u, 0.06);
    struct rect h = inset2(cut_top(&r, CLAMP(r.h * 0.44f, 200, 320)), 20, 16);
    PICK(cur);
    quote_card(u->c, h, text, by, cur, t0 + cur * 5, 23);
    struct rect b = R(h.x + h.w - 176, h.y + h.h - 46, 170, 38);
    static const char *const IC[] = { "heart", "copy", "download", "chevron-left", "chevron-right" },
                             *const TIP[] = { "A favourite", "Copy", "Save as a picture", "Previous (Left)",
                                 "Next (Right)" };
    bool is = fav(ID(cur), false);
    int step = 0;
    for (int i = 0; i < 5; i++) {
        struct rect k = R(b.x + i * 34, b.y, 32, 32);
        NOTE("button\t%s", TIP[i]);
        int m = ui_hit(u, 9700 + i, k);
        disc(u->c, k.x + 16, k.y + 16, 15, m & H_HOVER ? 0x77000000 : 0x44000000);
        icon(u->c, IC[i], inset(k, 8.5f), i == 0 && is ? 0xFFFF7A8A : 0xFFFFFFFF);
        tooltip(u, k, TIP[i]);
        if (!(m & H_CLICK)) continue;
        if (i == 0) fav(ID(cur), true);
        else if (i == 1) {
            const char *s = sfmt("“%s”\n%s", text, by);
            clipboard_set(s, strlen(s));
            say("Copied", false);
        } else if (i == 2) {
            struct image *im = image_new(1920, 1080);
            struct canvas c = image_canvas(im, 1);
            quote_card(&c, R(0, 0, 1920, 1080), text, by, cur, t0 + cur * 5, 64);
            char d[PATH_MAX];
            snprintf(d, sizeof(d), "%s/Pictures", home_dir());
            mkdirs(d);
            const char *f = free_name(d, "Quote.png");
            say(image_save_png(im, f) ? sfmt("It cannot be saved: %s", strerror(errno))
                                      : sfmt("Saved as %s", short_path(f)),
                false);
            image_free(im);
        } else step = i == 3 ? -1 : 1;
    }
    if (ui_key(u, 0, KEY_LEFT)) step = -1;
    if (ui_key(u, 0, KEY_RIGHT) || ui_key(u, 0, ' ')) step = 1;
    static const char TAG[] = " fcqwpln+";
    static const char *const NAME[] = { "All", "Favourites", "Courage", "Calm", "Work", "People", "Learning", "Nature",
        "Mine" };
#define FITS(i)                                 \
    (only == 0 ||                               \
        (only == 1          ? fav(ID(i), false) \
                : only == 8 ? (i) >= LEN(QUOTE) \
                            : (i) < LEN(QUOTE) && QUOTE[i].tag == TAG[only]))
    if (step)
        for (int k = 0, i = cur; k < all; k++) {
            i = (i + step + all) % all;
            if (FITS(i)) {
                cur = i;
                break;
            }
        }
    struct rect t = cut_top(&r, 40);
    float x = t.x + 20;
    for (int i = 0; i < 9; i++) {
        float w = text_w(F_MED, T.fs - 0.5f, NAME[i]) + 22;
        if (x + w > t.x + t.w - 150) break;
        if (button(u, R(x, t.y + 4, w, 28), NAME[i], B_ROUND | B_SMALL | (only == i ? B_PRIMARY : 0)))
            only = i, sc.to = 0;
        x += w + 6;
    }
    if (button(u, R(t.x + t.w - 142, t.y + 3, 122, 30), "plus|Your own …", 0)) asked = 1, *nt = *nb = 0;
    struct rect c = scroll_begin(u, r, &sc);
    float y = c.y + 2;
    int kill = -1;
    for (int i = 0; i < all; i++) {
        if (!FITS(i)) continue;
        struct rect l = R(c.x + 20, y, c.w - 40, 48);
        y += 52;
        if (l.y > r.y + r.h || l.y + l.h < r.y) continue;
        PICK(i);
        NOTE("row\t%s", by);
        int m = list_row(u, l, (void *)(long)(9800 + i), i == cur);
        text_in(u->c, R(l.x + 12, l.y + 5, l.w - 60, 20), 0, F_SERIF, T.fs + 1, text, T.text);
        text_in(u->c, R(l.x + 12, l.y + 26, l.w - 60, 16), 0, F_REG, T.fs - 1.5f, by, T.dim);
        if (icon_button(u, R(l.x + l.w - 38, l.y + 9, 30, 30), i >= LEN(QUOTE) ? "trash" : "heart",
                i >= LEN(QUOTE) ? "Remove" : "A favourite", fav(ID(i), false) ? B_ON : 0)) {
            if (i >= LEN(QUOTE)) kill = i - LEN(QUOTE);
            else fav(ID(i), true);
        }
        if (m & H_CLICK) cur = i;
    }
    if (y == c.y + 2)
        text_in(u->c, R(r.x, r.y + 20, r.w, 24), A_CENTER, F_REG, T.fs,
            only == 1 ? "The heart puts a quote here." : "Nothing here yet.", T.dim);
    scroll_end(u, r, &sc, y - c.y + 14);
    if (kill >= 0) {
        char *p = W.own;
        while (kill-- && strchr(p, '\n')) p = strchr(p, '\n') + 1;
        char *e = strchr(p, '\n');
        if (e) memmove(p, e + 1, strlen(e + 1) + 1);
        cur = 0;
        W.changed = true;
    }
    if (asked) {
        struct rect m = modal(u, 460, 196, "A quote of your own");
        int q = textbox(u, cut_top(&m, 34), nt, sizeof(nt), "The words", E_FOCUS);
        cut_top(&m, 10);
        q |= textbox(u, cut_top(&m, 34), nb, sizeof(nb), "Who said it", 0);
        struct rect z = cut_bottom(&m, 34);
        bool ok = (button(u, cut_right(&z, 90), "Add", *nt ? B_PRIMARY : B_OFF) || q & 2 || ui_accept(u)) && *nt;
        cut_right(&z, 8);
        bool no = button(u, cut_right(&z, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC);
        modal_end(u);
        if (ok) {
            for (char *p = nt; *p; p++)
                if (*p == '|' || (u8)*p < ' ') *p = ' ';
            size_t n = strlen(W.own);
            if (n + strlen(nt) + strlen(nb) + 3 < sizeof(W.own)) {
                snprintf(W.own + n, sizeof(W.own) - n, "%s|%s\n", nt, nb);
                cur = all;
                W.changed = true;
            } else say("There is no room for more quotes.", true);
        }
        if (ok || no) asked = 0;
    }
}

void play_end(void) {
    breathe_stop();
    game = -1;
}
