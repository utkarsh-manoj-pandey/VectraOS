// SPDX-License-Identifier: GPL-3.0-or-later
#include "gbook.h"

static struct book B;

const char *second(const char *l) {
    return l + strlen(l) + 1;  // every line got a zero behind it, and one more where its tab was
}

bool line_is(const char *l, char kind) { return *l == kind && (kind != '-' || l[1]); }

const char *line_text(const char *l) {
    if (*l == '-') return l;
    if ((*l == '$' || *l == '>') && l[1] == '!') l++;
    return strchr("=:*$>~!", *l) && *l ? l + 1 + (l[1] == ' ') : l;
}

static bool is_kind(const char *w) {
    static const char *const K[] = { "shell", "code", "apps", "topic", "system", "users", "disks" };
    for (int i = 0; i < LEN(K); i++)
        if (!strcmp(w, K[i])) return true;
    return false;
}

const struct book *book_open(void) {
    if (B.e) return &B;
    size_t n;
    char *t = read_file(share("guide"), &n);
    if (!t) return NULL;
    int lines = 0;
    for (size_t i = 0; i < n; i++) lines += t[i] == '\n', B.n += t[i] == '@' && (!i || t[i - 1] == '\n');
    B.e = calloc(B.n + 1, sizeof(*B.e));
    char **l = calloc(lines + 1, sizeof(*l)), *o = malloc(n + lines + 2);  // with room for the empty second halves
    int k = -1;
    for (char *p = t, *e; *p; p = e) {
        e = p + strcspn(p, "\n");
        if (*e) *e++ = 0;
        char *s = o, *tab = strchr(p, '\t');
        if (tab) *tab = 0;
        o = stpcpy(o, p) + 1;
        o = tab ? stpcpy(o, tab + 1) + 1 : (*o = 0, o + 1);
        if (*s == '#' && B.ngroups < 16) {
            B.group[B.ngroups] = s + 2;
            B.first[B.ngroups++] = k + 1;
        } else if (*s == '@') {
            struct entry *x = &B.e[++k];
            char *sp = strrchr(s, ' ');
            *x = (struct entry){ s + 1, "", "", "", l, 0, B.ngroups - 1 };
            if (sp && is_kind(sp + 1)) *sp = 0, x->kind = sp + 1;
        } else if (k >= 0) {
            struct entry *x = &B.e[k];
            if (*s == '=') x->what = s + 2;
            else if (*s == ':' && !*x->use) x->use = s + 2;
            else x->n++, *l++ = s;
        }
    }
    B.first[B.ngroups] = B.n;
    free(t);
    return &B;
}

int book_index(const char *name, int n) {
    if (n < 0) n = strlen(name);
    for (int i = 0; i < B.n; i++)
        if (!strncasecmp(B.e[i].name, name, n) && !B.e[i].name[n]) return i;
    return -1;
}

// ---- search -------------------------------------------------------------------------------------
static const char *const ALIKE[] = {
    // a word that people use, and those that the guide uses
    "delete",
    "rm remove rmdir",
    "remove",
    "rm delete",
    "erase",
    "rm delete remove",
    "folder",
    "directory",
    "folders",
    "folder directory",
    "directory",
    "folder",
    "rename",
    "mv",
    "move",
    "mv",
    "moving",
    "mv",
    "copy",
    "cp",
    "duplicate",
    "copy cp twice",
    "duplicates",
    "twice",
    "zip",
    "pack archive",
    "unzip",
    "unpack",
    "extract",
    "unpack unzip",
    "compress",
    "pack gzip",
    "decompress",
    "unpack",
    "internet",
    "network",
    "wifi",
    "network",
    "online",
    "internet network",
    "process",
    "program programs ps",
    "processes",
    "programs ps",
    "task",
    "program",
    "tasks",
    "programs",
    "kill",
    "end stop",
    "stop",
    "end kill",
    "quit",
    "end",
    "close",
    "end",
    "size",
    "space large",
    "big",
    "large",
    "biggest",
    "largest large",
    "largest",
    "larger large",
    "storage",
    "space disk df",
    "memory",
    "free",
    "ram",
    "memory free",
    "search",
    "find grep",
    "look",
    "find",
    "show",
    "see print list",
    "display",
    "show print",
    "view",
    "show see",
    "list",
    "ls lists",
    "print",
    "prints",
    "download",
    "wget",
    "password",
    "passwd",
    "user",
    "account",
    "users",
    "accounts",
    "admin",
    "administrator sudo",
    "root",
    "administrator sudo",
    "permission",
    "rights",
    "permissions",
    "rights",
    "shutdown",
    "switch poweroff",
    "shut",
    "switch poweroff",
    "restart",
    "again reboot",
    "reboot",
    "restart",
    "time",
    "date clock",
    "day",
    "date calendar",
    "processor",
    "cpu busy",
    "cpu",
    "processor",
    "hardware",
    "built lspci",
    "usb",
    "stick sticks disk",
    "pendrive",
    "stick usb disk",
    "flash",
    "stick",
    "drive",
    "disk",
    "drives",
    "disks",
    "compare",
    "different diff",
    "difference",
    "different diff",
    "differences",
    "different diff",
    "count",
    "wc",
    "replace",
    "sed",
    "change",
    "replace",
    "photo",
    "picture images",
    "photos",
    "pictures images",
    "image",
    "picture",
    "images",
    "pictures",
    "song",
    "music",
    "songs",
    "music",
    "sound",
    "music volume",
    "loop",
    "repeat for while",
    "python",
    "micropython",
    "compile",
    "cc tcc",
    "website",
    "web page browser",
    "help",
    "guide man",
    "manual",
    "man guide",
    "shortcut",
    "keys link",
    "shortcuts",
    "keys",
    "background",
    "nohup",
    "ip",
    "address",
    "write",
    "edit",
    "document",
    "writer",
    "spreadsheet",
    "sheets",
    "excel",
    "sheets",
    "word",
    "writer words",
    "powerpoint",
    "slides",
    "presentation",
    "slides",
    "virus",
    "antivirus",
    "malware",
    "antivirus",
    "clean",
    "cleaner",
    "map",
    "maps",
    "backup",
    "backup copy",
    "schedule",
    "calendar",
    "alarm",
    "clock",
    "version",
    "vfetch uname",
    "encrypt",
    "passphrase",
    "speed",
    "busy top",
    "slow",
    "busy top",
    "calculator",
    "calc",
    "calculate",
    "calc",
    "math",
    "calc",
    "script",
    "sh",
    "exit",
    "end exit",
};

static const char STOP[] =
    " a am an and any are at be can do does for from get have how i if in into is it its make me my of on or our please should so some something that the their them there these thing this those to use using want was we what when where which who why will with would you your all command commands ";

static bool stop_word(const char *w) {
    char k[48];
    snprintf(k, sizeof(k), " %s ", w);
    return strstr(STOP, k) != NULL;
}

static float in_text(
    const char *t, const char *w, int n) {  // 1 a whole word, less for the beginning of a word, 0 not there
    float best = 0;
    for (const char *p = t; (p = strcasestr(p, w)); p++) {
        bool a = p == t || !isalnum((u8)p[-1]), b = !isalnum((u8)p[n]);
        float s = a && b ? 1
            : a
            ? (p[n] == 's' || !strncmp(p + n, "es", 2) || !strncmp(p + n, "ing", 3) || !strncmp(p + n, "ed", 2) ? 0.9f
                                                                                                                : 0.6f)
            : n > 3 ? 0.2f
                    : 0;
        best = MAX(best, s);
        if (best == 1) break;
    }
    return best;
}

static int words_of(const char *q, char w[][32], int max) {  // the ones that matter, small letters
    int n = 0, all = 0;
    char last[32] = "";
    for (const char *p = q; *p && n < max;) {
        while (*p && !isalnum((u8)*p) && !strchr("-_.~+#", *p) && (u8)*p < 128) p++;
        int k = 0;
        while (*p && (isalnum((u8)*p) || strchr("-_.+#~", *p) || (u8)*p >= 128)) {
            if (k < 31) last[k++] = tolower((u8)*p);
            p++;
        }
        while (k && strchr(".-", last[k - 1])) k--;
        last[k] = 0;
        if (!k) continue;
        all++;
        if (!stop_word(last)) strcpy(w[n++], last);
    }
    if (!n && all) strcpy(w[n++], last);  // "which" alone
    return n;
}

static float word_score(const struct entry *x, const char *w, int n) {
    float s = 0;
    if (!strcasecmp(x->name, w)) s = 100;
    else if (n > 1 && !strncasecmp(x->name, w, n)) s = 42;
    else s = 34 * in_text(x->name, w, n);
    s = MAX(s, 32 * in_text(x->what, w, n));
    if (s < 20)
        for (int i = 0; i < x->n; i++) {
            const char *l = x->line[i];
            if (*l == '~' || *l == '>' || *l == '$') continue;
            float f = MAX(in_text(line_text(l), w, n), in_text(second(l), w, n)) * 11;
            s = MAX(s, f);
        }
    return s;
}

static float line_score(const char *l, const char *w, int n) {
    return MAX(40 * in_text(line_text(l), w, n), 16 * in_text(second(l), w, n));
}

static float each(const struct entry *x, const char *l, char w[][32], int n) {  // l: only this line of it
    float sum = 0;
    int miss = 0;
    for (int i = 0; i < n; i++) {
        int k = strlen(w[i]);
        float s = l ? line_score(l, w[i], k) : word_score(x, w[i], k);
        if (s < 30) {
            const char *a = NULL;
            for (int j = 0; j < LEN(ALIKE); j += 2)
                if (!strcmp(ALIKE[j], w[i])) a = ALIKE[j + 1];
            char one[32];
            while (a && *a) {
                int m = strcspn(a, " ");
                snprintf(one, sizeof(one), "%.*s", m, a);
                a += m + (a[m] == ' ');
                s = MAX(s, 0.8f * (l ? line_score(l, one, m) : word_score(x, one, m)));
            }
        }
        if (s < 1 && k > 4) {  // files, renaming, copied
            char base[32];
            strcpy(base, w[i]);
            if (!strcmp(base + k - 3, "ing")) base[k -= 3] = 0;
            else if (!strcmp(base + k - 2, "ed") || !strcmp(base + k - 2, "es")) base[k -= 2] = 0;
            else if (base[k - 1] == 's') base[--k] = 0;
            if (k > 2 && strcmp(base, w[i])) s = 0.8f * (l ? line_score(l, base, k) : word_score(x, base, k));
        }
        if (s < 1) miss++;
        sum += s;
    }
    return sum / n * (miss ? miss * 2 > n ? 0.15f : 0.45f : 1);
}

int book_find(const char *q, struct hit *out, int max) {
    char w[12][32];
    int n = book_open() ? words_of(q, w, 12) : 0, k = 0;
    if (!B.e) return 0;
    char one[64];  // "who am i"
    int m = 0;
    for (const char *p = q; *p && m < 63; p++)
        if (*p != ' ') one[m++] = *p;
    one[m] = 0;
    if (m > 3 && strchr(q, ' ') && (m = book_index(one, -1)) >= 0 && max > 1) out[k++] = (struct hit){ m, -1, 99 };
    if (!n) return k;
    for (int i = 0; i < B.n; i++)
        for (int j = -1; j < B.e[i].n; j++) {
            const char *l = j < 0 ? NULL : B.e[i].line[j];
            if (l && *l != '>') continue;
            float s = each(&B.e[i], l, w, n) + (l ? n > 1 ? 3 : -8 : 0);
            if (s < 5) continue;
            int at = k;
            while (at > 0 && out[at - 1].score < s) at--;
            if (at >= max) continue;
            if (k < max) k++;
            memmove(&out[at + 1], &out[at], (k - 1 - at) * sizeof(*out));
            out[at] = (struct hit){ i, j, s };
        }
    while (k > 1 && out[k - 1].score < out[0].score * 0.22f) k--;
    return k;
}

// ---- a command line, explained ------------------------------------------------------------------
static int token(const char **pp, char *b, int max) {  // 0 end, 1 a word, 3 something that joins; quotes stay
    const char *p = *pp;
    while (*p == ' ' || *p == '\t') p++;
    int n = 0;
    if (!*p) return 0;
    static const char *const J[] = { "2>&1", "&>>", "&>", "2>>", "2>", "<<<", "<<", ">>", "||", "&&", ";;", "|", ";",
        "&", ">", "<", "\n" };
    for (int i = 0; i < LEN(J); i++)
        if (!strncmp(p, J[i], strlen(J[i]))) {
            snprintf(b, max, "%s", J[i]);
            *pp = p + strlen(J[i]);
            return 3;
        }
    int deep = 0;
    char q = 0;
    for (; *p; p++) {
        if (q) {
            if (*p == '\\' && q == '"' && p[1]) {
                if (n < max - 1) b[n++] = *p++;
            } else if (*p == q) q = 0;
        } else if (*p == '\'' || *p == '"') q = *p;
        else if (*p == '\\' && p[1]) {
            if (n < max - 1) b[n++] = *p++;
        } else if (*p == '(' && n && (b[n - 1] == '$' || deep)) deep++;
        else if (*p == ')' && deep) deep--;
        else if (!deep && strchr(" \t\n|;&<>", *p)) break;
        if (n < max - 1) b[n++] = *p;
    }
    b[n] = 0;
    *pp = p;
    return 1;
}

static const char *option_of(
    const struct entry *x, const char *w, int n) {  // what the guide says about "-x" or "--long"
    for (int i = 0; i < x->n; i++) {
        const char *l = x->line[i], *t = line_text(l);
        if (*l != '-' && *l != '*') continue;
        if (!strncmp(t, w, n) && (!t[n] || strchr(" =,|", t[n]))) return second(l);
        if (*l == '*' && *w != '-') continue;
        for (const char *p = second(l); (p = strstr(p, w)); p += n)  // "; -n it is not"
            if (p > second(l) + 1 && strchr(" (", p[-1]) && p[n] == ' ') return p + n + 1;
    }
    return NULL;
}

static bool wraps(const char *c) {  // its first word is a command again
    static const char *const W[] = { "sudo", "time", "nohup", "exec", "command", "env", "xargs", "watch", "nice",
        "timeout", "builtin" };
    for (int i = 0; i < LEN(W); i++)
        if (!strcmp(c, W[i])) return true;
    return false;
}

static struct part *add(struct part *o, int *n, int max, int kind, int entry, const char *text, const char *what) {
    if (*n >= max) return NULL;
    struct part *p = &o[(*n)++];
    p->kind = kind;
    p->entry = entry;
    snprintf(p->text, sizeof(p->text), "%s", text);
    snprintf(p->what, sizeof(p->what), "%s", what);
    for (char *q = p->what; *q; q++)
        if (*q == ';' && kind == 1) *q = 0;
    return p;
}

int explain(const char *s, struct part *o, int max) {
    static const char *const J[][2] = { { "|", "what the left one prints goes into the right one" },
        { "&&", "the next one runs only if this one went well" }, { "||", "the next one runs only if this one failed" },
        { ";", "then" }, { "\n", "then" }, { "&", "runs in the background, the terminal is free again at once" },
        { ">", "writes what it prints into this file; what was in it is gone" },
        { ">>", "adds what it prints at the end of this file" }, { "<", "reads from this file" },
        { "2>", "writes error messages into this file" }, { "2>>", "adds error messages to this file" },
        { "2>&1", "error messages go where the rest goes" },
        { "&>", "writes everything it prints into this file, errors too" },
        { "&>>", "adds everything it prints to this file" }, { "<<<", "reads this text" },
        { "<<", "reads the lines that follow, up to this word" }, { ";;", "ends this case" } };
    char b[512], what[256];
    int n = 0, k, cmd = -1;
    bool want = true, file = false, value = false;
    if (!book_open()) return 0;
    while ((k = token(&s, b, sizeof(b))) && n < max) {
        if (k == 3) {
            for (int i = 0; i < LEN(J); i++)
                if (!strcmp(J[i][0], b)) add(o, &n, max, 3, -1, *b == '\n' ? "Enter" : b, J[i][1]);
            file = strchr("<>", b[strlen(b) - 1]) != NULL;
            if (!file && strcmp(b, "2>&1")) want = true, cmd = -1;
            value = false;
            continue;
        }
        if (file) {
            add(o, &n, max, 2, -1, b, !strcmp(b, "/dev/null") ? "a place where everything disappears" : "the file");
            file = false;
            continue;
        }
        if (want) {
            const char *eq = strchr(b, '=');
            if (eq && eq > b &&
                strspn(b, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") == eq - b) {
                snprintf(what, sizeof(what), "stores something under the name %.*s", (int)(eq - b), b);
                add(o, &n, max, 2, -1, b, what);
                continue;
            }
            static const char *const KEYS[][2] = { { "do", "for each one:" }, { "then", "if so:" },
                { "else", "otherwise:" }, { "done", "the end of the loop" }, { "fi", "the end of the question" },
                { "{", "these belong together" }, { "}", "the end of the group" }, { "!", "turns the answer round" },
                { "esac", "the end of the cases" } };
            bool key = false;
            for (int i = 0; i < LEN(KEYS); i++)
                if (!strcmp(KEYS[i][0], b)) add(o, &n, max, 3, -1, b, KEYS[i][1]), key = true;
            if (key) {
                want = !strchr("d", *b) || strcmp(b, "done");
                continue;
            }
            const char *nm = strrchr(b, '/');
            cmd = book_index(nm && nm[1] ? nm + 1 : b, -1);
            if (cmd >= 0) add(o, &n, max, 0, cmd, b, B.e[cmd].what);
            else add(o, &n, max, 4, -1, b, nm ? "a program in this place" : "the guide does not know this command");
            want = cmd >= 0 && (wraps(b) || !strcmp(b, "if") || !strcmp(b, "while") || !strcmp(b, "until"));
            value = false;
            continue;
        }
        const struct entry *x = cmd >= 0 ? &B.e[cmd] : NULL;
        if (*b == '-' && b[1] && x) {
            const char *eq = strchr(b, '='), *t = option_of(x, b, eq && b[1] == '-' ? eq - b : (int)strlen(b));
            if (t) add(o, &n, max, 1, -1, b, t);
            else if (b[1] != '-' && b[2]) {
                for (int i = 1; b[i]; i++) {
                    char one[3] = { '-', b[i], 0 };
                    t = option_of(x, one, 2);
                    if (!t && i > 1) {  // "-n5", "-j8": the rest belongs to the letter before
                        add(o, &n, max, 2, -1, b + i, "belongs to the option before it");
                        break;
                    }
                    add(o, &n, max, 1, -1, one, t ? t : "the guide does not know this option");
                }
            } else
                add(o, &n, max, 1, -1, b,
                    isdigit((u8)b[1]) ? "a number for this command" : "the guide does not know this option");
            value = true;
            if (wraps(x->name)) want = false;
            continue;
        }
        if (x && wraps(x->name) && (*b != '-') &&
            (!value || !strcmp(x->name, "sudo"))) {  // "nice -n 19 gzip": the number first
            want = true;
        }
        const char *t = x ? option_of(x, b, strcspn(b, "=")) : NULL;
        if (t) add(o, &n, max, 1, -1, b, t);
        else {
            const char *w = strstr(b, "$(")        ? "replaced by what the command in it prints"
                : strchr(b, '$') && *b != '\''     ? "replaced by what is stored under this name"
                : *b == '\'' || *b == '"'          ? "one text, spaces included"
                : strpbrk(b, "*?[")                ? "all names that fit this pattern"
                : strchr(b, '{') && strchr(b, ',') ? "one word for each part between the brackets"
                : *b == '~'                        ? "in your own folder"
                : value                            ? "belongs to the option, or what the command works on"
                                                   : "what the command works on";
            add(o, &n, max, 2, -1, b, w);
        }
        value = false;
    }
    return n;
}

bool looks_like_command(const char *s) {
    char b[256];
    const char *p = s;
    if (!book_open() || token(&p, b, sizeof(b)) != 1) return false;
    int i = book_index(b, -1);
    if (i < 0 || !strcmp(B.e[i].kind, "topic")) return strpbrk(s, "|") && strstr(s, " | ");
    while (*p == ' ') p++;
    if (!*p) return false;
    if (strpbrk(p, "-/.*$|<>\"'=~;&[{")) return true;
    return !strchr(p, ' ') && strcmp(B.e[i].kind, "apps");  // "cd Documents", but not "find large files"
}

bool dangerous(const char *line, char *why, int size) {
    char b[256];
    const char *p = line;
    int k;
    bool first = true, rm = false, dd = false, rec = false;
    while ((k = token(&p, b, sizeof(b)))) {
        if (k == 3) {
            first = strchr("|;&\n", *b) != NULL;
            rm = dd = rec = false;
            if (*b == '>') {
                const char *q = p;
                char t[64];
                if (token(&q, t, sizeof(t)) == 1 && !strncmp(t, "/dev/", 5) && strcmp(t, "/dev/null") &&
                    strcmp(t, "/dev/tty"))
                    return snprintf(why, size, "This writes over %s itself, and everything on it is lost.", t), true;
            }
            continue;
        }
        if (first) {
            if (!strcmp(b, "sudo") || !strcmp(b, "time") || strchr(b, '=')) continue;
            first = false;
            rm = !strcmp(b, "rm") || !strcmp(b, "shred");
            dd = !strcmp(b, "dd");
            if (!strncmp(b, "mkfs", 4)) return snprintf(why, size, "This empties a disk."), true;
            if (!strcmp(b, "vdisk")) rec = true;
            continue;
        }
        if (rm) return snprintf(why, size, "This deletes files at once. They do not go into the trash."), true;
        if (dd && !strncmp(b, "of=/dev/", 8))
            return snprintf(why, size, "This writes over %s, and everything on it is lost.", b + 3), true;
        if (rec && strstr(" table delete format write ", sfmt(" %s ", b)))
            return snprintf(why, size, "This changes a disk, and what is on it is lost."), true;
        if (!strcmp(b, "-delete"))
            return snprintf(why, size, "This deletes the files it finds at once. They do not go into the trash."), true;
    }
    return false;
}
