// SPDX-License-Identifier: GPL-3.0-or-later
// box: the command line tools of VectraOS in one program that acts by the name it is called with.
#pragma once
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <getopt.h>
#include <grp.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <pwd.h>
#include <regex.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <sys/time.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "vx.h"

struct command {
    const char *name;
    int (*main)(int, char **);
    const char *usage, *help;
};

extern const struct command commands[];
extern const int ncommands;
extern const char *prog;
extern int failed;      // exit status collected by warn()
extern int die_status;  // exit status of die(), 1 unless a command changes it

int warn(const char *f, ...) __attribute__((format(printf, 1, 2)));   // "prog: text: reason", returns 1
int warnx(const char *f, ...) __attribute__((format(printf, 1, 2)));  // "prog: text", returns 1
void die(const char *f, ...) __attribute__((format(printf, 1, 2), noreturn));
int usage(void);  // prints how to call the current command, returns 2
void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *joinpath(const char *a, const char *b);  // malloc'ed
const char *basename_of(const char *p);
const char *human(unsigned long long n, char *b);  // 1.5M
long long parse_size(const char *s);               // 10k, 4M, 1G; -1 when invalid
const char *mode_str(mode_t m, char *b);
int ask(const char *f, ...) __attribute__((format(printf, 1, 2)));
int copy_fd(int in, int out);
int remove_tree(const char *path, int force);
int term_width(void);
int term_height(void);
void term_raw(int on);
int read_key(int timeout_ms);  // see enum below, -1 on timeout
enum { K_UP = 1000, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_PGUP, K_PGDN, K_DEL, K_EOF };
char *user_name(uid_t u);
char *group_name(gid_t g);
FILE *open_in(const char *name);                                        // "-" is standard input; NULL after a warning
int each_file(int argc, char **argv, int (*fn)(FILE *, const char *));  // files or standard input
int run_shell_builtin(int argc, char **argv);
int page_text(FILE *f, const char *title);          // like less, for text made by a command
int vercmp(const char *a, const char *b);           // v1.9 < v1.10
int parse_when(const char *s, struct timespec *t);  // dates as people write them, 0 when understood
