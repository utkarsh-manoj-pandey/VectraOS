// SPDX-License-Identifier: GPL-3.0-or-later
// Damaged documents: the readers must neither crash nor hang nor build something the editor cannot show.
//   tools/dev/ctest.sh tests/files_host.c SEED SECONDS FILES…
#include "aura.h"
#include "rich.h"
#include <time.h>
static u32 rs;

static u32 rnd(u32 n) {
    rs ^= rs << 13;
    rs ^= rs >> 17;
    rs ^= rs << 5;
    return n ? rs % n : 0;
}

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static char *damage(const char *s, size_t *n) {
    char *b = malloc(*n * 2 + 256);
    memcpy(b, s, *n);
    size_t l = *n;
    int k = 1 + rnd(8);
    while (k-- && l > 4) {
        size_t a = rnd(l), m = 1 + rnd(rnd(4) ? 12 : 400);
        m = MIN(m, l - a);
        switch (rnd(6)) {
        case 0: b[a] = rnd(256); break;
        case 1:
            memmove(b + a, b + a + m, l - a - m);
            l -= m;
            break;
        case 2:
            if (l + m < *n * 2) {
                memmove(b + a + m, b + a, l - a);
                l += m;
            }
            break;
        case 3: {
            size_t c = rnd(l - m);
            memmove(b + a, b + c, m);
        } break;
        case 4: {
            while (a < l && !isdigit((u8)b[a])) a++;
            static const char *const V[] = { "-1", "0", "99999999999", "2147483648", "1e30", "65536", "" };
            const char *v = V[rnd(7)];
            size_t e = a;
            while (e < l && isdigit((u8)b[e])) e++;
            size_t vl = strlen(v);
            if (a < l && l + vl < *n * 2) {
                memmove(b + a + vl, b + e, l - e);
                memcpy(b + a, v, vl);
                l = l - (e - a) + vl;
            }
        } break;
        case 5: l = MAX(5, a); break;
        }
    }
    *n = l;
    b[l] = 0;
    return b;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    u32 seed = atoi(argv[1]);
    double secs = atof(argv[2]), t0 = now(), worst = 0;
    long runs = 0, good = 0;
    int nf = argc - 3;
    char out[200], err[200];
    snprintf(out, sizeof(out), "%s/files-%u", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", seed);
    size_t len[64];
    char *data[64];
    for (int i = 0; i < nf && i < 64; i++) data[i] = read_file(argv[3 + i], &len[i]);
    while (now() - t0 < secs) {
        rs = seed * 7919 + runs * 31337 + 1;
        int f = rnd(nf);
        if (!data[f]) {
            printf("missing %s\n", argv[3 + f]);
            return 1;
        }
        char path[300];
        snprintf(path, sizeof(path), "%s.%s", out, file_ext(argv[3 + f]));
        size_t n = len[f];
        if (n > 4 && !memcmp(data[f], "PK\3\4", 4) && rnd(10)) {  // the contents are damaged, the container is in order
            struct zipf *z = zip_open(data[f], n);
            struct zipw *w = zip_new();
            const char *nm;
            for (int i = 0; (nm = zip_name(z, i)); i++) {
                size_t m;
                char name[512];
                snprintf(name, sizeof(name), "%s", nm);
                char *b = zip_get(z, name, &m);
                if (!b) continue;
                if (strstr(name, ".xml") && rnd(3) == 0) {
                    char *d = damage(b, &m);
                    free(b);
                    b = d;
                }
                zip_put(w, name, b, m, false);
                free(b);
            }
            zip_close(z);
            zip_write(w, path);
        } else {
            char *d = damage(data[f], &n);
            FILE *o = fopen(path, "wb");
            fwrite(d, 1, n, o);
            fclose(o);
            free(d);
        }
        double t = now();
        struct rdoc *d = rd_new();
        if (!doc_load(d, path, err, sizeof(err))) {
            good++;
            rd_layout(d);
            int l;
            rd_words(d, false, &l);
            struct rpos q = { rnd(d->np), 0 };
            rd_select(d, q, q);
            rd_insert(d, "x\ny", 3);
            rd_layout(d);
            rd_table_do(d, rnd(RT_JOIN + 1), 0);
            rd_undo(d, false);
            rd_layout(d);
            if (rnd(8) == 0) {
                snprintf(path, sizeof(path), "%s.out.%s", out, rnd(2) ? "docx" : rnd(2) ? "html" : "md");
                doc_save(d, path, err, sizeof(err));
            }
        }
        rd_free(d);
        t = now() - t;
        if (t > worst) worst = t;
        if (t > 8) {
            printf("run %ld (%s): %.1f s\n", runs, argv[3 + f], t);
            return 1;
        }
        runs++;
    }
    printf("seed %u: %ld damaged files, %ld opened, slowest %.2f s\n", seed, runs, good, worst);
    return 0;
}
