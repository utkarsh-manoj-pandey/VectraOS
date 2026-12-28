// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the code that the firmware brings along for the operating system. It finds touchpads that are connected over I2C
// and hands them to the kernel, looks after battery, mains, lid and power button, and answers the embedded controller.
//   vacpi            the service; writes /run/power and /run/acpi
//   vacpi show       what it has found
//   vacpi save DIR   the tables of this computer as files, for reports about devices that do not work (root)
//   vacpi try        looks for devices again, with all messages, but starts nothing (root)
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <time.h>
#include "acpi.h"

typedef struct aml_node node;
typedef struct aml_obj obj;
static int dev = -1, verbose;
static u8 *facp;
static u64 facs;

static u64 now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000ULL + t.tv_nsec / 1000;
}

// ---- hardware -----------------------------------------------------------------------------------
static u64 access_(u32 space, u64 addr, int bytes, u32 what, u64 v, u32 expect) {
    struct vx_acpi_access a = { space, bytes, what, expect, addr, v };
    if (ioctl(dev, VXACPI_ACCESS, &a)) return ~0ULL >> (64 - bytes * 8);
    return a.value;
}

static u32 in(u32 port, int bytes) { return access_(1, port, bytes, 0, 0, 0); }
static void out(u32 port, int bytes, u32 v) { access_(1, port, bytes, 1, v, 0); }

// The embedded controller: a small computer that looks after battery, fans and keys.
static struct {
    u32 data, cmd;
    int gpe;
    node *n;
    bool there, asks;
} ec = { .data = 0x62, .cmd = 0x66, .gpe = -1 };

static bool ec_wait(u8 mask, u8 want) {
    for (u64 i = 0, end = now_us() + 500000;; i++) {
        u8 s = in(ec.cmd, 1);
        if (s & 0x20) ec.asks = true;
        if ((s & mask) == want) return true;
        if (now_us() > end) return false;
        if (i > 10) usleep(i > 100 ? 500 : 30);
    }
}

static int ec_do(u8 cmd, int addr, int value) {  // returns the answer, or -1
    if (!ec.there || !ec_wait(2, 0)) return -1;
    out(ec.cmd, 1, cmd);
    if (addr >= 0) {
        if (!ec_wait(2, 0)) return -1;
        out(ec.data, 1, addr);
    }
    if (value >= 0) {
        if (!ec_wait(2, 0)) return -1;
        out(ec.data, 1, value);
        return ec_wait(2, 0) ? 0 : -1;
    }
    return ec_wait(1, 1) ? (int)in(ec.data, 1) : -1;
}

static u64 h_read(int space, u64 addr, int n) {
    u64 v = 0;
    if (space <= AML_PCI) return access_(space, addr, n, 0, 0, 0);
    for (int i = 0; i < n; i++) {
        int b = 0;
        if (space == AML_EC) b = ec_do(0x80, (addr + i) & 0xFF, -1);
        else if (space == AML_CMOS) {
            u32 port = addr + i < 128 ? 0x70 : 0x72;
            out(port, 1, (addr + i) & 127);
            b = in(port + 1, 1);
        }
        v |= (u64)(b < 0 ? 0xFF : b) << (i * 8);
    }
    return v;
}

static void h_write(int space, u64 addr, int n, u64 v) {
    if (space <= AML_PCI) {
        access_(space, addr, n, 1, v, 0);
        return;
    }
    for (int i = 0; i < n; i++) {
        if (space == AML_EC) ec_do(0x81, (addr + i) & 0xFF, v >> (i * 8) & 0xFF);
        else if (space == AML_CMOS) {
            u32 port = addr + i < 128 ? 0x70 : 0x72;
            out(port, 1, (addr + i) & 127);
            out(port + 1, 1, v >> (i * 8) & 0xFF);
        }
    }
}

static void h_sleep(u64 us) { usleep(us); }

static void h_log(const char *s) {
    if (verbose) printf("  %s\n", s);
}

static struct {
    node *n;
    u32 what;
} told[64];
static int ntold;

static void h_notify(node *n, u64 what) {  // looked at when the method has ended
    if (ntold < LEN(told)) told[ntold++] = (typeof(told[0])){ n, what };
}

static u32 word(int at) {
    u32 v = 0;
    if (facp && *(u32 *)(facp + 4) >= (u32)at + 4) memcpy(&v, facp + at, 4);
    return v;
}

// A lock between the firmware's own code in the CPU (SMM) and that in the tables.
static void h_lock(bool on) {
    if (!facs) return;
    for (int tries = 0; tries < 200; tries++) {
        u32 old = access_(0, facs + 16, 4, 0, 0, 0), want = on ? (old & ~3u) + 2 + (old >> 1 & 1) : old & ~3u;
        if ((u32)access_(0, facs + 16, 4, 2, want, old) != old) continue;
        if (!on) {
            if (old & 1 && word(64)) out(word(64), 2, in(word(64), 2) | 4);  // somebody waits for it
            return;
        }
        if ((want & 3) < 3) return;
        usleep(500);
    }
}

static const struct aml_host host = { h_read, h_write, h_notify, h_sleep, now_us, h_log, h_lock };

// ---- tables -------------------------------------------------------------------------------------
static u8 *table(int i, u32 *len) {  // NULL with *len 0 behind the last one
    struct vx_acpi_table t = { i, 0, 0 };
    int n = ioctl(dev, VXACPI_TABLE, &t);
    *len = n > 0 ? n : n == 0;
    if (n < 36) return NULL;
    u8 *b = malloc(n);
    t.size = n;
    t.data = (u64)b;
    if (!b || ioctl(dev, VXACPI_TABLE, &t) != n) exit(1);
    return b;
}

static int save(const char *dir) {
    u32 len;
    char p[300];
    mkdir(dir, 0755);
    for (int i = 0, ssdt = 0; i < 200; i++) {
        u8 *b = table(i, &len);
        if (!b && !len) break;
        if (!b) continue;
        if (memcmp(b, "SSDT", 4)) snprintf(p, sizeof(p), "%s/%.4s.dat", dir, b);
        else snprintf(p, sizeof(p), "%s/SSDT%d.dat", dir, ++ssdt);
        int f = open(p, O_CREAT | O_WRONLY | O_TRUNC, 0644);
        if (f < 0 || write(f, b, len) != (ssize_t)len) return perror(p), 1;
        close(f);
        free(b);
    }
    printf("The tables are in %s. They may contain the serial number of this computer.\n", dir);
    return 0;
}

static bool load(void) {
    u32 len;
    u8 *ecdt = NULL;
    bool started = false;
    for (int i = 0; i < 1000; i++) {
        u8 *b = table(i, &len);
        if (!b && !len) break;
        if (!b) continue;
        bool code = !memcmp(b, "DSDT", 4) || !memcmp(b, "SSDT", 4) || !memcmp(b, "PSDT", 4);
        if (code && !started) aml_init(&host, b[8]);
        started |= code;
        if (code) aml_load(b, len);  // its code is used in place
        else if (!memcmp(b, "FACP", 4) && !facp) facp = b;
        else if (!memcmp(b, "ECDT", 4) && len > 64) ecdt = b;
        else free(b);
    }
    if (facp && word(36)) {
        facs = word(36);
        if ((u32)access_(0, facs, 4, 0, 0, 0) != 0x53434146) facs = 0;
    }
    if (ecdt) memcpy(&ec.cmd, ecdt + 40, 4), memcpy(&ec.data, ecdt + 52, 4), ec.gpe = ecdt[64];
    ec.n = started ? acpi_find(NULL, "PNP0C09") : NULL;
    if (ec.n) {
        struct acpi_res r;
        u64 g;
        acpi_resources(ec.n, &r);
        if (r.port[0] && r.port[1]) ec.data = r.port[0], ec.cmd = r.port[1];
        if (aml_int(ec.n, "_GPE", &g)) ec.gpe = g;
        ec.there = in(ec.cmd, 1) != 0xFF;
    }
    return started;
}

// ---- events -------------------------------------------------------------------------------------
static u32 gpe_base[2], gpe_len[2], gpe_first[2];
static node *gpe_do[256];
static bool reduced;

static u32 block(int at, int at_long) {
    u32 v = word(at);
    if (!v && word(at_long + 4) < 0x10000 && facp && *(u32 *)(facp + 4) > (u32)at_long && facp[at_long] == 1)
        v = word(at_long + 4);
    return v;
}

static void gpe_enable(int n, bool on) {
    for (int k = 0; k < 2; k++) {
        int i = n - gpe_first[k], half = gpe_len[k] / 2;
        if (!gpe_base[k] || i < 0 || i >= half * 8) continue;
        u32 p = gpe_base[k] + half + i / 8;
        out(p - half, 1, 1 << (i % 8));  // what has come before does not count
        out(p, 1, on ? in(p, 1) | 1 << (i % 8) : in(p, 1) & ~(1u << (i % 8)));
    }
}

static void events_on(void) {
    u32 flags = word(112), pm1 = block(56, 148), len = facp ? facp[88] : 0, ctl = block(64, 172);
    reduced = !facp || flags >> 20 & 1 || !pm1;
    if (reduced) return;
    if (!(in(ctl, 2) & 1) && word(48) && facp[52]) {  // the firmware hands over
        out(word(48), 1, facp[52]);
        for (int i = 0; i < 300 && !(in(ctl, 2) & 1); i++) usleep(10000);
        if (!(in(ctl, 2) & 1)) printf("acpi: the firmware does not hand over\n");
    }
    gpe_base[0] = block(80, 220), gpe_len[0] = facp[92];
    gpe_base[1] = block(84, 232), gpe_len[1] = facp[93], gpe_first[1] = facp[94];
    for (int k = 0; k < 2; k++)
        for (u32 i = 0; gpe_base[k] && i < gpe_len[k] / 2; i++) out(gpe_base[k] + gpe_len[k] / 2 + i, 1, 0);
    out(pm1, 2, 0xFFFF);
    out(pm1 + len / 2, 2, (flags & 1 << 4 ? 0 : 0x100) | (flags & 1 << 5 ? 0 : 0x200) | 0x20);
    static bool wakes[256];
    for (node *n = &aml_root; (n = aml_next(n, &aml_root));) {  // those that only wake the computer stay off
        if (memcmp(n->name, "_PRW", 4)) continue;
        obj *o = aml_eval(n, NULL, 0, NULL), *e = aml_at(o, 0);
        if (e && e->type == AML_INT && e->i < 256) wakes[e->i] = true;
        aml_put(e);
        aml_put(o);
    }
    node *g = aml_child(&aml_root, "_GPE");
    for (node *n = g ? g->child : NULL; n; n = n->next) {
        unsigned nr;
        if (n->name[0] != '_' || (n->name[1] != 'L' && n->name[1] != 'E') || !n->o || n->o->type != AML_METHOD)
            continue;
        char hex[3] = { n->name[2], n->name[3], 0 };
        if (sscanf(hex, "%x", &nr) != 1) continue;
        gpe_do[nr] = n;
        if (!wakes[nr] && (int)nr != ec.gpe) gpe_enable(nr, true);
    }
    if (ec.there && ec.gpe >= 0) gpe_enable(ec.gpe, true);
}

static void press(int key) {  // like a key of the keyboard
    int f = open("/dev/input/events", O_WRONLY);
    struct vx_input e[2] = { { .type = VX_KEY, .code = key, .value = 1 }, { .type = VX_KEY, .code = key, .value = 0 } };
    for (int i = 0; f >= 0 && i < 2; i++) write(f, &e[i], sizeof(e[i]));
    if (f >= 0) close(f);
}

static void ec_ask(void) {  // what the embedded controller has to say
    for (int i = 0; i < 32 && (ec.asks || in(ec.cmd, 1) & 0x20); i++) {
        ec.asks = false;
        int q = ec_do(0x84, -1, -1);
        char m[8];
        if (q <= 0) return;
        snprintf(m, sizeof(m), "_Q%02X", q);
        if (verbose) printf("event %s\n", m);
        aml_put(aml_eval(ec.n, m, 0, NULL));
    }
}

static void events(void) {
    u32 pm1 = block(56, 148), half = facp ? facp[88] / 2 : 0;
    for (int round = 0; round < 20 && !reduced; round++) {
        bool any = false;
        u32 s = in(pm1, 2) & in(pm1 + half, 2);
        if (s) {
            out(pm1, 2, s);
            any = true;
            if (s & 0x100) press(116);
            if (s & 0x200) press(142);
        }
        for (int k = 0; k < 2; k++)
            for (u32 i = 0; gpe_base[k] && i < gpe_len[k] / 2; i++) {
                u8 b = in(gpe_base[k] + i, 1) & in(gpe_base[k] + gpe_len[k] / 2 + i, 1);
                for (int bit = 0; bit < 8; bit++) {
                    int n = gpe_first[k] + i * 8 + bit;
                    if (!(b >> bit & 1) || n > 255) continue;
                    any = true;
                    bool edge = n == ec.gpe || (gpe_do[n] && gpe_do[n]->name[1] == 'E');
                    if (edge) out(gpe_base[k] + i, 1, 1 << bit);
                    if (n == ec.gpe) ec.asks = true, ec_ask();
                    else if (gpe_do[n]) aml_put(aml_eval(gpe_do[n], NULL, 0, NULL));
                    else gpe_enable(n, false);
                    if (!edge) out(gpe_base[k] + i, 1, 1 << bit);
                }
            }
        if (!any) break;
    }
}

// ---- battery, mains and lid ---------------------------------------------------------------------
static node *cells[4], *mains, *lid, *button;
static int ncells;
struct battery {
    u64 design, full, left, rate;
    int state, cycles;
    char model[32];
};

static u64 number_at(obj *o, u32 i) {
    obj *e = aml_at(o, i);
    u64 v = e && e->type == AML_INT ? (u32)e->i : 0;
    aml_put(e);
    return v == 0xFFFFFFFF ? 0 : v;
}

static bool battery(node *n, struct battery *b) {
    static struct {
        node *n;
        struct battery b;
    } known[4];
    memset(b, 0, sizeof(*b));
    int s = acpi_status(n), k = 0;
    if (!(s & 1) || !(s & 16)) return false;
    while (k < 3 && known[k].n && known[k].n != n) k++;
    static int age;
    static bool no_long;
    if (known[k].n != n || !known[k].b.full || ++age % 32 == 0) {
        bool longer = aml_child(n, "_BIX") && !no_long;
        obj *i = aml_eval(n, longer ? "_BIX" : "_BIF", 0, NULL);
        if (!i && longer) i = aml_eval(n, "_BIF", 0, NULL), longer = false, no_long = true;
        if (!i || i->type != AML_PKG) return aml_put(i), false;
        known[k].n = n;
        known[k].b.design = number_at(i, 1 + longer);
        known[k].b.full = number_at(i, 2 + longer);
        known[k].b.cycles = longer ? number_at(i, 8) : 0;
        obj *m = aml_at(i, longer ? 16 : 9);
        if (m && m->type == AML_STR)
            for (u32 c = 0, o = 0; c < m->b.len && o < sizeof(b->model) - 1; c++)
                if (m->b.p[c] > 32 && m->b.p[c] < 127) known[k].b.model[o++] = m->b.p[c];
        aml_put(m);
        aml_put(i);
    }
    *b = known[k].b;
    obj *t = aml_eval(n, "_BST", 0, NULL);
    if (!t || t->type != AML_PKG) return aml_put(t), false;
    b->state = number_at(t, 0);
    b->rate = number_at(t, 1);
    b->left = number_at(t, 2);
    aml_put(t);
    if (!b->full) b->full = b->design;
    return b->full != 0;
}

static void publish(void) {
    static char seen[600];
    char t[600];
    int k = 0;
    u64 v = 1, full = 0, left = 0, rate = 0, design = 0;
    int state = 0, have = 0, cycles = 0;
    char model[32] = "";
    if (mains) aml_int(mains, "_PSR", &v);
    for (int i = 0; i < ncells; i++) {
        struct battery b;
        if (!battery(cells[i], &b)) continue;
        have++;
        full += b.full, left += MIN(b.left, b.full), rate += b.rate, design += b.design, state |= b.state;
        cycles = MAX(cycles, b.cycles);
        if (!*model) strcpy(model, b.model);
    }
    k += snprintf(t + k, sizeof(t) - k, "ac %d\n", v != 0);
    if (have) {
        int percent = (left * 100 + full / 2) / full;
        const char *s = state & 1 ? "discharging" : state & 2 ? "charging" : percent >= 95 ? "full" : "idle";
        int minutes = !rate || !(state & 3) ? 0 : (int)(state & 1 ? left * 60 / rate : (full - left) * 60 / rate);
        k += snprintf(t + k, sizeof(t) - k, "battery %d %s %d\n", percent, s, minutes > 6000 ? 0 : minutes);
        if (design) k += snprintf(t + k, sizeof(t) - k, "health %d %d\n", (int)MIN(full * 100 / design, 100), cycles);
        if (*model) k += snprintf(t + k, sizeof(t) - k, "model %s\n", model);
    }
    if (lid) {
        u64 open_ = 1;
        aml_int(lid, "_LID", &open_);
        k += snprintf(t + k, sizeof(t) - k, "lid %d\n", open_ != 0);
    }
    if (!strcmp(t, seen)) return;
    strcpy(seen, t);
    int f = open("/run/power.new", O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0644);
    if (f < 0) return;
    write(f, t, k);
    close(f);
    rename("/run/power.new", "/run/power");
}

static void answers(void) {  // to what the firmware has told while its methods ran
    bool news = false;
    for (int i = 0; i < ntold; i++) {
        node *n = told[i].n;
        u32 w = told[i].what;
        if (verbose) printf("notify %.4s %x\n", n->name, w);
        if (acpi_is(n, "PNP0C0C") && w == 0x80) press(116);
        else if (acpi_is(n, "PNP0C0E") && w == 0x80) press(142);
        else if (w == 0x86 && !acpi_is(n, "PNP0C09")) press(225);  // brightness, on the screen's device
        else if (w == 0x87 && !acpi_is(n, "PNP0C09")) press(224);
        else news = true;
    }
    ntold = 0;
    if (news) publish();
}

static void find(void) {
    for (node *n = NULL; ncells < 4 && (n = acpi_find(n, "PNP0C0A"));) cells[ncells++] = n;
    mains = acpi_find(NULL, "ACPI0003");
    lid = acpi_find(NULL, "PNP0C0D");
    button = acpi_find(NULL, "PNP0C0C");
}

static int show(const char *path) {
    char b[4096];
    FILE *f = fopen(path, "r");
    size_t n = f ? fread(b, 1, sizeof(b), f) : 0;
    if (f) fclose(f);
    fwrite(b, 1, n, stdout);
    return !f;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc == 2 && !strcmp(argv[1], "show")) return show("/run/acpi") | show("/run/power");
    verbose = argc > 1 && !strcmp(argv[1], "try");
    if (argc > 1 && !verbose && (argc != 3 || strcmp(argv[1], "save")))
        return puts("usage: vacpi show|try|save DIR"), 2;
    dev = open("/dev/acpi", O_RDONLY | O_CLOEXEC);
    if (dev < 0 && argc > 1) return perror("/dev/acpi"), 1;
    if (dev < 0) return 0;
    if (argc == 3 && !strcmp(argv[1], "save")) return save(argv[2]);
    if (!load()) return 0;
    acpi_start();
    find();
    struct vx_i2c_hid w[16];
    int n = acpi_pads(w, 16, false);
    FILE *f = verbose ? stdout : fopen("/run/acpi", "w");
    if (!f) return 1;
    for (int i = 0; i < n; i++) {
        int e = verbose ? 0 : ioctl(dev, VXACPI_PAD, &w[i]) ? errno : 0;
        char t[300];
        snprintf(t, sizeof(t),
            "%s at address 0x%x of the I2C controller at 0x%llx, register 0x%x, pin %d, interrupt %d%s%s\n", w[i].name,
            w[i].address, (unsigned long long)w[i].regs, w[i].descriptor, w[i].pins ? w[i].pin : -1, w[i].news,
            e ? ": " : "", e ? strerror(e) : "");
        fputs(t, f);
        if (e) printf("acpi: %s", t);
    }
    if (!n) fputs("no devices with HID over I2C\n", f);
    fprintf(f, "embedded controller %s, batteries %d, lid %s\n", ec.there ? "yes" : "no", ncells, lid ? "yes" : "no");
    if (!verbose) fclose(f);
    if (verbose) {
        struct battery b;
        for (int i = 0; i < ncells; i++)
            if (battery(cells[i], &b))
                printf("battery %.31s: %llu of %llu, %llu when new, state %d, %llu per hour\n", b.model,
                    (unsigned long long)b.left, (unsigned long long)b.full, (unsigned long long)b.design, b.state,
                    (unsigned long long)b.rate);
        return 0;
    }
    events_on();
    publish();
    if (reduced && !ncells) return 0;
    for (;;) {
        struct pollfd p = { dev, POLLIN, 0 };
        u32 v;
        events();
        answers();
        int r = poll(&p, 1, ncells ? 20000 : -1);
        if (r > 0) read(dev, &v, sizeof(v));
        else publish();
    }
}
