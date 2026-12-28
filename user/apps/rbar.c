// SPDX-License-Identifier: GPL-3.0-or-later
// The toolbar for text with a look, and the colour palette. Used by Writer, Sheets and Slides.
#include "rich.h"

static struct {
    const void *id;
    struct rect at;
    const char *none;
    color now;
    bool open;
    char hex[16];
} pal;

static const void *got_id;
static color got;

bool tool(struct ui *u, struct rect *b, const char *ic, const char *tip, bool on) {
    if (b->w < 30) return false;
    return icon_button(u, center(cut_left(b, 31), 29, 29), ic, tip, on ? B_ON : 0);
}

void tool_gap(struct ui *u, struct rect *b) {
    if (b->w < 42) {
        b->w = 0;
        return;
    }
    struct rect g = cut_left(b, 11);
    fill(u->c, R(g.x + 5, g.y + 9, 1, g.h - 18), T.line);
}

bool color_tool(struct ui *u, struct rect *b, const char *ic, const char *tip, const void *id, color now,
    const char *none, color *out) {
    if (b->w < 30) return false;
    struct rect r = center(cut_left(b, 31), 29, 29);
    if (button(u, r, " ", B_GHOST | (pal.open && pal.id == id ? B_ON : 0))) {
        pal.open = true;
        pal.id = id;
        pal.at = r;
        pal.none = none;
        pal.now = now;
        if (now) snprintf(pal.hex, sizeof(pal.hex), "%06X", now & 0xFFFFFF);
        else *pal.hex = 0;
        u->again = true;
    }
    icon(u->c, ic, R(r.x + 6.5f, r.y + 3.5f, 16, 16), T.text);
    struct rect k = R(r.x + 6, r.y + 22, 17, 3.5f);
    if (now) round_fill(u->c, k, 1.5f, now | 0xFF000000);
    else round_line(u->c, k, 1.5f, 1, T.dim);
    tooltip(u, r, tip);
    if (got_id == id) {
        got_id = NULL;
        *out = got;
        return true;
    }
    return false;
}

void color_frame(struct ui *u) {
    if (!pal.open) return;
    struct rect q = popover(u, pal.at, 268, 216, &pal.open);
    static const float HUE[] = { 0, 0.04f, 0.09f, 0.14f, 0.33f, 0.47f, 0.55f, 0.62f, 0.74f, 0.9f };
    static const float SV[5][2] = { { 0.18f, 1 }, { 0.42f, 0.97f }, { 0.75f, 0.92f }, { 0.85f, 0.68f },
        { 0.85f, 0.42f } };
    color pick = 0;
    bool done = false;
    float s = q.w / 10;
    for (int y = 0; y < 6; y++)
        for (int x = 0; x < 10; x++) {
            color c = !y ? RGB(0x010101 * (x * 255 / 9)) : hsv(HUE[x], SV[y - 1][0], SV[y - 1][1]);
            struct rect r = center(R(q.x + x * s, q.y + y * s, s, s), s - 5, s - 5);
            int h = ui_hit(u, ui_id(u, "swatch", x, y), r);
            if (h & H_HOVER) r = inset(r, -1.5f);
            round_fill(u->c, r, 5, c);
            if ((c & 0xFFFFFF) == (pal.now & 0xFFFFFF) && pal.now) round_line(u->c, inset(r, -2), 6, 2, T.accent);
            else round_line(u->c, r, 5, 1, T.dark ? 0x30FFFFFF : 0x20000000);
            if (h & H_CLICK) {
                pick = c;
                done = true;
            }
        }
    cut_top(&q, 6 * s + 8);
    struct rect l = cut_top(&q, 32);
    if (pal.none && button(u, cut_left(&l, 104), pal.none, B_SMALL)) {
        pick = 0;
        done = true;
    }
    text_in(u->c, cut_left(&l, 24), A_RIGHT, F_MONO, T.fs, "#", T.dim);
    int e = textbox(u, cut_left(&l, 72), pal.hex, 7, "RRGGBB", E_MONO);
    cut_left(&l, 6);
    bool ok = strlen(pal.hex) == 6 && strspn(pal.hex, "0123456789abcdefABCDEF") == 6;
    if ((button(u, l, "OK", ok ? B_SMALL : B_SMALL | B_OFF) || e == 2) && ok) {
        pick = strtoul(pal.hex, NULL, 16) | 0xFF000000;
        done = true;
    }
    popover_end(u);
    if (done) {
        if (pick == RGB(0)) pick = RGB(0x000001);
        got = pick;
        got_id = pal.id;
        pal.open = false;
        u->again = true;
    }
}

static const char *const FNT_NAMES[] = { "Arial", "Calibri", "Cambria", "Comic Sans MS", "Courier New", "Georgia",
    "Inter", "JetBrains Mono", "Times New Roman", "Verdana", NULL };

// the fonts of the document and ours, by name
const char *fnt_menu(struct ui *u, struct rect r, const char (*have)[48], int n, int now) {
    static char items[64 * 50];
    const char *name[64];
    static int sel;  // its address is the name of the menu
    int k = 0, at = 0, z = 0;
    for (int i = 0; i < n && i < 40; i++)
        if (*have[i]) name[k++] = have[i];
    for (int i = 0; FNT_NAMES[i]; i++) {
        int j = 0;
        while (j < k && strcasecmp(name[j], FNT_NAMES[i])) j++;
        if (j == k) name[k++] = FNT_NAMES[i];
    }
    for (int i = 1; i < k; i++)
        for (int j = i; j > 0 && strcasecmp(name[j - 1], name[j]) > 0; j--) {
            const char *t = name[j];
            name[j] = name[j - 1], name[j - 1] = t;
        }
    for (int i = 0; i < k; i++) {
        if (now >= 0 && now < n && !strcmp(name[i], have[now])) at = i;
        z += snprintf(items + z, sizeof(items) - z, "%s%.47s", i ? "|" : "", name[i]);
    }
    sel = at;
    bool did = dropdown(u, r, items, &sel);
    tooltip(u, r, "Font");
    return did && sel != at ? name[sel] : NULL;
}

static bool same_rows(const struct rdoc *d, struct pattr *a) {
    struct rpos f = d->a, t = d->c;
    if (f.p > t.p) {
        f = d->c;
        t = d->a;
    }
    *a = d->p[f.p]->a;
    return f.p == t.p;
}

bool table_grid(struct ui *u, struct rect at, bool *open, int *rows, int *cols) {
    static int y1, x1;
    struct rect q = popover(u, at, 232, 262, open);
    float s = q.w / 10;
    struct rect g = R(q.x, q.y, q.w, s * 10);
    if (inside(g, u->mx, u->my)) {
        x1 = CLAMP((int)((u->mx - q.x) / s), 0, 9) + 1;
        y1 = CLAMP((int)((u->my - q.y) / s), 0, 9) + 1;
    }
    if (!y1) y1 = x1 = 3;
    for (int y = 0; y < 10; y++)
        for (int x = 0; x < 10; x++) {
            struct rect k = inset(R(q.x + x * s, q.y + y * s, s, s), 1.5f);
            bool on = x < x1 && y < y1;
            round_fill(u->c, k, 3, on ? alpha(T.accent, 0.45f) : T.field);
            round_line(u->c, k, 3, 1, on ? T.accent : T.line);
        }
    text_in(u->c, R(q.x, q.y + s * 10 + 6, q.w, 20), A_CENTER, F_REG, T.fs, sfmt("%d × %d", x1, y1), T.dim);
    bool hit = u->released && inside(g, u->mx, u->my) && !inside(at, u->press_x, u->press_y);
    popover_end(u);
    if (!hit) return false;
    *rows = y1;
    *cols = x1;
    *open = false;
    u->again = true;
    return true;
}

// ---- the ribbon ---------------------------------------------------------------------------------
static float rb_off, rb_wide;
static bool rb_fold;

bool rb_begin(struct ribbon *b, struct ui *u, struct rect *r, const char *tabs, int *tab) {
    struct rect t = cut_top(r, 30);
    fill(u->c, t, T.side);
    float x = t.x + 6;
    int i = 0, n;
    for (const char *p = tabs; *p; p += n + (p[n] == '|'), i++) {
        n = strcspn(p, "|");
        char s[40];
        snprintf(s, sizeof(s), "%.*s", n, p);
        bool extra = *s == '*', on = *tab == i;  // one that is only there for what the cursor is in
        const char *name = s + extra;
        struct rect q = R(x, t.y, text_w(F_MED, T.fs, name) + 26, t.h);
        x += q.w;
        NOTE("tab\t%s", name);
        int h = ui_hit(u, ui_id(u, "ribbon", i, 0), q);
        if (h & H_HOVER && !on) round_fill(u->c, inset2(q, 3, 3), T.rad_s, T.hover);
        text_in(u->c, q, A_CENTER, on ? F_MED : F_REG, T.fs, name, on ? T.text : extra ? T.accent : T.dim);
        if (on && !rb_fold) round_fill(u->c, R(q.x + 12, q.y + q.h - 3, q.w - 24, 2.5f), 1.2f, T.accent);
        if (h & H_DBL && on) rb_fold = !rb_fold;
        else if (h & H_PRESS) {
            rb_fold = false;
            if (!on) rb_off = 0;
            *tab = i;
        }
    }
    struct rect k = center(R(t.x + t.w - 36, t.y, 30, t.h), 26, 26);
    if (x < k.x &&
        icon_button(
            u, k, rb_fold ? "chevron-down" : "chevron-up", rb_fold ? "Show the ribbon" : "Fold the ribbon", 0)) {
        rb_fold = !rb_fold;
        u->again = true;
    }
    if (rb_fold) {
        fill(u->c, R(t.x, t.y + t.h - 1 / u->c->s, t.w, 1 / u->c->s), T.line);
        return false;
    }
    struct rect a = cut_top(r, 82);
    fill(u->c, a, T.side);
    fill(u->c, R(a.x, a.y + a.h - 1 / u->c->s, a.w, 1 / u->c->s), T.line);
    if (inside(a, u->mx, u->my) && (u->wheel || u->wheel_x) && u->layer >= u->top_layer) {
        rb_off += (u->wheel + u->wheel_x) * 70;
        u->wheel = u->wheel_x = 0;
    }
    *b = (struct ribbon){ .u = u, .in = a };
    rb_off = clampf(rb_off, 0, MAX(0, rb_wide - a.w));
    b->x = b->from = a.x + 4 - rb_off;
    ui_clip(u, a);
    return true;
}

struct rect rb_space(struct ribbon *b, float w) {
    struct rect q = R(b->x + 4, b->in.y + 4, w, 58);
    b->x += w + 4;
    return q;
}

bool rb_big(struct ribbon *b, const char *ic, const char *label, const char *tip, int flags) {
    struct ui *u = b->u;
    char one[80], *nl;
    snprintf(one, sizeof(one), "%s", label);
    float fs = T.fs - 1.5f, w = 0;
    if ((nl = strchr(one, '\n'))) {
        *nl = 0;
        w = MAX(text_w(F_REG, fs, one), text_w(F_REG, fs, nl + 1));
    } else w = text_w(F_REG, fs, one);
    struct rect q = rb_space(b, MAX(w + 14, 46));
    bool off = flags & B_OFF, on = flags & B_ON;
    char say_[80];
    snprintf(say_, sizeof(say_), "%s", label);
    if (nl) say_[nl - one] = ' ';
    if (!off) NOTE("button\t%s", say_);
    int h = off ? 0 : ui_hit(u, ui_id(u, ic, q.x + rb_off, q.y), q);
    if (h & H_DOWN || on || h & H_HOVER) round_fill(u->c, q, T.rad_s, h & H_DOWN ? T.press : on ? T.sel : T.hover);
    color c = off ? T.faint : T.text;
    icon(u->c, ic, R(q.x + (q.w - 22) / 2, q.y + (nl ? 3 : 7), 22, 22),
        off ? T.faint
            : on ? T.accent
                 : mix(T.text, T.accent, 0.35f));
    float y = q.y + (nl ? 27 : 34);
    text_in(u->c, R(q.x, y, q.w, 15), A_CENTER, F_REG, fs, one, c);
    if (nl) text_in(u->c, R(q.x, y + 14, q.w, 15), A_CENTER, F_REG, fs, nl + 1, c);
    if (tip) tooltip(u, q, tip);
    return h & H_CLICK;
}

int rb_lines(struct ribbon *b, float w, const char *items) {
    struct ui *u = b->u;
    struct rect q = rb_space(b, w);
    int got_ = -1, i = 0, n;
    for (const char *p = items; *p && i < 3; p += n + (p[n] == '|'), i++) {
        n = strcspn(p, "|");
        char s[90], *t = s;
        snprintf(s, sizeof(s), "%.*s", n, p);
        char *col = strchr(s, ':'), ic[24] = "";
        if (col) {
            *col = 0;
            snprintf(ic, sizeof(ic), "%s", s);
            t = col + 1;
        }
        bool off = *t == '!', on = *t == '*';
        t += off || on;
        struct rect k = R(q.x, q.y + i * 19.4f, w, 19);
        if (!off) NOTE("button\t%s", t);
        int h = off ? 0 : ui_hit(u, ui_id(u, "rb_line", k.x + rb_off, k.y), k);
        if (h & (H_HOVER | H_DOWN) || on) round_fill(u->c, k, 4, h & H_DOWN ? T.press : on ? T.sel : T.hover);
        color c = off ? T.faint : T.text;
        if (*ic) icon(u->c, ic, R(k.x + 5, k.y + 2.5f, 14, 14), c);
        text_in(u->c, R(k.x + 25, k.y, w - 27, k.h), A_LEFT, F_REG, T.fs - 1, t, c);
        if (h & H_CLICK) got_ = i;
    }
    return got_;
}

void rb_name(struct ribbon *b, const char *name) {
    struct ui *u = b->u;
    text_in(u->c, R(b->from, b->in.y + 63, b->x + 4 - b->from, 16), A_CENTER, F_REG, T.fs - 2.5f, name, T.faint);
    b->x += 5;
    fill(u->c, R(b->x, b->in.y + 9, 1 / u->c->s, b->in.h - 20), T.line);
    b->from = b->x;
}

void rb_end(struct ribbon *b) {
    struct ui *u = b->u;
    rb_wide = b->x + rb_off - b->in.x + 6;
    float max = rb_wide - b->in.w;
    ui_unclip(u);
    if (max <= 1) return;
    for (int i = 0; i < 2; i++) {
        if (i ? rb_off >= max - 1 : rb_off < 1) continue;
        struct rect k = R(i ? b->in.x + b->in.w - 20 : b->in.x, b->in.y, 20, b->in.h - 1);
        fill(u->c, k, T.side);
        if (icon_button(u, center(k, 20, 50), i ? "chevron-right" : "chevron-left", "More", 0)) {
            rb_off = clampf(rb_off + (i ? 260 : -260), 0, max);
            u->again = true;
        }
    }
}

bool rb_font(struct ribbon *b, struct rdoc *d) {
    struct ui *u = b->u;
    u32 rev = d->rev;
    bool typed = d->typing, used = false;
    struct cattr a = rd_look(d), v = a;
    struct rect q = rb_space(b, 256), r1 = cut_top(&q, 29), r2 = q;
    color c;
    const char *f = fnt_menu(u, center(cut_left(&r1, 128), 124, 27), d->font, d->nfont, a.font);
    if (f) {
        v.font = rd_font(d, f);
        rd_chars(d, RC_FONT, v);
        used = true;
    }
    static const int Z[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 32, 36, 44, 54, 72, 96 };
    static char sizes[256];
    int n = 0, k = 0, at = -1, half[24];
    for (int i = 0; i < LEN(Z); i++) {
        if (at < 0 && a.size <= Z[i] * 2) {
            if (a.size < Z[i] * 2) {
                n += snprintf(sizes + n, sizeof(sizes) - n, "%s%g", k ? "|" : "", a.size / 2.0);
                half[k++] = a.size;
            }
            at = a.size < Z[i] * 2 ? k - 1 : k;
        }
        n += snprintf(sizes + n, sizeof(sizes) - n, "%s%d", k ? "|" : "", Z[i]);
        half[k++] = Z[i] * 2;
    }
    if (at < 0) {
        snprintf(sizes + n, sizeof(sizes) - n, "|%g", a.size / 2.0);
        half[k++] = a.size;
        at = k - 1;
    }
    static int sz;
    sz = at;
    struct rect zr = center(cut_left(&r1, 62), 58, 27);
    if (dropdown(u, zr, sizes, &sz)) {
        v.size = half[sz];
        rd_chars(d, RC_SIZE, v);
        used = true;
    }
    tooltip(u, zr, "Size");
    for (int up = 1; up >= 0; up--) {
        struct rect g = center(cut_left(&r1, 31), 29, 27);
        bool did = button(u, g, " ", B_GHOST);
        text(u->c, F_MED, up ? T.fs + 3 : T.fs - 0.5f, g.x + 6, g.y + (up ? 4 : 7), "A", T.text);
        icon(u->c, up ? "chevron-up" : "chevron-down", R(g.x + 17, g.y + 4, 9, 9), T.accent);
        if (did) {
            v = a;
            int i = 0;
            if (up) {
                while (i < LEN(Z) - 1 && Z[i] * 2 <= a.size) i++;
            } else {
                i = LEN(Z) - 1;
                while (i > 0 && Z[i] * 2 >= a.size) i--;
            }
            v.size = Z[i] * 2;
            rd_chars(d, RC_SIZE, v);
            used = true;
        }
        tooltip(u, g, up ? "Larger letters" : "Smaller letters");
    }
    static const struct {
        int f;
        const char *i, *t;
    } F[] = { { C_BOLD, "bold", "Bold (Ctrl+B)" }, { C_ITALIC, "italic", "Italic (Ctrl+I)" },
        { C_UNDER, "underline", "Underline (Ctrl+U)" }, { C_STRIKE, "strike", "Strikethrough" } };
    for (int i = 0; i < LEN(F); i++)
        if (tool(u, &r2, F[i].i, F[i].t, a.fl & F[i].f)) {
            v = a;
            v.fl ^= F[i].f;
            rd_chars(d, F[i].f, v);
            used = true;
        }
    for (int i = 0; i < 2; i++) {
        int bit = i ? C_SUB : C_SUPER;
        struct rect g = center(cut_left(&r2, 31), 29, 29);
        if (button(u, g, " ", B_GHOST | (a.fl & bit ? B_ON : 0))) {
            v = a;
            v.fl = (v.fl & ~(C_SUPER | C_SUB)) | (a.fl & bit ? 0 : bit);
            rd_chars(d, C_SUPER | C_SUB, v);
            used = true;
        }
        text(u->c, F_MED, T.fs, g.x + 6, g.y + (i ? 5 : 8), "x", T.text);
        text(u->c, F_MED, T.fs - 4, g.x + 15, g.y + (i ? 13 : 5), "2", T.accent);
        tooltip(u, g, i ? "Low letters, as in H₂O" : "High letters, as in m²");
    }
    if (color_tool(u, &r2, "text-cursor", "Text colour", &d->type.col, a.col, "Automatic", &c)) {
        v = a;
        v.col = c;
        rd_chars(d, RC_COLOR, v);
        used = true;
    }
    if (color_tool(u, &r2, "highlighter", "Highlight", &d->type.hi, a.hi, "None", &c)) {
        v = a;
        v.hi = c;
        rd_chars(d, RC_HI, v);
        used = true;
    }
    rb_name(b, "Font");
    return used || d->rev != rev || d->typing != typed;
}

bool rb_para(struct ribbon *b, struct rdoc *d, bool page) {
    struct ui *u = b->u;
    u32 rev = d->rev;
    struct pattr p;
    same_rows(d, &p);
    struct rect q = rb_space(b, page ? 186 : 155), r1 = cut_top(&q, 29), r2 = q;
    if (tool(u, &r1, "list", "Bullets", p.list == LS_BULLET))
        rd_paras(d, RP_LIST, (struct pattr){ .list = p.list == LS_BULLET ? 0 : LS_BULLET });
    if (tool(u, &r1, "list-number", "Numbers", p.list == LS_NUMBER))
        rd_paras(d, RP_LIST, (struct pattr){ .list = p.list == LS_NUMBER ? 0 : LS_NUMBER });
    if (page && tool(u, &r1, "list-check", "Check list", p.list == LS_CHECK))
        rd_paras(d, RP_LIST, (struct pattr){ .list = p.list == LS_CHECK ? 0 : LS_CHECK });
    if (tool(u, &r1, "outdent", "Less indentation (Shift+Tab)", false))
        rd_paras(d, RP_INDENT, (struct pattr){ .left = -24 });
    if (tool(u, &r1, "indent", "More indentation (Tab)", false)) rd_paras(d, RP_INDENT, (struct pattr){ .left = 24 });
    static const char *const AI[] = { "align-left", "align-center", "align-right", "align-justify" },
                             *const AT[] = { "Left (Ctrl+L)", "Centre (Ctrl+E)", "Right (Ctrl+R)", "Justify (Ctrl+J)" };
    for (int i = 0; i < (page ? 4 : 3); i++)
        if (tool(u, &r2, AI[i], AT[i], p.align == i)) rd_paras(d, RP_ALIGN, (struct pattr){ .align = i });
    static const float LH[] = { 1, 1.15f, 1.3f, 1.5f, 2 }, SP[] = { 0, 4, 7, 12, 20 };
    if (tool(u, &r2, "line-height", "Line and paragraph spacing", false)) menu_open(u, "rb_spacing");
    static char it[300];
    int n = 0;
    for (int i = 0; i < 5; i++)
        n += snprintf(it + n, sizeof(it) - n, "%s%sLines: %s", i ? "|" : "", fabsf(p.line - LH[i]) < 0.03f ? "*" : "",
            ((const char *[]){ "single", "1.15", "1.3", "1.5", "double" })[i]);
    n += snprintf(it + n, sizeof(it) - n, "|-");
    for (int i = 0; i < 5; i++)
        n += snprintf(it + n, sizeof(it) - n, "|%sSpace after: %s", fabsf(p.after - SP[i]) < 0.5f ? "*" : "",
            ((const char *[]){ "none", "small", "normal", "large", "very large" })[i]);
    int m = menu(u, "rb_spacing", it);
    if (m >= 0 && m < 5) rd_paras(d, RP_LINE, (struct pattr){ .line = LH[m] });
    else if (m > 5) rd_paras(d, RP_AFTER, (struct pattr){ .after = SP[m - 6] });
    color c;
    if (page && color_tool(u, &r2, "bucket", "Colour behind the paragraph", "rb_shade", p.shade, "None", &c))
        rd_paras(d, RP_SHADE, (struct pattr){ .shade = c });
    rb_name(b, "Paragraph");
    return d->rev != rev;
}

const char *sign_grid(struct ui *u, struct rect at, bool *open) {
    static const char *const S[] = { "–", "—", "…", "•", "·", "§", "¶", "†", "©", "®", "™", "°", "€", "£", "¥", "₹",
        "¢", "±", "×", "÷", "≠", "≈", "≤", "≥", "∞", "√", "∑", "∫", "π", "µ", "α", "β", "γ", "δ", "λ", "Ω", "½", "⅓",
        "¼", "¾", "²", "³", "₂", "←", "→", "↑", "↓", "⇒", "✓", "✗", "★", "☆", "♥", "♦", "“", "”", "‘", "’", "«", "»",
        "¿", "¡", "ß", "ñ", "ç", "é", "ø", "æ", "ł", "ő" };
    const char *got_ = NULL;
    struct rect q = popover(u, at, 336, 258, open);
    float s = q.w / 10;
    for (int i = 0; i < LEN(S); i++) {
        struct rect k = inset(R(q.x + i % 10 * s, q.y + i / 10 * s, s, s), 1.5f);
        NOTE("button\t%s", S[i]);
        int h = ui_hit(u, ui_id(u, "sign", i, 0), k);
        round_fill(u->c, k, 5, h & H_HOVER ? alpha(T.accent, 0.4f) : T.field);
        text_in(u->c, k, A_CENTER, F_REG, 16, S[i], T.text);
        if (h & H_CLICK) got_ = S[i];
    }
    popover_end(u);
    if (got_) {
        *open = false;
        u->again = true;
    }
    return got_;
}
