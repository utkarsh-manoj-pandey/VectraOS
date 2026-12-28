// SPDX-License-Identifier: GPL-3.0-or-later
// Counting with days: used by Calendar and Vectra Wellbeing.
#include "days.h"

const char *const WD[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" },
                  *const MN[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September",
                      "October", "November", "December" };

int to_day(int y, int m, int d) {
    y -= m <= 2;
    int e = (y >= 0 ? y : y - 399) / 400;
    unsigned o = y - e * 400, q = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return e * 146097 + (int)(o * 365 + o / 4 - o / 100 + q) - 719468;
}

void from_day(int z, int *y, int *m, int *d) {
    z += 719468;
    int e = (z >= 0 ? z : z - 146096) / 146097;
    unsigned o = z - e * 146097, a = (o - o / 1460 + o / 36524 - o / 146096) / 365, q = o - (365 * a + a / 4 - a / 100),
             p = (5 * q + 2) / 153;
    *d = q - (153 * p + 2) / 5 + 1;
    *m = p < 10 ? p + 3 : p - 9;
    *y = (int)a + e * 400 + (*m <= 2);
}

int wday(int d) { return ((d + 4) % 7 + 7) % 7; }
int mdays(int y, int m) { return to_day(m == 12 ? y + 1 : y, m == 12 ? 1 : m + 1, 1) - to_day(y, m, 1); }

int now_day(int *min) {
    time_t t = time(NULL);
    struct tm m = *localtime(&t);
    if (min) *min = m.tm_hour * 60 + m.tm_min;
    return to_day(m.tm_year + 1900, m.tm_mon + 1, m.tm_mday);
}

time_t moment(int day, int min) {
    struct tm t = { .tm_isdst = -1, .tm_min = min };
    from_day(day, &t.tm_year, &t.tm_mon, &t.tm_mday);
    t.tm_year -= 1900;
    t.tm_mon--;
    return mktime(&t);
}

const char *hm(int m) {
    return P.clock24 ? sfmt("%02d:%02d", m / 60 % 24, m % 60)
                     : sfmt("%d:%02d %s", (m / 60 + 11) % 12 + 1, m % 60, m / 60 % 24 < 12 ? "AM" : "PM");
}

const char *day_str(int d) {
    int y, m, k;
    from_day(d, &y, &m, &k);
    return sfmt("%s, %d %s %d", WD[wday(d)], k, MN[m - 1], y);
}
