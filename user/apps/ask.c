// SPDX-License-Identifier: GPL-3.0-or-later
// The mind of Vectra OS Assistant: no network and no guessing machine, but rules. A question is cut into words, freed
// from politeness and typing mistakes, and handed to one handler after the other; the first that understands it
// answers. What no handler knows is looked up in a list of answers, the help pages and the system guide, weighted by
// how rare the words are.
#include "ask.h"

#include <sys/random.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>

#include "../aura/proto.h"
#include "../lib/calc.h"
#include "gbook.h"

static FILE *O;        // the answer
static char raw[700];  // the question as it was typed
static struct word {
    char t[40];
    int at, len;  // in raw
} W[90];
static int nw;
static bool how, done_;  // how: somebody wants to know, not to have it done
static char undo_[8192], first_[600];

#define S(...) fprintf(O, __VA_ARGS__)

// ---- words
// ---------------------------------------------------------------------------------------------------------------------------
static bool in(const char *w, const char *list) {  // "a b c"
    size_t n = strlen(w);
    for (const char *p = list; n && (p = strstr(p, w)); p += n)
        if ((p == list || p[-1] == ' ') && (p[n] == ' ' || !p[n])) return true;
    return false;
}

static int at_(const char *w, int from) {  // one word, or several joined with _
    char b[80];
    snprintf(b, sizeof(b), "%s", w);
    for (int i = from; i < nw; i++) {
        char *p = b, *s;
        char c[80];
        strcpy(c, b), p = c;
        int k = 0;
        while ((s = strsep(&p, "_")) && i + k < nw && !strcmp(s, W[i + k].t)) k++;
        if (!s) return i;
    }
    return -1;
}

static int find(const char *list) {  // where the first of these words is
    char b[900], *p = b, *s;
    int best = -1;
    snprintf(b, sizeof(b), "%s", list);
    while ((s = strsep(&p, " "))) {
        int k = *s ? at_(s, 0) : -1;
        if (k >= 0 && (best < 0 || k < best)) best = k;
    }
    return best;
}
static bool any(const char *list) { return find(list) >= 0; }

static const char *rest(int i) {  // the text from word i on, as it was typed
    static char b[4][700];
    static int k;
    char *o = b[k++ & 3];
    snprintf(o, sizeof(b[0]), "%s", i < nw ? raw + W[i].at : "");
    size_t n = strlen(o);
    while (n && strchr(" ?.!,", o[n - 1])) o[--n] = 0;
    if (n > 1 && (*o == '"' || *o == '\'') && o[n - 1] == *o) o[n - 1] = 0, o++;
    return o;
}

static const char *between(int a, int b) {  // words a .. b-1
    static char o[700];
    if (a >= b || a >= nw) return "";
    snprintf(o, sizeof(o), "%.*s", W[b - 1].at + W[b - 1].len - W[a].at, raw + W[a].at);
    return o;
}

static void drop(int i, int n) { memmove(W + i, W + i + n, (nw - i - n) * sizeof(*W)), nw -= n; }

static void push(const char *s, int n, int at, int len) {
    if (nw >= LEN(W) - 4 || n <= 0) return;
    snprintf(W[nw].t, sizeof(W[nw].t), "%.*s", n, s), W[nw].at = at, W[nw].len = len, nw++;
}

static void words_of(const char *q) {
    static const char *const SHORT[][3] = { { "what's", "what", "is" }, { "whats", "what", "is" },
        { "it's", "it", "is" }, { "that's", "that", "is" }, { "where's", "where", "is" }, { "how's", "how", "is" },
        { "who's", "who", "is" }, { "i'm", "i", "am" }, { "don't", "do", "not" }, { "dont", "do", "not" },
        { "can't", "can", "not" }, { "cant", "can", "not" }, { "cannot", "can", "not" }, { "doesn't", "does", "not" },
        { "doesnt", "does", "not" }, { "isn't", "is", "not" }, { "isnt", "is", "not" }, { "won't", "will", "not" },
        { "wont", "will", "not" }, { "didn't", "did", "not" }, { "i'd", "i", "would" }, { "let's", "let", "us" },
        // Hindi in Latin letters, as many people type it
        { "kholo", "open" }, { "khol", "open" }, { "kholna", "open" }, { "chalu", "on" }, { "shuru", "start" },
        { "band", "off" }, { "badhao", "increase" }, { "badha", "increase" }, { "badao", "increase" },
        { "ghatao", "decrease" }, { "kam", "decrease" }, { "awaaz", "volume" }, { "awaz", "volume" },
        { "aawaz", "volume" }, { "roshni", "brightness" }, { "kitna", "how", "much" }, { "kitni", "how", "much" },
        { "kya", "what" }, { "kaise", "how" }, { "kahan", "where" }, { "kab", "when" }, { "samay", "time" },
        { "kal", "tomorrow" }, { "aaj", "today" }, { "baje", "oclock" }, { "jagao", "wake" }, { "jagana", "wake" },
        { "yaad", "remind" }, { "dhundo", "find" }, { "dhoondo", "find" }, { "hatao", "remove" }, { "gaana", "music" },
        { "gana", "music" }, { "bajao", "play" }, { "madad", "help" }, { "dhanyavaad", "thanks" },
        { "dhanyawad", "thanks" }, { "shukriya", "thanks" }, { "namaste", "hello" }, { "namaskar", "hello" },
        { "mera", "my" }, { "meri", "my" }, { "mujhe", "me" }, { "nahi", "not" }, { "tasveer", "picture" },
        { "likho", "write" }, { "bhasha", "language" } };
    nw = 0;
    snprintf(raw, sizeof(raw), "%s", q);
    for (char *p = raw; *p; p++)
        if ((u8)*p < 32) *p = ' ';
    for (int i = 0; raw[i];) {
        while (raw[i] == ' ') i++;
        int a = i;
        while (raw[i] && raw[i] != ' ') i++;
        int b = i;
        while (a < b && strchr("\"'([{<`,;:!?", raw[a])) a++;
        while (b > a && strchr("\"')]}>`,;:!?.", raw[b - 1])) b--;
        if (a >= b) continue;
        char t[60];
        int n = 0;
        for (int k = a; k < b && n < 59; k++) {
            if (!strncmp(raw + k, "’", 3)) t[n++] = '\'', k += 2;
            else t[n++] = tolower((u8)raw[k]);
        }
        t[n] = 0;
        int hit = -1;
        for (int k = 0; k < LEN(SHORT); k++)
            if (!strcmp(t, SHORT[k][0])) hit = k;
        if (hit >= 0) {
            push(SHORT[hit][1], strlen(SHORT[hit][1]), a, b - a);
            if (SHORT[hit][2]) push(SHORT[hit][2], strlen(SHORT[hit][2]), a, b - a);
            continue;
        }
        if (n > 2 && !strcmp(t + n - 2, "'s")) n -= 2, t[n] = 0;
        if (isdigit((u8)*t) && !strchr(t, '/') && !strchr(t, '-')) {  // 10min, 7pm, 1h30m, 5km, 20%
            int k = 0, parts = 0;
            bool ok = true;
            for (int e = 0; t[e]; e++) ok &= isalnum((u8)t[e]) || strchr(".:%,", t[e]) || (t[e] & 0x80);
            while (ok && t[k] && parts++ < 6) {
                int s = k;
                bool d = isdigit((u8)t[k]);
                while (t[k] && (d ? isdigit((u8)t[k]) || strchr(".:,", t[k]) : !isdigit((u8)t[k]))) k++;
                push(t + s, k - s, a + s, k - s);
            }
            if (ok) continue;
        }
        push(t, n, a, b - a);
    }
    // politeness, and the name of the assistant
    static const char *const FIRST[] = { "can_you", "could_you", "would_you", "will_you", "i_want_you_to", "i_want_to",
        "i_would_like_to", "i_need_to", "help_me_to", "help_me" };
    static const char *const POLITE[] = { "please", "hey_vectra", "ok_vectra", "okay_vectra", "hi_vectra",
        "hey_assistant", "kindly", "just", "for_me", "karo", "kar_do", "kardo", "do_na", "ko", "hai", "bhai",
        "quickly" };
    for (int i = 0; i < LEN(POLITE); i++)
        for (int k; (k = at_(POLITE[i], 0)) >= 0;) {
            int n = 1;
            for (const char *p = POLITE[i]; *p; p++) n += *p == '_';
            if (n >= nw) break;
            drop(k, n);
        }
    while (nw > 1 && in(W[0].t, "and so then also well ok okay now hey tell me")) drop(0, 1);
    for (int i = 0; i < LEN(FIRST); i++) {
        int n = 1;
        for (const char *p = FIRST[i]; *p; p++) n += *p == '_';
        if (at_(FIRST[i], 0) == 0 && n < nw) drop(0, n), i = -1;
    }
    how = nw &&
        (in(W[0].t, "how where what which who why when is are does do can may should whats") ||
            any("how_do how_to how_can what_is what_are"));
    for (int i = 1; i < nw - 1; i++)  // "show me …"
        if (in(W[i].t, "me us") && in(W[i - 1].t, "show tell give open find bring")) drop(i--, 1);
    if (nw > 1 && !strcmp(W[0].t, "do") && !in(W[1].t, "i you we they the")) how = false;  // "do not disturb on"
}

static int edits(const char *a, const char *b) {  // how many typing mistakes lie between them, 3 = too many
    int n = strlen(a), m = strlen(b), d[42][42];
    if (n > 40 || m > 40 || abs(n - m) > 2) return 3;
    for (int i = 0; i <= n; i++)
        for (int j = 0; j <= m; j++) {
            if (!i || !j) {
                d[i][j] = i + j;
                continue;
            }
            d[i][j] = MIN(MIN(d[i - 1][j], d[i][j - 1]) + 1, d[i - 1][j - 1] + (a[i - 1] != b[j - 1]));
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1])
                d[i][j] = MIN(d[i][j], d[i - 2][j - 2] + 1);
        }
    return MIN(d[n][m], 3);
}

static const char KNOWN[] =
    "about accent alarm animations antivirus appearance application archive assistant background battery birthday bluetooth bright brightness brighter browser calculator calendar camera change charging chess cleaner clipboard clock close colour computer connect convert "
    "converter create dark database decrease delete desktop dictionary disable disk display disturb document documents download downloads editor empty enable encrypt excel files find firewall folder forge fullscreen games guide hidden icons image increase install internet keyboard language "
    "largest launch layout light lock louder maps meaning memory microphone minutes monitor mouse music network night notepad notes notification notifications office open panel password passwords photo picture pictures play pointer powerpoint presentation print printer processes processor "
    "quieter recorder remind reminder remove restart screen screenshot settings sheets shortcut shortcuts shutdown slides snake sound space speaker spreadsheet storage studio system taskbar terminal theme themes time timer tomorrow touchpad trash turn uninstall update version video viewer virus volume wallpaper "
    "wallpapers water weather website wellbeing widgets wifi window windows word workspace writer minesweeper";

static bool repair(char *said, int size) {  // typing mistakes; what it was read as
    bool any_ = false;
    int k = 0;
    for (int i = 0; i < nw; i++) {
        char *t = W[i].t;
        bool letters = strlen(t) > 3;
        for (char *p = t; *p; p++) letters &= islower((u8)*p) != 0;
        if (letters && !in(t, KNOWN)) {
            int best = 1 + (strlen(t) > 7), was = best + 1;
            char w[40], good[40] = "";
            for (const char *p = KNOWN; *p;) {
                int n = strcspn(p, " ");
                snprintf(w, sizeof(w), "%.*s", n, p), p += n + (p[n] == ' ');
                int e = edits(t, w);
                if (e < was && e <= best && *w == *t) was = e, strcpy(good, w);
            }
            if (*good) strcpy(t, good), any_ = true;
        }
        k += snprintf(said + k, MAX(size - k, 0), "%s%s", i ? " " : "", t);
        if (k >= size) break;
    }
    return any_;
}

// ---- numbers, times and days
// --------------------------------------------------------------------------------------------------------------
static int number_at(int i, double *v) {  // how many words it is long
    static const char *const N[] = { "zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine",
        "ten", "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen" };
    static const char *const TENS[] = { "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety" };
    if (i < 0 || i >= nw) return 0;
    const char *t = W[i].t;
    char b[40], *e;
    int n = 0;
    for (const char *p = t; *p && n < 39; p++)
        if (*p != ',' || !isdigit((u8)p[1])) b[n++] = *p;
    b[n] = 0;
    *v = strtod(b, &e);
    if (e != b && (!*e || !strcmp(e, "%")) && (isdigit((u8)*b) || strchr("-+.", *b))) return 1;
    for (int k = 0; k < LEN(N); k++)
        if (!strcmp(t, N[k])) return *v = k, 1;
    for (int k = 0; k < LEN(TENS); k++)
        if (!strcmp(t, TENS[k])) {
            *v = 20 + k * 10;
            for (int u = 1; u < 10; u++)
                if (i + 1 < nw && !strcmp(W[i + 1].t, N[u])) return *v += u, 2;
            return 1;
        }
    if (!strcmp(t, "hundred")) return *v = 100, 1;
    return 0;
}

static bool number(double *v) {
    for (int i = 0; i < nw; i++)
        if (number_at(i, v)) return true;
    return false;
}

static double unit_secs(const char *t) {
    return in(t, "s sec secs second seconds")        ? 1
        : in(t, "m min mins minute minutes minit")   ? 60
        : in(t, "h hr hrs hour hours ghanta ghante") ? 3600
        : in(t, "day days din")                      ? 86400
        : in(t, "week weeks")                        ? 604800
                                                     : 0;
}

static double span(int *from, int *to) {  // "10 minutes", "1 hour 30 minutes", "half an hour"; in seconds
    for (int i = 0; i < nw; i++) {
        double v, all = 0;
        int k = i, n;
        if (!strcmp(W[i].t, "half") && at_("hour", i) > 0 && at_("hour", i) <= i + 2)
            return *from = i, *to = at_("hour", i) + 1, 1800;
        if (in(W[i].t, "a an") && i + 1 < nw && unit_secs(W[i + 1].t) >= 60 && strlen(W[i + 1].t) > 1)
            return *from = i, *to = i + 2, unit_secs(W[i + 1].t);
        while ((n = number_at(k, &v)) && k + n < nw && unit_secs(W[k + n].t) > 0) {
            all += v * unit_secs(W[k + n].t), k += n + 1;
            if (k < nw && !strcmp(W[k].t, "and") && number_at(k + 1, &v)) k++;
        }
        if (all > 0) return *from = i, *to = k, all;
    }
    return 0;
}

static bool clock_at(int *from, int *to, int *min) {  // "7", "7:30 pm", "half past 7", "noon"
    for (int i = 0; i < nw; i++) {
        int h = -1, m = 0, k = i, past = 0;
        double v;
        if (in(W[i].t, "noon midday")) return *from = i, *to = i + 1, *min = 720, true;
        if (!strcmp(W[i].t, "midnight")) return *from = i, *to = i + 1, *min = 0, true;
        if (at_("half_past", i) == i) past = 30, k = i + 2;
        else if (at_("quarter_past", i) == i) past = 15, k = i + 2;
        else if (at_("quarter_to", i) == i) past = -15, k = i + 2;
        if (k >= nw) continue;
        int a, b, n = 1;
        if (sscanf(W[k].t, "%d:%d", &a, &b) == 2 && a < 24 && b < 60) h = a, m = b;
        else if ((n = number_at(k, &v)) && v == (int)v && v >= 0 && v < 25) h = v;
        if (h < 0) continue;
        bool said = strchr(W[k].t, ':') || past, pm = false, am = false;
        int e = k + n;
        if (e < nw && in(W[e].t, "am a.m")) am = said = true, e++;
        else if (e < nw && in(W[e].t, "pm p.m")) pm = said = true, e++;
        else if (e < nw && in(W[e].t, "oclock o'clock")) said = true, e++;
        if (at_("in_the_evening", e) == e || at_("in_the_afternoon", e) == e || at_("at_night", e) == e)
            pm = said = true, e += at_("at_night", e) == e ? 2 : 3;
        if (at_("in_the_morning", e) == e) am = said = true, e += 3;
        if (!said && !(i && in(W[i - 1].t, "at by @"))) continue;
        if (e < nw && unit_secs(W[e].t) > 0 && !strchr(W[k].t, ':')) continue;  // 7 minutes
        if (pm && h < 12) h += 12;
        if (am && h == 12) h = 0;
        h = (h * 60 + m + past + 1440) % 1440;
        return *from = i, *to = e, *min = h, true;
    }
    return false;
}

static const char *const MON[] = { "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec" };
static const char *const DAYN[] = { "sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday" };

static const char *day_name(int i) {
    return (const char *[]){ "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" }[i];
}
static const char *month_name(int i) {
    return (const char *[]){ "January", "February", "March", "April", "May", "June", "July", "August", "September",
        "October", "November", "December" }[i];
}

static struct tm today(void) {
    time_t t = getenv("ASK_NOW") ? atol(getenv("ASK_NOW")) : time(NULL);
    struct tm m;
    localtime_r(&t, &m);
    return m;
}

static int month_of(const char *t) {
    for (int k = 0; k < 12; k++)
        if (!strncmp(t, MON[k], 3) &&
            (strlen(t) == 3 ||
                in(t, "january february march april may june july august september sept october november december")))
            return k;
    return -1;
}

static bool day_at(int *from, int *to, struct tm *d) {  // "tomorrow", "friday", "3 jan 2027", "25/12"
    *d = today(), d->tm_isdst = -1, d->tm_hour = 12, d->tm_min = d->tm_sec = 0;
    for (int i = 0; i < nw; i++) {
        int a, b, c, m;
        double v;
        const char *t = W[i].t;
        if (at_("day_after_tomorrow", i) == i) return *from = i, *to = i + 3, d->tm_mday += 2, mktime(d), true;
        if (in(t, "today tonight")) return *from = i, *to = i + 1, true;
        if (in(t, "tomorrow tmrw")) return *from = i, *to = i + 1, d->tm_mday++, mktime(d), true;
        if (!strcmp(t, "yesterday")) return *from = i, *to = i + 1, d->tm_mday--, mktime(d), true;
        for (int k = 0; k < 7; k++)
            if (!strcmp(t, DAYN[k]) || (strlen(t) == 3 && !strncmp(t, DAYN[k], 3) && k)) {
                int n = (k - d->tm_wday + 7) % 7;
                *from = i - (i && in(W[i - 1].t, "next this on")), *to = i + 1, d->tm_mday += n ? n : 7;
                return mktime(d), true;
            }
        if (sscanf(t, "%d-%d-%d", &a, &b, &c) == 3 && a > 1900 && b > 0 && b < 13 && c > 0 && c < 32)
            return *from = i, *to = i + 1, d->tm_year = a - 1900, d->tm_mon = b - 1, d->tm_mday = c, mktime(d), true;
        int parts = sscanf(t, "%d/%d/%d", &a, &b, &c);
        if (parts >= 2 && a > 0 && a < 32 && b > 0 && b < 13) {
            d->tm_mday = a, d->tm_mon = b - 1;
            if (parts == 3) d->tm_year = c < 100 ? c + 100 : c - 1900;
            else if (d->tm_mon < today().tm_mon || (d->tm_mon == today().tm_mon && a < today().tm_mday)) d->tm_year++;
            return *from = i, *to = i + 1, mktime(d), true;
        }
        if ((m = month_of(t)) >= 0) {
            int day = 0, y = 0, lo = i, hi = i + 1, n;
            int p = i - 1;
            if (p >= 0 && in(W[p].t, "of")) p--;
            if (p >= 0 && in(W[p].t, "st nd rd th")) p--;
            if (p >= 0 && (n = number_at(p, &v)) && v >= 1 && v <= 31) day = v, lo = p;
            else if (i + 1 < nw && number_at(i + 1, &v) && v >= 1 && v <= 31)
                day = v, hi = i + 2, hi += hi < nw && in(W[hi].t, "st nd rd th");
            if (!day) continue;
            if (hi < nw && number_at(hi, &v) && v > 1900 && v < 2200) y = v, hi++;
            d->tm_mon = m, d->tm_mday = day;
            if (y) d->tm_year = y - 1900;
            else if (m < today().tm_mon || (m == today().tm_mon && day < today().tm_mday)) d->tm_year++;
            return *from = lo, *to = hi, mktime(d), true;
        }
    }
    return false;
}

static const char *day_str(const struct tm *d) {
    struct tm t = *d, n = today();
    char b[60];
    strftime(b, sizeof(b), "%A, %-d %B %Y", &t);
    n.tm_hour = 12, n.tm_min = n.tm_sec = 0, n.tm_isdst = -1, t.tm_hour = 12, t.tm_min = t.tm_sec = 0, t.tm_isdst = -1;
    int k = lrint(difftime(mktime(&t), mktime(&n)) / 86400);
    return !k ? "today" : k == 1 ? "tomorrow" : sfmt("%s", b);
}

static const char *span_str(double s) {
    long n = lrint(s);
    if (n < 90) return sfmt("%ld seconds", n);
    if (n < 3600) return n % 60 ? sfmt("%ld min %ld s", n / 60, n % 60) : sfmt("%ld minutes", n / 60);
    return n % 3600 ? sfmt("%ld h %ld min", n / 3600, n % 3600 / 60)
                    : sfmt("%ld hour%s", n / 3600, n == 3600 ? "" : "s");
}

static const char *clock_str(int min) {
    return P.clock24 ? sfmt("%02d:%02d", min / 60, min % 60)
                     : sfmt("%d:%02d %s", (min / 60 + 11) % 12 + 1, min % 60, min < 720 ? "am" : "pm");
}

// ---- doing things
// ----------------------------------------------------------------------------------------------------------------------------
static void button_(const char *label, const char *action) { S(">%s\t%s\n", label, action); }
static void run(const char *cmd) { launch(cmd); }

static char *output(const char *a0, const char *a1, const char *a2, const char *a3) {
    const char *const a[] = { a0, a1, a2, a3, NULL };
    int st = 0;
    char *o = run_capture(a, &st);
    if (o && st) free(o), o = NULL;
    return o;
}

static bool program(const char *a0, const char *a1, const char *a2, const char *a3, const char *a4, char *err,
    int size) {  // true when it went well
    const char *const a[] = { a0, a1, a2, a3, a4, NULL };
    int st = 0;
    char *o = run_capture(a, &st);
    snprintf(err, size, "%s", o ? o : "");
    err[strcspn(err, "\n")] = 0;
    free(o);
    return !st;
}

static void set_begin(void) { prefs_text(undo_, sizeof(undo_)); }
static void set_end(const char *said) {
    prefs_save();
    S("%s\n", said), button_("Undo", "undo:");
}

static void undo(void) {  // the settings as they were
    if (!*undo_) return;
    char *t = strdup(undo_), *sv;
    for (char *l = strtok_r(t, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
        char *v = strchr(l, '=');
        if (!v) continue;
        *v++ = 0;
#define S_(n, z, d) \
    if (!strcmp(l, #n)) snprintf(P.n, sizeof(P.n), "%s", v);
#define I_(n, d) \
    if (!strcmp(l, #n)) P.n = atoi(v);
#define F_(n, d) \
    if (!strcmp(l, #n)) P.n = atof(v);
        PREFS(S_, I_, F_)
#undef S_
#undef I_
#undef F_
    }
    free(t);
    theme_update(), prefs_save(), *undo_ = 0;
}

static void go_to(const char *what) {  // a file, or an address with its spaces written as the web wants them
    char b[1400];
    snprintf(b, sizeof(b), "%s", what);
    for (char *p = strstr(b, "://") ? b : NULL; p && *p; p++)
        if (*p == ' ') *p = '+';
    open_file(b);
}

const char *ask_do(const char *a) {
    static char said[300];
    const char *v = strchr(a, ':') ? strchr(a, ':') + 1 : a;
    *said = 0;
    if (!strncmp(a, "run:", 4)) run(v);
    else if (!strncmp(a, "open:", 5)) go_to(v);
    else if (!strncmp(a, "type:", 5)) run(sfmt("terminal --type %s", shell_quote(v)));
    else if (!strncmp(a, "copy:", 5)) clipboard_set(v, strlen(v)), snprintf(said, sizeof(said), "Copied.");
    else if (!strncmp(a, "undo:", 5))
        snprintf(said, sizeof(said), *undo_ ? "It is as it was before." : "There is nothing to undo."), undo();
    else if (!strncmp(a, "session:", 8)) desktop_call(C_SESSION, atoi(v), 0, NULL, 0, -1);
    else if (!strncmp(a, "sys:", 4)) {
        char m[300] = "";
        snprintf(said, sizeof(said), "%s", vsys(m, sizeof(m), v, NULL) ? *m ? m : "That did not work." : "Done.");
    } else if (!strncmp(a, "trash:", 6)) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/.local/share/Trash", home_dir());
        snprintf(said, sizeof(said), "%s",
            !access(p, F_OK) && remove_tree(p) ? "Not everything could be removed." : "The trash is empty.");
    }
    return *said ? said : NULL;
}

// ---- small talk, sums, units
// -------------------------------------------------------------------------------------------------------------------
static void examples(void) {
    static const char *const E[] = { "open Writer", "turn on dark mode", "set a timer for 10 minutes",
        "remind me to call Asha at 5 pm", "how much memory is used", "find my largest files", "what does chmod do",
        "convert 5 miles to km", "15% of 2400", "what does serendipity mean", "how do I connect to the internet",
        "play rain sounds", "change the wallpaper to Fjord", "show Agra on the map", "is my computer all right",
        "what is on my calendar" };
    struct tm t = today();
    for (int i = 0; i < 4; i++) S("?%s\n", E[(t.tm_min * 3 + t.tm_yday + i * 5) % LEN(E)]);
}

static bool h_talk(void) {
    char name[80];
    snprintf(name, sizeof(name), "%s", getenv("USER") ? getenv("USER") : "");
    if (*name) *name = toupper((u8)*name);
    if (nw <= 3 && any("hello hi hey good_morning good_evening good_afternoon namaste") && !any("open")) {
        int h = today().tm_hour;
        S("%s%s%s! What can I do for you?\n",
            h < 5        ? "Hello"
                : h < 12 ? "Good morning"
                : h < 18 ? "Good afternoon"
                         : "Good evening",
            *name ? ", " : "", name),
            examples();
        return true;
    }
    if (nw <= 4 && any("thanks thank thank_you thx")) return S("You are welcome!\n"), true;
    if (any("how_are_you"))
        return S("All my parts are in order, thank you. Shall I look whether the computer's are too?\n?is my computer all right\n"),
               true;
    if (nw <= 2 && any("bye goodbye good_night"))
        return S("Goodbye! Super + L locks the screen.\n>Lock the screen\tsession:1\n>Turn the computer off\tsession:4\n"),
               true;
    if (any("who_are_you what_are_you your_name are_you_human are_you_an_ai are_you_ai"))
        return S("I am the assistant of VectraOS. I work on this computer only: no network, no account, and nobody reads along.\nI am not a language model that can talk about everything: I know this system, its apps and its commands, and I can do things in it for you.\n"),
               examples(), true;
    if ((nw <= 2 && any("help")) || any("what_can_you_do what_do_you_know what_can_i_ask what_can_i_say")) {
        S("# What I can do\n- **Open** apps, folders, files and settings: “open sheets”, “open Downloads”\n- **Change** how it looks and sounds: “dark mode on”, “volume 40”, “wallpaper Fjord”, “bigger text”\n- **Remind** you: “timer for 10 minutes”, “wake me at 7”, “remind me to call Asha tomorrow at 5 pm”, “add milk to my tasks”\n"
          "- **Look** after the computer: “how much memory is used”, “largest files”, “why is it slow”, “no sound”\n- **Find** files: “find my resume”\n- **Explain** commands and words: “what does ls -la do”, “meaning of serendipity”, “how do I unpack a zip file”\n- **Calculate** and convert: “15%% of 2400”, “5 miles in km”, “days until 25 december”\n- **Show** places: “show Agra on the map”, “route from Agra to Delhi”\n");
        return true;
    }
    if (any("joke jokes funny")) {
        static const char *const J[] = {
            "There are 10 kinds of people: those who understand binary numbers and those who do not.",
            "Why do programmers mix up Halloween and Christmas? Because Oct 31 is Dec 25.",
            "A process walks into a bar and orders a fork. The bartender says: “That will be two bills.”",
            "I would tell you a joke about UDP, but you might not get it.",
            "How many programmers does it take to change a light bulb? None, that is a hardware problem.",
            "The computer was cold this morning. It had left its Windows open. This one has none of those."
        };
        return S("%s\n?another joke\n", J[(time(NULL) / 7) % LEN(J)]), true;
    }
    if (nw < 6 && any("quote inspire motivate motivation")) {
        char *o = output("wellbeing", "--quote", NULL, NULL);
        if (o) S("%s\n>More quotes\trun:wellbeing quotes\n", o);
        free(o);
        return o != NULL;
    }
    if (any("flip_a_coin toss_a_coin coin heads_or_tails"))
        return S("%s.\n?flip a coin\n", rand() & 1 ? "Heads" : "Tails"), true;
    if (any("roll_a_dice roll_a_die roll_dice throw_a_dice dice"))
        return S("You rolled a **%d**.\n?roll a dice\n", 1 + rand() % 6), true;
    if (any("random_number") || (any("random") && any("number"))) {
        double v, lo = 1, hi = 100;
        int n = 0;
        for (int i = 0; i < nw; i++)
            if (number_at(i, &v)) n++ ? (hi = v) : (lo = v);
        if (n == 1) hi = lo, lo = 1;
        return S("%ld\n", (long)(MIN(lo, hi) + rand() / (RAND_MAX + 1.) * (fabs(hi - lo) + 1))), true;
    }
    if (any("password passphrase") && any("make create generate random suggest strong new") &&
        !any("change forgot my user login")) {
        static const char C[] = "abcdefghjkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789-_+=%";
        u8 r[20];
        char p[21];
        if (getrandom(r, 20, 0) != 20) return false;
        for (int i = 0; i < 20; i++) p[i] = C[r[i] % (sizeof(C) - 1)];
        p[20] = 0;
        return S("`%s\n>Copy it\tcopy:%s\n>Keep it in Vectra Passwords\trun:passwords\n", p, p), true;
    }
    return false;
}

static bool h_sum(void) {
    if (any("sum_of add total_of") &&
        !any("cells column task tasks calendar event list table")) {  // "the sum of 5 and 6"
        double v, all = 0;
        int k = 0, other = 0;
        for (int i = 0, c; i < nw; i += MAX(c, 1))
            if ((c = number_at(i, &v))) all += v, k++;
            else other += !in(W[i].t, "what is the sum of add total and calculate plus to together");
        if (k > 1 && !other) return S("**%.12g**\n>Copy %.12g\tcopy:%.12g\n", all, all, all), true;
    }
    char e[600];
    int n = 0, digits = 0, ops = 0;
    static const char *const SAY[][2] = { { "plus", "+" }, { "minus", "-" }, { "times", "*" }, { "multiplied_by", "*" },
        { "into", "*" }, { "divided_by", "/" }, { "over", "/" }, { "to_the_power_of", "^" }, { "power", "^" },
        { "squared", "^2" }, { "cubed", "^3" }, { "percent_of", "% of" }, { "percent", "%" }, { "mod", "%" },
        { "x", "*" }, { "square_root_of", "sqrt" }, { "root_of", "sqrt" } };
    int i = 0;
    while (i < nw && in(W[i].t, "what is calculate compute how much solve evaluate the equals")) i++;
    int from = i;
    for (; i < nw; i++) {
        const char *t = W[i].t;
        bool known = false;
        for (int k = 0; k < LEN(SAY) && !known; k++)
            if (at_(SAY[k][0], i) == i) {
                n += snprintf(e + n, sizeof(e) - n, " %s ", SAY[k][1]), ops++, known = true;
                for (const char *p = SAY[k][0]; *p; p++) i += *p == '_';
            }
        if (known) continue;
        double v;
        int c = number_at(i, &v);
        if (c && !isdigit((u8)*t) && !strchr("+-.", *t)) {
            n += snprintf(e + n, sizeof(e) - n, " %g ", v), i += c - 1, digits++;
            continue;
        }
        bool ok = true;
        for (const char *p = t; *p; p++)
            ok &= isdigit((u8)*p) || strchr("+-*/^().,%", *p) || !strncmp(p, "×", 2) || !strncmp(p, "÷", 2) ||
                (*p & 0x80);
        ok |= in(t, "of pi e sqrt sin cos tan log ln abs") || strstr(t, "sqrt(") || strstr(t, "sin(") ||
            strstr(t, "cos(") || strstr(t, "log(") || !strncmp(t, "0x", 2);
        if (!ok || n > (int)sizeof(e) - 60) return false;
        for (const char *p = t; *p; p++) digits += isdigit((u8)*p) != 0, ops += strchr("+-*/^%(", *p) != NULL;
        n += snprintf(e + n, sizeof(e) - n, "%s ", between(i, i + 1));
    }
    e[n] = 0;
    if (!digits || !ops || from >= nw) return false;
    if (strlen(rest(from)) < sizeof(e) && strpbrk(rest(from), "()+*/^") && !strpbrk(e, "%") &&
        !any("plus minus times divided_by into"))
        snprintf(e, sizeof(e), "%s", rest(from));  // brackets count
    struct calc c = { 0 };
    double v = calc_eval(&c, e);
    if (c.error) return false;
    char o[60];
    snprintf(o, sizeof(o), "%.12g", v);
    S("%s = **%s**\n>Copy %s\tcopy:%s\n>Open the calculator\trun:calculator\n", rest(from), o, o, o);
    return true;
}

static bool h_units(void) {
    static const struct {
        const char *w, *name;
        int kind;
        double f;
    } U[] = { { "mm millimetre millimetres millimeter millimeters", "mm", 1, .001 },
        { "cm centimetre centimetres centimeter centimeters", "cm", 1, .01 },
        { "m metre metres meter meters", "m", 1, 1 },
        { "km kms kilometre kilometres kilometer kilometers", "km", 1, 1000 }, { "inch inches in", "inches", 1, .0254 },
        { "ft feet foot", "feet", 1, .3048 }, { "yd yard yards", "yards", 1, .9144 },
        { "mile miles mi", "miles", 1, 1609.344 }, { "mg milligram milligrams", "mg", 2, 1e-6 },
        { "g gram grams gm", "g", 2, .001 }, { "kg kgs kilo kilos kilogram kilograms", "kg", 2, 1 },
        { "tonne tonnes ton tons", "tonnes", 2, 1000 }, { "quintal quintals", "quintals", 2, 100 },
        { "tola tolas", "tola", 2, .0116638 }, { "lb lbs pound pounds", "pounds", 2, .45359237 },
        { "oz ounce ounces", "ounces", 2, .028349523 }, { "ml millilitre millilitres milliliter", "ml", 3, .001 },
        { "l litre litres liter liters", "litres", 3, 1 }, { "cup cups", "cups", 3, .2365882 },
        { "gallon gallons", "US gallons", 3, 3.785412 }, { "tbsp tablespoon tablespoons", "tablespoons", 3, .01478676 },
        { "tsp teaspoon teaspoons", "teaspoons", 3, .00492892 }, { "b byte bytes", "bytes", 4, 1 },
        { "kb", "KB", 4, 1024 }, { "mb", "MB", 4, 1048576 }, { "gb", "GB", 4, 1073741824. },
        { "tb", "TB", 4, 1099511627776. }, { "kmh km/h kph", "km/h", 5, 1 / 3.6 }, { "mph", "mph", 5, .44704 },
        { "m/s", "m/s", 5, 1 }, { "knots knot", "knots", 5, .514444 }, { "acre acres", "acres", 6, 4046.8564 },
        { "hectare hectares ha", "hectares", 6, 10000 }, { "sqft", "square feet", 6, .09290304 }, { "sqm", "m²", 6, 1 },
        { "s sec second seconds", "seconds", 7, 1 }, { "min minute minutes", "minutes", 7, 60 },
        { "hour hours h", "hours", 7, 3600 }, { "day days", "days", 7, 86400 }, { "week weeks", "weeks", 7, 604800 },
        { "year years", "years", 7, 31557600 }, { "c celsius °c", "°C", 9, 0 }, { "f fahrenheit °f", "°F", 9, 1 },
        { "k kelvin", "K", 9, 2 } };
    if (!any("in to into as convert")) return false;
    double v = 1;
    int a = -1, b = -1;
    for (int i = 0; i < nw && a < 0; i++) {
        int n = number_at(i, &v);
        for (int k = 0; n && k < LEN(U) && a < 0; k++)
            if (i + n < nw && in(W[i + n].t, U[k].w)) a = k;
    }
    int to = find("to into in as");
    if (a < 0 || to < 0) return false;
    for (int i = nw - 1; i > to && b < 0; i--)
        for (int k = 0; k < LEN(U) && b < 0; k++)
            if (in(W[i].t, U[k].w) && U[k].kind == U[a].kind) b = k;
    if (b < 0 || a == b) return false;
    double r;
    if (U[a].kind == 9) {
        double k = !U[a].f ? v + 273.15 : U[a].f == 1 ? (v - 32) / 1.8 + 273.15 : v;
        r = !U[b].f ? k - 273.15 : U[b].f == 1 ? (k - 273.15) * 1.8 + 32 : k;
    } else r = v * U[a].f / U[b].f;
    char o[60];
    snprintf(o, sizeof(o), fabs(r) >= 1000 ? "%.10g" : "%.6g", r);
    return S("%g %s = **%s %s**\n>Copy %s\tcopy:%s\n", v, U[a].name, o, U[b].name, o, o), true;
}

// ---- time, timers, reminders
// --------------------------------------------------------------------------------------------------------------------------
static bool h_when(void) {
    int a, b;
    struct tm d, n = today();
    if (any("time") && !any("timer screen zone real set start save take long remind waste format sync") &&
        (any("what now current tell") || nw < 4 || any("in"))) {
        int i = find("in at");
        if (i >= 0 && i + 1 < nw)
            for (int k = 0; k < nzones; k++)
                if (strcasestr(zones[k].city, rest(i + 1)) || strcasestr(zones[k].country, rest(i + 1))) {
                    time_t t = mktime(&n);
                    struct tm z = zone_time(zones[k].tz, t);
                    return S("In %s it is **%s**, %s.\n>World clock\trun:clock world\n", zones[k].city,
                               clock_str(z.tm_hour * 60 + z.tm_min), day_name(z.tm_wday)),
                           true;
                }
        if (i < 0 || nw < 6)
            return S("It is **%s**, %s.\n>World clock\trun:clock world\n", clock_str(n.tm_hour * 60 + n.tm_min),
                       sfmt("%s, %d %s %d", day_name(n.tm_wday), n.tm_mday, month_name(n.tm_mon), n.tm_year + 1900)),
                   true;
    }
    if (any("days weeks many_days how_long") && any("until till to left before since") && !any("alarm timer")) {
        int i = find("until till to before since");
        bool x = any("christmas"), y = any("new_year");
        bool ok = day_at(&a, &b, &d);
        if (x || y) {
            d = n, d.tm_mon = x ? 11 : 0, d.tm_mday = x ? 25 : 1, d.tm_year += y || (n.tm_mon == 11 && n.tm_mday > 25),
            ok = true;
        }
        if (ok && i >= 0) {
            d.tm_hour = n.tm_hour = 12, d.tm_min = n.tm_min = d.tm_sec = n.tm_sec = 0, d.tm_isdst = n.tm_isdst = -1;
            long k = lrint(difftime(mktime(&d), mktime(&n)) / 86400);
            return S("**%ld day%s** %s %s.\n>Open the calendar\trun:calendar\n", labs(k), labs(k) == 1 ? "" : "s",
                       k < 0 ? "have passed since" : "until",
                       sfmt("%s, %d %s %d", day_name(d.tm_wday), d.tm_mday, month_name(d.tm_mon), d.tm_year + 1900)),
                   true;
        }
    }
    if ((any("date") || any("what_day which_day day_is")) && !any("format change set add meeting")) {
        if (!day_at(&a, &b, &d)) d = n;
        return S("%s is **%s, %d %s %d**.\n>Open the calendar\trun:calendar\n",
                   d.tm_yday == n.tm_yday && d.tm_year == n.tm_year ? "Today" : "That", day_name(d.tm_wday), d.tm_mday,
                   month_name(d.tm_mon), d.tm_year + 1900),
               true;
    }
    return false;
}

static const char *what_about(
    int until) {  // what a reminder is about: the words after "to", "called", "for", without the time
    int i = find("to called named about that label saying");
    static char b[300];
    *b = 0;
    if (i < 0) return b;
    int f, t, m, f2 = nw, t2 = nw;
    struct tm d;
    double s = span(&f, &t);
    int end = nw;
    if (s > 0 && f > i) end = MIN(end, f - (f && in(W[f - 1].t, "in after for")));
    if (clock_at(&f2, &t2, &m) && f2 > i) end = MIN(end, f2 - (f2 && in(W[f2 - 1].t, "at by")));
    if (day_at(&f, &t, &d) && f > i) end = MIN(end, f - (f && in(W[f - 1].t, "on")));
    if (end <= i + 1) {  // "remind me at 5 to call": the words are behind it
        end = nw;
        if (s <= 0) return b;
    }
    (void)until;
    snprintf(b, sizeof(b), "%s", between(i + 1, end));
    return b;
}

static bool h_remind(void) {
    int f = 0, t = 0, m = 0;
    struct tm d, n = today();
    char err[300];
    if (any("tasks task todo to-do to_do list") && any("add put new create") && !how) {
        int a = find("add put create new"), b = find("to on in");
        const char *x = b > a + 1 ? between(a + 1, b) : rest(a + 1);
        char w[400];
        snprintf(w, sizeof(w), "%s", x);
        int colon = strcspn(raw, ":");
        if (raw[colon] && raw[colon + 1] == ' ') snprintf(w, sizeof(w), "%s", raw + colon + 2);
        if (!strncasecmp(w, "a task", 6) || !strncasecmp(w, "task", 4) || !*w) {
            if (b >= 0 && b + 1 < nw && !in(W[b + 1].t, "my the")) snprintf(w, sizeof(w), "%s", rest(b + 1));
            else
                return S("What shall I add? For example: “add buy milk tomorrow to my tasks”.\n>Open the tasks\trun:wellbeing tasks\n"),
                       true;
        }
        if (program("wellbeing", "--task", w, NULL, NULL, err, sizeof(err)))
            S("Added to your tasks: **%s**\n>Open the tasks\trun:wellbeing tasks\n", err);
        else S("!That did not work: %s\n", err);
        return true;
    }
    if (any("tasks todo to_do") && any("what my show list") && !any("add")) {
        char *o = output("wellbeing", "--tasks", NULL, NULL);
        if (o && *o) S("# For today\n%s", o);
        else S("Nothing is left for today.\n");
        free(o);
        return S(">Open the tasks\trun:wellbeing tasks\n?add buy milk to my tasks\n"), true;
    }
    if ((any("calendar agenda appointments events schedule") || (any("plans") && any("my"))) &&
        !any("add create put open new") && any("what show my any next today tomorrow week")) {
        char *o = output("calendar", "--agenda", any("today") ? "1" : any("tomorrow") ? "2" : "14", NULL), *sv;
        int k = 0;
        S("# %s\n", any("today") ? "Today" : any("tomorrow") ? "Today and tomorrow" : "The next two weeks");
        for (char *l = o ? strtok_r(o, "\n", &sv) : NULL; l && k < 12; l = strtok_r(NULL, "\n", &sv))
            k++, S("- %s\n", l);
        if (!k) S("The calendar is empty.\n");
        free(o);
        return S(">Open the calendar\trun:calendar\n"), true;
    }
    if (any("drank drink water") && any("glass ml glasses log drank had bottle") && !how) {
        double v = 250;
        int k = number(&v);
        if (any("glass glasses") || !k) v = (k ? v : 1) * 250;
        if (any("l litre liter litres")) v *= 1000;
        if (any("bottle")) v = 1000;
        if (program("wellbeing", "--drink", sfmt("%d", (int)v), NULL, NULL, err, sizeof(err)))
            return S("Noted: %d ml. That makes **%s**.\n>Open Wellbeing\trun:wellbeing water\n", (int)v, err), true;
    }
    double s = span(&f, &t);
    bool clock = clock_at(&f, &t, &m), day;
    int a, b;
    day = day_at(&a, &b, &d);
    int ahead = day ? lrint((mktime(&d) - ({
        struct tm x = n;
        x.tm_hour = 12, x.tm_min = x.tm_sec = 0;
        mktime(&x);
    })) / 86400.)
                    : 0;
    if (any("timer countdown") && !how && !any("stop cancel remove delete")) {
        if (s <= 0)
            return S("For how long? For example “timer for 10 minutes”.\n>Open the timer\trun:clock timer\n"), true;
        const char *l = what_about(0);
        if (!*l && any("for") && at_("for", 0) != f - 1) l = rest(find("for") + 1);
        if (program("clock", "--timer", sfmt("%.0f", s), *l ? l : NULL, NULL, err, sizeof(err)))
            S("The timer runs: **%s**%s%s.\n>Show it\trun:clock timer\n", span_str(s), *l ? ", " : "", l);
        else S("!%s\n", err);
        return true;
    }
    if (any("timer timers alarm alarms") && any("stop cancel remove delete list show which what") && !clock) {
        if (any("cancel stop remove delete") && any("timer timers") &&
            program("clock", "--remove", "timers", NULL, NULL, err, sizeof(err)))
            return S("The timers are off.\n>Open the clock\trun:clock timer\n"), true;
        char *o = output("clock", "--list", NULL, NULL);
        S("%s>Open the clock\trun:clock alarms\n", o && *o ? o : "There is no alarm and no timer.\n"), free(o);
        return true;
    }
    bool wake = any("wake") || (any("alarm") && any("set at for every new wake"));
    if (wake && !how) {
        if (s > 0 && !clock) {
            if (program("clock", "--timer", sfmt("%.0f", s), "Wake up", NULL, err, sizeof(err)))
                return S("I ring in **%s**.\n>Show it\trun:clock timer\n", span_str(s)), true;
        }
        if (!clock)
            return S("At what time? For example “wake me at 7” or “alarm at 6:30 every day”.\n>Open the alarms\trun:clock alarms\n"),
                   true;
        const char *days = any("every_day daily everyday") ? "daily"
            : any("weekdays weekday")                      ? "mon-fri"
            : any("weekend weekends")                      ? "weekend"
                                                           : NULL;
        if (!days && ahead > 1)
            S("The clock rings at the next %s; for a date further away the calendar is better.\n", clock_str(m));
        const char *l = what_about(0);
        char tm_[10], lab[300];
        snprintf(tm_, sizeof(tm_), "%02d:%02d", m / 60, m % 60), snprintf(lab, sizeof(lab), "%s", *l ? l : "Wake up");
        if (program("clock", "--alarm", tm_, days ? days : lab, days ? lab : NULL, err, sizeof(err)))
            S("The alarm is set for **%s**%s.\n>Show the alarms\trun:clock alarms\n", clock_str(m),
                !days                          ? m <= n.tm_hour * 60 + n.tm_min ? " tomorrow"
                                                 : ahead == 1                   ? ""
                                                                                : " today"
                    : !strcmp(days, "daily")   ? ", every day"
                    : !strcmp(days, "weekend") ? ", at the weekend"
                                               : ", from Monday to Friday");
        else S("!%s\n", err);
        if (!days && ahead == 1 && m > n.tm_hour * 60 + n.tm_min)
            S("!It rings today already, because %s has not passed yet. Say it again after that time, or use the calendar for tomorrow.\n>Put it into the calendar\task:meeting %s tomorrow at %02d:%02d\n",
                clock_str(m), lab, m / 60, m % 60);
        return true;
    }
    bool meet = any("meeting appointment event birthday exam interview flight party call dentist doctor") &&
        (clock || day) && !any("remind");
    if ((any("remind reminder") || meet) && !how) {
        char l[300];
        snprintf(l, sizeof(l), "%s", what_about(0));
        if (meet && !*l) {
            int e = nw;
            if (day) e = MIN(e, a - (a && in(W[a - 1].t, "on")));
            if (clock) e = MIN(e, f - (f && in(W[f - 1].t, "at")));
            int g = 0;
            while (g < e && in(W[g].t, "add create new put i have a an the my schedule")) g++;
            snprintf(l, sizeof(l), "%s", between(g, e));
        }
        if (!*l && any("remind")) {  // "remind me at 5 about …" has no words for it
            int g = find("me") + 1, e = MIN(clock ? f : nw, day ? a : nw);
            if (e > g + 1) snprintf(l, sizeof(l), "%s", between(g, e - (e && in(W[e - 1].t, "at on in"))));
        }
        if (!*l) snprintf(l, sizeof(l), "Reminder");
        *l = toupper((u8)*l);
        if (s > 0 && !clock && !day) {
            if (s < 86400 && program("clock", "--timer", sfmt("%.0f", s), l, NULL, err, sizeof(err)))
                return S("I remind you in **%s**: %s\n>Show it\trun:clock timer\n", span_str(s), l), true;
            time_t at = mktime(&n) + s;
            localtime_r(&at, &d), day = true, clock = true, m = d.tm_hour * 60 + d.tm_min;
        }
        if (!clock && !day)
            return S("When? For example “remind me to call Asha at 5 pm”, “… in 20 minutes” or “… on friday at 9”.\n"),
                   true;
        if (clock && !day && m <= n.tm_hour * 60 + n.tm_min) d = n, d.tm_mday++, d.tm_isdst = -1, mktime(&d);
        char at[40];
        if (clock)
            snprintf(
                at, sizeof(at), "%04d-%02d-%02d %02d:%02d", d.tm_year + 1900, d.tm_mon + 1, d.tm_mday, m / 60, m % 60);
        else snprintf(at, sizeof(at), "%04d-%02d-%02d", d.tm_year + 1900, d.tm_mon + 1, d.tm_mday);
        if (program("calendar", "--add", at, l, meet && clock ? "10" : "0", err, sizeof(err)))
            S("It is in your calendar: **%s**, %s%s%s.\n%s>Open the calendar\trun:calendar\n", l, day_str(&d),
                clock ? " at " : "", clock ? clock_str(m) : "",
                !clock     ? ""
                    : meet ? "You get a message 10 minutes before.\n"
                           : "You get a message at that time, when the computer is on.\n");
        else S("!%s\n", err);
        return true;
    }
    if (any("note") && any("write take make down new add") && !how) {
        int i = find("note");
        const char *x = i + 1 < nw ? rest(i + 1) : "";
        for (const char *k = "that to: :"; *x == ':' || *x == ' ';) x++, (void)k;
        if (!*x) return S("What shall I write down?\n>Open Notes\trun:notes\n"), true;
        char p[PATH_MAX], dir[PATH_MAX];
        snprintf(dir, sizeof(dir), "%s/Documents/Notes", home_dir()), mkdirs(dir);
        snprintf(p, sizeof(p), "%s/From the assistant.txt", dir);
        size_t z = 0;
        char *old = read_file(p, &z), *all = malloc(z + strlen(x) + 60);
        int k = sprintf(all, "%s%s\n", z ? old : "From the assistant\n\n", x);
        if (write_file(p, all, k)) S("!The note could not be saved: %s\n", strerror(errno));
        else S("Written down in “From the assistant”.\n>Open Notes\trun:notes\n");
        free(old), free(all);
        return true;
    }
    return false;
}

// ---- settings
// ---------------------------------------------------------------------------------------------------------------------------------------------
static int on_off(void) {  // 1, 0, or -1: not said
    if (any("off disable deactivate stop hide without remove no")) return 0;
    if (any("on enable activate start show with use")) return 1;
    return -1;
}

static bool explain_page(const char *what, const char *page, const char *todo) {
    S("%s is in Settings, on the page “%s”.\n>Open this page\trun:settings %s\n", what, page, page);
    if (todo) S(">Do it for me\task:%s\n", todo);
    return true;
}

static bool h_toggles(void) {
    static const struct {
        const char *w, *name, *page;
        int *v, inv;
        const char *say;
    } G[] = { { "do_not_disturb dnd notifications", "Do not disturb", "apps", &P.dnd, 0, "turn on do not disturb" },
        { "night_light blue_light nightlight", "Night light", "display", &P.night, 0, "turn on night light" },
        { "24_hour 24_hours 24_hour_clock", "The 24-hour clock", "time", &P.clock24, 0, "turn on the 24 hour clock" },
        { "hidden_files hidden_file", "Showing hidden files", "", &P.show_hidden, 0, "show hidden files" },
        { "desktop_icons", "Icons on the desktop", "", &P.desktop_icons, 0, "show desktop icons" },
        { "tap_to_click tapping", "Tapping to click", "input", &P.touch_tap, 0, "turn on tap to click" },
        { "natural_scrolling natural_scroll", "Natural scrolling", "input", &P.natural_scroll, 0,
            "turn on natural scrolling" },
        { "left_handed left_hand", "The mouse for the left hand", "input", &P.left_handed, 0,
            "turn on left handed mouse" },
        { "system_sounds click_sounds ui_sounds", "The sounds of the system", "sound", &P.ui_sounds, 0,
            "turn off system sounds" },
        { "animations animation effects", "Animations", "look", &P.anim, 0, "turn off animations" },
        { "transparency blur glass transparent", "Transparent glass", "look", &P.glass, 0, "turn off transparency" },
        { "hide_panel hide_the_panel hide_taskbar hide_the_taskbar auto_hide autohide", "Hiding the panel", "panel",
            &P.panel_hide, 2, "hide the panel" },
        { "battery_percentage battery_percent", "The battery in percent", "panel", &P.battery_text, 0,
            "show battery percentage" },
        { "tracker_blocking tracker_protection block_trackers", "Blocking trackers", "security", &P.tracker_block, 0,
            "turn on tracker blocking" },
        { "hot_corner", "The hot corner", "panel", &P.hot_corner, 0, "turn off hot corner" },
        { "seconds", "Seconds on the clock", "time", &P.clock_sec, 0, "show seconds" } };
    int v = on_off();
    if (any("dark light bright black white") &&
        (any("mode theme") || (nw <= 3 && any("dark") && !any("wallpaper map"))) && !any("night_light high_contrast")) {
        bool dark = any("dark black");
        if (v == 0) dark = !dark;
        if (how) return explain_page("Dark and light", "themes", dark ? "turn on dark mode" : "turn on light mode");
        set_begin(), set_dark(dark), theme_update();
        return set_end(dark ? "Dark mode is on." : "Light mode is on."), true;
    }
    for (int i = 0; i < LEN(G); i++) {
        if (!any(G[i].w) || any("timer alarm minutes convert")) continue;
        bool notes = G[i].v == &P.dnd && !any("do_not_disturb dnd");
        int x = v < 0 ? !*G[i].v : v;
        if (G[i].inv == 2) x = !any("show off stop disable");
        else if (notes) x = v < 0 ? 1 : !v;
        if (how || (nw > 7 && v < 0))
            return *G[i].page ? explain_page(G[i].name, G[i].page, G[i].say)
                              : (S("Say “%s”, and I do it.\n>Do it for me\task:%s\n", G[i].say, G[i].say), true);
        set_begin(), *G[i].v = x;
        return set_end(sfmt("%s: **%s**.", G[i].name, x ? "on" : "off")), true;
    }
    return false;
}

static int direction(void) {
    if (any("up increase more louder brighter bigger larger higher raise")) return 1;
    if (any("down decrease less quieter dimmer darker smaller lower reduce softer")) return -1;
    return 0;
}

static bool h_levels(void) {
    double v = 0;
    bool num = number(&v), max = any("max maximum full highest"), min = any("min minimum lowest");
    int d = direction();
    bool vol = any("volume louder quieter mute unmute") ||
        (any("sound") && (d || any("off on")) && !any("system_sounds record recorder not no"));
    if (vol && !any("mixer record")) {
        if (how)
            return S("Turn the wheel over the loudspeaker in the panel, or use the volume keys. Settings, Sound has more.\n>Open Sound\trun:settings sound\n"),
                   true;
        struct vx_master m;
        if (!audio_get(&m))
            return S("!This computer has no sound device that VectraOS can use.\n>What can I do?\task:no sound\n"),
                   true;
        bool off = any("mute off") && !any("unmute");
        if (off) m.muted = 1;
        else if (any("unmute on")) m.muted = 0;
        else
            m.muted = 0,
            m.volume = CLAMP(max ? 100
                    : min        ? 10
                    : num        ? (int)v * (any("by") ? d : 1) + (any("by") ? (int)m.volume : 0)
                                 : (int)m.volume + d * 15,
                0, 100);
        audio_set(&m);
        S(m.muted ? "The sound is off.\n>Sound on\task:unmute\n" : "=volume\tVolume\t%u%%\t%.2f\n?louder\n?quieter\n",
            m.volume, m.volume / 100.);
        return true;
    }
    if (any("brightness brighter dimmer dim") || (any("screen display") && any("darker bright") && !any("theme"))) {
        if (how) return explain_page("Brightness", "display", NULL);
        if (!num && !d && !max && !min)
            return S("=sun\tBrightness\t%d%%\t%.2f\n?brighter\n?brightness 60\n", P.bright, P.bright / 100.), true;
        set_begin(), P.bright = CLAMP(max ? 100 : min ? 20 : num ? (int)v : P.bright + d * 15, 20, 100);
        set_end(sfmt("=sun\tBrightness\t%d%%\t%.2f", P.bright, P.bright / 100.));
        return true;
    }
    if (any("text font letters writing fonts") && (d || num) && !any("word document writer file")) {
        if (how) return explain_page("The size of the text", "look", d < 0 ? "smaller text" : "bigger text");
        set_begin(), P.font_size = clampf(num && v > 7 && v < 30 ? v : P.font_size + d, 10, 20), theme_update();
        return set_end(sfmt("The text has size **%g** now.", P.font_size)), true;
    }
    if (any("everything zoom scale scaling") && (d || num) && !any("map")) {
        static const float Z[] = { 1, 1.25f, 1.5f, 1.75f, 2, 2.5f, 3 };
        if (how)
            return explain_page(
                "The size of everything", "display", d < 0 ? "everything smaller" : "everything bigger");
        float c = P.scale > 0 ? P.scale : 1;
        int k = 0;
        while (k < LEN(Z) - 1 && Z[k] < c - .01f) k++;
        set_begin(),
            P.scale = num && v >= 100 ? clampf(v / 100, 1, 3)
            : num && v <= 3           ? clampf(v, 1, 3)
                                      : Z[CLAMP(k + d, 0, LEN(Z) - 1)];
        return set_end(sfmt("Everything is shown at **%.0f%%**.", P.scale * 100)), true;
    }
    if (any("pointer cursor mouse") && any("bigger larger smaller size") && !any("not")) {
        if (how) return explain_page("The size of the pointer", "icons", "bigger pointer");
        set_begin(), P.cursor_size = CLAMP(num ? (int)v : P.cursor_size + (d ? d : 1) * 8, 16, 64);
        return set_end(sfmt("The pointer is **%d** points high.", P.cursor_size)), true;
    }
    if (any("lock_the_screen_after lock_after lock_screen_after auto_lock") || (any("lock") && any("after") && num)) {
        if (how || !num) return explain_page("When the screen locks", "display", NULL);
        set_begin(), P.lock_min = CLAMP((int)v, 0, 120);
        return set_end(P.lock_min
                       ? sfmt("The screen locks after **%d minutes** without a key or the mouse.", P.lock_min)
                       : "The screen does not lock by itself."),
               true;
    }
    return false;
}

static int best_name(int n, const char *(*name)(int), int from) {  // which name stands in the question
    int best = -1, len = 0;
    char q[700];
    snprintf(q, sizeof(q), " %s ", rest(from));
    for (char *p = q; *p; p++) *p = tolower((u8)*p);
    for (int i = 0; i < n; i++) {
        char w[100];
        snprintf(w, sizeof(w), " %s ", name(i));
        for (char *p = w; *p; p++) *p = tolower((u8)*p);
        if (strstr(q, w) && (int)strlen(w) > len) best = i, len = strlen(w);
    }
    return best;
}
static const char *theme_name(int i) { return global_themes[i].name; }
static const char *colour_name(int i) {
    return (const char *[]){ "blue", "violet", "purple", "green", "red", "orange", "pink", "teal", "yellow", "grey",
        "gray", "cyan" }[i];
}

static bool h_look(void) {
    static const char *const HEX[] = { "4C8DF6", "7C5CFF", "8E5BF0", "2FA36B", "E5484D", "F2762E", "D6409F", "12A594",
        "E0A800", "7A8699", "7A8699", "0FA3C7" };
    if (any("wallpaper background wallpapers") && !any("document cell slide picture image remove studio writer")) {
        int k = best_name(nwallpapers, wallpaper_title, 0);
        if (k < 0 && (any("next random another different surprise new") || (any("change") && nw < 5 && !how)))
            k = rand() % nwallpapers;
        if (how || k < 0) {
            explain_page("The wallpaper", "wallpaper", NULL),
                S("Right-click on the desktop goes there too, and every picture in Files or the Image Viewer can become the wallpaper.\n");
            for (int i = 0; i < 4; i++)
                S("?change the wallpaper to %s\n", wallpaper_title((rand() / 7 + i * 3) % nwallpapers));
            return true;
        }
        set_begin(), snprintf(P.wallpaper, sizeof(P.wallpaper), "%s", wallpaper_name(k)),
            set_end(sfmt("The wallpaper is **%s** now.", wallpaper_title(k)));
        return S("?another wallpaper\n"), true;
    }
    if (any("theme themes") && !any("sound terminal icon")) {
        int k = best_name(nglobal_themes, theme_name, 0);
        if (k >= 0 && !how) {
            set_begin(), apply_global_theme(&global_themes[k]), theme_update(),
                set_end(sfmt("The theme **%s**: %s.", global_themes[k].name, global_themes[k].about));
            return true;
        }
        S("A theme changes colours, wallpaper, windows, icons and sounds at once. There are %d:\n", nglobal_themes);
        for (int i = 0; i < nglobal_themes; i++) S("- **%s**: %s\n", global_themes[i].name, global_themes[i].about);
        return S(">Look at them\trun:settings themes\n?theme Nordic\n?theme Sakura\n"), true;
    }
    if (any("accent colour color colours colors") && !any("cell document text_color picture")) {
        int k = best_name(12, colour_name, 0);
        if (k < 0 || how) return explain_page("The colour of buttons and marks", "look", "accent colour blue");
        set_begin(), snprintf(P.accent, sizeof(P.accent), "%s", HEX[k]), theme_update();
        return set_end(sfmt("The colour is **%s** now.", colour_name(k))), true;
    }
    return false;
}

// ---- opening
// -------------------------------------------------------------------------------------------------------------------------------------------------
static const char *app_of(const char *name) {  // what people call an app -> the command
    static const char *const A[][2] = {
        { "word|ms word|microsoft word|document editor|word processor|writer|docs|letter", "writer" },
        { "excel|ms excel|microsoft excel|spreadsheet|spreadsheets|sheet|sheets", "sheets" },
        { "powerpoint|power point|ms powerpoint|presentation|presentations|slides|slide show", "slides" },
        { "office|ms office|libreoffice", "office" },
        { "chrome|firefox|edge|safari|browser|web browser|internet|internet explorer|web|google chrome|brave|opera|veil",
            "browser" },
        { "cmd|command prompt|powershell|console|command line|terminal|shell|bash", "terminal" },
        { "task manager|process manager|activity monitor|system monitor|monitor", "monitor" },
        { "control panel|settings|preferences|options|system settings", "settings" },
        { "file explorer|explorer|file manager|files|finder|my computer|this pc|my files|home folder", "files" },
        { "vs code|vscode|code editor|code|ide|forge|editor|programming", "editor" },
        { "text editor|notepad|wordpad|gedit", "notepad" }, { "notes|sticky notes|keep", "notes" },
        { "photoshop|gimp|image editor|photo editor|image studio|canva|picture editor", "imgstudio" },
        { "premiere|premiere pro|imovie|capcut|video editor|video studio|movie maker|filmora", "vidstudio" },
        { "vlc|media player|video player|videos|movie player|movies|video", "video" },
        { "spotify|music|music player|songs|itunes", "music" },
        { "photos|gallery|image viewer|pictures|images", "images" }, { "paint|ms paint|drawing|draw", "paint" },
        { "calc|calculator", "calculator" }, { "clock|alarm|alarms|timer|stopwatch|world clock", "clock" },
        { "calendar|google calendar", "calendar" }, { "camera|webcam", "camera" },
        { "voice recorder|sound recorder|audio recorder|dictaphone", "soundrec" },
        { "screen recorder|obs|recorder", "recorder" }, { "snipping tool|screenshot|screenshot tool", "screenshot" },
        { "google maps|maps|map|google earth", "maps" }, { "dictionary|oxford|thesaurus", "dictionary" },
        { "password manager|passwords|keepass|bitwarden|vault", "passwords" },
        { "mysql|mysql workbench|sql|database|db studio|sqlite|dbeaver|databases", "dbstudio" },
        { "antivirus|defender|quick heal|quickheal|windows defender|virus scanner", "antivirus" },
        { "ccleaner|cleaner|disk cleanup", "cleaner" },
        { "pdf viewer|pdf reader|acrobat|adobe reader|pdf|pdf editor|documents app|document viewer|vectra documents",
            "viewer" },
        { "converter|file converter|convertor", "converter" },
        { "winrar|7zip|7-zip|zip|archives|archive manager|winzip", "archiver" },
        { "games|game studio|steam|arcade", "gamestudio" },
        { "wellbeing|journal|diary|planner|habits|habit tracker|water tracker", "wellbeing" },
        { "ambience|blanket|white noise|rain sounds|noise", "ambience" }, { "help|manual", "help" },
        { "guide|system guide|commands|man pages", "guide" },
        { "disk manager|disks|disk management|partition manager|rufus", "disks" },
        { "installer|setup|install vectraos", "installer" },
        { "languages|programming languages|compilers", "languages" }, { "welcome|first steps", "welcome" },
        { "minesweeper|mines", "mines" }, { "2048", "g2048" }, { "snake|snake game", "snake" }
    };
    char w[100];
    snprintf(w, sizeof(w), "%s", name);
    for (char *p = w; *p; p++) *p = tolower((u8)*p);
    char *b = w;
    for (bool more = true; more;) {
        more = false;
        static const char *const PRE[] = { "the ", "my ", "a ", "an ", "vectra os ", "vectra office ", "vectra ",
            "app ", "new " };
        for (int i = 0; i < LEN(PRE); i++)
            if (!strncmp(b, PRE[i], strlen(PRE[i])) && b[strlen(PRE[i])]) b += strlen(PRE[i]), more = true;
    }
    size_t n = strlen(b);
    static const char *const POST[] = { " app", " application", " program", " window", " now" };
    for (int i = 0; i < LEN(POST); i++)
        if (n > strlen(POST[i]) && !strcmp(b + n - strlen(POST[i]), POST[i])) b[n -= strlen(POST[i])] = 0;
    for (int i = 0; i < LEN(A); i++) {
        char q[400], *p = q, *s;
        snprintf(q, sizeof(q), "%s", A[i][0]);
        while ((s = strsep(&p, "|")))
            if (!strcmp(s, b)) return A[i][1];
    }
    for (int i = 0; i < napps; i++)
        if (!strcasecmp(apps[i].name, b) || !strcmp(apps[i].id, b) ||
            (!strncasecmp(apps[i].name, "vectra ", 7) && !strcasecmp(apps[i].name + 7, b)))
            return apps[i].id;
    if (n > 4)
        for (int i = 0; i < LEN(A); i++) {
            char q[400], *p = q, *s;
            snprintf(q, sizeof(q), "%s", A[i][0]);
            while ((s = strsep(&p, "|")))
                if (strlen(s) > 4 && edits(s, b) <= 1 + (n > 8)) return A[i][1];
        }
    return NULL;
}

struct got {
    char *path;
    off_t size;
    time_t t;
    int score;
};
struct hunt {
    char words[8][40];
    int nwords, n, seen;
    struct got v[400];
    double all;
    bool big;
};

static int by_size(const void *a, const void *b) {
    const struct got *x = a, *y = b;
    return x->size > y->size ? -1 : x->size < y->size;
}
static int by_fit(const void *a, const void *b) {
    const struct got *x = a, *y = b;
    return x->score != y->score ? y->score - x->score : x->t > y->t ? -1 : x->t < y->t;
}

static void walk(const char *dir, struct hunt *h, int deep) {
    DIR *d = deep < 9 && h->seen < 60000 ? opendir(dir) : NULL;
    for (struct dirent *e; d && (e = readdir(d)) && h->seen < 60000;) {
        if (*e->d_name == '.' && !h->big) continue;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char p[PATH_MAX];
        struct stat s;
        if (snprintf(p, sizeof(p), "%s/%s", dir, e->d_name) >= (int)sizeof(p) || lstat(p, &s)) continue;
        h->seen++;
        if (S_ISDIR(s.st_mode)) walk(p, h, deep + 1);
        else if (S_ISREG(s.st_mode)) h->all += s.st_blocks * 512.;
        int score = 0;
        for (int i = 0; i < h->nwords; i++) {
            const char *m = strcasestr(e->d_name, h->words[i]);
            if (!m) {
                score = 0;
                break;
            }
            score += 10 + 5 * (m == e->d_name) + 5 * !strcasecmp(e->d_name, h->words[i]);
        }
        if (h->nwords ? !score : !S_ISREG(s.st_mode)) continue;
        if (h->n == LEN(h->v)) {
            qsort(h->v, h->n, sizeof(*h->v), h->nwords ? by_fit : by_size);
            while (h->n > 200) free(h->v[--h->n].path);
        }
        h->v[h->n++] =
            (struct got){ strdup(p), S_ISREG(s.st_mode) ? s.st_size : 0, s.st_mtime, score + 3 * S_ISREG(s.st_mode) };
    }
    if (d) closedir(d);
}

static void hunt_free(struct hunt *h) {
    for (int i = 0; i < h->n; i++) free(h->v[i].path);
    free(h);
}

static struct hunt *hunt(const char *words, const char *dir) {
    struct hunt *h = calloc(1, sizeof(*h));
    char b[300], *p = b, *s;
    snprintf(b, sizeof(b), "%s", words);
    while ((s = strsep(&p, " ")) && h->nwords < 8)
        if (*s &&
            !in(s,
                "my the a an file files document documents called named folder with of for all named: photo picture"))
            snprintf(h->words[h->nwords++], 40, "%s", s);
    walk(dir, h, 0);
    qsort(h->v, h->n, sizeof(*h->v), h->nwords ? by_fit : by_size);
    return h;
}

static const char *folder_of(const char *name) {  // "downloads" -> /home/x/Downloads
    static const char *const F[][2] = { { "downloads", "Downloads" }, { "download", "Downloads" },
        { "documents", "Documents" }, { "pictures", "Pictures" }, { "photos", "Pictures" }, { "music", "Music" },
        { "videos", "Videos" }, { "desktop", "Desktop" }, { "home", "" }, { "trash", ".local/share/Trash/files" },
        { "notes", "Documents/Notes" } };
    for (int i = 0; i < LEN(F); i++)
        if (!strcasecmp(name, F[i][0])) return sfmt("%s%s%s", home_dir(), *F[i][1] ? "/" : "", F[i][1]);
    return NULL;
}

static bool h_play(void) {
    if (how) return false;
    int i = find("play start listen");
    if (any("rain wind thunder waves ocean forest birds fireplace fire cafe train noise ambience ambient") &&
        (i >= 0 || any("sound sounds"))) {
        static const char *const K[] = { "rain", "wind", "thunder", "waves", "forest", "birds", "fire", "cafe", "train",
            "noise" };
        for (int k = 0; k < LEN(K); k++)
            if (any(K[k]) || (k == 3 && any("ocean")) || (k == 6 && any("fireplace")))
                return run(sfmt("ambience --play %s", K[k])),
                       S("Playing: **%s**.\n>Stop\trun:ambience --stop\n>Mix more sounds\trun:ambience\n", K[k]), true;
        return run("ambience --play"), S("Playing.\n>Stop\trun:ambience --stop\n>Mix more sounds\trun:ambience\n"),
               true;
    }
    if (any("stop pause") && any("sounds music playing sound song"))
        return run("ambience --stop"),
               S("The background sounds are off. Music and videos have their buttons in the panel, and the keys for music work too.\n"),
               true;
    if (i >= 0 && i + 1 < nw) {
        const char *w = rest(i + 1), *g = NULL;
        static const char *const GM[][2] = { { "chess", "chess" }, { "sudoku", "sudoku" }, { "tetris", "blocks" },
            { "blocks", "blocks" }, { "solitaire", "solitaire" }, { "snake", "" }, { "2048", "" },
            { "minesweeper", "" }, { "mines", "" }, { "pong", "pong" }, { "a_game", "" }, { "game", "" },
            { "games", "" }, { "something", "" } };
        for (int k = 0; k < LEN(GM); k++)
            if (any(GM[k][0])) g = GM[k][1];
        if (g) {
            const char *a = any("snake") ? "snake" : any("2048") ? "g2048" : any("mines minesweeper") ? "mines" : NULL;
            const char *c = a ? a : *g ? sfmt("gamestudio %s", g) : "gamestudio";
            return run(c), S("Have fun!\n>All games\trun:gamestudio\n"), true;
        }
        if (any("music songs song"))
            return run("music"), S("The music player is open. It finds what lies in your folder Music.\n"), true;
        struct hunt *h = hunt(w, home_dir());
        bool ok = false;
        for (int k = 0; k < h->n && !ok; k++)
            if (ext_in(h->v[k].path, "mp3 flac wav m4a ogg opus aac wma mp4 mkv webm avi mov mpg"))
                open_file(h->v[k].path), S("Playing **%s**.\n@%s\n", base_name(h->v[k].path), h->v[k].path), ok = true;
        hunt_free(h);
        if (!ok)
            S("I found no song or film with “%s” in its name in your folders.\n>Open the music player\trun:music\n>Search on the web\topen:https://duckduckgo.com/?q=%s\n",
                w, w);
        return true;
    }
    return false;
}

static bool h_maps(void) {
    int f = find("from"), t = -1;
    if (any("route way directions navigate drive distance") && any("to") && !any("file folder")) {
        for (int i = MAX(f, 0) + 1; i < nw; i++)
            if (!strcmp(W[i].t, "to")) t = i;
        const char *by = any("walk walking foot") ? "foot" : any("bicycle bike cycling") ? "bicycle" : "car";
        if (t > 0 && t + 1 < nw) {
            int e = nw;
            for (int i = t + 1; i < nw; i++)
                if (!strcmp(W[i].t, "by") || (!strcmp(W[i].t, "on") && i + 1 < nw && !strcmp(W[i + 1].t, "foot")))
                    e = i;
            char a[200], b[200];
            snprintf(b, sizeof(b), "%s", between(t + 1, e));
            snprintf(a, sizeof(a), "%s", f >= 0 && f + 1 < t ? between(f + 1, t) : any("between") ? "" : "");
            if (*a)
                run(sfmt("maps --from %s --to %s --by %s", shell_quote(a), shell_quote(b), by)),
                    S("Vectra Maps looks for the way from **%s** to **%s**.\n", a, b);
            else
                run(sfmt("maps %s", shell_quote(b))),
                    S("Here is **%s**. Tell me where you start (“route from … to %s”), or press “Route to it”.\n", b,
                        b);
            return true;
        }
    }
    int m = find("on_the_map on_map on_a_map in_maps");
    int s = find("show find where is locate");
    if (m > 0 && s >= 0) {
        while (s < m && in(W[s].t, "show find where is locate me")) s++;
        char w[200];
        snprintf(w, sizeof(w), "%s", between(s, m));
        return *w ? (run(sfmt("maps %s", shell_quote(w))), S("Vectra Maps shows **%s**.\n", w), true) : false;
    }
    if (any("nearby near_me nearest") &&
        any("restaurant restaurants hospital hospitals atm cafe hotel hotels fuel petrol pharmacy station park shop shops"))
        return S("Computers have no satellite receiver, so I do not know where you are. In Vectra Maps look for your town, then press one of the buttons on the left: restaurants, hospitals, fuel, cash machines …\n>Open Maps\trun:maps\n"),
               true;
    return false;
}

static bool h_open(void) {
    int i = find("open launch start run show go_to goto");
    bool last = nw > 1 && !strcmp(W[nw - 1].t, "open");  // "browser kholo"
    if ((i != 0 && !last) || how || nw < 2) return false;
    char w[400];
    snprintf(w, sizeof(w), "%s", last && i ? between(0, nw - 1) : rest(1 + (at_("go_to", 0) == 0)));
    const char *b = w;
    if (!strncasecmp(b, "the ", 4)) b += 4;
    if (!strncasecmp(b, "my ", 3)) b += 3;
    const char *a = app_of(b);
    static const char *const PG[][2] = { { "wifi wi-fi network ethernet", "network" },
        { "display screen resolution night_light", "display" }, { "sound volume audio", "sound" },
        { "keyboard touchpad mouse layout", "input" }, { "date time_zone timezone", "time" },
        { "users accounts", "users" }, { "privacy security firewall", "security" }, { "storage disk_space", "storage" },
        { "themes theme", "themes" }, { "wallpaper background", "wallpaper" }, { "panel dock taskbar", "panel" },
        { "widgets", "widgets" }, { "about", "about" }, { "notifications autostart startup", "apps" },
        { "icons pointer", "icons" }, { "splash", "splash" }, { "colours colors style", "look" } };
    if (any("settings page setting") || !a)
        for (int k = 0; k < LEN(PG); k++)
            if (any(PG[k][0]) && nw < 6)
                return run(sfmt("settings %s", PG[k][1])), S("The page “%s” of the settings is open.\n", PG[k][1]),
                       true;
    char f[200];
    snprintf(f, sizeof(f), "%s", b);
    size_t n = strlen(f);
    if (n > 7 && !strcasecmp(f + n - 7, " folder")) f[n - 7] = 0;
    const char *d = folder_of(f);
    if (d && !(a && strcasestr(b, "app")) &&
        (!a || any("folder") ||
            in(f, "downloads documents desktop pictures videos Downloads Documents Desktop Pictures Videos")))
        return run(sfmt("files %s", shell_quote(d))), S("Here is **%s**.\n", short_path(d)), true;
    if (a) {
        const struct app *x = app_find(a);
        return run(a), S("**%s** is open%s%s.\n", x ? x->name : a, x && *x->about ? ": " : "", x ? x->about : ""), true;
    }
    if (*b == '/' || *b == '~') {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s%s", *b == '~' ? home_dir() : "", b + (*b == '~'));
        if (access(p, F_OK)) return S("There is no %s.\n", b), true;
        return open_file(p), S("@%s\n", p), true;
    }
    const char *dot = strrchr(b, '.');
    if (dot && !strchr(b, ' ') && dot[1] &&
        (strstr(b, "://") || in(dot + 1, "com org net in io dev edu gov co uk de fr info app ai me tv us")))
        return open_file(strstr(b, "://") ? b : sfmt("https://%s", b)), S("Veil opens **%s**.\n", b), true;
    struct hunt *h = hunt(b, home_dir());
    if (h->n == 1 || (h->n > 1 && h->v[0].score > h->v[1].score + 4))
        open_file(h->v[0].path), S("Opened:\n@%s\n", h->v[0].path);
    else if (h->n) {
        S("%d files fit. Which one?\n", h->n);
        for (int k = 0; k < h->n && k < 7; k++) S("@%s\n", h->v[k].path);
    } else if (looks_like_command(raw) || looks_like_command(b)) {
        S("This is a command for the terminal.\n`%s\n>Type it into a terminal\ttype:%s\n", b, b);
    } else
        S("I know no app, folder or file called “%s”.\n>All apps\trun:help start\n>Search on the web\topen:https://duckduckgo.com/?q=%s\n",
            b, b);
    hunt_free(h);
    return true;
}

static bool h_files(void) {
    if (any("largest biggest big_files large_files") && any("file files largest biggest")) {
        struct hunt *h = hunt("", home_dir());
        double top = h->n ? h->v[0].size : 1;
        S("# The largest of %d files\n", h->seen);
        for (int i = 0; i < h->n && i < 8 && h->v[i].size > 0; i++)
            S("=file\t%s\t%s\t%.3f\n@%s\n", base_name(h->v[i].path), size_str(h->v[i].size), h->v[i].size / MAX(top, 1),
                h->v[i].path);
        if (!h->n) S("There are no files in your folders yet.\n");
        hunt_free(h);
        return S(">Free space with Vectra Cleaner\trun:cleaner\n"), true;
    }
    if (any("trash bin recycle_bin") && any("empty clear delete")) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/.local/share/Trash/files", home_dir());
        struct hunt *h = calloc(1, sizeof(*h));
        h->big = true, walk(p, h, 0);
        if (!h->seen) S("The trash is empty already.\n");
        else
            S("In the trash are %d files and folders, %s. They cannot come back afterwards.\n>Empty the trash\ttrash:\n>Look into it first\trun:files %s\n",
                h->seen, size_str(h->all), p);
        hunt_free(h);
        return true;
    }
    if (any("last recent latest newest") && any("download downloads downloaded file files")) {
        struct hunt *h = calloc(1, sizeof(*h));
        const char *d = any("download downloads downloaded") ? folder_of("downloads") : home_dir();
        walk(d, h, 0);
        for (int i = 0; i < h->n; i++) h->v[i].score = 0;
        qsort(h->v, h->n, sizeof(*h->v), by_fit);
        S(h->n ? "# The newest files\n" : "There is nothing in %s.\n", short_path(d));
        for (int i = 0; i < h->n && i < 6; i++) S("@%s\n", h->v[i].path);
        hunt_free(h);
        return true;
    }
    if (any("how_much_space how_big size_of") && !how + 1) {
        for (int i = 0; i < nw; i++) {
            const char *d = folder_of(W[i].t);
            if (!d) continue;
            struct hunt *h = calloc(1, sizeof(*h));
            h->big = true, walk(d, h, 0);
            S("**%s** holds %d files and folders, **%s**.\n>Open it\trun:files %s\n?find my largest files\n",
                short_path(d), h->seen, size_str(h->all), d);
            hunt_free(h);
            return true;
        }
    }
    int i = find("find search locate where_is where_are look_for search_for");
    if (i >= 0 && i < 2 && nw > i + 1 &&
        !any("setting settings option menu button map web internet online google command replace app")) {
        int k = i + 1;
        while (k < nw && in(W[k].t, "is are for my the a an file files called named document folder all")) k++;
        if (k >= nw) return false;
        char w[300];
        snprintf(w, sizeof(w), "%s", rest(k));
        struct hunt *h = hunt(w, home_dir());
        bool ok = h->n > 0;
        if (ok) {
            S(h->n == 1 ? "Here it is:\n" : "%d files and folders fit:\n", h->n);
            for (int j = 0; j < h->n && j < 8; j++) S("@%s\n", h->v[j].path);
            S("?open %s\n", base_name(h->v[0].path));
        } else if (!how)
            S("Nothing in your folders has “%s” in its name.\n>Search inside the files\ttype:grep -ril %s ~\n>Search on the web\topen:https://duckduckgo.com/?q=%s\n",
                w, shell_quote(w), w),
                ok = true;
        hunt_free(h);
        return ok;
    }
    return false;
}

static bool h_convert(void) {
    int i = find("convert turn export change save"), t = -1;
    if (i < 0) return false;
    for (int k = i + 1; k < nw; k++)
        if (in(W[k].t, "to into as")) t = k;
    if (t < 0 || t + 1 >= nw) return false;
    const char *to = W[t + 1].t;
    static const char DOCS[] = "pdf docx doc xlsx pptx odt ods odp rtf txt html md csv epub word excel powerpoint text",
                      PICS[] = "png jpg jpeg webp bmp gif tiff ico qoi", FILMS[] = "mp4 mkv mov avi gif",
                      SONGS[] = "wav flac m4a";
    if (!in(to, DOCS) && !in(to, PICS) && !in(to, FILMS) && !in(to, SONGS)) return false;
    const char *ext = !strcmp(to, "word") ? "docx"
        : !strcmp(to, "excel")            ? "xlsx"
        : !strcmp(to, "powerpoint")       ? "pptx"
        : !strcmp(to, "text")             ? "txt"
                                          : to;
    struct hunt *h = hunt(between(i + 1, t), home_dir());
    const char *p = h->n && h->nwords ? h->v[0].path : NULL;
    if (p && !how) {
        bool film = ext_in(p, "mp4 mkv mov avi webm mpg mpeg wmv flv 3gp m4v mp3 wav flac ogg m4a aac opus wma"),
             pic = ext_in(p, "png jpg jpeg webp bmp gif tif tiff ico svg psd tga") && in(ext, PICS);
        const char *q = shell_quote(p);
        S("@%s\n>Convert it to %s\trun:%s --to %s %s\n>Choose more in the app\trun:%s %s\n", p, ext,
            film      ? "vidstudio"
                : pic ? "imgstudio"
                      : "converter",
            ext, q,
            film      ? "vidstudio"
                : pic ? "imgstudio"
                      : "converter",
            q);
        S("The new file lies beside the old one; nothing is replaced.\n");
    } else
        S("Documents, tables and presentations: **Vectra Converter** turns every kind into every other. Pictures: **Image Studio**. Films and sounds: **Video Studio**.\n>Open the converter\trun:converter\n>Image Studio\trun:imgstudio\n>Video Studio\trun:vidstudio\n`converter --to pdf letter.docx\n");
    hunt_free(h);
    return true;
}

// ---- the computer
// ---------------------------------------------------------------------------------------------------------------------------------------------------
static void mem_facts(double *all, double *used) {
    char *b = read_file("/proc/meminfo", NULL), *p;
    double t = 0, a = 0;
    if (b && (p = strstr(b, "MemTotal:"))) t = atof(p + 9);
    if (b && (p = strstr(b, "MemAvailable:"))) a = atof(p + 13);
    free(b);
    *all = t * 1024, *used = MAX(t - a, 0) * 1024;
}
static void f_memory(void) {
    double a, u;
    mem_facts(&a, &u);
    S("=memory\tMemory\t%s of %s\t%.3f\n", size_str(u), size_str(a), a > 0 ? u / a : 0);
}
static double f_disk(void) {
    struct statvfs v;
    if (statvfs(home_dir(), &v) || !v.f_blocks) return 0;
    double a = (double)v.f_blocks * v.f_frsize, f = (double)v.f_bavail * v.f_frsize;
    S("=disk\tSpace for your files\t%s free of %s\t%.3f\n", size_str(f), size_str(a), 1 - f / a);
    return f / a;
}
static bool f_battery(void) {
    char *b = read_file(getenv("AURA_POWER") ? getenv("AURA_POWER") : "/run/power", NULL), st[16] = "";
    int p = -1, m = 0;
    const char *l = b ? strstr(b, "battery ") : NULL;
    bool ok = l && sscanf(l, "battery %d %15s %d", &p, st, &m) >= 2 && p >= 0;
    if (ok)
        S("=battery\tBattery\t%d%%, %s%s\t%.2f\n", p, st, m > 0 ? sfmt(", %d h %02d min", m / 60, m % 60) : "",
            p / 100.);
    free(b);
    return ok;
}
static void f_top(void) {  // what needs most memory
    struct {
        char name[40];
        long kb;
    } v[6] = { 0 };
    DIR *d = opendir("/proc");
    for (struct dirent *e; d && (e = readdir(d));) {
        if (!isdigit((u8)*e->d_name)) continue;
        char *b = read_file(sfmt("/proc/%s/status", e->d_name), NULL), *r = b ? strstr(b, "VmRSS:") : NULL,
             *n = b ? strstr(b, "Name:") : NULL;
        long kb = r ? atol(r + 6) : 0;
        for (int i = 0; i < 5 && kb; i++)
            if (kb > v[i].kb) {
                memmove(&v[i + 1], &v[i], (5 - i) * sizeof(v[0])), v[i].kb = kb;
                sscanf(n ? n + 5 : "?", "%39s", v[i].name);
                break;
            }
        free(b);
    }
    if (d) closedir(d);
    for (int i = 0; i < 5 && v[i].kb; i++)
        S("=cpu\t%s\t%s\t%.3f\n", v[i].name, size_str(v[i].kb * 1024.), (double)v[i].kb / v[0].kb);
}
static bool f_network(void) {
    char *o = output("ip", NULL, NULL, NULL), *p = o;
    bool ok = false;
    while (p && (p = strstr(p, "inet "))) {
        char ip[60];
        if (sscanf(p + 5, "%59s", ip) == 1 && strncmp(ip, "127.", 4) && strncmp(ip, "::1", 3))
            ok = true, S("=globe\tAddress in the network\t%s\t\n", ip);
        p += 5;
    }
    free(o);
    if (!ok) S("=globe\tNetwork\tnot connected\t\n");
    return ok;
}
static void f_cpu(void) {
    char *b = read_file("/proc/cpuinfo", NULL), *p = b ? strstr(b, "model name") : NULL;
    char n[100] = "";
    if (p && (p = strchr(p, ':'))) sscanf(p + 1, " %99[^\n]", n);
    free(b);
    S("=cpu\tProcessor\t%s, %ld threads\t\n", *n ? n : "64-bit", sysconf(_SC_NPROCESSORS_ONLN));
}

static bool h_facts(void) {
    if (any("ram memory") &&
        !any("need needs required requirements minimum enough game games card add buy virtual meaning mean flash") &&
        (any("how_much used free using usage uses what my left show check") || nw < 4)) {
        f_memory();
        if (any("using uses which what app apps program programs")) S("# Who needs most\n"), f_top();
        return S(">System Monitor\trun:monitor\n>Free memory\trun:cleaner\n?which app uses most memory\n"), true;
    }
    if (any("disk storage space ssd drive") && any("how_much free left full used usage available my check") &&
        !any("clean encrypt format partition"))
        return f_disk(), S(">Free space\trun:cleaner\n>Settings\trun:settings storage\n?find my largest files\n"), true;
    if (any("battery charge charging") && !any("health widget percentage not icon") && !how + any("how what is")) {
        if (!f_battery()) S("This computer has no battery, or its firmware does not tell VectraOS about it.\n");
        return S("?brightness 50\n"), true;
    }
    if (any("ip_address ip my_address") || (any("connected online") && any("am is network internet")) ||
        (any("network") && any("status state my"))) {
        bool ok = f_network();
        return S(ok ? ">Network settings\trun:settings network\n"
                    : "Plug in a cable, or a phone with USB tethering.\n>How do I connect?\task:how do I connect to the internet\n>Network settings\trun:settings network\n"),
               true;
    }
    if (any("uptime") || (any("how_long") && any("running on"))) {
        double s = 0;
        char *b = read_file("/proc/uptime", NULL);
        if (b) s = atof(b);
        free(b);
        return S("The computer has been running for **%s**.\n", span_str(s)), true;
    }
    if (any("specs specification specifications processor cpu hardware configuration") ||
        (any("computer system pc laptop") && any("about my which info information details"))) {
        if (any("right all_right ok okay health healthy check wrong slow")) return false;
        S("# This computer\n"), f_cpu(), f_memory(), f_disk(), f_battery(), f_network();
        return S(">All details\trun:settings about\n"), true;
    }
    if (any("version") && !any("update history")) {
        struct utsname u;
        uname(&u);
        return S("This is **VectraOS %s**, kernel %s.\n>About\trun:settings about\n",
                   *first_line("/etc/version") ? first_line("/etc/version") : "1.1", u.release),
               true;
    }
    if (any("processes programs running apps") && any("which what list show") && (any("running most using") || nw < 4))
        return S("# Who needs most memory\n"), f_top(), S(">System Monitor\trun:monitor\n"), true;
    return false;
}

static bool h_session(void) {
    if (how && nw > 3) return false;
    if (any("lock") && any("screen computer pc it now") && !any("after"))
        return S("Super + L does it too.\n>Lock now\tsession:1\n"), true;
    if (any("log_out logout sign_out log_off"))
        return S("Save your work first. Apps with unsaved files ask you.\n>Log out\tsession:2\n"), true;
    if (any("restart reboot") && !any("app program"))
        return S("Save your work first. Apps with unsaved files ask you.\n>Restart now\tsession:3\n"), true;
    if (any("shut_down shutdown power_off switch_off turn_off poweroff") &&
        (any("computer pc laptop system it") || nw <= 3) && !any("wifi bluetooth sound light mode"))
        return S("Save your work first. Apps with unsaved files ask you.\n>Turn off now\tsession:4\n"), true;
    if (any("screenshot screen_shot") && any("take make capture") && !how)
        return run(any("window")                  ? "screenshot --window"
                       : any("whole full entire") ? "screenshot --screen"
                                                  : "screenshot"),
               S("The keys are faster: **Print** for the whole screen, **Alt + Print** for the window, **Super + Shift + S** for a part.\n"),
               true;
    if (any("record") && any("screen") && !how)
        return run("recorder"), S("The screen recorder is open. **Super + R** opens it too.\n"), true;
    if (any("scan check") && any("virus viruses malware"))
        return run("antivirus"),
               S("**Vectra Antivirus** is open. “Quick scan” looks at the places where harmful files usually are.\n`antivirus --scan ~/Downloads\n"),
               true;
    if (any("free clear clean boost") && any("memory ram cache"))
        return S("VectraOS gives memory back by itself. Vectra Cleaner shows what can go, and frees the cache of files.\n>Open the cleaner\trun:cleaner\n"),
               true;
    return false;
}

// ---- when something does not work
// ----------------------------------------------------------------------------------------------------------------------------------------------
static bool h_trouble(void) {
    if (nw && in(W[0].t, "open launch show") && any("settings page folder app")) return false;
    bool bad =
        any("not no broken problem problems wrong fix issue error fails failed trouble stopped dead without cant");
    if (any("all_right okay healthy health") || (any("check") && any("computer system pc laptop"))) {
        double a, u;
        S("# A look at the computer\n"), mem_facts(&a, &u), f_memory();
        double f = f_disk();
        f_battery();
        bool net = f_network();
        struct vx_master m;
        bool snd = audio_get(&m);
        S("=volume\tSound\t%s\t\n", !snd ? "no device" : m.muted ? "off" : sfmt("%u%%", m.volume));
        int n = 0;
        if (a > 0 && u / a > .85) S("!Memory is almost full: close apps you do not need.\n"), n++;
        if (f > 0 && f < .1) S("!The disk is almost full.\n>Free space\trun:cleaner\n"), n++;
        if (!net) S("!There is no network.\n>How do I connect?\task:how do I connect to the internet\n"), n++;
        if (!snd) S("!No sound device was found.\n?no sound\n"), n++;
        if (!n) S("Everything is in order.\n");
        return true;
    }
    if (any("sound audio speaker speakers hear") && bad) {
        struct vx_master m;
        S("# No sound\n");
        if (!audio_get(&m))
            S("VectraOS found no sound device that it can drive. It knows Intel HD Audio (most computers) and AC'97. A USB headset does not work yet.\n");
        else if (m.muted || m.volume < 5)
            S("The sound is %s.\n>Turn it on\task:volume 60\n", m.muted ? "switched off" : "very low");
        else
            S("The device is there and the volume is %u%%.\n- Plug headphones in and out: on some laptops only one of the two works.\n- Look at the output under Settings, Sound, and press its test button.\n- The song itself may be silent: try another one.\n",
                m.volume);
        return S(">Sound settings\trun:settings sound\n"), true;
    }
    if (any("wifi wi-fi wireless wlan"))
        return S("VectraOS has **no driver for Wi-Fi yet**, so no wireless network can be found. Every Wi-Fi chip needs a large driver and firmware of its own.\n# What works today\n- A phone: connect it with its USB cable and switch on **USB tethering**. The computer then uses the phone's Wi-Fi or mobile data.\n- A network cable, or a USB adapter for one.\n>More about it\trun:help internet\n>Network settings\trun:settings network\n"),
               true;
    if (any("internet network online connect connection website websites page pages") && (bad || any("connect"))) {
        bool ok = f_network();
        S(ok ? "The computer is connected. When a page does not open, the page itself may be down, or the name server does not answer.\n`ping 1.1.1.1\n"
             : "- Plug in a network cable; it works by itself.\n- Or connect a phone with USB and switch on **USB tethering** in its settings. It has to be switched on again after every connection.\n- Wi-Fi does not work yet.\n");
        return S(">Network settings\trun:settings network\n>Help: Internet\trun:help internet\n"), true;
    }
    if (any("bluetooth airpods"))
        return S("Bluetooth does not work in VectraOS yet. Use headphones with a cable, and a mouse or keyboard with a cable or with its own USB receiver.\n"),
               true;
    if (any("slow lagging lag hangs laggy freezes sluggish")) {
        S("# Who needs most memory\n"), f_top(), f_memory();
        return S("- Close what you do not need; the System Monitor also shows who keeps the processor busy.\n- The processor draws everything: fewer effects help on old computers.\n>System Monitor\trun:monitor\n>Animations off\task:turn off animations\n>Transparency off\task:turn off transparency\n"),
               true;
    }
    if (any("frozen stuck crashed respond responding reacting react hung"))
        return S("Press **Ctrl + Shift + Esc**, choose the program and click “End”. **Super + Q** closes the window in front. When nothing moves any more: hold the power button for ten seconds; the file system keeps a journal, so nothing breaks.\n>System Monitor\trun:monitor\n"),
               true;
    if (any("keyboard keys key") && (bad || any("wrong letters")))
        return S("- Wrong letters come from another layout. **Super + Space** goes to the next one; choose yours under Settings, Keyboard and mouse.\n- A USB keyboard: pull it out, wait two seconds and plug it into another port. Ports on the back and those with a blue tongue are the best.\n- A laptop keyboard works through PS/2 or I2C; VectraOS tries both.\n>Keyboard settings\trun:settings input\n`lsusb\n"),
               true;
    if (any("touchpad trackpad mouse") && bad)
        return S("- A USB mouse: plug it into another port.\n- A touchpad: look under Settings, Keyboard and mouse. Its page shows what was found, with a field to try it.\n- Some laptops switch the touchpad off with a key (Fn and one of F1 … F12).\n>Mouse and touchpad\trun:settings input\n`dmesg | grep -i hid\n"),
               true;
    if (any("disk storage space") && any("full"))
        return f_disk(),
               S("- The trash still needs space.\n- Vectra Cleaner finds caches, old files and duplicates.\n>Open the cleaner\trun:cleaner\n?find my largest files\n?empty the trash\n"),
               true;
    if (any("small big large tiny huge") && any("screen text everything picture letters icons") && !any("file files"))
        return S("Settings, Display has the size of everything. The text alone is under Colours and style.\n>Bigger\task:everything bigger\n>Smaller\task:everything smaller\n>Display\trun:settings display\n"),
               true;
    if (any("forgot forgotten lost") && any("password passphrase"))
        return S("- **Another administrator** can set a new one under Settings, Users.\n- Alone: start from the stick with VectraOS. Your files can be copied from the disk, unless it is encrypted.\n- The passphrase of an **encrypted** disk cannot be brought back by anybody.\n>Users\trun:settings users\n"),
               true;
    if (any("printer print printing"))
        return S("VectraOS cannot print yet. **Ctrl + P** in Writer, Sheets, Slides and Documents writes a PDF, which any other computer or a copy shop can print.\n"),
               true;
    return false;
}

// ---- words and commands
// ----------------------------------------------------------------------------------------------------------------------------------------------------------
static bool meaning(const char *w) {
    char one[80];
    snprintf(one, sizeof(one), "%s", w);
    char *o = output("dictionary", "--print", one, NULL), *sv;
    if (!o || !*o) return free(o), false;
    int k = 0;
    for (char *l = strtok_r(o, "\n", &sv); l && k < 9; l = strtok_r(NULL, "\n", &sv)) {
        while (*l == ' ') l++;
        if (*l)
            S("%s%s\n",
                !k++                               ? "# "
                    : isdigit((u8)*l) || *l == '-' ? "- "
                                                   : "",
                isdigit((u8)*l) && strchr(l, ' ') ? strchr(l, ' ') + 1 + strspn(strchr(l, ' '), " ") - 1 : l);
    }
    free(o);
    return S(">Open the dictionary\trun:dictionary %s\n", one), k > 1;
}

static void entry_out(int i) {
    const struct entry *e = &book_open()->e[i];
    S("# %s\n%s.\n", e->name, e->what);
    if (e->use && *e->use) S("`%s\n", e->use);
    int k = 0;
    for (int j = 0; j < e->n && k < 3; j++)
        if (line_is(e->line[j], '$')) S("`%s\n", line_text(e->line[j])), k++;
    S(">All about it\trun:guide %s\n", e->name);
}

static bool h_words(void) {
    int i = find("meaning_of define definition_of synonym_of synonyms_of synonyms_for what_does");
    if (i >= 0) {
        int k = i;
        while (k < nw &&
            in(W[k].t, "meaning of define definition synonym synonyms for what does the word mean a an command"))
            k++;
        int e = nw;
        bool mean = any("mean meaning define definition synonym synonyms");
        while (e > k && in(W[e - 1].t, "do mean means")) e--;
        if (k >= e) return false;
        char w[300];
        snprintf(w, sizeof(w), "%s", between(k, e));
        int b = book_open() ? book_index(w, -1) : -1;
        if (!mean || (b >= 0 && any("command"))) {
            struct part p[24];
            if (b >= 0) return entry_out(b), true;
            int n = book_open() && looks_like_command(w) ? explain(w, p, 24) : 0;
            if (n) {
                S("`%s\n", w);
                for (int j = 0; j < n; j++) S("- **%s**: %s\n", p[j].text, p[j].what);
                char why[200];
                if (dangerous(w, why, sizeof(why))) S("!%s\n", why);
                return S(">Type it into a terminal\ttype:%s\n", w), true;
            }
        }
        if (e - k <= 3 && meaning(w)) return true;
        if (b >= 0) return entry_out(b), true;
        if (mean)
            return S("The dictionary does not know “%s”.\n>Search on the web\topen:https://duckduckgo.com/?q=define+%s\n",
                       w, w),
                   true;
    }
    if (how && nw >= 3 && nw <= 4 && (at_("what_is", 0) == 0 || at_("what_are", 0) == 0)) {  // what is grep
        int k = 2 + in(W[2].t, "a an the");
        if (k == nw - 1 && book_open()) {
            int b = book_index(W[k].t, -1);
            if (b >= 0 && !*book_open()->e[b].kind) return entry_out(b), true;
        }
    }
    if (!how && looks_like_command(raw) && book_open()) {
        struct part p[24];
        int n = explain(raw, p, 24);
        if (n > 0 && p[0].entry >= 0 && (nw > 1 || p[0].kind == 0)) {
            S("This is a command for the terminal:\n`%s\n", raw);
            for (int j = 0; j < n; j++) S("- **%s**: %s\n", p[j].text, p[j].what);
            char why[200];
            if (dangerous(raw, why, sizeof(why))) S("!%s\n", why);
            return S(">Type it into a terminal\ttype:%s\n", raw), true;
        }
    }
    return false;
}

static bool h_beyond(void) {  // what this computer cannot know by itself
    if (any("weather temperature_outside forecast"))
        return S("I cannot see the weather: VectraOS asks no service by itself, so that nobody learns where you are. The browser can.\n>Look it up\topen:https://duckduckgo.com/?q=weather\n"),
               true;
    if (any("news headlines"))
        return S("I have no news. The browser does.\n>Open the news\topen:https://en.wikipedia.org/wiki/Portal:Current_events\n"),
               true;
    if (any("usd dollar dollars rupees rupee euro euros inr currency") && any("in to convert rate"))
        return S("Rates change every minute and I do not ask any server. With a rate you know, I can calculate: “250 * 83.2”.\n>Look the rate up\topen:https://duckduckgo.com/?q=%s\n",
                   raw),
               true;
    int i = find("google search_the_web_for search_web_for search_online_for");
    if (i >= 0 && i + 1 < nw && !any("chrome maps")) {
        int k = i + 1;
        while (k < nw && in(W[k].t, "the web online for")) k++;
        return go_to(sfmt("https://duckduckgo.com/?q=%s", rest(k))), S("Veil searches for **%s**.\n", rest(k)), true;
    }
    return false;
}

// ---- what is written somewhere
// ----------------------------------------------------------------------------------------------------------------------------------------------------
struct sec {   // a part of a text that can answer
    int from;  // 0 answers.txt, 1 help
    const char *title, *page, *words, *head, *text;
    int len;
};
static struct sec *C_;
static int nsec, csec;

static void sec_add(struct sec s) {
    if (nsec == csec) C_ = realloc(C_, (csec = csec * 2 + 128) * sizeof(*C_));
    C_[nsec++] = s;
}

static void texts(void) {
    if (C_) return;
    size_t n;
    char *t = read_file(share("assistant"), &n);
    // "? question | question" and the answer below, until the next one
    for (char *p = t; p && (p = strstr(p, "\n? "));) {
        char *q = p + 3, *e = strchr(q, '\n');
        if (!e) break;
        *e = 0;
        char *next = strstr(e + 1, "\n? ");
        sec_add((struct sec){ 0, q, "", q, q, e + 1, next ? next + 1 - (e + 1) : (int)strlen(e + 1) });
        p = next;
    }
    DIR *d = opendir(share("help"));
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", share("help"));
    for (struct dirent *x; d && (x = readdir(d));) {
        if (!strstr(x->d_name, ".md")) continue;
        char *b = read_file(sfmt("%s/%s", dir, x->d_name), &n), *z = b ? strstr(b, "-->") : NULL;
        if (!z) {
            free(b);
            continue;
        }
        *z = 0;
        char *f[4] = { "", "", "", "" }, *p = b + 4;
        for (int i = 0; i < 4 && p; i++) f[i] = strsep(&p, "|");
        char *id = strdup(x->d_name), *w = id;
        while (isdigit((u8)*w) || *w == '-') w++;
        w[strcspn(w, ".")] = 0;
        const char *title = f[2] + strspn(f[2], " ");
        f[2][strlen(f[2]) - (f[2][strlen(f[2]) - 1] == ' ')] = 0;
        char *s = strstr(z + 3, "\n# ");
        s = s ? strchr(s + 1, '\n') : z + 3;
        const char *head = title;
        while (s) {
            char *h = strstr(s, "\n## ");
            sec_add((struct sec){ 1, title, w, f[3], head, s, h ? h - s : (int)strlen(s) });
            if (!h) break;
            head = h + 4, s = strchr(h + 4, '\n');
            if (s) *s++ = 0, s[-1] = 0;
        }
    }
    if (d) closedir(d);
}

static bool stop_word(const char *t) {
    return in(t,
        "a an the i my me you your it its is are was be do does did how to of in on at for and or with can what where which when why who there this that from if not will would should could want need get go use using make have has vectra vectraos os computer system app any some up out as by so we one see work works about way much many like tell show");
}

static void stem(char *t) {
    size_t n = strlen(t);
    if (n > 5 && !strcmp(t + n - 3, "ing")) t[n - 3] = 0;
    else if (n > 4 && !strcmp(t + n - 2, "es")) t[n - 2] = 0;
    else if (n > 4 && !strcmp(t + n - 2, "ed")) t[n - 2] = 0;
    else if (n > 3 && t[n - 1] == 's' && t[n - 2] != 's') t[n - 1] = 0;
    n = strlen(t);
    if (n > 4 && t[n - 1] == 'e') t[n - 1] = 0;
}

static int count_in(const char *hay, int len, const char *w) {  // at the beginning of a word, small and large letters
    int n = 0, k = strlen(w);
    for (int i = 0; i + k <= len; i++)
        if ((!i || !isalnum((u8)hay[i - 1])) && !strncasecmp(hay + i, w, k)) n++, i += k;
    return n;
}

static float worth(const char *s, int len, char w[][40], const float *idf, int n) {
    float f = 0;
    for (int i = 0; i < n; i++)
        if (count_in(s, len, w[i])) f += idf[i];
    return f;
}

// a part of a help page, in the marks of an answer; of a table only the rows that have to do with the question
static void help_text(const struct sec *c, char w[][40], const float *idf, int nw_) {
    char line[1200];
    int left = 14;
    float best = 0;
    for (const char *p = c->text, *e = c->text + c->len; p < e; p += strcspn(p, "\n") + 1) {
        const char *next = p + strcspn(p, "\n") + 1;
        if (*p == '|' && !(next < e && !strncmp(next, "|-", 2))) best = MAX(best, worth(p, next - p - 1, w, idf, nw_));
    }
    for (const char *p = c->text, *e = c->text + c->len; p < e && left > 0;) {
        int n = strcspn(p, "\n");
        if (p + n > e) n = e - p;
        const char *s = p;
        p += n + 1;
        int k = 0;
        bool table = *s == '|';
        if (!n || (table && (s[1] == '-' || (p < e && !strncmp(p, "|-", 2)) || worth(s, n, w, idf, nw_) < .6f * best)))
            continue;
        for (int i = 0; i < n && k < (int)sizeof(line) - 8; i++) {
            if (s[i] == '[') continue;
            if (s[i] == ']' && s[i + 1] == '(') {
                while (i < n && s[i] != ')') i++;
                continue;
            }
            if (table && s[i] == '|') {
                while (k && line[k - 1] == ' ') k--;
                if (k && i < n - 1) k += sprintf(line + k, " — ");
                continue;
            }
            if (table && s[i] == ' ' && (!k || line[k - 1] == ' ')) continue;
            line[k++] = s[i];
        }
        line[k] = 0;
        bool list = *line == '-' || (isdigit((u8)*line) && line[1] == '.');
        if (*line == '#') continue;
        if (list) S("- %s\n", line + (isdigit((u8)*line) ? 3 : 2));
        else S("%s%s\n", table ? "- " : "", line);
        left -= 1 + k / 200;
    }
}

static bool in_guide(const char *w) {
    const struct book *b = book_open();
    for (int i = 0; b && i < b->n; i++) {
        if (count_in(b->e[i].name, strlen(b->e[i].name), w) || count_in(b->e[i].what, strlen(b->e[i].what), w))
            return true;
        for (int j = 0; j < b->e[i].n; j++)
            if (count_in(b->e[i].line[j], strlen(b->e[i].line[j]), w)) return true;
    }
    return false;
}

// is half of the question in it, and is the rest at least known here?
static bool about_it(const char *a, const char *b, char w[][40], int n) {
    int k = 0, strange = 0;
    for (int i = 0; i < n; i++) {
        bool hit = count_in(a, strlen(a), w[i]) || count_in(b, strlen(b), w[i]);
        k += hit, strange += !hit && !in_guide(w[i]);
    }
    return k * 2 >= n && strange * 2 < n;
}

static bool h_known(bool sure) {
    texts();
    char w[16][40];
    float idf[16];
    int n = 0;
    for (int i = 0; i < nw && n < 16; i++) {
        if (stop_word(W[i].t) || strlen(W[i].t) < 2) continue;
        snprintf(w[n], 40, "%s", W[i].t), stem(w[n]);
        int df = 0;
        for (int k = 0; k < nsec; k++)
            df += count_in(C_[k].words, strlen(C_[k].words), w[n]) || count_in(C_[k].head, strlen(C_[k].head), w[n]) ||
                count_in(C_[k].text, C_[k].len, w[n]);
        idf[n] = df ? log((nsec + 1.) / df) + .3f : 3.2f;
        n++;
    }
    if (!n) return false;
    float all = 0, best = 0, second_ = 0;
    int at = -1, at2 = -1;
    for (int i = 0; i < n; i++) all += idf[i];
    for (int k = 0; k < nsec; k++) {
        const struct sec *c = &C_[k];
        float s = 0, got = 0;
        for (int i = 0; i < n; i++) {
            int h = count_in(c->head, strlen(c->head), w[i]),
                q = count_in(c->words, strlen(c->words), w[i]) + count_in(c->title, strlen(c->title), w[i]),
                x = count_in(c->text, c->len, w[i]);
            if (h || q || x) got += idf[i];
            s += idf[i] *
                (c->from ? 3.f * MIN(h, 1) + 1.f * MIN(q, 1) + .9f * MIN(x, 3) / 1.5f
                         : 4.6f * MIN(q, 1) + .5f * MIN(x, 1));
        }
        s *= got / all * got / all;
        if (!c->from) {  // one of the questions says exactly this
            char q[400], *p = q, *z;
            snprintf(q, sizeof(q), "%s", c->title);
            float top = 0;
            while ((z = strsep(&p, "|"))) {
                int hit = 0, of = 0;
                char *sv;
                for (char *t = strtok_r(z, " ?", &sv); t; t = strtok_r(NULL, " ?", &sv)) {
                    char l[40];
                    snprintf(l, sizeof(l), "%s", t);
                    for (char *y = l; *y; y++) *y = tolower((u8)*y);
                    if (stop_word(l)) continue;
                    stem(l), of++;
                    for (int i = 0; i < n; i++)
                        if (!strcmp(l, w[i])) {
                            hit++;
                            break;
                        }
                }
                if (of) top = MAX(top, (float)hit / of * ((float)hit / n));
            }
            s *= .35f + top;
        }
        if (s > best) second_ = best, at2 = at, best = s, at = k;
        else if (s > second_) second_ = s, at2 = k;
    }
    float q = best / all;  // about 4.5 for a perfect fit
    struct hit g[4];
    int ng = book_find(raw, g, 4);
    bool terminal = any("command commands terminal shell bash");
    if (sure && (q < 2.4f || terminal)) return false;
    bool app =
        ng && g[0].line < 0 && !strcmp(book_open()->e[g[0].entry].kind, "apps");  // says only that there is such an app
    if (ng) {
        const struct entry *e = &book_open()->e[g[0].entry];
        if (!about_it(g[0].line >= 0 ? line_text(e->line[g[0].line]) : e->what, e->name, w, n)) ng = 0;
    }
    if (ng && (terminal || (q < (app ? .5f : 1.6f) && g[0].score > 4))) {
        const struct entry *e = &book_open()->e[g[0].entry];
        if (g[0].line >= 0) {
            S("%s:\n`%s\n", line_text(e->line[g[0].line]), second(e->line[g[0].line]));
            for (int i = 1; i < ng; i++)
                if (g[i].line >= 0)
                    S("- %s: `%s`\n", line_text(book_open()->e[g[i].entry].line[g[i].line]),
                        second(book_open()->e[g[i].entry].line[g[i].line]));
            S(">Type it into a terminal\ttype:%s\n>More in the System Guide\trun:guide %s\n",
                second(e->line[g[0].line]), shell_quote(raw));
        } else entry_out(g[0].entry);
        return true;
    }
    if (at < 0 || q < .55f) return false;
    const struct sec *c = &C_[at];
    if (c->from) {
        S("# %s%s%s\n", c->title, c->head != c->title ? ": " : "", c->head != c->title ? c->head : "");
        help_text(c, w, idf, n), S(">Read the whole page\trun:help %s\n", c->page);
    } else fwrite(c->text, 1, c->len, O);
    if (at2 >= 0 && second_ > best * .55f && C_[at2].from && C_[at2].page != c->page)
        S(">Also: %s\trun:help %s\n", C_[at2].title, C_[at2].page);
    return true;
}

// ---- all together
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------
static bool (*const HANDLERS[])(void) = { h_talk, h_sum, h_units, h_remind, h_when, h_toggles, h_look, h_maps, h_play,
    h_convert, h_session, h_levels, h_trouble, h_facts, h_beyond, h_files, h_open, h_words };

bool ask_first_action(char *o, int size) {
    snprintf(o, size, "%s", first_);
    return *o;
}

char *ask_answer(const char *q) {
    char *b = NULL, said[700];
    size_t n = 0;
    O = open_memstream(&b, &n);
    srand(getenv("ASK_NOW") ? 7 : time(NULL) ^ getpid());
    words_of(q);
    done_ = false;
    if (!nw) S("Ask me something, or tell me what to do.\n"), examples(), done_ = true;
    if (nw == 1 && any("undo")) S("%s\n", ask_do("undo:")), done_ = true;
    if (how) {  // about this computer and this day first, then what somebody has already answered well
        static bool (*const NOW[])(void) = { h_talk, h_sum, h_units, h_remind, h_when, h_facts };
        for (int i = 0; i < LEN(NOW) && !done_; i++) done_ = NOW[i]();
        if (!done_) done_ = h_known(true);
    }
    for (int i = 0; i < LEN(HANDLERS) && !done_; i++) done_ = HANDLERS[i]();
    if (!done_ && repair(said, sizeof(said))) {
        fflush(O);
        long was = ftell(O);
        S("I read this as “%s”.\n", said);
        for (int i = 0; i < LEN(HANDLERS) && !done_; i++) done_ = HANDLERS[i]();
        if (!done_) fseek(O, was, SEEK_SET);
    }
    if (!done_) done_ = h_known(false);
    if (!done_) {
        const char *a = nw <= 3 ? app_of(raw) : NULL;  // just the name of an app
        if (a)
            S("**%s**: %s\n>Open it\trun:%s\n", app_find(a) ? app_find(a)->name : a,
                app_find(a) ? app_find(a)->about : "", a);
        else if (nw <= 2 && !how && meaning(raw)) {
        } else
            S("I do not know that. I know VectraOS, its apps, its commands and this computer.\n>Search on the web\topen:https://duckduckgo.com/?q=%s\n>Search the help pages\trun:help\n",
                raw),
                examples();
    }
    fclose(O), O = NULL;
    const char *f = b ? strstr(b, "\n>") : NULL;
    *first_ = 0;
    if (f && (f = strchr(f, '\t'))) snprintf(first_, sizeof(first_), "%.*s", (int)strcspn(f + 1, "\n"), f + 1);
    return b;
}
