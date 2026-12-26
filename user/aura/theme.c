// SPDX-License-Identifier: GPL-3.0-or-later
// Preferences (one text file), colours derived from them, and the global themes that set everything at once.
#include "aura.h"

struct prefs P = {
#define S(n, z, d) .n = d,
#define I(n, d)    .n = d,
#define F(n, d)    .n = d,
    PREFS(S, I, F)
#undef S
#undef I
#undef F
};

struct theme T;
void (*prefs_saved)(void);
const char *const style_names[] = { "Smooth", "Flat", "Outline", "Glass", "Classic", NULL };
const char *const icon_themes[] = { "Aura", "Circle", "Flat", "Line", "Mono", "Pastel", "Neon", "Paper", NULL };
const char *const cursor_themes[] = { "Aura", "Aura Light", "Classic", "Accent", "Neon", "Round", NULL };
const char *const deco_names[] = { "Aura", "Pebbles", "Square", "Slim", "Bars", "Retro", NULL };
const char *const panel_names[] = { "Dock and bar", "Taskbar", "Island", "Side dock", "Minimal", NULL };
const char *const sound_themes[] = { "Aura", "Marimba", "Glass", "Retro", "Soft", "Silent", NULL };
const char *const splash_names[] = { "Orbit", "Pulse", "Bars", "Rise", "None", NULL };
const char *const login_names[] = { "Card", "Side panel", "Minimal", "Big clock", NULL };

const struct global_theme global_themes[] = {
    { "Aurora", "Violet night under northern lights", 1, "7C5CFF", "aurora", ST_SMOOTH, "Aura", 0, 0, "Aura", 0, "Aura",
        12, 1 },
    { "Daylight", "Clean and bright", 0, "2F6BFF", "daybreak", ST_SMOOTH, "Aura", 0, 0, "Aura", 1, "Aura", 10, 1 },
    { "Nordic", "Cool slate and frost", 1, "88C0D0", "fjord", ST_FLAT, "Flat", 3, 0, "Aura", 1, "Soft", 6, 1 },
    { "Neon Night", "Synthwave, all lights on", 1, "FF3D9A", "neon", ST_OUTLINE, "Neon", 4, 0, "Neon", 2, "Retro", 10,
        1 },
    { "Forest", "Mist between the trees", 1, "4ADE80", "forest", ST_SMOOTH, "Circle", 1, 1, "Aura", 0, "Marimba", 14,
        1 },
    { "Ember", "Warm coals", 1, "FF7A3D", "ember", ST_GLASS, "Aura", 0, 0, "Accent", 2, "Marimba", 12, 1 },
    { "Sakura", "Soft spring pastels", 0, "EC5F9B", "sakura", ST_SMOOTH, "Pastel", 1, 1, "Round", 0, "Glass", 16, 1 },
    { "Lagoon", "Turquoise water", 0, "0EA5A4", "lagoon", ST_GLASS, "Circle", 0, 0, "Aura", 2, "Glass", 14, 1 },
    { "Marigold", "Saffron, sand and sun", 0, "E8890C", "dunes", ST_SMOOTH, "Aura", 0, 0, "Aura", 3, "Marimba", 12, 1 },
    { "Graphite", "No colour, no distraction", 1, "A3ADBF", "graphite", ST_FLAT, "Mono", 2, 0, "Classic", 1, "Soft", 4,
        0 },
    { "Paper", "Ink on paper", 0, "3B4256", "paper", ST_OUTLINE, "Paper", 3, 0, "Classic", 4, "Soft", 4, 0 },
    { "Deep Space", "Far away from everything", 1, "5AA9FF", "planet", ST_GLASS, "Line", 0, 0, "Aura Light", 0, "Glass",
        12, 1 },
    { "Retro", "The nineties called", 0, "0B4DA2", "teal", ST_CLASSIC, "Flat", 5, 0, "Classic", 1, "Retro", 0, 0 },
    { "High Contrast", "Easy to read for everyone", 1, "FFD400", "black", ST_OUTLINE, "Line", 2, 0, "Aura Light", 1,
        "Aura", 4, 0 },
};

const int nglobal_themes = LEN(global_themes);

// tests use the time zone of the build machine
static bool headless_time(void) { return getenv("AURA_SCREEN") || getenv("AURA_HEADLESS"); }

static char *conf_file(void) {
    static char p[PATH_MAX];
    const char *f = getenv("AURA_CONF");
    snprintf(p, sizeof(p), "%s", f ? f : config_path("settings.conf"));
    return p;
}

static void set(const char *k, const char *v) {
#define S(n, z, d)                 \
    if (!strcmp(k, #n)) {          \
        snprintf(P.n, z, "%s", v); \
        return;                    \
    }
#define I(n, d)           \
    if (!strcmp(k, #n)) { \
        P.n = atoi(v);    \
        return;           \
    }
#define F(n, d)           \
    if (!strcmp(k, #n)) { \
        P.n = atof(v);    \
        return;           \
    }
    PREFS(S, I, F)
#undef S
#undef I
#undef F
}

void prefs_load(void) {
    // programs started later inherit it
    char *z = read_file("/etc/timezone", NULL);
    if (z && !headless_time()) {
        z[strcspn(z, "\n")] = 0;
        if (*z && strcspn(z, "0123456789") < strlen(z)) {
            setenv("TZ", z, 1);
            tzset();
        }
    }
    free(z);
    char *t = read_file(conf_file(), NULL), *save = NULL;
    for (char *l = t ? strtok_r(t, "\n", &save) : NULL; l; l = strtok_r(NULL, "\n", &save)) {
        char *e = strchr(l, '=');
        if (*l == '#' || !e) continue;
        *e = 0;
        set(l, e + 1);
    }
    free(t);
    theme_update();
}

int prefs_text(char *b, size_t max) {  // P as "key=value" lines
    size_t n = 0;
#define S(k, z, d) n += snprintf(b + n, max - n, #k "=%s\n", P.k);
#define I(k, d)    n += snprintf(b + n, max - n, #k "=%d\n", P.k);
#define F(k, d)    n += snprintf(b + n, max - n, #k "=%g\n", P.k);
    PREFS(S, I, F)
#undef S
#undef I
#undef F
    return n;
}

void set_dark(bool on) {
    P.dark = on;
    if (!strcmp(P.term_theme, "Aura") || !strcmp(P.term_theme, "Paper"))
        snprintf(P.term_theme, sizeof(P.term_theme), "%s", on ? "Aura" : "Paper");
}

void prefs_save(void) {
    char b[8192];
    int n = sprintf(b, "# VectraOS desktop settings, written by the Settings app\n");
    n += prefs_text(b + n, sizeof(b) - n);
    write_file(conf_file(), b, n);
    theme_update();
    if (prefs_saved) prefs_saved();
}

void theme_update(void) {
    color a = RGB(strtoul(P.accent, NULL, 16)), w = RGB(0xFFFFFF), k = RGB(0);
    bool contrast = !strcmp(P.theme, "High Contrast");
    T.dark = P.dark;
    T.accent = a;
    T.on_accent = on_color(a);
    T.style = CLAMP(P.style, 0, NSTYLES - 1);
    if (T.dark) {
        T.bg = mix(RGB(0x14161D), a, 0.03f);
        T.side = mix(RGB(0x0F1117), a, 0.025f);
        T.card = mix(RGB(0x1D202A), a, 0.03f);
        T.field = mix(RGB(0x282C39), a, 0.03f);
        T.line = 0x20FFFFFF;
        T.text = RGB(0xEEF1F7);
        T.dim = RGB(0xA6AEC0);
        T.faint = RGB(0x6D7589);
        T.hover = 0x12FFFFFF;
        T.press = 0x20FFFFFF;
        T.sel = alpha(a, 0.30f);
        T.good = RGB(0x4ADE80);
        T.warn = RGB(0xFBBF24);
        T.bad = RGB(0xF87171);
        if (contrast) {
            T.bg = T.side = k;
            T.card = RGB(0x101010);
            T.field = k;
            T.line = 0xC0FFFFFF;
            T.text = T.dim = w;
            T.faint = RGB(0xC8C8C8);
        }
    } else {
        T.bg = mix(RGB(0xF7F8FB), a, 0.015f);
        T.side = mix(RGB(0xECEEF4), a, 0.03f);
        T.card = w;
        T.field = w;
        T.line = 0x1E101828;
        T.text = RGB(0x171B26);
        T.dim = RGB(0x586175);
        T.faint = RGB(0x929BAE);
        T.hover = 0x0D101828;
        T.press = 0x1A101828;
        T.sel = alpha(a, 0.17f);
        T.good = RGB(0x15A34A);
        T.warn = RGB(0xC77A06);
        T.bad = RGB(0xDC2F3E);
        if (T.style == ST_CLASSIC) {
            T.bg = T.side = RGB(0xD5D2C9);
            T.card = RGB(0xF2F0EA);
            T.field = w;
            T.line = 0x60000000;
        }
    }
    if (T.style == ST_CLASSIC && T.dark) {
        T.bg = T.side = RGB(0x3A3D45);
        T.card = RGB(0x2B2D33);
        T.field = RGB(0x1E1F24);
        T.line = 0x60000000;
    }
    T.rad = P.radius;
    T.rad_s = T.style == ST_CLASSIC ? 0 : T.style == ST_FLAT ? MIN(P.radius, 4) : MIN(P.radius * 0.72f, 10);
    T.fs = CLAMP(P.font_size, 9.0f, 22.0f);
}

void apply_global_theme(const struct global_theme *g) {
#define PUT(f, v) snprintf(P.f, sizeof(P.f), "%s", v)
    PUT(theme, g->name);
    P.dark = g->dark;
    PUT(accent, g->accent);
    PUT(wallpaper, g->wallpaper);
    P.style = g->style;
    PUT(icons, g->icons);
    P.deco = g->deco;
    P.deco_left = g->deco_left;
    PUT(cursor, g->cursor);
    P.panel = g->panel;
    P.panel_side = 0;
    PUT(sounds, g->sounds);
    P.radius = g->radius;
    P.glass = g->glass;
    PUT(term_theme, g->dark ? "Aura" : "Paper");
#undef PUT
}

const struct app apps[] = {
    { "files", "Files", "Browse and manage your files", "Utilities", "", 0 },
    { "browser", "Veil", "Private web browser", "Internet", "html htm", 0 },
    { "terminal", "Terminal", "Command line", "Development", "", 0 },
    { "editor", "Forge", "Code editor", "Development",
        "c h cc cpp hpp cxx rs go py java js mjs ts jsx tsx rb php pl lua sh bash zsh css json xml yaml yml toml sql kt swift cs r mk cmake asm s conf ini cfg log",
        0 },
    { "writer", "Writer", "Documents and letters", "Office", "docx odt rtf", 0 },
    { "sheets", "Sheets", "Spreadsheets and charts", "Office", "xlsx ods csv tsv", 0 },
    { "slides", "Slides", "Presentations", "Office", "pptx", 0 },
    { "notes", "Notes", "Quick notes", "Office", "txt md", 0 },
    { "settings", "Settings", "Make VectraOS yours", "System", "", 0 },
    { "monitor", "System Monitor", "Processes, memory, network", "System", "", 0 },
    { "disks", "Disks", "Drives, partitions, encryption", "System", "img iso", 0 },
    { "installer", "Install VectraOS", "Put VectraOS on a disk", "System", "", 0 },
    { "calculator", "Calculator", "Standard, scientific, programmer, graphs", "Utilities", "", 0 },
    { "screenshot", "Screenshot", "Take pictures of the screen", "Utilities", "", 0 },
    { "recorder", "Screen Recorder", "Record videos of the screen", "Media", "", 0 },
    { "images", "Image Viewer", "Look at and edit pictures", "Media", "png jpg jpeg gif bmp tga ppm", 0 },
    { "video", "Video Player", "Play videos", "Media", "avi mpg mpeg m1v", 0 },
    { "music", "Music", "Play music", "Media", "mp3 flac wav", 0 },
    { "camera", "Camera", "Take pictures with a webcam", "Media", "", 0 },
    { "paint", "Paint", "Draw and sketch", "Media", "", 0 },
    { "clock", "Clock", "World clock, timer, stopwatch, alarms", "Utilities", "", 0 },
    { "calendar", "Calendar", "Dates and events", "Office", "ics", 0 },
    { "archiver", "Archives", "Open and create zip and tar files", "Utilities", "zip tar gz tgz", 0 },
    { "languages", "Languages", "Programming languages on this computer", "Development", "", 0 },
    { "g2048", "2048", "Join the numbers", "Games", "", 0 },
    { "mines", "Mines", "Find them all", "Games", "", 0 },
    { "snake", "Snake", "Eat, grow, survive", "Games", "", 0 },
    { "help", "Help", "How to use VectraOS", "System", "", 0 },
    { "welcome", "Welcome", "First steps", "System", "", 0 },
};

const int napps = LEN(apps);

const struct app *app_find(const char *id) {
    for (int i = 0; i < napps; i++)
        if (!strcmp(apps[i].id, id)) return &apps[i];
    return NULL;
}

const struct app *app_for_file(const char *path) {
    for (int i = 0; i < napps; i++)
        if (ext_in(path, apps[i].exts)) return &apps[i];
    return NULL;
}

// ---- alarms -------------------------------------------------------------------------------------
long alarm_time(const char *l, long after) {
    int h, m, days, on;
    long at;
    if (*l == 't' || *l == 's') return sscanf(l + 1, "%ld", &at) == 1 ? at : 0;
    if (*l != 'a' || sscanf(l + 1, "%d %d %d %d", &h, &m, &days, &on) != 4 || !on || h < 0 || h > 23 || m < 0 || m > 59)
        return 0;
    for (int d = 0; d < 9; d++) {
        time_t a = after;
        struct tm t = *localtime(&a);
        t.tm_mday += d;
        t.tm_hour = h;
        t.tm_min = m;
        t.tm_sec = 0;
        t.tm_isdst = -1;
        time_t k = mktime(&t);
        if (k > after && (!days || days >> t.tm_wday & 1)) return k;
    }
    return 0;
}
