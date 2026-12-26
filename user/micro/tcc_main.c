// SPDX-License-Identifier: GPL-3.0-or-later
// tcc: TinyCC with a front end for VectraOS. Programs are linked statically (there is no dynamic loader without the
// language pack), so "-run" builds a temporary program and starts it instead of linking into the running compiler.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

int tcc_main(int argc, char **argv);

static int run(int argc, char **argv, int at) {
    char out[] = "/tmp/.tcc-XXXXXX", *opts = argv[at] + 4;  // "-run" may carry options: -run-lm
    int src = at + 1;
    while (src < argc && argv[src][0] == '-' && argv[src][1]) src++;  // options between -run and the source file
    if (src >= argc) {
        fprintf(stderr, "tcc: -run needs a source file\n");
        return 1;
    }
    int fd = mkstemp(out);
    if (fd < 0) {
        fprintf(stderr, "tcc: cannot create a temporary file: %s\n", strerror(errno));
        return 1;
    }
    close(fd);
    char **a = calloc(argc + 4, sizeof(*a));
    int n = 0;
    a[n++] = "tcc";
    a[n++] = "-o";
    a[n++] = out;
    for (int i = 1; i < at; i++) a[n++] = argv[i];
    if (*opts) a[n++] = opts;
    for (int i = at + 1; i <= src; i++) a[n++] = argv[i];
    pid_t p = fork();
    int st = 1;
    if (!p) _exit(tcc_main(n, a));
    if (p < 0 || waitpid(p, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st)) {
        unlink(out);
        return p < 0 ? 1 : WIFEXITED(st) ? WEXITSTATUS(st) : 1;
    }
    fd = open(out, O_RDONLY | O_CLOEXEC);
    unlink(out);
    fexecve(fd, argv + src, environ);
    fprintf(stderr, "tcc: cannot start the program: %s\n", strerror(errno));
    return 1;
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "-run", 4)) return run(argc, argv, i);
        if (!strcmp(argv[i], "-o") || !strcmp(argv[i], "-I") || !strcmp(argv[i], "-L") || !strcmp(argv[i], "-B")) i++;
    }
    return tcc_main(argc, argv);
}
