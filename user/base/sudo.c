// SPDX-License-Identifier: GPL-3.0-or-later
// sudo and su. This is the only setuid program of the system, so it is small and trusts nothing: the environment is
// built from scratch, passwords are only checked by vsysd, and it asks vsysd as the real user, not as root.
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <termios.h>
#include "userenv.h"
#include "vx.h"

extern char **environ;
static const char *me = "sudo";

static void die(const char *f, ...) {
    va_list a;
    va_start(a, f);
    fprintf(stderr, "%s: ", me);
    vfprintf(stderr, f, a);
    fputc('\n', stderr);
    va_end(a);
    exit(1);
}

static int ask_password(const char *prompt, char *b, size_t n) {
    int t = open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (t < 0) die("a password is needed, but there is no terminal to ask for it");
    struct termios o, x;
    if (tcgetattr(t, &o)) die("no terminal");
    x = o;
    x.c_lflag &= ~(ECHO | ECHONL);
    x.c_lflag |= ICANON | ISIG;
    // the terminal must get its echo back
    sigset_t s, old;
    sigemptyset(&s);
    sigaddset(&s, SIGINT);
    sigaddset(&s, SIGTSTP);
    sigaddset(&s, SIGQUIT);
    sigprocmask(SIG_BLOCK, &s, &old);
    dprintf(t, "%s", prompt);
    tcsetattr(t, TCSAFLUSH, &x);
    ssize_t k = read(t, b, n - 1);
    tcsetattr(t, TCSAFLUSH, &o);
    dprintf(t, "\n");
    sigprocmask(SIG_SETMASK, &old, NULL);
    close(t);
    if (k <= 0) return -1;
    b[k] = 0;
    b[strcspn(b, "\r\n")] = 0;
    return 0;
}

static const char *keep(const char *name) {  // values that cannot change what a program does
    const char *v = getenv(name);
    if (!v || strlen(v) > 200) return NULL;
    for (const char *p = v; *p; p++)
        if ((unsigned char)*p < 32 || *p == '/' || *p == '%') return NULL;
    return v;
}

static void new_env(const struct passwd *t, uid_t from, const char *from_name) {
    static char b[16][300];
    static char *e[17];
    int n = 0;
    static const char *const K[] = { "TERM", "COLORTERM", "LANG", "TZ", "COLUMNS", "LINES" };
    for (int i = 0; i < LEN(K); i++) {
        const char *v = keep(K[i]);
        if (v) {
            snprintf(b[n], 300, "%s=%s", K[i], v);
            e[n] = b[n];
            n++;
        }
    }
#define PUT(...)                          \
    do {                                  \
        snprintf(b[n], 300, __VA_ARGS__); \
        e[n] = b[n];                      \
        n++;                              \
    } while (0)
    PUT("PATH=/bin:/usr/bin:/usr/lib/jvm/default/bin");
    PUT("HOME=%s", t->pw_dir);
    PUT("USER=%s", t->pw_name);
    PUT("LOGNAME=%s", t->pw_name);
    PUT("SHELL=%s", *t->pw_shell ? t->pw_shell : "/bin/sh");
    if (!strcmp(me, "sudo")) {
        PUT("SUDO_USER=%s", from_name);
        PUT("SUDO_UID=%u", from);
    }
    e[n] = NULL;
    environ = e;
    if (t->pw_uid) user_env(t->pw_dir);
}

static void become(const struct passwd *t) {
    if (initgroups(t->pw_name, t->pw_gid) || setgid(t->pw_gid) || setuid(t->pw_uid))
        die("cannot change the user: %s", strerror(errno));
    if (t->pw_uid && !setuid(0)) die("cannot give up the rights of root");
}

static struct passwd *copy(const struct passwd *p) {
    struct passwd *r = malloc(sizeof(*r));
    *r = *p;
    r->pw_name = strdup(p->pw_name);
    r->pw_dir = strdup(p->pw_dir);
    r->pw_shell = strdup(p->pw_shell);
    return r;
}

int main(int argc, char **argv) {
    const char *n = strrchr(argv[0], '/');
    n = n ? n + 1 : argv[0];
    int su = !strcmp(n, "su");
    me = su ? "su" : "sudo";
    for (int i = 0; i < 3; i++)
        if (fcntl(i, F_GETFD) < 0) open("/dev/null", O_RDWR);  // 0, 1 and 2 must exist
    uid_t real = getuid();
    if (geteuid()) die("this program is not installed correctly (it has to belong to root and be setuid)");
    struct passwd *p = getpwuid(real);
    if (!p) die("who are you?");
    p = copy(p);
    const char *target = "root", *cmd = NULL;
    int shell = 0, login = 0, i = 1;
    char msg[256], pw[256];
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        if (!strcmp(argv[i], "-u") && !su && i + 1 < argc) target = argv[++i];
        else if (!strcmp(argv[i], "-c") && su && i + 1 < argc) cmd = argv[++i];
        else if (!strcmp(argv[i], "-i") || !strcmp(argv[i], "-l")) shell = login = 1;
        else if (!strcmp(argv[i], "-s")) shell = 1;
        else if (!strcmp(argv[i], "-E") || !strcmp(argv[i], "-n") || !strcmp(argv[i], "-H"))
            ;
        else {
            fprintf(
                stderr, su ? "usage: su [-] [USER] [-c COMMAND]\n" : "usage: sudo [-u USER] [-i | -s | COMMAND...]\n");
            return !strcmp(argv[i], "--help") ? 0 : 1;
        }
    }
    if (su) {
        if (i < argc && !strcmp(argv[i], "-")) {
            login = 1;
            i++;
        }
        if (i < argc) target = argv[i++];
        if (i + 1 < argc && !strcmp(argv[i], "-c")) cmd = argv[i + 1];
        shell = 1;
    }
    if (!shell && i >= argc) {
        fprintf(stderr, "usage: sudo [-u USER] [-i | -s | COMMAND...]\n");
        return 1;
    }
    struct passwd *t = getpwnam(target);
    if (!t) die("%s: there is no such user", target);
    t = copy(t);
    if (real) {
        if (su) {
            char q[80];
            snprintf(q, sizeof(q), "Password of %s: ", t->pw_name);
            if (!t->pw_uid)
                fprintf(stderr, "su: root has no password on VectraOS; administrators use sudo -i instead\n");
            if (ask_password(q, pw, sizeof(pw))) return 1;
            char id[16];
            snprintf(id, sizeof(id), "%u", real);
            int r = vsys(msg, sizeof(msg), "login", t->pw_name, pw, id, NULL);
            explicit_bzero(pw, sizeof(pw));
            if (r) die("%s", msg);
        } else {
            if (seteuid(real)) die("%s", strerror(errno));  // vsysd sees who really asks
            if (vsys(msg, sizeof(msg), "authorized", NULL)) {
                int ok = 0;
                char q[80];
                snprintf(q, sizeof(q), "Password of %s: ", p->pw_name);
                for (int k = 0; k < 3 && !ok; k++) {
                    if (ask_password(q, pw, sizeof(pw))) return 1;
                    ok = !vsys(msg, sizeof(msg), "authorize", pw, NULL);
                    explicit_bzero(pw, sizeof(pw));
                    if (!ok) {
                        fprintf(stderr, "sudo: %s\n", *msg ? msg : "not allowed");
                        if (strstr(msg, "administrator") || strstr(msg, "wait")) return 1;
                    }
                }
                if (!ok) return 1;
            }
            if (seteuid(0)) die("%s", strerror(errno));
        }
    }
    new_env(t, real, p->pw_name);
    become(t);
    if (login && chdir(t->pw_dir)) chdir("/");
    const char *sh = *t->pw_shell ? t->pw_shell : "/bin/sh";
    char dash[80];
    snprintf(dash, sizeof(dash), "%s%s", login ? "-" : "", strrchr(sh, '/') ? strrchr(sh, '/') + 1 : sh);
    if (cmd) execl(sh, dash, "-c", cmd, (char *)NULL);
    else if (shell && i >= argc) execl(sh, dash, (char *)NULL);
    else if (shell) {
        char b[4096] = "";
        for (; i < argc; i++) snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s%s", argv[i], i + 1 < argc ? " " : "");
        execl(sh, dash, "-c", b, (char *)NULL);
    } else {
        execvp(argv[i], argv + i);
        fprintf(stderr, "sudo: %s: %s\n", argv[i], errno == ENOENT ? "there is no such command" : strerror(errno));
        return errno == ENOENT ? 127 : 126;
    }
    die("%s: %s", sh, strerror(errno));
}
