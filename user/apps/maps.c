// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Maps, the window: the map with its pins and ways, and the panel for searching, saved places and routes.
// Tiles, questions and files are in mapcore.c.
#include "maps.h"

enum { FOUND = 60, SAVED = 200, RECENT = 12, STOPS = 7, WAYS = 3 };
enum { Q_FIND, Q_NEAR, Q_HERE, Q_WAY, NQ };
enum { P_FIND, P_ROUTE };
enum { K_FOUND, K_SAVED, K_PIN, K_STOP };

struct stop {
    char text[140];
    bool set;
    double x, y;
};

static struct {
    struct win *win;
    double x, y, z;  // the middle and how near; at zoom 0 the world is 256 pixels wide
    float w, h;      // the map on the screen
    int fly;         // 1: on the way to another place, 2: getting nearer around one point
    double x0, y0, z0, x1, y1, z1, t0;
    float ax, ay;  // 2: this point stays, from the middle
    double wx, wy;
    bool drag, held;
    float px, py;
    double gx, gy;  // the point of the world that was taken with the mouse
    double last;

    int style, night, side, mode;
    char q[200], title[160];
    struct place *found;
    int nfound, sel, hover;  // sel: the card shows C
    struct place c;
    int ckind;
    struct place saved[SAVED], recent[RECENT];
    int nsaved, nrecent;

    struct stop s[STOPS];
    int ns, field, how;  // field: which stop is being looked for, -1 none
    struct line way[WAYS], file;
    int nway, wsel, step;
    bool first;  // from the command line: take the first place that is found

    bool rule;
    double r[400];
    int nr;
    double mx, my;  // where the menu was opened
    struct scroll sc, sc2;
    bool dirty;
} M = { .sel = -1, .hover = -1, .field = -1, .ns = 2, .side = 1, .step = -1 };

static struct question {
    struct task t;
    int kind;
    bool busy, again;
    struct want {
        char what[300];
        double a, b, c, d, xy[STOPS * 2];
        int n, how, field;
    } w, now;
    struct place *p;
    struct line l[WAYS];
    int n;
    char err[200];
} Q[NQ];

static const struct {
    const char *icon, *name, *filter;
} NEAR_[] = {
    { "meal", "Restaurants", "[amenity~\"^(restaurant|fast_food|food_court)$\"]" },
    { "cup", "Cafés", "[amenity=cafe]" },
    { "cart", "Supermarkets", "[shop~\"^(supermarket|convenience)$\"]" },
    { "droplet", "Fuel", "[amenity=fuel]" },
    { "zap", "Charging", "[amenity=charging_station]" },
    { "car", "Parking", "[amenity=parking]" },
    { "table", "ATMs, banks", "[amenity~\"^(atm|bank)$\"]" },
    { "moon", "Hotels", "[tourism~\"^(hotel|hostel|guest_house|motel)$\"]" },
    { "heart", "Pharmacies", "[amenity=pharmacy]" },
    { "activity", "Hospitals", "[amenity~\"^(hospital|clinic|doctors)$\"]" },
    { "star", "Sights", "[tourism~\"^(attraction|museum|viewpoint|gallery|artwork)$\"]" },
    { "train", "Stations", "[railway~\"^(station|halt)$\"]" },
    { "leaf", "Parks", "[leisure~\"^(park|garden)$\"]" },
    { "user", "Toilets", "[amenity=toilets]" },
};
static const char *const HOW[] = { "car", "bicycle", "foot" };

static void redraw(void) { win_redraw(M.win); }

// ---- where to look
// ------------------------------------------------------------------------------------------------------------------
static double scale_of(double z) { return 256 * exp2(z); }
static double nearest_zoom(void) { return MSTYLE[M.style].most; }
static void bounds(double *x, double *y) { *x -= floor(*x), *y = CLAMP(*y, 0, 1); }

static void look(double x, double y, double z) {
    bounds(&x, &y);
    z = CLAMP(rint(z), 2, nearest_zoom());
    double d = hypot(x - M.x, y - M.y) * scale_of(MIN(z, M.z));
    M.fly = 0;
    if (d > 2.5 * MAX(M.w, 400) || fabs(z - M.z) > 5)
        M.x = x, M.y = y, M.z = z;  // far away: nobody needs the map in between
    else M.x0 = M.x, M.y0 = M.y, M.z0 = M.z, M.x1 = x, M.y1 = y, M.z1 = z, M.t0 = now_s(), M.fly = 1;
    M.dirty = true;
}

static void nearer(float ax, float ay, double dz) {  // ax, ay: from the middle
    double z = CLAMP(rint((M.fly ? M.z1 : M.z) + dz), 2, nearest_zoom()), k = scale_of(M.z);
    M.ax = ax, M.ay = ay, M.wx = M.x + ax / k, M.wy = M.y + ay / k, M.z1 = z, M.fly = 2, M.dirty = true;
}

static void see(double x0, double y0, double x1, double y1) {  // all of this
    double w = MAX(x1 - x0, 1e-7), h = MAX(y1 - y0, 1e-7);
    double z = MIN(log2(MAX(M.w - 90, 100) / 256 / w), log2(MAX(M.h - 120, 100) / 256 / h));
    look((x0 + x1) / 2, (y0 + y1) / 2 - 12 / scale_of(CLAMP(floor(z), 2, 17)), CLAMP(floor(z), 2, 17));
}

static void see_line(const struct line *l) {
    double x0 = 1, y0 = 1, x1 = 0, y1 = 0;
    for (int i = 0; i < l->n; i++)
        x0 = MIN(x0, l->q[i * 2]), x1 = MAX(x1, l->q[i * 2]), y0 = MIN(y0, l->q[i * 2 + 1]),
        y1 = MAX(y1, l->q[i * 2 + 1]);
    if (l->n) see(x0, y0, x1, y1);
}

static void see_place(const struct place *p) {
    double x = map_x(p->lon), y = map_y(p->lat);
    if (p->w > 0 || p->h > 0) {
        double z = floor(
            MIN(log2(MAX(M.w - 60, 100) / 256 / MAX(p->w, 1e-7)), log2(MAX(M.h - 60, 100) / 256 / MAX(p->h, 1e-7))));
        look(x, y, CLAMP(z, 2, 17));
    } else look(x, y, MAX(M.z, 16));
}

static void move_on(struct ui *u) {
    double t = now_s(), dt = CLAMP(t - M.last, 0, .1);
    M.last = t;
    if (M.fly == 1) {
        double a = smooth(clampf((t - M.t0) / .32, 0, 1));
        M.x = M.x0 + (M.x1 - M.x0) * a, M.y = M.y0 + (M.y1 - M.y0) * a, M.z = M.z0 + (M.z1 - M.z0) * a;
        if (a >= 1) M.fly = 0;
    } else if (M.fly == 2) {
        M.z += (M.z1 - M.z) * (1 - exp(-dt * 16));
        if (fabs(M.z - M.z1) < .006) M.z = M.z1, M.fly = 0;
        double k = scale_of(M.z);
        M.x = M.wx - M.ax / k, M.y = M.wy - M.ay / k;
    }
    bounds(&M.x, &M.y);
    if (M.fly) ui_wake(u, .012);
}

// ---- what is kept
// -----------------------------------------------------------------------------------------------------------------------
static void clean(char *s) {
    for (; *s; s++)
        if (*s == '\t' || *s == '\n') *s = ' ';
}

static void keep(void) {
    char *b = NULL;
    size_t n;
    FILE *f = open_memstream(&b, &n);
    fprintf(
        f, "view %.7f %.7f %.0f %d %d %d\n", map_lat(M.y), map_lon(M.x), M.fly ? M.z1 : M.z, M.style, M.night, M.how);
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < (k ? M.nrecent : M.nsaved); i++) {
            struct place *p = k ? &M.recent[i] : &M.saved[i];
            clean(p->name), clean(p->about);
            fprintf(
                f, "%s\t%.7f\t%.7f\t%s\t%s\t%s\n", k ? "recent" : "saved", p->lat, p->lon, p->kind, p->name, p->about);
        }
    fclose(f);
    write_file(config_path("maps"), b, n);
    free(b);
    M.dirty = false;
}

static void first_view(void) {  // the city of the time zone; nothing finds out where somebody is
    static const struct {
        const char *city;
        short lat, lon;
    } W[] = { { "Kolkata", 2257, 8836 }, { "Delhi", 2861, 7721 }, { "Mumbai", 1908, 7288 }, { "Bengaluru", 1297, 7759 },
        { "Chennai", 1308, 8027 }, { "Hyderabad", 1739, 7849 }, { "Abu Dhabi", 2445, 5438 }, { "Accra", 560, -19 },
        { "Addis Ababa", 903, 3874 }, { "Adelaide", -3493, 13860 }, { "Algiers", 3675, 306 }, { "Almaty", 4324, 7689 },
        { "Amsterdam", 5237, 490 }, { "Anchorage", 6122, -14990 }, { "Athens", 3798, 2373 },
        { "Auckland", -3685, 17476 }, { "Baghdad", 3331, 4437 }, { "Bangkok", 1376, 10050 }, { "Beijing", 3990, 11641 },
        { "Beirut", 3389, 3550 }, { "Belgrade", 4479, 2045 }, { "Berlin", 5252, 1340 }, { "Bogotá", 471, -7407 },
        { "Brisbane", -2747, 15303 }, { "Brussels", 5085, 435 }, { "Bucharest", 4443, 2610 },
        { "Budapest", 4750, 1904 }, { "Buenos Aires", -3460, -5838 }, { "Cairo", 3004, 3124 },
        { "Cape Town", -3392, 1842 }, { "Caracas", 1048, -6690 }, { "Casablanca", 3357, -759 },
        { "Chicago", 4188, -8763 }, { "Colombo", 693, 7985 }, { "Copenhagen", 5568, 1257 }, { "Dakar", 1472, -1747 },
        { "Dallas", 3278, -9680 }, { "Darwin", -1246, 13084 }, { "Denver", 3974, -10499 }, { "Dhaka", 2381, 9041 },
        { "Dubai", 2520, 5527 }, { "Dublin", 5335, -626 }, { "Halifax", 4465, -6357 }, { "Hanoi", 2103, 10585 },
        { "Havana", 2311, -8237 }, { "Helsinki", 6017, 2494 }, { "Hong Kong", 2232, 11417 },
        { "Honolulu", 2131, -15786 }, { "Istanbul", 4101, 2898 }, { "Jakarta", -621, 10685 },
        { "Jerusalem", 3177, 3521 }, { "Johannesburg", -2620, 2805 }, { "Kabul", 3456, 6921 },
        { "Karachi", 2486, 6701 }, { "Kathmandu", 2772, 8532 }, { "Kuala Lumpur", 314, 10169 }, { "Kyiv", 5045, 3052 },
        { "Lagos", 652, 338 }, { "Lima", -1205, -7704 }, { "Lisbon", 3872, -914 }, { "London", 5151, -13 },
        { "Los Angeles", 3405, -11824 }, { "Madrid", 4042, -370 }, { "Manila", 1460, 12098 },
        { "Melbourne", -3781, 14496 }, { "Mexico City", 1943, -9913 }, { "Miami", 2576, -8019 },
        { "Moscow", 5576, 3762 }, { "Nairobi", -129, 3682 }, { "New York", 4071, -7401 }, { "Oslo", 5991, 1075 },
        { "Paris", 4886, 235 }, { "Perth", -3195, 11586 }, { "Phoenix", 3345, -11207 }, { "Prague", 5008, 1444 },
        { "Riyadh", 2471, 4668 }, { "Rome", 4190, 1250 }, { "San Francisco", 3777, -12242 },
        { "Santiago", -3345, -7067 }, { "São Paulo", -2355, -4663 }, { "Seattle", 4761, -12233 },
        { "Seoul", 3757, 12698 }, { "Shanghai", 3123, 12147 }, { "Singapore", 135, 10382 }, { "Stockholm", 5933, 1807 },
        { "Sydney", -3387, 15121 }, { "Taipei", 2503, 12157 }, { "Tashkent", 4130, 6924 }, { "Tehran", 3569, 5139 },
        { "Tokyo", 3568, 13969 }, { "Toronto", 4365, -7938 }, { "Tunis", 3681, 1018 }, { "Vancouver", 4928, -12312 },
        { "Vienna", 4821, 1637 }, { "Warsaw", 5223, 2101 }, { "Yangon", 1687, 9620 }, { "Zürich", 4738, 854 } };
    char now[100];
    snprintf(now, sizeof(now), "%s", first_line("/etc/timezone"));
    M.x = map_x(20), M.y = map_y(25), M.z = 3;
    if (!*now || !strcmp(now, "UTC") || !strcmp(now, "UTC0")) return;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < LEN(W); i++)
            for (int k = 0; k < nzones; k++)
                if (!strcmp(zones[k].city, W[i].city) && !strcmp(pass ? zones[k].tz : zones[k].city, now)) {
                    M.x = map_x(W[i].lon / 100.), M.y = map_y(W[i].lat / 100.), M.z = pass ? 5 : 11;
                    return;
                }
}

static void restore(void) {
    char *b = read_file(config_path("maps"), NULL), *save, *l;
    first_view();
    for (l = b ? strtok_r(b, "\n", &save) : NULL; l; l = strtok_r(NULL, "\n", &save)) {
        double lat, lon, z;
        int s = 0, d = 0, h = 0;
        if (sscanf(l, "view %lf %lf %lf %d %d %d", &lat, &lon, &z, &s, &d, &h) >= 3) {
            M.x = map_x(lon), M.y = map_y(lat), M.style = CLAMP(s, 0, NMS - 1), M.night = !!d, M.how = CLAMP(h, 0, 2);
            M.z = CLAMP(rint(z), 2, nearest_zoom()), bounds(&M.x, &M.y);
            continue;
        }
        char *f[6] = { 0 }, *p = l;
        int n = 0;
        while (p && n < 6) f[n++] = strsep(&p, "\t");
        bool r = !strcmp(f[0], "recent");
        if (n < 6 || (!r && strcmp(f[0], "saved")) || (r ? M.nrecent >= RECENT : M.nsaved >= SAVED)) continue;
        struct place *o = r ? &M.recent[M.nrecent++] : &M.saved[M.nsaved++];
        o->lat = CLAMP(atof(f[1]), -90, 90), o->lon = CLAMP(atof(f[2]), -180, 180);
        snprintf(o->kind, sizeof(o->kind), "%s", icon_exists(f[3]) ? f[3] : "pin");
        snprintf(o->name, sizeof(o->name), "%s", f[4]), snprintf(o->about, sizeof(o->about), "%s", f[5]);
    }
    free(b);
}

static bool same(const struct place *a, const struct place *b) {
    return fabs(a->lat - b->lat) < 1e-5 && fabs(a->lon - b->lon) < 1e-5;
}
static int is_saved(const struct place *p) {
    for (int i = 0; i < M.nsaved; i++)
        if (same(&M.saved[i], p)) return i;
    return -1;
}

static void remember(const struct place *p) {
    int at = M.nrecent < RECENT ? M.nrecent++ : RECENT - 1;
    for (int i = 0; i < at; i++)
        if (same(&M.recent[i], p)) {
            M.nrecent -= M.nrecent - 1 == at && at != RECENT - 1;
            at = i;
        }
    memmove(M.recent + 1, M.recent, at * sizeof(*p)), M.recent[0] = *p;
}

// ---- questions
// -------------------------------------------------------------------------------------------------------------------------------
static void answered(struct task *t);
static void asker(struct task *t) {
    struct question *q = t->arg;
    struct want *w = &q->now;
    *q->err = 0;
    if (q->kind == Q_WAY) q->n = ask_route(w->how, w->xy, w->n, q->l, WAYS, q->err, sizeof(q->err));
    else if (q->kind == Q_HERE) q->n = ask_here(w->a, w->b, q->p, q->err, sizeof(q->err)) ? 1 : -1;
    else if (q->kind == Q_NEAR) q->n = ask_near(w->what, w->a, w->b, w->c, w->d, q->p, FOUND, q->err, sizeof(q->err));
    else q->n = ask_places(w->what, w->a, w->b, w->c, q->p, 20, q->err, sizeof(q->err));
}

static void ask(int kind) {
    struct question *q = &Q[kind];
    q->kind = kind;
    if (q->busy) {
        q->again = true;
        return;
    }
    if (!q->p) q->p = calloc(kind == Q_HERE || kind == Q_WAY ? 1 : FOUND, sizeof(*q->p));
    q->now = q->w, q->busy = true, q->again = false;
    task_start(&q->t, asker, answered, q);
    redraw();
}

static void choose(const struct place *p, int kind, int i) { M.c = *p, M.ckind = kind, M.sel = i; }
static void forget_ways(void) {
    for (int i = 0; i < M.nway; i++) line_free(&M.way[i]);
    M.nway = 0, M.step = -1;
}

static void find_way(void) {
    struct want *w = &Q[Q_WAY].w;
    forget_ways();
    w->n = 0, w->how = M.how;
    for (int i = 0; i < M.ns; i++) {
        if (!M.s[i].set) {
            if (i == 0 || i == M.ns - 1) return;
            continue;
        }
        w->xy[w->n * 2] = M.s[i].x, w->xy[w->n * 2 + 1] = M.s[i].y, w->n++;
    }
    if (w->n > 1) ask(Q_WAY);
}

static void set_stop(int i, const struct place *p) {
    snprintf(M.s[i].text, sizeof(M.s[i].text), "%s", p->name);
    M.s[i].x = map_x(p->lon), M.s[i].y = map_y(p->lat), M.s[i].set = true;
    M.field = -1, M.nfound = 0, M.mode = P_ROUTE, M.side = 1;
    find_way();
}

static void find(const char *what, int field) {
    struct place p = { .kind = "pin" };
    while (*what == ' ') what++;
    if (!*what) return;
    M.field = field, M.sel = -1;
    if (coords_read(what, &p.lat, &p.lon)) {
        snprintf(p.name, sizeof(p.name), "%.5f, %.5f", p.lat, p.lon), snprintf(p.about, sizeof(p.about), "Position");
        if (field >= 0) set_stop(field, &p);
        else M.nfound = 0, choose(&p, K_PIN, 0), see_place(&p);
        return;
    }
    struct want *w = &Q[Q_FIND].w;
    snprintf(w->what, sizeof(w->what), "%s", what), w->a = M.x, w->b = M.y,
                                                    w->c = MIN(MAX(M.w, 300) / scale_of(M.z), 1), w->field = field;
    ask(Q_FIND);
}

static void find_near(int k) {
    struct want *w = &Q[Q_NEAR].w;
    double s = scale_of(M.z), dx = M.w / 2 / s, dy = M.h / 2 / s, most = .0008;  // not more than about 30 km
    dx = MIN(dx, most), dy = MIN(dy, most);
    snprintf(w->what, sizeof(w->what), "%s", NEAR_[k].filter);
    w->a = MAX(M.x - dx, 0), w->c = M.x + dx, w->b = MAX(M.y - dy, 0), w->d = MIN(M.y + dy, 1), w->n = k;
    ask(Q_NEAR);
}

static int by_way(const void *a, const void *b) {
    const struct place *p = a, *q = b;
    double x = map_metres(M.x, M.y, map_x(p->lon), map_y(p->lat)),
           y = map_metres(M.x, M.y, map_x(q->lon), map_y(q->lat));
    return x < y ? -1 : x > y;
}

static void next_word(void) {  // from the command line: one stop after the other
    if (!M.first) return;
    for (int i = 0; i < M.ns; i++)
        if (*M.s[i].text && !M.s[i].set) {
            find(M.s[i].text, i);
            return;
        }
    M.first = false;
}

static void answered(struct task *t) {
    struct question *q = t->arg;
    q->busy = false;
    if (q->again) {
        for (int i = 0; q->kind == Q_WAY && i < q->n; i++) line_free(&q->l[i]);
        ask(q->kind);
        return;
    }
    if (q->n < 0) {
        say(q->err, true), M.first = false;
        return;
    }
    if (q->kind == Q_WAY) {
        forget_ways();
        for (int i = 0; i < q->n; i++) M.way[i] = q->l[i];
        M.nway = q->n, M.wsel = 0, M.sel = -1, M.sc2 = (struct scroll){ 0 };
        see_line(&M.way[0]);
    } else if (q->kind == Q_HERE) {
        if (M.sel >= 0 && fabs(M.c.lat - q->now.a) < 1e-6 && fabs(M.c.lon - q->now.b) < 1e-6) {
            struct place p = q->p[0];
            p.w = p.h = 0, choose(&p, K_PIN, 0);
        }
    } else {
        if (!q->n)
            say(q->kind == Q_NEAR ? "There is nothing of this kind on this part of the map."
                                  : "Nothing was found. Another spelling, or the town as well, may help.",
                false);
        M.field = q->kind == Q_NEAR ? -1 : q->now.field;
        if (M.field >= 0 && M.first && q->n) {
            set_stop(M.field, &q->p[0]), next_word();
            return;
        }
        if (!M.found) M.found = calloc(FOUND, sizeof(*M.found));
        memcpy(M.found, q->p, q->n * sizeof(*q->p)), M.nfound = q->n, M.sel = -1, M.sc = (struct scroll){ 0 };
        if (q->kind == Q_NEAR) qsort(M.found, M.nfound, sizeof(*M.found), by_way);
        snprintf(M.title, sizeof(M.title), "%s", q->kind == Q_NEAR ? NEAR_[q->now.n].name : q->now.what);
        if (q->kind == Q_FIND && q->n && M.field < 0)
            choose(&M.found[0], K_FOUND, 0), see_place(&M.found[0]), remember(&M.found[0]), keep();
    }
}

static void clear_found(void) { M.nfound = 0, M.field = -1, M.sel = -1, M.q[0] = 0; }

static void here(double x, double y) {
    struct place p = { .lat = map_lat(y), .lon = map_lon(x), .kind = "pin" };
    snprintf(p.name, sizeof(p.name), "%.5f, %.5f", p.lat, p.lon);
    choose(&p, K_PIN, 0), M.side = 1;
    if (M.mode == P_ROUTE) M.mode = P_FIND;
    Q[Q_HERE].w.a = p.lat, Q[Q_HERE].w.b = p.lon, ask(Q_HERE);
}

static void open_gpx(const char *path) {
    struct place *p = calloc(FOUND, sizeof(*p));
    struct line l;
    char err[200];
    int n;
    if (gpx_read(path, &l, p, &n, FOUND, err, sizeof(err))) {
        line_free(&M.file), M.file = l, M.side = 1, M.mode = P_FIND, clear_found();
        if (n) free(M.found), M.found = p, p = NULL, M.nfound = n, snprintf(M.title, sizeof(M.title), "%s", l.name);
        if (l.n) see_line(&M.file);
        else see_place(&M.found[0]);
    } else say(err, true);
    free(p);
}

// ---- the map
// ----------------------------------------------------------------------------------------------------------------------------------
static struct rect tile_box(
    struct canvas *c, struct rect r, double x, double y, int l) {  // whole pixels of the screen, so that no line shows
    double k = scale_of(M.z), n = exp2(l), mx = r.x + r.w / 2, my = r.y + r.h / 2;
    double x0 = rint((mx + (x / n - M.x) * k + c->ox) * c->s), x1 = rint((mx + ((x + 1) / n - M.x) * k + c->ox) * c->s);
    double y0 = rint((my + (y / n - M.y) * k + c->oy) * c->s), y1 = rint((my + ((y + 1) / n - M.y) * k + c->oy) * c->s);
    return R(x0 / c->s - c->ox, y0 / c->s - c->oy, (x1 - x0) / c->s, (y1 - y0) / c->s);
}

static bool parts(struct canvas *c, struct rect r, long x, long y, int l, int deep, long turn) {
    bool any = false;
    for (int i = 0; i < 4; i++) {
        long a = x * 2 + (i & 1), b = y * 2 + (i >> 1);
        const struct image *m = tile_have(l + 1, a, b);
        if (m) draw_image(c, m, tile_box(c, r, a + turn * exp2(l + 1), b, l + 1), 0, 1), any = true;
        else if (deep > 1) any |= parts(c, r, a, b, l + 1, deep - 1, turn);
    }
    return any;
}

static void tiles(struct canvas *c, struct rect r, bool all) {
    int l = CLAMP((int)lrint(M.z + log2(c->s) - .2), 0, MSTYLE[M.style].most);
    double n = exp2(l), k = scale_of(M.z) / n;
    long x0 = floor((M.x - r.w / 2 / k / n) * n), x1 = floor((M.x + r.w / 2 / k / n) * n),
         y0 = MAX(floor((M.y - r.h / 2 / k / n) * n), 0), y1 = MIN(floor((M.y + r.h / 2 / k / n) * n), n - 1);
    fill(c, r, M.night ? 0xFF1B1D22 : 0xFFE9E6E0);
    for (long y = y0; y <= y1; y++)
        for (long x = x0; x <= x1; x++) {
            long turn = floor(x / n), a = x - turn * (long)n;
            struct rect t = tile_box(c, r, x, y, l);
            const struct image *m = all ? tile_get(l, a, y) : tile_have(l, a, y);
            if (m) {
                draw_image(c, m, t, 0, 1);
                continue;
            }
            for (int up = 1; up <= 5 && l - up >= 0; up++) {  // a coarser one until it is there
                const struct image *p = tile_have(l - up, a >> up, y >> up);
                if (!p) continue;
                struct box old = clip_to(c, t);
                draw_image(c, p, tile_box(c, r, (a >> up) + turn * exp2(l - up), y >> up, l - up), 0, 1);
                c->clip = old;
                m = p;
                break;
            }
            if (!m || M.fly) parts(c, r, a, y, l, 2, turn);
        }
}

static float sx(struct rect r, double x) {
    double d = x - M.x;
    d -= rint(d);  // the shorter way around the world
    return r.x + r.w / 2 + d * scale_of(M.z);
}
static float sy(struct rect r, double y) { return r.y + r.h / 2 + (y - M.y) * scale_of(M.z); }

static void draw_line(struct canvas *c, struct rect r, const struct line *l, float w, color a, color edge) {
    for (int pass = 0; pass < 2; pass++) {
        float lx = 0, ly = 0;
        bool on = false;
        int pts = 0;
        p_begin(c);
        for (int i = 0; i < l->n; i++) {
            float x = sx(r, l->q[i * 2]), y = sy(r, l->q[i * 2 + 1]);
            if (i && i < l->n - 1 && fabsf(x - lx) + fabsf(y - ly) < 2.5f) continue;
            // both ends on the same side outside: nothing to be seen
            bool out = i &&
                ((x < r.x - 9 && lx < r.x - 9) || (x > r.x + r.w + 9 && lx > r.x + r.w + 9) ||
                    (y < r.y - 9 && ly < r.y - 9) || (y > r.y + r.h + 9 && ly > r.y + r.h + 9));
            if (!i || out) on = false;
            else {
                if (!on) p_move(lx, ly), on = true;
                p_line(x, y);
            }
            lx = x, ly = y;
            if (++pts > 1500) p_stroke(pass ? w : w + 3, pass ? a : edge), p_begin(c), on = false, pts = 0;
        }
        p_stroke(pass ? w : w + 3, pass ? a : edge);
    }
}

static void pin(struct canvas *c, float x, float y, float s, color col, const char *ic) {
    p_begin(c), p_arc(x, y, s * .45f, s * .18f, 0, 2 * (float)M_PI), p_fill(0x30000000);
    p_begin(c), p_move(x, y),
        p_cubic(x - s * .18f, y - s * .62f, x - s * .95f, y - s * .85f, x - s * .95f, y - s * 1.65f);
    p_arc(x, y - s * 1.65f, s * .95f, s * .95f, (float)M_PI, 2 * (float)M_PI),
        p_cubic(x + s * .95f, y - s * .85f, x + s * .18f, y - s * .62f, x, y), p_close(), p_fill(col),
        p_stroke(1.4f, 0xFFFFFFFF);
    if (ic) icon(c, ic, R(x - s * .55f, y - s * 2.2f, s * 1.1f, s * 1.1f), 0xFFFFFFFF);
    else disc(c, x, y - s * 1.65f, s * .36f, 0xFFFFFFFF);
}

static void name_at(struct canvas *c, struct rect r, float x, float y, const char *s) {
    int n = text_fit(F_MED, 12.5f, s, strlen(s), 260);
    float w = text_wn(F_MED, 12.5f, s, n) + 16;
    struct rect b = R(CLAMP(x - w / 2, r.x + 4, r.x + r.w - w - 4), y - 24, w, 24);
    shadow(c, b, 7, 8, 2, 0x50000000), round_fill(c, b, 7, 0xF0202228);
    text_n(c, F_MED, 12.5f, b.x + 8, b.y + 12 - line_h(F_MED, 12.5f) / 2, s, n, 0xFFFFFFFF);
}

static void overlay(struct canvas *c, struct rect r) {  // ways, pins, the ruler
    if (M.file.n) draw_line(c, r, &M.file, 4.5f, 0xFFD6336C, 0xE0FFFFFF);
    if (M.mode == P_ROUTE) {
        for (int i = M.nway - 1; i >= 0; i--)
            if (i != M.wsel) draw_line(c, r, &M.way[i], 5, 0xFF8FA3BC, 0xE0FFFFFF);
        if (M.wsel < M.nway) {
            struct line *w = &M.way[M.wsel];
            draw_line(c, r, w, 6, 0xFF1E6FEB, 0xF0FFFFFF);
            if (M.step >= 0 && M.step < w->nst) {
                float x = sx(r, w->q[w->st[M.step].at * 2]), y = sy(r, w->q[w->st[M.step].at * 2 + 1]);
                disc(c, x, y, 9, 0xFFFFFFFF), disc(c, x, y, 6.5f, 0xFF1E6FEB);
            }
        }
        for (int i = 0; i < M.ns; i++)
            if (M.s[i].set)
                pin(c, sx(r, M.s[i].x), sy(r, M.s[i].y), 11,
                    !i ? 0xFF2B8A3E
                        : i == M.ns - 1 ? 0xFFE03131
                                        : 0xFF6C757D,
                    !i ? "flag"
                        : i == M.ns - 1 ? "check"
                                        : NULL);
    }
    for (int i = 0; i < M.nsaved; i++) {
        float x = sx(r, map_x(M.saved[i].lon)), y = sy(r, map_y(M.saved[i].lat));
        if (inside(inset(r, -20), x, y))
            disc(c, x, y, 10, 0xFFFFFFFF), disc(c, x, y, 8.5f, 0xFFF59F00),
                icon(c, "star-fill", R(x - 5.5f, y - 5.5f, 11, 11), 0xFFFFFFFF);
    }
    for (int i = M.nfound - 1; i >= 0; i--) {
        if (i == M.sel && M.ckind == K_FOUND) continue;
        float x = sx(r, map_x(M.found[i].lon)), y = sy(r, map_y(M.found[i].lat));
        if (inside(inset(r, -30), x, y)) pin(c, x, y, i == M.hover ? 12 : 10, 0xFF1E6FEB, M.found[i].kind);
    }
    if (M.sel >= 0 && M.ckind != K_STOP) pin(c, sx(r, map_x(M.c.lon)), sy(r, map_y(M.c.lat)), 14, 0xFFE03131, M.c.kind);
    if (M.nr) {
        p_begin(c);
        for (int i = 0; i < M.nr; i++) (i ? p_line : p_move)(sx(r, M.r[i * 2]), sy(r, M.r[i * 2 + 1]));
        p_stroke(6, 0xE0FFFFFF);
        p_begin(c);
        for (int i = 0; i < M.nr; i++) (i ? p_line : p_move)(sx(r, M.r[i * 2]), sy(r, M.r[i * 2 + 1]));
        p_stroke(3, 0xFF7048E8);
        for (int i = 0; i < M.nr; i++)
            disc(c, sx(r, M.r[i * 2]), sy(r, M.r[i * 2 + 1]), 5, 0xFFFFFFFF),
                disc(c, sx(r, M.r[i * 2]), sy(r, M.r[i * 2 + 1]), 3.4f, 0xFF7048E8);
    }
}

static void legend(struct canvas *c, struct rect r, struct rect *link) {  // scale and who made the map
    double m = map_metres(M.x, M.y, M.x + 1 / scale_of(M.z), M.y), most = m * 110, v = pow(10, floor(log10(most)));
    v *= most / v >= 5 ? 5 : most / v >= 2 ? 2 : 1;
    float w = v / m;
    const char *s = v >= 1000 ? sfmt("%.0f km", v / 1000) : sfmt("%.0f m", v), *e = MSTYLE[M.style].credit;
    struct rect b = R(r.x + 8, r.y + r.h - 28, w + 14 + text_w(F_MED, 11, s) + 8, 20);
    round_fill(c, b, 5, M.night ? 0xC0202228 : 0xD8FFFFFF);
    color t = M.night ? 0xFFE0E0E0 : 0xFF303338;
    line(c, b.x + 7, b.y + 14, b.x + 7 + w, b.y + 14, 1.6f, t), line(c, b.x + 7, b.y + 9, b.x + 7, b.y + 14, 1.6f, t),
        line(c, b.x + 7 + w, b.y + 9, b.x + 7 + w, b.y + 14, 1.6f, t);
    text(c, F_MED, 11, b.x + w + 13, b.y + 10 - line_h(F_MED, 11) / 2, s, t);
    float ew = MIN(text_w(F_REG, 10.5f, e) + 12, r.w - b.w - 24);
    struct rect a = R(r.x + r.w - ew, r.y + r.h - 18, ew, 18);
    fill(c, a, M.night ? 0xC0202228 : 0xD8FFFFFF), text_in(c, inset2(a, 5, 0), A_LEFT, F_REG, 10.5f, e, t);
    if (link) *link = a;
}

static int pin_at(struct rect r, float mx, float my, int *kind) {
    for (int i = 0; i < M.nfound; i++)
        if (hypotf(mx - sx(r, map_x(M.found[i].lon)), my - sy(r, map_y(M.found[i].lat)) + 17) < 12)
            return *kind = K_FOUND, i;
    for (int i = 0; i < M.nsaved; i++)
        if (hypotf(mx - sx(r, map_x(M.saved[i].lon)), my - sy(r, map_y(M.saved[i].lat))) < 11)
            return *kind = K_SAVED, i;
    return -1;
}

static double ruled(void) {
    double m = 0;
    for (int i = 1; i < M.nr; i++) m += map_metres(M.r[i * 2 - 2], M.r[i * 2 - 1], M.r[i * 2], M.r[i * 2 + 1]);
    return m;
}

static double ruled_area(void) {  // of the ground inside, when the last point is joined to the first
    double a = 0;
    for (int i = 0; i < M.nr; i++) {
        int j = (i + 1) % M.nr;
        double l0 = M.r[i * 2] * 2 * M_PI, l1 = M.r[j * 2] * 2 * M_PI, s0 = sin(map_lat(M.r[i * 2 + 1]) * M_PI / 180),
               s1 = sin(map_lat(M.r[j * 2 + 1]) * M_PI / 180);
        a += (l1 - l0) * (2 + s0 + s1);
    }
    return fabs(a) * 6371008.8 * 6371008.8 / 2;
}

static struct picker pick;
static int picking;  // 1 open a way, 2 save the route, 3 save the picture
static void ask_file(int what) {
    static char name[256];
    picking = what;
    snprintf(name, sizeof(name), "%s", what == 2 ? "Route.gpx" : "Map.png");
    pick.open = true, pick.save = what > 1, pick.exts = what == 3 ? "png" : "gpx",
    pick.title = what == 1 ? "Open a recorded way (GPX)"
        : what == 2        ? "Save the route as GPX"
                           : "Save the map as a picture";
    if (what > 1) snprintf(pick.name, sizeof(pick.name), "%s", name);
}

static const char *link_of(const struct place *p) {
    return sfmt("https://www.openstreetmap.org/?mlat=%.5f&mlon=%.5f#map=%d/%.5f/%.5f", p->lat, p->lon,
        MAX(14, (int)lrint(M.z)), p->lat, p->lon);
}

static void save_picture(const char *path, float w, float h, float s) {
    struct image *m = image_new(w * s, h * s);
    if (!m) return;
    struct canvas c = image_canvas(m, s);
    struct rect r = R(0, 0, w, h);
    tiles(&c, r, false), overlay(&c, r), legend(&c, r, NULL);
    for (size_t i = 0; i < (size_t)m->w * m->h; i++) m->px[i] |= 0xFF000000;
    if (image_save_png(m, path)) say(sfmt("The picture could not be written: %s", strerror(errno)), true);
    else say(sfmt("Saved as %s", short_path(path)), false);
    image_free(m);
}

static bool round_button(struct ui *u, struct rect r, const char *ic, const char *tip, bool on) {
    shadow(u->c, r, 9, 8, 2, 0x38000000), round_fill(u->c, r, 9, T.card), round_line(u->c, r, 9, 1, T.line);
    return icon_button(u, r, ic, tip, B_GHOST | (on ? B_ON : 0));
}

static void map_view(struct ui *u, struct rect r) {
    M.w = r.w, M.h = r.h;
    u64 id = ui_id(u, "map", 0, 0);
    NOTE("map\tMap");
    int h = ui_hit(u, id, r), kind = 0, over;
    float cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    double k = scale_of(M.z);
    if (h & H_PRESS)
        M.px = u->mx, M.py = u->my, M.drag = false, M.gx = M.x + (u->mx - cx) / k, M.gy = M.y + (u->my - cy) / k,
        u->focus = id;
    if (h & H_DOWN) {
        if (!M.drag && hypotf(u->mx - M.px, u->my - M.py) > 4)
            M.drag = true, M.fly = 0, M.gx = M.x + (M.px - cx) / k, M.gy = M.y + (M.py - cy) / k;
        if (M.drag)
            M.x = M.gx - (u->mx - cx) / k, M.y = M.gy - (u->my - cy) / k, bounds(&M.x, &M.y), u->cursor = CUR_MOVE,
            M.dirty = true;
    }
    if (h & H_HOVER) {
        int n = wheel_steps(u, 1);
        if (n) nearer(u->mx - cx, u->my - cy, -n);
        if (M.rule) u->cursor = CUR_CROSS;
    }
    move_on(u);
    k = scale_of(M.z);
    double wx = M.x + (u->mx - cx) / k, wy = CLAMP(M.y + (u->my - cy) / k, 0, 1);

    struct box old = clip_to(u->c, r);
    tiles_begin(M.style, M.night, M.x, M.y);
    tiles(u->c, r, !M.fly);
    tiles_end();
    overlay(u->c, r);
    struct rect link;
    legend(u->c, r, &link);
    over = h & H_HOVER && !M.drag ? pin_at(r, u->mx, u->my, &kind) : -1;
    if (over >= 0) {
        struct place *p = kind == K_FOUND ? &M.found[over] : &M.saved[over];
        name_at(u->c, r, sx(r, map_x(p->lon)), sy(r, map_y(p->lat)) - (kind == K_FOUND ? 32 : 14), p->name),
            u->cursor = CUR_HAND;
    }
    M.hover = kind == K_FOUND ? over : -1;
    u->c->clip = old;

    if (h & H_DBL && over < 0 && !M.rule) nearer(u->mx - cx, u->my - cy, 1);
    else if (h & H_CLICK && !M.drag) {
        if (M.rule) {
            if (M.nr < LEN(M.r) / 2) M.r[M.nr * 2] = wx, M.r[M.nr * 2 + 1] = wy, M.nr++;
        } else if (over >= 0) {
            choose(kind == K_FOUND ? &M.found[over] : &M.saved[over], kind, over), M.side = 1;
            if (M.mode == P_ROUTE && M.field < 0) M.mode = P_FIND;
            if (M.field >= 0) set_stop(M.field, &M.c), M.sel = -1;
        } else if (M.sel >= 0) M.sel = -1;
    }
    if (h & H_RCLICK) M.mx = wx, M.my = wy, menu_open(u, "place");
    static const char *const ITEMS =
        "flag:Route from here|pin:Route to here|plus:Stop here on the way|-|search:What is here?|star:Save this place|ruler:Measure from here|-|copy:Copy the coordinates|globe:Open in the browser";
    int it = menu(u, "place", ITEMS);
    if (it >= 0) {
        struct place p = { .lat = map_lat(M.my), .lon = map_lon(M.mx), .kind = "pin" };
        snprintf(p.name, sizeof(p.name), "%.5f, %.5f", p.lat, p.lon);
        if (it == 0) set_stop(0, &p);
        else if (it == 1) set_stop(M.ns - 1, &p);
        else if (it == 2) {
            if (M.ns < STOPS)
                memmove(&M.s[M.ns], &M.s[M.ns - 1], sizeof(M.s[0])), M.ns++, M.s[M.ns - 2] = (struct stop){ 0 },
                                                                                        set_stop(M.ns - 2, &p);
            else say("A route has at most five stops on the way.", true);
        } else if (it == 4) here(M.mx, M.my);
        else if (it == 5) {
            if (M.nsaved < SAVED)
                snprintf(p.kind, sizeof(p.kind), "star"), M.saved[M.nsaved++] = p, choose(&p, K_SAVED, M.nsaved - 1),
                                                          M.side = 1, M.mode = P_FIND, keep();
        } else if (it == 6) M.rule = true, M.nr = 1, M.r[0] = M.mx, M.r[1] = M.my;
        else if (it == 8) clipboard_set(p.name, strlen(p.name)), say("The coordinates are copied.", false);
        else if (it == 9) open_file(link_of(&p));
    }

    // buttons on the map
    struct rect b = R(r.x + r.w - 48, r.y + r.h - 122, 36, 36);
    if (round_button(u, b, "minus", "Farther away (−)", false)) nearer(0, 0, -1);
    b.y -= 40;
    if (round_button(u, b, "plus", "Nearer (+)", false)) nearer(0, 0, 1);
    b.y -= 40;
    if ((M.nway && M.mode == P_ROUTE) || M.file.n || M.nfound > 1) {
        if (round_button(u, b, "maximize", "Show everything", false)) {
            if (M.nway && M.mode == P_ROUTE) see_line(&M.way[M.wsel]);
            else if (M.file.n) see_line(&M.file);
            else {
                double x0 = 1, y0 = 1, x1 = 0, y1 = 0;
                for (int i = 0; i < M.nfound; i++)
                    x0 = MIN(x0, map_x(M.found[i].lon)), x1 = MAX(x1, map_x(M.found[i].lon)),
                    y0 = MIN(y0, map_y(M.found[i].lat)), y1 = MAX(y1, map_y(M.found[i].lat));
                see(x0, y0, x1, y1);
            }
        }
    }
    b.y = r.y + r.h - 82;
    if (round_button(u, b, "moon", M.night ? "Bright map (D)" : "Dark map (D)", M.night))
        M.night = !M.night, M.dirty = true;
    int hl = ui_hit(u, ui_id(u, "credit", 0, 0), link);
    if (hl & H_HOVER) u->cursor = CUR_HAND, tooltip(u, link, "Who made this map, and its licence");
    if (hl & H_CLICK) open_file(MSTYLE[M.style].link);

    if (h & H_HOVER && !M.drag) {
        const char *s = sfmt("%.5f°, %.5f°", map_lat(wy), map_lon(wx));
        struct rect p = R(r.x + 8, r.y + r.h - 52, text_w(F_REG, 11, s) + 14, 20);
        round_fill(u->c, p, 5, M.night ? 0xC0202228 : 0xD8FFFFFF),
            text_in(u->c, inset2(p, 7, 0), A_LEFT, F_REG, 11, s, M.night ? 0xFFE0E0E0 : 0xFF303338);
    }
    if (M.rule) {
        bool area = M.nr > 2;
        const char *s = M.nr < 2 ? "Click on the map, one point after the other"
            : area ? sfmt("%s · area %s", map_length(ruled()),
                         ruled_area() < 1e6 ? sfmt("%.0f m²", ruled_area()) : sfmt("%.2f km²", ruled_area() / 1e6))
                   : map_length(ruled());
        struct rect p = R(cx - 200, r.y + 12, 400, 42);
        shadow(u->c, p, 11, 14, 3, 0x40000000), round_fill(u->c, p, 11, T.card), round_line(u->c, p, 11, 1, T.line);
        struct rect q = inset2(p, 8, 5);
        ui_hit(u, ui_id(u, "rulecard", 0, 0), p);
        if (icon_button(u, cut_right(&q, 32), "close", "Stop measuring (Esc)", B_GHOST)) M.rule = false, M.nr = 0;
        if (icon_button(u, cut_right(&q, 32), "undo", "Take the last point back", B_GHOST | (M.nr ? 0 : B_OFF))) M.nr--;
        icon(u->c, "ruler", center(cut_left(&q, 28), 17, 17), T.accent),
            text_in(u->c, q, A_LEFT, F_MED, T.fs, s, T.text);
    }
    const char *e = tiles_error();
    if (*e) {
        struct rect p = R(cx - MIN(210, r.w / 2 - 60), r.y + (M.rule ? 64 : 12), MIN(420, r.w - 120), 46);
        shadow(u->c, p, 11, 14, 3, 0x40000000), round_fill(u->c, p, 11, T.card), round_line(u->c, p, 11, 1, T.line);
        struct rect q = inset2(p, 12, 4);
        icon(u->c, "wifi-off", center(cut_left(&q, 28), 18, 18), T.warn);
        text_in(u->c, cut_top(&q, 19), A_LEFT, F_MED, T.fs, "The map cannot be loaded now", T.text);
        text_in(u->c, q, A_LEFT, F_REG, T.fs - 1.5f, sfmt("What was seen before is still there. %s", e), T.dim);
        ui_wake(u, 5);
    }
    if (tiles_waiting() && *e) ui_wake(u, 3);
}

// ---- the panel
// --------------------------------------------------------------------------------------------------------------------------------------
static void place_card(struct ui *u, struct rect r) {
    struct place *p = &M.c;
    shadow(u->c, r, 0, 12, -2, 0x24000000), fill(u->c, r, T.card), fill(u->c, R(r.x, r.y, r.w, 1), T.line);
    r = inset2(r, 14, 12);
    struct rect h = cut_top(&r, 24);
    if (icon_button(u, center(cut_right(&h, 28), 26, 26), "close", "Close", B_GHOST)) M.sel = -1;
    icon(u->c, p->kind, center(cut_left(&h, 24), 18, 18), 0xFFE03131);
    text_in(u->c, inset2(h, 4, 0), A_LEFT, F_BOLD, T.fs + 2, p->name, T.text);
    cut_top(&r, 4);
    struct rect a = cut_top(&r, 52);
    text_wrap(u->c, a, A_LEFT, F_REG, T.fs - 1,
        Q[Q_HERE].busy && M.ckind == K_PIN ? "Looking it up …"
            : *p->about                    ? p->about
                                           : "",
        T.dim);
    double away = map_metres(M.x, M.y, map_x(p->lon), map_y(p->lat));
    text_in(u->c, cut_top(&r, 18), A_LEFT, F_REG, T.fs - 1.5f,
        sfmt("%.5f, %.5f%s", p->lat, p->lon,
            away > 60 ? sfmt(" · %s from the middle of the map", map_length(away)) : ""),
        T.faint);
    cut_top(&r, 8);
    struct rect b = cut_top(&r, 32);
    float w = (b.w - 8) / 2;
    if (button(u, cut_left(&b, w), "route|Route to it", B_PRIMARY)) set_stop(M.ns - 1, p), M.sel = -1;
    cut_left(&b, 8);
    int s = is_saved(p);
    if (button(u, b, s >= 0 ? "star-fill|Saved" : "star|Save", s >= 0 ? B_ON : 0)) {
        if (s >= 0) memmove(&M.saved[s], &M.saved[s + 1], (M.nsaved - s - 1) * sizeof(*p)), M.nsaved--, M.ckind = K_PIN;
        else if (M.nsaved < SAVED) M.saved[M.nsaved++] = *p;
        keep();
    }
    cut_top(&r, 8), b = cut_top(&r, 32);
    if (button(u, cut_left(&b, w), "copy|Copy link", 0)) {
        const char *l = link_of(p);
        clipboard_set(l, strlen(l)), say("A link to this place is copied.", false);
    }
    cut_left(&b, 8);
    if (s >= 0) {
        static char name[140];
        static bool on;
        if (button(u, b, "edit|Rename", 0)) snprintf(name, sizeof(name), "%s", p->name), on = true;
        if (on) {
            int k = ask_text(u, "Name of this place", "Home, office, a friend …", name, sizeof(name), "Save");
            if (k) on = false;
            if (k == 1 && *name)
                snprintf(M.saved[s].name, sizeof(M.saved[s].name), "%s", name),
                    snprintf(p->name, sizeof(p->name), "%s", name), keep();
        }
    } else if (button(u, b, "search|What is here?", M.ckind == K_PIN ? 0 : B_OFF)) here(map_x(p->lon), map_y(p->lat));
}

static bool place_row(struct ui *u, struct rect *c, const struct place *p, const void *id, bool on, float right) {
    struct rect r = cut_top(c, 50);
    if (r.y > u->h || r.y + r.h < 0) return false;
    int h = list_row(u, r, id, on);
    r = inset2(r, 10, 6);
    r.w -= right;
    icon(u->c, p->kind, center(cut_left(&r, 26), 17, 17), T.accent);
    cut_left(&r, 6);
    text_in(u->c, cut_top(&r, 19), A_LEFT, F_MED, T.fs, p->name, T.text);
    text_in(u->c, r, A_LEFT, F_REG, T.fs - 1.5f, *p->about ? p->about : sfmt("%.4f, %.4f", p->lat, p->lon), T.dim);
    return h & H_CLICK;
}

static void results(struct ui *u, struct rect r) {
    struct rect h = cut_top(&r, 34);
    if (icon_button(u, center(cut_right(&h, 34), 28, 28), "close", "Close the list", B_GHOST)) clear_found();
    text_in(u->c, inset2(h, 12, 0), A_LEFT, F_MED, T.fs, sfmt("%s · %d", M.title, M.nfound), T.dim);
    struct rect c = scroll_begin(u, r, &M.sc), a = inset2(c, 6, 0);
    float y = a.y;
    for (int i = 0; i < M.nfound; i++)
        if (place_row(u, &a, &M.found[i], &M.found[i], M.sel == i && M.ckind == K_FOUND, 0)) {
            if (M.field >= 0) {
                set_stop(M.field, &M.found[i]);
                break;
            }
            choose(&M.found[i], K_FOUND, i), see_place(&M.c), remember(&M.c), keep();
        }
    scroll_end(u, r, &M.sc, a.y - y + 8);
}

static void start_list(struct ui *u, struct rect r) {
    struct rect c = scroll_begin(u, r, &M.sc), a = inset2(c, 10, 0);
    float y = a.y;
    caption(u, cut_top(&a, 26), "On this part of the map", A_LEFT);
    for (int i = 0; i < LEN(NEAR_); i += 2) {
        struct rect l = cut_top(&a, 36), q = cut_left(&l, (l.w - 6) / 2);
        cut_left(&l, 6);
        for (int k = 0; k < 2 && i + k < LEN(NEAR_); k++)
            if (button(u, inset2(k ? l : q, 0, 2), sfmt("%s|%s", NEAR_[i + k].icon, NEAR_[i + k].name),
                    B_LEFT | (Q[Q_NEAR].busy && Q[Q_NEAR].now.n == i + k ? B_ON : 0)))
                find_near(i + k);
    }
    if (M.file.n) {
        cut_top(&a, 8), caption(u, cut_top(&a, 26), "Recorded way", A_LEFT);
        struct rect f = cut_top(&a, 62);
        card(u, f), f = inset2(f, 10, 8);
        if (icon_button(u, center(cut_right(&f, 28), 26, 26), "close", "Take it off the map", B_GHOST))
            line_free(&M.file);
        else {
            if (icon_button(u, center(cut_right(&f, 30), 26, 26), "maximize", "Show all of it", B_GHOST))
                see_line(&M.file);
            text_in(u->c, cut_top(&f, 22), A_LEFT, F_MED, T.fs, M.file.name, T.text);
            text_in(u->c, f, A_LEFT, F_REG, T.fs - 1,
                M.file.up > 0 ? sfmt("%s · %.0f m upwards", map_length(M.file.m), M.file.up) : map_length(M.file.m),
                T.dim);
        }
    }
    cut_top(&a, 8), caption(u, cut_top(&a, 26), "Saved places", A_LEFT);
    if (!M.nsaved)
        text_wrap(u->c, cut_top(&a, 38), A_LEFT, F_REG, T.fs - 1,
            "Right-click on the map, or press the star of a place, to keep it here.", T.faint);
    for (int i = 0; i < M.nsaved; i++)
        if (place_row(u, &a, &M.saved[i], &M.saved[i], M.sel == i && M.ckind == K_SAVED, 0))
            choose(&M.saved[i], K_SAVED, i), see_place(&M.c);
    if (M.nrecent) {
        cut_top(&a, 8);
        struct rect h = cut_top(&a, 26);
        if (button(u, cut_right(&h, 56), "Clear", B_GHOST | B_SMALL)) M.nrecent = 0, keep();
        caption(u, h, "Recently looked for", A_LEFT);
        for (int i = 0; i < M.nrecent; i++)
            if (place_row(u, &a, &M.recent[i], &M.recent[i], false, 0)) {
                struct place p = M.recent[i];
                choose(&p, K_PIN, 0), see_place(&p);
            }
    }
    scroll_end(u, r, &M.sc, a.y - y + 12);
}

static void route_panel(struct ui *u, struct rect r) {
    struct rect a = cut_top(&r, 8 + M.ns * 38 + 42 + 40);
    a = inset2(a, 10, 4);
    for (int i = 0; i < M.ns; i++) {
        struct rect l = cut_top(&a, 38), d = cut_left(&l, 22);
        bool end = i == M.ns - 1;
        disc(u->c, d.x + 8, d.y + 17, 5.5f, !i ? 0xFF2B8A3E : end ? 0xFFE03131 : 0xFF868E96);
        if (!end)
            for (int k = 0; k < 3; k++) disc(u->c, d.x + 8, d.y + 28 + k * 5, 1.2f, T.faint);
        if (icon_button(u, center(cut_right(&l, 30), 26, 26), !i ? "swap" : "close",
                !i ? "The other way round"
                    : end && M.ns == 2 ? "Empty this field"
                                       : "Take this stop away",
                B_GHOST)) {
            if (!i)
                for (int p = 0, q = M.ns - 1; p < q; p++, q--) {
                    struct stop t = M.s[p];
                    M.s[p] = M.s[q], M.s[q] = t;
                }
            else if (M.ns == 2) M.s[1] = (struct stop){ 0 };
            else memmove(&M.s[i], &M.s[i + 1], (M.ns - i - 1) * sizeof(M.s[0])), M.ns--;
            find_way();
            return;
        }
        int k = textbox(u, center(l, l.w, 32), M.s[i].text, sizeof(M.s[i].text),
            !i ? "From: a place or an address"
                : end ? "To: a place or an address"
                      : "A stop on the way",
            0);
        if (k == 1) M.s[i].set = false;
        if (k == 2) find(M.s[i].text, i);
    }
    struct rect h = cut_top(&a, 38);
    static const char *const I_[] = { "car|Car", "bike|Bicycle", "walk|On foot" };
    float w = (h.w - 12) / 3;
    for (int i = 0; i < 3; i++) {
        if (button(u, center(cut_left(&h, w), w, 32), I_[i], M.how == i ? B_ON : 0)) M.how = i, find_way();
        cut_left(&h, 6);
    }
    h = cut_top(&a, 36);
    if (button(
            u, center(cut_left(&h, 108), 108, 28), "plus|Add a stop", B_GHOST | B_SMALL | (M.ns < STOPS ? 0 : B_OFF)))
        memmove(&M.s[M.ns], &M.s[M.ns - 1], sizeof(M.s[0])), M.ns++, M.s[M.ns - 2] = (struct stop){ 0 };
    if (button(u, center(cut_right(&h, 74), 74, 28), "close|Close", B_GHOST | B_SMALL)) {
        for (int i = 0; i < STOPS; i++) M.s[i] = (struct stop){ 0 };
        M.ns = 2, forget_ways(), M.mode = P_FIND, M.field = -1, M.nfound = 0;
        return;
    }
    if (M.nway && button(u, center(cut_right(&h, 100), 100, 28), "save|Save GPX", B_GHOST | B_SMALL)) ask_file(2);
    separator(u, cut_top(&r, 1));
    if (M.field >= 0 && M.nfound) {
        results(u, r);
        return;
    }
    if (Q[Q_WAY].busy || Q[Q_FIND].busy) {
        struct rect s = cut_top(&r, 60);
        spinner(u, center(cut_left(&s, 50), 20, 20)),
            text_in(u->c, s, A_LEFT, F_REG, T.fs,
                Q[Q_WAY].busy ? "Looking for the best way …" : "Looking for the place …", T.dim);
        return;
    }
    if (!M.nway) {
        empty_state(u, r, "route", "Where do you want to go?",
            "Type two places and press Enter after each one, or right-click on the map: “Route from here”, “Route to here”.");
        return;
    }
    struct rect c = scroll_begin(u, r, &M.sc2), q = inset2(c, 8, 4);
    float y = q.y;
    for (int i = 0; i < M.nway; i++) {
        struct rect l = cut_top(&q, 54);
        if (list_row(u, l, &M.way[i], i == M.wsel) & H_CLICK) M.wsel = i, M.step = -1, see_line(&M.way[i]);
        l = inset2(l, 10, 7);
        struct rect t = cut_top(&l, 21);
        text_in(u->c, t, A_RIGHT, F_MED, T.fs, map_length(M.way[i].m), T.dim);
        text_in(u->c, t, A_LEFT, F_BOLD, T.fs + 2, map_time(M.way[i].s), i == M.wsel ? T.accent : T.text);
        time_t at = time(NULL) + (time_t)M.way[i].s;
        struct tm m;
        localtime_r(&at, &m);
        text_in(u->c, l, A_LEFT, F_REG, T.fs - 1.5f,
            sfmt("%s%s there at %02d:%02d",
                *M.way[i].name ? sfmt("over %s", M.way[i].name)
                    : i        ? "Another way"
                               : "Fastest way",
                ",", m.tm_hour, m.tm_min),
            T.dim);
    }
    separator(u, inset2(cut_top(&q, 9), 4, 4));
    struct line *w_ = &M.way[M.wsel];
    for (int i = 0; i < w_->nst; i++) {
        struct mstep *s = &w_->st[i];
        struct rect probe = R(0, 0, q.w - 104, 200);
        float th = text_wrap(NULL, probe, A_LEFT, F_REG, T.fs, s->text, T.text), hh = MAX(38, th + 16);
        struct rect l = cut_top(&q, hh);
        if (l.y > r.y + r.h || l.y + l.h < r.y) continue;
        if (list_row(u, l, s, i == M.step) & H_CLICK)
            M.step = i, look(w_->q[s->at * 2], w_->q[s->at * 2 + 1], MAX(M.z, 16));
        l = inset2(l, 8, 8);
        icon(u->c, s->icon, center(cut_left(&l, 24), 17, 17), T.dim), cut_left(&l, 6);
        if (s->m > 0) text_in(u->c, cut_right(&l, 58), A_RIGHT, F_REG, T.fs - 1.5f, map_length(s->m), T.faint);
        l.w = probe.w, text_wrap(u->c, l, A_LEFT, F_REG, T.fs, s->text, T.text);
    }
    cut_top(&q, 6);
    text_wrap(u->c, cut_top(&q, 50), A_LEFT, F_REG, T.fs - 2,
        "Times are without traffic. Routes: OSRM, openstreetmap.de. Please look at the signs on the road.", T.faint);
    scroll_end(u, r, &M.sc2, q.y - y + 10);
}

static void panel_view(struct ui *u, struct rect r) {
    fill(u->c, r, T.side), fill(u->c, R(r.x + r.w - 1, r.y, 1, r.h), T.line);
    r.w -= 1;
    if (M.mode == P_ROUTE) {
        route_panel(u, r);
        return;
    }
    struct rect card_ = M.sel >= 0 ? cut_bottom(&r, 206) : R(0, 0, 0, 0), s = inset2(cut_top(&r, 50), 10, 8);
    if (button(u, cut_right(&s, 78), "route|Route", 0)) M.mode = P_ROUTE, M.field = -1, M.nfound = 0;
    cut_right(&s, 6);
    int k = textbox(u, s, M.q, sizeof(M.q), "Search a place or an address", E_FOCUS);
    if (k == 2) find(M.q, -1);
    if (Q[Q_FIND].busy || Q[Q_NEAR].busy) {
        struct rect b = cut_top(&r, 30);
        spinner(u, center(cut_left(&b, 40), 18, 18)), text_in(u->c, b, A_LEFT, F_REG, T.fs, "Searching …", T.dim);
    }
    if (M.nfound) results(u, r);
    else start_list(u, r);
    if (M.sel >= 0) place_card(u, card_);
}

static void keys(struct ui *u) {
    if (ui_key(u, M_CTRL, 'O')) ask_file(1);
    if (ui_key(u, M_CTRL, 'S')) ask_file(3);
    if (ui_key(u, M_CTRL, 'R')) M.side = 1, M.mode = P_ROUTE, M.field = -1, M.nfound = 0;
    if (ui_key(u, M_CTRL, 'F')) M.side = 1, M.mode = P_FIND, u->focus = 0;
    if (u->was_typing || u->pop.id || u->key_used || u->layer < u->top_layer) return;
    double k = scale_of(M.z), x = M.fly == 1 ? M.x1 : M.x, y = M.fly == 1 ? M.y1 : M.y, z = M.fly ? M.z1 : M.z;
    if (ui_key(u, 0, KEY_LEFT)) look(x - M.w * .3 / k, y, z);
    if (ui_key(u, 0, KEY_RIGHT)) look(x + M.w * .3 / k, y, z);
    if (ui_key(u, 0, KEY_UP)) look(x, y - M.h * .3 / k, z);
    if (ui_key(u, 0, KEY_DOWN)) look(x, y + M.h * .3 / k, z);
    if (ui_key(u, 0, '+') || ui_key(u, 0, '=') || ui_key(u, M_SHIFT, '+')) nearer(0, 0, 1);
    if (ui_key(u, 0, '-')) nearer(0, 0, -1);
    if (ui_key(u, 0, 'D')) M.night = !M.night, M.dirty = true;
    if (ui_key(u, 0, 'S')) M.style = (M.style + 1) % NMS, M.dirty = true, M.z = MIN(M.z, nearest_zoom());
    if (ui_key(u, 0, 'M')) M.rule = !M.rule, M.nr = 0;
    if (ui_key(u, 0, 'P')) M.side = !M.side;
    if (ui_key(u, 0, KEY_F11)) win_state(M.win, 3);
    if (ui_key(u, 0, KEY_ESC)) {
        if (M.rule) M.rule = false, M.nr = 0;
        else if (M.sel >= 0) M.sel = -1;
        else if (M.nfound) clear_found();
        else if (u->state & 4) win_state(M.win, 3);
    }
}

static void frame(struct ui *u, void *data) {
    (void)data;
    struct rect b, r = header_bar(u, 48, &b);
    if (u->dropped) open_gpx(u->dropped);
    if (icon_button(u, center(cut_left(&b, 38), 32, 32), "sidebar", "Panel (P)", B_GHOST | (M.side ? B_ON : 0)))
        M.side = !M.side;
    static const char *const ST[] = { "*", "" };
    char items[200];
    snprintf(items, sizeof(items), "%sStandard|%sMountains and paths|%sHumanitarian|%sBicycle|-|%sDark map\tD",
        ST[M.style != 0], ST[M.style != 1], ST[M.style != 2], ST[M.style != 3], ST[!M.night]);
    int it = menu_button(u, center(cut_right(&b, 38), 32, 32), "more|",
        "folder-open:Open a recorded way …\tCtrl+O|save:Save the map as a picture …\tCtrl+S|copy:Copy a link to this view|globe:Open this view in the browser|-|trash:Empty the store of map pieces");
    if (it == 0) ask_file(1);
    if (it == 1) ask_file(3);
    if (it == 2 || it == 3) {
        const char *l =
            sfmt("https://www.openstreetmap.org/#map=%d/%.5f/%.5f", (int)lrint(M.z), map_lat(M.y), map_lon(M.x));
        if (it == 3) open_file(l);
        else clipboard_set(l, strlen(l)), say("A link to this view is copied.", false);
    }
    if (it == 5) {
        const char *d = sfmt("%s/.cache/maps", home_dir());
        say(!access(d, F_OK) && remove_tree(d)
                ? "Not everything could be removed."
                : "The store is empty. Pieces of the map are fetched again when they are needed.",
            false);
    }
    if (icon_button(u, center(cut_right(&b, 38), 32, 32), "ruler", "Measure distances and areas (M)",
            B_GHOST | (M.rule ? B_ON : 0)))
        M.rule = !M.rule, M.nr = 0;
    it = menu_button(u, center(cut_right(&b, 142), 136, 32), sfmt("layers|%s", MSTYLE[M.style].name), items);
    if (it >= 0 && it < 4) M.style = it, M.dirty = true, M.z = MIN(M.z, nearest_zoom());
    if (it == 5) M.night = !M.night, M.dirty = true;
    text_in(u->c, inset2(b, 8, 0), A_LEFT, F_MED, T.fs + 1, "Vectra Maps", T.text);
    struct rect side = M.side ? cut_left(&r, MIN(340, u->w * .45f)) : R(0, 0, 0, 0);
    map_view(u, r);
    if (M.side) panel_view(u, side);
    keys(u);
    if (filepick(u, &pick)) {
        if (picking == 1) open_gpx(pick.path);
        else if (picking == 3) save_picture(pick.path, M.w, M.h, MAX(u->c->s, 1));
        else if (M.nway) {
            struct line *w = &M.way[M.wsel];
            char was[120], name[120];
            snprintf(was, sizeof(was), "%s", w->name),
                snprintf(name, sizeof(name), "%.50s – %.50s", M.s[0].text, M.s[M.ns - 1].text);
            memcpy(w->name, name, sizeof(name));
            if (gpx_write(pick.path, w)) say(sfmt("The file could not be written: %s", strerror(errno)), true);
            else say(sfmt("Saved as %s", short_path(pick.path)), false);
            memcpy(w->name, was, sizeof(was));
        }
    }
    say_frame(u);
}

static void news(void) { redraw(); }

int app_maps(int argc, char **argv) {
    prefs_load();
    restore();
    M.win = win_open("Vectra Maps", "maps", 1160, 760, 0, frame, NULL);
    if (!M.win) return 1;
    win_least(M.win, 720, 480);
    M.w = 820, M.h = 712;
    tiles_start(news);
    char words[200] = "";
    bool route = false;
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--from") && v) snprintf(M.s[0].text, sizeof(M.s[0].text), "%s", argv[++i]), route = true;
        else if (!strcmp(argv[i], "--to") && v)
            snprintf(M.s[1].text, sizeof(M.s[1].text), "%s", argv[++i]), route = true;
        else if (!strcmp(argv[i], "--by") && v) {
            i++;
            for (int k = 0; k < 3; k++)
                if (!strcmp(argv[i], HOW[k])) M.how = k;
        } else if (ext_in(argv[i], "gpx") && !access(argv[i], F_OK)) open_gpx(argv[i]);
        else snprintf(words + strlen(words), sizeof(words) - strlen(words), "%s%s", *words ? " " : "", argv[i]);
    }
    if (route) M.mode = P_ROUTE, M.first = true, next_word();
    else if (*words) snprintf(M.q, sizeof(M.q), "%s", words), find(words, -1);
    int r = app_run();
    keep();
    tiles_stop();
    return r;
}
