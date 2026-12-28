// SPDX-License-Identifier: GPL-3.0-or-later
// One program for all apps: the name it is started with decides.
#include "apps.h"

bool pix_more(const void *data, size_t n, int *w, int *h, struct image **m);  // pixmore.c

static const struct {
    const char *name;
    int (*fn)(int, char **);
} MAIN[] = {
#define X(n) { #n, app_##n },
    APPS(X)
#undef X
};

int main(int argc, char **argv) {
    const char *n = argc ? strrchr(argv[0], '/') : NULL;
    n = n ? n + 1 : argc ? argv[0] : "";
    image_more = pix_more;
    if (!strcmp(n, "vapps") && argc > 1 && !strcmp(argv[1], "--list")) {
        for (int i = 0; i < LEN(MAIN); i++)
            if (MAIN[i].fn && strcmp(MAIN[i].name, "gallery")) puts(MAIN[i].name);
        return 0;
    }
    if (!strcmp(n, "vapps") && argc > 1) {
        n = argv[1];
        argc--;
        argv++;
    }
    for (int i = 0; i < LEN(MAIN); i++)
        if (MAIN[i].fn && !strcmp(MAIN[i].name, n)) return MAIN[i].fn(argc, argv);
    fprintf(stderr, "usage: vapps APP [ARGUMENTS]\n");
    return 1;
}
