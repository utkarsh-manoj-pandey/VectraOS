// SPDX-License-Identifier: GPL-3.0-or-later
// Languages: what is installed in which version, first steps in every language, and the language pack (the full tools),
// which the system service copies from a start medium to the disk. The light versions belong to the system itself.
#include "edit.h"

// tips: command, what it does, command, ...
static const struct item {
    const char *id, *full, *pkg, *tool, *light, *ltool, *repl, *lrepl, *about, *tips;
} I[] = {
    { "python", "Python", "python3", "python3", "MicroPython", "micropython", "python3", "micropython",
        "Easy to read and useful for nearly everything: small tools, data, web servers.",
        "python3 FILE.py|run a program|pip install NAME|add a package, only for you|python3 -m venv DIR|separate packages for one project" },
    { "c", "GCC", "gcc", "gcc", "Tiny C", "tcc", NULL, NULL,
        "Small, fast and close to the machine. VectraOS itself is written in it.",
        "gcc -o hello hello.c|translate a program|./hello|start it|tcc -run hello.c|translate and start in one step|make|build a project that has a Makefile" },
    { "cpp", "G++", "g++", "g++", "Micro C++", "microcpp", NULL, NULL,
        "C with classes, containers and generic code, for large and fast programs.",
        "g++ -std=c++23 -o hello hello.cpp|translate a program|./hello|start it|microcpp hello.cpp|run a program at once, without a compiler" },
    { "java", "OpenJDK", "openjdk25-jdk", "java", "Micro Java", "microjava", "jshell", NULL,
        "Classes and a large library. The same program runs on every system.",
        "java Main.java|run a program from its source|javac Main.java|translate it to a .class file|jshell|try things out, line by line|microjava Main.java|run it with the light version" },
    { "rust", "Rust", "rust", "rustc", "Micro Rust", "microrust", NULL, NULL,
        "As fast as C, but the compiler proves that memory is used correctly.",
        "cargo new hello|start a project|cargo run|build and start it|cargo add NAME|add a package to the project|rustc hello.rs|translate a single file" },
    { "js", "Node.js", "nodejs", "node", "QuickJS", "qjs", "node", "qjs",
        "The language of web pages, also good for servers and tools.",
        "node FILE.js|run a program|npm init|start a project in this folder|npm install NAME|add a package to the project|npm install -g NAME|add a program, only for you" },
    { "ts", "TypeScript", "typescript", "node", NULL, NULL, "node", NULL,
        "JavaScript with types, which find mistakes before the program runs.",
        "node FILE.ts|run a program|tsc FILE.ts|check the types and make JavaScript|tsc --init|settings for a project" },
    { "go", "Go", "go", "go", NULL, NULL, NULL, NULL,
        "A small language for servers and tools that do many things at once.",
        "go run FILE.go|run a program|go mod init NAME|start a project|go get PATH|add a package to the project|go install PATH@latest|add a program, only for you" },
    { "ruby", "Ruby", "ruby", "ruby", NULL, NULL, "irb", NULL,
        "Made to be pleasant to write. Known from the web framework Rails.",
        "ruby FILE.rb|run a program|gem install NAME|add a package, only for you|irb|try things out, line by line" },
    { "php", "PHP", "php85", "php", NULL, NULL, "php -a", NULL,
        "Pages that are made on the server. A large part of the web runs on it.",
        "php FILE.php|run a program|php -S localhost:8000|serve the pages in this folder" },
    { "lua", "Lua", "lua5.5", "lua", "Lua", "lua", "lua", "lua",
        "Tiny and quick to learn. Many games can be extended with it.",
        "lua FILE.lua|run a program|lua|try things out, line by line" },
    { "perl", "Perl", "perl", "perl", NULL, NULL, NULL, NULL, "Strong at searching and changing text.",
        "perl FILE.pl|run a program|perl -ne 'print if /word/' FILE|show the lines that contain a word" },
    { "sql", "SQLite", "sqlite", "sqlite3", NULL, NULL, "sqlite3", NULL,
        "Questions to a database. SQLite keeps a whole database in one file.",
        "sqlite3 my.db|open or create a database|.tables|show what is in it|.quit|leave" },
    { "shell", "Bash", "bash", "bash", "VectraOS shell", "sh", "bash", "sh",
        "The commands of the terminal, written down in a file.",
        "sh FILE.sh|run a script|chmod +x FILE.sh|make it a program of its own|help|the commands of the shell" },
    { "asm", "GNU assembler", "binutils", "as", NULL, NULL, NULL, NULL,
        "The language of the processor itself, one instruction per line.",
        "gcc -nostdlib -static FILE.s|translate a program|./a.out|start it|objdump -d FILE|show the instructions of a program" },
};

// cur: -1 overview; prog: whose program is shown; with: 0 full, 1 light
static struct {
    char name[40], v[24];
} V[400];

static int nv, cur = -1, prog = -1;
static bool test;
static struct win *win;
static struct scroll ls, rs;
static struct edit code;
static struct term *out;
static int with;

// the language pack; ask: 1 remove
static struct {
    bool known, on;
    char where[12], from[80], text[160];
    double size, there;
    float v;
    int end, ask;
} K;

// ---- what is there ------------------------------------------------------------------------------
static void versions(const char *file) {
    char *t = read_file(file, NULL), *sv;
    for (char *l = t ? strtok_r(t, "\n", &sv) : NULL; l && nv < LEN(V); l = strtok_r(NULL, "\n", &sv))
        if (sscanf(l, "%39s %23s", V[nv].name, V[nv].v) == 2) nv++;
    free(t);
}

static const char *version(const char *name) {
    for (int i = 0; i < nv; i++)
        if (!strcmp(V[i].name, name)) return V[i].v;
    return "";
}

// AURA_LANGS: a list for tests, instead of the programs of this computer
static void look(void) {
    nv = 0;
    versions(sfmt("%s/light", getenv("AURA_SHARE") ? getenv("AURA_SHARE") : "/system/share"));
    versions(test ? getenv("AURA_LANGS") : "/usr/share/vectra/packages");
}

static bool full_ok(const struct item *t) {
    return test
        ? *version(t->pkg)
        : !access(sfmt("/usr/bin/%s", t->tool), X_OK) || !access(sfmt("/usr/lib/jvm/default/bin/%s", t->tool), X_OK);
}

static bool light_ok(const struct item *t) {
    return t->ltool &&
        (!strcmp(t->ltool, "sh") || (test ? *version(t->ltool) != 0 : !access(sfmt("/system/bin/%s", t->ltool), X_OK)));
}

static u64 memory(void) {
    static u64 m;
    if (!m) {
        struct vx_sysstat s;
        if (!vx_sysstat(&s) && s.mem_total) m = s.mem_total;
        else m = 8ull << 30;
        if (test && getenv("AURA_MEM")) m = strtoull(getenv("AURA_MEM"), NULL, 10) << 20;
    }
    return m;
}

static bool small_mem(void) { return memory() <= 4200ull << 20; }
static bool prefer_light(void) { return !strcmp(P.micro, "micro") || (strcmp(P.micro, "full") && small_mem()); }

static void pack_look(void) {
    char a[400] = "", *p = a, *f;
    K.known = true;
    if (vsys(a, sizeof(a), "packs", NULL)) {
        strcpy(K.where, "none");
        return;
    }
    f = strsep(&p, "\n");
    snprintf(K.where, sizeof(K.where), "%s", f);
    f = strsep(&p, "\n");
    K.size = f ? atof(f) : 0;
    f = strsep(&p, "\n");
    snprintf(K.from, sizeof(K.from), "%s", f ? f : "");
    f = strsep(&p, "\n");
    K.there = f ? atof(f) : 0;
}

// ---- the language pack --------------------------------------------------------------------------
static void follow(void) {
    char *t = read_file(test && getenv("AURA_JOB") ? getenv("AURA_JOB") : "/run/disks.log", NULL), *sv;
    if (!t) return;
    for (char *l = strtok_r(t, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
        float v;
        int k = 0;
        if (sscanf(l, "P %f %n", &v, &k) == 1 && k) {
            K.v = v;
            snprintf(K.text, sizeof(K.text), "%s", l + k);
        } else if (!strncmp(l, "DONE", 4)) K.end = 1;
        else if (!strncmp(l, "ERROR ", 6)) {
            K.end = 2;
            snprintf(K.text, sizeof(K.text), "%s", l + 6);
        }
    }
    free(t);
    if (!K.end) return;
    K.on = false;
    play_sound(K.end == 1 ? "complete" : "error");
    if (K.end == 1) {
        vsys(NULL, 0, "remount-packs", NULL);
        look();
        say("The languages are installed.", false);
    } else say(K.text, true);
    K.known = false;
}

static void install_go(void) {
    char a[200] = "";
    if (vsys(a, sizeof(a), "packs-install", NULL)) {
        say(*a ? sfmt("%c%s", toupper((u8)*a), a + 1) : "The languages cannot be installed.", true);
        return;
    }
    K.on = true;
    K.end = 0;
    K.v = 0;
    strcpy(K.text, "Starting");
}

static void remove_go(void) {
    char a[200] = "";
    if (vsys(a, sizeof(a), "packs-remove", NULL))
        say(*a ? sfmt("%c%s", toupper((u8)*a), a + 1) : "The languages cannot be removed.", true);
    else {
        say("The full languages are removed.", false);
        look();
    }
    K.known = false;
}

// ---- pages --------------------------------------------------------------------------------------
static void tile(struct ui *u, const struct item *t, struct rect r) {
    const char *ab = "?";
    const struct lang *L = lang_by_id(t->id);
    color c = code_color(!strcmp(t->id, "asm") ? "x.s" : sfmt("x.%.*s", (int)strcspn(L->exts, " "), L->exts), &ab);
    round_fill(u->c, r, r.w * 0.25f, c);
    text_in(u->c, r, A_CENTER, F_BOLD,
        r.w *
            (strlen(ab) > 3          ? 0.27f
                    : strlen(ab) > 2 ? 0.34f
                                     : 0.42f),
        ab, RGB(0xFFFFFF));
}

static void choose(int i) {
    cur = i;
    rs.y = rs.to = 0;
    if (out) {
        term_close(out);
        out = NULL;
    }
    with = -1;
}

static void side(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    struct rect a = R(r.x + 8, r.y + 8, r.w - 16, 38);
    if (list_row(u, a, "all", cur < 0) & H_CLICK) choose(-1);
    icon(u->c, "package", R(a.x + 9, a.y + 8, 22, 22), cur < 0 ? T.accent : T.dim);
    text_in(u->c, R(a.x + 42, a.y, a.w - 46, a.h), A_LEFT, F_MED, T.fs, "Overview", T.text);
    r.y += 50;
    r.h -= 50;
    struct rect c = scroll_begin(u, r, &ls);
    float y = c.y;
    for (int i = 0; i < LEN(I); i++, y += 34) {
        struct rect k = R(r.x + 8, y, r.w - 16, 32);
        if (list_row(u, k, I[i].id, cur == i) & H_CLICK) choose(i);
        tile(u, &I[i], R(k.x + 8, k.y + 4, 24, 24));
        text_in(u->c, R(k.x + 42, k.y, k.w - 46, k.h), A_LEFT, F_REG, T.fs, lang_by_id(I[i].id)->name,
            full_ok(&I[i]) || light_ok(&I[i]) ? T.text : T.faint);
    }
    scroll_end(u, r, &ls, y - c.y + 8);
    if (ui_key(u, 0, KEY_DOWN) && cur < LEN(I) - 1) choose(cur + 1);
    if (ui_key(u, 0, KEY_UP) && cur >= 0) choose(cur - 1);
}

static float banner(struct ui *u, float x, float y, float w, const char *ic, color c, const char *title,
    const char *txt, const char *yes, bool *go) {
    float bw = yes ? text_w(F_MED, T.fs, yes) + 32 : 0, tw = w - 72 - (yes ? bw + 16 : 0),
          h = 44 + text_wrap(NULL, R(0, 0, tw, 0), 0, F_REG, T.fs - 1, txt, 0);
    struct rect r = R(x, y, w, MAX(h, 64));
    round_fill(u->c, r, T.rad, alpha(c, 0.10f));
    round_line(u->c, r, T.rad, 1, alpha(c, 0.35f));
    icon(u->c, ic, R(r.x + 18, r.y + 18, 26, 26), c);
    text_in(u->c, R(r.x + 58, r.y + 11, tw, 20), A_LEFT, F_MED, T.fs + 0.5f, title, T.text);
    text_wrap(u->c, R(r.x + 58, r.y + 32, tw, 200), 0, F_REG, T.fs - 1, txt, T.dim);
    if (yes && button(u, R(r.x + r.w - bw - 14, r.y + (r.h - 34) / 2, bw, 34), yes, B_PRIMARY)) *go = true;
    return r.h;
}

static void overview(struct ui *u, struct rect r) {
    struct rect c = scroll_begin(u, r, &rs);
    float x = c.x + 28, w = c.w - 56, y = c.y + 22;
    bool go = false;
    text(u->c, F_BOLD, T.fs + 7, x, y, "Programming languages", T.text);
    y += 32;
    y +=
        text_wrap(u->c, R(x, y, w, 60), 0, F_REG, T.fs,
            "The full tools can do everything. The light versions start at once and need almost no memory, so they run on every computer.",
            T.dim) +
        14;
    if (!K.known) pack_look();
    if (K.on) {
        struct rect k = R(x, y, w, 72);
        round_fill(u->c, k, T.rad, T.card);
        text_in(u->c, R(k.x + 18, k.y + 12, k.w - 36, 20), A_LEFT, F_MED, T.fs, K.text, T.text);
        text_in(
            u->c, R(k.x + 18, k.y + 12, k.w - 36, 20), A_RIGHT, F_REG, T.fs, sfmt("%d %%", (int)(K.v * 100)), T.dim);
        progress(u, R(k.x + 18, k.y + 46, k.w - 36, 8), K.v);
        y += 88;
    } else if (!strcmp(K.where, "none") && *K.from)
        y += banner(u, x, y, w, "download", T.accent, "The full languages are not installed yet",
                 sfmt("They are on “%s” and need %s on this computer.", K.from, size_str(K.there)), "Install", &go) +
            16;
    else if (!strcmp(K.where, "none"))
        y +=
            banner(u, x, y, w, "package", T.warn, "The full languages are not installed",
                is_live()
                    ? "This start medium was made without them. The light versions are ready."
                    : "Plug in the USB stick or insert the disc that VectraOS was installed from to add them. The light versions are ready.",
                NULL, NULL) +
            16;
    if (go) admin_do("Installing the languages needs administrator rights.", install_go);
    struct rect m = R(x, y, w, 58);
    round_fill(u->c, m, T.rad, T.card);
    icon(u->c, "memory", R(m.x + 18, m.y + 17, 24, 24), T.accent);
    text_in(u->c, R(m.x + 58, m.y + 10, 300, 20), A_LEFT, F_MED, T.fs, "Forge runs programs with", T.text);
    text_in(u->c, R(m.x + 58, m.y + 30, m.w - 310, 18), A_LEFT, F_REG, T.fs - 1.5f,
        small_mem() ? sfmt("%s of memory: light is the best choice", size_str(memory()))
                    : sfmt("%s of memory: enough for the full tools", size_str(memory())),
        T.dim);
    static int sel;
    sel = !strcmp(P.micro, "micro") ? 1 : !strcmp(P.micro, "full") ? 2 : 0;
    if (segmented(u, R(m.x + m.w - 236, m.y + 13, 222, 32), "Automatic|Light|Full", &sel)) {
        strcpy(P.micro, sel == 1 ? "micro" : sel == 2 ? "full" : "auto");
        prefs_save();
    }
    y += 74;
    float c1 = w * 0.30f, c2 = w * 0.38f;
    text(u->c, F_MED, T.fs - 1.5f, x + 12, y, "Language", T.dim);
    text(u->c, F_MED, T.fs - 1.5f, x + c1, y, "Full", T.dim);
    text(u->c, F_MED, T.fs - 1.5f, x + c1 + c2, y, "Light", T.dim);
    y += 22;
    float h = 36;
    round_fill(u->c, R(x, y, w, h * LEN(I)), T.rad, T.card);
    for (int i = 0; i < LEN(I); i++, y += h) {
        const struct item *t = &I[i];
        struct rect k = R(x, y, w, h);
        int a = ui_hit(u, 700 + i, k);
        if (a & H_HOVER) {
            round_fill(u->c, inset2(k, 4, 2), T.rad_s, T.hover);
            u->cursor = CUR_HAND;
        }
        if (a & H_CLICK) choose(i);
        if (i) fill(u->c, R(k.x + 12, k.y, k.w - 24, 1 / u->c->s), T.line);
        tile(u, t, R(k.x + 12, k.y + 6, 24, 24));
        text_in(u->c, R(k.x + 46, k.y, c1 - 50, h), A_LEFT, F_MED, T.fs, lang_by_id(t->id)->name, T.text);
        bool f = full_ok(t), l = light_ok(t);
        float px = k.x + c1;
        if (f) {
            px += text_in(u->c, R(px, k.y, c2 - 60, h), A_LEFT, F_REG, T.fs, t->full, T.text) + 7;
            text_in(u->c, R(px, k.y, k.x + c1 + c2 - px - 8, h), A_LEFT, F_REG, T.fs - 1, version(t->pkg), T.dim);
        } else text_in(u->c, R(px, k.y, c2 - 8, h), A_LEFT, F_REG, T.fs - 1, "not installed", T.faint);
        px = k.x + c1 + c2;
        if (l) {
            px += text_in(u->c, R(px, k.y, k.x + k.w - px - 60, h), A_LEFT, F_REG, T.fs, t->light, T.text) + 7;
            text_in(u->c, R(px, k.y, k.x + k.w - px - 8, h), A_LEFT, F_REG, T.fs - 1, version(t->ltool), T.dim);
        }
    }
    y += 16;
    text_in(u->c, R(x, y, w, 20), A_LEFT, F_REG, T.fs - 1,
        "Also installed: make, git, patch, npm, pip, cargo, objdump and the other tools that belong to them.",
        full_ok(&I[1]) ? T.dim : alpha(T.dim, 0));
    y += full_ok(&I[1]) ? 30 : 0;
    if (!K.on && !strcmp(K.where, "disk")) {
        struct rect k = R(x, y, w, 58);
        round_fill(u->c, k, T.rad, T.card);
        icon(u->c, "disk", R(k.x + 18, k.y + 17, 24, 24), T.dim);
        text_in(
            u->c, R(k.x + 58, k.y + 10, 300, 20), A_LEFT, F_MED, T.fs, "The full languages are on this disk", T.text);
        text_in(u->c, R(k.x + 58, k.y + 30, 300, 18), A_LEFT, F_REG, T.fs - 1.5f,
            sfmt("They take up %s", size_str(K.size)), T.dim);
        if (button(u, R(k.x + k.w - 104, k.y + 12, 90, 34), "Remove", 0)) K.ask = 1;
        y += 74;
    }
    scroll_end(u, r, &rs, y - c.y + 12);
}

static void run(const struct item *t) {
    const struct lang *L = lang_by_id(t->id);
    char dir[64], name[32], tx[2048], cmd[4096], prog[128];
    snprintf(dir, sizeof(dir), "/tmp/languages-%u", getuid());
    struct stat s;
    if ((mkdir(dir, 0700) && errno != EEXIST) || lstat(dir, &s) || !S_ISDIR(s.st_mode) || s.st_uid != getuid()) {
        say("The program cannot be written to /tmp.", true);
        return;
    }
    lang_hello(L, "hello", name, tx);
    if (write_file(sfmt("%s/%s", dir, name), tx, strlen(tx))) {
        say("The program cannot be written to /tmp.", true);
        return;
    }
    snprintf(prog, sizeof(prog), "%s/hello.out", dir);
    lang_cmd(cmd, sizeof(cmd), with ? L->micro : L->full, name, prog, "");
    if (out) term_close(out);
    setenv("VX_LANG_QUIET", "1", 1);
    out = term_open(dir, cmd);
}

static void variant(struct ui *u, struct rect r, const char *kind, const char *name, const char *ver, const char *about,
    const char *repl, bool ok) {
    round_fill(u->c, r, T.rad, T.card);
    text_in(u->c, R(r.x + 16, r.y + 10, r.w - 32, 16), A_LEFT, F_MED, T.fs - 2, kind, ok ? T.accent : T.faint);
    float w = text_in(u->c, R(r.x + 16, r.y + 28, r.w - 32, 22), A_LEFT, F_BOLD, T.fs + 1, name, ok ? T.text : T.faint);
    if (ok) text_in(u->c, R(r.x + 24 + w, r.y + 28, r.w - 40 - w, 22), A_LEFT, F_REG, T.fs, ver, T.dim);
    text_wrap(u->c, R(r.x + 16, r.y + 53, r.w - 32 - (ok && repl ? 92 : 0), 40), 0, F_REG, T.fs - 1.5f,
        ok ? about : "Not on this computer", T.dim);
    if (ok && repl) {
        struct rect b = R(r.x + r.w - 98, r.y + r.h - 42, 84, 30);
        if (button(u, b, "Prompt", B_SMALL)) launch(sfmt("terminal -e %s", shell_quote(repl)));
        tooltip(u, b, "Try things out, line by line");
    }
}

static void detail(struct ui *u, struct rect r, const struct item *t) {
    const struct lang *L = lang_by_id(t->id);
    bool f = full_ok(t), l = light_ok(t);
    struct rect c = scroll_begin(u, r, &rs);
    float x = c.x + 28, w = c.w - 56, y = c.y + 22;
    tile(u, t, R(x, y, 48, 48));
    text(u->c, F_BOLD, T.fs + 7, x + 64, y + 1, L->name, T.text);
    text_in(u->c, R(x + 64, y + 28, w - 64, 20), A_LEFT, F_REG, T.fs, t->about, T.dim);
    y += 66;
    bool two = t->light && strcmp(t->light, t->full);
    float cw = two ? (w - 12) / 2 : w, ch = 94;
    if (two || f || !t->light)
        variant(u, R(x, y, cw, ch), "Full", t->full, version(t->pkg), "Everything the language can do", t->repl, f);
    else
        variant(u, R(x, y, cw, ch), "Part of the system", t->light, version(t->ltool), "Everything the language can do",
            t->lrepl, l);
    if (two)
        variant(u, R(x + cw + 12, y, cw, ch), "Light", t->light, version(t->ltool),
            "Starts at once, needs almost no memory", t->lrepl, l);
    y += ch + 22;
    if (with < 0) with = l && L->micro && (!f || prefer_light());
    if (with && (!l || !L->micro)) with = 0;
    if (prog != cur) {
        char n[32], tx[2048];
        lang_hello(L, "hello", n, tx);
        ed_free(&code);
        ed_init(&code);
        size_t tl = strlen(tx);
        while (tl && tx[tl - 1] == '\n') tl--;
        ed_set(&code, tx, tl);
        code.lang = L;
        code.ro = true;
        code.nums = false;
        prog = cur;
    }
    text(u->c, F_BOLD, T.fs + 2, x, y + 5, "First program", T.text);
    bool can = with ? l : f;
    float bx = x + w;
    bx -= 126;
    if (button(u, R(bx, y, 126, 32), "g-forge|Write one", 0)) launch(sfmt("editor --new=%s", t->id));
    tooltip(u, R(bx, y, 126, 32), "Opens Forge, the code editor");
    bx -= 86;
    if (button(u, R(bx, y, 78, 32), "play|Run", can && L->full ? B_PRIMARY : B_OFF)) run(t);
    if (f && l && two && L->micro) {
        bx -= 142;
        segmented(u, R(bx, y, 134, 32), "Full|Light", &with);
    }
    y += 44;
    float h = MIN(code.nl * 21 + 24, 320);
    struct rect b = R(x, y, w, h);
    code.size = 13;
    code.plain = true;
    code.sch = NULL;
    round_fill(u->c, b, T.rad, T.card);
    struct box was = clip_to(u->c, inset2(b, 4, 4));
    ed_view(u, inset2(b, 4, 8), &code);
    u->c->clip = was;
    round_line(u->c, b, T.rad, 1, T.line);
    y += h + 12;
    if (out) {
        int ec;
        bool on = term_running(out, &ec);
        struct rect o = R(x, y, w, 118);
        term_view(u, o, out);
        round_line(u->c, o, 4, 1, T.line);
        y += 124;
        text_in(u->c, R(x, y, w, 18), A_LEFT, F_REG, T.fs - 1.5f,
            on ? "Running"
                : ec ? sfmt("Ended with code %d", ec)
                     : "Finished",
            on ? T.dim
                : ec ? T.bad
                     : T.good);
        y += 26;
        if (on) ui_wake(u, 0.1);
    }
    text(u->c, F_BOLD, T.fs + 2, x, y + 8, "In the terminal", T.text);
    y += 38;
    char tips[600];
    snprintf(tips, sizeof(tips), "%s", t->tips);
    int n = 0;
    char *p[16];
    for (char *q = tips; q && n < 16;) p[n++] = strsep(&q, "|");
    round_fill(u->c, R(x, y, w, n / 2 * 36), T.rad, T.card);
    for (int i = 0; i + 1 < n; i += 2, y += 36) {
        struct rect k = R(x, y, w, 36);
        if (i) fill(u->c, R(k.x + 14, k.y, k.w - 28, 1 / u->c->s), T.line);
        float tw = text_in(u->c, R(k.x + 14, k.y, k.w * 0.58f, 36), A_LEFT, F_MONO, T.fs - 1, p[i], T.text);
        text_in(u->c, R(k.x + 14 + MAX(tw + 16, k.w * 0.44f), k.y, k.w - 60 - MAX(tw + 16, k.w * 0.44f), 36), A_LEFT,
            F_REG, T.fs - 0.5f, p[i + 1], T.dim);
        if (icon_button(u, R(k.x + k.w - 36, k.y + 4, 28, 28), "copy", "Copy", 0)) {
            clipboard_set(p[i], strlen(p[i]));
            say("Copied.", false);
        }
    }
    y += 14;
    if (strstr(t->tips, "only for you")) {
        y +=
            text_wrap(u->c, R(x, y, w, 60), 0, F_REG, T.fs - 1,
                "What you add this way goes into the hidden folder .local in your home. Its programs can be started by name.",
                T.dim) +
            10;
    }
    scroll_end(u, r, &rs, y - c.y + 12);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    static double next;
    if (K.on && u->t >= next) {
        next = u->t + 0.25;
        follow();
    }
    if (K.on) ui_wake(u, 0.25);
    struct rect r = header(u, "Languages", NULL);
    side(u, cut_left(&r, 200));
    fill(u->c, cut_left(&r, 1 / u->c->s), T.line);
    if (cur < 0) overview(u, r);
    else detail(u, r, &I[cur]);
    if (K.ask && !elevating) {
        int k = confirm(u, "Remove the full languages?",
            sfmt(
                "This frees %s. The light versions stay, and you can install the full languages again from the start medium.",
                size_str(K.size)),
            "Remove", "Cancel", B_DANGER);
        if (k == 1) {
            K.ask = 0;
            admin_do("Removing the languages needs administrator rights.", remove_go);
        } else if (k == 2) K.ask = 0;
    }
    admin_frame(u);
    say_frame(u);
}

static void plugged(int fd, void *a) {
    (void)a;
    struct vx_hotplug h;
    read(fd, &h, sizeof(h));
    if (!K.on && strcmp(K.where, "disk")) {
        K.known = false;
        look();
    }
    win_redraw(win);
}

int app_languages(int argc, char **argv) {
    prefs_load();
    test = getenv("AURA_LANGS") != NULL;
    app_connect("languages");
    look();
    if (argc > 1)
        for (int i = 0; i < LEN(I); i++)
            if (!strcmp(argv[1], I[i].id)) cur = i;
    with = -1;
    ed_init(&code);
    win = win_open("Languages", "languages", 880, 620, 0, frame, NULL);
    int h = open("/dev/hotplug", O_RDONLY | O_CLOEXEC);
    if (h >= 0) app_watch(h, plugged, NULL);
    int r = app_run();
    if (out) term_close(out);
    return r;
}
