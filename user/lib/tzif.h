// SPDX-License-Identifier: GPL-3.0-or-later
// Makes /etc/localtime out of a POSIX time zone rule such as "CET-1CEST,M3.5.0,M10.5.0/3": a TZif file (RFC 8536) whose
// only transition lies in 1901, so that readers use the rule in its last line for every date.
#pragma once
#include <ctype.h>
#include <stdio.h>
#include <string.h>

// a name: three letters or more, or signs, letters and digits between < and >
static inline int tz_name(const char **p) {
    const char *s = *p;
    if (*s != '<') {
        while (isalpha((unsigned char)*s)) s++;
        if (s - *p < 3) return 0;
        *p = s;
        return 1;
    }
    while (isalnum((unsigned char)*++s) || *s == '+' || *s == '-') {}
    if (*s != '>' || s - *p < 4) return 0;
    *p = s + 1;
    return 1;
}

// [+-]hours[:minutes[:seconds]]
static inline int tz_time(const char **p, int hours) {
    const char *s = *p + (**p == '+' || **p == '-');
    for (int part = 0; part < 3; part++) {
        if (part && *s++ != ':') {
            s--;
            break;
        }
        int v = 0, n = 0;
        while (isdigit((unsigned char)*s) && n++ < 3) v = v * 10 + *s++ - '0';
        if (!n || v > (part ? 59 : hours)) return 0;
    }
    *p = s;
    return 1;
}

// a day of the year: Mmonth.week.weekday, Jday or day; then perhaps /time
static inline int tz_day(const char **p) {
    const char *s = *p;
    int m, w, d, n = 0;
    if (*s == 'M') {
        if (sscanf(s, "M%2d.%1d.%1d%n", &m, &w, &d, &n) != 3 || m < 1 || m > 12 || w < 1 || w > 5 || d < 0 || d > 6)
            return 0;
    } else if (sscanf(s, *s == 'J' ? "J%3d%n" : "%3d%n", &d, &n) != 1 || d < (*s == 'J') || d > 365) return 0;
    s += n;
    if (*s == '/' && (s++, !tz_time(&s, 167))) return 0;
    *p = s;
    return 1;
}

static inline int tz_ok(const char *r) {  // NAMEoffset[NAME[offset][,day,day]]
    if (!tz_name(&r) || !tz_time(&r, 24)) return 0;
    if (!*r) return 1;
    if (!tz_name(&r) || (*r && *r != ',' && !tz_time(&r, 24))) return 0;
    return !*r || (*r++ == ',' && tz_day(&r) && *r++ == ',' && tz_day(&r) && !*r);
}

static inline int tzif_make(const char *rule, unsigned char *o, int max) {
    size_t l = strlen(rule);
    if (l > 90 || max < 256 || !tz_ok(rule)) return -1;
    // version 1 part: one type, one character
    memset(o, 0, 256);
    unsigned char *p = o;
    memcpy(p, "TZif2", 5);
    p[39] = 1;
    p[43] = 1;
    p += 44 + 7;
    memcpy(p, "TZif2", 5);
    p[35] = 1;
    p[39] = 1;
    p[43] = 4;
    p += 44;
    memset(p, 0xFF, 4);
    p[4] = 0x80;
    p += 8 + 1;
    p += 6;
    memcpy(p, "UTC", 4);
    p += 4;
    *p++ = '\n';
    memcpy(p, rule, l);
    p += l;
    *p++ = '\n';
    return p - o;
}
