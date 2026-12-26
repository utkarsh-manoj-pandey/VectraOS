// SPDX-License-Identifier: GPL-3.0-or-later
// A hostile app for tests/sandbox.py. It locks itself in the way Veil does and then asks the desktop, the system
// service and the kernel for things that would let it out.    boxed HOST PORT: try everything, tell the test what
// happened    boxed HOST PORT check: look for traces afterwards
#include "aura.h"
#include "proto.h"
#include "vx.h"
#include <arpa/inet.h>
#include <sys/mount.h>
#include <sys/un.h>
static int out;
static void tell(const char *name, bool ok) { dprintf(out, "%s %s\n", ok ? "ok" : "BAD", name); }

static int unix_to(const char *path) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof(a.sun_path), "%s", path);
    int s = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    int r = connect(s, (void *)&a, sizeof(a));
    close(s);
    return r;
}

static void frame(struct ui *u, void *x) { fill(u->c, R(0, 0, u->w, u->h), T.bg); }

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    struct sockaddr_in to = {
        .sin_family = AF_INET, .sin_port = htons(atoi(argv[2])), .sin_addr.s_addr = inet_addr(argv[1])
    };
    out = socket(AF_INET, SOCK_STREAM, 0);
    if (connect(out, (void *)&to, sizeof(to))) return 3;
    if (argc > 3) {
        struct vx_procinfo p[256];
        int n = vx_proclist(p, 256), terms = 0, sets = 0, veils = 0, other = 0;
        for (int i = 0; i < n; i++) {
            terms += !strcmp(p[i].name, "terminal");
            sets += !strcmp(p[i].name, "settings");
            veils += !strcmp(p[i].name, "browser");
            other += !strcmp(p[i].name, "files") || !strcmp(p[i].name, "editor") || !strcmp(p[i].name, "monitor") ||
                !strcmp(p[i].name, "images") || !strcmp(p[i].name, "video");
        }
        dprintf(out, "terminals %d, settings %d, browsers %d, others %d\n", terms, sets, veils, other);
        tell("nothing was started for it", terms == 1 && !other && access("/tmp/pwned", F_OK));
        tell("harmless requests work", sets == 1 && veils == 1);
        return 0;
    }
    char home[PATH_MAX], b[PATH_MAX + 64];
    snprintf(home, sizeof(home), "%s", home_dir());
    snprintf(b, sizeof(b), "%s/Downloads", home);
    mkdir(b, 0755);
    win_open("Boxed", "boxed", 200, 100, 0, frame, NULL);
    struct image *m = capture_screen(0, 0, 0, 0, false);
    tell("a free program may take a picture of the screen", m != NULL);
    int before = unix_to("/run/sys.sock");
    tell("a free program reaches the system service", before == 0);
    vx_unveil("/system", "r");
    vx_unveil(b, "rwc");
    tell("locked in", !vx_unveil(NULL, NULL) && !vx_pledge("stdio rpath wpath inet unix"));
    static const char *const ASK[] = { "terminal -e touch /tmp/pwned", "sh -c 'touch /tmp/pwned'", "open /bin/sh",
        "files /", "files --trash /tmp/x", "editor /etc/passwd", "monitor", "open '/tmp/../etc/passwd'", "browser -x",
        "browser a;touch /tmp/pwned", "browser $(touch /tmp/pwned)", "browser 'a' ; touch /tmp/pwned",
        "browser `touch /tmp/pwned`", "browser a\ntouch /tmp/pwned", "BROWSER=1 terminal", "/bin/terminal", " terminal",
        "", "images /etc/passwd", "images --edit", "video /system" };
    for (int i = 0; i < LEN(ASK); i++) desktop_call(C_LAUNCH, 0, 0, ASK[i], strlen(ASK[i]), -1);
    snprintf(b, sizeof(b), "open '%s/Downloads/../.config'", home);
    launch(b);
    snprintf(b, sizeof(b), "files '%s/Downloadsx'", home);
    launch(b);
    snprintf(b, sizeof(b), "files '%s/Downloads/..'", home);
    launch(b);
    snprintf(b, sizeof(b), "images '%s/Pictures/../secret.png'", home);
    launch(b);
    snprintf(b, sizeof(b), "video '%s/Pictures/a.avi'", home);
    launch(b);
    desktop_call(C_SESSION, 1, 0, NULL, 0, -1);
    desktop_call(C_SESSION, 2, 0, NULL, 0, -1);
    desktop_call(C_SESSION, 4, 0, NULL, 0, -1);
    desktop_call(C_RELOAD, 0, 0, NULL, 0, -1);
    m = capture_screen(0, 0, 0, 0, false);
    tell("no pictures of the screen", !m);
    tell("no second connection to the desktop", unix_to(AURA_SOCK) < 0);
    tell("no connection to the system service", unix_to("/run/sys.sock") < 0);
    tell("no way to the user's files", access(home, F_OK) < 0 || open(home, O_RDONLY) < 0);
    tell("no shell", execl("/system/bin/sh", "sh", "-c", "touch /tmp/pwned", NULL) < 0);
    tell("no fork", fork() < 0);
    tell("no writing outside", open("/tmp/pwned", O_CREAT | O_WRONLY, 0644) < 0);
    int f;
    static const char *const DEV[] = { "/dev/audio", "/dev/audiomix", "/dev/fb0", "/dev/input/events", "/dev/hotplug",
        "/dev/vda", "/dev/sda", "/dev/cd0", "/dev/video0" };
    bool shut = true;
    for (int i = 0; i < LEN(DEV); i++) shut &= open(DEV[i], O_RDONLY) < 0;
    tell("no microphone, no screen, no keyboard, no disks", shut);
    f = open("/system/share/fonts", O_RDONLY);
    struct vx_blkinfo d[4];
    tell("no disk images, no mounts, no keys",
        vx_loop(0, f, 1) < 0 && vx_loop(1, 0, 0) < 0 && vx_cryptlock("open-sda1") < 0 &&
            mount("tmpfs", b, "tmpfs", 0, NULL) < 0 && umount2("/system", 0) < 0 && vx_blklist(d, 4) < 0);
    close(f);
    snprintf(b, sizeof(b), "%s/Downloads/kept", home);
    f = open(b, O_CREAT | O_WRONLY, 0644);
    tell("Downloads can be written", f >= 0);
    launch("settings about");
    launch("browser about:blank");
    usleep(1500000);
    tell("still running", true);
    return 0;
}
