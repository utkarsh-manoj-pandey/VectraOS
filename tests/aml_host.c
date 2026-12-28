// SPDX-License-Identifier: GPL-3.0-or-later
// The interpreter for firmware code (user/lib/aml.c) on the build machine, with make-believe hardware.
//   aml_host FILE list             names that can be evaluated without arguments, "quiet" for those that return nothing
//   aml_host FILE eval < NAMES     their values, one line each: tests/aml.py compares them with Intel's acpiexec
//   aml_host FILE pads             the touchpads and touch screens that acpi.c finds, even if they are switched off
// FILE: ACPI tables one after the other, the DSDT first. environment: FILL (value of all memory, 0 to 255), LOG=1
#include "../user/lib/aml.c"
#undef H
#define obj  acpi_obj
#define node acpi_node
#include "../user/lib/acpi.c"
#undef obj
#undef node
#undef hw
#include <fcntl.h>
#include <sys/stat.h>

struct page {
    u64 at;
    int space;
    u8 *b;
    struct page *next;
};

static struct page *pages[4096];
static int fill, verbose;
static u64 clock_us;

static u8 *at(int space, u64 a) {
    u64 p = a >> 12;
    struct page **q = &pages[(p ^ p >> 12 ^ (u64)space * 77) & 4095];
    for (struct page *x = *q; x; x = x->next)
        if (x->at == p && x->space == space) return x->b + (a & 4095);
    struct page *x = malloc(sizeof(*x));
    *x = (struct page){ p, space, malloc(4096), *q };
    memset(x->b, fill, 4096);
    *q = x;
    return x->b + (a & 4095);
}

static u64 h_read(int space, u64 a, int n) {
    u64 v = 0;
    clock_us++;
    for (int i = 0; i < n; i++) v |= (u64)*at(space, a + i) << (i * 8);
    return v;
}

static void h_write(int space, u64 a, int n, u64 v) {
    clock_us++;
    for (int i = 0; i < n; i++) *at(space, a + i) = v >> (i * 8);
}

static void h_sleep(u64 us) { clock_us += us; }
static u64 h_now(void) { return clock_us += 20000; }  // loops that wait for hardware end soon
static void h_log(const char *t) {
    if (verbose) fprintf(stderr, "aml: %s\n", t);
}
static void h_notify(node *n, u64 v) {
    (void)n;
    (void)v;
}

static const struct aml_host host = { h_read, h_write, h_notify, h_sleep, h_now, h_log };

static void show_obj(obj *o, int depth) {
    char p[256];
    if (!o || o->type == AML_NONE) printf("-");
    else if (o->type == AML_INT) printf("%llx", (unsigned long long)o->i);
    else if (o->type == AML_STR) {
        printf("\"");
        for (u32 i = 0; i < o->b.len; i++) printf(o->b.p[i] < 32 || o->b.p[i] > 126 ? "\\x%02X" : "%c", o->b.p[i]);
        printf("\"");
    } else if (o->type == AML_BUF) {
        printf("<");
        for (u32 i = 0; i < o->b.len; i++) printf("%02x", o->b.p[i]);
        printf(">");
    } else if (o->type == AML_PKG && depth < 8) {
        printf("[");
        for (u32 i = 0; i < o->pkg.n; i++) {
            obj *e = aml_at(o, i);
            if (i) printf(",");
            show_obj(e, depth + 1);
            aml_put(e);
        }
        printf("]");
    } else if (o->type == AML_REF && o->ref.kind == T_NODE && o->ref.n) printf("@%s", aml_path(o->ref.n, p, sizeof(p)));
    else printf("?%d", o->type);
}

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    int fd = open(argv[1], O_RDONLY);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) return 2;
    u8 *b = malloc(st.st_size);
    if (read(fd, b, st.st_size) != st.st_size) return 2;
    fill = getenv("FILL") ? atoi(getenv("FILL")) : 0;
    verbose = getenv("LOG") != NULL;
    aml_init(&host, b[8]);
    for (u32 i = 0, len; i + 36 <= st.st_size; i += len) {
        memcpy(&len, b + i + 4, 4);
        if (len < 36 || len > st.st_size - i) break;
        if (!memcmp(b + i, "DSDT", 4) || !memcmp(b + i, "SSDT", 4)) aml_load(b + i, len);
    }
    char p[512];
    if (!strcmp(argv[2], "list")) {
        for (node *n = &aml_root; (n = aml_next(n, &aml_root));) {
            int t = n->o ? n->o->type : 0;
            if (n->alias) continue;
            if ((t < AML_INT || t > AML_PKG) && (t != AML_METHOD || n->o->m.args)) continue;
            bool quiet = t == AML_METHOD && (n->o->m.native || !memchr(n->o->m.code, 0xA4, n->o->m.end - n->o->m.code));
            printf("%s%s\n", aml_path(n, p, sizeof(p)), quiet ? " quiet" : "");  // without any Return
        }
    } else if (!strcmp(argv[2], "pads")) {
        struct vx_i2c_hid w[16];
        acpi_start();
        int n = acpi_pads(w, 16, true);
        for (int i = 0; i < n; i++)
            printf(
                "%s regs %llx irq %d/%d clock %u timing %u/%u/%u address %x descriptor %x pins %llx pin %u news %d/%d\n",
                w[i].name, (unsigned long long)w[i].regs, w[i].irq, w[i].irq_flags, w[i].clock, w[i].high, w[i].low,
                w[i].hold, w[i].address, w[i].descriptor, (unsigned long long)w[i].pins, w[i].pin, w[i].news,
                w[i].news_flags);
    } else {
        for (node *n = &aml_root;
            (n = aml_next(n, &aml_root));) {  // the embedded controller can be used, as in acpiexec
            obj *args[] = { aml_number(3), aml_number(1) };
            if (!memcmp(n->name, "_REG", 4)) aml_put(aml_eval(n, NULL, 2, args));
            aml_put(args[0]);
            aml_put(args[1]);
        }
        while (fgets(p, sizeof(p), stdin)) {
            p[strcspn(p, "\n")] = 0;
            node *n = aml_find(&aml_root, p);
            printf("%s ", p);
            if (!n) {
                puts("missing");
                continue;
            }
            int e = aml_errors;
            clock_us = 0;
            obj *o = aml_eval(n, NULL, 0, NULL);
            if (aml_errors != e) printf("failed");
            else show_obj(o, 0);
            putchar('\n');
            aml_put(o);
            fflush(stdout);
        }
    }
    aml_free();
    free(b);
    return 0;
}
