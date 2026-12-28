// SPDX-License-Identifier: GPL-3.0-or-later
// /proc: process and system information as text, in the formats existing tools parse. Also a minimal /sys.
#include "drivers.h"
#include "fs.h"
#include "usb.h"

struct dentry *d_make_root(struct inode *i);

struct seq {
    char *buf;
    size_t len, cap;
    struct mutex turn;
};

static void sprint(struct seq *s, const char *fmt, ...) {
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int n = vsnprintf(s->buf + s->len, s->cap - s->len, fmt, ap);
        va_end(ap);
        if (s->len + n < s->cap) {
            s->len += n;
            return;
        }
        char *nb = krealloc(s->buf, s->cap * 2);
        if (!nb) return;
        s->buf = nb;
        s->cap = ksize(nb);
    }
}

enum {
    P_ROOT = 1,
    P_MEMINFO,
    P_CPUINFO,
    P_UPTIME,
    P_LOADAVG,
    P_STAT,
    P_VERSION,
    P_MOUNTS,
    P_FILESYSTEMS,
    P_CMDLINE,
    P_SELF,
    P_THREADSELF,
    P_DEVICES,
    P_PARTITIONS,
    P_SYS,
    P_SYSKERNEL,
    P_OSRELEASE,
    P_PIDMAX,
    P_HOSTNAME,
    P_OVERCOMMIT,
    P_SYSVM,
    P_MAXMAP,
    P_NET,
    P_NETDEV,
    P_NETROUTE,
    P_RANDOMIZE,
    P_SWAPS,
    P_PCI,
    P_USB,
    P_STACKS,
    P_DROPCACHES,
    P_PIDDIR = 100,
    P_PSTAT,
    P_PSTATUS,
    P_PSTATM,
    P_PCMDLINE,
    P_PCOMM,
    P_PEXE,
    P_PCWD,
    P_PROOT,
    P_PMAPS,
    P_PSMAPS,
    P_PENVIRON,
    P_PFD,
    P_PTASK,
    P_PMOUNTINFO,
    P_PCGROUP,
    P_POOM,
    P_PLIMITS,
    P_PIO,
    P_PAUXV,
    P_PSTACK,
    P_FDLINK = 200
};

struct pent {
    const char *name;
    int id;
    u32 mode;
};

static const struct pent root_ents[] = { { "meminfo", P_MEMINFO, S_IFREG | 0444 },
    { "cpuinfo", P_CPUINFO, S_IFREG | 0444 }, { "uptime", P_UPTIME, S_IFREG | 0444 },
    { "loadavg", P_LOADAVG, S_IFREG | 0444 }, { "stat", P_STAT, S_IFREG | 0444 },
    { "version", P_VERSION, S_IFREG | 0444 }, { "mounts", P_MOUNTS, S_IFREG | 0444 },
    { "filesystems", P_FILESYSTEMS, S_IFREG | 0444 }, { "cmdline", P_CMDLINE, S_IFREG | 0444 },
    { "self", P_SELF, S_IFLNK | 0777 }, { "thread-self", P_THREADSELF, S_IFLNK | 0777 },
    { "devices", P_DEVICES, S_IFREG | 0444 }, { "partitions", P_PARTITIONS, S_IFREG | 0444 },
    { "sys", P_SYS, S_IFDIR | 0555 }, { "net", P_NET, S_IFDIR | 0555 }, { "swaps", P_SWAPS, S_IFREG | 0444 },
    { "pci", P_PCI, S_IFREG | 0444 }, { "usb", P_USB, S_IFREG | 0444 }, { "stacks", P_STACKS, S_IFREG | 0400 } };
static const struct pent sys_ents[] = { { "kernel", P_SYSKERNEL, S_IFDIR | 0555 }, { "vm", P_SYSVM, S_IFDIR | 0555 } };
static const struct pent kernel_ents[] = { { "osrelease", P_OSRELEASE, S_IFREG | 0444 },
    { "pid_max", P_PIDMAX, S_IFREG | 0444 }, { "hostname", P_HOSTNAME, S_IFREG | 0444 },
    { "randomize_va_space", P_RANDOMIZE, S_IFREG | 0444 } };
static const struct pent vm_ents[] = { { "overcommit_memory", P_OVERCOMMIT, S_IFREG | 0444 },
    { "max_map_count", P_MAXMAP, S_IFREG | 0444 }, { "drop_caches", P_DROPCACHES, S_IFREG | 0644 } };
static const struct pent net_ents[] = { { "dev", P_NETDEV, S_IFREG | 0444 }, { "route", P_NETROUTE, S_IFREG | 0444 } };
static const struct pent pid_ents[] = { { "stat", P_PSTAT, S_IFREG | 0444 }, { "status", P_PSTATUS, S_IFREG | 0444 },
    { "statm", P_PSTATM, S_IFREG | 0444 }, { "cmdline", P_PCMDLINE, S_IFREG | 0444 },
    { "comm", P_PCOMM, S_IFREG | 0644 }, { "exe", P_PEXE, S_IFLNK | 0777 }, { "cwd", P_PCWD, S_IFLNK | 0777 },
    { "root", P_PROOT, S_IFLNK | 0777 }, { "maps", P_PMAPS, S_IFREG | 0444 }, { "smaps", P_PSMAPS, S_IFREG | 0444 },
    { "environ", P_PENVIRON, S_IFREG | 0400 }, { "fd", P_PFD, S_IFDIR | 0500 }, { "task", P_PTASK, S_IFDIR | 0555 },
    { "mountinfo", P_PMOUNTINFO, S_IFREG | 0444 }, { "mounts", P_MOUNTS, S_IFREG | 0444 },
    { "cgroup", P_PCGROUP, S_IFREG | 0444 }, { "oom_score_adj", P_POOM, S_IFREG | 0644 },
    { "limits", P_PLIMITS, S_IFREG | 0444 }, { "io", P_PIO, S_IFREG | 0444 }, { "auxv", P_PAUXV, S_IFREG | 0400 },
    { "stack", P_PSTACK, S_IFREG | 0400 } };

#define KEY(id, pid, x) (((u64)(id) << 48) | ((u64)(pid) << 16) | (x))
#define K_ID(i)         ((int)((u64)(i)->priv >> 48))
#define K_PID(i)        ((int)(((u64)(i)->priv >> 16) & 0xffffffff))
#define K_X(i)          ((int)((u64)(i)->priv & 0xffff))

static struct proc *pfind(int pid) {
    struct proc *p = proc_find(pid);
    if (p) return p;
    struct thread *t = thread_find(pid);
    return t ? t->proc : NULL;
}

static bool may_inspect(struct proc *p) {
    if (!current->proc || p == current->proc || is_root()) return true;
    struct cred *c = &p->cred;
    u32 u = current->proc->cred.euid, g = current->proc->cred.egid;
    return u == c->uid && u == c->euid && u == c->suid && g == c->gid && g == c->egid && g == c->sgid;
}

static char state_char(struct proc *p) {
    if (p->zombie) return 'Z';
    if (p->stopped) return 'T';
    struct thread *t;
    list_for_each(t, &p->threads, proc_link) if (t->state == T_RUNNING) return 'R';
    return 'S';
}

static u64 vm_size(struct proc *p) {
    u64 v = 0;
    if (p->mm)
        for (int i = 0; i < p->mm->nvma; i++) v += p->mm->vmas[i]->end - p->mm->vmas[i]->start;
    return v;
}

static void gen_mounts(struct seq *s, bool info) {
    struct super *sb;
    char path[256];
    int n = 20;
    list_for_each(sb, &all_supers, link) {
        if (!sb->mountpoint && sb->root != root_dentry) continue;
        if (sb->mountpoint) d_path(sb->mountpoint, path, sizeof(path));
        else strlcpy(path, "/", sizeof(path));
        if (info)
            sprint(s, "%d %d 0:%d / %s %s - %s %s %s\n", n, sb->mountpoint ? 20 : 1, (int)(sb->dev & 0xff), path,
                sb->readonly ? "ro" : "rw", sb->fstype, sb->source, sb->readonly ? "ro" : "rw");
        else sprint(s, "%s %s %s %s 0 0\n", sb->source, path, sb->fstype, sb->readonly ? "ro" : "rw");
        n++;
    }
}

// Where a waiting thread is inside the kernel, as addresses of vectra.elf.debug (addr2line shows the lines).
static void gen_stack(struct seq *s, struct thread *t) {
    u64 top = (u64)t->kstack, *sp = (u64 *)t->ksp;
    sprint(s, "%d %s call %d:", t->tid, t->state == T_RUNNING ? "ready" : "waits", t->syscall_nr);
    if (!t->on_cpu && (u64)sp > top - KSTACK_SIZE && (u64)(sp + 8) < top) {
        u64 at = sp[6], rbp = sp[5];  // what switch_context has saved
        for (int n = 0; n < 24; n++) {
            sprint(s, " %lx", at - boot.kernel_virt + 0xffffffff80000000UL);
            u64 *f = (u64 *)rbp;
            if (rbp < (u64)sp || rbp > top - 16 || rbp & 7 || !f[1]) break;
            at = f[1];
            if (f[0] <= rbp) break;
            rbp = f[0];
        }
    }
    sprint(s, t->on_cpu ? " running\n" : "\n");
}

static void generate(struct inode *i, struct seq *s) {
    int id = K_ID(i);
    struct proc *p = id >= P_PIDDIR ? pfind(K_PID(i)) : NULL;
    if (id >= P_PIDDIR && !p) return;
    switch (id) {
    case P_MEMINFO: {
        u64 avail = free_page_count + cached_page_count;
        sprint(s,
            "MemTotal:       %8lu kB\nMemFree:        %8lu kB\nMemAvailable:   %8lu kB\nBuffers:        %8d kB\nCached:         %8lu kB\nDirty:          %8lu kB\n"
            "SwapCached:     %8d kB\nAnonPages:      %8lu kB\nSlab:           %8lu kB\nSwapTotal:      %8d kB\nSwapFree:       %8d kB\n"
            "Zswap:          %8lu kB\nZswapped:       %8lu kB\nCommitLimit:    %8lu kB\nHugepagesize:       2048 kB\n",
            ram_pages * 4, free_page_count * 4, avail * 4, 0, cached_page_count * 4, dirty_page_count * 4, 0,
            anon_page_count * 4, kernel_heap_pages * 4, 0, 0, zram_comp_bytes / 1024, zram_orig_bytes / 1024,
            total_pages * 4);
        break;
    }
    case P_CPUINFO:
        for (int c = 0; c < ncpus; c++)
            sprint(s,
                "processor\t: %d\nvendor_id\t: %s\ncpu family\t: %u\nmodel\t\t: %u\nmodel name\t: %s\nstepping\t: %u\ncpu MHz\t\t: %lu.%03lu\n"
                "physical id\t: 0\nsiblings\t: %d\ncore id\t\t: %d\ncpu cores\t: %d\nflags\t\t: fpu tsc msr cx8 cmov mmx fxsr sse sse2 syscall lm%s%s%s%s%s%s%s\n\n",
                c, cpu_feat.vendor, cpu_feat.family, cpu_feat.model_id, cpu_feat.model, cpu_feat.stepping,
                boot.tsc_hz / 1000000, boot.tsc_hz / 1000 % 1000, ncpus, c, ncpus,
                cpu_feat.sse42 ? " pni ssse3 cx16 sse4_1 sse4_2 popcnt" : "", cpu_feat.aesni ? " aes" : "",
                cpu_feat.xsave ? " xsave" : "", cpu_feat.avx ? " avx" : "", cpu_feat.nx ? " nx" : "",
                cpu_feat.smep ? " smep" : "", cpu_feat.smap ? " smap" : "");
        break;
    case P_UPTIME: {
        u64 t = now_ns() / 10000000, id2 = 0;
        for (int c = 0; c < ncpus; c++) id2 += cpus[c].idle_ns;
        id2 /= 10000000;
        sprint(s, "%lu.%02lu %lu.%02lu\n", t / 100, t % 100, id2 / 100, id2 % 100);
        break;
    }
    case P_LOADAVG: {
        struct thread *t;
        int r = 0;
        list_for_each(t, &all_threads, all_link) if (t->state == T_RUNNING && t->proc) r++;
        sprint(s, "%d.00 %d.00 %d.00 %d/%d %d\n", r, r, r, r, nr_threads, current->tid);
        break;
    }
    case P_STAT: {
        u64 b = 0, id2 = 0;
        for (int c = 0; c < ncpus; c++) {
            b += cpus[c].busy_ns;
            id2 += cpus[c].idle_ns;
        }
        sprint(s, "cpu  %lu 0 0 %lu 0 0 0 0 0 0\n", b / 10000000, id2 / 10000000);
        for (int c = 0; c < ncpus; c++)
            sprint(s, "cpu%d %lu 0 0 %lu 0 0 0 0 0 0\n", c, cpus[c].busy_ns / 10000000, cpus[c].idle_ns / 10000000);
        sprint(s, "ctxt %lu\nbtime %ld\nprocesses %d\nprocs_running 1\nprocs_blocked 0\n", total_ctxsw,
            (realtime_ns() - (s64)now_ns()) / (s64)NSEC_PER_SEC, nr_procs);
        break;
    }
    case P_VERSION:
        sprint(s, "VectraOS kernel " VECTRA_VERSION " (x86_64, big-kernel-lock SMP) built with GCC " __VERSION__ "\n");
        break;
    case P_MOUNTS: gen_mounts(s, false); break;
    case P_FILESYSTEMS:
        sprint(s, "\tvecfs\n\tvfat\n\tiso9660\nnodev\ttmpfs\nnodev\tproc\nnodev\tsysfs\nnodev\tdevtmpfs\n");
        break;
    case P_CMDLINE: sprint(s, "%s\n", boot.cmdline); break;
    case P_DEVICES: sprint(s, "Character devices:\n  1 mem\n  5 tty\n136 pts\n\nBlock devices:\n  8 disk\n"); break;
    case P_PARTITIONS: {
        struct blkdev *b;
        int n = 0;
        sprint(s, "major minor  #blocks  name\n\n");
        list_for_each(b, &all_blkdevs, link)
            sprint(s, "%4d %7d %10lu %s\n", 8, n++, b->sectors * b->sector_size / 1024, b->name);
        break;
    }
    case P_OSRELEASE: sprint(s, "5.10.0-vectra\n"); break;
    case P_PIDMAX: sprint(s, "99999\n"); break;
    case P_HOSTNAME: {
        extern char hostname[65];
        sprint(s, "%s\n", hostname);
        break;
    }
    case P_RANDOMIZE: sprint(s, "2\n"); break;
    case P_OVERCOMMIT: sprint(s, "1\n"); break;
    case P_MAXMAP: sprint(s, "65530\n"); break;
    case P_PCI:  // address vendor:device class revision driver
        for (int i = 0; i < pci_count; i++) {
            struct pci_dev *d = &pci_devs[i];
            sprint(s, "%02x:%02x.%d %04x:%04x %02x%02x%02x %02x %s\n", d->bus, d->dev, d->fn, d->vendor, d->device,
                d->class, d->subclass, d->progif, d->rev, d->driver ? d->driver : "-");
        }
        break;
    case P_USB: {  // depth vendor:product class speed drivers name
        struct usb_dev *d;
        struct usb_if i;
        list_for_each(d, &usb_devs, link) {
            int c = d->desc[4];
            if (!c && usb_iface(d, 0, &i)) c = i.cls;
            sprint(s, "%d %04x:%04x %02x %d %s %s\n", d->depth, d->vendor, d->product, c, d->speed,
                c == 9 || !list_empty(&d->funcs) ? "ok" : "-", d->name);
        }
        break;
    }
    case P_SWAPS: sprint(s, "Filename\t\t\t\tType\t\tSize\t\tUsed\t\tPriority\n"); break;
    case P_NETDEV:
        sprint(s,
            "Inter-|   Receive                                                |  Transmit\n face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n");
        for (struct netdev *n = netdevs; n; n = n->next)
            sprint(s, "%6s: %lu 0 0 0 0 0 0 0 %lu 0 0 0 0 0 0 0\n", n->name, n->rx_bytes, n->tx_bytes);
        break;
    case P_NETROUTE:
        sprint(s, "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n");
        for (struct netdev *n = netdevs; n; n = n->next)
            if (n->ip && n->gateway)
                sprint(s, "%s\t00000000\t%08X\t0003\t0\t0\t100\t00000000\t0\t0\t0\n", n->name, n->gateway);
        break;
    case P_PSTAT: {
        struct thread *t = list_empty(&p->threads) ? NULL : list_first(&p->threads, struct thread, proc_link);
        sprint(s,
            "%d (%s) %c %d %d %d 0 -1 0 0 0 0 0 %lu 0 %lu 0 20 %d %d 0 %lu %lu %lu 18446744073709551615 0 0 %lu 0 0 0 0 0 0 0 0 0 17 %d 0 0 0 0 0 0 0 0 0 0 0 0 0\n",
            K_PID(i), p->name, state_char(p), p->parent ? p->parent->pid : 0, p->pgid, p->sid, p->utime_ns / 10000000,
            p->child_utime_ns / 10000000, t ? t->nice : 0, p->nthreads, p->start_ns / 10000000, vm_size(p),
            p->mm ? p->mm->rss : 0, p->mm ? p->mm->stack_top : 0, t ? t->last_cpu : 0);
        break;
    }
    case P_PSTATUS:
        sprint(s,
            "Name:\t%s\nUmask:\t%04o\nState:\t%c\nTgid:\t%d\nPid:\t%d\nPPid:\t%d\nTracerPid:\t0\nUid:\t%u\t%u\t%u\t%u\nGid:\t%u\t%u\t%u\t%u\nFDSize:\t%d\n"
            "VmPeak:\t%8lu kB\nVmSize:\t%8lu kB\nVmHWM:\t%8lu kB\nVmRSS:\t%8lu kB\nVmData:\t%8lu kB\nVmStk:\t%8d kB\nThreads:\t%d\nCpus_allowed:\t%lx\nCpus_allowed_list:\t0-%d\nNoNewPrivs:\t%d\nSeccomp:\t0\nSandbox:\t%d\n",
            p->name, p->fs ? p->fs->umask : 0, state_char(p), p->pid, K_PID(i), p->parent ? p->parent->pid : 0,
            p->cred.uid, p->cred.euid, p->cred.suid, p->cred.euid, p->cred.gid, p->cred.egid, p->cred.sgid,
            p->cred.egid, p->files ? p->files->cap : 0, vm_size(p) / 1024, vm_size(p) / 1024,
            p->mm ? p->mm->rss_peak * 4 : 0, p->mm ? p->mm->rss * 4 : 0, p->mm ? p->mm->rss * 4 : 0, 8192, p->nthreads,
            ncpus >= 64 ? ~0UL : (1UL << ncpus) - 1, ncpus - 1, p->no_new_privs, p->unveil_locked || p->pledge != ~0u);
        break;
    case P_PSTATM:
        sprint(s, "%lu %lu 0 0 0 %lu 0\n", vm_size(p) >> 12, p->mm ? p->mm->rss : 0, vm_size(p) >> 12);
        break;
    case P_PCMDLINE:
        if (p->cmdline) {
            if (s->cap < (size_t)p->cmdline_len) {
                char *b = krealloc(s->buf, p->cmdline_len);
                if (!b) break;
                s->buf = b;
                s->cap = ksize(b);
            }
            memcpy(s->buf, p->cmdline, p->cmdline_len);
            s->len = p->cmdline_len;
        }
        break;
    case P_PCOMM: {
        struct thread *t = thread_find(K_PID(i));
        sprint(s, "%s\n", t ? t->name : p->name);
        break;
    }
    case P_PMAPS:
    case P_PSMAPS:
        if (!p->mm || !may_inspect(p)) break;
        for (int k = 0; k < p->mm->nvma; k++) {
            struct vma *v = p->mm->vmas[k];
            char path[256] = "";
            if (v->file && v->file->dentry) d_path(v->file->dentry, path, sizeof(path));
            else if (v->file) strlcpy(path, "/memfd: (deleted)", sizeof(path));
            else if (v->flags & VM_STACK) strlcpy(path, "[stack]", sizeof(path));
            else if (v->start >= p->mm->brk_start && v->end <= ALIGN_UP(p->mm->brk, PAGE_SIZE))
                strlcpy(path, "[heap]", sizeof(path));
            sprint(s, "%08lx-%08lx %c%c%c%c %08lx 00:%02x %-10lu %s%s\n", v->start, v->end, v->prot & 1 ? 'r' : '-',
                v->prot & 2 ? 'w' : '-', v->prot & 4 ? 'x' : '-', v->flags & VM_SHARED ? 's' : 'p',
                v->file ? v->off : 0, v->file && v->file->inode->sb ? (int)(v->file->inode->sb->dev & 0xff) : 0,
                v->file ? v->file->inode->ino : 0, *path ? "                " : "", path);
            if (K_ID(i) != P_PSMAPS) continue;
            u64 n[3] = { 0 };
            mm_tally(p->mm, v, n);
            sprint(s,
                "Size:           %8lu kB\nRss:            %8lu kB\nAnonymous:      %8lu kB\nSwap:           %8lu kB\n",
                (v->end - v->start) / 1024, (n[0] + n[1]) * 4, n[0] * 4, n[2] * 4);
        }
        break;
    case P_PMOUNTINFO: gen_mounts(s, true); break;
    case P_PCGROUP: sprint(s, "0::/\n"); break;
    case P_POOM: sprint(s, "0\n"); break;
    case P_PLIMITS:
        sprint(s,
            "Limit                     Soft Limit           Hard Limit           Units\nMax open files            %lu                 %lu                files\n",
            p->rlim[7].cur, p->rlim[7].max);
        break;
    case P_STACKS: {  // where everybody is, for the search of what hangs
        struct thread *t;
        if (is_root()) list_for_each(t, &all_threads, all_link) {
                sprint(s, "%s ", t->proc ? t->proc->name : t->name);
                gen_stack(s, t);
            }
        break;
    }
    case P_PSTACK: {
        struct thread *t;
        if (!is_root()) break;
        list_for_each(t, &all_threads, all_link)  // also the one that is just closing everything
            if (t->proc == p && (K_PID(i) == p->pid || K_PID(i) == t->tid)) gen_stack(s, t);
        break;
    }
    case P_PIO:
        sprint(s, "rchar: 0\nwchar: 0\nsyscr: 0\nsyscw: 0\nread_bytes: 0\nwrite_bytes: 0\ncancelled_write_bytes: 0\n");
        break;
    }
}

static const struct inode_ops proc_iops;
static const struct file_ops proc_fops;

static struct inode *pinode(struct super *sb, u32 mode, int id, int pid, int x) {
    struct inode *i = inode_new(sb);
    if (!i) return NULL;
    i->mode = mode;
    i->ops = &proc_iops;
    i->fops = S_ISREG(mode) ? &proc_fops : NULL;
    i->flags = INO_ANON | INO_NOCACHE;
    i->priv = (void *)KEY(id, pid, x);
    i->ino = KEY(id, pid, x) ^ 0x1000000;
    if (id >= P_PIDDIR) {
        struct proc *p = pfind(pid);
        if (p) {
            i->uid = p->cred.euid;
            i->gid = p->cred.egid;
        }
    }
    return i;
}

static const struct pent *ents_for(int id, int *n) {
#define E(a) (*n = ARRAY_LEN(a), a)
    switch (id) {
    case P_ROOT: return E(root_ents);
    case P_SYS: return E(sys_ents);
    case P_SYSKERNEL: return E(kernel_ents);
    case P_SYSVM: return E(vm_ents);
    case P_NET: return E(net_ents);
    case P_PIDDIR: return E(pid_ents);
    }
    *n = 0;
    return NULL;
}

static int p_lookup(struct inode *dir, const char *name, int len, struct inode **out) {
    int id = K_ID(dir), n, num = 0;
    const struct pent *e = ents_for(id, &n);
    for (int k = 0; k < n; k++)
        if ((int)strlen(e[k].name) == len && !memcmp(e[k].name, name, len)) {
            *out = pinode(dir->sb, e[k].mode, e[k].id, K_PID(dir), 0);
            return *out ? 0 : -ENOMEM;
        }
    for (int k = 0; k < len; k++) {
        if (name[k] < '0' || name[k] > '9' || num > 9999999) return -ENOENT;
        num = num * 10 + name[k] - '0';
    }
    if ((id == P_ROOT && pfind(num)) || (id == P_PTASK && thread_find(num)))
        *out = pinode(dir->sb, S_IFDIR | 0555, P_PIDDIR, num, 0);
    else if (id == P_PFD) {
        struct proc *p = pfind(K_PID(dir));
        if (!p || !p->files || num >= p->files->cap || !p->files->fd[num] || !may_inspect(p)) return -ENOENT;
        *out = pinode(dir->sb, S_IFLNK | 0700, P_FDLINK, K_PID(dir), num);
    } else return -ENOENT;
    return *out ? 0 : -ENOMEM;
}

static int p_readdir(struct inode *dir, struct dirctx *c) {
    int id = K_ID(dir), n;
    s64 k = 0;
    char nm[16];
    const struct pent *e = ents_for(id, &n);
    for (int j = 0; j < n; j++) {
        if (k++ < c->pos) continue;
        if (c->emit(c, e[j].name, strlen(e[j].name), e[j].id, (e[j].mode & S_IFMT) >> 12, k)) return 0;
        c->pos = k;
    }
    if (id == P_ROOT) {
        // Positions beyond the fixed entries encode the pid, so listing stays stable while processes come and go.
        for (;;) {
            struct proc *p, *best = NULL;
            int after = c->pos > 1000 ? c->pos - 1000 : 0;
            list_for_each(p, &all_procs, all_link) if (p->pid > after && (!best || p->pid < best->pid)) best = p;
            if (!best) return 0;
            int l = snprintf(nm, sizeof(nm), "%d", best->pid);
            if (c->emit(c, nm, l, best->pid + 1000, DT_DIR, best->pid + 1000)) return 0;
            c->pos = best->pid + 1000;
        }
    }
    struct proc *p = id == P_PFD || id == P_PTASK ? pfind(K_PID(dir)) : NULL;
    if (p && id == P_PFD && p->files && may_inspect(p))
        for (int fd = c->pos; fd < p->files->cap; fd++) {
            if (!p->files->fd[fd]) continue;
            int l = snprintf(nm, sizeof(nm), "%d", fd);
            if (c->emit(c, nm, l, fd + 1, DT_LNK, fd + 1)) return 0;
            c->pos = fd + 1;
        }
    if (p && id == P_PTASK) {
        struct thread *t;
        k = 0;
        list_for_each(t, &p->threads, proc_link) {
            if (k++ < c->pos) continue;
            int l = snprintf(nm, sizeof(nm), "%d", t->tid);
            if (c->emit(c, nm, l, t->tid, DT_DIR, k)) return 0;
            c->pos = k;
        }
    }
    return 0;
}

static int p_readlink(struct inode *i, char *buf, int n) {
    int id = K_ID(i);
    if (id == P_SELF) return snprintf(buf, n, "%d", current->proc ? current->proc->pid : 0);
    if (id == P_THREADSELF) return snprintf(buf, n, "%d/task/%d", current->proc->pid, current->tid);
    struct proc *p = pfind(K_PID(i));
    if (!p || !p->files || !p->fs) return -ENOENT;  // it is ending
    if (!may_inspect(p)) return -EACCES;
    if (id == P_PEXE) return p->exe ? d_path(p->exe, buf, n) : -ENOENT;
    if (id == P_PCWD) return d_path(p->fs->cwd, buf, n);
    if (id == P_PROOT) return d_path(p->fs->root, buf, n);
    if (id == P_FDLINK) {
        struct file *f = K_X(i) < p->files->cap ? p->files->fd[K_X(i)] : NULL;
        if (!f) return -ENOENT;
        if (f->dentry) return d_path(f->dentry, buf, n);
        u32 m = f->inode ? f->inode->mode : 0;
        return snprintf(buf, n, "%s:[%lu]",
            S_ISFIFO(m)       ? "pipe"
                : S_ISSOCK(m) ? "socket"
                              : "anon_inode",
            f->inode ? f->inode->ino : 0);
    }
    return -EINVAL;
}

static struct dentry *p_jump(struct inode *i) {  // the file itself, also when it has another name by now, or none
    int id = K_ID(i);
    if (id != P_PEXE && id != P_PCWD && id != P_PROOT && id != P_FDLINK) return NULL;
    struct proc *p = pfind(K_PID(i));
    if (!p || !p->files || !p->fs) return ERR_PTR(-ENOENT);
    if (!may_inspect(p)) return ERR_PTR(-EACCES);
    if (id == P_PEXE) return p->exe ? dget(p->exe) : ERR_PTR(-ENOENT);
    if (id == P_PCWD) return dget(p->fs->cwd);
    if (id == P_PROOT) return dget(p->fs->root);
    struct file *f = K_X(i) < p->files->cap ? p->files->fd[K_X(i)] : NULL;
    return f && f->dentry ? dget(f->dentry) : ERR_PTR(-ENOENT);
}

static int p_open(struct inode *i, struct file *f) {
    if (!S_ISREG(i->mode)) return 0;
    struct seq *s = kzalloc(sizeof(*s));
    if (!s) return -ENOMEM;
    mutex_init(&s->turn);
    s->cap = 1024;
    s->buf = kmalloc(s->cap);
    if (!s->buf) {
        kfree(s);
        return -ENOMEM;
    }
    generate(i, s);
    f->priv = s;
    return 0;
}

static ssize_t p_read(struct file *f, void *buf, size_t n, s64 *pos) {
    struct seq *s = f->priv;
    ssize_t r = 0;
    mutex_lock(&s->turn);  // nobody makes the text anew while it is being copied
    // re-reading from the start refreshes
    if (*pos == 0 && f->pos == 0) {
        s->len = 0;
        generate(f->inode, s);
    }
    if (*pos >= 0 && (u64)*pos < s->len) {
        size_t c = MIN(n, s->len - *pos);
        r = copy_to_user(buf, s->buf + *pos, c) ? -EFAULT : (ssize_t)c;
        if (r > 0) *pos += r;
    }
    mutex_unlock(&s->turn);
    return r;
}

static ssize_t p_write(struct file *f, const void *b, size_t n, s64 *pos) {
    (void)b;
    (void)pos;
    if (K_ID(f->inode) == P_DROPCACHES) {  // whatever is written: forgets the files in memory that are safe on the disk
        if (!is_root()) return -EPERM;
        writeback_all(NULL);
        for (int i = 0; i < 2; i++)
            pagecache_reclaim(1l << 40);  // the first round only takes the mark of recent use away
    }
    return n;
}

static void p_release(struct file *f) {
    struct seq *s = f->priv;
    if (s) {
        kfree(s->buf);
        kfree(s);
    }
}

static const struct file_ops proc_fops = { .read = p_read, .write = p_write, .release = p_release };

static const struct inode_ops proc_iops = {
    .lookup = p_lookup, .readdir = p_readdir, .readlink = p_readlink, .open = p_open, .jump = p_jump
};

static void p_umount(struct super *sb) { kfree(sb); }

struct super *procfs_mount(void) {
    struct super *sb = kzalloc(sizeof(*sb));
    if (!sb) return NULL;
    sb->fstype = "proc";
    sb->magic = 0x9fa0;
    list_init(&sb->inodes);
    list_init(&sb->link);
    sb->umount = p_umount;
    struct inode *r = pinode(sb, S_IFDIR | 0555, P_ROOT, 0, 0);
    sb->root = r ? d_make_root(r) : NULL;
    if (!sb->root) {
        kfree(sb);
        return NULL;
    }
    return sb;
}

struct super *sysfs_mount(void) {
    struct super *sb = tmpfs_mount(0755);
    if (sb) {
        sb->fstype = "sysfs";
        sb->magic = 0x62656572;
    }
    return sb;
}

// Called after /sys is mounted: the handful of files language runtimes use to size themselves.
void sysfs_populate(void) {
    static const char *const dirs[] = { "/sys/devices", "/sys/devices/system", "/sys/devices/system/cpu",
        "/sys/devices/system/node", "/sys/kernel", "/sys/kernel/mm", "/sys/kernel/mm/transparent_hugepage", "/sys/fs",
        "/sys/fs/cgroup", "/sys/class", "/sys/class/net", "/sys/block" };
    for (u32 i = 0; i < ARRAY_LEN(dirs); i++) vfs_mkdir(dirs[i], 0755);
    char range[16];
    snprintf(range, sizeof(range), ncpus > 1 ? "0-%d\n" : "0\n", ncpus - 1);
    const char *const files[][2] = { { "/sys/devices/system/cpu/online", range },
        { "/sys/devices/system/cpu/possible", range }, { "/sys/devices/system/cpu/present", range },
        { "/sys/kernel/mm/transparent_hugepage/enabled", "always madvise [never]\n" },
        { "/sys/kernel/mm/transparent_hugepage/hpage_pmd_size", "2097152\n" } };
    for (u32 i = 0; i < ARRAY_LEN(files); i++) {
        struct file *f = file_open(NULL, files[i][0], O_CREAT | O_WRONLY, 0444);
        if (!IS_ERR(f)) {
            kernel_write(f, files[i][1], strlen(files[i][1]), 0);
            file_put(f);
        }
    }
}
