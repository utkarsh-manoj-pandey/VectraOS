// SPDX-License-Identifier: GPL-3.0-or-later
// open: starts the app that fits a file, folder or web address.
#include "apps.h"

int app_open(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: open FILE|FOLDER|ADDRESS...\n");
        return 1;
    }
    int r = 0;
    for (int i = 1; i < argc; i++) {
        const char *p = argv[i], *app = NULL;
        struct stat s;
        if (!strncmp(p, "file://", 7)) p += 7;
        if (strstr(p, "://") || !strncmp(p, "about:", 6)) app = "browser";
        else if (stat(p, &s)) {
            fprintf(stderr, "open: %s: %s\n", p, strerror(errno));
            r = 1;
            continue;
        } else if (S_ISDIR(s.st_mode)) app = "files";
        else {
            const struct app *a = app_for_file(p);
            app = a ? a->id : NULL;
            if (!app) {
                u8 b[4096];
                int f = open(p, O_RDONLY), n = f < 0 ? 0 : (int)read(f, b, sizeof(b)), bin = 0;
                if (f >= 0) close(f);
                for (int k = 0; k < n; k++) bin += !b[k];
                app = bin ? NULL : "editor";
            }
        }
        if (!app) {
            char t[300];
            snprintf(t, sizeof(t), "No app can open “%s”.", base_name(p));
            fprintf(stderr, "open: %s\n", t);
            notify("Cannot open this file", t, "file");
            r = 1;
            continue;
        }
        char abs[PATH_MAX];
        if (strstr(p, "://") || !strncmp(p, "about:", 6) || !realpath(p, abs)) snprintf(abs, sizeof(abs), "%s", p);
        pid_t c = fork();
        if (!c) {
            setsid();
            execlp(app, app, abs, NULL);
            execl(sfmt("/system/bin/%s", app), app, abs, NULL);
            fprintf(stderr, "open: %s: %s\n", app, strerror(errno));
            _exit(127);
        }
    }
    return r;
}
