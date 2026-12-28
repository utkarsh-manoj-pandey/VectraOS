// SPDX-License-Identifier: GPL-3.0-or-later
// Text: TrueType fonts through stb_truetype, with a glyph cache, quarter-pixel positions, kerning and font fallback.
#include "proto.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "../../third_party/stb/stb_truetype.h"
#pragma GCC diagnostic pop

static const char *const files[F_ARIAL] = { "Inter-Regular", "Inter-Medium", "Inter-SemiBold", "Inter-Italic",
    "Inter-BoldItalic", "JetBrainsMono-Regular", "JetBrainsMono-Bold", "Serif-Regular", "Serif-Bold", "Serif-Italic",
    "Serif-BoldItalic", "DejaVuSans" };
static const u8 fallback[F_ARIAL] = { F_REG, F_REG, F_REG, F_REG, F_BOLD, F_REG, F_MONO, F_REG, F_BOLD, F_ITALIC,
    F_BOLDITALIC, F_REG };
static const struct {
    const char *file;
    u8 other[4];
} WIDE[] = { { "LiberationSans", { F_REG, F_BOLD, F_ITALIC, F_BOLDITALIC } },
    { "Serif", { F_SERIF, F_SERIFBOLD, F_SERIFITALIC, F_SERIFBOLDITALIC } },
    { "LiberationMono", { F_MONO, F_MONOBOLD, F_MONO, F_MONOBOLD } },
    { "Carlito", { F_ARIAL, F_ARIAL + 1, F_ARIAL + 2, F_ARIAL + 3 } },
    { "Caladea", { F_TIMES, F_TIMES + 1, F_TIMES + 2, F_TIMES + 3 } },
    { "Gelasio", { F_TIMES, F_TIMES + 1, F_TIMES + 2, F_TIMES + 3 } },
    { "ComicNeue", { F_ARIAL, F_ARIAL + 1, F_ARIAL + 2, F_ARIAL + 3 } },
    { "DejaVuSans", { F_REG, F_BOLD, F_ITALIC, F_BOLDITALIC } } };
enum { CMAP = 0x3000, KERN = 4096 };

static struct font {
    stbtt_fontinfo f;
    bool tried, ok, kerned;
    size_t size;
    float em, asc, desc;
    u16 *map;
    i16 *adv;
    int nglyph;
    struct {
        u32 pair;
        i16 k;
    } *kern;
} fonts[NFONTS];

static int stands_for(int i) { return i < F_ARIAL ? fallback[i] : WIDE[(i - F_ARIAL) / 4].other[(i - F_ARIAL) & 3]; }

static struct font *get(int i) {
    static const char *const STYLE[] = { "-Regular", "-Bold", "-Italic", "-BoldItalic" };
    struct font *f = &fonts[i];
    if (f->tried) return f->ok ? f : i == stands_for(i) ? NULL : get(stands_for(i));
    f->tried = true;
    bool extra = i == F_OTHER || (i >= F_ARIAL && (i < F_TIMES || i >= F_COURIER));
    const char *dir = getenv(extra ? "AURA_EXTRA" : "AURA_SHARE");
    char p[PATH_MAX];
    if (!dir) dir = extra ? "/packs/extra" : "/system/share";
    if (i < F_ARIAL) snprintf(p, sizeof(p), "%s/fonts/%s.ttf", dir, files[i]);
    else
        snprintf(p, sizeof(p), "%s/fonts/%s%s.ttf", dir, WIDE[(i - F_ARIAL) / 4].file,
            i == F_VERDANA ? "" : STYLE[(i - F_ARIAL) & 3]);
    int fd = open(p, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) {
        if (fd >= 0) close(fd);
        return get(i);
    }
    void *d = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (d == MAP_FAILED || !stbtt_InitFont(&f->f, d, stbtt_GetFontOffsetForIndex(d, 0))) return get(i);
    int a, de, g;
    stbtt_GetFontVMetrics(&f->f, &a, &de, &g);
    f->em = stbtt_ScaleForMappingEmToPixels(&f->f, 1);
    f->asc = a * f->em;
    f->desc = -de * f->em;
    f->nglyph = f->f.numGlyphs;
    f->map = malloc(CMAP * 2);
    memset(f->map, 0xFF, CMAP * 2);
    f->adv = malloc(f->nglyph * 2);
    memset(f->adv, 0x80, f->nglyph * 2);
    f->kerned = i != F_MONO && i != F_MONOBOLD && i < F_ARIAL;
    if (f->kerned) f->kern = calloc(KERN, sizeof(*f->kern));
    f->size = st.st_size;
    f->ok = true;
    return f;
}

static int glyph_of(struct font *f, u32 cp) {
    if (cp >= CMAP) return stbtt_FindGlyphIndex(&f->f, cp);
    if (f->map[cp] == 0xFFFF) f->map[cp] = stbtt_FindGlyphIndex(&f->f, cp);
    return f->map[cp];
}

// Characters the fonts lack: letters in fancy dress become plain ones, and pictographs become the line icons of the
// desktop, in the colour of the text.
static u32 plain_of(u32 c) {
    if (c >= 0x1D400 && c < 0x1D6A4) {
        int k = (c - 0x1D400) % 52;
        return k < 26 ? 'A' + k : 'a' + k - 26;
    }
    if (c >= 0x1D6A8 && c < 0x1D7CA) {
        static const u16 T[] = { 0x2202, 0x3B5, 0x3B8, 0x3BA, 0x3C6, 0x3C1, 0x3C0 };
        int k = (c - 0x1D6A8) % 58;
        return k == 17 ? 0x398 : k < 25 ? 0x391 + k : k == 25 ? 0x2207 : k < 51 ? 0x3B1 + k - 26 : T[k - 51];
    }
    if (c >= 0x1D7CE && c < 0x1D800) return '0' + (c - 0x1D7CE) % 10;
    if (c >= 0xFF01 && c <= 0xFF5E) return c - 0xFEE0;
    if (c >= 0x1F1E6 && c <= 0x1F1FF) return 'A' + c - 0x1F1E6;
    if ((c >= 0x2000 && c <= 0x200A) || c == 0x202F || c == 0x205F || c == 0x3000) return ' ';
    if (c == 0x2010 || c == 0x2011 || c == 0x2043) return '-';
    if (c >= 0x2460 && c <= 0x2468) return '1' + c - 0x2460;
    static const struct {
        u16 c;
        char t;
    } L[] = { { 0x2102, 'C' }, { 0x210A, 'g' }, { 0x210B, 'H' }, { 0x210C, 'H' }, { 0x210D, 'H' }, { 0x210E, 'h' },
        { 0x2110, 'I' }, { 0x2111, 'I' }, { 0x2112, 'L' }, { 0x2113, 'l' }, { 0x2115, 'N' }, { 0x2118, 'p' },
        { 0x2119, 'P' }, { 0x211A, 'Q' }, { 0x211B, 'R' }, { 0x211C, 'R' }, { 0x211D, 'R' }, { 0x2124, 'Z' },
        { 0x2128, 'Z' }, { 0x212C, 'B' }, { 0x212D, 'C' }, { 0x212F, 'e' }, { 0x2130, 'E' }, { 0x2131, 'F' },
        { 0x2133, 'M' }, { 0x2134, 'o' }, { 0x2145, 'D' }, { 0x2146, 'd' }, { 0x2147, 'e' }, { 0x2148, 'i' },
        { 0x2149, 'j' }, { 0x2215, '/' }, { 0x2236, ':' }, { 0x2223, '|' } };
    for (int i = 0; i < (int)LEN(L); i++)
        if (L[i].c == c) return L[i].t;
    return 0;
}

static bool unseen(u32 c) {
    return (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) ||
        (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF || c == 0xAD || c == 0x20E3 || (c >= 0x1F3FB && c <= 0x1F3FF) ||
        (c >= 0xE0000 && c <= 0xE0FFF);
}

// sorted
static const struct {
    u32 a, z;
    const char *icon;
} PICS[] = { { 0x2139, 0x2139, "info" }, { 0x231A, 0x231B, "clock" }, { 0x2328, 0x2328, "keyboard" },
    { 0x23CF, 0x23CF, "eject" }, { 0x23E9, 0x23E9, "next" }, { 0x23EA, 0x23EA, "prev" }, { 0x23ED, 0x23ED, "next" },
    { 0x23EE, 0x23EE, "prev" }, { 0x23F0, 0x23F3, "clock" }, { 0x23F8, 0x23F8, "pause" }, { 0x23F9, 0x23F9, "stop" },
    { 0x23FA, 0x23FA, "record" }, { 0x25B6, 0x25B6, "play" }, { 0x2600, 0x2600, "sun" }, { 0x2601, 0x2601, "cloud" },
    { 0x2602, 0x2602, "umbrella" }, { 0x2605, 0x2605, "star-fill" }, { 0x2606, 0x2606, "star" },
    { 0x260E, 0x260F, "phone" }, { 0x2614, 0x2614, "umbrella" }, { 0x2615, 0x2615, "cup" }, { 0x2630, 0x2630, "menu" },
    { 0x2639, 0x2639, "sad" }, { 0x263A, 0x263B, "smile" }, { 0x2665, 0x2665, "heart" }, { 0x266A, 0x266C, "music" },
    { 0x267B, 0x267B, "refresh" }, { 0x2691, 0x2691, "flag" }, { 0x2692, 0x2692, "hammer" }, { 0x2699, 0x2699, "gear" },
    { 0x26A0, 0x26A0, "warning" }, { 0x26A1, 0x26A1, "zap" }, { 0x26C5, 0x26C5, "cloud" },
    { 0x26F6, 0x26F6, "fullscreen" }, { 0x2702, 0x2702, "cut" }, { 0x2705, 0x2705, "check-circle" },
    { 0x2708, 0x2708, "plane" }, { 0x2709, 0x2709, "mail" }, { 0x270A, 0x270B, "hand" }, { 0x270E, 0x2710, "edit" },
    { 0x2713, 0x2714, "check" }, { 0x2715, 0x2718, "close" }, { 0x2728, 0x2728, "sparkle" }, { 0x2744, 0x2746, "snow" },
    { 0x274C, 0x274E, "close" }, { 0x2753, 0x2754, "help" }, { 0x2755, 0x2757, "warning" }, { 0x2763, 0x2764, "heart" },
    { 0x2795, 0x2795, "plus" }, { 0x2796, 0x2796, "minus" }, { 0x27A1, 0x27A1, "arrow-right" },
    { 0x2B05, 0x2B05, "arrow-left" }, { 0x2B06, 0x2B06, "arrow-up" }, { 0x2B07, 0x2B07, "arrow-down" },
    { 0x2B50, 0x2B50, "star-fill" }, { 0x1F300, 0x1F30C, "cloud" }, { 0x1F30D, 0x1F310, "globe" },
    { 0x1F311, 0x1F31C, "moon" }, { 0x1F31D, 0x1F31E, "sun" }, { 0x1F31F, 0x1F320, "star-fill" },
    { 0x1F321, 0x1F32C, "cloud" }, { 0x1F331, 0x1F343, "leaf" }, { 0x1F375, 0x1F37E, "cup" },
    { 0x1F381, 0x1F381, "gift" }, { 0x1F384, 0x1F384, "leaf" }, { 0x1F386, 0x1F38A, "sparkle" },
    { 0x1F396, 0x1F397, "trophy" }, { 0x1F399, 0x1F39A, "mic" }, { 0x1F3A4, 0x1F3A4, "mic" },
    { 0x1F3A5, 0x1F3A5, "video" }, { 0x1F3A7, 0x1F3A7, "headphones" }, { 0x1F3A8, 0x1F3A8, "palette" },
    { 0x1F3AC, 0x1F3AC, "video" }, { 0x1F3AE, 0x1F3AE, "gamepad" }, { 0x1F3AF, 0x1F3AF, "target" },
    { 0x1F3B5, 0x1F3BC, "music" }, { 0x1F3C1, 0x1F3C1, "flag" }, { 0x1F3C5, 0x1F3C6, "trophy" },
    { 0x1F3E0, 0x1F3E3, "home" }, { 0x1F3F3, 0x1F3F4, "flag" }, { 0x1F3F7, 0x1F3F7, "tag" },
    { 0x1F401, 0x1F401, "mouse" }, { 0x1F40A, 0x1F40A, "bug" }, { 0x1F41B, 0x1F41E, "bug" },
    { 0x1F440, 0x1F441, "eye" }, { 0x1F446, 0x1F446, "arrow-up" }, { 0x1F447, 0x1F447, "arrow-down" },
    { 0x1F448, 0x1F448, "arrow-left" }, { 0x1F449, 0x1F449, "arrow-right" }, { 0x1F44A, 0x1F44C, "hand" },
    { 0x1F44D, 0x1F44D, "thumb-up" }, { 0x1F44E, 0x1F44E, "thumb-down" }, { 0x1F44F, 0x1F450, "hand" },
    { 0x1F464, 0x1F464, "user" }, { 0x1F465, 0x1F46A, "users" }, { 0x1F493, 0x1F49F, "heart" },
    { 0x1F4A1, 0x1F4A1, "bulb" }, { 0x1F4A5, 0x1F4A5, "zap" }, { 0x1F4A7, 0x1F4A7, "drop" },
    { 0x1F4AC, 0x1F4AD, "note" }, { 0x1F4AF, 0x1F4AF, "check-circle" }, { 0x1F4BB, 0x1F4BB, "display" },
    { 0x1F4BE, 0x1F4BE, "save" }, { 0x1F4BF, 0x1F4C0, "disk" }, { 0x1F4C1, 0x1F4C1, "folder" },
    { 0x1F4C2, 0x1F4C2, "folder-open" }, { 0x1F4C3, 0x1F4C4, "file-text" }, { 0x1F4C5, 0x1F4C6, "calendar" },
    { 0x1F4C7, 0x1F4C7, "file" }, { 0x1F4C8, 0x1F4C9, "chart-line" }, { 0x1F4CA, 0x1F4CA, "chart" },
    { 0x1F4CB, 0x1F4CB, "paste" }, { 0x1F4CC, 0x1F4CD, "pin" }, { 0x1F4CE, 0x1F4CE, "link" },
    { 0x1F4CF, 0x1F4D0, "ruler" }, { 0x1F4D1, 0x1F4D1, "bookmark" }, { 0x1F4D2, 0x1F4DA, "book" },
    { 0x1F4DC, 0x1F4DD, "edit" }, { 0x1F4DE, 0x1F4DF, "phone" }, { 0x1F4E3, 0x1F4E3, "volume" },
    { 0x1F4E4, 0x1F4E4, "upload" }, { 0x1F4E5, 0x1F4E5, "download" }, { 0x1F4E6, 0x1F4E6, "package" },
    { 0x1F4E7, 0x1F4EC, "mail" }, { 0x1F4F0, 0x1F4F0, "file-text" }, { 0x1F4F1, 0x1F4F2, "phone" },
    { 0x1F4F7, 0x1F4F8, "camera" }, { 0x1F4F9, 0x1F4FA, "video" }, { 0x1F500, 0x1F500, "shuffle" },
    { 0x1F501, 0x1F502, "repeat" }, { 0x1F503, 0x1F504, "refresh" }, { 0x1F507, 0x1F507, "volume-mute" },
    { 0x1F508, 0x1F508, "volume-low" }, { 0x1F509, 0x1F50A, "volume" }, { 0x1F50B, 0x1F50C, "battery" },
    { 0x1F50D, 0x1F50E, "search" }, { 0x1F50F, 0x1F510, "lock" }, { 0x1F511, 0x1F511, "key" },
    { 0x1F512, 0x1F512, "lock" }, { 0x1F513, 0x1F513, "unlock" }, { 0x1F514, 0x1F514, "bell" },
    { 0x1F515, 0x1F515, "bell-off" }, { 0x1F516, 0x1F516, "bookmark" }, { 0x1F517, 0x1F517, "link" },
    { 0x1F525, 0x1F525, "flame" }, { 0x1F527, 0x1F529, "hammer" }, { 0x1F550, 0x1F567, "clock" },
    { 0x1F58A, 0x1F58D, "edit" }, { 0x1F590, 0x1F596, "hand" }, { 0x1F5A5, 0x1F5A5, "display" },
    { 0x1F5A8, 0x1F5A8, "printer" }, { 0x1F5B1, 0x1F5B2, "mouse" }, { 0x1F5BC, 0x1F5BC, "image" },
    { 0x1F5C2, 0x1F5C4, "archive" }, { 0x1F5D1, 0x1F5D1, "trash" }, { 0x1F5D2, 0x1F5D2, "note" },
    { 0x1F5D3, 0x1F5D3, "calendar" }, { 0x1F5DD, 0x1F5DD, "key" }, { 0x1F600, 0x1F619, "smile" },
    { 0x1F61A, 0x1F61D, "smile" }, { 0x1F61E, 0x1F637, "sad" }, { 0x1F638, 0x1F63D, "smile" },
    { 0x1F63E, 0x1F63F, "sad" }, { 0x1F641, 0x1F641, "sad" }, { 0x1F642, 0x1F643, "smile" },
    { 0x1F64B, 0x1F64F, "hand" }, { 0x1F680, 0x1F680, "rocket" }, { 0x1F695, 0x1F699, "car" },
    { 0x1F6A8, 0x1F6A8, "warning" }, { 0x1F6A9, 0x1F6A9, "flag" }, { 0x1F6AB, 0x1F6AB, "close" },
    { 0x1F6D1, 0x1F6D1, "stop" }, { 0x1F6D2, 0x1F6D2, "cart" }, { 0x1F6E0, 0x1F6E1, "shield" },
    { 0x1F6EB, 0x1F6EC, "plane" }, { 0x1F910, 0x1F915, "smile" }, { 0x1F916, 0x1F916, "robot" },
    { 0x1F917, 0x1F917, "smile" }, { 0x1F918, 0x1F91F, "hand" }, { 0x1F920, 0x1F92F, "smile" },
    { 0x1F947, 0x1F949, "trophy" }, { 0x1F970, 0x1F97A, "smile" }, { 0x1F9E9, 0x1F9E9, "puzzle" },
    { 0x1F9EA, 0x1F9EB, "bucket" }, { 0x1F9ED, 0x1F9ED, "globe" }, { 0x1FAF0, 0x1FAF8, "hand" } };

static int pic_of(u32 c) {
    int a = 0, z = LEN(PICS) - 1;
    while (a <= z) {
        int m = (a + z) / 2;
        if (c < PICS[m].a) z = m - 1;
        else if (c > PICS[m].z) a = m + 1;
        else return m + 1;
    }
    return c >= 0x1F300 && c <= 0x1FAFF ? (int)LEN(PICS) + 1 : 0;
}

static struct font pics;  // stands for all that: glyph 0 = nothing to see, then PICS, then something unknown

const u8 *font_data(int i, size_t *n) {
    struct font *f = get(i);
    if (!f) return NULL;
    *n = f->size;
    return f->f.data;
}

bool has_glyph(int i, u32 cp) {
    struct font *f = get(i);
    return f && glyph_of(f, cp) != 0;
}

static struct font *pick(int i, u32 cp, int *g) {  // the font that has the character
    struct font *f = get(i);
    if (!f) return NULL;
    if ((*g = glyph_of(f, cp)) || cp < 32) return f;
    static const u8 other[] = { F_MONO, F_REG };
    for (int k = 0; k < 2; k++) {
        struct font *o = get(other[k]);
        if (o && o != f && (*g = glyph_of(o, cp))) return o;
    }
    if (unseen(cp)) {
        *g = 0;
        return &pics;
    }
    u32 p = plain_of(cp);
    if (p == ' ' || p == '-' || (p && cp >= 0x3000)) return pick(i, p, g);
    int pic = pic_of(cp);
    if (pic && pic <= (int)LEN(PICS)) return *g = pic, &pics;
    struct font *o = get(F_OTHER);
    if (o && o != f && (*g = glyph_of(o, cp))) return o;
    if (p) return pick(i, p, g);
    if ((*g = pic)) return &pics;
    *g = glyph_of(f, 0xFFFD);
    return f;
}

static float advance(struct font *f, int g) {
    if (f == &pics) return !g ? 0 : g > (int)LEN(PICS) ? 0.7f : 1.25f;
    if (g >= f->nglyph) return 0;
    if (f->adv[g] == (i16)0x8080) {
        int a, l;
        stbtt_GetGlyphHMetrics(&f->f, g, &a, &l);
        f->adv[g] = a;
    }
    return f->adv[g] * f->em;
}

static float kerning(struct font *f, int a, int b) {
    if (!f->kerned || !a || !b) return 0;
    u32 k = (u32)a << 16 | b, h = (k * 2654435761u) >> 20;
    if (f->kern[h].pair != k) {
        f->kern[h].pair = k;
        f->kern[h].k = stbtt_GetGlyphKernAdvance(&f->f, a, b);
    }
    return f->kern[h].k * f->em;
}

bool font_there(int i) {
    get(i);
    return fonts[i].ok;
}

float font_asc(int i, float size) {
    struct font *f = get(i);
    return f ? f->asc * size : size;
}

float line_h(int i, float size) {
    struct font *f = get(i);
    return f ? (f->asc + f->desc) * size : size * 1.2f;
}

// ---- outlines -----------------------------------------------------------------------------------
void p_glyph(int i, int g, float size, float x, float y) {
    if (i < 0 || i >= (int)LEN(fonts) || !fonts[i].ok) return;
    struct font *f = &fonts[i];
    stbtt_vertex *v;
    int n = stbtt_GetGlyphShape(&f->f, g, &v);
    float k = f->em * size;
#define X(a) (x + (a) * k)
#define Y(a) (y - (a) * k)
    for (int j = 0; j < n; j++) {
        stbtt_vertex *q = &v[j];
        if (q->type == STBTT_vmove) p_move(X(q->x), Y(q->y));
        else if (q->type == STBTT_vline) p_line(X(q->x), Y(q->y));
        else if (q->type == STBTT_vcurve) p_quad(X(q->cx), Y(q->cy), X(q->x), Y(q->y));
        else if (q->type == STBTT_vcubic) p_cubic(X(q->cx), Y(q->cy), X(q->cx1), Y(q->cy1), X(q->x), Y(q->y));
    }
#undef X
#undef Y
    stbtt_FreeShape(&f->f, v);
}

// ---- glyph cache --------------------------------------------------------------------------------
struct glyph {
    u64 key;
    u8 *px;
    i16 w, h, x, y;
};

static struct glyph *cache;
static u32 ccap, cused;
static size_t cbytes;

static struct glyph *glyph_px(struct font *f, int fi, float px, int g, int phase) {
    u64 key = (u64)(f - fonts + 1) << 56 | (u64)(u32)(px * 4 + 0.5f) << 32 | (u64)g << 8 | phase;
    (void)fi;
    if (!cache || cbytes > 6 << 20 || cused * 2 > ccap) {  // grow, or start again when it got too big
        if (cache && (cbytes > 6 << 20 || ccap >= 32768)) {
            for (u32 i = 0; i < ccap; i++) free(cache[i].px);
            memset(cache, 0, ccap * sizeof(*cache));
            cused = 0;
            cbytes = 0;
        } else {
            struct glyph *o = cache;
            u32 oc = ccap;
            ccap = oc ? oc * 4 : 2048;
            cache = calloc(ccap, sizeof(*cache));
            for (u32 i = 0; i < oc; i++)
                if (o[i].key) {
                    u32 h = (o[i].key * 0x9E3779B97F4A7C15ull) >> 40 & (ccap - 1);
                    while (cache[h].key) h = (h + 1) & (ccap - 1);
                    cache[h] = o[i];
                }
            free(o);
        }
    }
    u32 h = (key * 0x9E3779B97F4A7C15ull) >> 40 & (ccap - 1);
    for (; cache[h].key; h = (h + 1) & (ccap - 1))
        if (cache[h].key == key) return &cache[h];
    struct glyph *e = &cache[h];
    e->key = key;
    cused++;
    float s = f->em * (u32)(px * 4 + 0.5f) / 4.0f;  // the size that the key stands for
    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBoxSubpixel(&f->f, g, s, s, phase / 4.0f, 0, &x0, &y0, &x1, &y1);
    int w = x1 - x0, hh = y1 - y0;
    if (w > 0 && hh > 0 && w < 4096 && hh < 4096) {
        e->px = malloc((size_t)w * hh);
        stbtt_MakeGlyphBitmapSubpixel(&f->f, e->px, w, hh, w, s, s, phase / 4.0f, 0, g);
        e->w = w;
        e->h = hh;
        e->x = x0;
        e->y = y0;
        cbytes += (size_t)w * hh;
    }
    return e;
}

static u8 lut[2][256];

static void make_lut(void) {
    for (int i = 0; i < 256; i++) {
        lut[0][i] = (u8)(powf(i / 255.0f, 0.78f) * 255 + 0.5f);
        lut[1][i] = (u8)(powf(i / 255.0f, 0.90f) * 255 + 0.5f);
    }
}

float text_n(struct canvas *c, int font, float size, float x, float y, const char *s, int n, color col) {
    struct font *base = get(font);
    if (!base) return 0;
    if (!lut[0][255]) make_lut();
    float px = size * c->s, pen = (x + c->ox) * c->s, start = pen,
          by = floorf((y + c->oy + base->asc * size) * c->s + 0.5f);
    u32 v = premul(col);
    const u8 *lt = lut[luma(col) > 0.5f];
    int prev = 0;
    struct font *pf = NULL;
    float more = px * 0.4f + 4;  // letters may be taller than their line
    bool out = by + base->desc * px + more < c->clip.y0 || by - base->asc * px - more > c->clip.y1 ||
        !(fabsf(by) < 1e7f && px < 4096);
#ifdef VX_HOST
    if (ui_list && !out && start < c->clip.x1 && !rec_painting)
        fprintf(ui_list, "%.0f\t%.0f\t0\t0\twritten\t%.*s\n", x, y, n, s);
#endif
    if (c->rec && !c->sink) {  // painted later, now only the width
        n = strnlen(s, n);
        if (!out && n && start < c->clip.x1 + px)
            rec_add(c, (struct op){ .kind = OP_TEXT, .n = n, .ns = font, .v = { size, x, y }, .a = col },
                by - base->asc * px - more, by + base->desc * px + more, s, n, NULL, 0, 0);
        out = true;
    }
    for (int i = 0; i < n && s[i];) {
        u32 cp;
        int l = utf8_get(s + i, &cp), g;
        i += l;
        if (cp == '\t') {
            float t = advance(base, glyph_of(base, ' ')) * px * 4;
            pen = start + ceilf((pen - start) / t + 0.01f) * t;
            prev = 0;
            continue;
        }
        struct font *f = pick(font, cp, &g);
        if (pf == f) pen += kerning(f, prev, g) * px;
        prev = g;
        pf = f;
        if (f == &pics) {
            if (!out && g) {
                float lx = pen / c->s - c->ox, base_y = y + base->asc * size;
                if (g > (int)LEN(PICS))
                    disc(c, lx + size * 0.35f, base_y - size * 0.36f, size * 0.16f, alpha(col, 0.5f));
                else
                    icon(c, PICS[g - 1].icon, R(lx + size * 0.05f, base_y - size * 0.94f, size * 1.15f, size * 1.15f),
                        col);
            }
            pen += advance(f, g) * px;
            continue;
        }
        if (c->sink) {
            if (cp >= 32)
                c->sink->glyph(c->sink, c, f - fonts, px, pen, (y + c->oy + base->asc * size) * c->s, g, cp, col);
            pen += advance(f, g) * px;
            continue;
        }
        if (!out && cp > 32 && pen < c->clip.x1 + px && pen > c->clip.x0 - px * 3) {
            float fl = floorf(pen);
            int ph = (int)((pen - fl) * 4), ix = (int)fl;
            struct glyph *q = glyph_px(f, font, px, g, ph);
            if (q->px) {
                int gx = ix + q->x, gy = (int)by + q->y, x0 = MAX(gx, c->clip.x0), x1 = MIN(gx + q->w, c->clip.x1),
                    y0 = MAX(gy, c->clip.y0), y1 = MIN(gy + q->h, c->clip.y1);
                for (int yy = y0; yy < y1; yy++) {
                    const u8 *m = q->px + (size_t)(yy - gy) * q->w - gx;
                    u32 *d = c->px + (size_t)yy * c->stride;
                    for (int xx = x0; xx < x1; xx++)
                        if (m[xx]) {
                            u32 k = lt[m[xx]], t = k == 255 ? v : scale8(v, k);
                            d[xx] = t + scale8(d[xx], 255 - (t >> 24));
                        }
                }
            }
        }
        pen += advance(f, g) * px;
    }
    return (pen - start) / c->s;
}

float text(struct canvas *c, int font, float size, float x, float y, const char *s, color col) {
    return text_n(c, font, size, x, y, s, strlen(s), col);
}

static float step(int font, float size, u32 cp, int *prev, struct font **pf, float at) {
    struct font *b = get(font);
    if (!b) return size / 2;
    if (cp == '\t') {
        float t = advance(b, glyph_of(b, ' ')) * size * 4;
        *prev = 0;
        return ceilf(at / t + 0.01f) * t - at;
    }
    int g;
    struct font *f = pick(font, cp, &g);
    float k = *pf == f ? kerning(f, *prev, g) : 0;
    *prev = g;
    *pf = f;
    return (advance(f, g) + k) * size;
}

float text_wn(int font, float size, const char *s, int n) {
    float w = 0;
    int prev = 0;
    struct font *pf = NULL;
    for (int i = 0; i < n && s[i];) {
        u32 cp;
        i += utf8_get(s + i, &cp);
        w += step(font, size, cp, &prev, &pf, w);
    }
    return w;
}

float text_w(int font, float size, const char *s) { return text_wn(font, size, s, INT_MAX); }

int text_fit(int font, float size, const char *s, int n, float w) {
    float x = 0;
    int prev = 0, i = 0;
    struct font *pf = NULL;
    while (i < n && s[i]) {
        u32 cp;
        int l = utf8_get(s + i, &cp);
        x += step(font, size, cp, &prev, &pf, x);
        if (x > w + 0.01f) break;
        i += l;
    }
    return i;
}

int text_at(int font, float size, const char *s, float at) {
    float x = 0;
    int prev = 0, i = 0;
    struct font *pf = NULL;
    while (s[i]) {
        u32 cp;
        int l = utf8_get(s + i, &cp);
        float a = step(font, size, cp, &prev, &pf, x);
        if (x + a / 2 > at) break;
        x += a;
        i += l;
    }
    return i;
}

float text_in(struct canvas *c, struct rect r, int align, int font, float size, const char *s, color col) {
    float w = text_w(font, size, s), y = r.y + (r.h - line_h(font, size)) / 2;
    if (w <= r.w + 0.5f)
        return text(c, font, size,
            align == A_CENTER      ? r.x + (r.w - w) / 2
                : align == A_RIGHT ? r.x + r.w - w
                                   : r.x,
            y, s, col);
    float e = text_w(font, size, "…");
    int n = text_fit(font, size, s, INT_MAX, r.w - e);
    while (n > 0 && s[n - 1] == ' ') n--;
    if (r.w < e) return 0;
    float q = text_n(c, font, size, r.x, y, s, n, col);
    return q + text(c, font, size, r.x + q, y, "…", col);
}

float text_wrap(struct canvas *c, struct rect r, int align, int font, float size, const char *s, color col) {
    float lh = line_h(font, size) * 1.12f, y = r.y;
    while (*s) {
        int nl = strcspn(s, "\n"), n = text_fit(font, size, s, nl, r.w), next = n;
        if (n < nl) {
            int k = n;
            while (k > 0 && s[k] != ' ' && s[k - 1] != '-') k--;
            if (k > 0) n = k;
            else if (!n) {
                u32 cp;
                n = utf8_get(s, &cp);
            }
            next = n;
            while (s[next] == ' ') next++;
        } else if (s[nl] == '\n') next = nl + 1;
        if (c && y + lh <= r.y + r.h + lh * 0.7f) {
            float w = align ? text_wn(font, size, s, n) : 0;
            text_n(c, font, size,
                align == A_CENTER      ? r.x + (r.w - w) / 2
                    : align == A_RIGHT ? r.x + r.w - w
                                       : r.x,
                y, s, n, col);
        }
        y += lh;
        s += next;
        if (!next) break;
    }
    return y - r.y;
}
