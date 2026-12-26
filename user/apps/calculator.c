// SPDX-License-Identifier: GPL-3.0-or-later
// Calculator: standard, scientific, programmer, graphs and units.
#include "apps.h"
#include "calc.h"

static int mode, deg = 1, bits = 3, base = 1;
static const int BASES[] = { 16, 10, 8, 2 };
static char ex[256], last[256];

static struct {
    char e[256], r[80];
} hist[40];

static int nh;
static double ans;
static struct scroll hs, us;
static bool fresh;
static char fn[4][128] = { "sin(x)", "x^2/8 - 2", "", "" };
static double gx, gy, gs = 40;
static int cat, unit = 0;
static char amount[64] = "1";

static double value(const char *s, const char **err) {
    struct calc c = { .ans = ans, .degrees = deg, .base = mode == 2 ? BASES[base] : 0 };
    double v = calc_eval(&c, s);
    *err = *s ? c.error : "empty";
    return v;
}

static u64 whole(double v) {
    int nb = 8 << bits;
    return (v < 0 ? (u64)(i64)MAX(v, -9.2e18) : v >= 1.8e19 ? ~0ull : (u64)v) & (nb == 64 ? ~0ull : (1ull << nb) - 1);
}

static void number(double v, char *b, int n) {  // in the number base of the programmer's calculator
    if (mode != 2 || base == 1) {
        calc_format(v, b, n);
        return;
    }
    u64 x = whole(v);
    if (base == 0) snprintf(b, n, "%llX", (unsigned long long)x);
    else if (base == 2) snprintf(b, n, "%llo", (unsigned long long)x);
    else {
        int k = 0, i = 63;
        while (i && !(x >> i & 1)) i--;
        for (; i >= 0 && k < n - 1; i--) b[k++] = '0' + (x >> i & 1);
        b[k] = 0;
    }
}

static void equals(struct ui *u) {
    const char *e;
    double v = value(ex, &e);
    if (e) return;
    char r[80];
    number(v, r, sizeof(r));
    if (nh == LEN(hist)) {
        memmove(&hist[0], &hist[1], sizeof(hist) - sizeof(hist[0]));
        nh--;
    }
    snprintf(hist[nh].e, sizeof(hist[nh].e), "%s", ex);
    snprintf(hist[nh++].r, 80, "%s", r);
    snprintf(last, sizeof(last), "%s =", ex);
    snprintf(ex, sizeof(ex), "%s", r);
    ans = v;
    u->tb.cur = u->tb.sel = strlen(ex);
    fresh = true;
    hs.to = 1e9;
}

static void press(struct ui *u, const char *k) {
    if (!strcmp(k, "AC")) {
        *ex = *last = 0;
        u->tb.cur = u->tb.sel = 0;
    } else if (!strcmp(k, "⌫")) {
        int c = u->tb.id ? MIN(u->tb.cur, (int)strlen(ex)) : (int)strlen(ex), p = utf8_prev(ex, c);
        memmove(ex + p, ex + c, strlen(ex + c) + 1);
        u->tb.cur = u->tb.sel = p;
    } else if (!strcmp(k, "=")) equals(u);
    else if (!strcmp(k, "±")) {
        char t[256];
        if (*ex == '-') memmove(ex, ex + 1, strlen(ex));
        else if (snprintf(t, sizeof(t), "-(%s)", ex) < (int)sizeof(t)) strcpy(ex, t);
        u->tb.cur = u->tb.sel = strlen(ex);
    } else {
        const char *in = !strcmp(k, "x²") ? "²"
            : !strcmp(k, "xʸ")            ? "^"
            : !strcmp(k, "1/x")           ? "1/("
            : !strcmp(k, "√")             ? "√("
            : !strcmp(k, "10ˣ")           ? "10^"
            : !strcmp(k, "eˣ")            ? "e^"
                                          : k;
        char t[24];
        if (isalpha((u8)*in) && strlen(in) > 1 && !strcmp(in, "ans"))
            ;
        else if (!strcmp(in, "xor") || !strcmp(in, "and") || !strcmp(in, "or") || !strcmp(in, "mod")) {
            snprintf(t, sizeof(t), " %s ", in);
            in = t;
        } else if (isalpha((u8)*in) && strlen(in) > 1) {
            snprintf(t, sizeof(t), "%s(", in);
            in = t;
        }
        if (fresh && (isdigit((u8)*in) || *in == '.' || (mode == 2 && isxdigit((u8)*in) && !in[1]))) {
            *ex = 0;
            u->tb.cur = u->tb.sel = 0;
        }
        textbox_insert(u, ex, sizeof(ex), in);
    }
    if (strcmp(k, "=")) fresh = false;
}

static void keys(struct ui *u, struct rect r, const char *rows, int cols) {  // rows of keys, separated by spaces
    char b[512], *sv;
    snprintf(b, sizeof(b), "%s", rows);
    int n = 0;
    for (const char *p = rows; *p; p++) n += *p == ' ';
    n++;
    int lines = (n + cols - 1) / cols;
    float w = r.w / cols, h = r.h / lines;
    int i = 0;
    for (char *k = strtok_r(b, " ", &sv); k; k = strtok_r(NULL, " ", &sv), i++) {
        struct rect c = inset(R(r.x + i % cols * w, r.y + i / cols * h, w, h), h < 40 ? 2 : 3);
        int dg = k[1] ? -1 : isdigit((u8)*k) ? *k - '0' : *k >= 'A' && *k <= 'F' ? *k - 'A' + 10 : -1;
        bool num = dg >= 0 || *k == '.', op = strstr("÷×−+", k) != NULL, eq = !strcmp(k, "="),
             off = mode == 2 && dg >= BASES[base];
        if (button(u, c, "", (eq ? B_PRIMARY : op ? B_ON : 0) | (off ? B_OFF : 0))) {
            press(u, k);
            u->again = true;
        }
        text_in(u->c, c, A_CENTER, num || op || eq ? F_MED : F_REG,
            clampf(h * (num || op || eq ? 0.32f : 0.26f), T.fs, num || op || eq ? 21 : 16), k,
            eq ? T.on_accent
                : off       ? T.faint
                : num || op ? T.text
                            : T.dim);
    }
}

static void display(struct ui *u, struct rect r) {
    if (fresh && !(u->mods & (M_CTRL | M_ALT | M_SUPER)) && u->ch < 128 &&
        (isalnum((int)u->ch) || u->ch == '.' || u->ch == '(')) {
        *ex = 0;
        u->tb.cur = u->tb.sel = 0;
        fresh = false;
    }
    struct rect l = cut_top(&r, 22);
    text_in(u->c, inset2(l, 8, 0), A_RIGHT, F_REG, T.fs, last, T.dim);
    struct rect f = cut_top(&r, 40);
    int k = textbox(u, f, ex, sizeof(ex), "0", E_PLAIN | E_LARGE | E_FOCUS | E_RIGHT);
    if (k == 1) {
        fresh = false;
        for (char *p = ex; *p; p++)
            if (*p == '=') {
                memmove(p, p + 1, strlen(p));
                equals(u);
                u->again = true;
                break;
            }
    }
    if (k == 2) {
        equals(u);
        u->again = true;
    }
    const char *e;
    double v = value(ex, &e);
    char b[64] = "";
    if (!e) number(v, b, sizeof(b));
    bool same = !strcmp(b, ex);
    r = inset2(r, 8, 0);
    if (!same || e)
        text_in(u->c, r, A_RIGHT, F_BOLD, same ? 30 : 26,
            e ? (*ex && strcmp(e, "incomplete") && strcmp(e, "empty") ? e : " ") : b,
            e ? T.faint
                : same ? T.text
                       : T.dim);
}

static void history(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    struct rect t = cut_top(&r, 38);
    text_in(u->c, inset2(t, 14, 0), A_LEFT, F_BOLD, T.fs, "History", T.text);
    if (nh && icon_button(u, R(t.x + t.w - 40, t.y + 4, 30, 30), "trash", "Clear the history", 0)) nh = 0;
    if (!nh) {
        caption(u, cut_top(&r, 60), "Results are listed here", A_CENTER);
        return;
    }
    struct rect c = scroll_begin(u, r, &hs);
    for (int i = 0; i < nh; i++) {
        struct rect w = R(c.x + 6, c.y + i * 54, c.w - 14, 50);
        int h = list_row(u, w, &hist[i], false);
        text_in(u->c, R(w.x + 8, w.y + 5, w.w - 16, 18), A_RIGHT, F_REG, T.fs - 1, hist[i].e, T.dim);
        text_in(u->c, R(w.x + 8, w.y + 23, w.w - 16, 22), A_RIGHT, F_BOLD, T.fs + 2, hist[i].r, T.text);
        if (h & H_CLICK) {
            textbox_insert(u, ex, sizeof(ex), hist[i].r);
            fresh = false;
            u->again = true;
        }
    }
    scroll_end(u, r, &hs, nh * 54);
}

static void programmer(struct ui *u, struct rect r) {
    display(u, cut_top(&r, 100));
    const char *e;
    double v = value(ex, &e);
    int nb = 8 << bits;
    u64 x = e ? 0 : whole(v);
    i64 sg = nb == 64 ? (i64)x : (i64)(x << (64 - nb)) >> (64 - nb);
    char bin[100];
    int n = 0;
    for (int i = nb - 1; i >= 0; i--) {
        bin[n++] = x >> i & 1 ? '1' : '0';
        if (i && i % 8 == 0) bin[n++] = ' ';
    }
    bin[n] = 0;
    segmented(u, cut_top(&r, 32), "8 bit|16 bit|32 bit|64 bit", &bits);
    cut_top(&r, 8);
    const char *nm[] = { "HEX", "DEC", "OCT", "BIN" };
    char val[4][100];
    snprintf(val[0], 100, "%llX", (unsigned long long)x);
    snprintf(val[1], 100, "%lld", (long long)sg);
    snprintf(val[2], 100, "%llo", (unsigned long long)x);
    snprintf(val[3], 100, "%s", bin);
    for (int i = 0; i < 4; i++) {
        struct rect w = cut_top(&r, 26);
        struct rect cp = cut_right(&w, 28);
        int h = list_row(u, w, nm[i], i == base);
        text_in(u->c, R(w.x + 10, w.y, 40, 26), A_LEFT, F_BOLD, T.fs - 1, nm[i], i == base ? T.accent : T.dim);
        float fsz = T.fs;
        while (fsz > 7 && text_w(F_MONO, fsz, val[i]) > w.w - 62) fsz -= 0.5f;
        text_in(u->c, R(w.x + 54, w.y, w.w - 62, 26), A_RIGHT, F_MONO, fsz, val[i], T.text);
        tooltip(u, w, "Type numbers in this base");
        if (icon_button(u, center(cp, 24, 24), "copy", "Copy", B_SMALL)) {
            clipboard_set(val[i], -1);
            notify("Copied", val[i], "copy");
        }
        if (h & H_CLICK && i != base) {
            base = i;
            if (!e && *ex) {
                number(v, ex, sizeof(ex));
                fresh = true;
            }
            u->tb.cur = u->tb.sel = strlen(ex);
            u->again = true;
        }
    }
    cut_top(&r, 6);
    int per = 32;
    float cw = r.w / per;
    for (int i = 0; i < nb; i++) {
        int k = nb - 1 - i;
        struct rect c = R(r.x + i % per * cw, r.y + i / per * 20, cw - 1.5f, 17);
        int h = ui_hit(u, 3000 + k, c);
        bool on = x >> k & 1;
        round_fill(u->c, c, 3, on ? T.accent : h & H_HOVER ? T.press : T.hover);
        if (h & H_CLICK) {
            number((double)(x ^ 1ull << k), ex, sizeof(ex));
            u->tb.cur = u->tb.sel = strlen(ex);
            u->again = true;
        }
    }
    cut_top(&r, (nb + per - 1) / per * 20 + 4);
    keys(u, r, "AC ( ) << >> ⌫ A B 7 8 9 ÷ C D 4 5 6 × E F 1 2 3 − and or xor 0 = +", 6);
}

static double var_x;

static double get_x(void *a, const char *n, int l, int *known) {
    (void)a;
    *known = l == 1 && (*n == 'x' || *n == 'X');
    return var_x;
}

static double fx(const char *s, double x, bool *ok) {
    struct calc c = { .var = get_x };
    var_x = x;
    double v = calc_eval(&c, s);
    *ok = !c.error && isfinite(v);
    return v;
}

static void graphs(struct ui *u, struct rect r) {
    static const u32 COL[] = { 0x7C5CFF, 0xFF5D7A, 0x18B69B, 0xF5A524 };
    struct rect l = cut_left(&r, 230);
    fill(u->c, l, T.side);
    l = inset(l, 14);
    heading(u, cut_top(&l, 28), "Functions of x");
    cut_top(&l, 6);
    for (int i = 0; i < 4; i++) {
        struct rect w = cut_top(&l, 34);
        disc(u->c, w.x + 8, w.y + 17, 6, RGB(COL[i]));
        textbox(u, R(w.x + 24, w.y, w.w - 24, 34), fn[i], sizeof(fn[i]), i ? "another function" : "sin(x)", 0);
        cut_top(&l, 8);
    }
    cut_top(&l, 6);
    struct rect b = cut_top(&l, 32);
    if (button(u, cut_left(&b, 62), "zoom-in|", 0)) gs *= 1.4;
    cut_left(&b, 7);
    if (button(u, cut_left(&b, 62), "zoom-out|", 0)) gs /= 1.4;
    cut_left(&b, 7);
    if (button(u, b, "Reset", 0)) {
        gx = gy = 0;
        gs = 40;
    }
    cut_top(&l, 12);
    text_wrap(u->c, l, 0, F_REG, T.fs - 1,
        "Drag to move, use the wheel to zoom. You can use sin, cos, tan, ln, log, sqrt, abs, exp, pi and more.", T.dim);
    struct box o = clip_to(u->c, r);
    fill(u->c, r, T.card);
    int h = ui_hit(u, 4000, r);
    if (h & H_DOWN) {
        gx -= u->dx / gs;
        gy += u->dy / gs;
        u->cursor = CUR_MOVE;
    }
    if (h & H_HOVER && u->wheel) {
        double k = pow(1.15, -u->wheel), mx = gx + (u->mx - r.x - r.w / 2) / gs, my = gy - (u->my - r.y - r.h / 2) / gs;
        gs = clampf(gs * k, 1e-3, 1e6);
        gx = mx - (u->mx - r.x - r.w / 2) / gs;
        gy = my + (u->my - r.y - r.h / 2) / gs;
        u->wheel = 0;
    }
    double st = pow(10, floor(log10(90 / gs)));
    if (st * gs < 36) st *= 5;
    else if (st * gs < 60) st *= 2;
    float cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    char t[32];
    for (double x = ceil((gx - r.w / 2 / gs) / st) * st; x < gx + r.w / 2 / gs; x += st) {
        float p = cx + (x - gx) * gs;
        bool z = fabs(x) < st / 1000;
        fill(u->c, R(p, r.y, 1, r.h), z ? T.dim : T.line);
        if (!z) {
            calc_format(x, t, sizeof(t));
            text(u->c, F_REG, 10.5f, p + 4, clampf(cy + gy * gs + 3, r.y + 2, r.y + r.h - 16), t, T.faint);
        }
    }
    for (double y = ceil((gy - r.h / 2 / gs) / st) * st; y < gy + r.h / 2 / gs; y += st) {
        float p = cy - (y - gy) * gs;
        bool z = fabs(y) < st / 1000;
        fill(u->c, R(r.x, p, r.w, 1), z ? T.dim : T.line);
        if (!z) {
            calc_format(y, t, sizeof(t));
            text(u->c, F_REG, 10.5f, clampf(cx - gx * gs + 5, r.x + 3, r.x + r.w - 40), p - 15, t, T.faint);
        }
    }
    for (int i = 0; i < 4; i++) {
        if (!*fn[i]) continue;
        bool pen = false;
        p_begin(u->c);
        float py = 0;
        for (float p = r.x; p <= r.x + r.w; p += 1) {
            bool ok;
            double y = fx(fn[i], gx + (p - cx) / gs, &ok);
            float q = cy - (y - gy) * gs;
            if (!ok || q < r.y - 2000 || q > r.y + r.h + 2000 || (pen && fabsf(q - py) > r.h * 1.5f)) {
                pen = false;
                continue;
            }
            if (pen) p_line(p, q);
            else p_move(p, q);
            pen = true;
            py = q;
        }
        p_stroke(2, RGB(COL[i]));
    }
    if (h & H_HOVER && !(h & H_DOWN)) {
        double x = gx + (u->mx - cx) / gs;
        int k = 0;
        for (int i = 0; i < 4; i++) {
            bool ok;
            if (!*fn[i]) continue;
            double y = fx(fn[i], x, &ok);
            if (!ok) continue;
            disc(u->c, u->mx, cy - (y - gy) * gs, 4, RGB(COL[i]));
            char a[32], b2[32];
            calc_format(round(x * 1000) / 1000, a, 32);
            calc_format(round(y * 10000) / 10000, b2, 32);
            text(u->c, F_MONO, 11.5f, r.x + 12, r.y + 10 + k++ * 18, sfmt("x = %s   y = %s", a, b2), RGB(COL[i]));
        }
    }
    u->c->clip = o;
}

struct unit {
    const char *n;
    double k;
};

static const struct {
    const char *name, *icon;
    struct unit u[13];
} CATS[] = { { "Length", "ruler",
                 { { "Metre", 1 }, { "Kilometre", 1000 }, { "Centimetre", .01 }, { "Millimetre", .001 },
                     { "Micrometre", 1e-6 }, { "Mile", 1609.344 }, { "Yard", .9144 }, { "Foot", .3048 },
                     { "Inch", .0254 }, { "Nautical mile", 1852 }, { "Light year", 9.4607304725808e15 } } },
    { "Weight", "cube",
        { { "Kilogram", 1 }, { "Gram", .001 }, { "Milligram", 1e-6 }, { "Tonne", 1000 }, { "Pound", .45359237 },
            { "Ounce", .028349523125 }, { "Stone", 6.35029318 }, { "Tola", .0116638038 } } },
    { "Temperature", "activity", { { "Celsius", 1 }, { "Fahrenheit", 2 }, { "Kelvin", 3 } } },
    { "Area", "square",
        { { "Square metre", 1 }, { "Square kilometre", 1e6 }, { "Hectare", 1e4 }, { "Acre", 4046.8564224 },
            { "Square foot", .09290304 }, { "Square inch", 6.4516e-4 }, { "Square mile", 2589988.110336 } } },
    { "Volume", "drop",
        { { "Litre", 1 }, { "Millilitre", .001 }, { "Cubic metre", 1000 }, { "Gallon (US)", 3.785411784 },
            { "Gallon (UK)", 4.54609 }, { "Pint (US)", .473176473 }, { "Cup (US)", .2365882365 },
            { "Fluid ounce (US)", .0295735295625 }, { "Tablespoon", .01478676478 }, { "Teaspoon", .00492892159 } } },
    { "Speed", "rocket",
        { { "Metre per second", 1 }, { "Kilometre per hour", 1 / 3.6 }, { "Mile per hour", .44704 },
            { "Knot", 1852 / 3600.0 }, { "Speed of light", 299792458 } } },
    { "Time", "clock",
        { { "Second", 1 }, { "Millisecond", .001 }, { "Minute", 60 }, { "Hour", 3600 }, { "Day", 86400 },
            { "Week", 604800 }, { "Year", 31557600 } } },
    { "Data", "disk",
        { { "Byte", 1 }, { "Bit", .125 }, { "Kilobyte", 1e3 }, { "Megabyte", 1e6 }, { "Gigabyte", 1e9 },
            { "Terabyte", 1e12 }, { "Kibibyte", 1024 }, { "Mebibyte", 1048576 }, { "Gibibyte", 1073741824 },
            { "Tebibyte", 1099511627776 } } },
    { "Energy", "zap",
        { { "Joule", 1 }, { "Kilojoule", 1000 }, { "Calorie", 4.184 }, { "Kilocalorie", 4184 }, { "Watt hour", 3600 },
            { "Kilowatt hour", 3.6e6 }, { "Electronvolt", 1.602176634e-19 } } },
    { "Pressure", "arrow-down",
        { { "Pascal", 1 }, { "Hectopascal", 100 }, { "Bar", 1e5 }, { "Atmosphere", 101325 }, { "PSI", 6894.757293168 },
            { "Millimetre of mercury", 133.322387415 } } },
    { "Angle", "rotate", { { "Degree", 1 }, { "Radian", 57.29577951308232 }, { "Turn", 360 }, { "Gradian", .9 } } } };

static void units(struct ui *u, struct rect r) {
    struct rect l = cut_left(&r, 170);
    fill(u->c, l, T.side);
    l = inset(l, 10);
    for (int i = 0; i < LEN(CATS); i++) {
        if (button(u, cut_top(&l, 34), sfmt("%s|%s", CATS[i].icon, CATS[i].name),
                B_GHOST | B_LEFT | (cat == i ? B_ON : 0))) {
            cat = i;
            unit = 0;
        }
        cut_top(&l, 2);
    }
    r = inset(r, 18);
    struct rect t = cut_top(&r, 38);
    textbox(u, cut_left(&t, t.w * 0.45f), amount, sizeof(amount), "Amount", E_FOCUS);
    cut_left(&t, 10);
    char items[400] = "";
    int n = 0;
    for (; CATS[cat].u[n].n; n++) {
        if (n) strcat(items, "|");
        strcat(items, CATS[cat].u[n].n);
    }
    dropdown(u, t, items, &unit);
    cut_top(&r, 14);
    const char *e;
    double v = value(amount, &e);
    struct rect c = scroll_begin(u, r, &us);
    for (int i = 0; i < n; i++) {
        const struct unit *a = &CATS[cat].u[unit], *b = &CATS[cat].u[i];
        double x;
        if (cat == 2) {
            double k = a->k == 1 ? v : a->k == 2 ? (v - 32) / 1.8 : v - 273.15;
            x = b->k == 1 ? k : b->k == 2 ? k * 1.8 + 32 : k + 273.15;
        } else x = v * a->k / b->k;
        char o[64];
        calc_format(x, o, sizeof(o));
        struct rect w = R(c.x, c.y + i * 40, c.w - 8, 37);
        int h = list_row(u, w, b, i == unit);
        text_in(u->c, inset2(w, 12, 0), A_LEFT, F_REG, T.fs, b->n, T.text);
        text_in(u->c, inset2(w, 12, 0), A_RIGHT, F_BOLD, T.fs + 1, e ? "" : o, T.text);
        if (h & H_CLICK && !e) {
            clipboard_set(o, -1);
            notify("Copied", o, "copy");
        }
    }
    scroll_end(u, r, &us, n * 40);
}

static void frame(struct ui *u, void *d) {
    (void)d;
    struct rect b, r = header_bar(u, 42, &b);
    int was = mode;
    float w = MIN(b.w, 470);
    segmented(u, center(R(b.x, 0, b.w, 42), w, 30),
        b.w < 420 ? "Std|Sci|Prog|Graph|Units" : "Standard|Scientific|Programmer|Graph|Units", &mode);
    if (was != mode) u->again = true;
    if (ui_key(u, 0, KEY_ESC)) press(u, "C");
    if (mode == 3) {
        graphs(u, r);
        return;
    }
    if (mode == 4) {
        units(u, r);
        return;
    }
    if (r.w > 620) history(u, cut_right(&r, 230));
    r = inset(r, 12);
    if (mode == 2) {
        programmer(u, r);
        return;
    }
    display(u, cut_top(&r, 104));
    if (mode == 0) keys(u, r, "AC ( ) ÷ 7 8 9 × 4 5 6 − 1 2 3 + 0 . ⌫ =", 4);
    else {
        struct rect t = cut_top(&r, 32);
        segmented(u, cut_left(&t, 170), "Radians|Degrees", &deg);
        caption(u, t, "ans = last result", A_RIGHT);
        cut_top(&r, 6);
        keys(u, r,
            "sin asin ( ) AC ⌫ ÷ cos acos x² 7 8 9 × tan atan xʸ 4 5 6 − ln eˣ √ 1 2 3 + log 10ˣ 1/x 0 . ± = π e ! % abs ans mod",
            7);
    }
}

int app_calculator(int c, char **v) {
    if (c > 1) snprintf(ex, sizeof(ex), "%s", v[1]);
    win_open("Calculator", "calculator", 720, 540, 0, frame, NULL);
    return app_run();
}
