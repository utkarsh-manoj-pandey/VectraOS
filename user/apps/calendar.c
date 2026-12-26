// SPDX-License-Identifier: GPL-3.0-or-later
// Calendar: month, week and list, events that repeat, reminders, and iCalendar files (.ics). Days are counted from 1
// January 1970, times are minutes of the local day. Everything is kept in ~/.config/aura/calendar.ics; the reminders
// that are due go into a file which the desktop watches.
#include "apps.h"
#include <sys/random.h>

// days: how many more days until the end; rep: 0 no, 1 day, 2 week, 3 month, 4 year; mask: weekdays, bit 0 Sunday; nth:
// the 2nd (2), the last (-1) such weekday of the month
struct ev_ {
    char *uid, *title, *place, *notes;
    int day, from, days, to;
    bool all;
    int rep, every, mask, nth, until, remind, col;
    int *skip, nskip;
};

static struct win *win;
static struct ev_ *V;
static int nv, capv;
static int view, at, cur, today_;
static char query[120], file_[PATH_MAX];
static struct scroll sc[3];
static float ev_h = 44;
static const char *const WD[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" },
                         *const MN[] = { "January", "February", "March", "April", "May", "June", "July", "August",
                             "September", "October", "November", "December" };
static const u32 COLS[] = { 0x4C8DF6, 0x2FA36B, 0xE5484D, 0xE08A1E, 0x8E5BF0, 0xD6409F };

static int to_day(int y, int m, int d) {
    y -= m <= 2;
    int e = (y >= 0 ? y : y - 399) / 400;
    unsigned o = y - e * 400, q = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return e * 146097 + (int)(o * 365 + o / 4 - o / 100 + q) - 719468;
}

static void from_day(int z, int *y, int *m, int *d) {
    z += 719468;
    int e = (z >= 0 ? z : z - 146096) / 146097;
    unsigned o = z - e * 146097, a = (o - o / 1460 + o / 36524 - o / 146096) / 365, q = o - (365 * a + a / 4 - a / 100),
             p = (5 * q + 2) / 153;
    *d = q - (153 * p + 2) / 5 + 1;
    *m = p < 10 ? p + 3 : p - 9;
    *y = (int)a + e * 400 + (*m <= 2);
}

static int wday(int d) { return ((d + 4) % 7 + 7) % 7; }
static int mdays(int y, int m) { return to_day(m == 12 ? y + 1 : y, m == 12 ? 1 : m + 1, 1) - to_day(y, m, 1); }

static int now_day(int *min) {
    time_t t = time(NULL);
    struct tm m = *localtime(&t);
    if (min) *min = m.tm_hour * 60 + m.tm_min;
    return to_day(m.tm_year + 1900, m.tm_mon + 1, m.tm_mday);
}

static time_t moment(int day, int min) {
    struct tm t = { .tm_isdst = -1, .tm_min = min };
    from_day(day, &t.tm_year, &t.tm_mon, &t.tm_mday);
    t.tm_year -= 1900;
    t.tm_mon--;
    return mktime(&t);
}

static const char *hm(int m) {
    return P.clock24 ? sfmt("%02d:%02d", m / 60 % 24, m % 60)
                     : sfmt("%d:%02d %s", (m / 60 + 11) % 12 + 1, m % 60, m / 60 % 24 < 12 ? "AM" : "PM");
}

static const char *day_str(int d) {
    int y, m, k;
    from_day(d, &y, &m, &k);
    return sfmt("%s, %d %s %d", WD[wday(d)], k, MN[m - 1], y);
}

static bool starts(const struct ev_ *e, int d) {  // does it begin on this day?
    if (d < e->day || (e->until && d > e->until)) return false;
    for (int i = 0; i < e->nskip; i++)
        if (e->skip[i] == d) return false;
    int n = d - e->day, ev = MAX(e->every, 1);
    if (!n) return true;
    int y0, m0, d0, y, m, k;
    switch (e->rep) {
    case 1: return n % ev == 0;
    case 2: {
        int w = (d - (wday(d) + 6) % 7 - (e->day - (wday(e->day) + 6) % 7)) / 7;
        return w % ev == 0 && (e->mask ? e->mask >> wday(d) & 1 : wday(d) == wday(e->day));
    }
    case 3:
        from_day(e->day, &y0, &m0, &d0);
        from_day(d, &y, &m, &k);
        if (((y - y0) * 12 + m - m0) % ev) return false;
        if (e->nth)
            return wday(d) == (e->mask ? __builtin_ctz(e->mask) : wday(e->day)) &&
                (e->nth > 0 ? (k - 1) / 7 + 1 == e->nth : (mdays(y, m) - k) / 7 + 1 == -e->nth);
        return k == d0;
    case 4:
        from_day(e->day, &y0, &m0, &d0);
        from_day(d, &y, &m, &k);
        return (y - y0) % ev == 0 && m == m0 && k == d0;
    }
    return false;
}

struct on {
    struct ev_ *e;
    int start;
};

static int ev_cmp(const void *x, const void *y) {
    const struct on *a = x, *b = y;
    bool A_ = a->e->all || a->e->days, B_ = b->e->all || b->e->days;
    return A_ != B_                ? B_ - A_
        : A_                       ? a->start != b->start ? a->start - b->start : strcasecmp(a->e->title, b->e->title)
        : a->e->from != b->e->from ? a->e->from - b->e->from
                                   : strcasecmp(a->e->title, b->e->title);
}

static int on_day(int d, struct on *o, int max) {
    int n = 0;
    for (int i = 0; i < nv && n < max; i++)
        for (int k = 0; k <= MIN(V[i].days, 366); k++)
            if (starts(&V[i], d - k)) {
                o[n++] = (struct on){ &V[i], d - k };
                break;
            }
    qsort(o, n, sizeof(*o), ev_cmp);
    return n;
}

// ---- iCalendar ----------------------------------------------------------------------------------
static void ev_free(struct ev_ *e) {
    free(e->uid);
    free(e->title);
    free(e->place);
    free(e->notes);
    free(e->skip);
}

static struct ev_ *ev_add(struct ev_ e) {
    if (nv == capv) V = realloc(V, (capv = capv * 2 + 32) * sizeof(*V));
    V[nv] = e;
    return &V[nv++];
}

static char *new_uid(void) {
    u64 r[2];
    if (getrandom(r, sizeof(r), 0) != sizeof(r)) r[0] = time(NULL), r[1] = getpid();
    return strdup(sfmt("%016llx%016llx", (unsigned long long)r[0], (unsigned long long)r[1]));
}

static char *plain(const char *s) {
    char *r = malloc(strlen(s) + 1), *o = r;
    for (; *s; s++)
        if (*s == '\\' && s[1]) {
            s++;
            *o++ = *s == 'n' || *s == 'N' ? '\n' : *s;
        } else *o++ = *s;
    *o = 0;
    return r;
}

// 20261224, 20261224T193000, with Z or a time zone
static bool when(const char *par, const char *v, int *day, int *min, bool *all) {
    int y, m, d, h = 0, mi = 0, n = 0;
    if (sscanf(v, "%4d%2d%2d%n", &y, &m, &d, &n) != 3 || m < 1 || m > 12 || d < 1 || d > 31 || y < 1900 || y > 2200)
        return false;
    *all = v[n] != 'T';
    if (!*all) sscanf(v + n + 1, "%2d%2d", &h, &mi);
    *day = to_day(y, m, d);
    *min = CLAMP(h, 0, 23) * 60 + CLAMP(mi, 0, 59);
    if (*all) return true;
    const char *z = strstr(par, "TZID=");
    long t = 0;
    bool conv = false;
    if (v[strlen(v) - 1] == 'Z') {
        t = (long)*day * 86400 + *min * 60;
        conv = true;
    } else if (z) {
        char id[80];
        snprintf(id, sizeof(id), "%.*s", (int)strcspn(z + 5, ";:"), z + 5);
        char *c = strrchr(id, '/');
        c = c ? c + 1 : id;
        c[strcspn(c, "\"")] = 0;
        for (char *q = c; *q; q++)
            if (*q == '_') *q = ' ';
        for (int i = 0; i < nzones; i++)
            if (!strcasecmp(zones[i].city, c)) {
                t = (long)*day * 86400 + *min * 60;
                struct tm k = zone_time(zones[i].tz, t);
                t -= k.tm_gmtoff;
                conv = true;
                break;
            }
    }
    if (conv) {
        struct tm k = *localtime(&(time_t){ t });
        *day = to_day(k.tm_year + 1900, k.tm_mon + 1, k.tm_mday);
        *min = k.tm_hour * 60 + k.tm_min;
    }
    return true;
}

// -PT15M in minutes
static int span(const char *s) {
    int n = 0, v = 0;
    bool neg = *s == '-';
    for (; *s; s++)
        if (isdigit((u8)*s)) v = v * 10 + *s - '0';
        else {
            if (*s == 'W') n += v * 10080;
            else if (*s == 'D') n += v * 1440;
            else if (*s == 'H') n += v * 60;
            else if (*s == 'M') n += v;
            if (*s != 'T' && *s != 'P') v = 0;
        }
    return neg ? -n : n;
}

static void rule(struct ev_ *e, char *v, int *count) {
    static const char *const D[] = { "SU", "MO", "TU", "WE", "TH", "FR", "SA" };
    char *sv;
    e->every = 1;
    for (char *k = strtok_r(v, ";", &sv); k; k = strtok_r(NULL, ";", &sv)) {
        char *q = strchr(k, '=');
        if (!q) continue;
        *q++ = 0;
        if (!strcmp(k, "FREQ"))
            e->rep = !strcmp(q, "DAILY") ? 1
                : !strcmp(q, "WEEKLY")   ? 2
                : !strcmp(q, "MONTHLY")  ? 3
                : !strcmp(q, "YEARLY")   ? 4
                                         : 0;
        else if (!strcmp(k, "INTERVAL")) e->every = CLAMP(atoi(q), 1, 1000);
        else if (!strcmp(k, "COUNT")) *count = CLAMP(atoi(q), 1, 5000);
        else if (!strcmp(k, "UNTIL")) {
            int d, m;
            bool a;
            if (when("", q, &d, &m, &a)) e->until = d;
        } else if (!strcmp(k, "BYDAY")) {
            char *s2;
            for (char *w = strtok_r(q, ",", &s2); w; w = strtok_r(NULL, ",", &s2)) {
                int n = strtol(w, &w, 10);
                for (int i = 0; i < 7; i++)
                    if (!strncmp(w, D[i], 2)) {
                        e->mask |= 1 << i;
                        if (n) e->nth = CLAMP(n, -5, 5);
                    }
            }
        }
    }
    if (e->rep == 3 && !e->nth) e->mask = 0;
    if (e->rep != 2 && e->rep != 3) e->mask = 0;
}

static int ics_read(const char *path) {  // the number of events, -1 when it is no calendar
    char *b = read_file(path, NULL);
    if (!b) return -1;
    if (!strcasestr(b, "BEGIN:VCALENDAR")) {
        free(b);
        return -1;
    }
    char *o = b;
    for (char *p = b; *p; p++) {
        if (*p == '\r') continue;
        if (*p == '\n') {
            char *q = p + 1;
            if (*q == ' ' || *q == '\t') {
                p = q;
                continue;
            }
        }
        *o++ = *p;
    }
    *o = 0;
    struct ev_ e = { 0 };
    bool in = false, alarm = false, has_end = false, all = false;
    int n = 0, count = 0, eday = 0, emin = 0, dur = -1;
    char *sv;
    for (char *l = strtok_r(b, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
        if (!strcasecmp(l, "BEGIN:VEVENT")) {
            in = true;
            alarm = has_end = false;
            count = 0;
            dur = -1;
            e = (struct ev_){ .remind = -1, .day = INT_MIN };
            continue;
        }
        if (!in) continue;
        if (!strcasecmp(l, "BEGIN:VALARM")) {
            alarm = true;
            continue;
        }
        if (!strcasecmp(l, "END:VALARM")) {
            alarm = false;
            continue;
        }
        if (!strcasecmp(l, "END:VEVENT")) {
            in = false;
            if (e.day == INT_MIN) {
                ev_free(&e);
                continue;
            }
            if (has_end) {
                e.days = MAX(0, eday - e.day - (e.all && eday > e.day));
                e.to = emin;
            } else if (dur >= 0) {
                int t = (e.all ? 0 : e.from) + dur;
                e.days = t / 1440 - (e.all && dur >= 1440);
                e.to = t % 1440;
            } else e.to = e.from;
            if (!e.all && !e.days && e.to < e.from) e.to = e.from;
            if (e.days > 366) e.days = 366;
            if (!e.title) e.title = strdup("Without a title");
            if (!e.place) e.place = strdup("");
            if (!e.notes) e.notes = strdup("");
            if (!e.uid) e.uid = new_uid();
            if (count && e.rep) {
                int d = e.day, k = 0, skipped = e.nskip;
                e.until = e.nskip = 0;
                while (k < count && d < e.day + 40000) {
                    if (starts(&e, d) && ++k == count) break;
                    d++;
                }
                e.until = d;
                e.nskip = skipped;
            }
            int k = 0;
            while (k < nv && strcmp(V[k].uid, e.uid)) k++;
            if (k < nv) {
                ev_free(&V[k]);
                V[k] = e;
            } else ev_add(e);
            n++;
            continue;
        }
        char *c = l;
        bool qu = false;
        while (*c && (qu || *c != ':')) {
            if (*c == '"') qu = !qu;
            c++;
        }
        if (!*c) continue;
        *c++ = 0;
        char *par = strchr(l, ';');
        if (par) *par++ = 0;
        else par = "";
        int d, m;
        if (alarm) {
            if (!strcasecmp(l, "TRIGGER") && *c != '2') e.remind = MAX(0, -span(c));
            continue;
        }
        if (!strcasecmp(l, "SUMMARY")) {
            free(e.title);
            e.title = plain(c);
        } else if (!strcasecmp(l, "LOCATION")) {
            free(e.place);
            e.place = plain(c);
        } else if (!strcasecmp(l, "DESCRIPTION")) {
            free(e.notes);
            e.notes = plain(c);
        } else if (!strcasecmp(l, "UID")) {
            free(e.uid);
            e.uid = strdup(c);
        } else if (!strcasecmp(l, "DTSTART")) {
            if (when(par, c, &d, &m, &all)) {
                e.day = d;
                e.from = all ? 0 : m;
                e.all = all;
            }
        } else if (!strcasecmp(l, "DTEND")) {
            if (when(par, c, &d, &m, &all)) {
                eday = d;
                emin = all ? 0 : m;
                has_end = true;
            }
        } else if (!strcasecmp(l, "DURATION")) dur = span(c);
        else if (!strcasecmp(l, "RRULE")) rule(&e, c, &count);
        else if (!strcasecmp(l, "X-AURA-COLOR")) e.col = CLAMP(atoi(c), 0, LEN(COLS) - 1);
        else if (!strcasecmp(l, "EXDATE")) {
            char *s2;
            for (char *q = strtok_r(c, ",", &s2); q; q = strtok_r(NULL, ",", &s2))
                if (when(par, q, &d, &m, &all)) {
                    e.skip = realloc(e.skip, (e.nskip + 1) * sizeof(int));
                    e.skip[e.nskip++] = d;
                }
        }
    }
    if (in) ev_free(&e);
    free(b);
    return n;
}

static void put(FILE *f, const char *k, const char *v) {  // lines end after 75 bytes, never inside a character
    int n = fprintf(f, "%s:", k);
    for (; *v; v++) {
        if (n >= 72 && ((u8)*v & 0xC0) != 0x80) {
            fputs("\r\n ", f);
            n = 1;
        }
        if (*v == '\n') {
            fputs("\\n", f);
            n += 2;
        } else if (strchr("\\;,", *v)) {
            fputc('\\', f);
            fputc(*v, f);
            n += 2;
        } else if ((u8)*v >= 32) {
            fputc(*v, f);
            n++;
        }
    }
    fputs("\r\n", f);
}

static const char *stamp(int d, int m, bool all) {
    int y, mo, k;
    from_day(d, &y, &mo, &k);
    return all ? sfmt("%04d%02d%02d", y, mo, k) : sfmt("%04d%02d%02dT%02d%02d00", y, mo, k, m / 60, m % 60);
}

static int ics_write(const char *path) {
    char tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "we");
    if (!f) return -1;
    fputs("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//Aura//Calendar//EN\r\n", f);
    time_t t = time(NULL);
    struct tm g = *gmtime(&t);
    static const char *const FR[] = { "", "DAILY", "WEEKLY", "MONTHLY", "YEARLY" },
                             *const D[] = { "SU", "MO", "TU", "WE", "TH", "FR", "SA" };
    for (int i = 0; i < nv; i++) {
        struct ev_ *e = &V[i];
        fputs("BEGIN:VEVENT\r\n", f);
        put(f, "UID", e->uid);
        fprintf(f, "DTSTAMP:%04d%02d%02dT%02d%02d%02dZ\r\n", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour,
            g.tm_min, g.tm_sec);
        const char *v = e->all ? ";VALUE=DATE" : "";
        fprintf(f, "DTSTART%s:%s\r\n", v, stamp(e->day, e->from, e->all));
        fprintf(f, "DTEND%s:%s\r\n", v, stamp(e->day + e->days + e->all, e->to, e->all));
        put(f, "SUMMARY", e->title);
        if (*e->place) put(f, "LOCATION", e->place);
        if (*e->notes) put(f, "DESCRIPTION", e->notes);
        if (e->rep) {
            fprintf(f, "RRULE:FREQ=%s", FR[e->rep]);
            if (e->every > 1) fprintf(f, ";INTERVAL=%d", e->every);
            if (e->mask) {
                fputs(";BYDAY=", f);
                bool c = false;
                for (int k = 0; k < 7; k++)
                    if (e->mask >> k & 1) {
                        if (c) fputc(',', f);
                        if (e->nth) fprintf(f, "%d", e->nth);
                        fputs(D[k], f);
                        c = true;
                    }
            }
            if (e->until) fprintf(f, ";UNTIL=%s", e->all ? stamp(e->until, 0, true) : stamp(e->until, 1439, false));
            fputs("\r\n", f);
        }
        for (int k = 0; k < e->nskip; k++) fprintf(f, "EXDATE%s:%s\r\n", v, stamp(e->skip[k], e->from, e->all));
        if (e->col) fprintf(f, "X-AURA-COLOR:%d\r\n", e->col);
        if (e->remind >= 0)
            fprintf(f, "BEGIN:VALARM\r\nACTION:DISPLAY\r\nDESCRIPTION:Reminder\r\nTRIGGER:-PT%dM\r\nEND:VALARM\r\n",
                e->remind);
        fputs("END:VEVENT\r\n", f);
    }
    fputs("END:VCALENDAR\r\n", f);
    if (fclose(f) || rename(tmp, path)) return -1;
    return 0;
}

static void reminders(void) {  // those of the next 400 days, for the desktop
    char p[PATH_MAX], tmp[PATH_MAX + 8];
    snprintf(p, sizeof(p), "%s/.config/aura/reminders", home_dir());
    snprintf(tmp, sizeof(tmp), "%s.new", p);
    FILE *f = fopen(tmp, "we");
    if (!f) return;
    time_t now = time(NULL);
    int d0 = now_day(NULL), n = 0;
    for (int i = 0; i < nv; i++)
        if (V[i].remind >= 0)
            for (int d = d0 - 1; d < d0 + 400 + V[i].remind / 1440 && n < 3000; d++) {
                if (d < V[i].day || !starts(&V[i], d)) continue;
                time_t t = moment(d, V[i].all ? 9 * 60 : V[i].from), r = t - V[i].remind * 60;
                if (r <= now) continue;
                char s[200];
                snprintf(s, sizeof(s), "%.190s", V[i].title);
                for (char *q = s; *q; q++)
                    if ((u8)*q < 32) *q = ' ';
                char pl[200];
                snprintf(pl, sizeof(pl), "%.190s", V[i].place);
                for (char *q = pl; *q; q++)
                    if ((u8)*q < 32) *q = ' ';
                fprintf(f, "%ld\t%s\t%s%s%s%s\n", (long)r, s, V[i].remind >= 1440 || V[i].all ? day_str(d) : "",
                    V[i].all                  ? ""
                        : V[i].remind >= 1440 ? ", "
                                              : "",
                    V[i].all ? "" : hm(V[i].from), *pl ? sfmt(", %s", pl) : "");
                n++;
                if (!V[i].rep) break;
            }
    if (!fclose(f)) rename(tmp, p);
}

static void store(void) {
    mkdirs(sfmt("%s/.config/aura", home_dir()));
    if (ics_write(file_)) say(sfmt("The calendar could not be saved: %s", strerror(errno)), true);
    reminders();
}

// ---- the dialog for an event --------------------------------------------------------------------
static struct {
    bool open, fresh;
    int all, i, day, start, rep, every, remind, col, span_, until;
    char title[200], place[200], notes[1000], from[12], to[12], days[8];
} D_;

static const int RM[] = { -1, 0, 5, 15, 30, 60, 120, 1440, 2880, 10080 };

static bool time_in(const char *s, int *m) {
    int h, k = 0;
    char c = 0;
    int n = sscanf(s, "%d%*[:.]%d %c", &h, &k, &c);
    if (n < 2) {
        k = 0;
        if (sscanf(s, "%d %c", &h, &c) < 1) return false;
        if (h > 99) k = h % 100, h /= 100;
    }
    if ((c | 32) == 'p' && h < 12) h += 12;
    if ((c | 32) == 'a' && h == 12) h = 0;
    if (h < 0 || h > 23 || k < 0 || k > 59) return false;
    *m = h * 60 + k;
    return true;
}

static void ev_new(int day, int from, int to) {
    memset(&D_, 0, sizeof(D_));
    D_.open = D_.fresh = true;
    D_.i = -1;
    D_.day = D_.start = day;
    D_.remind = 3;
    D_.every = 1;
    if (from < 0) {
        int m;
        now_day(&m);
        from = MIN((m / 60 + 1) * 60, 22 * 60);
        to = from + 60;
    }
    snprintf(D_.from, sizeof(D_.from), "%s", hm(from));
    snprintf(D_.to, sizeof(D_.to), "%s", hm(to));
    strcpy(D_.days, "1");
}

static void ev_edit(struct on o) {
    struct ev_ *e = o.e;
    memset(&D_, 0, sizeof(D_));
    D_.open = D_.fresh = true;
    D_.i = e - V;
    D_.day = e->day;
    D_.start = o.start;
    D_.all = e->all;
    D_.rep = e->rep;
    D_.every = MAX(1, e->every);
    D_.until = e->until;
    D_.col = e->col;
    for (int i = 0; i < LEN(RM); i++)
        if (RM[i] == e->remind) D_.remind = i;
        else if (e->remind > RM[i]) D_.remind = i;
    snprintf(D_.title, sizeof(D_.title), "%s", e->title);
    snprintf(D_.place, sizeof(D_.place), "%s", e->place);
    snprintf(D_.notes, sizeof(D_.notes), "%s", e->notes);
    snprintf(D_.from, sizeof(D_.from), "%s", hm(e->from));
    snprintf(D_.to, sizeof(D_.to), "%s", hm(e->to));
    snprintf(D_.days, sizeof(D_.days), "%d", e->days + 1);
}

// a small month; the day that was clicked or INT_MIN
static int mini(struct ui *u, struct rect r, int *month, int sel) {
    int y, m, d, hit = INT_MIN;
    from_day(*month, &y, &m, &d);
    int first = to_day(y, m, 1);
    struct rect h = cut_top(&r, 28);
    if (icon_button(u, cut_left(&h, 28), "chevron-left", "", 0)) *month = first - 1;
    if (icon_button(u, cut_right(&h, 28), "chevron-right", "", 0)) *month = first + 32;
    text_in(u->c, h, A_CENTER, F_MED, T.fs, sfmt("%s %d", MN[m - 1], y), T.text);
    float w = r.w / 7, k = MIN(w, (r.h - 18) / 6);
    for (int i = 0; i < 7; i++)
        text_in(u->c, R(r.x + i * w, r.y, w, 18), A_CENTER, F_REG, 10.5f, sfmt("%.2s", WD[(i + 1) % 7]), T.faint);
    int g = first - (wday(first) + 6) % 7;
    for (int i = 0; i < 42; i++) {
        int q = g + i, yy, mm, dd;
        from_day(q, &yy, &mm, &dd);
        struct rect c = center(R(r.x + i % 7 * w, r.y + 18 + i / 7 * k, w, k), MIN(w, k) - 2, MIN(w, k) - 2);
        int f = ui_hit(u, ui_id(u, "mini", i, 0), c);
        if (q == sel) round_fill(u->c, c, c.w / 2, T.accent);
        else if (f & H_HOVER) round_fill(u->c, c, c.w / 2, T.hover);
        if (q == today_ && q != sel) round_line(u->c, c, c.w / 2, 1, T.accent);
        text_in(u->c, c, A_CENTER, q == sel ? F_MED : F_REG, 11.5f, sfmt("%d", dd),
            q == sel      ? T.on_accent
                : mm == m ? T.text
                          : T.faint);
        if (f & H_CLICK) hit = q;
    }
    return hit;
}

static void field(struct ui *u, struct rect *r, const char *name, struct rect *c) {
    *c = cut_top(r, 34);
    cut_top(r, 8);
    text_in(u->c, cut_left(c, 78), A_LEFT, F_REG, T.fs, name, T.dim);
}

static void dialog(struct ui *u) {
    static int month;
    static int bad;
    if (D_.fresh) {
        month = D_.day;
        bad = 0;
    }
    struct rect m = modal(u, 680, 496, D_.i < 0 ? "New event" : "Event"), f = cut_bottom(&m, 36), c;
    cut_bottom(&m, 10);
    struct rect s = cut_right(&m, 226);
    cut_right(&m, 22);
    textbox(u, cut_top(&m, 38), D_.title, sizeof(D_.title), "What?", E_LARGE | E_FOCUS);
    cut_top(&m, 10);
    field(u, &m, "All day", &c);
    toggle(u, center(cut_left(&c, 48), 44, 24), &D_.all);
    cut_left(&c, 16);
    text_in(u->c, cut_left(&c, 46), A_LEFT, F_REG, T.fs, "Days", T.dim);
    textbox(u, cut_left(&c, 54), D_.days, sizeof(D_.days), "1", E_NUMBER | E_CENTER);
    field(u, &m, "Time", &c);
    if (D_.all) text_in(u->c, c, A_LEFT, F_REG, T.fs, "The whole day", T.faint);
    else {
        textbox(u, cut_left(&c, 92), D_.from, sizeof(D_.from), "09:00", E_CENTER);
        text_in(u->c, cut_left(&c, 28), A_CENTER, F_REG, T.fs, "to", T.dim);
        textbox(u, cut_left(&c, 92), D_.to, sizeof(D_.to), "10:00", E_CENTER);
    }
    field(u, &m, "Where", &c);
    textbox(u, c, D_.place, sizeof(D_.place), "", 0);
    field(u, &m, "Repeat", &c);
    dropdown(u, D_.rep ? cut_left(&c, 132) : c, "Never|Every day|Every week|Every month|Every year", &D_.rep);
    if (D_.rep) {
        cut_left(&c, 10);
        static const char *const U[] = { "", "day", "week", "month", "year" };
        text_in(u->c, cut_left(&c, 44), A_LEFT, F_REG, T.fs, "every", T.dim);
        static char ev[8];
        if (D_.fresh) snprintf(ev, sizeof(ev), "%d", D_.every);
        if (!*ev || D_.fresh) snprintf(ev, sizeof(ev), "%d", MAX(1, D_.every));
        textbox(u, cut_left(&c, 42), ev, sizeof(ev), "1", E_NUMBER | E_CENTER);
        D_.every = CLAMP(atoi(ev), 1, 999);
        text_in(u->c, R(c.x + 8, c.y, 70, c.h), A_LEFT, F_REG, T.fs, sfmt("%s%s", U[D_.rep], D_.every > 1 ? "s" : ""),
            T.dim);
    }
    field(u, &m, "Remind me", &c);
    dropdown(u, c,
        "Never|When it starts|5 minutes before|15 minutes before|30 minutes before|1 hour before|2 hours before|1 day before|2 days before|1 week before",
        &D_.remind);
    field(u, &m, "Notes", &c);
    textbox(u, c, D_.notes, sizeof(D_.notes), "", 0);
    field(u, &m, "Colour", &c);
    for (int i = 0; i < LEN(COLS); i++) {
        struct rect k = center(cut_left(&c, 34), 24, 24);
        if (ui_hit(u, ui_id(u, "col", i, 0), k) & H_CLICK) D_.col = i;
        disc(u->c, k.x + 12, k.y + 12, 10, RGB(COLS[i]));
        if (D_.col == i) arc(u->c, k.x + 12, k.y + 12, 13, 0, 6.2832f, 2, T.text);
    }
    text_in(u->c, cut_top(&s, 20), A_CENTER, F_MED, T.fs - 0.5f, day_str(D_.day), T.text);
    cut_top(&s, 6);
    int h = mini(u, cut_top(&s, 218), &month, D_.day);
    if (h != INT_MIN) {
        D_.start += h - D_.day;
        D_.day = h;
    }
    cut_top(&s, 8);
    if (D_.rep) {
        text_in(u->c, cut_top(&s, 20), A_LEFT, F_REG, T.fs,
            D_.until ? sfmt("Until %s", strchr(day_str(D_.until), ' ') + 1) : "Goes on for ever", T.dim);
        static bool pick;
        struct rect b = cut_top(&s, 30);
        if (button(u, cut_left(&b, 104), D_.until ? "Never ends" : "Set an end", B_SMALL)) {
            if (D_.until) D_.until = 0;
            else pick = true;
        }
        if (pick) {
            struct rect p = modal(u, 300, 330, "The last day"), q = cut_bottom(&p, 34);
            static int mo;
            if (!mo) mo = MAX(D_.day, cur);
            int k = mini(u, p, &mo, D_.until);
            if (k != INT_MIN) {
                D_.until = MAX(k, D_.day);
                pick = false;
                mo = 0;
            }
            if (button(u, cut_right(&q, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) pick = false, mo = 0;
            modal_end(u);
        }
    }
    if (bad && bad != 9)
        text_in(u->c, R(f.x + 200, f.y, 230, 36), A_LEFT, F_REG, T.fs, "Please check the time.", T.bad);
    D_.fresh = false;
    bool ok = button(u, cut_right(&f, 92), "Save", B_PRIMARY) || ui_accept(u);
    cut_right(&f, 8);
    if (button(u, cut_right(&f, 92), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) D_.open = false;
    if (ok) {
        int a = 0, b = 0;
        if (!D_.all && (!time_in(D_.from, &a) || !time_in(D_.to, &b))) bad = 1;
        else {
            int ds = CLAMP(atoi(D_.days), 1, 366) - 1;
            if (!D_.all && b < a && !ds) ds = 1;
            if (!*D_.title) strcpy(D_.title, "Event");
            struct ev_ n = { .title = strdup(D_.title),
                .place = strdup(D_.place),
                .notes = strdup(D_.notes),
                .day = D_.day,
                .from = a,
                .to = b,
                .days = ds,
                .all = D_.all,
                .rep = D_.rep,
                .every = D_.every,
                .until = D_.rep ? D_.until : 0,
                .remind = RM[D_.remind],
                .col = D_.col };
            if (D_.i >= 0) {
                struct ev_ *e = &V[D_.i];
                n.uid = strdup(e->uid);
                if (e->rep == n.rep) {
                    n.nth = e->nth;
                    if (e->day == n.day) n.mask = e->mask;
                    n.nskip = e->nskip;
                    n.skip = e->skip;
                    e->skip = NULL;
                }
                ev_free(e);
                *e = n;
            } else {
                n.uid = new_uid();
                ev_add(n);
            }
            cur = D_.day;
            store();
            D_.open = false;
        }
    }
    static bool ask;
    if (D_.i >= 0 && D_.open && button(u, cut_left(&f, 92), "trash|Delete", 0)) {
        if (V[D_.i].rep) ask = true;
        else {
            ev_free(&V[D_.i]);
            memmove(V + D_.i, V + D_.i + 1, (nv - D_.i - 1) * sizeof(*V));
            nv--;
            store();
            D_.open = false;
        }
    }
    if (ask) {
        struct rect p = modal(u, 400, 150, "This event repeats"), q = cut_bottom(&p, 34);
        text_in(u->c, p, A_LEFT, F_REG, T.fs, "Which ones should go away?", T.dim);
        if (button(u, cut_left(&q, 130), "Only this one", B_PRIMARY)) {
            struct ev_ *e = &V[D_.i];
            e->skip = realloc(e->skip, (e->nskip + 1) * sizeof(int));
            e->skip[e->nskip++] = D_.start;
            store();
            ask = D_.open = false;
        }
        cut_left(&q, 8);
        if (button(u, cut_left(&q, 90), "All", B_DANGER)) {
            ev_free(&V[D_.i]);
            memmove(V + D_.i, V + D_.i + 1, (nv - D_.i - 1) * sizeof(*V));
            nv--;
            store();
            ask = D_.open = false;
        }
        if (button(u, cut_right(&q, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) ask = false;
        modal_end(u);
    }
    modal_end(u);
}

// ---- views --------------------------------------------------------------------------------------
static bool chip(struct ui *u, struct rect r, struct on o, int day, bool time_) {  // an event in a line
    struct ev_ *e = o.e;
    color k = RGB(COLS[e->col]);
    int h = ui_hit(u, ui_id(u, e->uid, day, 0), r);
    bool solid = e->all || e->days;
    if (solid) round_fill(u->c, r, 5, alpha(k, h & H_HOVER ? 1 : 0.85f));
    else {
        if (h & H_HOVER) round_fill(u->c, r, 5, T.hover);
        disc(u->c, r.x + 7, r.y + r.h / 2, 3.2f, k);
    }
    struct rect t = R(r.x + (solid ? 7 : 14), r.y, r.w - (solid ? 10 : 16), r.h);
    if (time_ && !solid) {
        const char *s = hm(e->from);
        float w = text_w(F_REG, 11, s) + 5;
        text_in(u->c, R(t.x, t.y, w, t.h), A_LEFT, F_REG, 11, s, T.dim);
        t.x += w;
        t.w -= w;
    }
    text_in(u->c, t, A_LEFT, F_MED, 11.5f, e->title, solid ? 0xFFFFFFFF : T.text);
    if (h & H_HOVER) u->cursor = CUR_HAND;
    return h & H_CLICK;
}

static void month_view(struct ui *u, struct rect r) {
    int y, m, d;
    from_day(at, &y, &m, &d);
    int first = to_day(y, m, 1), g = first - (wday(first) + 6) % 7,
        rows = (wday(first) + 6) % 7 + mdays(y, m) > 35 ? 6 : 5;
    struct rect h = cut_top(&r, 26);
    float nw = r.w > 700 ? 26 : 0, w = (r.w - nw) / 7, k = r.h / rows;
    for (int i = 0; i < 7; i++)
        text_in(u->c, R(h.x + nw + i * w, h.y, w - 8, 26), A_RIGHT, F_REG, T.fs - 1.5f,
            w > 84 ? WD[(i + 1) % 7] : sfmt("%.3s", WD[(i + 1) % 7]), T.dim);
    struct on o[64];
    bool took = false;
    for (int j = 0; j < rows; j++) {
        if (nw) {
            int th = g + j * 7 + 3, yy, mm, dd;
            from_day(th, &yy, &mm, &dd);
            text_in(u->c, R(r.x, r.y + j * k + 5, nw - 4, 16), A_RIGHT, F_REG, 10,
                sfmt("%d", (th - to_day(yy, 1, 1)) / 7 + 1), T.faint);
        }
        for (int i = 0; i < 7; i++) {
            int q = g + j * 7 + i, yy, mm, dd;
            from_day(q, &yy, &mm, &dd);
            struct rect c = R(r.x + nw + i * w, r.y + j * k, w, k);
            int f = ui_hit(u, ui_id(u, "day", q, 0), c);
            if (q == cur) fill(u->c, c, alpha(T.accent, 0.10f));
            else if (i > 4) fill(u->c, c, alpha(T.text, 0.022f));
            fill(u->c, R(c.x, c.y, c.w, 1 / u->c->s), T.line);
            if (i) fill(u->c, R(c.x, c.y, 1 / u->c->s, c.h), T.line);
            struct rect n = R(c.x + c.w - 30, c.y + 4, 24, 20);
            if (q == today_) round_fill(u->c, n, 10, T.accent);
            text_in(u->c, n, A_CENTER, q == today_ ? F_BOLD : F_REG, 12, sfmt("%d", dd),
                q == today_   ? T.on_accent
                    : mm == m ? T.text
                              : T.faint);
            int cnt = on_day(q, o, LEN(o)), fit = MAX(0, (int)((k - 28) / 20));
            if (cnt > fit) fit = MAX(0, fit - 1);
            for (int e = 0; e < MIN(cnt, fit); e++)
                if (chip(u, R(c.x + 4, c.y + 27 + e * 20, c.w - 8, 18), o[e], q, w > 110)) {
                    ev_edit(o[e]);
                    took = true;
                }
            if (cnt > fit)
                text_in(u->c, R(c.x + 10, c.y + 27 + fit * 20, c.w - 14, 16), A_LEFT, F_REG, 11,
                    fit ? sfmt("%d more", cnt - fit) : sfmt("%d", cnt), T.dim);
            if (!took && f & (H_CLICK | H_DBL | H_RCLICK)) {
                cur = q;
                if (mm != m) at = q;
                if (f & (H_DBL | H_RCLICK)) ev_new(q, -1, 0);
            }
        }
    }
}

static void week_view(struct ui *u, struct rect r) {
    int g = at - (wday(at) + 6) % 7, now, td = now_day(&now);
    float tw = 50, w = (r.w - tw - 10) / 7;
    struct rect h = cut_top(&r, 44);
    struct on o[7][64];
    int n[7], most = 0;
    for (int i = 0; i < 7; i++) {
        n[i] = on_day(g + i, o[i], 64);
        int k = 0;
        while (k < n[i] && (o[i][k].e->all || o[i][k].e->days)) k++;
        most = MAX(most, k);
        int yy, mm, dd;
        from_day(g + i, &yy, &mm, &dd);
        struct rect c = R(h.x + tw + i * w, h.y, w, 44);
        text_in(u->c, R(c.x, c.y + 3, w, 14), A_CENTER, F_REG, 11, sfmt("%.3s", WD[(i + 1) % 7]), T.dim);
        struct rect q = center(R(c.x, c.y + 17, w, 24), 28, 22);
        if (g + i == td) round_fill(u->c, q, 11, T.accent);
        text_in(u->c, q, A_CENTER, F_BOLD, 14, sfmt("%d", dd), g + i == td ? T.on_accent : T.text);
        if (ui_hit(u, ui_id(u, "wd", i, 0), c) & H_CLICK) cur = g + i;
    }
    most = MIN(most, 6);
    struct rect a = cut_top(&r, most * 20 + 4);
    for (int i = 0; i < 7; i++)
        for (int k = 0; k < MIN(n[i], most); k++)
            if ((o[i][k].e->all || o[i][k].e->days) &&
                chip(u, R(a.x + tw + i * w + 2, a.y + k * 20, w - 4, 18), o[i][k], g + i, false))
                ev_edit(o[i][k]);
    fill(u->c, R(r.x, r.y, r.w, 1 / u->c->s), T.line);
    static bool was;
    if (!was) {
        was = true;
        sc[1].h = 24 * ev_h;
        sc[1].y = sc[1].to = 7 * ev_h;
    }
    struct rect c = scroll_begin(u, r, &sc[1]);
    static int dd_ = -1, d0;
    bool took = false;
    for (int i = 0; i < 24; i++) {
        text_in(u->c, R(c.x, c.y + i * ev_h - 8, tw - 8, 16), A_RIGHT, F_REG, 10.5f,
            i ? P.clock24 ? sfmt("%02d:00", i) : sfmt("%d %s", (i + 11) % 12 + 1, i < 12 ? "AM" : "PM") : "", T.faint);
        fill(u->c, R(c.x + tw, c.y + i * ev_h, c.w - tw - 10, 1 / u->c->s), T.line);
    }
    for (int i = 0; i <= 7; i++) fill(u->c, R(c.x + tw + i * w, r.y, 1 / u->c->s, r.h), T.line);
    for (int i = 0; i < 7; i++) {
        struct rect k = R(c.x + tw + i * w, c.y, w, 24 * ev_h);
        int f = ui_hit(u, ui_id(u, "col", i, 1), k);
        int mi = CLAMP((int)((u->my - c.y) / ev_h * 4), 0, 95) * 15;
        if (f & H_PRESS) {
            dd_ = i;
            d0 = mi;
        }
        if (dd_ == i && f & H_DOWN) {
            int a_ = MIN(d0, mi), b = MAX(d0, mi) + 15;
            if (mi != d0) {
                round_fill(
                    u->c, R(k.x + 2, c.y + a_ / 60.f * ev_h, w - 4, (b - a_) / 60.f * ev_h), 6, alpha(T.accent, 0.45f));
                text_in(u->c, R(k.x + 8, c.y + a_ / 60.f * ev_h + 3, w, 14), A_LEFT, F_MED, 11,
                    sfmt("%s to %s", hm(a_), hm(b)), T.text);
            }
        }
        int ends[64][2], colm[64], groups[64], nk = 0, open_[8];
        memset(open_, 0, sizeof(open_));
        int gs = 0, gend = 0, width = 0;
        struct on *ev[64];
        for (int e = 0; e < n[i]; e++) {
            if (o[i][e].e->all || o[i][e].e->days) continue;
            ev[nk] = &o[i][e];
            ends[nk][0] = o[i][e].e->from;
            ends[nk][1] = MAX(o[i][e].e->to, o[i][e].e->from + 25);
            if (nk && ends[nk][0] >= gend) {
                for (int z = gs; z < nk; z++) groups[z] = width;
                gs = nk;
                width = 0;
                memset(open_, 0, sizeof(open_));
            }
            int s = 0;
            while (s < 7 && open_[s] > ends[nk][0]) s++;
            colm[nk] = s;
            open_[s] = ends[nk][1];
            width = MAX(width, s + 1);
            gend = MAX(gend, ends[nk][1]);
            nk++;
        }
        for (int z = gs; z < nk; z++) groups[z] = width;
        for (int e = 0; e < nk; e++) {
            float q = (w - 6) / groups[e];
            struct rect b = R(k.x + 3 + colm[e] * q, c.y + ends[e][0] / 60.f * ev_h + 1, q - 2,
                (ends[e][1] - ends[e][0]) / 60.f * ev_h - 2);
            color col = RGB(COLS[ev[e]->e->col]);
            int z = ui_hit(u, ui_id(u, ev[e]->e->uid, i, 2), b);
            round_fill(u->c, b, 6, alpha(mix(col, T.bg, 0.25f), z & H_HOVER ? 1 : 0.92f));
            round_fill(u->c, R(b.x, b.y, 3.5f, b.h), 1.7f, col);
            struct box cl = clip_to(u->c, b);
            if (b.h > 56)
                text_wrap(
                    u->c, R(b.x + 8, b.y + 3, b.w - 10, b.h - 20), A_LEFT, F_MED, 11.5f, ev[e]->e->title, 0xFFFFFFFF);
            else
                text_in(u->c, R(b.x + 8, b.y + 2, b.w - 10, MIN(17, b.h - 3)), A_LEFT, F_MED, 11.5f, ev[e]->e->title,
                    0xFFFFFFFF);
            if (b.h > 34)
                text_in(u->c, R(b.x + 8, b.y + b.h - 17, b.w - 10, 14), A_LEFT, F_REG, 10.5f,
                    sfmt("%s to %s", hm(ev[e]->e->from), hm(ev[e]->e->to)), 0xD0FFFFFF);
            u->c->clip = cl;
            if (z & H_CLICK) {
                ev_edit(*ev[e]);
                took = true;
            }
            if (z & H_PRESS) dd_ = -1;
        }
        if (!took && dd_ == i && !u->down) {
            cur = g + i;
            int a_ = MIN(d0, mi), b = MAX(d0, mi) + 15;
            if (mi != d0) ev_new(g + i, a_, b);
            else if (f & H_DBL) ev_new(g + i, d0 / 60 * 60, d0 / 60 * 60 + 60);
            dd_ = -1;
        }
        if (g + i == td) {
            float y = c.y + now / 60.f * ev_h;
            disc(u->c, k.x, y, 4, T.bad);
            fill(u->c, R(k.x, y - 0.75f, w, 1.5f), T.bad);
        }
    }
    scroll_end(u, r, &sc[1], 24 * ev_h + 8);
}

static void list_view(struct ui *u, struct rect r) {
    struct rect c = scroll_begin(u, r, &sc[2]);
    float y = c.y + 6;
    int shown = 0;
    struct on o[64];
    for (int d = today_; d < today_ + 366 && shown < 200; d++) {
        int n = on_day(d, o, 64);
        bool head = false;
        for (int i = 0; i < n; i++) {
            struct ev_ *e = o[i].e;
            if (*query && !strcasestr(e->title, query) && !strcasestr(e->place, query) && !strcasestr(e->notes, query))
                continue;
            if (!head) {
                head = true;
                text_in(u->c, R(c.x + 22, y + 6, c.w, 22), A_LEFT, F_BOLD, T.fs,
                    d == today_           ? sfmt("Today, %s", strchr(day_str(d), ' ') + 1)
                        : d == today_ + 1 ? sfmt("Tomorrow, %s", strchr(day_str(d), ' ') + 1)
                                          : day_str(d),
                    d == today_ ? T.accent : T.text);
                y += 32;
            }
            struct rect k = R(c.x + 16, y, c.w - 36, 48);
            y += 52;
            shown++;
            if (k.y > r.y + r.h || k.y + 48 < r.y) continue;
            int h = list_row(u, k, (void *)(size_t)(d * 100l + i + 1), false);
            round_fill(u->c, R(k.x + 6, k.y + 8, 4, 32), 2, RGB(COLS[e->col]));
            text_in(u->c, R(k.x + 20, k.y, 130, 48), A_LEFT, F_REG, T.fs,
                e->all || e->days      ? "All day"
                    : e->from == e->to ? hm(e->from)
                                       : sfmt("%s to %s", hm(e->from), hm(e->to)),
                T.dim);
            bool two = *e->place || *e->notes;
            text_in(u->c, R(k.x + 154, k.y + (two ? 6 : 0), k.w - 164, two ? 18 : 48), A_LEFT, F_MED, T.fs, e->title,
                T.text);
            if (two)
                text_in(u->c, R(k.x + 154, k.y + 25, k.w - 164, 16), A_LEFT, F_REG, T.fs - 1.5f,
                    *e->place ? e->place : e->notes, T.dim);
            if (h & H_CLICK) ev_edit(o[i]);
        }
    }
    scroll_end(u, r, &sc[2], y - c.y + 10);
    if (!shown)
        empty_state(u, r, "calendar", *query ? "Nothing found" : "Nothing planned",
            *query ? "Only the next 12 months are searched." : "Double-click a day to add an event.");
}

static struct picker pick;
static char import_[PATH_MAX];
static int before_;

static void import_file(const char *p) {
    before_ = nv;
    int n = ics_read(p);
    if (n < 0) say("This is not a calendar file.", true);
    else {
        store();
        say(sfmt(n == 1 ? "1 event was added" : "%d events were added", n), false);
        if (nv > before_) { cur = at = V[nv - 1].day; }
    }
}

static void frame(struct ui *u, void *data) {
    (void)data;
    int min;
    today_ = now_day(&min);
    if (u->dropped) import_file(u->dropped);
    struct rect b, r = header_bar(u, 46, &b);
    int y, m, d;
    from_day(at, &y, &m, &d);
    b = center(b, b.w, 32);
    if (button(u, cut_left(&b, 66), "Today", 0) || ui_key(u, 0, 'T')) at = cur = today_;
    cut_left(&b, 6);
    int step = 0;
    if (icon_button(u, cut_left(&b, 32), "chevron-left", "Back (Page Up)", 0) || ui_key(u, 0, KEY_PGUP)) step = -1;
    if (icon_button(u, cut_left(&b, 32), "chevron-right", "On (Page Down)", 0) || ui_key(u, 0, KEY_PGDN)) step = 1;
    if (step) {
        if (view == 1) at += 7 * step;
        else {
            m += step;
            if (m < 1) m = 12, y--;
            if (m > 12) m = 1, y++;
            at = to_day(y, m, 1);
        }
        cur = at;
        from_day(at, &y, &m, &d);
    }
    cut_left(&b, 8);
    if (icon_button(u, cut_right(&b, 32), "menu", "More", 0)) menu_open(u, "cal");
    cut_right(&b, 4);
    if (button(u, cut_right(&b, 76), "plus|New", B_PRIMARY) || ui_key(u, 0, 'N') || ui_key(u, M_CTRL, 'N'))
        ev_new(cur, -1, 0);
    cut_right(&b, 8);
    segmented(u, cut_right(&b, 190), "Month|Week|List", &view);
    cut_right(&b, 8);
    if (view == 2)
        textbox(u, cut_left(&b, MIN(b.w, 240)), query, sizeof(query), "Search", ui_key(u, M_CTRL, 'F') ? E_FOCUS : 0);
    else
        text_in(u->c, b, A_LEFT, F_BOLD, 16, b.w < 160 ? sfmt("%.3s %d", MN[m - 1], y) : sfmt("%s %d", MN[m - 1], y),
            T.text);
    int k = menu(u, "cal", "folder-open:Add events from a file…|save:Save everything as a file…");
    if (k == 0) pick = (struct picker){ .open = true, .exts = "ics", .title = "Add events from a file" };
    if (k == 1) {
        pick = (struct picker){ .open = true, .save = true, .exts = "ics", .title = "Save the calendar" };
        strcpy(pick.name, "calendar.ics");
    }
    bool typing = u->was_typing || D_.open;
    if (!typing && view != 2) {
        int dx = ui_key(u, 0, KEY_RIGHT) - ui_key(u, 0, KEY_LEFT) +
            7 * (view ? 0 : ui_key(u, 0, KEY_DOWN) - ui_key(u, 0, KEY_UP));
        if (dx) {
            cur += dx;
            at = cur;
        }
        if (ui_key(u, 0, KEY_ENTER)) ev_new(cur, -1, 0);
    }
    if (view == 0) month_view(u, r);
    else if (view == 1) week_view(u, r);
    else list_view(u, r);
    if (D_.open) dialog(u);
    if (filepick(u, &pick)) {
        if (!pick.save) import_file(pick.path);
        else {
            char p[PATH_MAX];
            snprintf(p, sizeof(p) - 5, "%s", pick.path);
            if (!ext_in(p, "ics")) strcat(p, ".ics");
            if (ics_write(p)) say(strerror(errno), true);
            else say(sfmt("Saved as “%s”", base_name(p)), false);
        }
    }
    if (*import_) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s", import_);
        *import_ = 0;
        import_file(p);
    }
    ui_wake(u, 60 - time(NULL) % 60 + 0.5);
    say_frame(u);
}

static int agenda(int days, const char *file) {  // for the terminal: calendar --agenda [DAYS] [FILE]
    if (ics_read(file ? file : file_) < 0 && file) {
        fprintf(stderr, "calendar: %s is not a calendar file\n", file);
        return 1;
    }
    struct on o[64];
    const char *t = getenv("AURA_TODAY");
    int d0 = t ? atoi(t) : now_day(NULL);
    for (int d = d0; d < d0 + days; d++) {
        int n = on_day(d, o, 64);
        for (int i = 0; i < n; i++) {
            struct ev_ *e = o[i].e;
            int y, m, k;
            from_day(d, &y, &m, &k);
            if (e->all || e->days) printf("%04d-%02d-%02d %.3s  all day      %s\n", y, m, k, WD[wday(d)], e->title);
            else {
                printf("%04d-%02d-%02d %.3s  %02d:%02d-%02d:%02d  %s\n", y, m, k, WD[wday(d)], e->from / 60,
                    e->from % 60, e->to / 60, e->to % 60, e->title);
            }
        }
    }
    return 0;
}

int app_calendar(int argc, char **argv) {
    prefs_load();
    snprintf(file_, sizeof(file_), "%s/.config/aura/calendar.ics", home_dir());
    if (argc > 1 && !strcmp(argv[1], "--agenda"))
        return agenda(argc > 2 ? atoi(argv[2]) : 14, argc > 3 ? argv[3] : NULL);
    ics_read(file_);
    at = cur = today_ = now_day(NULL);
    if (nv) reminders();
    if (argc > 1) snprintf(import_, sizeof(import_), "%s", argv[1]);
    win = win_open("Calendar", "calendar", 940, 640, 0, frame, NULL);
    return app_run();
}
