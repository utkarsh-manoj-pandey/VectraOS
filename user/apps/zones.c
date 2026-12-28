// SPDX-License-Identifier: GPL-3.0-or-later
// Cities and their time zones as POSIX rules, for the Settings app, the installer and the clock.
#include "apps.h"
#include "zones.h"
const struct zone zones[] = { ZONES };
const int nzones = LEN(zones);

struct tm zone_time(const char *tz, time_t t) {
    char old[96];
    const char *o = getenv("TZ");
    snprintf(old, sizeof(old), "%s", o ? o : "");
    setenv("TZ", tz, 1);
    tzset();
    struct tm m;
    localtime_r(&t, &m);
    if (o) setenv("TZ", old, 1);
    else unsetenv("TZ");
    tzset();
    return m;
}

const char *zone_offset(const struct tm *m) {
    long o = m->tm_gmtoff / 60;
    long a = labs(o);
    return sfmt(a % 60 ? "UTC%c%ld:%02ld" : "UTC%c%ld", o < 0 ? '-' : '+', a / 60, a % 60);
}

// search field and list; the chosen entry or -1
int zone_list(struct ui *u, struct rect r, struct scroll *sc, char *query, int qsize, const char *current) {
    int hit = -1, first = -1, tb = textbox(u, cut_top(&r, 34), query, qsize, "Search for a city or country", E_FOCUS);
    if (tb == 1) sc->to = 0;
    cut_top(&r, 6);
    struct rect c = scroll_begin(u, r, sc);
    int n = 0;
    time_t t = time(NULL);
    for (int i = 0; i < nzones; i++) {
        if (*query && !strcasestr(zones[i].city, query) && !strcasestr(zones[i].country, query)) continue;
        if (first < 0) first = i;
        struct rect w = R(c.x, c.y + n++ * 36, c.w - 14, 34);
        if (w.y > r.y + r.h || w.y + 36 < r.y) continue;
        bool on = current && !strcmp(current, zones[i].city);
        struct tm m = zone_time(zones[i].tz, t);
        if (list_row(u, w, &zones[i], on) & H_CLICK) hit = i;
        float tw = text_w(F_MED, T.fs, zones[i].city);
        text_in(u->c, R(w.x + 10, w.y, w.w - 120, 34), A_LEFT, F_MED, T.fs, zones[i].city, T.text);
        text_in(u->c, R(w.x + 18 + tw, w.y, w.w - 140 - tw, 34), A_LEFT, F_REG, T.fs - 1, zones[i].country, T.dim);
        text_in(u->c, R(w.x + w.w - 130, w.y, 120, 34), A_RIGHT, F_REG, T.fs - 1,
            sfmt("%02d:%02d   %s", m.tm_hour, m.tm_min, zone_offset(&m)), T.dim);
    }
    scroll_end(u, r, sc, n * 36);
    if (!n) caption(u, R(r.x, r.y + 20, r.w, 20), "No city with this name. Choose one nearby.", A_CENTER);
    if (tb == 2 && *query) hit = first;  // Enter takes the first one
    return hit;
}
