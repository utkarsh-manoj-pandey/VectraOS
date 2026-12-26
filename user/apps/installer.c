// SPDX-License-Identifier: GPL-3.0-or-later
// The graphical installer. It only asks questions: vsysd starts vinstall, which writes to the disk, and this program
// shows its progress.
#include "apps.h"
#include "proto.h"

enum { HELLO, REGION, DISK, CRYPT, YOU, LOOK, CHECK, COPY, DONE };

static const struct {
    const char *icon, *name;
} STEP[] = { { "smile", "Welcome" }, { "keyboard", "Keyboard and region" }, { "disk", "Disk" },
    { "lock", "Encryption" }, { "user", "Your account" }, { "wallpaper", "Look" }, { "list", "Summary" },
    { "download", "Installation" } };
static struct win *win;
static int page, enc, showpw, autologin, langs = 1, zone, look, keep;
static bool sure, host_own, user_own;
static char pick[32], pass1[128], pass2[128], full[64], login[32], pw1[128], pw2[128], host[48], trykeys[80], zq[48],
    old_pass[128];
static struct vx_blkinfo B[128];
static int nb;
static struct scroll s_keys, s_zone, s_disk, s_look;
static u64 lang_size;
static char error[400], doing[160];
static float done_at;
static double started, tip_t;

// ---- what the computer has ----------------------------------------------------------------------
static struct vx_blkinfo *disk(const char *name) {
    for (int i = 0; i < nb; i++)
        if (!B[i].is_part && !strcmp(B[i].name, name)) return &B[i];
    return NULL;
}

static bool usable(const struct vx_blkinfo *d) {
    return !d->is_part && d->sectors && strncmp(d->name, "loop", 4) && strncmp(d->name, "cd", 2) &&
        strncmp(d->name, "sr", 2) && strcmp(d->name, "system") && !*d->parent && strcmp(d->name, "cryptroot") &&
        strcmp(d->name, "newroot");
}

static const char *why_not(const struct vx_blkinfo *d) {  // NULL when VectraOS can be installed on this disk
    for (int i = 0; i < nb; i++)
        if ((!strcmp(B[i].name, d->name) || !strcmp(B[i].parent, d->name)) && *B[i].mountpoint &&
            strncmp(B[i].mountpoint, "/run/media/", 11))
            return !strcmp(B[i].mountpoint, "/run/medium") ? "VectraOS was started from this disk"
                                                           : "This disk is in use";
    if (d->readonly) return "Write-protected";
    if (vx_bytes(d) < 1800ull << 20) return "Too small, 2 GB are needed (4 GB are better)";
    return NULL;
}

static bool is_root(const struct vx_blkinfo *b) { return b->is_part && !memcmp(b->type_guid, "VectraOS root 1", 16); }

static const struct vx_blkinfo *old_root(const char *d) {
    for (int i = 0; i < nb; i++)
        if (is_root(&B[i]) && !strcmp(B[i].parent, d)) return &B[i];
    return NULL;
}

static const char *content(const struct vx_blkinfo *p) {
    static const u8 ms[4] = { 0xA2, 0xA0, 0xD0, 0xEB }, esp[4] = { 0x28, 0x73, 0x2A, 0xC1 },
                    res[4] = { 0x16, 0xE3, 0xC9, 0xE3 };
    if (is_root(p)) return "VectraOS";
    if (!memcmp(p->type_guid, esp, 4)) return "Start";
    if (!memcmp(p->type_guid, res, 4)) return "Reserved";
    if (!strcmp(p->fstype, "ntfs") || (!*p->fstype && !memcmp(p->type_guid, ms, 4))) return "Windows";
    if (!strcmp(p->fstype, "ext")) return "Linux";
    if (!strcmp(p->fstype, "vfat") || !strcmp(p->fstype, "exfat")) return "Files";
    if (*p->fstype) return p->fstype;
    return *p->label ? p->label : "Data";
}

static void look_around(void) {
    nb = vx_blklist(B, LEN(B));
    nb = MAX(nb, 0);
    lang_size = 0;
    struct stat s;
    char b[8192] = "";
    if (!stat("/packs/langs.img", &s)) lang_size = s.st_size;
    int f = lang_size ? -1 : open("/proc/mounts", O_RDONLY | O_CLOEXEC);
    if (f >= 0) {
        ssize_t n = read(f, b, sizeof(b) - 1);
        b[MAX(n, 0)] = 0;
        close(f);
    }
    char *sv;
    for (char *l = strtok_r(b, "\n", &sv); l && !lang_size; l = strtok_r(NULL, "\n", &sv)) {
        char at[160], p[200];
        if (sscanf(l, "%*s %159s", at) == 1) {
            snprintf(p, sizeof(p), "%s/packs/langs.img", at);
            if (!stat(p, &s)) lang_size = s.st_size;
        }
    }
    if (*pick && (!disk(pick) || why_not(disk(pick)))) *pick = 0;
    if (!*pick) {
        int n = 0, k = 0;
        for (int i = 0; i < nb; i++)
            if (usable(&B[i]) && !why_not(&B[i])) {
                n++;
                k = i;
            }
        if (n == 1) {
            snprintf(pick, sizeof(pick), "%s", B[k].name);
            keep = old_root(pick) != NULL;
        }
    }
    if (!old_root(pick)) keep = 0;
}

static float strength(const char *p) {  // 0..1, from the number of guesses a program would need
    int n = strlen(p), lower = 0, upper = 0, digit = 0, other = 0, dull = 0;
    for (int i = 0; i < n; i++) {
        u8 c = p[i];
        if (islower(c)) lower = 26;
        else if (isupper(c)) upper = 26;
        else if (isdigit(c)) digit = 10;
        else other = 33;
        if (i && (p[i] == p[i - 1] || p[i] == p[i - 1] + 1 || p[i] == p[i - 1] - 1)) dull++;
    }
    static const char *const known[] = { "password", "passwort", "qwerty", "123456", "vectra", "letmein", "secret",
        "admin", "welcome", "iloveyou" };
    for (int i = 0; i < LEN(known); i++)
        if (strcasestr(p, known[i])) dull += strlen(known[i]) - 1;
    float bits = MAX(n - dull, 0) * log2f(MAX(lower + upper + digit + other, 1));
    return clampf(bits / 90, 0, 1);
}

// ---- parts of a page ----------------------------------------------------------------------------
static void head(struct ui *u, struct rect *r, const char *title, const char *about) {
    text_in(u->c, cut_top(r, 34), A_LEFT, F_BOLD, 22, title, T.text);
    float h = text_wrap(u->c, R(r->x, r->y, MIN(r->w, 620), 80), A_LEFT, F_REG, T.fs, about, T.dim);
    cut_top(r, h + 14);
}

static void row(struct ui *u, struct rect *g, const char *ic, const char *name, const char *value, color col) {
    struct rect r = cut_top(g, 38);
    icon(u->c, ic, R(r.x, r.y + 10, 18, 18), T.accent);
    text_in(u->c, R(r.x + 32, r.y, 150, 38), A_LEFT, F_REG, T.fs, name, T.dim);
    text_in(u->c, R(r.x + 186, r.y, r.w - 186, 38), A_LEFT, F_MED, T.fs, value, col);
    if (g->h > 4) fill(u->c, R(r.x, r.y + 38 - 1 / u->c->s, r.w, 1 / u->c->s), T.line);
}

static struct rect field(struct ui *u, struct rect *r, const char *name) {
    struct rect q = cut_top(r, 36);
    cut_top(r, 9);
    text_in(u->c, R(q.x, q.y, 150, 36), A_LEFT, F_MED, T.fs, name, T.text);
    return R(q.x + 158, q.y, MIN(q.w - 158, 330), 36);
}

static void meter(struct ui *u, struct rect r, const char *p) {
    float s = strength(p);
    color c = s < 0.3f ? T.bad : s < 0.55f ? T.warn : T.good;
    for (int i = 0; i < 4; i++)
        round_fill(u->c, R(r.x + i * 46, r.y + 8, 42, 5), 2.5f, *p && s > i * 0.25f - (i ? 0 : 1) ? c : T.field);
    if (*p)
        text_in(u->c, R(r.x + 192, r.y, 160, 21), A_LEFT, F_MED, T.fs - 1.5f,
            s < 0.3f        ? "Easy to guess"
                : s < 0.55f ? "Acceptable"
                : s < 0.8f  ? "Good"
                            : "Very good",
            c);
}

// Enter continues, wherever the cursor is
static bool entered;

static int tb(struct ui *u, struct rect r, char *b, int n, const char *hint, int flags) {
    int k = textbox(u, r, b, n, hint, flags);
    if (k == 2) entered = true;
    return k;
}

static void p_hello(struct ui *u, struct rect r) {
    logo(u->c, R(r.x + r.w / 2 - 44, r.y + 6, 88, 88), T.accent, mix(T.accent, RGB(0xFF5C9A), 0.6f));
    text_in(u->c, R(r.x, r.y + 106, r.w, 36), A_CENTER, F_BOLD, 26,
        is_live() ? "Install VectraOS" : "Put VectraOS on another disk", T.text);
    text_wrap(u->c, R(r.x + r.w / 2 - 250, r.y + 146, 500, 60), A_CENTER, F_REG, T.fs + 0.5f,
        "A few questions, then about a minute of copying. Nothing is changed before you confirm the summary, and you can keep working meanwhile.",
        T.dim);
    struct vx_sysstat s = { 0 };
    vx_sysstat(&s);
    u64 big = 0;
    int n = 0;
    for (int i = 0; i < nb; i++)
        if (usable(&B[i]) && !why_not(&B[i])) {
            n++;
            big = MAX(big, vx_bytes(&B[i]));
        }
    bool m = lang_size > 0;
    float w = (r.w - 24) / 3, y = r.y + 222;
    char mem[40];
    snprintf(mem, sizeof(mem), "%s", size_str((double)s.mem_total));
    const struct {
        const char *ic, *t, *a;
        bool ok;
    } F[3] = { { "memory", "Memory",
                   sfmt("%s, %s", mem, s.mem_total > 500ull << 20 ? "plenty for VectraOS" : "a little tight"), true },
        { "disk", n == 1 ? "1 disk" : sfmt("%d disks", n),
            n ? sfmt("Up to %s of space", size_str((double)big)) : "Connect a disk or USB stick with at least 2 GB",
            n > 0 },
        { "code", "Languages",
            m ? sfmt("The full pack is here (%s)", size_str((double)lang_size))
              : "Only the small languages are on this medium",
            m } };
    for (int i = 0; i < 3; i++) {
        struct rect c = R(r.x + i * (w + 12), y, w, 118);
        card(u, c);
        icon(u->c, F[i].ic, R(c.x + 16, c.y + 16, 24, 24), F[i].ok ? T.accent : T.warn);
        icon(
            u->c, F[i].ok ? "check-circle" : "warning", R(c.x + c.w - 34, c.y + 16, 18, 18), F[i].ok ? T.good : T.warn);
        text_in(u->c, R(c.x + 16, c.y + 48, c.w - 32, 22), A_LEFT, F_BOLD, T.fs + 1, F[i].t, T.text);
        text_wrap(u->c, R(c.x + 16, c.y + 72, c.w - 32, 40), A_LEFT, F_REG, T.fs - 1, F[i].a, T.dim);
    }
}

static void p_region(struct ui *u, struct rect r) {
    head(u, &r, "Keyboard and region", "The keyboard changes at once. Try it before you type a password.");
    struct rect l = cut_left(&r, r.w * 0.46f);
    cut_left(&r, 16);
    struct rect t = cut_bottom(&l, 36);
    cut_bottom(&l, 8);
    tb(u, t, trykeys, sizeof(trykeys), "Try the keys here: z y @ # ä ñ", 0);
    struct rect c = scroll_begin(u, l, &s_keys);
    int n = keymap_count();
    for (int i = 0; i < n; i++) {
        struct rect w = R(c.x, c.y + i * 36, c.w - 14, 34);
        if (w.y > l.y + l.h || w.y + 36 < l.y) continue;
        bool on = !strcmp(P.keymap, keymap_id(i));
        if (list_row(u, w, keymap_id(i), on) & H_CLICK) {
            snprintf(P.keymap, sizeof(P.keymap), "%s", keymap_id(i));
            snprintf(P.keymaps, sizeof(P.keymaps), "%s", keymap_id(i));
            prefs_save();
        }
        icon(u->c, on ? "check" : "keyboard", R(w.x + 10, w.y + 9, 16, 16), on ? T.accent : T.dim);
        text_in(u->c, R(w.x + 36, w.y, w.w - 40, 34), A_LEFT, F_MED, T.fs, keymap_name(i), T.text);
    }
    scroll_end(u, l, &s_keys, n * 36);
    int z = zone_list(u, r, &s_zone, zq, sizeof(zq), zones[zone].city);
    if (z >= 0) zone = z;
}

static void p_disk(struct ui *u, struct rect r) {
    head(u, &r, "Where should VectraOS live?",
        "It takes over the whole disk. To keep another system, choose a second disk or a USB stick; the start menu of the computer then switches between them.");
    struct rect foot = { 0 };
    if (*pick && old_root(pick)) {
        foot = cut_bottom(&r, 76);
        cut_bottom(&r, 10);
    }
    struct rect c = scroll_begin(u, r, &s_disk);
    float y = c.y;
    int n = 0;
    for (int i = 0; i < nb; i++) {
        const struct vx_blkinfo *d = &B[i];
        if (!usable(d)) continue;
        const char *no = why_not(d);
        bool on = !strcmp(pick, d->name);
        struct rect k = R(c.x, y, c.w - 14, 96);
        y += 106;
        n++;
        int h = ui_hit(u, ui_id(u, d->name, 1, 1), k);
        card(u, k);
        if (h & H_HOVER && !no) {
            round_fill(u->c, k, T.rad, T.hover);
            u->cursor = CUR_HAND;
        }
        if (on) round_line(u->c, k, T.rad, 2, T.accent);
        if (h & H_CLICK && !no) {
            snprintf(pick, sizeof(pick), "%s", d->name);
            keep = old_root(pick) != NULL;
        }
        icon(u->c, d->removable ? "usb" : "disk", R(k.x + 18, k.y + 18, 28, 28), no ? T.faint : T.accent);
        text_in(u->c, R(k.x + 62, k.y + 11, k.w - 220, 22), A_LEFT, F_BOLD, T.fs + 0.5f, *d->model ? d->model : d->name,
            no ? T.faint : T.text);
        text_in(u->c, R(k.x + k.w - 150, k.y + 11, 134, 22), A_RIGHT, F_BOLD, T.fs + 0.5f,
            size_str((double)vx_bytes(d)), no ? T.faint : T.text);
        if (no) {
            icon(u->c, "warning", R(k.x + 62, k.y + 35, 14, 14), T.warn);
            text_in(u->c, R(k.x + 82, k.y + 32, k.w - 100, 20), A_LEFT, F_REG, T.fs - 1, no, T.warn);
        } else
            text_in(u->c, R(k.x + 62, k.y + 32, k.w - 80, 20), A_LEFT, F_REG, T.fs - 1,
                sfmt("%s, /dev/%s", d->removable ? "Removable" : "Built in", d->name), T.dim);
        struct rect bar = R(k.x + 62, k.y + 60, k.w - 78, 20);
        round_fill(u->c, bar, 5, T.field);
        u64 total = MAX(d->sectors, 1);
        struct box old = clip_to(u->c, bar);
        int parts = 0;
        for (int j = 0; j < nb; j++)
            if (B[j].is_part && !strcmp(B[j].parent, d->name)) {
                struct rect q =
                    R(bar.x + bar.w * B[j].start_lba / total, bar.y, MAX(bar.w * B[j].sectors / total, 3), 20);
                const char *w = content(&B[j]);
                color col = !strcmp(w, "VectraOS") ? T.accent
                    : !strcmp(w, "Windows")        ? RGB(0x2F88FF)
                    : !strcmp(w, "Linux")          ? RGB(0xF59E0B)
                                                   : RGB(0x64748B);
                fill(u->c, R(q.x, q.y, q.w - 1.5f, q.h), alpha(col, no ? 0.35f : 0.85f));
                if (q.w > text_w(F_MED, 11, w) + 10)
                    text_in(u->c, inset2(q, 6, 0), A_LEFT, F_MED, 11, w, RGB(0xFFFFFF));
                parts++;
            }
        if (!parts)
            text_in(u->c, inset2(bar, 8, 0), A_LEFT, F_MED, 11,
                *d->fstype ? sfmt("%s, no partitions", d->fstype) : "Empty", T.dim);
        u->c->clip = old;
    }
    scroll_end(u, r, &s_disk, y - c.y);
    if (!n) empty_state(u, r, "disk", "No disk found", "Connect a disk or a USB stick; it appears here by itself.");
    if (foot.h) {
        card(u, foot);
        struct rect f = inset2(foot, 16, 10);
        text_in(u->c, cut_top(&f, 22), A_LEFT, F_BOLD, T.fs, "VectraOS is already on this disk", T.text);
        struct rect l = R(f.x, f.y + 2, f.w, 28);
        static const char *const id[2] = { "k", "e" };
        (void)id;
        struct rect a = cut_left(&l, l.w * 0.56f);
        radio(u, a, "Update it, keep accounts and files", &keep, 1);
        radio(u, l, "Erase everything", &keep, 0);
    }
}

static void p_crypt(struct ui *u, struct rect r) {
    head(u, &r, "Encrypt this disk?",
        "Everything you save is scrambled with AES-256. If the computer or the stick is lost, nobody can read it.");
    struct rect c = cut_top(&r, 62);
    card(u, c);
    icon(u->c, enc ? "lock" : "unlock", R(c.x + 18, c.y + 19, 24, 24), T.accent);
    text_in(u->c, R(c.x + 58, c.y + 11, c.w - 130, 20), A_LEFT, F_BOLD, T.fs, "Encrypt the disk", T.text);
    text_in(u->c, R(c.x + 58, c.y + 31, c.w - 130, 20), A_LEFT, F_REG, T.fs - 1,
        "The passphrase is asked every time the computer starts", T.dim);
    toggle(u, R(c.x + c.w - 62, c.y + 18, 46, 26), &enc);
    cut_top(&r, 18);
    if (!enc) return;
    int f = showpw ? 0 : E_PASSWORD;
    tb(u, field(u, &r, "Passphrase"), pass1, sizeof(pass1), "Four words are better than one", f | E_FOCUS);
    struct rect m = cut_top(&r, 24);
    meter(u, R(m.x + 158, m.y - 6, 340, 21), pass1);
    tb(u, field(u, &r, "Again"), pass2, sizeof(pass2), "", f);
    struct rect s = cut_top(&r, 32);
    checkbox(u, R(s.x + 158, s.y, 240, 28), "Show the passphrase", &showpw);
    cut_top(&r, 10);
    struct rect w = cut_top(&r, 62);
    round_fill(u->c, w, T.rad, alpha(T.warn, 0.13f));
    icon(u->c, "key", R(w.x + 16, w.y + 20, 22, 22), T.warn);
    text_wrap(u->c, R(w.x + 54, w.y + 12, w.w - 70, 44), A_LEFT, F_REG, T.fs,
        "Write it down and keep it safe. There is no way around a forgotten passphrase: the files would be lost, for you too.",
        T.text);
}

static void p_you(struct ui *u, struct rect r) {
    head(u, &r, "Who are you?", "This account may change the system. More people can be added in Settings later.");
    if (tb(u, field(u, &r, "Your name"), full, sizeof(full), "Ada Lovelace", E_FOCUS) == 1) {
        for (char *p = full; *p; p++)
            if (*p == ':' || (u8)*p < 32) memmove(p, p + 1, strlen(p));
    }
    if (!user_own) {
        int n = 0;
        for (const char *p = full; *p && *p != ' ' && n < 24; p++)
            if (isalnum((u8)*p) && (n || isalpha((u8)*p))) login[n++] = tolower((u8)*p);
        login[n] = 0;
    }
    if (!host_own) snprintf(host, sizeof(host), *login ? "%s-pc" : "vectra", login);
    if (tb(u, field(u, &r, "Login name"), login, sizeof(login), "ada", 0) == 1) {
        user_own = *login;
        int n = 0;
        for (char *p = login; *p; p++) {
            char c = tolower((u8)*p);
            if (islower((u8)c) || (n && (isdigit((u8)c) || c == '-' || c == '_'))) login[n++] = c;
        }
        login[n] = 0;
    }
    int f = showpw ? 0 : E_PASSWORD;
    tb(u, field(u, &r, "Password"), pw1, sizeof(pw1), "", f);
    struct rect m = cut_top(&r, 24);
    meter(u, R(m.x + 158, m.y - 6, 340, 21), pw1);
    tb(u, field(u, &r, "Again"), pw2, sizeof(pw2), "", f);
    if (tb(u, field(u, &r, "Computer name"), host, sizeof(host), "vectra", 0) == 1) {
        host_own = *host;
        int n = 0;
        for (char *p = host; *p; p++)
            if (isalnum((u8)*p) || (n && *p == '-')) host[n++] = *p;
        host[n] = 0;
    }
    struct rect s = cut_top(&r, 32);
    checkbox(u, R(s.x + 158, s.y, 200, 28), "Show the password", &showpw);
    s = cut_top(&r, 32);
    checkbox(u, R(s.x + 158, s.y, 330, 28),
        enc ? "Log in by itself after the passphrase" : "Log in by itself, without the password", &autologin);
}

static void p_look(struct ui *u, struct rect r) {
    head(u, &r, "How should it look?", "Choose a starting point. Every part can be changed later in Settings.");
    struct rect c = scroll_begin(u, r, &s_look);
    int cols = MAX(2, (int)(c.w / 190));
    float w = (c.w - 14 + 12) / cols - 12, h = w * 0.6f + 40;
    for (int i = 0; i < nglobal_themes; i++) {
        const struct global_theme *g = &global_themes[i];
        struct rect k = R(c.x + i % cols * (w + 12), c.y + i / cols * (h + 12) + 2, w, h);
        if (k.y > r.y + r.h || k.y + h < r.y) continue;
        int s = ui_hit(u, ptr_id(u, g), k);
        card(u, k);
        if (s & H_HOVER) {
            round_fill(u->c, k, T.rad, T.hover);
            u->cursor = CUR_HAND;
        }
        theme_preview(u, R(k.x + 6, k.y + 6, k.w - 12, h - 42), g);
        if (i == look) {
            round_line(u->c, k, T.rad, 2, T.accent);
            icon(u->c, "check-circle", R(k.x + k.w - 28, k.y + h - 27, 17, 17), T.accent);
        }
        text_in(u->c, R(k.x + 12, k.y + h - 32, k.w - 44, 26), A_LEFT, F_MED, T.fs, g->name, T.text);
        if (s & H_CLICK && look != i) {
            look = i;
            apply_global_theme(g);
            prefs_save();
        }
    }
    scroll_end(u, r, &s_look, (nglobal_themes + cols - 1) / cols * (h + 12));
}

static bool asks_old(void) {
    const struct vx_blkinfo *o = old_root(pick);
    return keep && lang_size && langs && o && !strcmp(o->fstype, "veccrypt");
}

static void p_check(struct ui *u, struct rect r) {
    const struct vx_blkinfo *d = disk(pick);
    head(u, &r, keep ? "Ready to update" : "Ready to install",
        keep ? "The system files are replaced. Accounts, files and settings stay as they are."
             : "Please read this once more. After the next step there is no way back.");
    if (!d) return;
    char dn[120];
    snprintf(dn, sizeof(dn), "%s, %s", *d->model ? d->model : d->name, size_str((double)vx_bytes(d)));
    int n = keep ? 2 : 7;
    struct rect c = cut_top(&r, n * 38 + 12), g = inset2(c, 18, 6);
    card(u, c);
    row(u, &g, d->removable ? "usb" : "disk", "Disk", dn, T.text);
    if (!keep) {
        row(u, &g, enc ? "lock" : "unlock", "Encryption", enc ? "Yes, with a passphrase" : "No", enc ? T.good : T.text);
        row(u, &g, "user", "Account", sfmt("%s (%s)%s", full, login, autologin ? ", logs in by itself" : ""), T.text);
        row(u, &g, "display", "Computer name", host, T.text);
        int k = 0;
        while (k < keymap_count() - 1 && strcmp(keymap_id(k), P.keymap)) k++;
        row(u, &g, "globe", "Region", sfmt("%s, keyboard %s", zones[zone].city, keymap_name(k)), T.text);
        row(u, &g, "wallpaper", "Look", global_themes[look].name, T.text);
    }
    struct rect q = cut_top(&g, 38);
    icon(u->c, "code", R(q.x, q.y + 10, 18, 18), T.accent);
    text_in(u->c, R(q.x + 32, q.y, 150, 38), A_LEFT, F_REG, T.fs, "Languages", T.dim);
    if (lang_size)
        checkbox(u, R(q.x + 186, q.y + 5, q.w - 186, 28),
            sfmt("The full pack: C, C++, Rust, Go, Java, Python… (%s)", size_str((double)lang_size)), &langs);
    else
        text_in(u->c, R(q.x + 186, q.y, q.w - 186, 38), A_LEFT, F_MED, T.fs,
            "The small ones; the full pack is not on this medium", T.text);
    cut_top(&r, 14);
    if (asks_old()) {
        tb(u, field(u, &r, "Passphrase"), old_pass, sizeof(old_pass), "Of the encrypted disk", E_PASSWORD | E_FOCUS);
        cut_top(&r, 6);
    }
    if (!keep) {
        char what[200] = "";
        for (int i = 0, k = 0; i < nb && k < 5; i++)
            if (B[i].is_part && !strcmp(B[i].parent, pick)) {
                const char *t = content(&B[i]);
                if (strcmp(t, "Start") && strcmp(t, "Reserved") && !strstr(what, t)) {
                    snprintf(what + strlen(what), sizeof(what) - strlen(what), "%s%s", *what ? ", " : "", t);
                    k++;
                }
            }
        struct rect w = cut_top(&r, 58);
        round_fill(u->c, w, T.rad, alpha(T.bad, 0.13f));
        icon(u->c, "warning", R(w.x + 16, w.y + 18, 22, 22), T.bad);
        text_wrap(u->c, R(w.x + 54, w.y + (*what ? 10 : 19), w.w - 70, 42), A_LEFT, F_MED, T.fs,
            *what ? sfmt("Everything on “%s” will be erased, also what is there now: %s.", d->model, what)
                  : sfmt("Everything on “%s” will be erased.", d->model),
            T.text);
    }
}

// ---- the installation ---------------------------------------------------------------------------
static void begin(void) {
    static char c[7600], e[300];
    int n = snprintf(c, sizeof(c),
        "disk=%s\nupdate=%d\nlangs=%d\npass=%s\nuser=%s\nfull=%s\npassword=%s\nhost=%s\ntz=%s\nautologin=%d\nsplash=aurora\n",
        pick, keep, langs && lang_size,
        keep      ? old_pass
            : enc ? pass1
                  : "",
        login, full, pw1, host, zones[zone].tz, autologin);
    if (!keep) {
        static char t[4096];
        struct prefs old = P;
        P.welcome = 1;
        prefs_text(t, sizeof(t));
        P = old;
        char *s;
        for (char *l = strtok_r(t, "\n", &s); l && n < (int)sizeof(c) - 300; l = strtok_r(NULL, "\n", &s))
            n += snprintf(c + n, sizeof(c) - n, "set=%s\n", l);
    }
    int r = vsys(e, sizeof(e), "install", c, NULL);
    explicit_bzero(c, sizeof(c));
    *error = 0;
    done_at = 0;
    strcpy(doing, "Starting");
    started = now_s();
    if (r) { snprintf(error, sizeof(error), "%s", *e ? e : "The installation could not be started."); }
    page = COPY;
    all_dirty();
}

static void follow(void) {  // reads what vinstall has reported so far
    size_t n;
    char *t = read_file("/run/install.log", &n), *s;
    if (!t) return;
    for (char *l = strtok_r(t, "\n", &s); l; l = strtok_r(NULL, "\n", &s)) {
        float v;
        int k = 0;
        if (!strncmp(l, "ERROR ", 6)) snprintf(error, sizeof(error), "%s", l + 6);
        else if (!strcmp(l, "DONE")) {
            page = DONE;
            explicit_bzero(pass1, sizeof(pass1));
            explicit_bzero(pass2, sizeof(pass2));
            explicit_bzero(pw1, sizeof(pw1));
            explicit_bzero(pw2, sizeof(pw2));
            explicit_bzero(old_pass, sizeof(old_pass));
            play_sound("complete");
        } else if (sscanf(l, "P %f %n", &v, &k) == 1 && k) {
            done_at = v;
            snprintf(doing, sizeof(doing), "%s", l + k);
        }
    }
    free(t);
}

static void p_copy(struct ui *u, struct rect r) {
    if (*error) {
        empty_state(u, R(r.x, r.y, r.w, r.h - 60), "warning", "The installation stopped", error);
        return;
    }
    follow();
    ui_wake(u, 0.12);
    static const char *const TIP[][3] = {
        { "shield", "Nothing is sent home",
            "No telemetry, no account, no advertising. What you do on this computer stays on it." },
        { "search", "Press the Super key",
            "Type the first letters of an app, a file or a setting, or a sum such as 12 × 7.5, and press Enter." },
        { "memory", "Light on memory",
            "The whole system needs about 30 MB of memory after the start. The rest belongs to your programs." },
        { "wallpaper", "Make it yours",
            "Themes, wallpapers, icons, panel, window buttons, pointers, sounds: Settings changes all of them at any time." },
        { "code", "Ready to program",
            "Forge runs code with one key, with the full languages or with the small ones that work on any computer." },
        { "columns", "Windows side by side",
            "Drag a window to the edge of the screen, or press Super and an arrow key." }
    };
    if (!tip_t) tip_t = u->t;
    int k = (int)((u->t - tip_t) / 7) % LEN(TIP);
    float a = clampf(fmodf(u->t - tip_t, 7) * 3, 0, 1);
    float y = r.y + r.h * 0.16f;
    disc(u->c, r.x + r.w / 2, y + 44, 44, alpha(T.accent, 0.16f * a));
    icon(u->c, TIP[k][0], R(r.x + r.w / 2 - 20, y + 24, 40, 40), alpha(T.accent, a));
    text_in(u->c, R(r.x, y + 104, r.w, 32), A_CENTER, F_BOLD, 20, TIP[k][1], alpha(T.text, a));
    text_wrap(u->c, R(r.x + r.w / 2 - 210, y + 140, 420, 60), A_CENTER, F_REG, T.fs + 0.5f, TIP[k][2], alpha(T.dim, a));
    float v = ui_anim(u, 4711, done_at, 6);
    struct rect b = R(r.x + 20, r.y + r.h - 64, r.w - 40, 8);
    progress(u, b, v);
    text_in(u->c, R(b.x, b.y + 16, b.w - 70, 22), A_LEFT, F_MED, T.fs, doing, T.text);
    text_in(u->c, R(b.x + b.w - 60, b.y + 16, 60, 22), A_RIGHT, F_MED, T.fs, sfmt("%.0f %%", v * 100), T.dim);
}

static void p_done(struct ui *u, struct rect r) {
    float y = r.y + r.h * 0.14f, a = ui_anim(u, 4712, 1, 4);
    disc(u->c, r.x + r.w / 2, y + 48, 48 * a, T.good);
    if (a > 0.5f) icon(u->c, "check", R(r.x + r.w / 2 - 26, y + 22, 52, 52), RGB(0xFFFFFF));
    text_in(u->c, R(r.x, y + 118, r.w, 36), A_CENTER, F_BOLD, 24,
        keep ? "VectraOS is up to date" : "VectraOS is installed", T.text);
    text_wrap(u->c, R(r.x + r.w / 2 - 230, y + 160, 460, 70), A_CENTER, F_REG, T.fs + 0.5f,
        "Restart the computer and remove the installation medium as soon as the screen turns dark.", T.dim);
}

static bool may_close(void *d) {
    (void)d;
    if (page == COPY && !*error) {
        say("Please wait until everything is copied.", true);
        return false;
    }
    return true;
}

// ---- the window ---------------------------------------------------------------------------------
static const char *missing(void) {  // what keeps the page from being left; NULL when complete
    switch (page) {
    case DISK: return !*pick ? "Choose a disk" : NULL;
    case CRYPT:
        return !enc                ? NULL
            : strlen(pass1) < 8    ? "At least 8 characters"
            : strcmp(pass1, pass2) ? (*pass2 ? "The two passphrases are different" : "Type the passphrase twice")
                                   : NULL;
    case YOU:
        return !*full                                          ? "Type your name"
            : !*login                                          ? "Type a login name"
            : !strcmp(login, "root") || !strcmp(login, "live") ? "This login name is reserved"
            : strlen(pw1) < 4                                  ? "The password needs at least 4 characters"
            : strcmp(pw1, pw2) ? (*pw2 ? "The two passwords are different" : "Type the password twice")
            : !*host           ? "Type a name for the computer"
                               : NULL;
    case CHECK: return asks_old() && !*old_pass ? "Type the passphrase of the disk" : NULL;
    }
    return NULL;
}

static int next_page(int p, int dir) {
    p += dir;
    while (keep && (p == CRYPT || p == YOU || p == LOOK)) p += dir;
    return CLAMP(p, HELLO, CHECK);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    static double looked;
    if (page < COPY && u->t - looked > 1) {
        looked = u->t;
        look_around();
    }
    if (page < COPY) ui_wake(u, 1);
    struct rect bar, r = header_bar(u, 42, &bar), side = R(0, 0, 216, u->h);
    (void)r;
    fill(u->c, side, T.side);
    fill(u->c, R(216, 0, 1 / u->c->s, u->h), T.line);
    float y = u->inset_l > 0 ? 44 : 18;
    logo(u->c, R(22, y + 2, 30, 30), T.accent, mix(T.accent, RGB(0xFF5C9A), 0.6f));
    text_in(u->c, R(62, y, 150, 20), A_LEFT, F_BOLD, T.fs + 2, "VectraOS", T.text);
    text_in(u->c, R(62, y + 18, 150, 16), A_LEFT, F_REG, T.fs - 2, "Installation", T.dim);
    y += 62;
    for (int i = 0; i < LEN(STEP); i++) {
        if (keep && i >= CRYPT && i <= LOOK) continue;
        bool on = MIN(page, COPY) == i, past = page > i;
        struct rect k = R(10, y, 196, 36);
        y += 40;
        int h = past && page < COPY ? ui_hit(u, 900 + i, k) : 0;
        if (on) round_fill(u->c, k, T.rad_s, T.sel);
        else if (h & H_HOVER) {
            round_fill(u->c, k, T.rad_s, T.hover);
            u->cursor = CUR_HAND;
        }
        if (h & H_CLICK) page = i;
        icon(u->c, past ? "check" : STEP[i].icon, R(k.x + 12, k.y + 9, 18, 18), on || past ? T.accent : T.faint);
        text_in(u->c, R(k.x + 42, k.y, k.w - 46, 36), A_LEFT, on ? F_BOLD : F_MED, T.fs, STEP[i].name,
            on ? T.text
                : past ? T.dim
                       : T.faint);
    }
    struct rect a = R(216 + 30, 48, u->w - 216 - 60, u->h - 48), foot = cut_bottom(&a, 66);
    cut_bottom(&a, 4);
    void (*const draw[])(
        struct ui *, struct rect) = { p_hello, p_region, p_disk, p_crypt, p_you, p_look, p_check, p_copy, p_done };
    int was = page;
    static int shown = -1;
    if (shown != page) {
        shown = page;
        u->focus = 0;
    }
    draw[page](u, a);
    if (page != was) u->again = true;
    struct rect b = R(foot.x, foot.y + 12, foot.w, 38);
    if (page <= CHECK) {
        const char *m = missing();
        if (page > HELLO && button(u, cut_left(&b, 96), "arrow-left|Back", 0)) {
            page = next_page(page, -1);
            u->again = true;
        }
        bool go = button(u, cut_right(&b, page == CHECK ? 190 : 130),
            page == CHECK ? keep ? "Update now" : "Erase and install" : "Continue",
            m ? B_OFF
                : page == CHECK && !keep ? B_DANGER | B_PRIMARY
                                         : B_PRIMARY);
        if (!m && page != CHECK && !elevating && (entered || ui_key(u, 0, KEY_ENTER) || ui_key(u, 0, KEY_KPENTER)))
            go = true;
        entered = false;
        if (m && page != HELLO) text_in(u->c, R(b.x + 10, b.y, b.w - 26, 38), A_RIGHT, F_REG, T.fs - 0.5f, m, T.dim);
        if (go && !m) {
            if (page == CHECK) {
                if (keep) admin_do("Installing a system needs administrator rights.", begin);
                else sure = true;
            } else page = next_page(page, 1);
            u->again = true;
        }
    } else if (page == COPY && *error) {
        if (button(u, cut_left(&b, 96), "arrow-left|Back", 0)) {
            page = CHECK;
            u->again = true;
        }
    } else if (page == DONE) {
        if (button(u, cut_right(&b, 150), "restart|Restart now", B_PRIMARY)) {
            char e[200];
            if (vsys(e, sizeof(e), "reboot", NULL)) say(e, true);
        }
        cut_right(&b, 10);
        if (button(u, cut_right(&b, 90), "Later", 0)) win_close(win);
    }
    if (sure) {
        const struct vx_blkinfo *d = disk(pick);
        int k = d ? confirm(u, "Erase this disk?",
                        sfmt("“%s” (%s) will be erased completely and VectraOS is installed on it.", d->model,
                            size_str((double)vx_bytes(d))),
                        "Erase and install", "Cancel", B_DANGER)
                  : 2;
        if (k) {
            sure = false;
            u->again = true;
        }
        if (k == 1) admin_do("Installing a system needs administrator rights.", begin);
    }
    admin_frame(u);
    say_frame(u);
}

int app_installer(int argc, char **argv) {
    (void)argc;
    (void)argv;
    if (!is_live()) langs = 1;
    for (int i = 0; i < nglobal_themes; i++)
        if (!strcmp(global_themes[i].name, P.theme)) look = i;
    const char *tz = first_line("/etc/timezone");
    for (int i = 0; i < nzones; i++)
        if (!strcmp(zones[i].tz, tz)) {
            zone = i;
            break;
        }
    look_around();
    win = win_open("Install VectraOS", "installer", 880, 600, 0, frame, NULL);
    win->may_close = may_close;
    return app_run();
}
