// SPDX-License-Identifier: GPL-3.0-or-later
// System Monitor: what the processor, memory, disks and network are doing, and which processes do it.
#include "apps.h"
#include <arpa/inet.h>
#include <sys/resource.h>

enum { N = 90 };

static struct hist {
    float v[N];
} h_cpu, h_mem, h_rx, h_tx, h_rd, h_wr;

static float cores[64];
static int at, got;
static struct vx_sysstat s0, s1;
static double t0;

static struct proc {
    struct vx_procinfo i;
    float cpu;
} *P1, *P0;

static int n1, n0, sort_by = 3, tab, sel_pid, ask, mine_only;
static bool up;
static struct scroll s_proc, s_store, s_net;
static char find[48];
static struct vx_netif nif[16], nif0[16];
static int nn;
static double nt;

static float per_s(u64 a, u64 b, double dt) { return b > a && dt > 0 ? (b - a) / dt : 0; }

static int by(const void *a, const void *b) {
    const struct proc *x = a, *y = b;
    int r = 0;
    switch (sort_by) {
    case 0: r = strcasecmp(x->i.name, y->i.name); break;
    case 1: r = x->i.pid - y->i.pid; break;
    case 2: r = (int)x->i.uid - (int)y->i.uid; break;
    case 3: r = x->cpu < y->cpu ? 1 : x->cpu > y->cpu ? -1 : 0; break;
    case 4: r = x->i.rss < y->i.rss ? 1 : x->i.rss > y->i.rss ? -1 : 0; break;
    case 5: r = y->i.threads - x->i.threads; break;
    case 6: r = x->i.cpu_ns < y->i.cpu_ns ? 1 : x->i.cpu_ns > y->i.cpu_ns ? -1 : 0; break;
    }
    if (!r) return x->i.pid - y->i.pid;
    return up ? -r : r;
}

static void sample(void) {
    static struct vx_procinfo buf[1024];
    double t = now_s(), dt = t - t0;
    if (got && dt < 0.95) return;
    t0 = t;
    s0 = s1;
    if (vx_sysstat(&s1)) memset(&s1, 0, sizeof(s1));
    int k = got ? (at + 1) % N : 0;
    at = k;
    u64 busy = 0, all = 0;
    for (u32 i = 0; i < MIN(s1.ncpu, 64u); i++) {
        u64 b = s1.cpu[i].busy_ns - s0.cpu[i].busy_ns, a = b + s1.cpu[i].idle_ns - s0.cpu[i].idle_ns;
        busy += b;
        all += a;
        cores[i] = got && a ? (float)b / a : 0;
    }
    float total = got && all ? (float)busy / all : 0;
    h_cpu.v[k] = total * 100;
    h_mem.v[k] = s1.mem_total ? 100.0f * (s1.mem_total - s1.mem_free - s1.mem_cached) / s1.mem_total : 0;
    if (got) {
        h_rx.v[k] = per_s(s0.net_rx, s1.net_rx, dt);
        h_tx.v[k] = per_s(s0.net_tx, s1.net_tx, dt);
        h_rd.v[k] = per_s(s0.disk_read, s1.disk_read, dt);
        h_wr.v[k] = per_s(s0.disk_write, s1.disk_write, dt);
    }
    struct proc *o = P0;
    P0 = P1;
    n0 = n1;
    P1 = o;
    int n = vx_proclist(buf, LEN(buf));
    n = MAX(n, 0);
    P1 = realloc(P1, (n + 1) * sizeof(*P1));
    n1 = n;
    double cap = dt * 1e9 * MAX(s1.ncpu, 1u);
    for (int i = 0; i < n; i++) {
        P1[i] = (struct proc){ .i = buf[i] };
        for (int j = 0; j < n0; j++)
            if (P0[j].i.pid == buf[i].pid && P0[j].i.start_ns == buf[i].start_ns) {
                if (buf[i].cpu_ns > P0[j].i.cpu_ns) P1[i].cpu = 100.0 * (buf[i].cpu_ns - P0[j].i.cpu_ns) / cap;
                break;
            }
    }
    qsort(P1, n1, sizeof(*P1), by);
    if (tab == 3) {
        memcpy(nif0, nif, sizeof(nif));
        nn = vx_netcfg(VX_NET_LIST, nif, LEN(nif));
        nn = MAX(nn, 0);
        nt = dt;
    }
    got++;
}

static float peak(const struct hist *a, const struct hist *b, float least) {
    float m = least;
    for (int i = 0; i < N; i++) m = MAX(m, MAX(a->v[i], b ? b->v[i] : 0));
    float p = powf(2, ceilf(log2f(m)));
    return p;
}

static const char *rate(float v) { return sfmt("%s/s", size_str(v)); }

static struct rect panel(
    struct ui *u, struct rect r, const char *ic, const char *name, const char *big, const char *small) {
    card(u, r);
    r = inset(r, 16);
    struct rect t = cut_top(&r, 22);
    icon(u->c, ic, R(t.x, t.y + 2, 18, 18), T.accent);
    text_in(u->c, R(t.x + 28, t.y, t.w - 28, 22), A_LEFT, F_MED, T.fs, name, T.dim);
    t = cut_top(&r, 36);
    float w = text_in(u->c, t, A_LEFT, F_BOLD, 24, big, T.text);
    (void)w;
    text_in(u->c, R(t.x, t.y + 6, t.w, 28), A_RIGHT, F_REG, T.fs - 1, small, T.dim);
    cut_top(&r, 8);
    return r;
}

static void key(struct ui *u, float x, float y, color c, const char *name, const char *v) {
    round_fill(u->c, R(x, y + 6, 9, 9), 3, c);
    text(u->c, F_REG, T.fs - 1, x + 15, y + 3, name, T.dim);
    text(u->c, F_MED, T.fs - 1, x + 15 + text_w(F_REG, T.fs - 1, name) + 7, y + 3, v, T.text);
}

static void overview(struct ui *u, struct rect r) {
    float w = (r.w - 14) / 2, h = (r.h - 14 - 34) / 2;
    struct rect a = R(r.x, r.y, w, h), b = R(r.x + w + 14, r.y, w, h), c = R(r.x, r.y + h + 14, w, h),
                d = R(r.x + w + 14, r.y + h + 14, w, h);
    char x[64], y[96];
    snprintf(x, sizeof(x), "%.0f %%", h_cpu.v[at]);
    snprintf(y, sizeof(y), "%u processor%s", s1.ncpu, s1.ncpu == 1 ? "" : "s");
    struct rect g = panel(u, a, "cpu", "Processor", x, y);
    struct rect bars = cut_bottom(&g, 26);
    cut_bottom(&g, 8);
    graph(u, g, h_cpu.v, N, at + 1, 100, T.accent);
    int nc = MIN(MAX(s1.ncpu, 1u), 64u);
    float bw = (bars.w + 4) / nc - 4;
    for (int i = 0; i < nc; i++) {
        struct rect q = R(bars.x + i * (bw + 4), bars.y, bw, 26);
        round_fill(u->c, q, 4, T.field);
        float v = ui_anim(u, 7000 + i, cores[i], 9);
        struct box k = clip_to(u->c, R(q.x, q.y + q.h * (1 - v), q.w, q.h * v));
        round_fill(u->c, q, 4, alpha(T.accent, 0.85f));
        u->c->clip = k;
        if (bw > 34) text_in(u->c, q, A_CENTER, F_MED, 10.5f, sfmt("%.0f %%", cores[i] * 100), T.text);
    }
    u64 used = s1.mem_total - s1.mem_free - s1.mem_cached;
    snprintf(x, sizeof(x), "%s", size_str(used));
    snprintf(y, sizeof(y), "of %s", size_str(s1.mem_total));
    g = panel(u, b, "memory", "Memory", x, y);
    struct rect leg = cut_bottom(&g, 40), bar = cut_bottom(&g, 14);
    cut_bottom(&g, 8);
    graph(u, g, h_mem.v, N, at + 1, 100, T.good);
    const color C[4] = { T.accent, T.warn, T.good, T.field };
    u64 kern = MIN(s1.mem_kernel, used), part[4] = { used - kern, kern, s1.mem_cached, s1.mem_free };
    static const char *const L[4] = { "Programs", "System", "Cache", "Free" };
    round_fill(u->c, bar, 5, T.field);
    struct box k = clip_to(u->c, bar);
    float px = bar.x;
    for (int i = 0; i < 3 && s1.mem_total; i++) {
        float q = bar.w * part[i] / s1.mem_total;
        fill(u->c, R(px, bar.y, MAX(q - 1, 0), bar.h), C[i]);
        px += q;
    }
    u->c->clip = k;
    for (int i = 0; i < 4; i++)
        key(u, leg.x + (i % 2) * leg.w / 2, leg.y + 4 + i / 2 * 18, C[i], L[i], size_str(part[i]));
    float m = peak(&h_rx, &h_tx, 4096);
    snprintf(x, sizeof(x), "%s", rate(h_rx.v[at]));
    snprintf(y, sizeof(y), "scale %s", rate(m));
    g = panel(u, c, "globe", "Network", x, y);
    leg = cut_bottom(&g, 22);
    graph(u, g, h_rx.v, N, at + 1, m, T.accent);
    graph(u, g, h_tx.v, N, at + 1, m, T.warn);
    key(u, leg.x, leg.y + 4, T.accent, "Received", size_str(s1.net_rx));
    key(u, leg.x + leg.w / 2, leg.y + 4, T.warn, "Sent", size_str(s1.net_tx));
    m = peak(&h_rd, &h_wr, 65536);
    snprintf(x, sizeof(x), "%s", rate(h_rd.v[at] + h_wr.v[at]));
    snprintf(y, sizeof(y), "scale %s", rate(m));
    g = panel(u, d, "disk", "Disks", x, y);
    leg = cut_bottom(&g, 22);
    graph(u, g, h_rd.v, N, at + 1, m, T.good);
    graph(u, g, h_wr.v, N, at + 1, m, T.bad);
    key(u, leg.x, leg.y + 4, T.good, "Read", size_str(s1.disk_read));
    key(u, leg.x + leg.w / 2, leg.y + 4, T.bad, "Written", size_str(s1.disk_write));
    u64 s = s1.uptime_ns / 1000000000ull;
    char z[64] = "";
    if (s1.zram_orig) snprintf(z, sizeof(z), "    %s of memory compressed to ", size_str(s1.zram_orig));
    struct rect f = R(r.x, r.y + r.h - 26, r.w, 26);
    text_in(u->c, f, A_LEFT, F_REG, T.fs - 1,
        sfmt("Running for %s%02llu:%02llu:%02llu    %u processes, %u threads%s%s",
            s >= 86400 ? sfmt("%llu d ", (unsigned long long)(s / 86400)) : "", (unsigned long long)(s / 3600 % 24),
            (unsigned long long)(s / 60 % 60), (unsigned long long)(s % 60), s1.nproc, s1.nthread, z,
            *z ? size_str(s1.zram_comp) : ""),
        T.dim);
}

// ---- processes ----------------------------------------------------------------------------------
static const char *user_of(u32 uid) {
    static struct {
        u32 uid;
        char n[32];
    } c[16];
    static int n;
    for (int i = 0; i < n; i++)
        if (c[i].uid == uid) return c[i].n;
    struct passwd *p = getpwuid(uid);
    int i = n < LEN(c) ? n++ : 0;
    c[i].uid = uid;
    snprintf(c[i].n, 32, "%s", p ? p->pw_name : sfmt("%u", uid));
    return c[i].n;
}

static struct proc *proc_of(int pid) {
    for (int i = 0; i < n1; i++)
        if (P1[i].i.pid == pid) return &P1[i];
    return NULL;
}

static void send_sig(int sig, const char *done) {
    struct proc *p = proc_of(sel_pid);
    if (!p) return;
    char nm[40];
    snprintf(nm, sizeof(nm), "%s", p->i.name);
    if (!kill(sel_pid, sig)) say(sfmt("%s %s.", nm, done), false);
    else
        say(errno == EPERM ? sfmt("%s belongs to %s. Only its owner can do that.", nm, user_of(p->i.uid))
                           : strerror(errno),
            true);
    t0 = 0;
}

static const char *const HEAD[] = { "Name", "PID", "User", "CPU", "Memory", "Threads", "Time" };

static void processes(struct ui *u, struct rect r) {
    struct rect t = cut_top(&r, 34);
    struct proc *sp = proc_of(sel_pid);
    if (!sp) sel_pid = 0;
    if (button(u, cut_right(&t, 120), "close|End process", sp ? B_DANGER : B_OFF)) ask = 1;
    cut_right(&t, 12);
    struct rect cb = cut_right(&t, 130);
    checkbox(u, R(cb.x, cb.y + 3, cb.w, 28), "Only mine", &mine_only);
    cut_right(&t, 12);
    textbox(u, t, find, sizeof(find), "Search by name or number", 0);
    cut_top(&r, 10);
    card(u, r);
    struct rect hd = cut_top(&r, 32);
    const float W[] = { 0, 70, 96, 76, 96, 74, 86 };
    float x[8];
    x[7] = r.x + r.w - 20;
    for (int i = 6; i > 0; i--) x[i] = x[i + 1] - W[i];
    x[0] = r.x + 14;
    for (int i = 0; i < 7; i++) {
        struct rect c = R(x[i], hd.y, x[i + 1] - x[i], 32);
        int h = ui_hit(u, 800 + i, c);
        if (h & H_CLICK) {
            if (sort_by == i) up = !up;
            else {
                sort_by = i;
                up = false;
            }
            qsort(P1, n1, sizeof(*P1), by);
        }
        bool on = sort_by == i;
        float tw = text_w(F_MED, T.fs - 1, HEAD[i]);
        text_in(u->c, inset2(c, 6, 0), i && i != 2 ? A_RIGHT : A_LEFT, on ? F_BOLD : F_MED, T.fs - 1, HEAD[i],
            on ? T.accent
                : h & H_HOVER ? T.text
                              : T.dim);
        if (on)
            icon(u->c, up ? "chevron-up" : "chevron-down",
                R(i && i != 2 ? c.x + c.w - tw - 24 : c.x + tw + 10, c.y + 10, 12, 12), T.accent);
    }
    fill(u->c, R(r.x, r.y - 1 / u->c->s, r.w, 1 / u->c->s), T.line);
    cut_bottom(&r, 6);
    struct rect c = scroll_begin(u, r, &s_proc);
    int k = 0;
    u32 me = getuid();
    int nsel = -1, sel_row = -1, list[1024];
    for (int i = 0; i < n1; i++) {
        struct proc *p = &P1[i];
        if ((mine_only && p->i.uid != me) ||
            (*find && !strcasestr(p->i.name, find) && strcmp(sfmt("%d", p->i.pid), find)))
            continue;
        if (k < LEN(list)) list[k] = p->i.pid;
        if (p->i.pid == sel_pid) sel_row = k;
        struct rect w = R(c.x + 6, c.y + k++ * 32, c.w - 20, 31);
        if (w.y > r.y + r.h || w.y + 32 < r.y) continue;
        int h = list_row(u, w, (void *)(uintptr_t)(p->i.pid + 100000), p->i.pid == sel_pid);
        if (h & (H_PRESS | H_RCLICK)) {
            sel_pid = p->i.pid;
            u->focus = 0;
        }
        if (h & H_RCLICK) menu_open(u, "proc");
        const struct app *a = app_find(p->i.name);
        struct rect ic = R(x[0] + 4, w.y + 6, 19, 19);
        if (a) app_icon(u->c, a->id, ic);
        else icon(u->c, p->i.flags & 1 ? "cpu" : p->i.uid ? "terminal" : "gear", ic, T.dim);
        text_in(u->c, R(x[0] + 32, w.y, x[1] - x[0] - 36, 31), A_LEFT, F_MED, T.fs - 0.5f, a ? a->name : p->i.name,
            p->i.state == 'T' ? T.warn : T.text);
        struct {
            const char *s;
            color col;
        } V[6] = { { sfmt("%d", p->i.pid), T.dim }, { user_of(p->i.uid), T.dim },
            { p->cpu < 0.05f ? "0" : sfmt("%.1f %%", p->cpu),
                p->cpu > 25      ? T.bad
                    : p->cpu > 5 ? T.warn
                                 : T.text },
            { p->i.rss ? size_str(p->i.rss) : "0", T.text }, { sfmt("%d", p->i.threads), T.dim }, { "", T.dim } };
        for (int j = 0; j < 6; j++) {
            char b[32];
            u64 ms = p->i.cpu_ns / 1000000;
            if (j == 5)
                snprintf(b, sizeof(b), ms >= 3600000 ? "%llu:%02llu:%02llu" : "%llu:%02llu.%02llu",
                    (unsigned long long)(ms >= 3600000 ? ms / 3600000 : ms / 60000),
                    (unsigned long long)(ms >= 3600000 ? ms / 60000 % 60 : ms / 1000 % 60),
                    (unsigned long long)(ms >= 3600000 ? ms / 1000 % 60 : ms / 10 % 100));
            text_in(u->c, R(x[j + 1] + 6, w.y, W[j + 1] - 12, 31), j == 1 ? A_LEFT : A_RIGHT, F_REG, T.fs - 0.5f,
                j == 5 ? b : V[j].s, V[j].col);
        }
    }
    scroll_end(u, r, &s_proc, k * 32);
    if (!k) caption(u, R(r.x, r.y + 30, r.w, 20), "No process matches.", A_CENTER);
    if (!u->typing && k) {
        if (ui_key(u, 0, KEY_DOWN)) nsel = MIN(sel_row + 1, k - 1);
        if (ui_key(u, 0, KEY_UP)) nsel = MAX(sel_row - 1, 0);
        if (nsel >= 0) {
            sel_pid = list[nsel];
            float y = nsel * 32;
            if (y < s_proc.to) s_proc.to = y;
            if (y + 32 > s_proc.to + r.h) s_proc.to = y + 32 - r.h;
        }
        if (sel_pid && ui_key(u, 0, KEY_DELETE)) ask = 1;
    }
    sp = proc_of(sel_pid);
    int m = menu(u, "proc",
        sp && sp->i.state == 'T'
            ? "close:End\tDelete|zap:End at once|-|play:Continue|-|chevron-up:Higher priority|chevron-down:Lower priority|-|copy:Copy the number"
            : "close:End\tDelete|zap:End at once|-|pause:Pause|-|chevron-up:Higher priority|chevron-down:Lower priority|-|copy:Copy the number");
    if (m == 0) ask = 1;
    else if (m == 1) ask = 2;
    else if (m == 3) {
        bool st = sp && sp->i.state == 'T';
        send_sig(st ? SIGCONT : SIGSTOP, st ? "continues" : "is paused");
    } else if ((m == 5 || m == 6) && sp) {
        int v = CLAMP(sp->i.nice + (m == 5 ? -5 : 5), -20, 19);
        if (setpriority(0, sel_pid, v))
            say(m == 5 ? "Only the administrator can raise a priority." : strerror(errno), true);
        else say(sfmt("%s now has priority %d.", sp->i.name, v), false);
    } else if (m == 8) clipboard_set(sfmt("%d", sel_pid), -1);
    if (ask && sp) {
        int q = confirm(u, ask == 1 ? sfmt("End “%s”?", sp->i.name) : sfmt("End “%s” at once?", sp->i.name),
            ask == 1 ? "The program is asked to stop. Work that is not saved may be lost."
                     : "The program is stopped without a chance to save anything.",
            "End", "Cancel", B_DANGER);
        if (q == 1) send_sig(ask == 1 ? SIGTERM : SIGKILL, "was ended");
        if (q) ask = 0;
    } else ask = 0;
}

// ---- storage and network ------------------------------------------------------------------------
static void storage(struct ui *u, struct rect r) {
    struct rect c = scroll_begin(u, r, &s_store);
    float y = c.y;
    static char b[8192];
    int f = open("/proc/mounts", O_RDONLY | O_CLOEXEC);
    ssize_t n = f < 0 ? 0 : read(f, b, sizeof(b) - 1);
    if (f >= 0) close(f);
    b[MAX(n, 0)] = 0;
    char *s;
    text_in(u->c, R(c.x, y, c.w, 24), A_LEFT, F_BOLD, T.fs + 1, "File systems", T.text);
    y += 32;
    for (char *l = strtok_r(b, "\n", &s); l; l = strtok_r(NULL, "\n", &s)) {
        char dev[128], at_[160], ty[32];
        struct statvfs v;
        if (sscanf(l, "%127s %159s %31s", dev, at_, ty) != 3 || !strcmp(ty, "proc") || !strcmp(ty, "sysfs") ||
            !strcmp(ty, "devtmpfs") || statvfs(at_, &v) || !v.f_blocks)
            continue;
        double all = (double)v.f_blocks * v.f_frsize, fr = (double)v.f_bavail * v.f_frsize,
               us = all - (double)v.f_bfree * v.f_frsize;
        bool mem = !strcmp(ty, "tmpfs");
        if (mem && strcmp(at_, "/")) continue;
        bool ro = v.f_flag & ST_RDONLY || fr == 0;
        struct rect k = R(c.x, y, c.w - 14, 74);
        y += 84;
        card(u, k);
        icon(u->c,
            mem ? "memory"
                : !strncmp(at_, "/run/media", 10) ? "usb"
                : !strcmp(at_, "/packs/lang")     ? "code"
                                                  : "disk",
            R(k.x + 18, k.y + 24, 26, 26), T.accent);
        const char *nm = !strcmp(at_, "/") ? mem ? "Live session (in memory)" : "VectraOS"
            : !strcmp(at_, "/system")      ? "System image"
            : !strcmp(at_, "/packs/lang")  ? "Programming languages"
                                           : base_name(at_);
        text_in(u->c, R(k.x + 62, k.y + 10, k.w - 260, 20), A_LEFT, F_BOLD, T.fs, nm, T.text);
        text_in(u->c, R(k.x + 62 + text_w(F_BOLD, T.fs, nm) + 10, k.y + 10, k.w - 260, 20), A_LEFT, F_REG, T.fs - 1.5f,
            sfmt("%s, %s", at_, ty), T.dim);
        text_in(u->c, R(k.x + k.w - 230, k.y + 10, 214, 20), A_RIGHT, F_MED, T.fs - 0.5f,
            ro ? sfmt("%s, read only", size_str(all)) : sfmt("%s free", size_str(fr)), T.dim);
        float q = clampf(us / all, 0, 1);
        struct rect g = R(k.x + 62, k.y + 40, k.w - 78, 8);
        round_fill(u->c, g, 4, T.field);
        round_fill(u->c, R(g.x, g.y, MAX(g.w * q, 8), 8), 4, !ro && q > 0.92f ? T.bad : ro ? T.faint : T.accent);
        text_in(u->c, R(k.x + 62, k.y + 50, 300, 18), A_LEFT, F_REG, T.fs - 2, sfmt("%s of ", size_str(us)), T.dim);
        text_in(u->c, R(k.x + 62 + text_w(F_REG, T.fs - 2, sfmt("%s of ", size_str(us))), k.y + 50, 300, 18), A_LEFT,
            F_REG, T.fs - 2, size_str(all), T.dim);
    }
    scroll_end(u, r, &s_store, y - c.y);
}

static void network(struct ui *u, struct rect r) {
    static const char *const ST[] = { "", "open", "opening", "answering", "closing", "closing", "closed", "closed",
        "ending", "ending", "waiting", "closing" };
    struct rect c = scroll_begin(u, r, &s_net);
    float y = c.y;
    text_in(u->c, R(c.x, y, c.w, 24), A_LEFT, F_BOLD, T.fs + 1, "Connections of this computer", T.text);
    y += 32;
    int n = 0;
    for (int i = 0; i < nn; i++) {
        struct vx_netif *a = &nif[i], *o = NULL;
        if (a->loopback) continue;
        for (int j = 0; j < LEN(nif0); j++)
            if (!strcmp(nif0[j].name, a->name)) o = &nif0[j];
        struct rect k = R(c.x, y, c.w - 14, 78);
        y += 88;
        n++;
        card(u, k);
        icon(u->c, "ethernet", R(k.x + 18, k.y + 24, 28, 28), a->link ? T.accent : T.faint);
        u8 *p = (u8 *)&a->ip, *g = (u8 *)&a->gateway;
        text_in(u->c, R(k.x + 64, k.y + 12, 300, 20), A_LEFT, F_BOLD, T.fs, a->name, T.text);
        text_in(u->c, R(k.x + 64 + text_w(F_BOLD, T.fs, a->name) + 10, k.y + 12, 300, 20), A_LEFT, F_REG, T.fs - 1,
            sfmt("%s, %02x:%02x:%02x:%02x:%02x:%02x", a->driver, a->mac[0], a->mac[1], a->mac[2], a->mac[3], a->mac[4],
                a->mac[5]),
            T.dim);
        text_in(u->c, R(k.x + 64, k.y + 40, 380, 20), A_LEFT, F_REG, T.fs,
            !a->link ? "No cable"
                : a->ip
                ? sfmt("Address %d.%d.%d.%d, router %d.%d.%d.%d", p[0], p[1], p[2], p[3], g[0], g[1], g[2], g[3])
                : "Waiting for an address",
            T.text);
        float rx = o && nt > 0 ? per_s(o->rx, a->rx, nt) : 0, tx = o && nt > 0 ? per_s(o->tx, a->tx, nt) : 0;
        key(u, k.x + k.w - 190, k.y + 14, T.accent, "Down", rate(rx));
        key(u, k.x + k.w - 190, k.y + 40, T.warn, "Up", rate(tx));
    }
    if (!n) {
        card(u, R(c.x, y, c.w - 14, 60));
        text_in(u->c, R(c.x + 20, y, c.w - 40, 60), A_LEFT, F_REG, T.fs,
            "No network adapter was found. A phone with USB tethering works on every computer.", T.dim);
        y += 70;
    }
    static struct vx_conn cn[256];
    int m = vx_netcfg(VX_NET_CONNS, cn, LEN(cn));
    m = MAX(m, 0);
    y += 8;
    text_in(u->c, R(c.x, y, c.w, 24), A_LEFT, F_BOLD, T.fs + 1, "Open sockets", T.text);
    y += 30;
    if (m) {
        struct rect k = R(c.x, y, c.w - 14, m * 28 + 40);
        card(u, k);
        const char *H[4] = { "Protocol", "Here", "There", "State" };
        const float X
        [4] = { 18, 120, 330, 560 };
        for (int i = 0; i < 4; i++)
            text_in(u->c, R(k.x + X[i], k.y + 6, 180, 24), A_LEFT, F_MED, T.fs - 1, H[i], T.dim);
        for (int i = 0; i < m; i++) {
            float z = k.y + 34 + i * 28;
            u8 *a = (u8 *)&cn[i].laddr, *b = (u8 *)&cn[i].raddr;
            bool tcp = cn[i].proto == 6;
            bool lis = tcp && !cn[i].rport;
            const char *V[4] = { tcp ? "TCP" : "UDP", sfmt("%d.%d.%d.%d:%d", a[0], a[1], a[2], a[3], cn[i].lport),
                cn[i].rport ? sfmt("%d.%d.%d.%d:%d", b[0], b[1], b[2], b[3], cn[i].rport) : "anyone",
                !tcp                        ? ""
                    : lis                   ? "listening"
                    : cn[i].state < LEN(ST) ? ST[cn[i].state]
                                            : "" };
            for (int j = 0; j < 4; j++)
                text_in(
                    u->c, R(k.x + X[j], z, 200, 26), A_LEFT, j == 1 || j == 2 ? F_MONO : F_REG, T.fs - 1, V[j], T.text);
        }
        y += k.h + 10;
    } else {
        caption(u, R(c.x, y, c.w, 24), "None. Nothing on this computer is talking to the network.", 0);
        y += 30;
    }
    scroll_end(u, r, &s_net, y - c.y);
}

static void frame(struct ui *u, void *d) {
    (void)d;
    sample();
    ui_wake(u, 1);
    struct rect bar, r = header_bar(u, 48, &bar);
    int was = tab;
    segmented(u, center(bar, MIN(bar.w, 440), 32), "Overview|Processes|Storage|Network", &tab);
    if (tab != was) {
        u->focus = 0;
        got = MAX(got, 1);
        t0 = 0;
    }
    r = inset(r, 16);
    if (tab == 0) overview(u, r);
    else if (tab == 1) processes(u, r);
    else if (tab == 2) storage(u, r);
    else network(u, r);
    for (int i = 0; i < 4; i++)
        if (ui_key(u, M_CTRL, '1' + i)) {
            tab = i;
            u->again = true;
        }
    if (ui_key(u, M_CTRL, 'W')) win_close(u->win);
    say_frame(u);
}

int app_monitor(int argc, char **argv) {
    static const char *const T_[] = { "overview", "processes", "storage", "network" };
    for (int i = 0; argc > 1 && i < 4; i++)
        if (!strcmp(argv[1], T_[i])) tab = i;
    win_open("System Monitor", "monitor", 900, 620, 0, frame, NULL);
    return app_run();
}
