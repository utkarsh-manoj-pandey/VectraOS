// SPDX-License-Identifier: GPL-3.0-or-later
// For tests/pictures.py: reads a picture and writes its size and its pixels.
// usage: pixels FILE small N | fit W H | whole | time N
#include "aura.h"

// what a window would have
bool headless = true;
const char *clipboard_get(void) { return ""; }
void clipboard_set(const char *s, int n) { (void)s, (void)n; }

int main(int c, char **v) {
    size_t n;
    char *d = c > 2 ? read_file(v[1], &n) : NULL;
    if (!d) return 2;
    struct image *m = NULL;
    if (!strcmp(v[2], "small")) {
        struct pixin *j = pixin_open(d, n, atoi(v[3]));
        if (!j) return 3;
        m = image_new(pixin_w(j), pixin_h(j));
        for (int y = 0; y < m->h; y++)
            if (!pixin_row(j, m->px + (size_t)y * m->w)) break;
        pixin_close(j);
    } else if (!strcmp(v[2], "fit")) m = image_decode_fit(d, n, atoi(v[3]), atoi(v[4]));
    else if (!strcmp(v[2], "whole")) m = image_decode(d, n);
    else {
        double t = now_s();
        for (int i = 0; i < 5; i++) image_free(image_decode(d, n));
        printf("whole %.1f ms, ", (now_s() - t) * 200);
        t = now_s();
        for (int i = 0; i < 5; i++) image_free(image_decode_fit(d, n, 224, 168));
        printf("small %.1f ms\n", (now_s() - t) * 200);
        return free(d), 0;
    }
    free(d);
    if (!m) return 3;
    fwrite(&m->w, 4, 1, stdout), fwrite(&m->h, 4, 1, stdout), fwrite(m->px, 4, (size_t)m->w * m->h, stdout);
    image_free(m);
    return 0;
}
