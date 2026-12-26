// SPDX-License-Identifier: GPL-3.0-or-later
// Disks: drives, partitions, encrypted volumes and disk images. The program itself has no rights: the system service
// does the work (requests disk-*, mount, unmount, unlock, attach), and long jobs report to /run/disks.log.
#include "apps.h"

enum { NOTHING, FORMAT, ADD, DELETE, UNLOCK, PHRASE, WRITE, IMAGE, REPORT };

// b: partition or whole disk, NULL for free space; in: the opened volume inside an encrypted one
struct vol {
    const struct vx_blkinfo *b, *in;
    u64 at, n;
};

static struct vx_blkinfo B[128];
static int nb = -1;
static char cur[32];
static struct win *win;
static struct scroll ls, rs;
static bool stale = true;

static struct {
    int kind, fs, crypt, sure, repair;
    char dev[32], disk[32], what[120], label[33], p0[128], p1[128], p2[128], err[200];
    u64 at, n;
    float size;
} D;

// end: 1 done, 2 failed
static struct {
    bool on, stop;
    float v;
    char text[160], title[80], report[3000];
    int end;
} J;

static char image[PATH_MAX];
static struct picker pick;
static const struct vx_blkinfo *menu_for;
static u64 menu_at;

// ---- what is there ------------------------------------------------------------------------------
static int sample(const char *file) {  // drives for tests and pictures: one per line, separated by "|"
    char *t = read_file(file, NULL), *sv;
    int n = 0;
    for (char *l = t ? strtok_r(t, "\n", &sv) : NULL; l && n < LEN(B); l = strtok_r(NULL, "\n", &sv)) {
        char *f[11] = { 0 };
        int k = 0;
        while (k < 11 && (f[k] = strsep(&l, "|"))) k++;
        if (k < 11) continue;
        struct vx_blkinfo *b = &B[n++];
        memset(b, 0, sizeof(*b));
        snprintf(b->name, 32, "%s", f[0]);
        snprintf(b->model, 48, "%s", f[1]);
        b->sector_size = 512;
        b->start_lba = atof(f[2]) * 1e6 / 512;
        b->sectors = atof(f[3]) * 1e6 / 512;
        snprintf(b->parent, 32, "%s", f[4]);
        b->is_part = *f[4] && strncmp(f[0], "open-", 5);
        snprintf(b->label, 40, "%s", f[5]);
        b->removable = atoi(f[6]);
        b->readonly = atoi(f[7]);
        snprintf(b->fstype, 16, "%s", f[8]);
        snprintf(b->mountpoint, 64, "%s", f[9]);
        if (*f[10])
            memcpy(b->type_guid,
                !strcmp(f[10], "root")      ? "VectraOS root 1"
                    : !strcmp(f[10], "esp") ? "\x28\x73\x2A\xC1\x1F\xF8\xD2\x11\xBA\x4B\x00\xA0\xC9\x3E\xC9\x3B"
                                            : "\x48\x61\x68\x21\x49\x64\x6F\x6E\x74\x4E\x65\x65\x64\x45\x46\x49",
                16);
    }
    free(t);
    return n;
}

static void look(void) {
    stale = false;
    nb = headless && getenv("AURA_DISKS") ? sample(getenv("AURA_DISKS")) : MAX(0, vx_blklist(B, LEN(B)));
}

static const struct vx_blkinfo *dev(const char *name) {
    for (int i = 0; i < nb; i++)
        if (!strcmp(B[i].name, name)) return &B[i];
    return NULL;
}

static bool is_drive(const struct vx_blkinfo *b) { return !b->is_part && !*b->parent && strcmp(b->name, "system"); }
static bool is_image(const struct vx_blkinfo *b) { return !strncmp(b->name, "loop", 4); }
static bool is_disc(const struct vx_blkinfo *b) { return !strncmp(b->name, "sr", 2) || !strncmp(b->name, "cd", 2); }

static const struct vx_blkinfo *inner(const struct vx_blkinfo *b) {
    for (int i = 0; i < nb; i++)
        if (!B[i].is_part && !strcmp(B[i].parent, b->name)) return &B[i];
    return NULL;
}

static const char *mounted(const struct vx_blkinfo *b) {
    const struct vx_blkinfo *k = inner(b);
    return *b->mountpoint ? b->mountpoint : k && *k->mountpoint ? k->mountpoint : "";
}

// VectraOS itself needs it
static bool by_system(const struct vx_blkinfo *b) {
    const char *m = mounted(b);
    return *m && strncmp(m, "/run/media/", 11);
}

static int volumes(const struct vx_blkinfo *d, struct vol *v, int max) {
    int n = 0;
    u64 mb = (1 << 20) / MAX(d->sector_size, 1u), at = mb, end = d->sectors - MIN(d->sectors, 40ull);
    for (int i = 0; i < nb && n < max; i++)
        if (B[i].is_part && !strcmp(B[i].parent, d->name)) {
            int k = n++;
            while (k && v[k - 1].at > B[i].start_lba) {
                v[k] = v[k - 1];
                k--;
            }
            v[k] = (struct vol){ &B[i], inner(&B[i]), B[i].start_lba, B[i].sectors };
        }
    if (!n) {
        if (*d->fstype) v[n++] = (struct vol){ d, inner(d), 0, d->sectors };
        return n;
    }
    struct vol o[132];
    int m = 0;
    for (int i = 0; i <= n && m < max; i++) {
        u64 z = i < n ? v[i].at : end, a = (at + mb - 1) / mb * mb;
        if (z / mb * mb > a && z / mb * mb - a >= 8 * mb && !d->readonly)
            o[m++] = (struct vol){ NULL, NULL, a, z / mb * mb - a };
        if (i < n) {
            o[m++] = v[i];
            at = MAX(at, v[i].at + v[i].n);
        }
    }
    memcpy(v, o, m * sizeof(*v));
    return m;
}

static const char *drive_name(const struct vx_blkinfo *d) {
    return *d->model ? d->model : is_disc(d) ? "CD or DVD" : d->removable ? "Removable drive" : "Drive";
}

static const char *drive_icon(const struct vx_blkinfo *d) {
    return is_image(d) ? "file" : is_disc(d) ? "record" : d->removable ? "usb" : "disk";
}

static const char *fs_name(const struct vx_blkinfo *b) {
    const char *f = b->fstype;
    return !strcmp(f, "vecfs")   ? "VecFS"
        : !strcmp(f, "vfat")     ? "FAT"
        : !strcmp(f, "iso9660")  ? "CD file system"
        : !strcmp(f, "veccrypt") ? "Encrypted"
        : !strcmp(f, "ntfs")     ? "NTFS from Windows, cannot be read here"
        : !strcmp(f, "exfat")    ? "exFAT, cannot be read here"
        : !strcmp(f, "ext")      ? "Linux file system, cannot be read here"
                                 : "No file system";
}

static bool readable(const struct vx_blkinfo *b) {
    return !strcmp(b->fstype, "vecfs") || !strcmp(b->fstype, "vfat") || !strcmp(b->fstype, "iso9660");
}

static color fs_color(const struct vx_blkinfo *b) {
    const char *f = b->fstype;
    return !strcmp(f, "vecfs")   ? T.accent
        : !strcmp(f, "vfat")     ? RGB(0x14B8A6)
        : !strcmp(f, "iso9660")  ? RGB(0xF59E0B)
        : !strcmp(f, "veccrypt") ? RGB(0xE0529C)
        : !*f                    ? RGB(0x8492A8)
                                 : RGB(0x5B8DEF);
}

static const char *vol_name(const struct vol *v) {
    static char s[4][80];
    static int k;
    char *o = s[k++ & 3];
    const struct vx_blkinfo *b = v->in ? v->in : v->b;
    if (!v->b) return "Free space";
    const u8 *g = v->b->type_guid;
    if (!memcmp(g, "\x28\x73\x2A\xC1", 4)) return "Start partition";
    if (!memcmp(g, "\x48\x61\x68\x21", 4)) return "Boot loader";
    if (*b->label && strcmp(b->label, "NO NAME")) snprintf(o, 80, "%s", b->label);
    else if (!v->b->is_part) return drive_name(v->b);
    else {
        const char *n = v->b->name + strlen(v->b->name);
        while (n > v->b->name && isdigit((u8)n[-1])) n--;
        snprintf(o, 80, "Partition %s", n);
    }
    return o;
}

// ---- requests -----------------------------------------------------------------------------------
static void begin(const char *title) {
    memset(&J, 0, sizeof(J));
    J.on = true;
    snprintf(J.title, sizeof(J.title), "%s", title);
    strcpy(J.text, "Starting");
    D.kind = NOTHING;
    all_dirty();
}

static void wipe(void) {
    explicit_bzero(D.p0, sizeof(D.p0));
    explicit_bzero(D.p1, sizeof(D.p1));
    explicit_bzero(D.p2, sizeof(D.p2));
}

static void go(void) {  // an administrator has agreed
    char e[256] = "";
    int r = -1;
    const char *fs = D.fs ? "vfat" : "vecfs", *pw = D.crypt && !D.fs ? D.p1 : "", *t = "";
    char a[24], n[24];
    switch (D.kind) {
    case FORMAT:
        t = "Erasing";
        r = vsys(e, sizeof(e), "disk-format", D.dev, fs, D.label, pw, NULL);
        break;
    case ADD:
        t = "Creating a partition";
        snprintf(a, sizeof(a), "%llu", (unsigned long long)D.at);
        snprintf(n, sizeof(n), "%llu", (unsigned long long)MIN((u64)(D.size + 0.5f) << 20, D.n));
        r = vsys(e, sizeof(e), "disk-add", D.dev, a, n, fs, D.label, pw, NULL);
        break;
    case DELETE: {
        t = "Deleting";
        const char *k = D.dev + strlen(D.dev);
        while (k > D.dev && isdigit((u8)k[-1])) k--;
        r = vsys(e, sizeof(e), "disk-delete", D.disk, k, NULL);
        break;
    }
    case REPORT:
        t = D.repair ? "Repairing" : "Checking";
        r = vsys(e, sizeof(e), "disk-check", D.dev, D.repair ? "1" : "0", NULL);
        break;
    case WRITE:
        t = "Writing the image";
        r = vsys(e, sizeof(e), "disk-write", D.dev, image, NULL);
        break;
    case PHRASE:
        r = vsys(e, sizeof(e), "cryptchange", D.dev, D.p0, D.p1, NULL);
        if (r) {
            snprintf(
                D.err, sizeof(D.err), "%s", !strcmp(e, "wrong passphrase") ? "The old passphrase is not right." : e);
            return;
        }
        wipe();
        D.kind = NOTHING;
        say("The passphrase is changed.", false);
        return;
    }
    wipe();
    int kind = D.kind;
    if (r) {
        D.kind = NOTHING;
        say(sfmt("%c%s", toupper((u8)*e), *e ? e + 1 : ""), true);
        return;
    }
    begin(t);
    J.stop = kind == WRITE || kind == REPORT;
}

static const char *CAN[] = { "", "Erasing a drive needs administrator rights.",
    "Changing partitions needs administrator rights.", "Changing partitions needs administrator rights.", "",
    "Changing the passphrase needs administrator rights.", "Writing to a drive needs administrator rights.", "",
    "Checking a drive needs administrator rights." };
static void submit(void) { admin_do(CAN[D.kind], go); }

static void follow(void) {  // reads what vdisk has reported
    char *t = read_file(headless && getenv("AURA_JOB") ? getenv("AURA_JOB") : "/run/disks.log", NULL), *sv;
    if (!t) return;
    *J.report = 0;
    int end = 0;
    for (char *l = strtok_r(t, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
        float v;
        int k = 0;
        if (!strncmp(l, "ERROR ", 6)) {
            end = 2;
            snprintf(J.text, sizeof(J.text), "%s", l + 6);
        } else if (!strncmp(l, "DONE", 4)) {
            end = 1;
            snprintf(J.text, sizeof(J.text), "%s", l[4] ? l + 5 : "");
        } else if (!strncmp(l, "T ", 2)) {
            size_t n = strlen(J.report);
            snprintf(J.report + n, sizeof(J.report) - n, "%s\n", l + 2);
        } else if (sscanf(l, "P %f %n", &v, &k) == 1 && k) {
            J.v = v;
            snprintf(J.text, sizeof(J.text), "%s", l + k);
        }
    }
    free(t);
    if (!end || J.end) return;
    J.end = end;
    stale = true;
    play_sound(end == 1 ? "complete" : "error");
    if (*J.report && end == 1) {
        D.kind = REPORT;
        J.on = false;
    } else if (end == 1) {
        J.on = false;
        say(J.text, false);
    }
}

static void show_files(const char *dir) { launch(sfmt("files %s", shell_quote(dir))); }
static bool refused(const char *a) { return strstr(a, "administrator") != NULL; }

static void mount_go(void) {  // opens the drive D.disk
    char a[256];
    stale = true;
    if (!vsys(a, sizeof(a), "mount", D.disk, NULL)) show_files(a);
    else if (refused(a)) admin_do("Opening a built-in drive needs administrator rights.", mount_go);
    else say(*a ? a : "This drive cannot be opened.", true);
}

static void unlock_go(void) {
    char a[256];
    stale = true;
    if (!vsys(a, sizeof(a), "unlock", D.dev, D.p0, NULL)) {
        wipe();
        D.kind = NOTHING;
        play_sound("unlock");
        show_files(a);
    } else if (refused(a)) admin_do("Opening a built-in drive needs administrator rights.", unlock_go);
    else {
        snprintf(D.err, sizeof(D.err), "%s", *a ? a : "This drive cannot be opened.");
        play_sound("error");
    }
}

static void open_vol(const struct vol *v) {
    const char *m = mounted(v->b);
    if (*m) {
        show_files(m);
        return;
    }
    char a[256];
    if (!strcmp(v->b->fstype, "veccrypt")) {
        memset(&D, 0, sizeof(D));
        D.kind = UNLOCK;
        snprintf(D.dev, sizeof(D.dev), "%s", v->b->name);
        snprintf(D.what, sizeof(D.what), "%s", vol_name(v));
        return;
    }
    (void)a;
    snprintf(D.disk, sizeof(D.disk), "%s", v->b->name);
    mount_go();
}

static bool eject(const struct vx_blkinfo *b) {
    const struct vx_blkinfo *k = inner(b);
    const char *n = *b->mountpoint ? b->name : k ? k->name : b->name;
    char a[256];
    stale = true;
    if (!vsys(a, sizeof(a), "unmount", n, NULL)) return true;
    say(sfmt("%c%s", toupper((u8)*a), *a ? a + 1 : ""), true);
    return false;
}

static void eject_all(const struct vx_blkinfo *d) {
    struct vol v[132];
    int n = volumes(d, v, LEN(v));
    bool ok = true;
    for (int i = 0; i < n && ok; i++)
        if (v[i].b && *mounted(v[i].b)) ok = eject(v[i].b);
    if (ok) {
        say(d->removable ? "You can take it out now." : "Everything on it is closed.", false);
        play_sound("unplug");
    }
}

static void ask(int kind, const struct vx_blkinfo *b, const char *what) {
    memset(&D, 0, sizeof(D));
    D.kind = kind;
    if (b) {
        snprintf(D.dev, sizeof(D.dev), "%s", b->name);
        snprintf(D.disk, sizeof(D.disk), "%s", b->parent);
    }
    snprintf(D.what, sizeof(D.what), "%s", what);
}

static void open_image(void) {
    char a[256];
    if (vsys(a, sizeof(a), "attach", image, NULL)) say(*a ? a : "This image cannot be opened.", true);
    else {
        show_files(a);
        D.kind = NOTHING;
    }
    stale = true;
}

// ---- questions ----------------------------------------------------------------------------------
static bool choice(struct ui *u, struct rect r, const char *ic, const char *title, const char *about, bool on) {
    int h = ui_hit(u, ui_id(u, title, r.x, r.y), r);
    round_fill(u->c, r, T.rad_s, on ? alpha(T.accent, 0.14f) : h & H_HOVER ? T.hover : alpha(T.field, 0.6f));
    round_line(u->c, r, T.rad_s, on ? 2 : 1, on ? T.accent : T.line);
    icon(u->c, ic, R(r.x + 14, r.y + (r.h - 22) / 2, 22, 22), on ? T.accent : T.dim);
    text_in(u->c, R(r.x + 48, r.y + 7, r.w - 56, 19), A_LEFT, F_MED, T.fs, title, T.text);
    text_in(u->c, R(r.x + 48, r.y + 26, r.w - 56, 17), A_LEFT, F_REG, T.fs - 1.5f, about, T.dim);
    return h & H_CLICK;
}

static int feet(struct ui *u, struct rect *r, const char *yes, int flags, bool ok) {  // 1 yes, 2 no
    struct rect b = cut_bottom(r, 34);
    float w = MAX(100, text_w(F_MED, T.fs, yes) + 40);
    int k = 0;
    if (button(u, cut_right(&b, w), yes, ok ? flags : B_OFF) || (ok && ui_accept(u))) k = ok ? 1 : 0;
    cut_right(&b, 10);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) k = 2;
    return k;
}

static const char *phrase_wrong(void) {
    return strlen(D.p1) < 8  ? "The passphrase needs at least 8 characters."
        : strcmp(D.p1, D.p2) ? "Type the same passphrase twice."
                             : NULL;
}

static void d_format(struct ui *u) {
    bool add = D.kind == ADD;
    const struct vx_blkinfo *b = dev(D.dev);
    bool whole = b && !b->is_part, inside_ = !add && b && !b->removable && !is_image(b);
    float h = 361 + (D.crypt && !D.fs ? 76 : 0) + (inside_ ? 34 : 0);
    struct rect r = modal(u, 480, h, add ? "New partition" : whole ? "Erase drive" : "Erase partition");
    if (!add) {
        text_wrap(u->c, cut_top(&r, 40), 0, F_REG, T.fs,
            sfmt("Everything on “%s” is deleted and cannot be brought back.", D.what), T.dim);
    }
    struct rect l = cut_top(&r, 32);
    text_in(u->c, cut_left(&l, 70), A_LEFT, F_REG, T.fs, "Name", T.dim);
    textbox(u, l, D.label, D.fs ? 12 : 33, D.fs ? "Up to 11 letters" : "My files", E_FOCUS);
    cut_top(&r, 12);
    if (add) {
        float mx = D.n >> 20;
        l = cut_top(&r, 28);
        text_in(u->c, cut_left(&l, 70), A_LEFT, F_REG, T.fs, "Size", T.dim);
        text_in(u->c, cut_right(&l, 84), A_RIGHT, F_MED, T.fs, size_str((double)MIN((u64)(D.size + 0.5f) << 20, D.n)),
            T.text);
        cut_right(&l, 8);
        slider(u, l, &D.size, MIN(64, mx), mx);
        cut_top(&r, 14);
    }
    if (choice(u, cut_top(&r, 50), "shield", "For VectraOS",
            "VecFS: safe against power cuts, compressed, can be encrypted", !D.fs)) {
        D.fs = 0;
    }
    cut_top(&r, 8);
    if (choice(u, cut_top(&r, 50), "globe", "For all computers",
            "FAT: also Windows, macOS, cameras; single files up to 4 GB", D.fs)) {
        D.fs = 1;
        D.label[11] = 0;
    }
    cut_top(&r, 10);
    if (!D.fs) {
        checkbox(u, cut_top(&r, 28), "Encrypt it with a passphrase", &D.crypt);
        if (D.crypt) {
            cut_top(&r, 4);
            textbox(u, cut_top(&r, 32), D.p1, sizeof(D.p1), "Passphrase, at least 8 characters", E_PASSWORD);
            cut_top(&r, 8);
            textbox(u, cut_top(&r, 32), D.p2, sizeof(D.p2), "Once more", E_PASSWORD);
        }
    } else cut_top(&r, 28);
    if (inside_) {
        cut_top(&r, 6);
        checkbox(u, cut_top(&r, 28), "This is a built-in drive. I am sure.", &D.sure);
    }
    const char *no = D.crypt && !D.fs ? phrase_wrong() : NULL;
    bool ok = !no && (!inside_ || D.sure);
    int k = feet(u, &r, add ? "Create" : "Erase", add ? B_PRIMARY : B_PRIMARY | B_DANGER, ok);
    if (no && (*D.p1 || *D.p2))
        text_in(u->c, R(r.x, r.y + r.h - 2 + 8, r.w - 214, 20), A_LEFT, F_REG, T.fs - 1.5f, no, T.warn);
    modal_end(u);
    if (k == 1) {
        if (!*D.label) strcpy(D.label, D.fs ? "FILES" : "Files");
        submit();
    } else if (k == 2) {
        wipe();
        D.kind = NOTHING;
    }
}

static void d_phrase(struct ui *u) {
    bool ch = D.kind == PHRASE;
    struct rect r = modal(u, 440, ch ? 284 : 196, ch ? "Change passphrase" : "Unlock drive");
    text_wrap(u->c, cut_top(&r, 38), 0, F_REG, T.fs,
        ch ? "Without the passphrase nobody can read this drive, not even you." : sfmt("“%s” is encrypted.", D.what),
        T.dim);
    int e = textbox(u, cut_top(&r, 34), D.p0, sizeof(D.p0), ch ? "Old passphrase" : "Passphrase", E_PASSWORD | E_FOCUS);
    cut_top(&r, 8);
    if (ch) {
        textbox(u, cut_top(&r, 34), D.p1, sizeof(D.p1), "New passphrase, at least 8 characters", E_PASSWORD);
        cut_top(&r, 8);
        textbox(u, cut_top(&r, 34), D.p2, sizeof(D.p2), "New passphrase once more", E_PASSWORD);
        cut_top(&r, 4);
    }
    const char *no = ch && (*D.p1 || *D.p2) ? phrase_wrong() : NULL;
    struct rect l = cut_top(&r, 22);
    if (*D.err || no) text_in(u->c, l, A_LEFT, F_REG, T.fs - 1, *D.err ? D.err : no, *D.err ? T.bad : T.warn);
    if (e == 1) *D.err = 0;
    int k = feet(u, &r, ch ? "Change" : "Unlock", B_PRIMARY, *D.p0 && (!ch || !phrase_wrong()));
    modal_end(u);
    if (k == 2) {
        wipe();
        D.kind = NOTHING;
    } else if (k == 1 && ch) submit();
    else if (k == 1) unlock_go();
}

static void d_write(struct ui *u) {
    const struct vx_blkinfo *c[8];
    int n = 0;
    for (int i = 0; i < nb && n < 8; i++)
        if (is_drive(&B[i]) && B[i].removable && !B[i].readonly && !is_disc(&B[i]) && !is_image(&B[i])) c[n++] = &B[i];
    struct stat s;
    if (stat(image, &s)) memset(&s, 0, sizeof(s));
    struct rect r = modal(u, 480, 188 + MAX(n, 1) * 58, "Write an image to a drive");
    text_wrap(u->c, cut_top(&r, 50), 0, F_REG, T.fs,
        sfmt("%s, %s. The computer can start from the drive afterwards if the image is made for it.", base_name(image),
            size_str((double)s.st_size)),
        T.dim);
    const struct vx_blkinfo *to = NULL;
    if (!n) {
        struct rect k = cut_top(&r, 58);
        icon(u->c, "usb", R(k.x + 4, k.y + 14, 26, 26), T.faint);
        text_in(u->c, R(k.x + 44, k.y, k.w - 44, 54), A_LEFT, F_MED, T.fs, "Plug in a USB stick", T.dim);
    }
    for (int i = 0; i < n; i++) {
        u64 cap = vx_bytes(c[i]);
        if (choice(u, cut_top(&r, 50), "usb", drive_name(c[i]),
                (u64)s.st_size > cap
                    ? sfmt("%s, too small for this image", size_str((double)cap))
                    : sfmt("%s, /dev/%s: everything on it will be deleted", size_str((double)cap), c[i]->name),
                !strcmp(D.dev, c[i]->name)))
            snprintf(D.dev, sizeof(D.dev), "%s", c[i]->name);
        cut_top(&r, 8);
        if (!strcmp(D.dev, c[i]->name) && (u64)s.st_size <= cap) to = c[i];
    }
    int k = feet(u, &r, "Erase and write", B_PRIMARY | B_DANGER, to != NULL);
    modal_end(u);
    if (k == 1) {
        struct vol v[132];
        int m = volumes(to, v, LEN(v));
        bool ok = true;
        for (int i = 0; i < m && ok; i++)
            if (v[i].b && *mounted(v[i].b) && !by_system(v[i].b)) ok = eject(v[i].b);
        if (ok) submit();
    } else if (k == 2) D.kind = NOTHING;
}

static void d_image(struct ui *u) {
    struct rect r = modal(u, 460, 272, base_name(image));
    text_in(u->c, cut_top(&r, 34), A_LEFT, F_REG, T.fs, "This is a disk image. What do you want to do with it?", T.dim);
    if (choice(u, cut_top(&r, 50), "folder-open", "Look inside", "Opens it like a drive, without changing it", false))
        open_image();
    cut_top(&r, 8);
    if (choice(
            u, cut_top(&r, 50), "usb", "Write it to a USB stick", "For example to start a computer from it", false)) {
        D.kind = WRITE;
        *D.dev = 0;
        u->again = true;
    }
    struct rect b = cut_bottom(&r, 34);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) D.kind = NOTHING;
    modal_end(u);
}

static void d_report(struct ui *u) {
    static struct scroll sc;
    bool harm = strstr(J.text, "Damage was found") && !strstr(J.text, "repaired");
    const struct vx_blkinfo *b = dev(D.dev);
    bool can = harm && b && !strcmp(b->fstype, "vecfs");
    struct rect r = modal(u, 500, 300,
                    harm           ? "The check found damage"
                        : D.repair ? "Finished"
                                   : "No damage"),
                l = cut_top(&r, 26);
    icon(u->c, harm ? "warning" : "check-circle", R(l.x, l.y + 2, 20, 20), harm ? T.warn : T.good);
    text_in(u->c, R(l.x + 30, l.y, l.w - 30, 24), A_LEFT, F_MED, T.fs, sfmt("%s.", J.text), T.text);
    struct rect f = cut_bottom(&r, 34);
    cut_bottom(&r, 14);
    cut_top(&r, 8);
    round_fill(u->c, r, T.rad_s, T.field);
    struct rect in = inset(r, 10), k = scroll_begin(u, in, &sc);
    float h = text_wrap(u->c, k, 0, F_MONO, T.fs - 1.5f, J.report, T.dim);
    scroll_end(u, in, &sc, h);
    if (button(u, cut_right(&f, 90), "Close", can ? 0 : B_PRIMARY) || ui_key(u, 0, KEY_ESC)) D.kind = NOTHING;
    cut_right(&f, 10);
    if (can && button(u, cut_right(&f, 110), "wand|Repair", B_PRIMARY)) {
        D.repair = 1;
        submit();
    }
    modal_end(u);
}

static void d_job(struct ui *u) {
    if (!J.end) {
        follow();
        ui_wake(u, 0.12);
    }
    if (!J.on) return;
    struct rect r = modal(u, 440, J.end == 2 ? 190 : 176, J.end == 2 ? "This did not work" : J.title);
    if (J.end == 2) {
        icon(u->c, "warning", R(r.x, r.y + 2, 22, 22), T.bad);
        text_wrap(u->c, R(r.x + 34, r.y, r.w - 34, 70), 0, F_REG, T.fs, sfmt("%s.", J.text), T.text);
        struct rect b = cut_bottom(&r, 34);
        if (button(u, cut_right(&b, 90), "Close", B_PRIMARY) || ui_key(u, 0, KEY_ESC) || ui_accept(u)) J.on = false;
        modal_end(u);
        return;
    }
    cut_top(&r, 12);
    float v = ui_anim(u, 7100, J.v, 6);
    progress(u, cut_top(&r, 8), v);
    cut_top(&r, 10);
    struct rect l = cut_top(&r, 22);
    text_in(u->c, cut_right(&l, 50), A_RIGHT, F_MED, T.fs, sfmt("%.0f %%", v * 100), T.dim);
    text_in(u->c, l, A_LEFT, F_REG, T.fs, J.text, T.text);
    struct rect b = cut_bottom(&r, 34);
    if (J.stop && button(u, cut_right(&b, 90), "Stop", 0)) {
        char e[200];
        vsys(e, sizeof(e), "disk-stop", NULL);
    }
    modal_end(u);
}

// ---- the window ---------------------------------------------------------------------------------
static void side(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    struct rect foot = cut_bottom(&r, 52);
    if (button(u, inset2(foot, 10, 9), "file|Open disk image", B_GHOST | B_LEFT)) {
        memset(&pick, 0, sizeof(pick));
        pick.open = true;
        pick.exts = "iso img";
        pick.title = "Open a disk image";
    }
    r = inset(r, 8);
    struct rect l = scroll_begin(u, r, &ls);
    float y0 = l.y;
    l.w -= 6;
    l.h = 1e6;
    for (int pass = 0; pass < 3; pass++) {
        bool head = false;
        for (int i = 0; i < nb; i++) {
            const struct vx_blkinfo *b = &B[i];
            if (!is_drive(b) ||
                (is_image(b)                         ? 2
                        : b->removable || is_disc(b) ? 1
                                                     : 0) != pass ||
                (is_image(b) && !strncmp(b->mountpoint, "/packs", 6)))
                continue;
            if (!head) {
                text_in(u->c, cut_top(&l, 28), A_LEFT, F_BOLD, T.fs - 2,
                    (const char *[]){ "  BUILT IN", "  REMOVABLE", "  DISK IMAGES" }[pass], T.faint);
                head = true;
            }
            struct rect k = cut_top(&l, 50);
            cut_top(&l, 2);
            bool on = !strcmp(cur, b->name);
            if (list_row(u, k, b->name, on) & H_CLICK) snprintf(cur, sizeof(cur), "%s", b->name);
            icon(u->c, drive_icon(b), R(k.x + 12, k.y + 14, 22, 22), on ? T.accent : T.dim);
            text_in(u->c, R(k.x + 44, k.y + 7, k.w - 50, 19), A_LEFT, F_MED, T.fs, drive_name(b), T.text);
            text_in(u->c, R(k.x + 44, k.y + 26, k.w - 50, 16), A_LEFT, F_REG, T.fs - 1.5f,
                size_str((double)vx_bytes(b)), T.dim);
        }
    }
    scroll_end(u, r, &ls, l.y - y0);
}

// how the drive is divided
static void bar(struct ui *u, struct rect r, const struct vx_blkinfo *d, const struct vol *v, int n) {
    if (!n) {
        round_line(u->c, r, 8, 1, T.line);
        text_in(u->c, r, A_CENTER, F_REG, T.fs - 1, "Nothing on this drive that VectraOS knows", T.dim);
        return;
    }
    float gap = 3, min = 26, all = 0, big = 0, w = r.w - gap * (n - 1), x = r.x;
    for (int i = 0; i < n; i++) {
        float k = (float)v[i].n / d->sectors * w;
        if (k < min) all += min;
        else big += k;
    }
    if (all > w) return;
    for (int i = 0; i < n; i++) {
        float k = (float)v[i].n / d->sectors * w;
        k = k < min ? min : k / big * (w - all);
        struct rect s = R(x, r.y, k, r.h);
        x += k + gap;
        if (!v[i].b) {
            round_fill(u->c, s, 6, alpha(T.faint, 0.12f));
            round_line(u->c, s, 6, 1, alpha(T.faint, 0.35f));
        } else {
            color c = fs_color(v[i].b);
            round_fill(u->c, s, 6, alpha(c, 0.30f));
            const char *m = mounted(v[i].b);
            struct statvfs f;
            if (*m && !statvfs(m, &f) && f.f_blocks) {
                struct box o = clip_to(u->c, R(s.x, s.y, s.w * (1 - (float)f.f_bfree / f.f_blocks), s.h));
                round_fill(u->c, s, 6, c);
                u->c->clip = o;
            } else round_line(u->c, s, 6, 1, alpha(c, 0.7f));
        }
        if (s.w > 60) text_in(u->c, inset2(s, 8, 0), A_CENTER, F_MED, T.fs - 1.5f, vol_name(&v[i]), T.text);
        tooltip(u, s, sfmt("%s, %s", vol_name(&v[i]), size_str((double)v[i].n * d->sector_size)));
    }
}

static void act(int k) {  // the menu of a partition
    const struct vx_blkinfo *b = menu_for;
    if (!b) return;
    struct vol v = { b, inner(b), b->start_lba, b->sectors };
    const char *nm = vol_name(&v);
    if (k == 0) open_vol(&v);
    else if (k == 2) {
        ask(FORMAT, b, nm);
        if (*b->label && strcmp(b->fstype, "veccrypt")) snprintf(D.label, sizeof(D.label), "%s", b->label);
        D.fs = !strcmp(b->fstype, "vfat");
    } else if (k == 3) {
        ask(REPORT, v.in ? v.in : b, nm);
        submit();
    } else if (k == 4) ask(PHRASE, b, nm);
    else if (k == 6) ask(DELETE, b, nm);
}

// running: VectraOS was started from this drive
static void row(
    struct ui *u, struct rect r, const struct vx_blkinfo *d, const struct vol *v, bool line_, bool running) {
    if (line_) fill(u->c, R(r.x + 14, r.y, r.w - 28, 1 / u->c->s), T.line);
    const struct vx_blkinfo *b = v->b, *in = v->in ? v->in : b;
    round_fill(u->c, R(r.x + 16, r.y + 20, 10, 26), 5, b ? fs_color(b) : alpha(T.faint, 0.4f));
    float x = r.x + 40;
    const char *m = b ? mounted(b) : "";
    struct rect c = R(r.x + r.w - 14, r.y + 17, 0, 32);
    c.x -= 300;
    c.w = 300;
    const char *sub;
    if (!b) sub = size_str((double)v->n * d->sector_size);
    else {
        struct statvfs f;
        if (*m && !statvfs(m, &f) && f.f_blocks)
            sub = sfmt("%s, %s, %s free", size_str((double)vx_bytes(b)), v->in ? "encrypted, unlocked" : fs_name(b),
                size_str((double)f.f_bfree * f.f_frsize));
        else sub = sfmt("%s, %s", size_str((double)vx_bytes(b)), fs_name(b));
    }
    if (!b) {
        if (!running && button(u, cut_right(&c, 130), "plus|New partition", B_SMALL)) {
            ask(ADD, d, "");
            D.at = v->at * d->sector_size;
            D.n = v->n * d->sector_size;
            D.size = D.n >> 20;
        }
    } else {
        bool sys = by_system(b), lock_ = !strcmp(b->fstype, "veccrypt") && !v->in;
        struct rect k = cut_right(&c, 32);
        if (!running && !sys && (!d->readonly || readable(b)) && icon_button(u, k, "menu", "More", B_GHOST)) {
            menu_for = b;
            menu_at = v->at;
            menu_open(u, "vol");
        }
        cut_right(&c, 6);
        if (!sys && *m &&
            icon_button(u, cut_right(&c, 32), "eject", d->removable ? "Close, to take it out" : "Close", B_GHOST)) {
            if (eject(b)) say(d->removable ? "You can take it out now." : "Closed.", false);
        }
        if (!sys && *m) cut_right(&c, 6);
        if (lock_) {
            if (button(u, cut_right(&c, 100), "unlock|Unlock", B_SMALL)) open_vol(v);
        } else if (readable(in) && !(sys && strcmp(m, "/")) && button(u, cut_right(&c, 84), "Open", B_SMALL)) {
            if (sys) show_files("/");
            else open_vol(v);
        }
    }
    float w = c.x + c.w - x - 10;
    text_in(u->c, R(x, r.y + 13, w, 20), A_LEFT, F_MED, T.fs + 0.5f,
        b && by_system(b) && !strcmp(m, "/") ? sfmt("%s (this system)", vol_name(v)) : vol_name(v), b ? T.text : T.dim);
    text_in(u->c, R(x, r.y + 33, w, 18), A_LEFT, F_REG, T.fs - 1, sub, T.dim);
}

static void drive(struct ui *u, struct rect r, const struct vx_blkinfo *d) {
    static struct vol v[132];
    int n = volumes(d, v, LEN(v));
    bool open = false, sys = false;
    for (int i = 0; i < n; i++)
        if (v[i].b && *mounted(v[i].b)) {
            open = true;
            sys |= by_system(v[i].b);
        }
    sys |= by_system(d);
    struct rect a = scroll_begin(u, r, &rs);
    float y0 = a.y;
    a = R(a.x + 24, a.y + 8, a.w - 48, 1e6);
    struct rect h = cut_top(&a, 64);
    round_fill(u->c, R(h.x, h.y + 4, 52, 52), 14, alpha(T.accent, 0.14f));
    icon(u->c, drive_icon(d), R(h.x + 12, h.y + 16, 28, 28), T.accent);
    struct rect k = R(h.x + 66, h.y + 14, h.w - 66, 32);
    bool can = !sys && !d->readonly && !is_disc(d);
    if (open && !sys && button(u, cut_right(&k, 92), "eject|Eject", 0)) eject_all(d);
    if (open && !sys) cut_right(&k, 8);
    if (can && !is_image(d)) {
        if (button(u, cut_right(&k, 92), "eraser|Erase", open ? B_OFF : 0) && !open) {
            ask(FORMAT, d, drive_name(d));
            D.fs = d->removable;
        }
        if (open) tooltip(u, R(k.x + k.w, k.y, 92, 32), "Eject it first");
        cut_right(&k, 8);
    }
    text_in(u->c, R(h.x + 66, h.y + 8, k.w - 6, 24), A_LEFT, F_BOLD, T.fs + 3, drive_name(d), T.text);
    text_in(u->c, R(h.x + 66, h.y + 33, k.w - 6, 18), A_LEFT, F_REG, T.fs - 1,
        sfmt("%s, %s%s",
            is_image(d)        ? "Disk image"
                : is_disc(d)   ? "Disc"
                : d->removable ? "Removable"
                               : "Built in",
            size_str((double)vx_bytes(d)),
            d->readonly       ? ", read only"
                : is_image(d) ? ""
                              : sfmt(", /dev/%s", d->name)),
        T.dim);
    cut_top(&a, 12);
    bar(u, cut_top(&a, 40), d, v, n);
    cut_top(&a, 18);
    if (n) {
        struct rect g = cut_top(&a, n * 66);
        card(u, g);
        for (int i = 0; i < n; i++) row(u, cut_top(&g, 66), d, &v[i], i > 0, sys);
        cut_top(&a, 16);
    }
    if (sys) {
        icon(u->c, "info", R(a.x, a.y + 2, 18, 18), T.faint);
        text_wrap(u->c, R(a.x + 28, a.y, a.w - 28, 40), 0, F_REG, T.fs - 0.5f,
            "VectraOS runs from this drive. It can only be changed from a system that was started from somewhere else, such as the installation stick.",
            T.dim);
        cut_top(&a, 44);
    } else if (can && d->removable && !is_image(d)) {
        struct rect g = cut_top(&a, 58);
        card(u, g);
        icon(u->c, "usb", R(g.x + 16, g.y + 18, 22, 22), T.dim);
        struct rect q = inset2(g, 14, 13);
        if (button(u, cut_right(&q, 120), "Choose image", B_SMALL)) {
            memset(&pick, 0, sizeof(pick));
            pick.open = true;
            pick.exts = "iso img";
            pick.title = "Image to write to the drive";
            ask(NOTHING, d, "");
            D.repair = 1;
        }
        text_in(u->c, R(g.x + 54, g.y + 10, q.w - 46, 19), A_LEFT, F_MED, T.fs, "Make a start stick", T.text);
        text_in(u->c, R(g.x + 54, g.y + 29, q.w - 46, 17), A_LEFT, F_REG, T.fs - 1.5f,
            "Writes an .iso or .img file to this drive", T.dim);
        cut_top(&a, 16);
    }
    scroll_end(u, r, &rs, a.y - y0 + 8);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    if (stale || nb < 0) look();
    const struct vx_blkinfo *d = dev(cur);
    if (!d || !is_drive(d)) {
        *cur = 0;
        d = NULL;
        for (int pass = 0; pass < 2 && !d; pass++)
            for (int i = 0; i < nb && !d; i++)
                if (is_drive(&B[i]) && (pass || B[i].removable) && !is_image(&B[i])) d = &B[i];
        if (d) snprintf(cur, sizeof(cur), "%s", d->name);
    }
    struct rect r = header(u, "Disks", NULL);
    side(u, cut_left(&r, 232));
    fill(u->c, cut_left(&r, 1 / u->c->s), T.line);
    if (d) drive(u, r, d);
    else empty_state(u, r, "disk", "No drives", "Drives appear here as soon as they are plugged in.");
    if (u->dropped && ext_in(u->dropped, "iso img")) {
        snprintf(image, sizeof(image), "%s", u->dropped);
        memset(&D, 0, sizeof(D));
        D.kind = IMAGE;
    }
    bool to = D.kind == NOTHING && D.repair;
    if (filepick(u, &pick)) {
        snprintf(image, sizeof(image), "%s", pick.path);
        char t[32];
        snprintf(t, sizeof(t), "%s", D.dev);
        memset(&D, 0, sizeof(D));
        D.kind = to ? WRITE : IMAGE;
        if (to) strcpy(D.dev, t);
        u->again = true;
    }
    if (J.on) d_job(u);
    else if (!elevating) switch (D.kind) {
        case FORMAT:
        case ADD: d_format(u); break;
        case UNLOCK:
        case PHRASE: d_phrase(u); break;
        case WRITE: d_write(u); break;
        case IMAGE: d_image(u); break;
        case REPORT:
            if (J.end) d_report(u);
            break;
        case DELETE: {
            int k = confirm(u, "Delete this partition?",
                sfmt("“%s” and everything on it is deleted and cannot be brought back.", D.what), "Delete", "Cancel",
                B_DANGER);
            if (k == 1) submit();
            else if (k == 2) D.kind = NOTHING;
            break;
        }
        }
    const struct vx_blkinfo *b = menu_for;
    bool lk = b && !strcmp(b->fstype, "veccrypt"), ro = !b || b->readonly, op = b && *mounted(b),
         part = b && b->is_part, chk = b && !op && (!strcmp(b->fstype, "vecfs") || !strcmp(b->fstype, "vfat"));
    static char it[256];
    snprintf(it, sizeof(it),
        "folder-open:%sOpen|-|eraser:%sErase…|check-circle:%sCheck for damage|key:%sChange passphrase…|-|trash:%sDelete partition…",
        b && (readable(b) || lk) ? "" : "!", ro || op ? "!" : "", chk ? "" : "!", lk && !op && !ro ? "" : "!",
        part && !ro && !op ? "" : "!");
    int k = menu(u, "vol", it);
    if (k >= 0) act(k);
    admin_frame(u);
    if (D.kind == REPORT && !J.on && !J.end && !elevating && !headless) D.kind = NOTHING;
    say_frame(u);
}

static void plugged(int fd, void *a) {
    (void)a;
    struct vx_hotplug h;
    read(fd, &h, sizeof(h));
    stale = true;
    menu_for = NULL;
    win_redraw(win);
}

static bool may_close(void *a) {
    (void)a;
    if (J.on && !J.end) {
        say("Please wait until the drive is finished.", true);
        return false;
    }
    return true;
}

int app_disks(int argc, char **argv) {
    prefs_load();
    app_connect("disks");
    look();
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--unlock") && i + 1 < argc) {
            const char *n = argv[++i];
            if (!strncmp(n, "/dev/", 5)) n += 5;
            const struct vx_blkinfo *b = dev(n);
            if (b) {
                ask(UNLOCK, b, vol_name(&(struct vol){ b, NULL, 0, 0 }));
                snprintf(cur, sizeof(cur), "%s", *b->parent ? b->parent : b->name);
            }
        } else if (!strncmp(argv[i], "/dev/", 5)) {
            const struct vx_blkinfo *b = dev(argv[i] + 5);
            if (b) snprintf(cur, sizeof(cur), "%s", *b->parent ? b->parent : b->name);
        } else if (realpath(argv[i], image)) D.kind = IMAGE;
    }
    // started earlier, still running
    char *t = read_file(headless && getenv("AURA_JOB") ? getenv("AURA_JOB") : "/run/disks.log", NULL);
    if (t) {
        char *l = t, *e = strrchr(t, '\n');
        if (e) {
            *e = 0;
            l = strrchr(t, '\n');
            l = l ? l + 1 : t;
        }
        if (!strncmp(l, "P ", 2)) {
            begin("Working on a drive");
            J.stop = true;
        }
        free(t);
    }
    win = win_open("Disks", "disks", 860, 580, 0, frame, NULL);
    win->may_close = may_close;
    int h = open("/dev/hotplug", O_RDONLY | O_CLOEXEC);
    if (h >= 0) app_watch(h, plugged, NULL);
    return app_run();
}
