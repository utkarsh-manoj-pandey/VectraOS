// SPDX-License-Identifier: GPL-3.0-or-later
// edit: a small text editor for the terminal. The desktop has a bigger one (Forge).
#include "box.h"
static char **L;
static int n, cx, cy, top, left_, dirty, W, H;
static char file[PATH_MAX], note[256], *clip;
static int nclip;

// a changed line, an inserted or a removed line
struct undo {
    struct undo *next;
    int kind, y, x;
    char *s;
};

static struct undo *un;

static void push(int kind, int y, const char *s) {
    struct undo *u = xmalloc(sizeof(*u));
    u->kind = kind;
    u->y = y;
    u->x = cx;
    u->s = s ? xstrdup(s) : NULL;
    u->next = un;
    un = u;
    dirty = 1;
}

static void ins_line(int y, char *s) {
    L = xrealloc(L, (n + 2) * sizeof(*L));
    memmove(L + y + 1, L + y, (n - y) * sizeof(*L));
    L[y] = s;
    n++;
}

static void del_line(int y) {
    free(L[y]);
    memmove(L + y, L + y + 1, (n - y - 1) * sizeof(*L));
    n--;
    if (!n) ins_line(0, xstrdup(""));
}

static void undo(void) {
    struct undo *u = un;
    if (!u) {
        strcpy(note, "nothing to undo");
        return;
    }
    un = u->next;
    if (u->kind == 0) {
        free(L[u->y]);
        L[u->y] = u->s;
    } else if (u->kind == 1) del_line(u->y);
    else ins_line(u->y, u->s);
    cy = MIN(u->y, n - 1);
    cx = MIN(u->x, (int)strlen(L[cy]));
    int k = u->kind;
    free(u);
    if (un && k && un->kind == 0 && un->y == cy - (k == 1)) undo();
}

static int cols(const char *s, int to) {
    int c = 0;
    for (int i = 0; i < to && s[i]; i++)
        if (s[i] == '\t') c = c / 4 * 4 + 4;
        else if ((s[i] & 0xC0) != 0x80) c++;
    return c;
}

static int at_col(const char *s, int col) {
    int i = 0, c = 0;
    while (s[i] && c < col) {
        c = s[i] == '\t' ? c / 4 * 4 + 4 : c + 1;
        i++;
        while ((s[i] & 0xC0) == 0x80) i++;
    }
    return i;
}

static int save(void) {
    char t[PATH_MAX + 8];
    snprintf(t, sizeof(t), "%s.tmp~", file);
    struct stat s;
    int there = !stat(file, &s);
    FILE *f = fopen(t, "w");
    int direct = 0;
    if (!f) {
        f = fopen(file, "w");
        direct = 1;
    }
    if (!f) {
        snprintf(note, sizeof(note), "cannot save: %s", strerror(errno));
        return -1;
    }
    for (int i = 0; i < n; i++) {
        fputs(L[i], f);
        if (i < n - 1 || *L[i]) putc('\n', f);
    }
    int bad = fflush(f) || fsync(fileno(f));
    bad |= fclose(f) != 0;
    if (!direct) {
        if (there) {
            chmod(t, s.st_mode & 07777);
            chown(t, s.st_uid, s.st_gid);
        }
        if (bad || rename(t, file)) {
            snprintf(note, sizeof(note), "cannot save: %s", strerror(errno));
            unlink(t);
            return -1;
        }
    }
    snprintf(note, sizeof(note), "saved %d lines", n);
    dirty = 0;
    return 0;
}

static void draw(void) {
    W = term_width();
    H = term_height();
    if (cy < top) top = cy;
    if (cy >= top + H - 2) top = cy - H + 3;
    int g = snprintf(NULL, 0, "%d", n) + 1, c = cols(L[cy], cx);
    if (c < left_) left_ = c;
    if (c >= left_ + W - g - 1) left_ = c - W + g + 2;
    printf("\033[?25l\033[H\033[7m %-.*s%s\033[K\033[0m\r\n", W - 14, *file ? file : "(new file)", dirty ? " *" : "");
    for (int y = 0; y < H - 2; y++) {
        int i = top + y;
        printf("\033[K");
        if (i < n) {
            printf("\033[90m%*d \033[0m", g - 1, i + 1);
            const char *s = L[i];
            int col = 0, k = 0;
            while (s[k] && col < left_ + W - g - 1) {
                int w = 1;
                if (s[k] == '\t') {
                    w = 4 - col % 4;
                    for (int j = 0; j < w; j++)
                        if (col + j >= left_ && col + j < left_ + W - g - 1) putchar(' ');
                    k++;
                } else {
                    int e = k + 1;
                    while ((s[e] & 0xC0) == 0x80) e++;
                    if (col >= left_) fwrite((u8)s[k] < 32 ? "?" : s + k, 1, (u8)s[k] < 32 ? 1 : e - k, stdout);
                    k = e;
                }
                col += w;
            }
        }
        printf("\r\n");
    }
    printf("\033[7m%s%s\033[K\033[0m\033[%d;%dH\033[?25h", *note ? " " : "",
        *note ? note : " ^S save  ^X exit  ^F find  ^K cut line  ^U paste  ^Z undo  ^G go to line", cy - top + 2,
        c - left_ + g + 1);
    fflush(stdout);
    *note = 0;
}

static int prompt(const char *q, char *b, int m) {
    int k = strlen(b);
    for (;;) {
        printf("\033[%d;1H\033[7m %s%s\033[K\033[0m\033[%d;%dH", H, q, b, H, (int)strlen(q) + cols(b, k) + 2);
        fflush(stdout);
        int c = read_key(-1);
        if (c == 13) return 1;
        if (c == 27 || c == 3 || c == K_EOF) return 0;
        if (c == 127 || c == 8) {
            if (k) {
                k--;
                while (k && (b[k] & 0xC0) == 0x80) k--;
                b[k] = 0;
            }
        } else if (c >= 32 && c < 256 && k < m - 1) {
            b[k++] = c;
            b[k] = 0;
        }
    }
}

static void put(const char *s, int l) {
    push(0, cy, L[cy]);
    int m = strlen(L[cy]);
    L[cy] = xrealloc(L[cy], m + l + 1);
    memmove(L[cy] + cx + l, L[cy] + cx, m - cx + 1);
    memcpy(L[cy] + cx, s, l);
    cx += l;
}

int edit_main(int argc, char **argv) {
    int i0 = 1, go = 0;
    if (i0 < argc && *argv[i0] == '+') go = atoi(argv[i0++] + 1);
    if (i0 < argc) snprintf(file, sizeof(file), "%s", argv[i0]);
    FILE *f = *file ? fopen(file, "r") : NULL;
    if (*file && !f && errno != ENOENT) return warn("%s", file);
    struct stat st;
    if (f && !fstat(fileno(f), &st) && S_ISDIR(st.st_mode)) return warnx("%s is a directory", file);
    char *b = NULL;
    size_t cap = 0;
    ssize_t r;
    while (f && (r = getline(&b, &cap, f)) > 0) {
        if (b[r - 1] == '\n') b[--r] = 0;
        if (r && b[r - 1] == '\r') b[--r] = 0;
        ins_line(n, xstrdup(b));
    }
    if (f) fclose(f);
    if (!n) ins_line(0, xstrdup(""));
    if (go > 0) cy = MIN(go, n) - 1;
    char find[128] = "", line[16];
    term_raw(1);
    printf("\033[?1049h");
    int want = -1, esc = 0;
    for (;;) {
        draw();
        int c = read_key(-1);
        int len = strlen(L[cy]);
        if (c != K_UP && c != K_DOWN && c != K_PGUP && c != K_PGDN) want = -1;
        else if (want < 0) want = cols(L[cy], cx);
        (void)esc;
        switch (c) {
        case K_EOF: goto out;
        case 24:
        case 17:
            if (dirty) {
                char a[4] = "";
                if (!prompt("Save the changes? y/n ", a, 3)) break;
                if (*a == 'y' || *a == 'Y') {
                    if (!*file && !prompt("File name: ", file, sizeof(file))) break;
                    if (save()) break;
                }
            }
            goto out;
        case 19:
        case 15:
            if (!*file && !prompt("File name: ", file, sizeof(file))) break;
            save();
            break;
        case K_UP:
            if (cy) cy--;
            cx = at_col(L[cy], want);
            break;
        case K_DOWN:
            if (cy < n - 1) cy++;
            cx = at_col(L[cy], want);
            break;
        case K_PGUP:
            cy = MAX(cy - H + 3, 0);
            top = MAX(top - H + 3, 0);
            cx = at_col(L[cy], want);
            break;
        case K_PGDN:
            cy = MIN(cy + H - 3, n - 1);
            top = MIN(top + H - 3, MAX(n - 1, 0));
            cx = at_col(L[cy], want);
            break;
        case K_LEFT:
            if (cx) {
                do cx--;
                while (cx && (L[cy][cx] & 0xC0) == 0x80);
            } else if (cy) {
                cy--;
                cx = strlen(L[cy]);
            }
            break;
        case K_RIGHT:
            if (cx < len) {
                do cx++;
                while ((L[cy][cx] & 0xC0) == 0x80);
            } else if (cy < n - 1) {
                cy++;
                cx = 0;
            }
            break;
        case K_HOME:
        case 1: {
            int s = strspn(L[cy], " \t");
            cx = cx == s ? 0 : s;
            break;
        }
        case K_END:
        case 5: cx = len; break;
        case 13: {
            push(0, cy, L[cy]);
            int in = strspn(L[cy], " \t");
            if (in > cx) in = cx;
            char *t = xmalloc(len - cx + in + 1);
            memcpy(t, L[cy], in);
            strcpy(t + in, L[cy] + cx);
            L[cy][cx] = 0;
            cy++;
            ins_line(cy, t);
            push(1, cy, NULL);
            cx = in;
            break;
        }
        case 127:
        case 8:
            if (cx) {
                push(0, cy, L[cy]);
                int p = cx;
                do p--;
                while (p && (L[cy][p] & 0xC0) == 0x80);
                memmove(L[cy] + p, L[cy] + cx, len - cx + 1);
                cx = p;
            } else if (cy) {
                int pl = strlen(L[cy - 1]);
                push(0, cy - 1, L[cy - 1]);
                push(2, cy, L[cy]);
                L[cy - 1] = xrealloc(L[cy - 1], pl + len + 1);
                strcpy(L[cy - 1] + pl, L[cy]);
                del_line(cy);
                cy--;
                cx = pl;
            }
            break;
        case K_DEL:
        case 4:
            if (cx < len) {
                push(0, cy, L[cy]);
                int e = cx + 1;
                while ((L[cy][e] & 0xC0) == 0x80) e++;
                memmove(L[cy] + cx, L[cy] + e, len - e + 1);
            } else if (cy < n - 1) {
                push(0, cy, L[cy]);
                push(2, cy + 1, L[cy + 1]);
                L[cy] = xrealloc(L[cy], len + strlen(L[cy + 1]) + 1);
                strcat(L[cy], L[cy + 1]);
                del_line(cy + 1);
            }
            break;
        case 11: {
            static int last = -2;
            size_t cl = clip && last == cy ? strlen(clip) : 0;
            clip = xrealloc(clip, cl + len + 2);
            if (last != cy) {
                *clip = 0;
                nclip = 0;
            }
            strcpy(clip + cl, L[cy]);
            strcat(clip, "\n");
            nclip++;
            push(2, cy, L[cy]);
            del_line(cy);
            last = cy;
            cy = MIN(cy, n - 1);
            cx = 0;
            break;
        }
        case 21:
        case 22:
            for (char *p = clip; p && *p;) {
                size_t l = strcspn(p, "\n");
                char *t = xmalloc(l + 1);
                memcpy(t, p, l);
                t[l] = 0;
                ins_line(cy, t);
                push(1, cy, NULL);
                cy++;
                p += l + 1;
            }
            cx = 0;
            break;
        case 26: undo(); break;
        case 6:
        case 23:
            if (!prompt("Find: ", find, sizeof(find)) || !*find) break;
            for (int k = 0; k <= n; k++) {
                int y = (cy + k) % n;
                const char *p = strcasestr(L[y] + (k ? 0 : MIN(cx + 1, len)), find);
                if (p) {
                    cy = y;
                    cx = p - L[y];
                    break;
                }
                if (k == n) strcpy(note, "not found");
            }
            break;
        case 7:
            *line = 0;
            if (prompt("Go to line: ", line, sizeof(line)) && atoi(line) > 0) {
                cy = MIN(atoi(line), n) - 1;
                cx = 0;
            }
            break;
        case 12: printf("\033[2J"); break;
        case 9: put("\t", 1); break;
        default:
            if (c >= 32 && c < 256) {
                char u[4] = { c };
                int k = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
                for (int i = 1; i < k; i++) u[i] = read_key(100);
                put(u, k);
            }
        }
        cx = MIN(cx, (int)strlen(L[cy]));
    }

out:
    printf("\033[?1049l");
    term_raw(0);
    return 0;
}
