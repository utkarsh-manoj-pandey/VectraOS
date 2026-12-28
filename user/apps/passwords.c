// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Passwords: a vault for logins, cards, notes and keys. The file is encrypted with ChaCha20-Poly1305; the key
// comes from the master password through Argon2id (the kernel does that, 16 MB and 3 rounds), so that guessing is slow.
//   "VXPW1" kind(1 Argon2id, 2 PBKDF2-SHA-256) rounds(u32) salt(16) nonce(12) | encrypted text | tag(16)
// The text has one line per field, "key<tab>value", and an empty line after each entry. Nothing readable is ever
// written.
#include <sys/random.h>
#include "apps.h"
#include <bearssl.h>
#include "http.h"
#include "words.h"
const char *word_list(void);
const char *word_list(void) { return WORDS; }

#ifndef VX_HOST
#define ROUNDS 600000
#else
#define ROUNDS 2000  // tests are full of memory checkers
#endif

enum { F_TITLE, F_USER, F_PASS, F_SITE, F_CODE, F_NOTE, F_PAST, NF };
enum { LOGIN, CARD, NOTE_, KEY, NKINDS };
static const char *const KEYS[NF] = { "title", "user", "password", "site", "code", "note", "past" };
static const char *const KIND[NKINDS] = { "Login", "Card", "Note", "Key" },
                         *const KICON[NKINDS] = { "globe", "credit-card", "note", "key" };
static const char *const LABEL[NKINDS][NF] = {
    { "Name", "User name", "Password", "Website", "One-time code", "Notes" },
    { "Name", "Name on the card", "Number", "Valid until", "Security code", "Notes" },
    { "Name", NULL, NULL, NULL, NULL, "Text" },
    { "Name", "For whom", "Key", "Program or network", NULL, "Notes" },
};

struct entry {
    char *f[NF];
    int kind, star;
    time_t made, changed;  // of the password
};

static struct entry *E;
static int nE;
static u8 head[38], key[32];
static bool open_, exists_;
static double touched;
static struct {
    int minutes, clip;
} O = { 5, 30 };

static void wipe(void *p, size_t n) {
    memset(p, 0, n);
    __asm__ volatile("" ::"r"(p) : "memory");
}

static void drop(char *s) {
    if (s) wipe(s, strlen(s));
    free(s);
}

static const char *vault(void) { return sfmt("%s/.local/share/passwords/vault", home_dir()); }

// ---- the file -----------------------------------------------------------------------------------
static bool derive(const char *pw, const u8 *h, u8 *out) {
    if (h[5] == 1) return !vx_kdf(pw, strlen(pw), h + 10, out);
    u32 n;
    memcpy(&n, h + 6, 4);
    if (h[5] != 2 || !n || n > 10000000) return false;
    br_hmac_key_context k;
    br_hmac_context c;
    u8 a[32], one[4] = { 0, 0, 0, 1 };
    br_hmac_key_init(&k, &br_sha256_vtable, pw, strlen(pw));
    br_hmac_init(&c, &k, 0);
    br_hmac_update(&c, h + 10, 16);
    br_hmac_update(&c, one, 4);
    br_hmac_out(&c, a);
    memcpy(out, a, 32);
    for (u32 i = 1; i < n; i++) {
        br_hmac_init(&c, &k, 0);
        br_hmac_update(&c, a, 32);
        br_hmac_out(&c, a);
        for (int j = 0; j < 32; j++) out[j] ^= a[j];
    }
    wipe(&k, sizeof(k));
    return true;
}

static void put_text(FILE *f, const char *k, const char *v) {
    fprintf(f, "%s\t", k);
    for (; *v; v++) {
        if (*v == '\n') fputs("\\n", f);
        else if (*v == '\\') fputs("\\\\", f);
        else fputc(*v, f);
    }
    fputc('\n', f);
}

static char *all_text(size_t *n) {
    char *b = NULL;
    FILE *f = open_memstream(&b, n);
    fprintf(f, "options\t%d %d\n\n", O.minutes, O.clip);
    for (int i = 0; i < nE; i++) {
        fprintf(f, "kind\t%d %d %ld %ld\n", E[i].kind, E[i].star, (long)E[i].made, (long)E[i].changed);
        for (int k = 0; k < NF; k++)
            if (E[i].f[k] && *E[i].f[k]) put_text(f, KEYS[k], E[i].f[k]);
        fputc('\n', f);
    }
    fclose(f);
    return b;
}

static int save(void) {
    size_t n;
    char *t = all_text(&n);
    u8 *b = malloc(38 + n + 16);
    if (getrandom(head + 26, 12, 0) != 12) return -1;
    memcpy(b, head, 38);
    memcpy(b + 38, t, n);
    wipe(t, n);
    free(t);
    br_poly1305_ctmul_run(key, b + 26, b + 38, n, b, 38, b + 38 + n, br_chacha20_ct_run, 1);
    char p[PATH_MAX], old[PATH_MAX + 8];
    snprintf(p, sizeof(p), "%s", vault());
    snprintf(old, sizeof(old), "%s.old", p);
    mkdirs(sfmt("%s/.local/share/passwords", home_dir()));
    chmod(sfmt("%s/.local/share/passwords", home_dir()), 0700);
    if (!access(p, R_OK)) {  // the version before stays, in case something goes wrong
        unlink(old);
        link(p, old);
    }
    mode_t m = umask(077);
    int r = write_file(p, b, 38 + n + 16);
    umask(m);
    chmod(p, 0600);
    free(b);
    return r;
}

static void save_or_say(void) {
    if (save()) say(sfmt("The vault could not be written: %s", strerror(errno)), true);
}

static void set_field(struct entry *e, int k, const char *v) {
    drop(e->f[k]);
    e->f[k] = strdup(v);
}

static struct entry *add(void) {
    E = realloc(E, (nE + 1) * sizeof(*E));
    struct entry *e = &E[nE++];
    *e = (struct entry){ .made = time(NULL), .changed = time(NULL) };
    for (int i = 0; i < NF; i++) e->f[i] = strdup("");
    return e;
}

static void parse(char *t) {
    struct entry *e = NULL;
    for (char *l = t, *nl; *l; l = nl) {
        nl = l + strcspn(l, "\n");
        if (*nl) *nl++ = 0;
        char *v = strchr(l, '\t'), *o;
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(l, "options")) sscanf(v, "%d %d", &O.minutes, &O.clip);
        else if (!strcmp(l, "kind")) {
            long a = 0, b = 0;
            e = add();
            sscanf(v, "%d %d %ld %ld", &e->kind, &e->star, &a, &b);
            e->kind = e->kind < 0 || e->kind >= NKINDS ? 0 : e->kind;
            e->made = a;
            e->changed = b;
        } else if (e) {
            o = v;
            for (char *p = v; *p; p++) *o++ = *p == '\\' && p[1] ? *++p == 'n' ? '\n' : *p : *p;
            *o = 0;
            for (int k = 0; k < NF; k++)
                if (!strcmp(l, KEYS[k])) set_field(e, k, v);
        }
    }
}

static int by_title(const void *a, const void *b) {
    return strcasecmp(((const struct entry *)a)->f[0], ((const struct entry *)b)->f[0]);
}

static void sort(void) {
    if (nE) qsort(E, nE, sizeof(*E), by_title);
}

static const char *unlock(const char *pw) {  // NULL, or what is wrong
    size_t n;
    u8 *b = (u8 *)read_file(vault(), &n), tag[16];
    if (!b) return strerror(errno);
    if (n < 38 + 16 || memcmp(b, "VXPW1", 5)) {
        free(b);
        return "This file is not a vault of Vectra Passwords";
    }
    memcpy(head, b, 38);
    if (!derive(pw, head, key)) {
        free(b);
        return "The key cannot be calculated here";
    }
    br_poly1305_ctmul_run(key, b + 26, b + 38, n - 54, b, 38, tag, br_chacha20_ct_run, 0);
    int bad = 0;
    for (int i = 0; i < 16; i++) bad |= tag[i] ^ b[n - 16 + i];
    if (!bad) {
        b[n - 16] = 0;
        parse((char *)b + 38);
        sort();
        open_ = true;
        touched = now_s();
    } else wipe(key, 32);
    wipe(b, n);
    free(b);
    return bad ? "This is not the right password" : NULL;
}

static bool new_key(const char *pw) {
    u32 n = ROUNDS;
    memcpy(head, "VXPW1", 5);
    if (getrandom(head + 10, 16, 0) != 16) return false;
    head[5] = 1;
    memset(head + 6, 0, 4);
    if (derive(pw, head, key)) return true;
    head[5] = 2;
    memcpy(head + 6, &n, 4);
    return derive(pw, head, key);
}

static int sel = -1;
static bool editing;
static struct entry draft;

static void draft_drop(void) {
    for (int i = 0; i < NF; i++) drop(draft.f[i]), draft.f[i] = NULL;
    editing = false;
}

static void lock_now(void) {
    for (int i = 0; i < nE; i++)
        for (int k = 0; k < NF; k++) drop(E[i].f[k]);
    free(E);
    E = NULL;
    nE = 0;
    sel = -1;
    draft_drop();
    wipe(key, 32);
    open_ = false;
}

// ---- how good is a password ---------------------------------------------------------------------
static const char COMMON[] =
    " password passwort passw0rd qwerty qwertz azerty letmein welcome admin iloveyou monkey dragon football baseball master sunshine princess shadow michael "
    "superman batman trustno1 starwars whatever freedom login hello charlie donald secret summer winter spring autumn test guest root pass google facebook "
    "india cricket krishna lovely jesus soccer ninja mustang jordan killer pepper abc123 computer internet samsung ";

static float bits(const char *s) {  // of surprise, for somebody who knows how people choose passwords
    float sum = 0;
    int pool = 0, n = strlen(s);
    char low[256];
    snprintf(low, sizeof(low), "%s", s);
    for (char *p = low; *p; p++) *p = tolower((u8)*p);
    for (const char *p = s; *p; p++)
        pool |= islower((u8)*p) ? 1 : isupper((u8)*p) ? 2 : isdigit((u8)*p) ? 4 : (u8)*p > 127 ? 16 : 8;
    float each = log2f((pool & 1 ? 26 : 0) + (pool & 2 ? 26 : 0) + (pool & 4 ? 10 : 0) + (pool & 8 ? 33 : 0) +
        (pool & 16 ? 100 : 0) + 0.001f);
    for (int i = 0; i < n && i < 255;) {
        int best = 0;
        float cost = 0;
        for (int k = MIN(n - i, 12); k >= 4 && !best; k--) {
            char w[16];
            snprintf(w, sizeof(w), " %.*s ", k, low + i);
            if (strstr(COMMON, w)) best = k, cost = 6;
            else if (strstr(WORDS, w) || (!strncmp(WORDS, w + 1, k + 1))) best = k, cost = 11;
        }
        if (!best) {  // aaaa, 1234, dcba, qwer
            int k = 1;
            static const char *const ROW[] = { "qwertyuiop", "asdfghjkl", "zxcvbnm", "1234567890" };
            if (i + 2 < n) {
                int d = low[i + 1] - low[i];
                if (d >= -1 && d <= 1)
                    while (i + k < n && low[i + k] - low[i + k - 1] == d) k++;
            }
            for (int r = 0; r < 4; r++) {
                const char *q = strchr(ROW[r], low[i]);
                int m = 0;
                while (q && q[m] && low[i + m] == q[m]) m++;
                k = MAX(k, m);
            }
            if (k >= 3) best = k, cost = each + 2;
        }
        if (!best && i + 4 <= n &&
            ((!strncmp(s + i, "19", 2) || !strncmp(s + i, "20", 2)) && isdigit((u8)s[i + 2]) && isdigit((u8)s[i + 3])))
            best = 4, cost = 6.5f;
        if (!best) best = 1, cost = each;
        sum += cost;
        i += best;
    }
    return sum;
}

static const char *grade(float b, color *c) {
    *c = b < 40 ? T.bad : b < 60 ? T.warn : T.good;
    return b < 28 ? "Very weak" : b < 40 ? "Weak" : b < 60 ? "Fair" : b < 80 ? "Good" : "Very good";
}

static void meter(struct ui *u, struct rect r, const char *pw) {
    color c;
    float b = bits(pw);
    const char *g = grade(b, &c);
    if (!*pw) return;
    struct rect bar = R(r.x, r.y + r.h / 2 - 2, r.w - 92, 4);
    round_fill(u->c, bar, 2, T.field);
    round_fill(u->c, R(bar.x, bar.y, bar.w * clampf(b / 90, 0.04f, 1), 4), 2, c);
    text_in(u->c, R(r.x + r.w - 84, r.y, 84, r.h), A_RIGHT, F_MED, T.fs - 1.5f, g, c);
}

// ---- making passwords ---------------------------------------------------------------------------
static struct {
    float len, words;
    int kind, upper, digits, signs, clear;
    char out[256];
} G = { 20, 5, 0, 1, 1, 1, 1, "" };

static u32 below(u32 n) {  // evenly
    u32 v;
    do getrandom(&v, 4, 0);
    while (v >= 0xFFFFFFFFu / n * n);
    return v % n;
}

static void generate(void) {
    char *o = G.out;
    if (G.kind == 1) {
        int n = (int)(G.words + 0.5f), dig = G.digits ? (int)below(n) : -1;
        for (int i = 0; i < n; i++) {
            const char *p = WORDS;
            for (u32 k = below(NWORDS); k--;) p = strchr(p, ' ') + 1;
            if (i) *o++ = '-';
            char *w = o;
            while (*p != ' ') *o++ = *p++;
            if (G.upper) *w = toupper((u8)*w);
            if (i == dig) *o++ = '0' + below(10);
        }
        *o = 0;
        return;
    }
    const char *set[4] = { G.clear ? "abcdefghijkmnpqrstuvwxyz" : "abcdefghijklmnopqrstuvwxyz",
        G.clear ? "ABCDEFGHJKLMNPQRSTUVWXYZ" : "ABCDEFGHIJKLMNOPQRSTUVWXYZ", G.clear ? "23456789" : "0123456789",
        G.clear ? "!#$%&*+-=?@_" : "!\"#$%&'()*+,-./:;<=>?@[]^_{|}~" };
    bool on[4] = { G.kind == 0, G.kind == 0 && G.upper, G.kind == 2 || G.digits, G.kind == 0 && G.signs };
    char all[128] = "";
    int n = G.kind == 2 ? (int)(G.len + 0.5f) : (int)(G.len + 0.5f);
    for (int i = 0; i < 4; i++)
        if (on[i]) strcat(all, set[i]);
    for (;;) {
        bool has[4] = { 0 };
        for (int i = 0; i < n; i++) {
            o[i] = all[below(strlen(all))];
            for (int k = 0; k < 4; k++) has[k] |= on[k] && strchr(set[k], o[i]);
        }
        o[n] = 0;
        if (n < 4 || (has[0] == on[0] && has[1] == on[1] && has[2] == on[2] && has[3] == on[3]))
            return;  // every chosen kind is in it
    }
}

// ---- one-time codes (RFC 6238) ------------------------------------------------------------------
static int code32(const char *s, u8 *out, int max) {
    int n = 0;
    u32 v = 0;
    for (int b = 0; *s && *s != '&' && n < max; s++) {
        int c = toupper((u8)*s), d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= '2' && c <= '7' ? c - '2' + 26 : -1;
        if (d < 0) {
            if (c == ' ' || c == '-' || c == '=') continue;
            return 0;
        }
        v = v << 5 | d;
        if ((b += 5) >= 8) out[n++] = v >> (b -= 8);
    }
    return n;
}

static bool totp(const char *s, time_t t, char *out, int *left, int *period) {
    u8 k[128], m[64], c[8];
    int digits = 6, per = 30;
    const br_hash_class *h = &br_sha1_vtable;
    const char *q;
    if (!strncasecmp(s, "otpauth://", 10)) {
        if ((q = strstr(s, "digits="))) digits = atoi(q + 7);
        if ((q = strstr(s, "period="))) per = atoi(q + 7);
        if ((q = strstr(s, "algorithm=")))
            h = strstr(q, "512") ? &br_sha512_vtable : strstr(q, "256") ? &br_sha256_vtable : h;
        if (!(q = strstr(s, "secret="))) return false;
        s = q + 7;
    }
    int n = code32(s, k, sizeof(k));
    if (n < 5 || digits < 6 || digits > 9 || per < 5 || per > 3600) return false;
    u64 step = t / per;
    for (int i = 0; i < 8; i++) c[i] = step >> (56 - 8 * i);
    br_hmac_key_context hk;
    br_hmac_context hc;
    br_hmac_key_init(&hk, h, k, n);
    br_hmac_init(&hc, &hk, 0);
    br_hmac_update(&hc, c, 8);
    int size = br_hmac_out(&hc, m), o = m[size - 1] & 15;
    u32 v = (m[o] & 127) << 24 | m[o + 1] << 16 | m[o + 2] << 8 | m[o + 3], mod = 1;
    for (int i = 0; i < digits; i++) mod *= 10;
    snprintf(out, 16, "%0*u", digits, v % mod);
    *left = per - t % per;
    *period = per;
    return true;
}

// ---- lists of other programs --------------------------------------------------------------------
static char *cell(char **p, bool *end) {  // the next cell of a CSV line, in place
    char *s = *p, *o = s, *r = s;
    *end = false;
    if (*s == '"') {
        for (s++; *s; s++) {
            if (*s == '"' && s[1] == '"') *o++ = *s++;
            else if (*s == '"') break;
            else *o++ = *s;
        }
        if (*s) s++;
        while (*s && *s != ',' && *s != '\n') s++;
    } else
        while (*s && *s != ',' && *s != '\n') *o++ = *s++;
    if (*s != ',') *end = true;
    if (*s) s++;
    if (o > r && o[-1] == '\r') o--;
    *o = 0;
    *p = s;
    return r;
}

static const char *site_name(const char *url) {
    const char *a = strstr(url, "://");
    a = a ? a + 3 : url;
    if (!strncmp(a, "www.", 4)) a += 4;
    return sfmt("%.*s", (int)strcspn(a, "/:?#"), a);
}

static int import(
    char *t) {  // Chrome, Edge, Firefox, Safari, Bitwarden, KeePass, 1Password, LastPass; -1: no password column
    static const char *const NAME[NF][8] = { { "title", "name", "account", "label" },
        { "username", "login_username", "login name", "user", "login", "user name", "email" },
        { "password", "login_password", "pass" }, { "url", "login_uri", "website", "web site", "uri", "urls" },
        { "otpauth", "login_totp", "totp", "otp", "one-time password" },
        { "notes", "note", "comments", "extra", "notesplain" } };
    int col[64], n = 0, k = 0;
    bool end = false, any = false;
    if (!strncmp(t, "\xEF\xBB\xBF", 3)) t += 3;
    while (!end && k < 64) {
        char *c = cell(&t, &end);
        col[k] = -1;
        for (int f = 0; f < NF - 1; f++)
            for (int i = 0; i < 8 && NAME[f][i]; i++)
                if (!strcasecmp(c, NAME[f][i])) col[k] = f, any |= f == F_PASS;
        k++;
    }
    if (!any) return -1;
    while (*t) {
        struct entry e = { .made = time(NULL), .changed = time(NULL) };
        end = false;
        for (int i = 0; !end; i++) {
            char *c = cell(&t, &end);
            if (i < k && col[i] >= 0 && *c && !e.f[col[i]]) e.f[col[i]] = c;
        }
        if (!e.f[F_PASS] && !e.f[F_USER] && !e.f[F_NOTE]) continue;
        const char *title = e.f[0] ? e.f[0] : site_name(e.f[F_SITE] ? e.f[F_SITE] : "Login");
        bool twice = false;
        for (int i = 0; i < nE && !twice; i++)
            twice = !strcmp(E[i].f[F_USER], e.f[F_USER] ? e.f[F_USER] : "") &&
                !strcmp(E[i].f[F_PASS], e.f[F_PASS] ? e.f[F_PASS] : "") &&
                !strcmp(E[i].f[F_SITE], e.f[F_SITE] ? e.f[F_SITE] : "") && !strcmp(E[i].f[0], title);
        if (twice) continue;
        struct entry *x = add();
        x->kind = e.f[F_PASS] || e.f[F_USER] ? LOGIN : NOTE_;
        set_field(x, 0, title);
        for (int f = 1; f < NF; f++)
            if (e.f[f]) set_field(x, f, e.f[f]);
        n++;
    }
    sort();
    return n;
}

static void csv(FILE *f, const char *s, char after) {
    fputc('"', f);
    for (; *s; s++) {
        if (*s == '"') fputc('"', f);
        fputc(*s, f);
    }
    fprintf(f, "\"%c", after);
}

static int export(const char *path) {
    int d = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *f = d < 0 ? NULL : fdopen(d, "w");
    if (!f) return -1;
    fputs("name,url,username,password,otpauth,notes\n", f);
    for (int i = 0; i < nE; i++) {
        static const int COL[] = { F_TITLE, F_SITE, F_USER, F_PASS, F_CODE, F_NOTE };
        for (int k = 0; k < 6; k++) csv(f, E[i].f[COL[k]], k < 5 ? ',' : '\n');
    }
    return fclose(f);
}

// ---- known leaks: only the first 5 of 40 letters of a fingerprint leave this computer -------------
static struct task leak;
static struct {
    char hash[41];
    long times;
} *leaks;
static int nleaks, leak_bad;
static bool leaks_known;

static void sha1_hex(const char *s, char *o) {
    br_sha1_context c;
    u8 h[20];
    br_sha1_init(&c);
    br_sha1_update(&c, s, strlen(s));
    br_sha1_out(&c, h);
    for (int i = 0; i < 20; i++) sprintf(o + 2 * i, "%02X", h[i]);
}

static void leak_fn(struct task *t) {
    const char *base = getenv("PW_SERVER") ? getenv("PW_SERVER") : "https://api.pwnedpasswords.com/range";
    leak_bad = 0;
    for (int i = 0; i < nleaks && !t->stop; i++) {
        struct http_opts o = { .max_size = 1 << 20, .timeout = 20, .headers = "Add-Padding: true\r\n" };
        struct http_result h = { 0 };
        t->progress = (float)i / nleaks;
        leaks[i].times = -1;
        if (!http_get(sfmt("%s/%.5s", base, leaks[i].hash), &o, &h) && h.status == 200 && h.body) {
            char *p = strcasestr(h.body, leaks[i].hash + 5);
            leaks[i].times = p ? atol(p + 36) : 0;
        } else leak_bad++, snprintf(t->note, sizeof(t->note), "%s", *h.error ? h.error : "The server did not answer");
        http_free(&h);
        task_wake(t);
    }
}

static void leak_done(struct task *t) {
    t->state = 0;
    leaks_known = leak_bad < nleaks;
    if (leak_bad) say(t->note, true);
}

static void leak_start(void) {
    free(leaks);
    leaks = calloc(nE + 1, sizeof(*leaks));
    nleaks = 0;
    for (int i = 0; i < nE; i++) {
        if (E[i].kind != LOGIN || !*E[i].f[F_PASS]) continue;
        sha1_hex(E[i].f[F_PASS], leaks[nleaks].hash);
        bool twice = false;
        for (int k = 0; k < nleaks; k++) twice |= !strcmp(leaks[k].hash, leaks[nleaks].hash);
        nleaks += !twice;
    }
    leak = (struct task){ 0 };
    task_start(&leak, leak_fn, leak_done, NULL);
}

static long leaked(const char *pw) {
    char h[41];
    if (!leaks_known || !*pw) return 0;
    sha1_hex(pw, h);
    for (int i = 0; i < nleaks; i++)
        if (!strcmp(leaks[i].hash, h)) return MAX(leaks[i].times, 0);
    return 0;
}

// ---- the window ---------------------------------------------------------------------------------
static struct win *win;
static int page;  // 0 all, 1 favourites, 2.. kinds, 10 check, 11 generator, 12 options
static char find[80], pw1[256], pw2[256], pw0[256];
static struct scroll lsc, dsc, csc;
static struct picker pick;
static bool shown[NF], ask_export, focus_find = true, focus_edit;
static const char *wrong;

static void copy_secret(const char *s, const char *what) {
    clipboard_secret(s, O.clip);
    say(sfmt("%s copied, forgotten in %d seconds", what, O.clip), false);
}

static void welcome_page(struct ui *u, struct rect r) {  // locked, or used for the first time
    r = center(r, 340, exists_ ? 250 : 400);
    round_fill(u->c, R(r.x + r.w / 2 - 34, r.y, 68, 68), 20, alpha(T.accent, 0.18f));
    icon(u->c, "lock", R(r.x + r.w / 2 - 17, r.y + 17, 34, 34), T.accent);
    cut_top(&r, 82);
    text_in(u->c, cut_top(&r, 28), A_CENTER, F_BOLD, 19, exists_ ? "Your vault is locked" : "Make your vault", T.text);
    if (!exists_) {
        text_wrap(u->c, cut_top(&r, 66), A_CENTER, F_REG, T.fs,
            "Choose one long password for all the others. Nobody can open the vault without it, and nobody can tell you what it was.",
            T.dim);
    }
    cut_top(&r, 8);
    int e = textbox(u, cut_top(&r, 38), pw1, sizeof(pw1), "Master password", E_PASSWORD | E_FOCUS);
    if (e == 1) wrong = NULL;
    if (exists_) {
        cut_top(&r, 10);
        if (button(u, cut_top(&r, 38), "Unlock", *pw1 ? B_PRIMARY : B_OFF) || e == 2) {
            wrong = unlock(pw1);
            wipe(pw1, sizeof(pw1));
            focus_find = true;
            u->focus = 0;
        }
    } else {
        struct rect m = cut_top(&r, 22);
        meter(u, m, pw1);
        int f = textbox(u, cut_top(&r, 38), pw2, sizeof(pw2), "Once more", E_PASSWORD);
        if (f == 1) wrong = NULL;
        cut_top(&r, 10);
        if (button(u, cut_top(&r, 38), "Make the vault", *pw1 && *pw2 ? B_PRIMARY : B_OFF) || f == 2) {
            if (strcmp(pw1, pw2)) wrong = "The two are not the same";
            else if (strlen(pw1) < 8) wrong = "At least 8 letters, better four or five words";
            else if (!new_key(pw1)) wrong = "No random numbers";
            else if (open_ = true, save()) wrong = strerror(errno), open_ = false;
            else {
                exists_ = true;
                touched = u->t;
                wrong = NULL;
                wipe(pw1, sizeof(pw1));
                wipe(pw2, sizeof(pw2));
            }
        }
    }
    if (wrong) text_wrap(u->c, R(r.x, r.y + 8, r.w, 40), A_CENTER, F_MED, T.fs, wrong, T.bad);
}

static bool matches(const struct entry *e) {
    if (page == 1 && !e->star) return false;
    if (page >= 2 && page < 2 + NKINDS && e->kind != page - 2) return false;
    return !*find || strcasestr(e->f[F_TITLE], find) || strcasestr(e->f[F_USER], find) ||
        strcasestr(e->f[F_SITE], find) || strcasestr(e->f[F_NOTE], find);
}

static void letter(struct ui *u, struct rect r, const struct entry *e) {  // a coloured square with the first letter
    u64 h = hash_bytes(e->f[0], strlen(e->f[0]), 7);
    color c = hsv((h % 97) / 97.0f, 0.5f, T.dark ? 0.62f : 0.72f);
    round_fill(u->c, r, 9, c);
    u32 cp = 0;
    int n = utf8_get(e->f[0], &cp);
    char s[8];
    snprintf(s, sizeof(s), "%.*s", n, e->f[0]);
    *s = toupper((u8)*s);
    if (e->kind == LOGIN && n) text_in(u->c, r, A_CENTER, F_BOLD, r.h * 0.48f, s, 0xFFFFFFFF);
    else icon(u->c, KICON[e->kind], inset(r, r.h * 0.26f), 0xFFFFFFFF);
}

static void edit_start(int i, int kind) {
    draft_drop();
    draft = (struct entry){ .kind = kind, .made = time(NULL), .changed = time(NULL) };
    if (i >= 0) draft = E[i];
    for (int k = 0; k < NF; k++) {
        char *b = calloc(1, 4096);
        snprintf(b, 4096, "%s", i >= 0 ? E[i].f[k] : "");
        draft.f[k] = b;
    }
    sel = i;
    editing = focus_edit = true;
    memset(shown, 0, sizeof(shown));
}

static void edit_keep(void) {
    if (!*draft.f[F_TITLE])
        snprintf(draft.f[F_TITLE], 200, "%s", *draft.f[F_SITE] ? site_name(draft.f[F_SITE]) : KIND[draft.kind]);
    struct entry *e = sel >= 0 ? &E[sel] : add();
    if (*e->f[F_PASS] && strcmp(e->f[F_PASS], draft.f[F_PASS])) {  // the last five stay
        char *old = strdup(sfmt("%ld %s\n%s", (long)e->changed, e->f[F_PASS], e->f[F_PAST])), *p = old;
        for (int i = 0; i < 5 && p; i++) p = strchr(p, '\n'), p = p ? p + 1 : NULL;
        if (p) *p = 0;
        set_field(e, F_PAST, old);
        drop(old);
        e->changed = time(NULL);
    }
    e->kind = draft.kind;
    for (int k = 0; k < F_PAST; k++) set_field(e, k, draft.f[k]);
    char title[256];
    long made = e->made;
    snprintf(title, sizeof(title), "%s", e->f[0]);
    sort();
    for (int i = 0; i < nE; i++)
        if (E[i].made == made && !strcmp(E[i].f[0], title)) sel = i;
    draft_drop();
    save_or_say();
}

static bool field(struct ui *u, struct rect *r, const struct entry *e, int k) {  // one line of the details
    const char *v = e->f[k], *name = LABEL[e->kind][k];
    if (!name || !*v) return false;
    bool secret = k == F_PASS || (k == F_CODE && e->kind == CARD), code = k == F_CODE && e->kind == LOGIN,
         site = k == F_SITE && e->kind == LOGIN;
    struct rect b = cut_top(r, k == F_NOTE ? 30 + text_wrap(NULL, R(0, 0, r->w - 24, 0), 0, F_REG, T.fs, v, 0) : 54);
    card(u, b);
    struct rect in = inset2(b, 14, 8);
    char now[16] = "";
    int left = 0, per = 30;
    text_in(u->c, R(in.x, in.y - 1, in.w, 16), 0, F_REG, T.fs - 2, name, T.dim);
    if (k == F_NOTE) {
        text_wrap(u->c, R(in.x, in.y + 17, in.w, 9999), 0, F_REG, T.fs, v, T.text);
        cut_top(r, 8);
        return true;
    }
    struct rect val = R(in.x, in.y + 16, in.w - 74, 22);
    if (code) {
        if (!totp(v, time(NULL), now, &left, &per))
            text_in(u->c, val, 0, F_REG, T.fs, "This is not a key for codes", T.bad);
        else {
            int h = strlen(now) / 2;
            text_in(
                u->c, val, 0, F_MONOBOLD, T.fs + 4, sfmt("%.*s %s", h, now, now + h), left <= 5 ? T.warn : T.accent);
            ring(u->c, in.x + 122, val.y + 11, 8, 2.5f, T.field);
            arc(u->c, in.x + 122, val.y + 11, 8, -M_PI / 2, -M_PI / 2 + 2 * M_PI * left / per, 2.5f,
                left <= 5 ? T.warn : T.accent);
            text_in(u->c, R(in.x + 136, val.y, 40, 22), 0, F_REG, T.fs - 2, sfmt("%d s", left), T.dim);
            ui_wake(u, 1);
        }
    } else if (secret && !shown[k]) text_in(u->c, val, 0, F_BOLD, T.fs, "••••••••••••", T.text);
    else text_in(u->c, val, 0, secret ? F_MONO : F_REG, T.fs + (secret ? 1 : 0), v, T.text);
    struct rect t = R(in.x + in.w - 32, in.y + 4, 32, 30);
    NOTE("copy\t%s", name);
    if (icon_button(u, t, "copy", sfmt("Copy (%s)", name), 0)) copy_secret(code ? now : v, code ? "Code" : name);
    t.x -= 36;
    if (secret && icon_button(u, t, shown[k] ? "eye-off" : "eye", shown[k] ? "Hide" : "Show", 0)) shown[k] = !shown[k];
    if (site && icon_button(u, t, "external", "Open in the browser", 0))
        launch(sfmt("browser %s", shell_quote(strstr(v, "://") ? v : sfmt("https://%s", v))));
    cut_top(r, 8);
    return true;
}

static void details(struct ui *u, struct rect r) {
    static bool sure, past;
    struct entry *e = &E[sel];
    struct rect t = cut_top(&r, 56);
    letter(u, R(t.x, t.y, 44, 44), e);
    text_in(u->c, R(t.x + 58, t.y + 1, t.w - 200, 24), 0, F_BOLD, 17, e->f[0], T.text);
    text_in(u->c, R(t.x + 58, t.y + 24, t.w - 200, 18), 0, F_REG, T.fs - 1, KIND[e->kind], T.dim);
    if (icon_button(u, R(t.x + t.w - 34, t.y + 6, 34, 32), "trash", "Delete", B_GHOST)) sure = true;
    if (icon_button(u, R(t.x + t.w - 72, t.y + 6, 34, 32), "edit", "Edit", B_GHOST)) edit_start(sel, 0);
    if (icon_button(u, R(t.x + t.w - 110, t.y + 6, 34, 32), "star", e->star ? "No longer a favourite" : "Favourite",
            e->star ? B_ON : B_GHOST)) {
        e->star = !e->star;
        save_or_say();
    }
    if (editing) return;
    struct rect c = scroll_begin(u, r, &dsc), a = c;
    a.w -= 10;
    a.h = 1e6;
    for (int k = F_USER; k < F_PAST; k++) field(u, &a, e, k);
    if (e->kind == LOGIN && *e->f[F_PASS]) {
        color col;
        float b = bits(e->f[F_PASS]);
        const char *g = grade(b, &col);
        long l = leaked(e->f[F_PASS]);
        int same = 0;
        for (int i = 0; i < nE; i++) same += i != sel && E[i].kind == LOGIN && !strcmp(E[i].f[F_PASS], e->f[F_PASS]);
        struct rect s = cut_top(&a, 22);
        disc(u->c, s.x + 8, s.y + 11, 4, l || same ? T.bad : col);
        text_in(u->c, R(s.x + 20, s.y, s.w - 20, 22), 0, F_REG, T.fs - 1,
            l ? sfmt("This password was in %ld known leaks. Change it.", l)
                : same
                ? sfmt(same == 1 ? "One other login has the same password" : "%d other logins have the same password",
                      same)
                : sfmt("%s password, changed %s", g, when_str(e->changed)),
            l || same ? T.bad : T.dim);
    }
    if (*e->f[F_PAST]) {
        cut_top(&a, 4);
        struct rect s = cut_top(&a, 30);
        if (button(u, R(s.x, s.y, 170, 28), past ? "Hide old passwords" : "Old passwords", B_GHOST | B_LEFT | B_SMALL))
            past = !past;
        const char *p = e->f[F_PAST];
        while (past && *p) {
            char *x;
            time_t at = strtol(p, &x, 10);
            int n = strcspn(x + (*x == ' '), "\n");
            s = cut_top(&a, 24);
            text_in(u->c, R(s.x + 10, s.y, 150, 24), 0, F_REG, T.fs - 1, when_str(at), T.dim);
            text_in(u->c, R(s.x + 160, s.y, s.w - 160, 24), 0, F_MONO, T.fs - 1, sfmt("%.*s", n, x + 1), T.text);
            p = strchr(p, '\n');
            if (!p) break;
            p++;
        }
    }
    scroll_end(u, r, &dsc, a.y - c.y);
    if (sure) {
        int q = confirm(u, "Delete this entry?",
            sfmt("“%s” is gone after that, also from the copy of the vault with the next change.", e->f[0]), "Delete",
            "Keep", B_DANGER);
        if (q == 1) {
            for (int k = 0; k < NF; k++) drop(e->f[k]);
            memmove(e, e + 1, (nE - sel - 1) * sizeof(*E));
            nE--;
            sel = -1;
            save_or_say();
        }
        if (q) sure = false;
    }
}

static void maker(struct ui *u, struct rect *r, bool wide) {  // the controls of the generator
    if (!*G.out) generate();
    struct rect a = cut_top(r, 30);
    bool new = segmented(u, a, "Letters and signs|Words|Digits", &G.kind);
    cut_top(r, 8);
    a = cut_top(r, 26);
    float *v = G.kind == 1 ? &G.words : &G.len, lo = G.kind == 1 ? 3 : 4, hi = G.kind == 1 ? 10 : 64;
    if (G.kind == 0 && G.len < 8) G.len = 8;
    int was = *v + 0.5f;
    text_in(
        u->c, R(a.x, a.y, 90, 26), 0, F_REG, T.fs, G.kind == 1 ? sfmt("%d words", was) : sfmt("%d long", was), T.text);
    slider(u, R(a.x + 90, a.y, a.w - 90, 26), v, lo, hi);
    new |= (int)(*v + 0.5f) != was;
    if (G.kind < 2) {
        cut_top(r, 6);
        a = cut_top(r, 24);
        float w = a.w / (wide ? 4 : 2);
        new |= checkbox(u, R(a.x, a.y, w, 24), "Capitals", &G.upper);
        new |= checkbox(u, R(a.x + w, a.y, w, 24), "Digits", &G.digits);
        if (G.kind == 0) {
            if (!wide) a = cut_top(r, 28), a.y += 4, a.x -= 2 * w;
            new |= checkbox(u, R(a.x + 2 * w, a.y, w, 24), "Signs", &G.signs);
            new |= checkbox(u, R(a.x + 3 * w, a.y, w, 24), "Easy to read", &G.clear);
        }
    }
    if (new) generate();
}

static void editor(struct ui *u, struct rect r) {
    static bool making;
    struct rect t = cut_top(&r, 44);
    text_in(u->c, R(t.x, t.y, t.w - 190, 32), 0, F_BOLD, 17,
        sel >= 0 ? "Change the entry" : sfmt("New: %s", KIND[draft.kind]), T.text);
    bool ok = button(u, R(t.x + t.w - 84, t.y, 84, 32), "Save", B_PRIMARY) || ui_key(u, M_CTRL, 'S');
    if (button(u, R(t.x + t.w - 172, t.y, 80, 32), "Cancel", 0)) {
        draft_drop();
        making = false;
        return;
    }
    if (focus_edit) u->focus = 0;
    struct rect c = scroll_begin(u, r, &dsc), a = c;
    a.w -= 10;
    a.h = 1e6;
    for (int k = 0; k < F_PAST; k++) {
        const char *name = LABEL[draft.kind][k];
        if (!name) continue;
        text_in(u->c, cut_top(&a, 20), 0, F_REG, T.fs - 1, name, T.dim);
        struct rect b = cut_top(&a, 36);
        bool secret = k == F_PASS && draft.kind == LOGIN;
        if (secret) {
            struct rect x = cut_right(&b, 34);
            if (icon_button(u, x, "refresh", "Make a new password", making ? B_ON : 0)) {
                making = !making;
                if (making) generate(), snprintf(draft.f[k], 4096, "%s", G.out), shown[k] = true;
            }
            cut_right(&b, 6);
            x = cut_right(&b, 34);
            if (icon_button(u, x, shown[k] ? "eye-off" : "eye", shown[k] ? "Hide" : "Show", 0)) shown[k] = !shown[k];
            cut_right(&b, 6);
        }
        textbox(u, b, draft.f[k], k == F_NOTE ? 4000 : 400,
            k == F_CODE && draft.kind == LOGIN       ? "The key the website shows, or otpauth://…"
                : k == F_SITE && draft.kind == LOGIN ? "example.com"
                                                     : "",
            (secret && !shown[k] ? E_PASSWORD : 0) | (k == F_PASS ? E_MONO : 0) | (k == 0 && focus_edit ? E_FOCUS : 0));
        if (secret) {
            meter(u, cut_top(&a, 20), draft.f[k]);
            if (making) {
                char was[256];
                snprintf(was, sizeof(was), "%s", G.out);
                struct rect g = R(a.x, a.y, a.w, G.kind == 2 ? 88 : G.kind == 1 ? 118 : 146), in = inset(g, 12);
                card(u, g);
                maker(u, &in, false);
                if (strcmp(was, G.out)) snprintf(draft.f[k], 4096, "%s", G.out);
                cut_top(&a, g.h + 8);
            }
        }
        cut_top(&a, 8);
    }
    focus_edit = false;
    if (sel < 0) {
        text_in(u->c, cut_top(&a, 20), 0, F_REG, T.fs - 1, "Kind", T.dim);
        segmented(u, cut_top(&a, 32), "Login|Card|Note|Key", &draft.kind);
    }
    scroll_end(u, r, &dsc, a.y - c.y + 10);
    if (ok) edit_keep(), making = false;
}

static void check_page(struct ui *u, struct rect r) {
    int weak = 0, same = 0, old = 0, bad = 0, logins = 0;
    static u8 *why;
    why = realloc(why, nE + 1);
    for (int i = 0; i < nE; i++) {
        why[i] = 0;
        const char *p = E[i].f[F_PASS];
        if (E[i].kind != LOGIN || !*p) continue;
        logins++;
        for (int k = 0; k < nE && !(why[i] & 2); k++)
            if (k != i && E[k].kind == LOGIN && !strcmp(E[k].f[F_PASS], p)) why[i] |= 2;
        why[i] |= (bits(p) < 40 ? 1 : 0) | (time(NULL) - E[i].changed > 3 * 365 * 86400l ? 4 : 0) | (leaked(p) ? 8 : 0);
        weak += why[i] & 1;
        same += !!(why[i] & 2);
        old += !!(why[i] & 4);
        bad += !!(why[i] & 8);
    }
    struct rect t = cut_top(&r, 78);
    float w = (t.w - 30) / 4;
    const char *N[] = { "Weak", "Used more than once", "Older than 3 years", "In known leaks" };
    int V[] = { weak, same, old, bad };
    for (int i = 0; i < 4; i++) {
        struct rect c = R(t.x + i * (w + 10), t.y, w, 70);
        card(u, c);
        text_in(u->c, R(c.x + 14, c.y + 8, w - 20, 30), 0, F_BOLD, 22, i == 3 && !leaks_known ? "?" : sfmt("%d", V[i]),
            V[i] ? i == 2 ? T.warn : T.bad : T.good);
        text_in(u->c, R(c.x + 14, c.y + 40, w - 20, 18), 0, F_REG, T.fs - 1.5f, N[i], T.dim);
    }
    struct rect k = cut_top(&r, 78);
    card(u, k);
    k = inset2(k, 14, 10);
    text_in(u->c, R(k.x, k.y, k.w - 150, 20), 0, F_MED, T.fs, "Compare with known leaks", T.text);
    text_wrap(u->c, R(k.x, k.y + 20, k.w - 160, 40), 0, F_REG, T.fs - 1.5f,
        "Asks haveibeenpwned.com. Only 5 of the 40 letters of a fingerprint are sent, never a password or a name.",
        T.dim);
    if (leak.state) {
        progress(u, R(k.x + k.w - 130, k.y + 26, 130, 6), leak.progress);
        ui_wake(u, 0.2);
    } else if (button(u, R(k.x + k.w - 130, k.y + 12, 130, 32), "globe|Compare", logins ? 0 : B_OFF)) leak_start();
    cut_top(&r, 10);
    struct rect c = scroll_begin(u, r, &csc);
    int n = 0;
    for (int i = 0; i < nE; i++) {
        if (!why[i]) continue;
        struct rect b = R(c.x, c.y + n++ * 50, c.w - 10, 46);
        NOTE("row\t%s", E[i].f[0]);
        if (list_row(u, b, &E[i], false) & H_CLICK) sel = i, page = 0, *find = 0;
        letter(u, R(b.x + 8, b.y + 7, 32, 32), &E[i]);
        text_in(u->c, R(b.x + 52, b.y + 5, b.w - 60, 19), 0, F_MED, T.fs, E[i].f[0], T.text);
        text_in(u->c, R(b.x + 52, b.y + 23, b.w - 60, 18), 0, F_REG, T.fs - 1.5f,
            sfmt("%s%s%s%s", why[i] & 8 ? "In known leaks. " : "", why[i] & 1 ? "Weak. " : "",
                why[i] & 2 ? "Used more than once. " : "", why[i] & 4 ? "Older than 3 years." : ""),
            T.dim);
    }
    scroll_end(u, r, &csc, n * 50);
    if (!n)
        empty_state(u, r, "shield", logins ? "Nothing to complain about" : "No logins yet",
            logins ? "All passwords are strong, and each one is used only once."
                   : "Passwords are checked here as soon as there are some.");
}

static void maker_page(struct ui *u, struct rect r) {
    r.w = MIN(r.w, 520);
    text_in(u->c, cut_top(&r, 32), 0, F_BOLD, 17, "A new password", T.text);
    if (!*G.out) generate();
    struct rect b = cut_top(&r, 74);
    round_fill(u->c, b, T.rad, T.field);
    text_wrap(u->c, inset2(b, 16, 14), 0, F_MONO,
        strlen(G.out) > 90       ? 12
            : strlen(G.out) > 44 ? 14
                                 : 17,
        G.out, T.text);
    cut_top(&r, 6);
    meter(u, cut_top(&r, 22), G.out);
    cut_top(&r, 8);
    maker(u, &r, true);
    cut_top(&r, 16);
    b = cut_top(&r, 36);
    if (button(u, cut_left(&b, 120), "copy|Copy", B_PRIMARY)) copy_secret(G.out, "Password");
    cut_left(&b, 10);
    if (button(u, cut_left(&b, 130), "refresh|Another", 0)) generate();
    cut_left(&b, 10);
    if (button(u, cut_left(&b, 160), "plus|Use for a login", 0))
        edit_start(-1, LOGIN), snprintf(draft.f[F_PASS], 4096, "%s", G.out), page = 0;
}

static void options_page(struct ui *u, struct rect r) {
    r.w = MIN(r.w, 560);
    struct rect b = cut_top(&r, 108);
    card(u, b);
    b = inset2(b, 16, 12);
    text_in(u->c, R(b.x, b.y, 220, 36), 0, F_REG, T.fs, "Lock when nothing happens for", T.text);
    static const int M[] = { 1, 5, 15, 60, 0 }, S[] = { 15, 30, 60, 120 };
    int k = 4, s = 1;
    for (int i = 0; i < 5; i++) k = O.minutes == M[i] ? i : k;
    for (int i = 0; i < 4; i++) s = O.clip == S[i] ? i : s;
    if (dropdown(u, R(b.x + b.w - 170, b.y + 1, 170, 34), "1 minute|5 minutes|15 minutes|1 hour|Never", &k))
        O.minutes = M[k], save_or_say();
    text_in(u->c, R(b.x, b.y + 46, 260, 36), 0, F_REG, T.fs, "Forget copied passwords after", T.text);
    if (dropdown(u, R(b.x + b.w - 170, b.y + 47, 170, 34), "15 seconds|30 seconds|1 minute|2 minutes", &s))
        O.clip = S[s], save_or_say();
    cut_top(&r, 12);
    b = cut_top(&r, 178);
    card(u, b);
    b = inset2(b, 16, 12);
    text_in(u->c, cut_top(&b, 24), 0, F_MED, T.fs, "Another master password", T.text);
    struct rect l = cut_top(&b, 36);
    textbox(u, R(l.x, l.y, l.w / 2 - 5, 34), pw0, sizeof(pw0), "The one you have now", E_PASSWORD);
    l = cut_top(&b, 40);
    textbox(u, R(l.x, l.y, l.w / 2 - 5, 34), pw1, sizeof(pw1), "The new one", E_PASSWORD);
    textbox(u, R(l.x + l.w / 2 + 5, l.y, l.w / 2 - 5, 34), pw2, sizeof(pw2), "The new one again", E_PASSWORD);
    l = cut_top(&b, 40);
    meter(u, R(l.x, l.y + 6, l.w / 2 - 5, 22), pw1);
    if (button(u, R(l.x + l.w - 110, l.y + 2, 110, 34), "Change it", *pw0 && *pw1 && *pw2 ? B_PRIMARY : B_OFF)) {
        u8 k[32], was[38];
        memcpy(was, head, 38);
        bool right = derive(pw0, head, k) && !memcmp(k, key, 32);
        if (!right) say("The password you have now is a different one", true);
        else if (strcmp(pw1, pw2)) say("The two new ones are not the same", true);
        else if (strlen(pw1) < 8) say("At least 8 letters, better four or five words", true);
        else if (memcpy(k, key, 32), !new_key(pw1) || save())
            memcpy(key, k, 32), memcpy(head, was, 38), say("The vault could not be written", true);
        else say("From now on the new password opens the vault", false), unlink(sfmt("%s.old", vault()));
        wipe(k, 32);
        wipe(pw0, sizeof(pw0));
        wipe(pw1, sizeof(pw1));
        wipe(pw2, sizeof(pw2));
    }
    cut_top(&r, 12);
    b = cut_top(&r, 108);
    card(u, b);
    b = inset2(b, 16, 12);
    text_in(
        u->c, R(b.x, b.y, b.w - 130, 36), 0, F_REG, T.fs, "Passwords from a browser or another program (CSV)", T.text);
    if (button(u, R(b.x + b.w - 110, b.y + 1, 110, 34), "Import…", 0))
        pick = (struct picker){ .open = true, .exts = "csv txt", .title = "A list of passwords" };
    text_in(u->c, R(b.x, b.y + 46, b.w - 250, 36), 0, F_REG, T.fs, "Take the vault with you", T.text);
    if (button(u, R(b.x + b.w - 110, b.y + 47, 110, 34), "Readable…", B_GHOST)) ask_export = true;
    if (button(u, R(b.x + b.w - 246, b.y + 47, 130, 34), "Encrypted…", 0)) {
        pick = (struct picker){ .open = true, .save = true, .title = "A copy of the vault" };
        strcpy(pick.name, "passwords.vault");
    }
}

static void frame(struct ui *u, void *data) {
    (void)data;
    if (!open_) {
        struct rect r = header(u, "Vectra Passwords", NULL);
        welcome_page(u, r);
        say_frame(u);
        return;
    }
    if (u->key || u->pressed || u->dx || u->dy || u->wheel) touched = u->t;
    if (O.minutes) {
        double left = touched + O.minutes * 60 - u->t;
        if (left <= 0) {
            lock_now();
            wrong = "Locked, because nothing happened for a while";
            u->again = true;
            return;
        }
        ui_wake(u, left + 0.1);
    }
    struct rect bar, r = header_bar(u, 48, &bar), s = cut_left(&r, 158);
    text_in(u->c, R(bar.x + 6, bar.y, 200, bar.h), 0, F_BOLD, T.fs + 1, "Vectra Passwords", T.text);
    if (button(u, R(bar.x + bar.w - 84, bar.y + 8, 78, 32), "lock|Lock", 0) || ui_key(u, M_CTRL, 'L')) {
        lock_now();
        wrong = NULL;
        u->focus = 0;
        u->again = true;
        return;
    }
    static const void *newm = &newm;
    struct rect nb = R(bar.x + bar.w - 172, bar.y + 8, 80, 32);
    if (button(u, nb, "plus|New", B_PRIMARY)) menu_open_at(u, newm, nb.x, nb.y + nb.h + 4);
    int m = menu(u, newm, "globe:Login\tCtrl+N|credit-card:Card|note:Note|key:Key");
    if (ui_key(u, M_CTRL, 'N')) m = 0;
    if (m >= 0) edit_start(-1, m), page = 0;
    fill(u->c, s, T.side);
    s = inset2(s, 8, 10);
    static const struct {
        const char *t;
        int page;
    } N[] = { { "layers|All", 0 }, { "star|Favourites", 1 }, { "globe|Logins", 2 }, { "credit-card|Cards", 3 },
        { "note|Notes", 4 }, { "key|Keys", 5 }, { NULL, 0 }, { "shield|Check-up", 10 }, { "refresh|Generator", 11 },
        { "gear|Options", 12 } };
    for (int i = 0; i < LEN(N); i++) {
        if (!N[i].t) {
            separator(u, R(s.x + 6, s.y + 6, s.w - 12, 1));
            cut_top(&s, 14);
            continue;
        }
        if (button(
                u, cut_top(&s, 34), N[i].t, B_LEFT | (page == N[i].page && !(editing && page < 10) ? B_ON : B_GHOST))) {
            page = N[i].page;
            draft_drop();
            if (page < 10) sel = -1;
        }
        cut_top(&s, 3);
    }
    if (page >= 10) {
        struct rect in = inset2(r, 20, 16);
        if (page == 10) check_page(u, in);
        else if (page == 11) maker_page(u, in);
        else options_page(u, in);
    } else {
        struct rect l = cut_left(&r, 236);
        fill(u->c, R(l.x + l.w - 1, l.y, 1, l.h), T.line);
        l = inset2(l, 10, 10);
        struct rect q = cut_top(&l, 34);
        textbox(u, q, find, sizeof(find), "Search", focus_find ? E_FOCUS : 0);
        focus_find = false;
        cut_top(&l, 8);
        struct rect c = scroll_begin(u, l, &lsc);
        int n = 0, move = ui_key(u, 0, KEY_DOWN) ? 1 : ui_key(u, 0, KEY_UP) ? -1 : 0, before = -1, first = -1;
        for (int i = 0; i < nE; i++) {
            if (!matches(&E[i])) continue;
            struct rect b = R(c.x, c.y + n++ * 52, c.w - 8, 48);
            if (move > 0 && (before == sel || (sel < 0 && first < 0))) sel = i, move = 0, draft_drop();
            if (move < 0 && i == sel && before >= 0) sel = before, move = 0, draft_drop();
            if (first < 0) first = i;
            before = i;
            if (b.y > l.y + l.h || b.y + b.h < l.y) continue;
            NOTE("row\t%s", E[i].f[0]);
            if (list_row(u, b, &E[i], sel == i && !editing) & H_CLICK) {
                draft_drop();
                sel = i;
                memset(shown, 0, sizeof(shown));
            }
            letter(u, R(b.x + 8, b.y + 8, 32, 32), &E[i]);
            text_in(u->c, R(b.x + 50, b.y + 6, b.w - 58, 19), 0, F_MED, T.fs, E[i].f[0], T.text);
            text_in(u->c, R(b.x + 50, b.y + 24, b.w - 58, 18), 0, F_REG, T.fs - 1.5f,
                *E[i].f[F_USER] ? E[i].f[F_USER] : KIND[E[i].kind], T.dim);
        }
        scroll_end(u, l, &lsc, n * 52);
        if (!n)
            text_wrap(u->c, R(l.x + 6, l.y + 30, l.w - 12, 80), A_CENTER, F_REG, T.fs,
                *find ? "Nothing found" : "Nothing here yet", T.dim);
        struct rect in = inset2(r, 20, 16);
        if (editing) editor(u, in);
        else if (sel >= 0 && sel < nE) details(u, in);
        else if (!nE) {
            empty_state(u, R(in.x, in.y, in.w, in.h - 60), "key", "Your vault is empty",
                "Add a login, or take over the passwords of your browser.");
            if (button(u, R(in.x + in.w / 2 - 80, in.y + in.h / 2 + 76, 160, 34), "Import a list…", 0))
                pick = (struct picker){ .open = true, .exts = "csv txt", .title = "A list of passwords" };
        } else empty_state(u, in, "lock", sfmt("%d entries", nE), "Choose one on the left.");
    }
    if (ask_export) {
        int q = confirm(u, "Write a readable list?",
            "Everybody who gets this file can read all your passwords. Delete it as soon as you no longer need it.",
            "Write it", "Cancel", B_DANGER);
        if (q == 1) {
            pick = (struct picker){ .open = true, .save = true, .exts = "csv", .title = "A readable list" };
            strcpy(pick.name, "passwords.csv");
        }
        if (q) ask_export = false;
    }
    if (filepick(u, &pick)) {
        if (pick.save && ext_in(pick.path, "csv"))
            say(export(pick.path) ? strerror(errno) : "Written. Remember to delete the file", false);
        else if (pick.save) {
            size_t n;
            char *b = read_file(vault(), &n);
            say(!b || write_file(pick.path, b, n) ? strerror(errno)
                                                  : "A copy was written. It opens with your master password",
                false);
            free(b);
        } else {
            size_t len = 0;
            char *t = read_file(pick.path, &len);
            int n = t ? import(t) : -2;
            if (t) wipe(t, len);
            free(t);
            if (n > 0) save_or_say();
            say(n == -2     ? strerror(errno)
                    : n < 0 ? "There is no column with passwords in this file"
                            : sfmt("%d new entries. The list can be read by everybody: delete it", n),
                n < 0);
            page = 0;
        }
    }
    say_frame(u);
}

int app_passwords(int c, char **v) {
    (void)c, (void)v;
    exists_ = !access(vault(), F_OK);
    win = win_open("Vectra Passwords", "passwords", 880, 560, 0, frame, NULL);
    int r = app_run();
    lock_now();
    return r;
}
