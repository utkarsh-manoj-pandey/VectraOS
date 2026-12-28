// SPDX-License-Identifier: GPL-3.0-or-later
// Number formats in the notation of spreadsheets, and the way back: what a typed text means.
#include "sheet.h"

bool month_first;
int comma_decimal;
static const char *const MON[] = { "January", "February", "March", "April", "May", "June", "July", "August",
    "September", "October", "November", "December" },
                         *const DAY[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday",
                             "Saturday" };

// ---- days ---------------------------------------------------------------------------------------
double day_num(int y, int m, int d) {  // any month and day, also 0 and negative ones
    m--;
    y += m >= 0 ? m / 12 : -((11 - m) / 12);
    m = (m % 12 + 12) % 12 + 1;
    long Y = m <= 2 ? y - 1 : y, era = (Y >= 0 ? Y : Y - 399) / 400;
    unsigned yoe = Y - era * 400, doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5,
             doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    // Excel believes that 1900 was a leap year
    double n = era * 146097.0 + doe - 719468 + 25569 + d - 1;
    return n < 61 ? n - 1 : n;
}

void day_split(double n, int *y, int *m, int *d, int *wd) {
    long z = floor(n);
    if (z < 61) z++;
    *wd = (int)(((z - 1) % 7 + 7) % 7);
    z = z - 25569 + 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365,
             doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yoe + era * 400 + (*m <= 2);
}

// ---- digits -------------------------------------------------------------------------------------
// |x| with this many digits after the point (also negative), rounded as on paper; returns the length of the part before
// the point
static int decimals(double x, int digits, char *o) {
    char b[40];
    x = fabs(x);
    snprintf(b, sizeof(b), "%.14e", x);
    char dg[20];
    int n = 0, e = atoi(strchr(b, 'e') + 1);
    for (char *p = b; *p != 'e'; p++)
        if (isdigit((u8)*p)) dg[n++] = *p - '0';
    int keep = e + 1 + digits;
    if (keep < 0) n = 0;
    else if (keep < n) {
        bool up = dg[keep] >= 5;
        n = keep;
        if (up) {
            int i = n - 1;
            while (i >= 0 && ++dg[i] == 10) dg[i--] = 0;
            if (i < 0) {
                memmove(dg + 1, dg, n);
                dg[0] = 1;
                n++;
                e++;
            }
        }
    }
    char *q = o;
    if (e < 0 || !n) *q++ = '0';
    else
        for (int i = 0; i <= e && i < 320; i++) *q++ = '0' + (i < n ? dg[i] : 0);
    int before = q - o;
    if (digits > 0) {
        *q++ = '.';
        for (int i = 1; i <= digits; i++) {
            int k = e + i;
            *q++ = '0' + (n && k >= 0 && k < n ? dg[k] : 0);
        }
    }
    *q = 0;
    return before;
}

double round_dec(double x, int digits) {
    if (!isfinite(x) || !x || digits > 20) return x;
    char b[400];
    if (digits < -300) return 0;
    decimals(x, MAX(digits, 0), b);
    if (digits < 0) { decimals(x, digits, b); }
    double r = strtod(b, NULL);
    return x < 0 ? -r : r;
}

const char *num_str(double v) {
    static char b[8][40];
    static int k;
    char *o = b[k = (k + 1) & 7];
    for (int p = 15; p <= 17; p++) {
        snprintf(o, 40, "%.*g", p, v);
        if (strtod(o, NULL) == v) break;
    }
    return o;
}

int fmt_general(char *o, int size, double v, int digits) {
    double a = fabs(v);
    if (a && (a >= 1e11 || a < 1e-9)) {
        char b[40];
        snprintf(b, sizeof(b), "%.*E", CLAMP(digits - 6, 0, 5), v);
        char *e = strchr(b, 'E'), *z = e;
        while (z > b && z[-1] == '0') z--;
        if (z > b && z[-1] == '.') z--;
        return snprintf(o, size, "%.*s%s", (int)(z - b), b, e);
    }
    int lead = a >= 1 ? (int)log10(a) + 1 : 1;
    char b[400];
    decimals(v, CLAMP(digits - lead, 0, 9 + (a < 0.001 ? 3 : 0)), b);
    if (strchr(b, '.')) {
        char *z = b + strlen(b);
        while (z[-1] == '0') *--z = 0;
        if (z[-1] == '.') *--z = 0;
    }
    return snprintf(o, size, "%s%s", v < 0 && strspn(b, "0.") != strlen(b) ? "-" : "", b);
}

// ---- formats ------------------------------------------------------------------------------------
struct sec {
    const char *s;
    int n;
    bool cond, date, half, general, text;
    int op;
    double lim;
    color col;
};

// the next piece: its length; lit: the character it stands for, 0 = it means something
static int step(const char *s, int n, int i, char *lit) {
    *lit = 0;
    if (s[i] == '"') {
        int j = i + 1;
        while (j < n && s[j] != '"') j++;
        return MIN(j + 1, n) - i;
    }
    if (s[i] == '\\' && i + 1 < n) {
        u32 c;
        return 1 + MIN(utf8_get(s + i + 1, &c), n - i - 1);
    }
    if (s[i] == '[') {
        int j = i;
        while (j < n && s[j] != ']') j++;
        return MIN(j + 1, n) - i;
    }
    if ((s[i] == '_' || s[i] == '*') && i + 1 < n) {
        u32 c;
        return 1 + MIN(utf8_get(s + i + 1, &c), n - i - 1);
    }
    u32 c;
    int l = utf8_get(s + i, &c);
    *lit = s[i];
    return MAX(l, 1);
}

static bool elapsed(const char *s) {
    return s[0] == '[' && s[1] && strchr("hmsHMS", s[1]) && (s[2] == ']' || (s[2] == s[1] && s[3] == ']'));
}

static int sections(const char *code, struct sec *o) {
    int k = 0;
    const char *s = code;
    for (; k < 4; k++) {
        struct sec q = { .s = s };
        int n = strlen(s), i = 0;
        char c;
        while (i < n && s[i] != ';') {
            int l = step(s, n, i, &c);
            if (s[i] == '[') {
                static const struct {
                    const char *n;
                    u32 c;
                } C[] = { { "[black]", 0x101010 }, { "[blue]", 0x2563EB }, { "[cyan]", 0x0891B2 },
                    { "[green]", 0x15803D }, { "[magenta]", 0xC026D3 }, { "[red]", 0xDC2626 }, { "[white]", 0xFFFFFF },
                    { "[yellow]", 0xCA8A04 } };
                for (int j = 0; j < LEN(C); j++)
                    if (!strncasecmp(s + i, C[j].n, strlen(C[j].n))) q.col = RGB(C[j].c);
                if (elapsed(s + i)) q.date = true;
                if (strchr("<>=", s[i + 1]) && s[i + 1]) {
                    const char *p = s + i + 1;
                    q.cond = true;
                    q.op = *p == '<' ? p[1] == '=' ? 1 : p[1] == '>' ? 2 : 0 : *p == '>' ? p[1] == '=' ? 4 : 3 : 5;
                    p += 1 + (q.op == 1 || q.op == 2 || q.op == 4);
                    q.lim = strtod(p, NULL);
                }
            } else if (c && strchr("ymdhsYMDHS", c)) q.date = true;
            else if (c == '@') q.text = true;
            else if ((c == 'a' || c == 'A') && (!strncasecmp(s + i, "am/pm", 5) || !strncasecmp(s + i, "a/p", 3))) {
                q.half = q.date = true;
                l = s[i + 1] == '/' ? 3 : 5;
            } else if ((c == 'g' || c == 'G') && !strncasecmp(s + i, "general", 7)) {
                q.general = true;
                l = 7;
            }
            i += l;
        }
        q.n = i;
        o[k] = q;
        if (s[i] != ';') return k + 1;
        s += i + 1;
    }
    return 4;
}

bool fmt_date(const char *code) {
    if (!code || !*code) return false;
    struct sec s[4];
    sections(code, s);
    return s[0].date;
}

struct out {
    char *o;
    int n, size;
};

static void add(struct out *o, const char *s, int n) {
    for (int i = 0; i < n && o->n < o->size - 1; i++) o->o[o->n++] = s[i];
    o->o[o->n] = 0;
}

static void addf(struct out *o, const char *f, ...) {
    char b[80];
    va_list a;
    va_start(a, f);
    int n = vsnprintf(b, sizeof(b), f, a);
    va_end(a);
    add(o, b, MIN(n, 79));
}

static void literal(struct out *o, const char *s, int l) {  // what step() found, when it is no code
    if (*s == '"') add(o, s + 1, l - 1 - (l > 1 && s[l - 1] == '"'));
    else if (*s == '\\') add(o, s + 1, l - 1);
    else if (*s == '_') add(o, " ", 1);
    else if (*s == '*') return;
    else if (*s == '[') {
        if (s[1] == '$') {
            int e = 2;
            while (e < l && s[e] != '-' && s[e] != ']') e++;
            add(o, s + 2, e - 2);
        }
    } else add(o, s, l);
}

static void date_text(struct out *o, double v, const struct sec *q) {
    const char *s = q->s;
    int n = q->n, sub = 0;
    char c;
    for (int i = 0; i < n; i += step(s, n, i, &c))
        if (s[i] == '.' && i + 1 < n && s[i + 1] == '0' && i && strchr("sS]", s[i - 1])) {
            while (i + 1 + sub < n && s[i + 1 + sub] == '0') sub++;
            break;
        }
    if (v < 0) {
        add(o, "########", 8);
        return;
    }
    double unit = pow(10, MIN(sub, 3)), t = floor(v * 86400 * unit + 0.5 + 1e-6) / unit, day = floor(t / 86400),
           sec = t - day * 86400;
    int y, m, d, wd, H = sec / 3600, M = fmod(sec / 60, 60), S = fmod(sec, 60);
    day_split(day, &y, &m, &d, &wd);
    if (day == 0) {
        y = 1900;
        m = 1;
        d = 0;
    }
    bool hour = false;
    for (int i = 0; i < n;) {
        int l = step(s, n, i, &c), k = tolower((u8)c);
        if (elapsed(s + i)) {
            double x = tolower(s[i + 1]) == 'h' ? t / 3600 : tolower(s[i + 1]) == 'm' ? t / 60 : t;
            addf(o, "%0*.0f", l - 2, floor(x + 1e-7));
            hour = tolower(s[i + 1]) == 'h';
            i += l;
            continue;
        }
        if (!c || !strchr("ymdhsa.", k)) {
            literal(o, s + i, l);
            i += l;
            continue;
        }
        int r = 1;
        while (i + r < n && tolower((u8)s[i + r]) == k) r++;
        if (k == 'a') {
            bool longer = !strncasecmp(s + i, "am/pm", 5);
            if (longer || !strncasecmp(s + i, "a/p", 3)) {
                add(o, H < 12 ? "AM" : "PM", longer ? 2 : 1);
                i += longer ? 5 : 3;
            } else {
                add(o, s + i, 1);
                i++;
            }
            continue;
        }
        if (k == '.') {
            if (sub && i + 1 < n && s[i + 1] == '0') {
                addf(o, ".%0*d", MIN(sub, 3), (int)((sec - floor(sec)) * unit + 0.5));
                i += 1 + sub;
                sub = 0;
            } else {
                add(o, ".", 1);
                i++;
            }
            continue;
        }
        if (k == 'y') addf(o, r <= 2 ? "%02d" : "%04d", r <= 2 ? y % 100 : y);
        else if (k == 'd') {
            if (r <= 2) addf(o, "%0*d", r, d);
            else add(o, DAY[wd], r == 3 ? 3 : (int)strlen(DAY[wd]));
        } else if (k == 'h') {
            addf(o, "%0*d", MIN(r, 2), q->half ? (H % 12 ? H % 12 : 12) : H);
            hour = true;
        } else if (k == 's') {
            addf(o, "%0*d", MIN(r, 2), S);
            hour = false;
        } else {
            bool min = hour;
            if (!min)
                for (int j = i + r; j < n;) {
                    char z;
                    int w = step(s, n, j, &z);
                    z = tolower((u8)z);
                    if (z == 's' || (s[j] == '[' && tolower(s[j + 1]) == 's')) {
                        min = true;
                        break;
                    }
                    if (z && strchr("ymdh", z)) break;
                    j += w;
                }
            if (min) {
                addf(o, "%0*d", MIN(r, 2), M);
                hour = false;
            } else if (r <= 2) addf(o, "%0*d", r, m);
            else add(o, MON[m - 1], r == 3 ? 3 : r == 5 ? 1 : (int)strlen(MON[m - 1]));
        }
        i += r;
    }
}

static void fraction(struct out *o, double x, const struct sec *q, int slash) {  // "# ?/?" and "# ?/8"
    const char *s = q->s;
    int a = slash;
    while (a > 0 && strchr("0#?", s[a - 1])) a--;
    int e = slash + 1, w = 0, fix = 0;
    while (e < q->n && strchr("0#?123456789", s[e])) {
        if (isdigit((u8)s[e]) && (s[e] != '0' || fix)) fix = fix * 10 + s[e] - '0';
        w++;
        e++;
    }
    bool whole = false;
    for (int i = 0; i < a; i++)
        if (strchr("0#", s[i])) whole = true;
    double in = whole ? floor(x) : 0, f = x - in;
    long num = 0, den = 1, lim = w >= 3 ? 999 : w == 2 ? 99 : 9;
    if (fix) {
        den = fix;
        num = floor(f * den + 0.5);
    } else {
        double best = 2;
        for (long k = 1; k <= lim; k++) {
            long j = floor(f * k + 0.5);
            double err = fabs(f - (double)j / k);
            if (err < best - 1e-12) {
                best = err;
                num = j;
                den = k;
            }
        }
    }
    if (whole && num == den) {
        in++;
        num = 0;
    }
    for (int i = 0; i < a;) {
        char c;
        int l = step(s, a, i, &c);
        if (c && strchr("0#?", c)) {
            if (in || !num) addf(o, "%.0f", in);
            while (i < a && strchr("0#?", s[i])) i++;
            continue;
        }
        if (!(c == ' ' && !num)) literal(o, s + i, l);
        i += l;
    }
    if (num || !whole) addf(o, "%ld/%ld", num, den);
    for (int i = e; i < q->n;) {
        char c;
        int l = step(s, q->n, i, &c);
        literal(o, s + i, l);
        i += l;
    }
}

static void number_text(struct out *o, double v, const struct sec *q, bool sign) {
    const char *s = q->s;
    int n = q->n, ni = 0, zi = 0, nf = 0, pct = 0, scale = 0, ex = -1, ed = 0, last = -1, slash = -1;
    bool dot = false, group = false;
    char c;
    for (int i = 0; i < n;) {
        int l = step(s, n, i, &c);
        if (c == '0' || c == '#' || c == '?') {
            if (ex >= 0) ed++;
            else {
                if (dot) nf++;
                else {
                    ni++;
                    if (c == '0') zi++;
                }
            }
            last = i;
        } else if (c == '.' && ex < 0) dot = true;
        else if (c == '%') pct++;
        else if ((c == 'E' || c == 'e') && i + 1 < n && (s[i + 1] == '+' || s[i + 1] == '-') && last >= 0) {
            ex = i;
            l = 2;
        } else if (c == ',' && last >= 0) {
            int j = i;
            while (j < n && s[j] == ',') j++;
            if (j < n && strchr("0#?", s[j]) && !dot) group = true;
            else if (last == i - 1) scale += j - i;
            l = j - i;
        } else if (c == '/' && last == i - 1 && slash < 0) slash = i;
        i += l;
    }
    double x = fabs(v);
    for (int i = 0; i < pct; i++) x *= 100;
    for (int i = 0; i < scale; i++) x /= 1000;
    if (slash >= 0) {
        if (sign && v < 0) add(o, "-", 1);
        fraction(o, x, q, slash);
        return;
    }
    int e = 0;
    char dg[720];
    if (ex >= 0 && x) {
        e = floor(log10(x));
        int k = MAX(ni, 1);
        if (k > 1) e = floor((double)e / k) * k;
        if (round_dec(x / pow(10, e), nf) >= pow(10, k)) e += k > 1 ? k : 1;
        x = e < -300 ? x * 1e300 / pow(10, e + 300) : x / pow(10, e);
    }
    nf = MIN(nf, 30);
    int len = decimals(x, nf, dg), have = len;
    if (have == 1 && dg[0] == '0' && !zi) have = 0;
    if (sign && v < 0 && strspn(dg, "0.") != strlen(dg)) add(o, "-", 1);
    int pi = 0, pf = 0, tail = nf;
    const char *fr = nf ? dg + len + 1 : "";
    while (tail && fr[tail - 1] == '0') tail--;
    bool point = false, inexp = false;
    int es = 0;
    for (int i = 0; i < n;) {
        int l = step(s, n, i, &c);
        if (c == '0' || c == '#' || c == '?') {
            if (inexp) {
                if (!es++) addf(o, "%0*d", ed, abs(e));
            } else if (point) {
                if (pf < tail || c == '0') {
                    if (pf < 30) add(o, fr + pf, 1);
                } else if (c == '?') add(o, " ", 1);
                pf++;
            } else {
                int left = ni - pi, from = pi ? have - left : 0, to = have - left + 1;
                pi++;
                if (pi == 1 && have > ni) {
                    from = 0;
                    to = have - ni + 1;
                }
                if (to <= 0) {
                    if (c == '0') {
                        add(o, "0", 1);
                        if (group && left > 1 && (left - 1) % 3 == 0) add(o, ",", 1);
                    } else if (c == '?') add(o, " ", 1);
                } else
                    for (int j = MAX(from, 0); j < to; j++) {
                        add(o, dg + j, 1);
                        int rest = have - j - 1;
                        if (group && rest && rest % 3 == 0) add(o, ",", 1);
                    }
            }
        } else if (c == '.' && !point && !inexp) {
            if (!ni && have) add(o, dg, len);
            point = true;
            add(o, ".", 1);
        } else if (c == ',' && last >= 0 && (group || scale)) l = 1;
        else if (i == ex) {
            add(o, s + i, 1);
            if (e < 0) add(o, "-", 1);
            else if (s[i + 1] == '+') add(o, "+", 1);
            inexp = true;
            l = 2;
        } else literal(o, s + i, l);
        i += l;
    }
}

int fmt_val(char *o, int size, const struct val *v, const char *code, color *col) {
    struct out b = { o, 0, size };
    *o = 0;
    if (v->t == V_NONE) return 0;
    if (v->t == V_BOOL) return snprintf(o, size, v->n ? "TRUE" : "FALSE");
    if (v->t == V_ERR) return snprintf(o, size, "%s", err_name(v->n));
    bool plain = !code || !*code || !strcasecmp(code, "General");
    if (v->t == V_TEXT) {
        struct sec s[4];
        int k = plain ? 0 : sections(code, s), i = k == 4 ? 3 : k == 1 && s[0].text ? 0 : -1;
        if (i < 0 || !strcmp(code, "@")) {
            int n = snprintf(o, size, "%s", v->s);
            return MIN(n, size - 1);
        }
        if (s[i].col && col) *col = s[i].col;
        for (int j = 0; j < s[i].n;) {
            char c;
            int l = step(s[i].s, s[i].n, j, &c);
            if (c == '@') add(&b, v->s, strlen(v->s));
            else literal(&b, s[i].s + j, l);
            j += l;
        }
        return b.n;
    }
    if (plain) return fmt_general(o, size, v->n, 11);
    struct sec s[4];
    int k = sections(code, s), i = 0;
    double x = v->n;
    bool sign = true;
    if (k == 4) k = 3;
#define HOLDS(q)                         \
    ((q).op == 0          ? x < (q).lim  \
            : (q).op == 1 ? x <= (q).lim \
            : (q).op == 2 ? x != (q).lim \
            : (q).op == 3 ? x > (q).lim  \
            : (q).op == 4 ? x >= (q).lim \
                          : x == (q).lim)
    if (s[0].cond || (k > 1 && s[1].cond)) {
        if (s[0].cond ? HOLDS(s[0]) : x > 0) i = 0;
        else if (k > 1 && (s[1].cond ? HOLDS(s[1]) : true)) i = 1;
        else i = k > 2 ? 2 : k > 1 && !s[1].cond ? 1 : 0;
    } else if (k == 2) {
        i = x < 0;
        sign = false;
    } else if (k == 3) {
        i = x < 0 ? 1 : x == 0 ? 2 : 0;
        sign = false;
    }
    if (s[i].col && col) *col = s[i].col;
    if (s[i].date) date_text(&b, x, &s[i]);
    else if (s[i].general) {
        for (int j = 0; j < s[i].n;) {
            char c;
            int l = step(s[i].s, s[i].n, j, &c);
            if ((c == 'g' || c == 'G') && !strncasecmp(s[i].s + j, "general", 7)) {
                char t[40];
                fmt_general(t, sizeof(t), sign ? x : fabs(x), 11);
                add(&b, t, strlen(t));
                l = 7;
            } else literal(&b, s[i].s + j, l);
            j += l;
        }
    } else if (s[i].text && !strpbrk(s[i].s, "0#?")) {
        char t[40];
        fmt_general(t, sizeof(t), x, 11);
        add(&b, t, strlen(t));
    } else number_text(&b, x, &s[i], sign);
    return b.n;
}

// ---- typed text ---------------------------------------------------------------------------------
static bool year_ok(int *y, int digits) {
    if (digits == 2) {
        *y += *y < 40 ? 2000 : 1900;
        return true;
    }
    return digits == 4 && *y >= 1900;
}

// kind: 1 h:mm, 2 h:mm:ss, 3 with am or pm, 4 more than a day
static bool time_parse(const char **ps, double *t, int *kind) {
    const char *s = *ps;
    int h = 0, n = 0;
    while (isdigit((u8)*s) && n < 5) {
        h = h * 10 + *s++ - '0';
        n++;
    }
    if (!n || *s != ':' || !isdigit((u8)s[1]) || !isdigit((u8)s[2])) return false;
    int m = (s[1] - '0') * 10 + s[2] - '0';
    s += 3;
    double sec = 0;
    *kind = 1;
    if (*s == ':' && isdigit((u8)s[1]) && isdigit((u8)s[2])) {
        char *e;
        sec = strtod(s + 1, &e);
        s = e;
        *kind = 2;
    }
    if (m > 59 || sec >= 60) return false;
    const char *q = s;
    while (*q == ' ') q++;
    int half = tolower((u8)*q);
    if ((half == 'a' || half == 'p') && tolower((u8)q[1]) == 'm') {
        if (h < 1 || h > 12) return false;
        h = h % 12 + (half == 'p' ? 12 : 0);
        s = q + 2;
        *kind = 3;
    }
    if (h > 23) *kind = 4;
    *t = (h * 3600.0 + m * 60 + sec) / 86400;
    *ps = s;
    return true;
}

static int month_name(const char *s, int *n) {
    for (int i = 0; i < 12; i++) {
        int l = strlen(MON[i]);
        if (!strncasecmp(s, MON[i], l) && !isalpha((u8)s[l])) {
            *n = l;
            return i + 1;
        }
        if (!strncasecmp(s, MON[i], 3) && !isalpha((u8)s[3])) {
            *n = 3 + (s[3] == '.');
            return i + 1;
        }
    }
    return 0;
}

static bool date_parse(const char *s, double *d, const char **fmt) {
    static char fb[40];
    int v[3] = { 0 }, w[3] = { 0 }, k = 0, name = -1;
    char sep = 0;
    const char *p = s;
    int y = 0, m = 0, day = 0, yd = 0;
    const char *f = NULL;
    double t = 0;
    int tk = 0;
    if (time_parse(&p, &t, &tk) && !*p) {
        *d = t;
        *fmt = tk == 1 ? "h:mm" : tk == 2 ? "h:mm:ss" : tk == 3 ? "h:mm AM/PM" : "[h]:mm:ss";
        return true;
    }
    p = s;
    while (k < 3) {
        int n = 0, mn = isalpha((u8)*p) ? month_name(p, &n) : 0;
        if (mn) {
            if (name >= 0) return false;
            name = k;
            v[k] = mn;
            p += n;
        } else {
            while (isdigit((u8)*p) && n < 5) {
                v[k] = v[k] * 10 + *p++ - '0';
                n++;
            }
            if (!n || n > 4) return false;
            w[k] = n;
        }
        k++;
        if (k == 3 || !*p) break;
        if (name >= 0 || isalpha((u8)p[*p == ' ' || *p == '-'])) {
            while (*p == ' ' || *p == ',' || *p == '.' || *p == '-') p++;
            if (!*p) break;
            continue;
        }
        if (!strchr("-./", *p) || (sep && *p != sep)) return false;
        sep = *p++;
        if (!*p && sep == '.') break;
    }
    if (name >= 0) {
        if (k < 2) return false;
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        if (name == 0) {
            m = v[0];
            if (k == 2 && w[1] == 4) {
                y = v[1];
                yd = 4;
                day = 1;
                f = "mmm yyyy";
            } else {
                day = v[1];
                y = v[2];
                yd = w[2];
            }
        } else if (name == 1) {
            day = v[0];
            m = v[1];
            y = v[2];
            yd = w[2];
        } else return false;
        if (k == 2 && !f) {
            y = tm.tm_year + 1900;
            yd = 4;
            f = "d mmm";
        }
        if (!f) f = "d mmm yyyy";
    } else if (k == 3 && w[0] == 4 && (sep == '-' || sep == '/')) {
        y = v[0];
        yd = 4;
        m = v[1];
        day = v[2];
        f = "yyyy-mm-dd";
    } else if (k == 3 && sep && w[0] < 3 && w[1] < 3) {
        bool us = sep == '/' && month_first;
        m = v[us ? 0 : 1];
        day = v[us ? 1 : 0];
        if (sep == '/' && m > 12 && day <= 12) {
            int q = m;
            m = day;
            day = q;
            us = !us;
        }
        y = v[2];
        yd = w[2];
        f = sep == '.' ? "dd.mm.yyyy" : sep == '-' ? "dd-mm-yyyy" : us ? "mm/dd/yyyy" : "dd/mm/yyyy";
    } else return false;
    if (!year_ok(&y, yd) || m < 1 || m > 12 || day < 1) return false;
    static const int ML[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (day > ML[m - 1] + (m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0))) return false;
    *d = day_num(y, m, day);
    if (*p == 'T' || *p == ' ') {
        do p++;
        while (*p == ' ');
        if (!time_parse(&p, &t, &tk) || tk == 4) return false;
        *d += t;
        snprintf(fb, sizeof(fb), "%s %s", f, tk == 1 ? "h:mm" : tk == 2 ? "h:mm:ss" : "h:mm AM/PM");
        f = fb;
    }
    if (*p == 'Z') p++;
    if (*p) return false;
    *fmt = f;
    return true;
}

static int gap_at(const char *s) {  // a sign between thousands other than the comma: its bytes
    if (*s == '.' || *s == ' ' || *s == '\'') return 1;
    if (!strncmp(s, "\xC2\xA0", 2)) return 2;
    return !strncmp(s, "\xE2\x80\xAF", 3) || !strncmp(s, "\xE2\x80\x89", 3) || !strncmp(s, "\xE2\x80\x99", 3) ? 3 : 0;
}

static bool plain_groups(char *p) {  // 1.234,50  1 234,50  1'234.50 become 1,234.50; true if that was done
    char o[80], sign = 0;
    const char *gap = NULL;
    int k = 0, run = 0, groups = 0, gl = 0;
    if (*p == '0' || strlen(p) > 78) return false;
    for (const char *q = p; *q;) {
        int l = gap_at(q);
        if (isdigit((u8)*q)) {
            o[k++] = *q++;
            run++;
        } else if (sign) return false;
        else if (l && isdigit((u8)q[l]) && (gap ? l == gl && !memcmp(gap, q, l) && run == 3 : run >= 1 && run <= 3)) {
            gap = q;
            gl = l;
            groups++;
            run = 0;
            o[k++] = ',';
            q += l;
        } else if ((*q == ',' || (*q == '.' && gap && *gap != '.')) && gap && run == 3 && isdigit((u8)q[1])) {
            sign = *q++;
            run = 0;
            o[k++] = '.';
        } else return false;
    }
    if (!groups) return false;
    if (!sign) {  // 1.234 may be a bit more than one, 12 345 two numbers
        if (run != 3) return false;
        if (*gap == '.' ? groups == 1 && comma_decimal < 2 : *gap != '\'' && !comma_decimal) return false;
    }
    o[k] = 0;
    strcpy(p, o);
    return true;
}

int decimal_vote(const char *s, int n) {
    int digits = 0, run = 0, dots = 0, commas = 0;
    char last = 0;
    bool threes = true;  // every group but the first has three digits
    if (n > 24) return 0;
    for (int k = 0; k < n; k++)
        if (isdigit((u8)s[k])) digits++, run++;
        else if (s[k] == '.' || s[k] == ',') {
            if (last && run != 3 && !(last == ',' && run == 2)) threes = false;
            last = s[k];
            run = 0;
            last == '.' ? dots++ : commas++;
        } else if (isalpha((u8)s[k]) || s[k] == ':' || s[k] == '/') return 0;
    if (digits < 2 || !last || !run || !threes) return 0;
    if (dots && commas) return last == '.' && dots == 1 ? -1 : last == ',' && commas == 1 ? 1 : 0;
    if (dots + commas > 1) return run != 3 ? 0 : dots ? 1 : -1;
    return run == 3 ? 0 : dots ? -1 : 1;
}

static bool lakhs(char *p) {  // 1,31,957.00 becomes 131957.00
    char o[80];
    int k = 0, run = 0, groups = 0, twos = 0;
    const char *q = p;
    for (; *q && *q != '.'; q++)
        if (isdigit((u8)*q)) run++, o[k++] = *q;
        else if (*q != ',' || run < 1 || run > 2 || (groups && run != 2)) return false;
        else {
            if (groups++) twos++;
            run = 0;
        }
    if (run != 3 || !twos || (*q && strspn(q + 1, "0123456789") != strlen(q + 1))) return false;
    memmove(p + k, q, strlen(q) + 1);
    memcpy(p, o, k);
    return true;
}

static const char *look_of(const char *cur, bool after, bool lakh, bool group, bool pct, int places) {
    static char o[200];
    char dec[20] = "", a[24] = "", z[24] = "";
    if (places) {
        memset(dec + 1, '0', MIN(places, 15));
        *dec = '.';
    }
    if (cur) snprintf(after ? z : a, 24, after ? " \"%s\"" : "\"%s\"", cur);
    if (pct) snprintf(o, sizeof(o), "0%s%%", dec);
    else if (lakh)
        snprintf(o, sizeof(o), "[>=10000000]%s##\\,##\\,##\\,##0%s%s;[>=100000]%s##\\,##\\,##0%s%s;%s##,##0%s%s", a,
            dec, z, a, dec, z, a, dec, z);
    else snprintf(o, sizeof(o), "%s%s%s%s", a, group || cur ? "#,##0" : "0", dec, z);
    return o;
}

static bool parse_num(const char *src, double *d, const char **fmt, bool exact) {
    *fmt = NULL;
    char s[80];
    while (*src == ' ' || !strncmp(src, "\xC2\xA0", 2)) src += *src == ' ' ? 1 : 2;
    int n = strlen(src);
    while (n && (src[n - 1] == ' ' || src[n - 1] == '\t')) n--;
    if (!n || n > 78) return false;
    memcpy(s, src, n);
    s[n] = 0;
    if (date_parse(s, d, fmt)) return true;
    static const char *const CUR[] = { "$", "€", "£", "¥", "₹", "₽", "₩", "₺", "zł", "Kč", "kr", "CHF", "USD", "EUR",
        "INR" };
    const char *cur = NULL;
    bool after = false, neg = false, par = false;
    char *p = s;
    if (*p == '(' && s[n - 1] == ')') {
        neg = par = true;
        s[--n] = 0;
        p++;
    }
    if (*p == '-' || *p == '+') {
        if (par) return false;
        neg = *p++ == '-';
    } else if (!strncmp(p, "−", 3)) {
        neg = true;
        p += 3;
    }
    for (int i = 0; i < LEN(CUR) && !cur; i++) {
        int l = strlen(CUR[i]);
        if (!strncmp(p, CUR[i], l)) {
            cur = CUR[i];
            p += l;
            while (*p == ' ') p++;
            if (*p == '-' && !neg) {
                neg = true;
                p++;
            }
        } else if (n > l && !strcmp(s + n - l, CUR[i])) {
            cur = CUR[i];
            after = true;
            n -= l;
            while (n && s[n - 1] == ' ') n--;
            s[n] = 0;
        }
    }
    int pct = 0;
    if (n && s[n - 1] == '%') {
        pct = 1;
        s[--n] = 0;
        while (n && s[n - 1] == ' ') s[--n] = 0;
    }
    if (cur && pct) return false;
    if (!isdigit((u8)*p) && !((*p == '.' || *p == ',') && isdigit((u8)p[1]))) return false;
    char b[80];
    int k = 0, comma = 0, run = 0, frac = 0;
    bool dot = false, ex = false, lakh = lakhs(p), group = lakh, plain = !lakh && plain_groups(p);
    int commas = 0;
    for (char *q = p; *q; q++) commas += *q == ',';
    if (commas && strchr(p, '.') > strrchr(p, ',')) plain = true;
    bool dec = !plain && commas == 1 && !strchr(p, '.') &&
        (comma_decimal || strspn(strchr(p, ',') + 1, "0123456789") != 3 || strchr(p, ',') - p > 3 || *p == '0' ||
            *p == ',');
    if (comma_decimal && !plain && !dec && commas) return false;
    for (; *p; p++) {
        if (isdigit((u8)*p)) {
            b[k++] = *p;
            run++;
            if (dot && !ex) frac++;
        } else if (*p == ',' && dec) {
            b[k++] = '.';
            dot = true;
            run = 0;
        } else if (*p == ',' && !dot && !ex) {
            if (comma ? run != 3 : run < 1 || run > 3) return false;
            comma++;
            run = 0;
            group = true;
        } else if (*p == '.' && !dot && !ex) {
            if (comma && run != 3) return false;
            b[k++] = '.';
            dot = true;
            run = 0;
        } else if ((*p == 'e' || *p == 'E') && !ex && !cur && k) {
            ex = true;
            b[k++] = 'e';
            if (p[1] == '+' || p[1] == '-') b[k++] = *++p;
            if (!isdigit((u8)p[1])) return false;
        } else return false;
    }
    if (comma && !dot && run != 3) return false;
    b[k] = 0;
    *d = strtod(b, NULL);
    if (!isfinite(*d)) return false;
    if (neg) *d = -*d;
    if (pct) {
        *d /= 100;
        *d = strtod(num_str(round_dec(*d, 17)), NULL);
    }
    if (ex) *fmt = "0.00E+00";
    else if (pct || cur || group) {
        bool cents = cur && !group && !exact;  // $5 is shown as $5.00
        *fmt = look_of(cur, after, lakh && !neg, group, pct, exact ? frac : frac || cents ? 2 : 0);
    } else if (exact && frac) {
        const char *t = num_str(*d), *q = strchr(t, '.');  // zeros at the end
        if (!strchr(t, 'e') && (q ? (int)strlen(q + 1) : 0) < frac)
            *fmt = look_of(NULL, false, false, false, false, frac);
    }
    return true;
}

bool num_parse(const char *s, double *d, const char **fmt) {
    const char *none;
    return parse_num(s, d, fmt ? fmt : &none, false);
}

const char *fmt_exact(const char *s) {
    const char *f;
    double v;
    return parse_num(s, &v, &f, true) ? f : NULL;
}

struct val typed(const char *s, const char **fmt) {
    struct val v = { 0 };
    const char *f = NULL;
    if (fmt) *fmt = NULL;
    if (!*s) return v;
    if (*s == '\'') {
        v.t = V_TEXT;
        v.s = s + 1;
        return v;
    }
    if (!strcasecmp(s, "true") || !strcasecmp(s, "false")) {
        v.t = V_BOOL;
        v.n = tolower(*s) == 't';
        return v;
    }
    if (*s == '#')
        for (int e = 1; e <= E_CIRC; e++)
            if (!strcasecmp(s, err_name(e))) {
                v.t = V_ERR;
                v.n = e;
                return v;
            }
    double d;
    if (num_parse(s, &d, &f)) {
        v.t = V_NUM;
        v.n = d;
        if (fmt) *fmt = f;
        return v;
    }
    v.t = V_TEXT;
    v.s = s;
    return v;
}
