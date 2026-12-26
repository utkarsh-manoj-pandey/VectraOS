// SPDX-License-Identifier: GPL-3.0-or-later
// Starts the full programming languages (python3, gcc, java, ...) from the language pack under /usr.
// On computers with 4 GB of memory or less it warns once per terminal that a large program may run out of memory, and
// names the light alternative; the user decides.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include "vx.h"

static const struct {
    const char *name, *title, *light;
} L[] = {
    { "python", "Python", "micropython" },
    { "python3", "Python", "micropython" },
    { "pip", "pip", NULL },
    { "pip3", "pip", NULL },
    { "gcc", "GCC", "tcc" },
    { "cc", "GCC", "tcc" },
    { "g++", "G++", "microcpp" },
    { "c++", "G++", "microcpp" },
    { "make", "Make", NULL },
    { "java", "Java", "microjava" },
    { "javac", "Java", "microjava" },
    { "jshell", "Java", "microjava" },
    { "jar", "Java", NULL },
    { "rustc", "Rust", "microrust" },
    { "cargo", "Cargo", "microrust" },
    { "go", "Go", NULL },
    { "gofmt", "Go", NULL },
    { "node", "Node.js", "qjs" },
    { "npm", "npm", NULL },
    { "npx", "npm", NULL },
    { "tsc", "TypeScript", "qjs" },
    { "ruby", "Ruby", "lua" },
    { "irb", "Ruby", "lua" },
    { "gem", "RubyGems", NULL },
    { "perl", "Perl", "lua" },
    { "php", "PHP", "lua" },
};

int main(int argc, char **argv) {
    const char *n = strrchr(argv[0], '/');
    n = n ? n + 1 : argv[0];
    int k = 0;
    while (k < LEN(L) && strcmp(L[k].name, n)) k++;
    if (k == LEN(L)) {
        fprintf(stderr, "%s: not a language VectraOS knows\n", n);
        return 127;
    }
    char p[128];
    snprintf(p, sizeof(p), !strncmp(L[k].title, "Java", 4) ? "/usr/lib/jvm/default/bin/%s" : "/usr/bin/%s", n);
    if (access(p, X_OK)) snprintf(p, sizeof(p), "/usr/bin/%s", n);
    if (access(p, X_OK)) {
        if (access("/usr/bin", F_OK))
            fprintf(stderr,
                "%s: the language pack is not available. It is part of the VectraOS image and is copied to the disk by the installer.\n",
                n);
        else fprintf(stderr, "%s: not part of the installed language pack\n", n);
        if (L[k].light) fprintf(stderr, "The light version is always there: %s\n", L[k].light);
        return 127;
    }
    struct vx_sysstat s;
    struct stat t;
    char m[96];
    if (!getenv("VX_LANG_QUIET") && isatty(2) && !vx_sysstat(&s) && s.mem_total <= 4ull << 30 && !fstat(2, &t)) {
        snprintf(m, sizeof(m), "/tmp/.lang-%u-%s-%lx", getuid(), L[k].title, (unsigned long)t.st_rdev);
        int f = open(m, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (f >= 0) {
            close(f);
            fprintf(stderr,
                "\033[33mThis computer has %.1f GB of memory. The full %s works, but large programs may run out of memory.\033[0m\n",
                s.mem_total / 1073741824.0, L[k].title);
            if (L[k].light) fprintf(stderr, "\033[33mThe light version needs much less: %s\033[0m\n", L[k].light);
        }
    }
    argv[0] = p;
    execv(p, argv);
    fprintf(stderr, "%s: %s\n", n, strerror(errno));
    return 126;
}
