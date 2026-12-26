// SPDX-License-Identifier: GPL-3.0-or-later
// login-shell: asks for a name and password on the text console and starts a shell. Runs as root, started by init.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <termios.h>
#include "userenv.h"
#include "vx.h"

static int line(const char *prompt, char *b, size_t n, int echo) {
    struct termios o, x;
    tcgetattr(0, &o);
    x = o;
    x.c_lflag |= ICANON | ISIG | ECHO | ECHOE;
    x.c_iflag |= ICRNL;
    if (!echo) x.c_lflag &= ~ECHO;
    tcsetattr(0, TCSAFLUSH, &x);
    printf("%s", prompt);
    fflush(stdout);
    ssize_t k = read(0, b, n - 1);
    tcsetattr(0, TCSAFLUSH, &o);
    if (!echo) putchar('\n');
    if (k <= 0) return -1;
    b[k] = 0;
    b[strcspn(b, "\r\n")] = 0;
    return 0;
}

int main(void) {
    if (geteuid()) {
        fprintf(stderr, "login-shell is started by the system; use su to change the user\n");
        return 1;
    }
    char name[64], pw[256], msg[256], h[65];
    int live = !access("/run/live", F_OK), con = open("/dev/console", O_RDWR);
    if (con >= 0) {
        dup2(con, 0);
        dup2(con, 1);
        dup2(con, 2);
        if (con > 2) close(con);
    }
    if (getsid(0) != getpid()) setsid();
    ioctl(0, TIOCSCTTY, 1);
    for (int i = 0; i < 50 && access("/run/sys.sock", F_OK); i++) usleep(100000);
    for (int first = 1;; first = 0) {
        gethostname(h, sizeof(h));
        printf("\n\033[1;35mVectraOS\033[0m %s on %s\n", VECTRA_VERSION, h);
        if (live) strcpy(name, "live");
        else {
            if (line("Name: ", name, sizeof(name), 1)) {
                sleep(1);
                continue;
            }
            if (!*name) continue;
            if (line("Password: ", pw, sizeof(pw), 0)) continue;
            int r = vsys(msg, sizeof(msg), "login", name, pw, NULL);
            explicit_bzero(pw, sizeof(pw));
            if (r) {
                printf("%s\n", *msg ? msg : "wrong name or password");
                sleep(1);
                continue;
            }
        }
        struct passwd *p = getpwnam(name);
        if (!p) {
            printf("There is no user %s.\n", name);
            sleep(1);
            continue;
        }
        if (live && first) printf("This is the live system. Your disks stay untouched until you install it.\n");
        fflush(stdout);
        pid_t c = fork();
        if (!c) {
            const char *sh = *p->pw_shell ? p->pw_shell : "/bin/sh";
            static const char *const keep[] = { "TERM", "LANG", "TZ" };
            char *v[3];
            for (int i = 0; i < 3; i++) v[i] = getenv(keep[i]) ? strdup(getenv(keep[i])) : NULL;
            clearenv();
            for (int i = 0; i < 3; i++)
                if (v[i]) setenv(keep[i], v[i], 1);
            setenv("HOME", p->pw_dir, 1);
            setenv("USER", p->pw_name, 1);
            setenv("LOGNAME", p->pw_name, 1);
            setenv("SHELL", sh, 1);
            user_env(p->pw_dir);
            fchown(0, p->pw_uid, p->pw_gid);
            setpgid(0, 0);
            signal(SIGTTOU, SIG_IGN);
            tcsetpgrp(0, getpid());
            signal(SIGTTOU, SIG_DFL);
            if (initgroups(p->pw_name, p->pw_gid) || setgid(p->pw_gid) || setuid(p->pw_uid)) {
                perror("login");
                _exit(1);
            }
            if (chdir(p->pw_dir)) chdir("/");
            execl(sh, "-sh", (char *)NULL);
            perror(sh);
            _exit(127);
        }
        int st;
        while (waitpid(c, &st, 0) < 0 && errno == EINTR);
        signal(SIGTTOU, SIG_IGN);
        tcsetpgrp(0, getpgrp());
        signal(SIGTTOU, SIG_DFL);
        fchown(0, 0, 0);
        printf("\033[0m\n");
        if (WIFEXITED(st) && WEXITSTATUS(st) == 127) sleep(2);
    }
}
