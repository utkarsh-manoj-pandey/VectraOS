// SPDX-License-Identifier: GPL-3.0-or-later
// Invented and damaged pages for the page engine of Veil: every page is parsed, laid out in windows of odd sizes,
// clicked, scrolled, searched and freed again, under memory checkers. A page that takes longer than ten seconds counts
// as a fault, too.
//   web SEED COUNT [SECONDS [FILE...]]      the files are damaged at random places and used as pages
#include "../user/apps/web.h"
#include "../user/aura/proto.h"
#include <signal.h>

static u64 rs;
static int seed;

static u32 rnd(u32 n) {
    rs ^= rs << 13;
    rs ^= rs >> 7;
    rs ^= rs << 17;
    return (u32)(rs >> 20) % n;
}

#define PICK(a) a[rnd(LEN(a))]
void __sanitizer_set_death_callback(void (*)(void));
void __sanitizer_print_stack_trace(void);

static void died(void) {
    char b[64];
    int n = snprintf(b, sizeof(b), "\nthis was seed %d\n", seed);
    write(2, b, n);
}

static void slow(int s) {
    char b[64];
    int n = snprintf(b, sizeof(b), "seed %d takes too long\n", seed);
    write(2, b, n);
    __sanitizer_print_stack_trace();
    abort();
}

static const char *const TAGS[] = { "div", "p", "span", "a", "b", "i", "ul", "ol", "li", "table", "tr", "td", "th",
    "tbody", "thead", "caption", "colgroup", "col", "img", "br", "hr", "h1", "h2", "pre", "code", "form", "input",
    "select", "option", "optgroup", "textarea", "button", "label", "fieldset", "legend", "details", "summary", "svg",
    "path", "g", "rect", "circle", "use", "linearGradient", "stop", "text", "iframe", "video", "source", "center",
    "font", "blockquote", "dl", "dt", "dd", "sub", "sup", "nav", "main", "article", "header", "footer", "wbr",
    "template", "noscript", "progress", "meter", "style", "script", "title", "base", "body", "html", "head", "frameset",
    "marquee", "x-own" };
static const char *const PROPS[] = { "display", "position", "float", "clear", "width", "height", "min-width",
    "max-width", "min-height", "max-height", "margin", "padding", "margin-left", "margin-top", "border", "border-width",
    "border-radius", "border-collapse", "border-spacing", "top", "left", "right", "bottom", "z-index", "overflow",
    "overflow-x", "font-size", "font", "line-height", "font-family", "text-align", "text-indent", "vertical-align",
    "white-space", "word-break", "letter-spacing", "word-spacing", "text-transform", "text-decoration", "color",
    "background", "background-image", "background-size", "background-position", "opacity", "visibility", "box-shadow",
    "flex", "flex-direction", "flex-wrap", "flex-basis", "flex-grow", "flex-shrink", "justify-content", "align-items",
    "align-self", "align-content", "gap", "order", "grid-template-columns", "grid-template-rows", "grid-template-areas",
    "grid-column", "grid-row", "grid-area", "grid-auto-flow", "grid-auto-columns", "grid-auto-rows", "grid",
    "box-sizing", "list-style", "content", "table-layout", "aspect-ratio", "object-fit", "transform", "mask",
    "mask-size", "text-overflow", "-webkit-line-clamp", "caption-side", "inset", "--a", "--b", "all", "column-count",
    "fill", "stroke" };
static const char *const VALUES[] = { "none", "block", "inline", "inline-block", "flex", "inline-flex", "grid",
    "inline-grid", "table", "inline-table", "table-row", "table-cell", "table-caption", "table-column", "list-item",
    "contents", "absolute", "relative", "fixed", "sticky", "static", "left", "right", "both", "auto", "0", "1px",
    "10px", "-10px", "50%", "100%", "200%", "-50%", "1em", "3rem", "100vw", "100vh", "1e9px", "-1e9px",
    "99999999999999px", "1e-30px", "calc(100% - 20px)", "calc((1px + 2%) * 3 / 0)", "min(10px, 50%)",
    "max(1em, 2vw, 3%)", "clamp(1px, 50%, 9em)", "calc(", "var(--a)", "var(--b, 5px)", "var(--a, var(--b))",
    "min-content", "max-content", "fit-content", "fit-content(100px)", "1fr", "repeat(3, 1fr)",
    "repeat(auto-fit, minmax(80px, 1fr))", "repeat(auto-fill, 10px)", "[a] 1fr [b] 20% [c d]",
    "repeat(100, [x] 1px [y])", "minmax(0, 1fr) auto", "\"a a b\" \"c . b\"", "a", "b", "a / b", "x 3 / span 2",
    "1 / -1", "span 2", "-3 / 5", "span x 2", "500", "-900 / 900", "center", "stretch", "baseline", "space-between",
    "space-around", "wrap", "wrap-reverse", "nowrap", "column", "row-reverse", "column-reverse", "1", "1 1 0",
    "2 0 50%", "hidden", "scroll", "visible", "collapse", "pre", "pre-wrap", "break-word", "break-all",
    "bold 12px/1.5 serif", "0px", "300px", "larger", "uppercase", "underline", "red", "#12345678", "rgba(1, 2, 3, .4)",
    "hsl(120deg 50% 50%)", "currentcolor", "linear-gradient(45deg, red, blue 50%, #fff)",
    "url(p.png) no-repeat 50% 50% / cover", "url(data:image/png;base64,AAAA)", "1px solid red", "3px dashed",
    "0 0 10px 2px #000, inset 1px 1px blue", "\"\\201c\" attr(class) counter(x)", "inherit", "initial", "unset",
    "translate(-50%, 10px)", "translate(100px)", "dense", "column dense", "16 / 9", "3", "infinity", "nan", "\"",
    "(((((", "\\" };
static const char *const SELS[] = { "*", "div", "p", ".a", ".b", "#x", "a:hover", "li:nth-child(2n+1)", "li:last-child",
    ":not(.a)", ".a > .b", "div p", "p + p", "p ~ div", "::before", ".a::after", ":root", "[class]", "[id=x]",
    "[class~=a]", "[href^=h]", "td", ":is(.a, .b) p", ":where(div)", "input:checked", "@media (min-width: 400px)",
    "@media (max-width: 300px) and (prefers-color-scheme: dark)", "@supports (display: grid)", "@layer x",
    "@import url(s.css)", "@font-face", "@keyframes z", "a:nth-last-of-type(-n + 3)", "::selection", ".a.b.c",
    "html body div", ">>>", ":not(:not(", "" };
static const char *const WORDS_[] = { "word", "a", "longerwordthanothers",
    "supercalifragilisticexpialidocioussupercalifragilisticexpialidocious", "ä€😀", "&amp;", "&lt;b&gt;", "&#x1F600;",
    "&#0;", "&#99999999;", "&notanentity;", "&nbsp;", "\t", "\n", "  ", "\xE2\x80\x8B", "\xC2\xAD", "-", "—", "1,234.5",
    "日本語", "مرحبا", "<!-- c -->", "<!--", "-->", "<![CDATA[", "]]>", "<", ">", "</", "<!doctype html>", "<?xml?>",
    "\"", "'" };
static const char *const ATTRS[] = { "class=a", "class='a b'", "class=b", "id=x", "id=y", "width=100", "width=50%",
    "width=99999999", "height=20", "height=-5", "colspan=2", "colspan=1000", "colspan=0", "rowspan=3", "rowspan=65534",
    "span=9", "href=#x", "href=/go", "href='javascript:x'", "href=//h/p", "src=p.png", "src=q.svg", "src=data:,x",
    "srcset='a.png 1x, b.png 2x'", "align=right", "align=center", "border=1", "cellpadding=5", "cellspacing=9",
    "bgcolor=#fc0", "type=checkbox", "type=radio", "type=submit", "type=hidden", "type=range", "type=password",
    "type=file", "type=image", "value=v", "value='a b'", "name=n", "checked", "selected", "disabled", "required",
    "open", "size=30", "size=-1", "rows=4", "cols=99999", "maxlength=3", "start=-5", "type=i", "type=A",
    "d='M0 0L10 10H5V9C1 2 3 4 5 6S1 2 3 4Q1 2 3 4T9 9A5 5 0 1 0 9 9Z'", "d='M 1e9 1e9 L -1e9 nan'", "d='mmm'",
    "viewBox='0 0 24 24'", "viewBox='0 0 0 0'", "viewBox='-1e9 0 1e9 1'", "x=5", "y=-9", "r=9", "cx=1e9", "rx=-2",
    "fill=red", "fill='url(#x)'", "stroke=blue", "stroke-width=1e6", "transform='rotate(45) scale(0)'",
    "transform='matrix(1 2 3'", "xlink:href=#x", "x1=0", "offset=50%", "style='", "style=\"", "for=x", "form=x",
    "placeholder=hint", "color=red", "face=serif", "nowrap", "valign=bottom", "hidden", "media=print", "rel=stylesheet",
    "http-equiv=refresh", "content='0; url=x'", "title=t", "alt=picture", "dir=rtl", "lang=en" };

static void decl(struct str *o) {
    putf(o, "%s:%s%s;", PICK(PROPS), PICK(VALUES), rnd(9) ? "" : "!important");
    if (!rnd(12)) putf(o, "%s: %s %s", PICK(PROPS), PICK(VALUES), PICK(VALUES));
}

static void sheet(struct str *o) {
    for (int n = rnd(14); n; n--) {
        const char *s = PICK(SELS);
        putf(o, "%s%s%s{", s, rnd(3) ? "" : ",", rnd(3) ? "" : PICK(SELS));
        if (*s == '@' && rnd(5)) {
            putf(o, "%s{", PICK(SELS));
            for (int k = rnd(4); k; k--) decl(o);
            put(o, "}", 1);
        }
        for (int k = rnd(6); k; k--) decl(o);
        if (rnd(20)) put(o, "}", 1);
    }
}

static void node(struct str *o, int depth, int *left) {
    if (*left <= 0) return;
    if (depth > 200 || rnd(3) == 0) {
        for (int n = 1 + rnd(6); n; n--) putf(o, "%s%s", PICK(WORDS_), rnd(3) ? " " : "");
        --*left;
        return;
    }
    const char *t = PICK(TAGS);
    --*left;
    putf(o, "<%s", t);
    for (int n = rnd(4); n; n--) putf(o, " %s", PICK(ATTRS));
    if (rnd(3) == 0) {
        put(o, " style=\"", -1);
        for (int n = 1 + rnd(5); n; n--) decl(o);
        put(o, "\"", 1);
    }
    put(o, rnd(60) ? ">" : "", -1);
    if (!strcmp(t, "style")) sheet(o);
    int kids = rnd(depth < 4 ? 9 : 5);
    if (rnd(400) == 0) kids = 60;
    for (int i = 0; i < kids; i++) node(o, depth + 1, left);
    if (rnd(12)) putf(o, "</%s>", rnd(15) ? t : PICK(TAGS));
}

static char *damaged(const char *s, size_t n, size_t *out) {
    size_t from = n > 90000 ? rnd(n - 60000) : 0, m = MIN(n - from, 20000 + rnd(70000));
    char *b = malloc(m + 5000);
    memcpy(b, s + from, m);
    for (int k = 1 + rnd(30); k; k--) {
        if (m < 10) break;
        size_t at = rnd(m), l = rnd(MIN(m - at, 300));
        switch (rnd(5)) {
        case 0:
            memmove(b + at, b + at + l, m - at - l);
            m -= l;
            break;
        case 1:
            for (size_t i = 0; i < 1 + l / 60; i++) b[(at + i * 37) % m] = rnd(256);
            break;
        case 2: {
            size_t to = rnd(m - l + 1);
            memmove(b + to, b + at, l);
            break;
        }
        case 3: {
            struct str o = { 0 };
            put(&o, "", 0);
            int left = 5;
            node(&o, 3, &left);
            if (rnd(2)) decl(&o);
            size_t z = MIN((size_t)o.n, m - at);
            memcpy(b + at, o.b, z);
            free(o.b);
            break;
        }
        default: b[at] = "<>\"'={};&/ \n"[rnd(12)];
        }
    }
    *out = m;
    return b;
}

static struct {
    char *u;
    int k;
} want[64];

static int nwant;

static void need(void *a, struct page *p, const char *url, int kind) {
    if (nwant < LEN(want)) {
        want[nwant].u = strdup(url);
        want[nwant++].k = kind;
    }
}

static void go(void *a, const char *u, const char *b, int h) {}
static void menu_(void *a, struct node *l, struct node *i, const char *s) {}
static bool been(void *a, const char *u) { return u[strlen(u) - 1] & 1; }

static void answer(struct page *p) {
    for (int i = 0; i < nwant; i++) {
        int k = rnd(4);
        if (want[i].k == 1 && k) {
            struct str o = { 0 };
            put(&o, "", 0);
            sheet(&o);
            page_got(p, want[i].u, 1, o.b, o.n, NULL, 0, 0);
            free(o.b);
        } else if (k) {
            int w = 1 + rnd(90), h = 1 + rnd(90);
            struct image *m = image_new(w, h);
            for (int q = 0; q < w * h; q++) m->px[q] = 0xFF000000 | rnd(1 << 24);
            page_got(p, want[i].u, 2, NULL, 0, m, w * (1 + rnd(3)), h);
        } else page_got(p, want[i].u, want[i].k, NULL, 0, NULL, 0, 0);
        free(want[i].u);
    }
    nwant = 0;
}

static struct page *pg;
static void frame(struct ui *u, void *x) { page_view(u, *(struct rect *)x, pg); }

int main(int argc, char **argv) {
    int from = argc > 1 ? atoi(argv[1]) : 1, count = argc > 2 ? atoi(argv[2]) : 200;
    double end = now_s() + (argc > 3 ? atof(argv[3]) : 1e9);
    prefs_load();
    P.anim = 0;
    __sanitizer_set_death_callback(died);
    signal(SIGALRM, slow);
    int nf = MAX(argc - 4, 0), done = 0;
    char **files = calloc(nf + 1, sizeof(char *));
    size_t *len = calloc(nf + 1, sizeof(size_t));
    for (int i = 0; i < nf; i++) files[i] = read_file(argv[4 + i], &len[i]);
    for (seed = from; seed < from + count && now_s() < end; seed++, done++) {
        rs = seed * 0x9E3779B97F4A7C15ull + 1;
        for (int i = 0; i < 4; i++) rnd(2);
        alarm(10);
        struct str o = { 0 };
        put(&o, "", 0);
        char *page = NULL;
        size_t n = 0;
        int f = nf && rnd(3) ? (int)rnd(nf) : -1;
        if (f >= 0 && files[f]) page = damaged(files[f], len[f], &n);
        else {
            put(&o, rnd(2) ? "<!doctype html>" : "", -1);
            if (rnd(2)) {
                put(&o, "<style>", -1);
                sheet(&o);
                put(&o, rnd(9) ? "</style>" : "", -1);
            }
            int left = 10 + rnd(300);
            while (left > 0) node(&o, 0, &left);
            page = o.b;
            n = o.n;
        }
        size_t m;
        char *t = to_utf8(page, n, "", "text/html", &m);
        free(page);
        if (rnd(40) == 0) {
            char *h = markdown_html(t, m);
            free(t);
            t = h;
            m = strlen(t);
        }
        P.dark = rnd(2);
        theme_update();
        struct page_host H = { NULL, need, go, menu_, been, rnd(2) };
        pg = page_new("https://a.test/dir/page.html?x=1#x", t, m, &H);
        free(t);
        struct ui u = { 0 };
        struct evq q = { 0 };
        int w = 0, h = 0;
        struct image *im = NULL;
        struct canvas cv;
        for (int step = 4 + rnd(16); step; step--) {
            if (!im || !rnd(5)) {
                image_free(im);
                w = 1 + rnd(rnd(3) ? 900 : 40);
                h = 1 + rnd(rnd(3) ? 700 : 30);
                im = image_new(w, h);
                cv = image_canvas(im, rnd(4) ? 1 : 1.5f);
                pg->relayout = true;
            }
            for (int k = rnd(5); k; k--) {
                struct ev e = { .x = (float)rnd(w + 20) - 10, .y = (float)rnd(h + 20) - 10 };
                switch (rnd(7)) {
                case 0: e.type = S_MOTION; break;
                case 1:
                case 2: {
                    e.type = S_BUTTON;
                    e.a = rnd(9) ? 1 : 2;
                    e.b = 1;
                    e.d = !rnd(6);
                    evq_push(&q, e);
                    struct ev z = e;
                    z.type = S_MOTION;
                    if (rnd(2)) {
                        z.x += (float)rnd(80) - 40;
                        z.y += (float)rnd(80) - 40;
                        evq_push(&q, z);
                    }
                    e.x = z.x;
                    e.y = z.y;
                    e.b = 0;
                    break;
                }
                case 3:
                    e.type = S_WHEEL;
                    e.y = (float)rnd(20) - 10;
                    e.x = 0;
                    break;
                default: {
                    static const int K[] = { KEY_DOWN, KEY_UP, KEY_PGDN, KEY_HOME, KEY_END, KEY_TAB, KEY_ENTER,
                        KEY_BACKSPACE, KEY_ESC, 'A', 'C', 'X', ' ' };
                    e.type = S_KEY;
                    e.a = PICK(K);
                    e.b = rnd(3) ? 0 : 1u << rnd(4);
                    e.c = e.a < 128 && e.a >= ' ' ? e.a : 0;
                }
                }
                evq_push(&q, e);
            }
            struct rect r = R(rnd(3) ? 0 : rnd(20), 0, w, h);
            ui_run(&u, &cv, T.bg, &q, frame, &r, NULL, NULL);
            answer(pg);
            switch (rnd(12)) {
            case 0: page_find(pg, rnd(2) ? "a" : "word", rnd(3) - 1); break;
            case 1: free(page_selected(pg)); break;
            case 2: free(page_article(pg)); break;
            case 3: page_sleep(pg); break;
            case 4:
                pg->zoom = 0.3f + rnd(30) / 10.0f;
                pg->relayout = true;
                break;
            case 5:
                P.dark = !P.dark;
                theme_update();
                pg->restyle = true;
                break;
            case 6: page_anchor(pg, rnd(2) ? "x" : ""); break;
            case 7: pg->find_stale = true; break;
            }
        }
        image_free(im);
        page_free(pg);
        alarm(0);
    }
    printf("web: %d pages from seed %d are fine\n", done, from);
    return 0;
}
