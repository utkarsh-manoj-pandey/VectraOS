// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal: an xterm-compatible emulator with tabs, 24-bit colour, history, mouse support and colour schemes.
#include "apps.h"
#include <termios.h>

// ---- colours ------------------------------------------------------------------------------------
const struct scheme term_schemes[] = {
    { "Aura", 0xE6E9F2, 0x12131C, 0x7C5CFF,
        { 0x2A2D3A, 0xF47174, 0x5FD38D, 0xF2C66D, 0x6EA8FE, 0xB794F6, 0x5BC8D8, 0xC9CFDD, 0x565B6E, 0xFF8F91, 0x86EFAC,
            0xFFDD8F, 0x93C1FF, 0xCFB5FF, 0x86E3EF, 0xFFFFFF } },
    { "Paper", 0x2B303B, 0xFAF8F3, 0x3B4256,
        { 0x2B303B, 0xC0392B, 0x2F855A, 0xA36A00, 0x2B6CB0, 0x8E44AD, 0x0F7B8A, 0x8A8F9C, 0x5A6070, 0xE04B3A, 0x38A169,
            0xC68400, 0x3182CE, 0xA55EC4, 0x1595A8, 0x1A1D24 } },
    { "Nord", 0xD8DEE9, 0x2E3440, 0x88C0D0,
        { 0x3B4252, 0xBF616A, 0xA3BE8C, 0xEBCB8B, 0x81A1C1, 0xB48EAD, 0x88C0D0, 0xE5E9F0, 0x4C566A, 0xD0727B, 0xB4CF9D,
            0xF5D99B, 0x92B2D2, 0xC59FBE, 0x8FBCBB, 0xECEFF4 } },
    { "Solar Dark", 0x93A1A1, 0x002B36, 0x93A1A1,
        { 0x073642, 0xDC322F, 0x859900, 0xB58900, 0x268BD2, 0xD33682, 0x2AA198, 0xEEE8D5, 0x586E75, 0xCB4B16, 0x9DB400,
            0xD0A215, 0x5AA9E0, 0x6C71C4, 0x4CC2B8, 0xFDF6E3 } },
    { "Solar Light", 0x586E75, 0xFDF6E3, 0x586E75,
        { 0x073642, 0xDC322F, 0x859900, 0xB58900, 0x268BD2, 0xD33682, 0x2AA198, 0x93A1A1, 0x586E75, 0xCB4B16, 0x6F8000,
            0x9A7400, 0x1F78B5, 0x6C71C4, 0x1F8A82, 0x002B36 } },
    { "Coffee", 0xEBDBB2, 0x282420, 0xFE8019,
        { 0x3C3630, 0xCC4B3C, 0x98971A, 0xD79921, 0x6A9FB5, 0xB16286, 0x689D6A, 0xA89984, 0x7C6F64, 0xFB5A45, 0xB8BB26,
            0xFABD2F, 0x83B5C9, 0xD3869B, 0x8EC07C, 0xFBF1C7 } },
    { "Candy", 0xF8F8F2, 0x282A36, 0xFF79C6,
        { 0x3A3D4D, 0xFF5555, 0x50FA7B, 0xF1FA8C, 0x8AA6F9, 0xFF79C6, 0x8BE9FD, 0xD0D0DA, 0x6272A4, 0xFF7777, 0x7BFFA0,
            0xFFFFB0, 0xA9BFFF, 0xFFA0DA, 0xB0F3FF, 0xFFFFFF } },
    { "Green Screen", 0x5CFF8A, 0x07140B, 0x5CFF8A,
        { 0x0F2A17, 0x3CC265, 0x5CFF8A, 0x8CFFB0, 0x35A85A, 0x6FE896, 0x7BFFB0, 0xB8FFD0, 0x2A6B40, 0x4FE07C, 0x8CFFB0,
            0xB8FFD0, 0x4CCB74, 0x92F7B2, 0xA6FFC9, 0xE0FFEA } },
    { "Amber", 0xFFB641, 0x1A1005, 0xFFB641,
        { 0x33210C, 0xD98A1F, 0xFFB641, 0xFFD27A, 0xC07A18, 0xF0A030, 0xFFC560, 0xFFE3B0, 0x7A5218, 0xF09A25, 0xFFC560,
            0xFFE3B0, 0xE09020, 0xFFB050, 0xFFD890, 0xFFF3DC } },
    { "Commander", 0xE8E8E8, 0x0A1A6B, 0xFFFF55,
        { 0x000000, 0xE05050, 0x40D040, 0xE0B040, 0x6080FF, 0xE060E0, 0x40D0D0, 0xC8C8C8, 0x707080, 0xFF7070, 0x70FF70,
            0xFFFF70, 0x90A8FF, 0xFF90FF, 0x80FFFF, 0xFFFFFF } },
};

const int nterm_schemes = LEN(term_schemes);

static const struct scheme *sch(void) {
    for (int i = 0; i < LEN(term_schemes); i++)
        if (!strcmp(term_schemes[i].name, P.term_theme)) return &term_schemes[i];
    return &term_schemes[0];
}

// ---- screen model -------------------------------------------------------------------------------
enum {
    A_BOLD = 1,
    A_DIM = 2,
    A_ITAL = 4,
    A_UNDER = 8,
    A_INV = 16,
    A_STRIKE = 32,
    A_HIDE = 64,
    A_WIDE = 128,
    A_SPACER = 256,
    HISTORY = 5000
};

// colours: 0 default, 1..256 palette + 1, 0x1000000 | rgb
struct cell {
    u32 ch, fg, bg;
    u16 at;
};

struct hline {
    struct cell *c;
    int n;
    bool wrap;
};

struct pen {
    u32 fg, bg;
    u16 at;
};

struct term {
    int fd;
    pid_t pid;
    int cols, rows, x, y, top, bot;
    struct cell *scr, *other;
    bool *wrap;
    struct pen pen, spen;
    int sx, sy, osx, osy;
    bool wrapnext, alt, autowrap, origin, insert, appcur, appkey, paste, showcur, focusrep, dead, dirty, emb;
    int mouse, sgr, cshape, code;
    struct hline *hist;
    int nhist, hstart;
    float view;
    int st, np, par[16], sub;
    char inter, osc[4096];
    int no;
    u32 cp;
    int left;
    bool g[2];
    int gl;
    u32 lastch;
    u8 tabs[1024];
    char title[128], cwd[PATH_MAX];
    struct {
        int ay, ax, by, bx, kind;
        bool on;
    } sel;
    int mx, my, mbtn;
    char find[128];
    bool finding;
    struct term *next;
};

static struct term *all, *tabs[16];
static int ntabs, cur;
static float fs, cw, ch;
static struct win *win;
static char *primary;
static int menu_at;
static char *typed;  // --type: waits for the shell, and is not run

static struct cell *row_of(struct term *t, int y) { return t->scr + (size_t)y * t->cols; }

static void blank(struct term *t, struct cell *c, int n) {
    for (int i = 0; i < n; i++) c[i] = (struct cell){ 0, 0, t->pen.bg, 0 };
}

static void to_history(struct term *t, int y) {
    if (t->alt) return;
    struct cell *c = row_of(t, y);
    int n = t->cols;
    while (n > 0 && !c[n - 1].ch && !c[n - 1].bg && !c[n - 1].at) n--;
    if (!t->hist) t->hist = calloc(HISTORY, sizeof(*t->hist));
    struct hline *h;
    if (t->nhist == HISTORY) {
        h = &t->hist[t->hstart];
        t->hstart = (t->hstart + 1) % HISTORY;
        free(h->c);
        if (t->sel.on) {
            t->sel.ay--;
            t->sel.by--;
        }
    } else h = &t->hist[(t->hstart + t->nhist++) % HISTORY];
    h->c = n ? malloc(n * sizeof(struct cell)) : NULL;
    if (n) memcpy(h->c, c, n * sizeof(struct cell));
    h->n = n;
    h->wrap = t->wrap[y];
    if (t->view > 0) t->view++;
}

static void scroll_up(struct term *t, int top, int n) {
    n = MIN(n, t->bot - top + 1);
    if (n < 1) return;
    if (!top)
        for (int i = 0; i < n; i++) to_history(t, i);
    int keep = t->bot - top + 1 - n;
    memmove(row_of(t, top), row_of(t, top + n), (size_t)keep * t->cols * sizeof(struct cell));
    memmove(t->wrap + top, t->wrap + top + n, keep);
    for (int i = top + keep; i <= t->bot; i++) {
        blank(t, row_of(t, i), t->cols);
        t->wrap[i] = false;
    }
}

static void scroll_down(struct term *t, int top, int n) {
    n = MIN(n, t->bot - top + 1);
    if (n < 1) return;
    int keep = t->bot - top + 1 - n;
    memmove(row_of(t, top + n), row_of(t, top), (size_t)keep * t->cols * sizeof(struct cell));
    memmove(t->wrap + top + n, t->wrap + top, keep);
    for (int i = top; i < top + n; i++) {
        blank(t, row_of(t, i), t->cols);
        t->wrap[i] = false;
    }
}

static void line_feed(struct term *t) {
    if (t->y == t->bot) scroll_up(t, t->top, 1);
    else if (t->y < t->rows - 1) t->y++;
}

static bool is_wide(u32 c) {
    return c >= 0x1100 &&
        (c <= 0x115F || (c >= 0x2E80 && c <= 0xA4CF && c != 0x303F) || (c >= 0xAC00 && c <= 0xD7A3) ||
            (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE6F) || (c >= 0xFF00 && c <= 0xFF60) ||
            (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F300 && c <= 0x1F64F) || (c >= 0x1F680 && c <= 0x1F6FF) ||
            (c >= 0x1F900 && c <= 0x1FAFF) || (c >= 0x20000 && c <= 0x3FFFD));
}

static bool is_zero(u32 c) {
    return (c >= 0x300 && c <= 0x36F) || c == 0x200B || c == 0x200C || c == 0x200D || c == 0xFEFF ||
        (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x20D0 && c <= 0x20FF);
}

static void put(struct term *t, u32 c) {
    static const u16 G[] = { 0x25C6, 0x2592, 0x2409, 0x240C, 0x240D, 0x240A, 0xB0, 0xB1, 0x2424, 0x240B, 0x2518, 0x2510,
        0x250C, 0x2514, 0x253C, 0x23BA, 0x23BB, 0x2500, 0x23BC, 0x23BD, 0x251C, 0x2524, 0x2534, 0x252C, 0x2502, 0x2264,
        0x2265, 0x3C0, 0x2260, 0xA3, 0xB7 };
    if (t->g[t->gl] && c >= 0x60 && c <= 0x7E) c = G[c - 0x60];
    if (is_zero(c)) return;
    int w = is_wide(c) ? 2 : 1;
    if ((t->wrapnext || t->x + w > t->cols) && t->autowrap) {
        t->wrap[t->y] = true;
        t->x = 0;
        line_feed(t);
    }
    t->wrapnext = false;
    if (t->x + w > t->cols) t->x = t->cols - w;
    struct cell *r = row_of(t, t->y);
    if (t->insert) { memmove(r + t->x + w, r + t->x, (t->cols - t->x - w) * sizeof(*r)); }
    if (r[t->x].at & A_SPACER && t->x) r[t->x - 1].ch = 0;
    r[t->x] = (struct cell){ c == ' ' ? 0 : c, t->pen.fg, t->pen.bg, t->pen.at | (w == 2 ? A_WIDE : 0) };
    if (w == 2 && t->x + 1 < t->cols) r[t->x + 1] = (struct cell){ 0, t->pen.fg, t->pen.bg, A_SPACER };
    t->lastch = c;
    if (t->x + w >= t->cols) t->wrapnext = true, t->x = t->cols - 1;
    else t->x += w;
}

static void reply(struct term *t, const char *s) {
    if (t->fd >= 0) write(t->fd, s, strlen(s));
}

static void move_to(struct term *t, int x, int y) {
    t->x = CLAMP(x, 0, t->cols - 1);
    t->y = CLAMP(y, 0, t->rows - 1);
    t->wrapnext = false;
}

static void save_cur(struct term *t) {
    t->sx = t->x;
    t->sy = t->y;
    t->spen = t->pen;
}

static void rest_cur(struct term *t) {
    move_to(t, t->sx, t->sy);
    t->pen = t->spen;
}

static void alt_screen(struct term *t, bool on, bool clr) {
    if (on == t->alt) return;
    struct cell *x = t->scr;
    t->scr = t->other;
    t->other = x;
    t->alt = on;
    if (on && clr) {
        struct pen p = t->pen;
        t->pen = (struct pen){ 0 };
        blank(t, t->scr, t->cols * t->rows);
        t->pen = p;
    }
    memset(t->wrap, 0, t->rows);
    t->view = 0;
    t->sel.on = false;
}

static void reset(struct term *t) {
    t->pen = (struct pen){ 0 };
    t->top = 0;
    t->bot = t->rows - 1;
    t->autowrap = t->showcur = true;
    t->origin = t->insert = t->appcur = t->appkey = t->paste = t->focusrep = false;
    t->mouse = t->sgr = t->cshape = 0;
    t->g[0] = t->g[1] = false;
    t->gl = 0;
    if (t->alt) alt_screen(t, false, false);
    blank(t, t->scr, t->cols * t->rows);
    memset(t->wrap, 0, t->rows);
    move_to(t, 0, 0);
    for (int i = 0; i < LEN(t->tabs); i++) t->tabs[i] = i % 8 == 0;
}

static void modes(struct term *t, bool on) {
    for (int i = 0; i < MAX(t->np, 1); i++) {
        int p = t->par[i];
        if (t->inter != '?') {
            if (p == 4) t->insert = on;
            continue;
        }
        switch (p) {
        case 1: t->appcur = on; break;
        case 6:
            t->origin = on;
            move_to(t, 0, on ? t->top : 0);
            break;
        case 7: t->autowrap = on; break;
        case 25: t->showcur = on; break;
        case 9:
        case 1000:
        case 1002:
        case 1003: t->mouse = on ? p : 0; break;
        case 1004: t->focusrep = on; break;
        case 1006: t->sgr = on; break;
        case 47:
        case 1047: alt_screen(t, on, true); break;
        case 1048:
            if (on) save_cur(t);
            else rest_cur(t);
            break;
        case 1049:
            if (on) save_cur(t);
            alt_screen(t, on, true);
            if (!on) rest_cur(t);
            break;
        case 2004: t->paste = on; break;
        }
    }
}

static void sgr(struct term *t) {
    if (!t->np) t->np = 1;
    for (int i = 0; i < t->np; i++) {
        int p = t->par[i];
        struct pen *q = &t->pen;
        u32 *c = p == 38 ? &q->fg : &q->bg;
        if (p == 0) *q = (struct pen){ 0 };
        else if (p == 1) q->at |= A_BOLD;
        else if (p == 2) q->at |= A_DIM;
        else if (p == 3) q->at |= A_ITAL;
        else if (p == 4 || p == 21) q->at |= A_UNDER;
        else if (p == 7) q->at |= A_INV;
        else if (p == 8) q->at |= A_HIDE;
        else if (p == 9) q->at |= A_STRIKE;
        else if (p == 22) q->at &= ~(A_BOLD | A_DIM);
        else if (p == 23) q->at &= ~A_ITAL;
        else if (p == 24) q->at &= ~A_UNDER;
        else if (p == 27) q->at &= ~A_INV;
        else if (p == 28) q->at &= ~A_HIDE;
        else if (p == 29) q->at &= ~A_STRIKE;
        else if (p >= 30 && p <= 37) q->fg = p - 29;
        else if (p >= 40 && p <= 47) q->bg = p - 39;
        else if (p >= 90 && p <= 97) q->fg = p - 81;
        else if (p >= 100 && p <= 107) q->bg = p - 91;
        else if (p == 39) q->fg = 0;
        else if (p == 49) q->bg = 0;
        else if ((p == 38 || p == 48) && i + 2 < t->np && t->par[i + 1] == 5) {
            *c = (t->par[i + 2] & 255) + 1;
            i += 2;
        } else if ((p == 38 || p == 48) && i + 4 < t->np && t->par[i + 1] == 2) {
            *c = 0x1000000 | (t->par[i + 2] & 255) << 16 | (t->par[i + 3] & 255) << 8 | (t->par[i + 4] & 255);
            i += 4;
        }
    }
}

static void csi(struct term *t, int c) {
    int a = t->np ? t->par[0] : 0, n = MAX(a, 1), b = t->np > 1 ? t->par[1] : 0;
    struct cell *r = row_of(t, t->y);
    if (t->inter && t->inter != '?' && !(c == 'q' && t->inter == ' ') && !(c == 'c' && t->inter == '>') && c != 'p')
        return;
    switch (c) {
    case 'A': move_to(t, t->x, MAX(t->y - n, t->y >= t->top ? t->top : 0)); break;
    case 'B':
    case 'e': move_to(t, t->x, MIN(t->y + n, t->y <= t->bot ? t->bot : t->rows - 1)); break;
    case 'C':
    case 'a': move_to(t, t->x + n, t->y); break;
    case 'D': move_to(t, t->x - n, t->y); break;
    case 'E': move_to(t, 0, t->y + n); break;
    case 'F': move_to(t, 0, t->y - n); break;
    case 'G':
    case '`': move_to(t, n - 1, t->y); break;
    case 'd': move_to(t, t->x, n - 1); break;
    case 'H':
    case 'f': move_to(t, MAX(b, 1) - 1, n - 1 + (t->origin ? t->top : 0)); break;
    case 'I':
        while (n-- && t->x < t->cols - 1) {
            do t->x++;
            while (t->x < t->cols - 1 && !t->tabs[t->x]);
        }
        break;
    case 'Z':
        while (n-- && t->x > 0) {
            do t->x--;
            while (t->x > 0 && !t->tabs[t->x]);
        }
        break;
    case 'J':
        if (a == 0) {
            blank(t, r + t->x, t->cols - t->x);
            for (int i = t->y + 1; i < t->rows; i++) {
                blank(t, row_of(t, i), t->cols);
                t->wrap[i] = false;
            }
        } else if (a == 1) {
            for (int i = 0; i < t->y; i++) blank(t, row_of(t, i), t->cols);
            blank(t, r, t->x + 1);
        } else {
            if (a == 2 && !t->alt) {
                int last = t->rows - 1;
                while (last >= 0) {
                    struct cell *q = row_of(t, last);
                    int k = 0;
                    while (k < t->cols && !q[k].ch) k++;
                    if (k < t->cols) break;
                    last--;
                }
                for (int i = 0; i <= last; i++) to_history(t, i);
            }
            if (a == 3) {
                for (int i = 0; i < t->nhist; i++) free(t->hist[(t->hstart + i) % HISTORY].c);
                t->nhist = t->hstart = 0;
                t->view = 0;
            } else
                for (int i = 0; i < t->rows; i++) {
                    blank(t, row_of(t, i), t->cols);
                    t->wrap[i] = false;
                }
        }
        t->wrapnext = false;
        break;
    case 'K':
        if (a == 0) blank(t, r + t->x, t->cols - t->x);
        else if (a == 1) blank(t, r, t->x + 1);
        else blank(t, r, t->cols);
        t->wrapnext = false;
        break;
    case 'L':
        if (t->y >= t->top && t->y <= t->bot) scroll_down(t, t->y, n);
        break;
    case 'M':
        if (t->y >= t->top && t->y <= t->bot) {
            bool al = t->alt;
            t->alt = true;
            scroll_up(t, t->y, n);
            t->alt = al;
        }
        break;
    case 'P':
        n = MIN(n, t->cols - t->x);
        memmove(r + t->x, r + t->x + n, (t->cols - t->x - n) * sizeof(*r));
        blank(t, r + t->cols - n, n);
        break;
    case '@':
        n = MIN(n, t->cols - t->x);
        memmove(r + t->x + n, r + t->x, (t->cols - t->x - n) * sizeof(*r));
        blank(t, r + t->x, n);
        break;
    case 'X': blank(t, r + t->x, MIN(n, t->cols - t->x)); break;
    case 'S': scroll_up(t, t->top, n); break;
    case 'T':
        if (t->np <= 1) scroll_down(t, t->top, n);
        break;
    case 'b':
        if (t->lastch)
            while (n-- > 0) put(t, t->lastch);
        break;
    case 'm': sgr(t); break;
    case 'h': modes(t, true); break;
    case 'l': modes(t, false); break;
    case 'r':
        if (t->inter) break;
        t->top = CLAMP(n - 1, 0, t->rows - 1);
        t->bot = b ? CLAMP(b - 1, 0, t->rows - 1) : t->rows - 1;
        if (t->top >= t->bot) {
            t->top = 0;
            t->bot = t->rows - 1;
        }
        move_to(t, 0, t->origin ? t->top : 0);
        break;
    case 's': save_cur(t); break;
    case 'u': rest_cur(t); break;
    case 'g':
        if (a == 0) t->tabs[t->x] = 0;
        else if (a == 3) memset(t->tabs, 0, sizeof(t->tabs));
        break;
    case 'n':
        if (a == 6)
            reply(t, sfmt("\033[%s%d;%dR", t->inter == '?' ? "?" : "", t->y + 1 - (t->origin ? t->top : 0), t->x + 1));
        else if (a == 5) reply(t, "\033[0n");
        break;
    case 'c': reply(t, t->inter == '>' ? "\033[>41;354;0c" : "\033[?62;22c"); break;
    case 'q':
        if (t->inter == ' ') t->cshape = a;
        break;
    case 't':
        if (a == 18) reply(t, sfmt("\033[8;%d;%dt", t->rows, t->cols));
        break;
    case 'p':
        if (t->inter == '!') reset(t);
        break;
    }
}

static u32 pal(int i) {
    const struct scheme *s = sch();
    if (i < 16) return s->c[i];
    if (i < 232) {
        i -= 16;
        int r = i / 36, g = i / 6 % 6, b = i % 6;
        return (r ? r * 40 + 55 : 0) << 16 | (g ? g * 40 + 55 : 0) << 8 | (b ? b * 40 + 55 : 0);
    }
    i = (i - 232) * 10 + 8;
    return i << 16 | i << 8 | i;
}

static void osc(struct term *t) {
    t->osc[t->no] = 0;
    int k = atoi(t->osc);
    char *v = strchr(t->osc, ';');
    if (!v) return;
    v++;
    if (k == 0 || k == 2) snprintf(t->title, sizeof(t->title), "%s", v);
    else if (k == 7) {
        char *p = strstr(v, "://");
        p = p ? strchr(p + 3, '/') : v;
        if (p) snprintf(t->cwd, sizeof(t->cwd), "%s", p);
    } else if ((k == 10 || k == 11) && *v == '?') {
        u32 c = k == 10 ? sch()->fg : sch()->bg;
        reply(t,
            sfmt("\033]%d;rgb:%02x%02x/%02x%02x/%02x%02x\033\\", k, c >> 16 & 255, c >> 16 & 255, c >> 8 & 255,
                c >> 8 & 255, c & 255, c & 255));
    } else if (k == 52) {
        char *b = strchr(v, ';');
        if (b && b[1] != '?') {
            static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            char o[4096];
            int n = 0, bits = 0;
            u32 a = 0;
            for (b++; *b && *b != '='; b++) {
                const char *q = strchr(A, *b);
                if (!q) continue;
                a = a << 6 | (u32)(q - A);
                bits += 6;
                if (bits >= 8) {
                    bits -= 8;
                    o[n++] = a >> bits;
                }
            }
            clipboard_set(o, n);
        }
    }
}

static void feed(struct term *t, const u8 *s, int n) {
    enum { GROUND, ESC, CSI, OSC, OSCE, STR, STRE, CHARSET, HASH };
    for (int i = 0; i < n; i++) {
        u8 c = s[i];
        if (t->st == OSC) {
            if (c == 7) {
                osc(t);
                t->st = GROUND;
            } else if (c == 27) t->st = OSCE;
            else if (t->no < (int)sizeof(t->osc) - 1) t->osc[t->no++] = c;
            continue;
        }
        if (t->st == OSCE) {
            osc(t);
            t->st = GROUND;
            if (c == '\\') continue;
        }
        if (t->st == STR) {
            if (c == 27) t->st = STRE;
            else if (c == 7) t->st = GROUND;
            continue;
        }
        if (t->st == STRE) {
            t->st = c == '\\' ? GROUND : STR;
            continue;
        }
        if (c < 32 && c != 27) {
            t->left = 0;
            switch (c) {
            case 7:
                if (P.ui_sounds) play_sound("click");
                break;
            case 8:
                if (t->x) t->x--;
                t->wrapnext = false;
                break;
            case 9:
                while (t->x < t->cols - 1 && !t->tabs[MIN(++t->x, 1023)]);
                break;
            case 10:
            case 11:
            case 12: line_feed(t); break;
            case 13:
                t->x = 0;
                t->wrapnext = false;
                break;
            case 14: t->gl = 1; break;
            case 15: t->gl = 0; break;
            case 24:
            case 26: t->st = GROUND; break;
            }
            continue;
        }
        if (c == 27) {
            t->st = ESC;
            t->inter = 0;
            t->left = 0;
            continue;
        }
        switch (t->st) {
        case GROUND:
            if (c < 0x80) {
                if (c != 127) put(t, c);
                t->left = 0;
            } else if (c >= 0xC0) {
                t->left = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
                t->cp = c & (0x3F >> t->left);
            } else if (t->left) {
                t->cp = t->cp << 6 | (c & 0x3F);
                if (!--t->left) put(t, t->cp);
            } else put(t, 0xFFFD);
            break;
        case ESC:
            t->st = GROUND;
            switch (c) {
            case '[':
                t->st = CSI;
                t->np = 0;
                memset(t->par, 0, sizeof(t->par));
                t->inter = 0;
                t->sub = 0;
                break;
            case ']':
                t->st = OSC;
                t->no = 0;
                break;
            case 'P':
            case 'X':
            case '^':
            case '_': t->st = STR; break;
            case '(':
            case ')':
            case '*':
            case '+':
                t->st = CHARSET;
                t->inter = c;
                break;
            case '#': t->st = HASH; break;
            case '7': save_cur(t); break;
            case '8': rest_cur(t); break;
            case 'D': line_feed(t); break;
            case 'E':
                t->x = 0;
                line_feed(t);
                break;
            case 'M':
                if (t->y == t->top) scroll_down(t, t->top, 1);
                else if (t->y) t->y--;
                break;
            case 'H': t->tabs[MIN(t->x, 1023)] = 1; break;
            case 'c': reset(t); break;
            case '=': t->appkey = true; break;
            case '>': t->appkey = false; break;
            }
            break;
        case CHARSET:
            if (t->inter == '(' || t->inter == ')') t->g[t->inter == ')'] = c == '0';
            t->st = GROUND;
            break;
        case HASH:
            if (c == '8')
                for (int k = 0; k < t->rows * t->cols; k++) t->scr[k] = (struct cell){ 'E', 0, 0, 0 };
            t->st = GROUND;
            break;
        case CSI:
            if (isdigit(c)) {
                if (!t->np) t->np = 1;
                if (t->sub < 2) {
                    int *p = &t->par[MIN(t->np, 16) - 1];
                    if (*p < 100000) *p = *p * 10 + c - '0';
                }
            } else if (c == ';') {
                if (!t->np) t->np = 1;
                if (t->np < 16) t->np++;
            } else if (c == ':') {
                if (t->np < 16 && t->np) t->np++;
            } else if (c >= 0x40 && c <= 0x7E) {
                t->st = GROUND;
                csi(t, c);
            } else if (c >= 0x20) t->inter = c;
            break;
        }
    }
    t->dirty = true;
}

// ---- processes ----------------------------------------------------------------------------------
// closed, but perhaps not ended yet
static pid_t gone[32];
static int ngone, chld[2] = { -1, -1 };

static void term_free(struct term *t) {
    if (t->fd >= 0) {
        app_watch(t->fd, NULL, NULL);
        close(t->fd);
    }
    if (t->pid > 0) {
        kill(-t->pid, SIGHUP);
        if (!waitpid(t->pid, NULL, WNOHANG) && ngone < LEN(gone)) gone[ngone++] = t->pid;
    }
    for (struct term **p = &all; *p; p = &(*p)->next)
        if (*p == t) {
            *p = t->next;
            break;
        }
    for (int i = 0; i < t->nhist; i++) free(t->hist[(t->hstart + i) % HISTORY].c);
    free(t->hist);
    free(t->scr);
    free(t->other);
    free(t->wrap);
    free(t);
}

static void tab_close(int i) {
    if (i < 0 || i >= ntabs) return;
    term_free(tabs[i]);
    memmove(&tabs[i], &tabs[i + 1], (--ntabs - i) * sizeof(tabs[0]));
    if (cur >= ntabs || (cur > i)) cur = MAX(0, cur - 1);
    if (!ntabs) win_close(win);
    win_redraw(win);
}

static void term_ended(struct term *t, int st) {
    if (t->fd >= 0) {
        app_watch(t->fd, NULL, NULL);
        close(t->fd);
        t->fd = -1;
    }
    t->pid = 0;
    t->dead = true;
    t->code = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
    for (int i = 0; i < ntabs; i++)
        if (tabs[i] == t && !t->finding && !(t->mbtn & 0x1000)) {
            tab_close(i);
            return;
        }
    const char *how = t->code == 137     ? "was stopped; the memory may have run out"
        : t->code > 128 && t->code < 160 ? sfmt("ended by a signal: %s", strsignal(t->code - 128))
        : t->code                        ? sfmt("finished with code %d", t->code)
                                         : "finished";
    char m[200];
    snprintf(m, sizeof(m), "%s\033[0;2m[%s%s]\033[0m", t->x ? "\r\n" : "", how, t->emb ? "" : ". Press Enter to close");
    feed(t, (u8 *)m, strlen(m));
    if (t->emb) t->showcur = false;
    all_dirty();
}

static void on_pty(int fd, void *d) {
    struct term *t = d;
    static u8 b[65536];
    ssize_t n = read(fd, b, sizeof(b));
    if (n > 0) {
        feed(t, b, n);
        all_dirty();
        return;
    }
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    int st = 0;
    if (t->pid <= 0 || waitpid(t->pid, &st, WNOHANG) == t->pid) {
        term_ended(t, st);
        return;
    }
    app_watch(fd, NULL, NULL);  // it gave up the line but still runs: on_child tells when it ends
}

// The program ended. Others that it started in the background may still hold the line, so the end of the line is not
// enough.
static void on_signal(int s) {
    (void)s;
    int e = errno;
    if (write(chld[1], "", 1) < 0) {}
    errno = e;
}

static void on_child(int fd, void *d) {
    (void)d;
    static u8 b[65536];
    while (read(fd, b, sizeof(b)) > 0) {}
    int st;
    for (int i = 0; i < ngone; i++)
        if (waitpid(gone[i], NULL, WNOHANG)) gone[i--] = gone[--ngone];
    for (struct term *t = all, *next; t; t = next) {
        next = t->next;
        if (t->pid <= 0 || waitpid(t->pid, &st, WNOHANG) != t->pid) continue;
        // its last words
        ssize_t n;
        for (int k = 0; k < 256 && t->fd >= 0 && (n = read(t->fd, b, sizeof(b))) > 0; k++) feed(t, b, n);
        term_ended(t, st);
    }
}

static struct term *term_new(const char *dir, const char *cmd) {
    struct term *t = calloc(1, sizeof(*t));
    t->cols = 80;
    t->rows = 24;
    t->scr = calloc(80 * 24, sizeof(struct cell));
    t->other = calloc(80 * 24, sizeof(struct cell));
    t->wrap = calloc(24, 1);
    reset(t);
    snprintf(t->title, sizeof(t->title), "%s", cmd ? cmd : "Terminal");
    t->fd = -1;
    if (cmd) t->mbtn = 0x1000;
    t->next = all;
    all = t;
    if (chld[0] < 0 && !pipe2(chld, O_CLOEXEC | O_NONBLOCK)) {
        struct sigaction a = { .sa_handler = on_signal, .sa_flags = SA_RESTART | SA_NOCLDSTOP };
        sigaction(SIGCHLD, &a, NULL);
        app_watch(chld[0], on_child, NULL);
    }
    int m = open("/dev/ptmx", O_RDWR | O_NOCTTY | O_CLOEXEC | O_NONBLOCK), z = 0, k = -1;
    if (m < 0 || ioctl(m, TIOCSPTLCK, &z) || ioctl(m, TIOCGPTN, &k)) {
        feed(t, (u8 *)"No terminal device\r\n", 20);
        if (m >= 0) close(m);
        return t;
    }
    char sl[32];
    snprintf(sl, sizeof(sl), "/dev/pts/%d", k);
    struct winsize ws = { t->rows, t->cols, 0, 0 };
    ioctl(m, TIOCSWINSZ, &ws);
    pid_t p = fork();
    if (!p) {
        setsid();
        int s = open(sl, O_RDWR);
        ioctl(s, TIOCSCTTY, 0);
        dup2(s, 0);
        dup2(s, 1);
        dup2(s, 2);
        if (s > 2) close(s);
        if (dir && *dir) {
            if (chdir(dir)) {}
        }
        signal(SIGPIPE, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        setenv("TERM", "xterm-256color", 1);
        setenv("COLORTERM", "truecolor", 1);
        const char *sh = getenv("SHELL");
        if (!sh || !*sh) sh = "/bin/sh";
        if (cmd) execl("/bin/sh", "sh", "-c", cmd, NULL);
        const char *n = strrchr(sh, '/');
        execl(sh, sfmt("-%s", n ? n + 1 : sh), NULL);
        execl("/bin/sh", "-sh", NULL);
        _exit(127);
    }
    t->fd = m;
    t->pid = p;
    app_watch(m, on_pty, t);
    return t;
}

static struct term *tab_new(const char *dir, const char *cmd) {
    if (ntabs == LEN(tabs)) return NULL;
    tabs[ntabs++] = term_new(dir, cmd);
    return tabs[cur = ntabs - 1];
}

static void resize(struct term *t, int cols, int rows) {
    cols = CLAMP(cols, 4, 1000);
    rows = CLAMP(rows, 2, 500);
    if (cols == t->cols && rows == t->rows) return;
    int up = !t->alt && t->y >= rows ? t->y - rows + 1 : 0;
    for (int i = 0; i < up; i++) to_history(t, i);
    for (int k = 0; k < 2; k++) {
        struct cell *o = k ? t->other : t->scr, *n = calloc((size_t)cols * rows, sizeof(*n));
        int off = k ? 0 : up;
        for (int y = 0; y < MIN(rows, t->rows - off); y++)
            memcpy(n + (size_t)y * cols, o + (size_t)(y + off) * t->cols, MIN(cols, t->cols) * sizeof(*n));
        free(o);
        if (k) t->other = n;
        else t->scr = n;
    }
    bool *w = calloc(rows, 1);
    for (int y = 0; y < MIN(rows, t->rows - up); y++) w[y] = t->wrap[y + up];
    free(t->wrap);
    t->wrap = w;
    t->cols = cols;
    t->rows = rows;
    t->top = 0;
    t->bot = rows - 1;
    t->y -= up;
    t->x = MIN(t->x, cols - 1);
    t->y = CLAMP(t->y, 0, rows - 1);
    t->sx = MIN(t->sx, cols - 1);
    t->sy = MIN(t->sy, rows - 1);
    t->wrapnext = false;
    t->sel.on = false;
    struct winsize ws = { rows, cols, 0, 0 };
    if (t->fd >= 0) ioctl(t->fd, TIOCSWINSZ, &ws);
}

static void send_(struct term *t, const char *s, int n) {
    if (t->fd < 0) return;
    t->view = 0;
    while (n > 0) {
        ssize_t w = write(t->fd, s, n);
        if (w < 0) {
            if (errno == EAGAIN) {
                struct pollfd p = { t->fd, POLLOUT, 0 };
                if (poll(&p, 1, 300) > 0) continue;
            }
            return;
        }
        s += w;
        n -= w;
    }
}

static void paste(struct term *t, const char *s) {
    if (!*s) return;
    char *b = strdup(s);
    int n = 0;
    for (char *p = b; *p; p++)
        if (*p == '\n') {
            if (n && b[n - 1] == '\r') continue;
            b[n++] = '\r';
        } else if (*p == 27) continue;
        else b[n++] = *p;
    if (t->paste) send_(t, "\033[200~", 6);
    send_(t, b, n);
    if (t->paste) send_(t, "\033[201~", 6);
    free(b);
}

// ---- selection ----------------------------------------------------------------------------------
static const struct cell *abs_line(struct term *t, int a, int *n, bool *wrap) {
    static struct cell none;
    if (a < 0) {
        *n = 0;
        *wrap = false;
        return &none;
    }
    if (a < t->nhist) {
        struct hline *h = &t->hist[(t->hstart + a) % HISTORY];
        *n = h->n;
        *wrap = h->wrap;
        return h->c ? h->c : &none;
    }
    a -= t->nhist;
    if (a >= t->rows) {
        *n = 0;
        *wrap = false;
        return &none;
    }
    *n = t->cols;
    *wrap = t->wrap[a];
    return row_of(t, a);
}

static void sel_order(struct term *t, int *y0, int *x0, int *y1, int *x1) {
    bool f = t->sel.ay < t->sel.by || (t->sel.ay == t->sel.by && t->sel.ax <= t->sel.bx);
    *y0 = f ? t->sel.ay : t->sel.by;
    *x0 = f ? t->sel.ax : t->sel.bx;
    *y1 = f ? t->sel.by : t->sel.ay;
    *x1 = f ? t->sel.bx : t->sel.ax;
}

static char *sel_text(struct term *t) {
    int y0, x0, y1, x1;
    if (!t->sel.on) return NULL;
    sel_order(t, &y0, &x0, &y1, &x1);
    size_t cap = 4096, n = 0;
    char *o = malloc(cap);
    for (int y = y0; y <= y1; y++) {
        int len;
        bool wrap;
        const struct cell *c = abs_line(t, y, &len, &wrap);
        int a = y == y0 ? x0 : 0, b = y == y1 ? MIN(x1, len) : len;
        if (!wrap || y == y1) {
            int e = b;
            while (e > a && !c[e - 1].ch) e--;
            b = e;
        }
        if (n + (size_t)(MAX(b - a, 0)) * 4 + 8 > cap) o = realloc(o, cap = cap * 2 + (size_t)(b - a) * 4 + 8);
        for (int x = a; x < b; x++) {
            if (c[x].at & A_SPACER) continue;
            n += utf8_put(o + n, c[x].ch ? c[x].ch : ' ');
        }
        if (y < y1 && !wrap) o[n++] = '\n';
    }
    o[n] = 0;
    return o;
}

static bool wordc(u32 c) { return c > 127 || isalnum(c) || (c && strchr("_-./~:@%+=?&#", c)); }

static void sel_word(struct term *t, int y, int x) {
    int n;
    bool w;
    const struct cell *c = abs_line(t, y, &n, &w);
    int a = x, b = x;
    if (x < n && wordc(c[x].ch)) {
        while (a > 0 && wordc(c[a - 1].ch)) a--;
        while (b < n && wordc(c[b].ch)) b++;
    } else b = x + 1;
    t->sel.ay = t->sel.by = y;
    t->sel.ax = a;
    t->sel.bx = b;
    t->sel.on = true;
}

// ---- drawing ------------------------------------------------------------------------------------
static color col(u32 c, color def) { return !c ? def : c & 0x1000000 ? RGB(c & 0xFFFFFF) : RGB(pal(c - 1)); }

// lines and blocks have to meet exactly
static bool box_char(struct canvas *c, u32 ch, float x, float y, float w, float h, color k) {
    static const char T_[] = /* left right up down for U+2500..257F: 0 none 1 light 2 heavy 3 double */
        "1100"
        "2200"
        "0011"
        "0022"
        "1100"
        "2200"
        "0011"
        "0022"
        "1100"
        "2200"
        "0011"
        "0022"
        "0101"
        "0201"
        "0102"
        "0202"
        "1001"
        "2001"
        "1002"
        "2002"
        "0110"
        "0210"
        "0120"
        "0220"
        "1010"
        "2010"
        "1020"
        "2020"
        "0111"
        "0211"
        "0121"
        "0112"
        "0122"
        "0221"
        "0212"
        "0222"
        "1011"
        "2011"
        "1021"
        "1012"
        "1022"
        "2021"
        "2012"
        "2022"
        "1101"
        "2101"
        "1201"
        "2201"
        "1102"
        "2102"
        "1202"
        "2202"
        "1110"
        "2110"
        "1210"
        "2210"
        "1120"
        "2120"
        "1220"
        "2220"
        "1111"
        "2111"
        "1211"
        "2211"
        "1121"
        "1112"
        "1122"
        "2121"
        "1221"
        "2112"
        "1212"
        "2221"
        "2212"
        "2122"
        "1222"
        "2222"
        "1100"
        "2200"
        "0011"
        "0022"
        "3300"
        "0033"
        "0301"
        "0103"
        "0303"
        "3001"
        "1003"
        "3003"
        "0310"
        "0130"
        "0330"
        "3010"
        "1030"
        "3030"
        "0311"
        "0133"
        "0333"
        "3011"
        "1033"
        "3033"
        "3301"
        "1103"
        "3303"
        "3310"
        "1130"
        "3330"
        "3311"
        "1133"
        "3333";
    if (ch >= 0x2500 && ch <= 0x256C) {
        const char *q = T_ + (ch - 0x2500) * 4;
        float l = MAX(1, roundf(h / 16 * c->s)) / c->s, cx = x + w / 2, cy = y + h / 2;
        for (int i = 0; i < 4; i++) {
            int k2 = q[i] - '0';
            if (!k2) continue;
            float t = k2 == 2 ? l * 2 : l;
            for (int j = 0; j < (k2 == 3 ? 2 : 1); j++) {
                float o = k2 == 3 ? (j ? 1.5f : -1.5f) * l : 0;
                struct rect r = i == 0 ? R(x, cy - t / 2 + o, w / 2 + (k2 == 3 ? 1.5f * l : 0) + t / 2, t)
                    : i == 1
                    ? R(cx - t / 2 - (k2 == 3 ? 1.5f * l : 0), cy - t / 2 + o, w / 2 + t + (k2 == 3 ? 1.5f * l : 0), t)
                    : i == 2
                    ? R(cx - t / 2 + o, y, t, h / 2 + t / 2 + (k2 == 3 ? 1.5f * l : 0))
                    : R(cx - t / 2 + o, cy - t / 2 - (k2 == 3 ? 1.5f * l : 0), t, h / 2 + t + (k2 == 3 ? 1.5f * l : 0));
                fill(c, r, k);
            }
        }
        return true;
    }
    if (ch >= 0x256D && ch <= 0x2570) {
        float l = MAX(1, h / 16), cx = x + w / 2, cy = y + h / 2;
        p_begin(c);
        if (ch == 0x256D) {
            p_move(cx, y + h);
            p_quad(cx, cy, x + w, cy);
        } else if (ch == 0x256E) {
            p_move(cx, y + h);
            p_quad(cx, cy, x, cy);
        } else if (ch == 0x256F) {
            p_move(cx, y);
            p_quad(cx, cy, x, cy);
        } else {
            p_move(cx, y);
            p_quad(cx, cy, x + w, cy);
        }
        p_stroke(l, k);
        return true;
    }
    if (ch >= 0x2580 && ch <= 0x259F) {
        u32 b = ch - 0x2580;
        if (b == 0) fill(c, R(x, y, w, h / 2), k);
        else if (b <= 8) fill(c, R(x, y + h * (8 - b) / 8, w, h * b / 8), k);
        else if (b <= 15) fill(c, R(x, y, w * (16 - b) / 8, h), k);
        else if (b == 16) fill(c, R(x + w / 2, y, w / 2, h), k);
        else if (b <= 19) fill(c, R(x, y, w, h), alpha(k, (b - 16) * 0.25f));
        else if (b == 20) fill(c, R(x, y, w, h / 8), k);
        else if (b == 21) fill(c, R(x + w * 7 / 8, y, w / 8, h), k);
        else {
            static const u8 Q[] = { 4, 8, 1, 13, 9, 7, 11, 2, 6, 14 };
            u8 m = Q[b - 22];
            if (m & 1) fill(c, R(x, y, w / 2, h / 2), k);
            if (m & 2) fill(c, R(x + w / 2, y, w / 2, h / 2), k);
            if (m & 4) fill(c, R(x, y + h / 2, w / 2, h / 2), k);
            if (m & 8) fill(c, R(x + w / 2, y + h / 2, w / 2, h / 2), k);
        }
        return true;
    }
    return false;
}

static void draw_term(struct ui *u, struct rect r, struct term *t, bool foc) {
    const struct scheme *s = sch();
    color dfg = RGB(s->fg), dbg = RGB(s->bg);
    int top = t->nhist - (int)t->view, y0 = -1, x0 = 0, y1 = -1, x1 = 0;
    if (t->sel.on) sel_order(t, &y0, &x0, &y1, &x1);
    static char run[8192];
    for (int y = 0; y < t->rows; y++) {
        int n;
        bool wr;
        const struct cell *l = abs_line(t, top + y, &n, &wr);
        float py = r.y + y * ch;
        int ab = top + y;
        n = MIN(n, t->cols);
        int lim = t->sel.on && ab >= y0 && ab <= y1 ? t->cols : n;
        for (int x = 0; x < lim;) {
            struct cell e = { 0 };
            const struct cell *a = x < n ? &l[x] : &e;
            bool se = t->sel.on && ab >= y0 && ab <= y1 && (ab > y0 || x >= x0) && (ab < y1 || x < x1);
            int k = x + 1;
            for (; k < lim; k++) {
                const struct cell *b = k < n ? &l[k] : &e;
                bool sf = t->sel.on && ab >= y0 && ab <= y1 && (ab > y0 || k >= x0) && (ab < y1 || k < x1);
                if (b->bg != a->bg || ((b->at ^ a->at) & A_INV) || sf != se || (a->at & A_INV && b->fg != a->fg)) break;
            }
            color bg = a->at & A_INV ? col(a->fg, dfg) : col(a->bg, 0);
            if (bg >> 24) fill(u->c, R(r.x + x * cw, py, (k - x) * cw, ch), bg);
            if (se) fill(u->c, R(r.x + x * cw, py, (k - x) * cw, ch), alpha(T.accent, 0.42f));
            x = k;
        }
        for (int x = 0; x < n;) {
            const struct cell *a = &l[x];
            if (!a->ch || a->at & (A_HIDE | A_SPACER)) {
                if (a->at & A_UNDER && !(a->at & A_HIDE))
                    fill(u->c, R(r.x + x * cw, py + ch - 2, cw, 1), col(a->fg, dfg));
                x++;
                continue;
            }
            u32 fgc = a->fg;
            if (a->at & A_BOLD && fgc >= 1 && fgc <= 8) fgc += 8;
            color f = a->at & A_INV ? col(a->bg, dbg) : col(fgc, dfg);
            if (a->at & A_DIM) f = mix(f, dbg, 0.45f);
            if (a->ch >= 0x2500 && a->ch <= 0x259F && box_char(u->c, a->ch, r.x + x * cw, py, cw, ch, f)) {
                x++;
                continue;
            }
            int k = x, m = 0;
            for (; k < n && m < (int)sizeof(run) - 8; k++) {
                const struct cell *b = &l[k];
                if (b->at & A_SPACER) continue;
                if (k > x &&
                    (b->fg != a->fg || b->bg != a->bg || ((b->at ^ a->at) & ~(A_WIDE | A_SPACER)) || !b->ch ||
                        (b->ch >= 0x2500 && b->ch <= 0x259F) || b->ch > 0x2000 || a->ch > 0x2000))
                    break;
                m += utf8_put(run + m, b->ch);
            }
            text_n(u->c, a->at & A_BOLD ? F_MONOBOLD : F_MONO, fs, r.x + x * cw, py + 0.5f, run, m, f);
            if (a->at & A_UNDER) fill(u->c, R(r.x + x * cw, py + ch - 2, (k - x) * cw, 1), f);
            if (a->at & A_STRIKE) fill(u->c, R(r.x + x * cw, py + ch / 2, (k - x) * cw, 1), f);
            x = MAX(k, x + 1);
        }
    }
    int cy = t->y + (int)t->view;
    if (t->showcur && cy < t->rows && !t->dead) {
        struct rect c = R(r.x + t->x * cw, r.y + cy * ch, cw, ch);
        color k = RGB(s->cur);
        int sh = t->cshape;
        bool blink = sh == 0 || sh & 1, on = !blink || fmod(u->t, 1.1) < 0.6 || headless;
        if (foc && blink) ui_wake(u, 0.3);
        if (!foc) round_line(u->c, c, 1, 1, k);
        else if (on) {
            if (sh == 3 || sh == 4) fill(u->c, R(c.x, c.y + ch - 2, cw, 2), k);
            else if (sh == 5 || sh == 6) fill(u->c, R(c.x, c.y, 2, ch), k);
            else {
                round_fill(u->c, c, 1.5f, k);
                struct cell *q = &row_of(t, t->y)[t->x];
                if (q->ch && !(q->ch >= 0x2500 && q->ch <= 0x259F)) {
                    char b[8];
                    int m = utf8_put(b, q->ch);
                    text_n(u->c, q->at & A_BOLD ? F_MONOBOLD : F_MONO, fs, c.x, c.y + 0.5f, b, m, on_color(k));
                }
            }
        }
    }
}

// ---- input --------------------------------------------------------------------------------------
static void key(struct ui *u, struct term *t) {
    int k = u->key, m = u->mods & 15, mod = 1 + (m & M_SHIFT ? 1 : 0) + (m & M_ALT ? 2 : 0) + (m & M_CTRL ? 4 : 0);
    if (!k || u->key_used || (t->dead && t->emb)) return;
    u->key_used = true;
    char b[64];
    if (t->dead) {
        if (k == KEY_ENTER) tab_close(cur);
        return;
    }
    const char *s = NULL;
    char f = 0;
    int num = 0;
    switch (k) {
    case KEY_UP: f = 'A'; break;
    case KEY_DOWN: f = 'B'; break;
    case KEY_RIGHT: f = 'C'; break;
    case KEY_LEFT: f = 'D'; break;
    case KEY_HOME: f = 'H'; break;
    case KEY_END: f = 'F'; break;
    case KEY_PGUP: num = 5; break;
    case KEY_PGDN: num = 6; break;
    case KEY_INSERT: num = 2; break;
    case KEY_DELETE: num = 3; break;
    case KEY_F5: num = 15; break;
    case KEY_F6: num = 17; break;
    case KEY_F7: num = 18; break;
    case KEY_F8: num = 19; break;
    case KEY_F9: num = 20; break;
    case KEY_F10: num = 21; break;
    case KEY_F11: num = 23; break;
    case KEY_F12: num = 24; break;
    case KEY_F1:
    case KEY_F2:
    case KEY_F3:
    case KEY_F4:
        if (mod > 1) snprintf(b, sizeof(b), "\033[1;%d%c", mod, 'P' + k - KEY_F1);
        else snprintf(b, sizeof(b), "\033O%c", 'P' + k - KEY_F1);
        s = b;
        break;
    case KEY_BACKSPACE: s = m & M_ALT ? "\033\177" : m & M_CTRL ? "\027" : "\177"; break;
    case KEY_TAB: s = m & M_SHIFT ? "\033[Z" : "\t"; break;
    case KEY_ENTER:
    case KEY_KPENTER: s = m & M_ALT ? "\033\r" : "\r"; break;
    case KEY_ESC: s = "\033"; break;
    }
    if (f) {
        if (mod > 1) snprintf(b, sizeof(b), "\033[1;%d%c", mod, f);
        else snprintf(b, sizeof(b), t->appcur ? "\033O%c" : "\033[%c", f);
        s = b;
    }
    if (num) {
        if (mod > 1) snprintf(b, sizeof(b), "\033[%d;%d~", num, mod);
        else snprintf(b, sizeof(b), "\033[%d~", num);
        s = b;
    }
    if (!s && u->ch) {
        int n = 0;
        u32 c = u->ch;
        if (m & M_ALT) b[n++] = 27;
        if (m & M_CTRL) {
            if (c == ' ' || c == '@' || c == '2') c = 0;
            else if (c < 128 && isalpha(c)) c = tolower(c) & 31;
            else if (c >= '[' && c <= '_') c &= 31;
            else if (c == '/') c = 31;
            else if (c == '-') c = 31;
            b[n++] = c;
            send_(t, b, n);
            t->sel.on = false;
            return;
        }
        n += utf8_put(b + n, c);
        send_(t, b, n);
        t->sel.on = false;
        return;
    }
    if (s) {
        send_(t, s, strlen(s));
        t->sel.on = false;
    }
}

static void mouse_send(struct term *t, int b, int x, int y, bool rel, int mods) {
    char o[48];
    int m = (mods & M_SHIFT ? 4 : 0) | (mods & M_ALT ? 8 : 0) | (mods & M_CTRL ? 16 : 0);
    if (t->sgr) snprintf(o, sizeof(o), "\033[<%d;%d;%d%c", b | m, x + 1, y + 1, rel ? 'm' : 'M');
    else {
        if (x > 222 || y > 222) return;
        snprintf(o, sizeof(o), "\033[M%c%c%c", 32 + ((rel ? 3 : b) | m), 33 + x, 33 + y);
    }
    float v = t->view;
    send_(t, o, strlen(o));
    t->view = v;
}

static void mouse(struct ui *u, struct rect r, struct term *t, u64 id) {
    int h = ui_hit(u, id, r), x = CLAMP((int)((u->mx - r.x) / cw), 0, t->cols - 1),
        y = CLAMP((int)((u->my - r.y) / ch), 0, t->rows - 1);
    if (h & H_HOVER) u->cursor = t->mouse && !(u->mods & M_SHIFT) ? CUR_ARROW : CUR_TEXT;
    int ab = t->nhist - (int)t->view + y, hx = CLAMP((int)((u->mx - r.x) / cw + 0.5f), 0, t->cols);
    if (t->mouse && !(u->mods & M_SHIFT)) {
        bool mv = x != t->mx || y != t->my;
        if (h & H_HOVER) {
            if (u->pressed) {
                mouse_send(t, 0, x, y, false, u->mods);
                t->mbtn |= 1;
            }
            if (u->rpressed) {
                mouse_send(t, 2, x, y, false, u->mods);
                mouse_send(t, 2, x, y, true, u->mods);
            }
            if (u->mpressed) {
                mouse_send(t, 1, x, y, false, u->mods);
                mouse_send(t, 1, x, y, true, u->mods);
            }
            int n = u->wheel ? wheel_steps(u, 1) : 0;
            for (; n; n += n < 0 ? 1 : -1) mouse_send(t, n < 0 ? 64 : 65, x, y, false, u->mods);
        }
        if (u->released && t->mbtn & 1) {
            if (t->mouse != 9) mouse_send(t, 0, x, y, true, u->mods);
            t->mbtn &= ~1;
        } else if (mv && ((t->mouse == 1002 && u->down) || t->mouse == 1003))
            mouse_send(t, u->down ? 32 : 35, x, y, false, u->mods);
        t->mx = x;
        t->my = y;
        u->wheel = 0;
        return;
    }
    if (h & H_PRESS) {
        static double lt;
        static int lx, ly;
        bool tri = u->t - lt < P.dbl_ms / 1000.0 * 1.4 && t->sel.kind == 1 && abs(lx - x) < 2 && ly == y;
        if (u->dbl) {
            sel_word(t, ab, x);
            t->sel.kind = 1;
            lt = u->t;
            lx = x;
            ly = y;
        } else if (tri) {
            t->sel.ay = t->sel.by = ab;
            t->sel.ax = 0;
            t->sel.bx = t->cols;
            t->sel.on = true;
            t->sel.kind = 2;
        } else if (u->mods & M_SHIFT && t->sel.on) {
            t->sel.by = ab;
            t->sel.bx = hx;
        } else {
            t->sel.on = false;
            t->sel.ay = t->sel.by = ab;
            t->sel.ax = t->sel.bx = hx;
            t->sel.kind = 0;
        }
    } else if (h & H_DOWN && t->sel.kind == 0) {
        if (u->my < r.y) {
            t->view = MIN(t->view + 1, t->nhist);
            ui_wake(u, 0.04);
        } else if (u->my > r.y + r.h) {
            t->view = MAX(t->view - 1, 0);
            ui_wake(u, 0.04);
        }
        t->sel.by = ab;
        t->sel.bx = hx;
        t->sel.on = t->sel.ay != t->sel.by || t->sel.ax != t->sel.bx;
    }
    if (u->released && t->sel.on && h & H_DOWN) {
        free(primary);
        primary = sel_text(t);
    }
    if (h & H_HOVER && u->mpressed && primary) paste(t, primary);
    if (h & H_HOVER && u->wheel) {
        int n = CLAMP(wheel_steps(u, 3), -60, 60);
        if (!t->alt) t->view = clampf(t->view - n, 0, t->nhist);
        else
            for (; n; n += n < 0 ? 1 : -1)
                send_(t, n < 0 ? (t->appcur ? "\033OA" : "\033[A") : (t->appcur ? "\033OB" : "\033[B"), 3);
    }
    if (h & H_RCLICK) menu_open(u, t->emb ? (void *)t : "ctx");
}

static void find_next(struct term *t, int dir) {
    int n = strlen(t->find);
    if (!n) return;
    int total = t->nhist + t->rows, at = t->sel.on ? t->sel.ay : total - 1;
    for (int k = 1; k <= total; k++) {
        int y = ((at + dir * k) % total + total) % total, len;
        bool w;
        const struct cell *c = abs_line(t, y, &len, &w);
        for (int x = 0; x + n <= len; x++) {
            int i = 0;
            while (i < n && tolower(c[x + i].ch < 128 ? c[x + i].ch ? c[x + i].ch : ' ' : 0) == tolower((u8)t->find[i]))
                i++;
            if (i == n) {
                t->sel.ay = t->sel.by = y;
                t->sel.ax = x;
                t->sel.bx = x + n;
                t->sel.on = true;
                t->sel.kind = 1;
                t->view = clampf(t->nhist - y + t->rows / 2, 0, t->nhist);
                return;
            }
        }
    }
}

static void measure(struct ui *u) {
    cw = text_w(F_MONO, fs, "MMMMMMMMMM") / 10;
    ch = ceilf(line_h(F_MONO, fs) * u->c->s) / u->c->s;
}

static void bar_at(struct ui *u, struct rect r, struct term *t) {
    if (t->view > 0 && t->nhist) {
        float k = r.h * t->rows / (t->nhist + t->rows), p = (r.h - k) * (1 - t->view / t->nhist);
        round_fill(u->c, R(r.x + r.w - 7, r.y + p, 4, MAX(k, 20)), 2, alpha(RGB(sch()->fg), 0.4f));
    }
}

static void copy_sel(struct term *t) {
    char *x = sel_text(t);
    if (x) clipboard_set(x, -1);
    free(x);
}

// ---- a terminal inside another app --------------------------------------------------------------
struct term *term_open(const char *dir, const char *cmd) {
    struct term *t = term_new(dir, cmd);
    t->emb = true;
    return t;
}

void term_close(struct term *t) {
    if (t) term_free(t);
}

bool term_running(const struct term *t, int *code) {
    if (code) *code = t->code;
    return !t->dead;
}

void term_stop(struct term *t) {
    if (t->pid > 0) kill(-t->pid, SIGKILL);
}

char *term_text(struct term *t) {
    struct term k = *t;
    k.sel.on = true;
    k.sel.ay = k.sel.ax = 0;
    k.sel.by = t->nhist + t->rows - 1;
    k.sel.bx = t->cols;
    return sel_text(&k);
}

void term_view(struct ui *u, struct rect r, struct term *t) {
    fs = P.font_size;
    measure(u);
    u64 id = ptr_id(u, t);
    fill(u->c, r, RGB(sch()->bg));
    struct rect in = inset2(r, 10, 6);
    int cols = (int)(in.w / cw), rows = (int)(in.h / ch);
    if (cols > 3 && rows > 1) resize(t, cols, rows);
    in.h = t->rows * ch;
    if (ui_hit(u, id, r) & (H_PRESS | H_RCLICK)) u->focus = id;
    mouse(u, in, t, id);
    bool foc = text_focus(u, id) && u->state & 1;
    if (foc && u->key && !u->key_used && !u->pop.id && !(u->mods & M_SUPER)) {
        bool cs = (u->mods & 15) == (M_CTRL | M_SHIFT);
        u32 k = u->ch < 128 ? toupper(u->ch) : 0;
        if (cs && k == 'C') {
            copy_sel(t);
            u->key_used = true;
        } else if ((cs && k == 'V') || (u->mods == M_SHIFT && u->key == KEY_INSERT)) {
            paste(t, clipboard_text());
            u->key_used = true;
        } else if (u->mods == M_SHIFT && (u->key == KEY_PGUP || u->key == KEY_PGDN)) {
            t->view = CLAMP(t->view + (u->key == KEY_PGUP ? 1 : -1) * (t->rows - 1), 0, t->nhist);
            u->key_used = true;
        } else if (!cs && !(u->key >= KEY_F1 && u->key <= KEY_F12)) key(u, t);
    }
    struct box all = clip_to(u->c, r);
    draw_term(u, in, t, foc);
    bar_at(u, r, t);
    u->c->clip = all;
    int k = menu(u, t, "copy:Copy\tCtrl+Shift+C|paste:Paste\tCtrl+Shift+V|-|eraser:Clear");
    if (k == 0) copy_sel(t);
    else if (k == 1) paste(t, clipboard_text());
    else if (k == 3) feed(t, (u8 *)"\033[H\033[2J\033[3J", 11);
    if (k >= 0) {
        u->again = true;
        u->focus = id;
    }
}

static void zoom(float d) { fs = d ? clampf(fs + d, 7, 36) : P.font_size; }

static void open_here(const char *cmd) {
    struct term *t = tabs[cur];
    char p[64], d[PATH_MAX] = "";
    snprintf(p, sizeof(p), "/proc/%d/cwd", t->pid);
    ssize_t n = readlink(p, d, sizeof(d) - 1);
    if (n > 0) d[n] = 0;
    tab_new(*d ? d : t->cwd, cmd);
}

static void frame(struct ui *u, void *d) {
    (void)d;
    if (!ntabs) return;
    struct term *t = tabs[cur];
    if (typed) {
        struct termios m;
        if (t->fd >= 0 && !tcgetattr(t->fd, &m) && !(m.c_lflag & ICANON)) {  // the shell reads single keys now
            paste(t, typed);
            typed = NULL;
        } else ui_wake(u, 0.05);
    }
    if (!fs) fs = P.font_size;
    measure(u);
    color dbg = RGB(sch()->bg);
    int shut = -1;
    struct rect b, r = header_bar(u, 42, &b);
    struct rect plus = cut_right(&b, 34), more = cut_right(&b, 34);
    bool add = icon_button(u, center(more, 30, 30), "plus", "New tab (Ctrl+Shift+T)", 0);
    if (icon_button(u, center(plus, 30, 30), "menu", "Menu", 0)) menu_open(u, "ctx");
    if (ntabs == 1) {
        text_in(u->c, inset2(b, 6, 0), A_LEFT, F_BOLD, T.fs, t->title, u->state & 1 ? T.text : T.dim);
    } else {
        float w = MIN(200, b.w / ntabs);
        for (int i = 0; i < ntabs; i++) {
            struct rect q = R(b.x + i * w, 6, w - 4, 30);
            int h = ui_hit(u, 100 + i, q);
            if (i == cur || h & H_HOVER) round_fill(u->c, q, 8, i == cur ? T.press : T.hover);
            text_in(u->c, R(q.x + 10, q.y, q.w - 34, 30), A_LEFT, i == cur ? F_MED : F_REG, T.fs - 0.5f, tabs[i]->title,
                i == cur ? T.text : T.dim);
            if (icon_button(u, R(q.x + q.w - 26, q.y + 4, 22, 22), "close", NULL, B_SMALL)) shut = i;
            else if (h & H_PRESS) cur = i;
            if (h & H_HOVER && u->mpressed) shut = i;
        }
        t = tabs[cur];
    }
    fill(u->c, r, u->win && u->win->alpha && P.term_glass ? alpha(dbg, 0.72f) : dbg);
    if (t->finding) {
        struct rect f = cut_bottom(&r, 42);
        fill(u->c, f, T.side);
        f = inset2(f, 10, 5);
        if (icon_button(u, cut_right(&f, 32), "close", NULL, 0) || ui_key(u, 0, KEY_ESC)) {
            t->finding = false;
            u->focus = 0;
        }
        if (icon_button(u, cut_right(&f, 32), "chevron-down", NULL, 0)) find_next(t, 1);
        if (icon_button(u, cut_right(&f, 32), "chevron-up", NULL, 0)) find_next(t, -1);
        if (textbox(u, inset2(f, 4, 0), t->find, sizeof(t->find), "Find in the history", E_FOCUS) == 2)
            find_next(t, -1);
    }
    struct rect in = inset2(r, 8, 6);
    int cols = (int)(in.w / cw), rows = (int)(in.h / ch);
    if (cols > 3 && rows > 1) resize(t, cols, rows);
    in.h = t->rows * ch;
    mouse(u, in, t, 1);
    if (u->key && u->pop.id == 0) {
        bool cs = (u->mods & 15) == (M_CTRL | M_SHIFT);
        u32 k = u->ch < 128 ? toupper(u->ch) : 0;
        bool hit = true;
        if (cs && k == 'C') copy_sel(t);
        else if (cs && k == 'V') paste(t, clipboard_text());
        else if (cs && k == 'T') add = true;
        else if (cs && k == 'W') shut = cur;
        else if (cs && k == 'N') launch("terminal");
        else if (cs && k == 'F') t->finding = true;
        else if (u->mods == M_SHIFT && u->key == KEY_INSERT) paste(t, clipboard_text());
        else if ((u->mods & 15) == M_CTRL && (k == '=' || k == '+')) zoom(1);
        else if (cs && k == '+') zoom(1);
        else if ((u->mods & 15) == M_CTRL && k == '-') zoom(-1);
        else if ((u->mods & 15) == M_CTRL && k == '0') zoom(0);
        else if ((u->mods & 15) == M_CTRL && (u->key == KEY_PGUP || u->key == KEY_PGDN))
            cur = (cur + (u->key == KEY_PGUP ? ntabs - 1 : 1)) % ntabs;
        else if ((u->mods & 15) == M_CTRL && u->key == KEY_TAB) cur = (cur + 1) % ntabs;
        else if (u->mods == M_SHIFT && u->key == KEY_PGUP) t->view = MIN(t->view + t->rows - 1, t->nhist);
        else if (u->mods == M_SHIFT && u->key == KEY_PGDN) t->view = MAX(t->view - t->rows + 1, 0);
        else if (u->key == KEY_F11) win_state(u->win, 3);
        else hit = false;
        if (hit) {
            u->key_used = true;
            u->again = true;
        } else if (!t->finding && !(u->mods & M_SUPER)) key(u, t);
    }
    if (u->dropped) { paste(t, shell_quote(u->dropped)); }
    if (!ntabs) return;
    t = tabs[cur];
    draw_term(u, in, t, u->state & 1);
    bar_at(u, r, t);
    int k = menu(u, "ctx",
        "copy:Copy\tCtrl+Shift+C|paste:Paste\tCtrl+Shift+V|search:Find…\tCtrl+Shift+F|-|plus:New tab\tCtrl+Shift+T|window:New window\tCtrl+Shift+N|-|zoom-in:Larger text\tCtrl++|zoom-out:Smaller text\tCtrl+-|-|eraser:Clear|palette:Colours…");
    if (k == 0) copy_sel(t);
    else if (k == 1) paste(t, clipboard_text());
    else if (k == 2) t->finding = true;
    else if (k == 4) add = true;
    else if (k == 5) launch("terminal");
    else if (k == 7) zoom(1);
    else if (k == 8) zoom(-1);
    else if (k == 10) {
        feed(t, (u8 *)"\033[3J", 4);
        send_(t, "\014", 1);
    } else if (k == 11) launch("settings terminal");
    if (k >= 0) u->again = true;
    if (add) {
        open_here(NULL);
        u->again = true;
    }
    if (shut >= 0) {
        tab_close(shut);
        u->again = true;
    }
    if (ntabs) win_title(win, tabs[cur]->title);
    (void)menu_at;
}

int app_terminal(int c, char **v) {
    char cmd[8192] = "";
    const char *dir = NULL;
    for (int i = 1; i < c; i++)
        if (!strcmp(v[i], "--type") && i + 1 < c) {
            typed = v[++i];
            for (char *p = typed; *p; p++)
                if ((u8)*p < 32) *p = ' ';  // nothing in it may press Enter
        } else if (!strcmp(v[i], "-e")) {
            for (i++; i < c; i++) {
                if (*cmd) strncat(cmd, " ", sizeof(cmd) - strlen(cmd) - 1);
                strncat(cmd, v[i], sizeof(cmd) - strlen(cmd) - 1);
            }
        } else dir = v[i];
    prefs_load();
    win = win_open("Terminal", "terminal", 820, 520, P.term_glass ? W_ALPHA : 0, frame, NULL);
    if (!dir && !*cmd) dir = home_dir();
    tab_new(dir, *cmd ? cmd : NULL);
    int r = app_run();
    while (ntabs) term_free(tabs[--ntabs]);
    return r;
}
