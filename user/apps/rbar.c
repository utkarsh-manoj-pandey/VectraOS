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

static bool same_rows(const struct rdoc *d, struct pattr *a) {
    struct rpos f = d->a, t = d->c;
    if (f.p > t.p) {
        f = d->c;
        t = d->a;
    }
    *a = d->p[f.p]->a;
    return f.p == t.p;
}

bool rich_tools(struct ui *u, struct rect *b, struct rdoc *d, bool page) {
    u32 rev = d->rev;
    bool typed = d->typing;
    struct cattr a = rd_look(d), v = a;
    struct pattr p;
    same_rows(d, &p);
    static char items[1400], sizes[256];
    color c;
    bool wide = b->w > (page ? 770 : 660);
    int f = a.font;
    *items = 0;
    for (int i = 0, n = 0; i < d->nfont; i++)
        n += snprintf(items + n, sizeof(items) - n, "%s%.40s", i ? "|" : "",
            i == 0       ? "Inter"
                : i == 1 ? "Liberation Serif"
                : i == 2 ? "JetBrains Mono"
                         : d->font[i]);
    if (b->w > 120) {
        struct rect r = center(cut_left(b, wide ? 124 : 104), wide ? 118 : 98, 29);
        static int fs;
        fs = f;
        if (dropdown(u, r, items, &fs)) {
            v.font = fs;
            rd_chars(d, RC_FONT, v);
        }
        tooltip(u, r, "Font");
    }
    static const int Z[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 32, 36, 44, 54, 72, 96 };
    int n = 0, k = 0, at = -1;
    int half[24];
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
    if (b->w > 70) {
        struct rect r = center(cut_left(b, 66), 62, 29);
        static int sz;
        sz = at;
        if (dropdown(u, r, sizes, &sz)) {
            v.size = half[sz];
            rd_chars(d, RC_SIZE, v);
        }
        tooltip(u, r, "Size");
    }
    tool_gap(u, b);
    static const struct {
        int f;
        const char *i, *t;
    } F[] = { { C_BOLD, "bold", "Bold (Ctrl+B)" }, { C_ITALIC, "italic", "Italic (Ctrl+I)" },
        { C_UNDER, "underline", "Underline (Ctrl+U)" }, { C_STRIKE, "strike", "Strikethrough" } };
    for (int i = 0; i < (wide ? 4 : 3); i++)
        if (tool(u, b, F[i].i, F[i].t, a.fl & F[i].f)) {
            v = a;
            v.fl ^= F[i].f;
            rd_chars(d, F[i].f, v);
        }
    if (color_tool(u, b, "text-cursor", "Text colour", &d->type.col, a.col, "Automatic", &c)) {
        v = a;
        v.col = c;
        rd_chars(d, RC_COLOR, v);
    }
    if (color_tool(u, b, "highlighter", "Highlight", &d->type.hi, a.hi, "None", &c)) {
        v = a;
        v.hi = c;
        rd_chars(d, RC_HI, v);
    }
    tool_gap(u, b);
    static const char *const AI[] = { "align-left", "align-center", "align-right", "align-justify" },
                             *const AT[] = { "Left (Ctrl+L)", "Centre (Ctrl+E)", "Right (Ctrl+R)", "Justify (Ctrl+J)" };
    if (wide) {
        for (int i = 0; i < (page ? 4 : 3); i++)
            if (tool(u, b, AI[i], AT[i], p.align == i)) rd_paras(d, RP_ALIGN, (struct pattr){ .align = i });
    } else {
        if (tool(u, b, AI[p.align & 3], "Alignment", false)) menu_open(u, "align");
        int m = menu(u, "align",
            "align-left:Left\tCtrl+L|align-center:Centre\tCtrl+E|align-right:Right\tCtrl+R|align-justify:Justify\tCtrl+J");
        if (m >= 0) rd_paras(d, RP_ALIGN, (struct pattr){ .align = m });
    }
    tool_gap(u, b);
    if (tool(u, b, "list", "Bullets", p.list == LS_BULLET))
        rd_paras(d, RP_LIST, (struct pattr){ .list = p.list == LS_BULLET ? 0 : LS_BULLET });
    if (tool(u, b, "list-number", "Numbers", p.list == LS_NUMBER))
        rd_paras(d, RP_LIST, (struct pattr){ .list = p.list == LS_NUMBER ? 0 : LS_NUMBER });
    if (page && tool(u, b, "list-check", "Check list", p.list == LS_CHECK))
        rd_paras(d, RP_LIST, (struct pattr){ .list = p.list == LS_CHECK ? 0 : LS_CHECK });
    if (wide) {
        if (tool(u, b, "outdent", "Less indentation (Shift+Tab)", false))
            rd_paras(d, RP_INDENT, (struct pattr){ .left = -24 });
        if (tool(u, b, "indent", "More indentation (Tab)", false)) rd_paras(d, RP_INDENT, (struct pattr){ .left = 24 });
    }
    static const float LH[] = { 1, 1.15f, 1.3f, 1.5f, 2 }, SP[] = { 0, 4, 7, 12, 20 };
    if (tool(u, b, "line-height", "Line and paragraph spacing", false)) menu_open(u, "spacing");
    static char it[300];
    n = 0;
    for (int i = 0; i < 5; i++)
        n += snprintf(it + n, sizeof(it) - n, "%s%sLines: %s", i ? "|" : "", fabsf(p.line - LH[i]) < 0.03f ? "*" : "",
            ((const char *[]){ "single", "1.15", "1.3", "1.5", "double" })[i]);
    n += snprintf(it + n, sizeof(it) - n, "|-");
    for (int i = 0; i < 5; i++)
        n += snprintf(it + n, sizeof(it) - n, "|%sSpace after: %s", fabsf(p.after - SP[i]) < 0.5f ? "*" : "",
            ((const char *[]){ "none", "small", "normal", "large", "very large" })[i]);
    int m = menu(u, "spacing", it);
    if (m >= 0 && m < 5) rd_paras(d, RP_LINE, (struct pattr){ .line = LH[m] });
    else if (m > 5) rd_paras(d, RP_AFTER, (struct pattr){ .after = SP[m - 6] });
    return d->rev != rev || d->typing != typed;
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
