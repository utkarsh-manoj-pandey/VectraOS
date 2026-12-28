// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Maps: tiles, places and routes. The servers belong to the OpenStreetMap community and are free for everybody,
// so the app is modest: at most two connections for tiles, everything is kept on the disk and used again, one question
// in a second, and nothing is fetched that nobody looks at.
#include "maps.h"

#include "../lib/http.h"
#include "json.h"

const struct mstyle MSTYLE[NMS] = {
    { "Standard", "std", "https://tile.openstreetmap.org/%d/%ld/%ld.png", "© OpenStreetMap contributors",
        "https://www.openstreetmap.org/copyright", 19 },
    { "Mountains", "topo", "https://tile.opentopomap.org/%d/%ld/%ld.png",
        "© OpenStreetMap contributors, SRTM · style: © OpenTopoMap (CC-BY-SA)", "https://opentopomap.org", 17 },
    { "Humanitarian", "hot", "https://a.tile.openstreetmap.fr/hot/%d/%ld/%ld.png",
        "© OpenStreetMap contributors · Humanitarian OSM Team, OSM France", "https://www.hotosm.org", 19 },
    { "Bicycle", "bike", "https://a.tile-cyclosm.openstreetmap.fr/cyclosm/%d/%ld/%ld.png",
        "© OpenStreetMap contributors · CyclOSM, OSM France", "https://www.cyclosm.org", 18 },
};
static const char AGENT[] = "VectraMaps/1.1 (VectraOS)";  // the servers want to know which program asks

static const char *server(void) {  // tests bring their own
    static const char *s;
    if (!s) s = getenv("MAPS_SERVER") ? getenv("MAPS_SERVER") : "";
    return *s ? s : NULL;
}

// ---- positions
// --------------------------------------------------------------------------------------------------------------------
double map_x(double lon) { return lon / 360 + .5; }
double map_y(double lat) {
    lat = CLAMP(lat, -85.0511, 85.0511) * M_PI / 180;
    return .5 - log(tan(lat) + 1 / cos(lat)) / (2 * M_PI);
}
double map_lon(double x) { return (x - floor(x)) * 360 - 180; }
double map_lat(double y) { return atan(sinh((.5 - y) * 2 * M_PI)) * 180 / M_PI; }

double map_metres(double x0, double y0, double x1, double y1) {
    double a = map_lat(y0) * M_PI / 180, b = map_lat(y1) * M_PI / 180, dl = (x1 - x0) * 2 * M_PI, d = b - a;
    double h = sin(d / 2) * sin(d / 2) + cos(a) * cos(b) * sin(dl / 2) * sin(dl / 2);
    return 2 * 6371008.8 * asin(sqrt(MIN(h, 1)));
}

const char *map_length(double m) {
    return m < 995  ? sfmt("%d m", m < 100 ? (int)lrint(m) : (int)lrint(m / 10) * 10)
        : m < 99500 ? sfmt("%.1f km", m / 1000)
                    : sfmt("%.0f km", m / 1000);
}

const char *map_time(double s) {
    int m = MAX(1, (int)lrint(s / 60));
    return m < 60     ? sfmt("%d min", m)
        : m < 48 * 60 ? sfmt("%d h %02d min", m / 60, m % 60)
                      : sfmt("%d days %d h", m / 1440, m / 60 % 24);
}

// ---- tiles
// -------------------------------------------------------------------------------------------------------------------------
enum { MOST = 220, OLD = 14 * 86400 };
struct tile {
    int src, z;
    long x, y;
    struct image *m;
    int st;  // 0 free, 1 wanted, 2 being fetched, 3 there, 4 not to be had
    u32 used;
    double again;  // when 4: not before then
};
static struct tile TL[MOST];
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER, two = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t go = PTHREAD_COND_INITIALIZER;
static pthread_t th[3];
static int nth, src_;
static bool quit;
static u32 now_;
static double CX, CY;
static void (*news_)(void);
static char error_[200];

static const char *cache_dir(void) {
    static char d[PATH_MAX];
    if (!*d) snprintf(d, sizeof(d), "%s/.cache/maps", home_dir());
    return d;
}

static void darker(struct image *m) {  // the same map for the evening: light becomes dark, the kind of colour stays
    for (size_t i = 0; i < (size_t)m->w * m->h; i++) {
        int r = 255 - (m->px[i] >> 16 & 255), g = 255 - (m->px[i] >> 8 & 255), b = 255 - (m->px[i] & 255);
        int R_ = (-147 * r + 366 * g + 37 * b) >> 8, G = (109 * r + 110 * g + 37 * b) >> 8,
            B = (109 * r + 366 * g - 219 * b) >> 8;
        R_ = 18 + CLAMP(R_, 0, 255) * 205 / 255, G = 20 + CLAMP(G, 0, 255) * 205 / 255,
        B = 26 + CLAMP(B, 0, 255) * 205 / 255;
        m->px[i] = 0xFF000000 | R_ << 16 | G << 8 | B;
    }
}

static struct image *opened(const void *d, size_t n, bool dark) {
    int w, h;
    if (!d || !image_size(d, n, &w, &h) || w != h || (w != 256 && w != 512)) return NULL;
    struct image *m = image_decode(d, n);
    if (m && dark) darker(m);
    return m;
}

static struct image *fetch(struct tile t, bool *retry) {
    int st = t.src & 255;
    bool dark = t.src >> 8;
    char p[PATH_MAX], url[300], dir[PATH_MAX];
    struct stat s;
    *retry = true;
    snprintf(p, sizeof(p), "%s/%s/%d/%ld/%ld.png", cache_dir(), MSTYLE[st].dir, t.z, t.x, t.y);
    size_t n = 0;
    char *b = read_file(p, &n);
    struct image *m = b ? opened(b, n, dark) : NULL;
    if (m && !stat(p, &s) && time(NULL) - s.st_mtime < OLD) return free(b), m;
    if (server()) snprintf(url, sizeof(url), "%s/tile/%d/%ld/%ld.png", server(), t.z, t.x, t.y);
    else snprintf(url, sizeof(url), MSTYLE[st].url, t.z, t.x, t.y);
    struct http_result r;
    struct http_opts o = { .agent = AGENT, .timeout = 20, .max_size = 2 << 20 };
    int e = http_get(url, &o, &r);
    pthread_mutex_lock(&mu);
    if (e) snprintf(error_, sizeof(error_), "%s", r.error);
    else if (r.status >= 400 && r.status != 404)
        snprintf(error_, sizeof(error_), "The map server answers with error %d.", r.status);
    else *error_ = 0;
    pthread_mutex_unlock(&mu);
    if (!e && r.status == 200) {
        struct image *q = opened(r.body, r.len, dark);
        if (q) {
            image_free(m), m = q;
            snprintf(dir, sizeof(dir), "%s/%s/%d/%ld", cache_dir(), MSTYLE[st].dir, t.z, t.x);
            if (!mkdirs(dir)) write_file(p, r.body, r.len);
        }
    } else if (!e && r.status == 404) *retry = false;
    if (!e || r.body) http_free(&r);
    free(b);
    return m;  // an old one is better than none
}

static double far_(const struct tile *t) {
    double k = 1.0 / (1L << t->z), dx = (t->x + .5) * k - CX, dy = (t->y + .5) * k - CY;
    return hypot(dx, dy) / k;
}

static void *worker(void *a) {
    (void)a;
    pthread_mutex_lock(&mu);
    while (!quit) {
        struct tile *t = NULL;
        for (int i = 0; i < MOST; i++)
            if (TL[i].st == 1 && (!t || far_(&TL[i]) < far_(t))) t = &TL[i];
        if (!t) {
            pthread_cond_wait(&go, &mu);
            continue;
        }
        t->st = 2;
        struct tile k = *t;
        pthread_mutex_unlock(&mu);
        bool retry;
        struct image *m = fetch(k, &retry);
        pthread_mutex_lock(&mu);
        t->m = m, t->st = m ? 3 : 4, t->again = now_s() + (retry ? 15 : 1e9);
        if (news_) news_();
    }
    pthread_mutex_unlock(&mu);
    draw_done();
    return NULL;
}

struct old {
    time_t t;
    off_t n;
    char *p;
};
static int by_age(const void *a, const void *b) {
    const struct old *x = a, *y = b;
    return x->t < y->t ? -1 : x->t > y->t;
}

static void collect(const char *dir, struct old **v, int *n, int *cap, int deep) {
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d));) {
        if (*e->d_name == '.') continue;
        char p[PATH_MAX];
        struct stat s;
        if (snprintf(p, sizeof(p), "%s/%s", dir, e->d_name) >= (int)sizeof(p) || lstat(p, &s)) continue;
        if (S_ISDIR(s.st_mode) && deep < 4) collect(p, v, n, cap, deep + 1);
        else if (S_ISREG(s.st_mode)) {
            if (*n == *cap) *v = realloc(*v, (*cap = *cap * 2 + 256) * sizeof(**v));
            (*v)[(*n)++] = (struct old){ s.st_mtime, s.st_size, strdup(p) };
        }
    }
    if (d) closedir(d);
}

static void *prune(void *a) {  // the oldest tiles go when there are too many; without a disk they lie in memory
    (void)a;
    nice(10);
    struct old *v = NULL;
    int n = 0, cap = 0;
    double all = 0, most = is_live() ? 16e6 : 200e6;
    collect(cache_dir(), &v, &n, &cap, 0);
    for (int i = 0; i < n; i++) all += v[i].n;
    if (all > most) {
        qsort(v, n, sizeof(*v), by_age);
        for (int i = 0; i < n && all > most * .8; i++)
            if (!unlink(v[i].p)) all -= v[i].n;
    }
    for (int i = 0; i < n; i++) free(v[i].p);
    free(v);
    return NULL;
}

void tiles_start(void (*news)(void)) {
    pthread_t p;
    news_ = news;
    if (!nth && !pthread_create(&p, NULL, prune, NULL)) pthread_detach(p);
    while (nth < 2 && !pthread_create(&th[nth], NULL, worker, NULL)) nth++;
}

void tiles_stop(void) {
    pthread_mutex_lock(&mu);
    quit = true;
    pthread_cond_broadcast(&go);
    pthread_mutex_unlock(&mu);
    // one that waits for a server may take its time: the program ends without it
}

void tiles_begin(int style, bool dark, double cx, double cy) {
    pthread_mutex_lock(&mu);
    now_++, src_ = style | dark << 8, CX = cx, CY = cy;
    pthread_mutex_unlock(&mu);
}

static struct tile *find(int z, long x, long y) {
    for (int i = 0; i < MOST; i++)
        if (TL[i].st && TL[i].z == z && TL[i].x == x && TL[i].y == y && TL[i].src == src_) return &TL[i];
    return NULL;
}

const struct image *tile_have(int z, long x, long y) {
    pthread_mutex_lock(&mu);
    struct tile *t = find(z, x, y);
    if (t && t->m) t->used = now_;
    const struct image *m = t ? t->m : NULL;
    pthread_mutex_unlock(&mu);
    return m;
}

const struct image *tile_get(int z, long x, long y) {
    pthread_mutex_lock(&mu);
    struct tile *t = find(z, x, y), *o = NULL;
    if (t) {
        t->used = now_;
        if (t->st == 4 && now_s() > t->again) t->st = 1, pthread_cond_signal(&go);
        pthread_mutex_unlock(&mu);
        return t->m;
    }
    for (int i = 0; i < MOST; i++)
        if (TL[i].st != 2 && TL[i].used != now_ && (!o || !TL[i].st || (o->st && TL[i].used < o->used))) o = &TL[i];
    if (o) {
        struct image *old = o->m;
        *o = (struct tile){ .src = src_, .z = z, .x = x, .y = y, .st = 1, .used = now_ };
        image_free(old), pthread_cond_signal(&go);
    }
    pthread_mutex_unlock(&mu);
    return NULL;
}

void tiles_end(void) {
    pthread_mutex_lock(&mu);
    int seen = 0, more = 0;
    for (int i = 0; i < MOST; i++) seen += TL[i].st == 3 && TL[i].used == now_;
    for (int i = 0; i < MOST; i++) {
        struct tile *t = &TL[i];
        if (t->used == now_ || t->st == 2) continue;
        // a few that were just seen stay for the way back
        if (t->st == 3 && now_ - t->used < 400 && more++ < seen / 4 + 6) continue;
        image_free(t->m), *t = (struct tile){ 0 };
    }
    pthread_mutex_unlock(&mu);
}

const char *tiles_error(void) {
    static char e[200];
    pthread_mutex_lock(&mu);
    snprintf(e, sizeof(e), "%s", error_);
    pthread_mutex_unlock(&mu);
    return e;
}

int tiles_waiting(void) {
    int n = 0;
    pthread_mutex_lock(&mu);
    for (int i = 0; i < MOST; i++) n += TL[i].st == 1 || TL[i].st == 2;
    pthread_mutex_unlock(&mu);
    return n;
}

// ---- questions
// ----------------------------------------------------------------------------------------------------------------------------
static void quoted(char *o, int size, const char *s) {  // for an address
    int n = 0;
    for (; *s && n < size - 4; s++)
        if (isalnum((unsigned char)*s) || strchr("-_.~", *s)) o[n++] = *s;
        else n += snprintf(o + n, size - n, "%%%02X", (unsigned char)*s);
    o[n] = 0;
}

static struct js *answer(const char *url, const char *body, struct http_result *r, char *err, int en) {
    static double last;
    pthread_mutex_lock(&two);  // one question in a second is what the servers ask for
    double wait = last + 1.05 - now_s();
    if (wait > 0 && !server()) usleep(wait * 1e6);
    last = now_s();
    pthread_mutex_unlock(&two);
    struct http_opts o = { .agent = AGENT, .timeout = 25, .max_size = 12 << 20, .headers = "Accept-Language: en\r\n" };
    if (body)
        o.method = "POST", o.body = body, o.body_len = strlen(body),
        o.headers = "Content-Type: application/x-www-form-urlencoded\r\n";
    if (http_get(url, &o, r))
        return snprintf(err, en, "%s", *r->error ? r->error : "There is no connection to the internet."), NULL;
    struct js *j = r->body ? js_read(r->body) : NULL;
    if (r->status != 200 || !j) {
        const char *m = j ? js_str(j, "message") : "";
        snprintf(err, en, "%s",
            *m ? m
                : r->status == 429 ? "The server has too much to do. Please try again in a minute."
                                   : sfmt("The server answers with error %d.", r->status == 200 ? 0 : r->status));
        js_free(j), http_free(r);
        return NULL;
    }
    return j;
}

static const char *kind_icon(const char *cat, const char *type) {
    static const struct {
        const char *in, *icon;
    } K[] = { { " restaurant fast_food food_court ", "meal" }, { " cafe pub bar ", "cup" },
        { " fuel charging_station ", "bolt" }, { " atm bank bureau_de_change ", "bank" },
        { " pharmacy hospital clinic doctors ", "heart" }, { " hotel hostel guest_house motel ", "home" },
        { " parking ", "car" }, { " bus_stop bus_station ", "bus" }, { " station halt railway ", "train" },
        { " aerodrome ", "plane" }, { " park garden forest wood ", "leaf" },
        { " city town village suburb administrative ", "home" },
        { " museum attraction monument castle artwork viewpoint ", "star" },
        { " school college university library ", "book" } };
    for (int i = 0; i < LEN(K); i++)
        if (*type && strstr(K[i].in, sfmt(" %s ", type)) && icon_exists(K[i].icon)) return K[i].icon;
    if (!strcmp(cat, "shop")) return "cart";
    return "pin";
}

static void place_of(const struct js *q, struct place *p) {
    memset(p, 0, sizeof(*p));
    p->lat = js_num(q, "lat"), p->lon = js_num(q, "lon");
    const char *all = js_str(q, "display_name"), *n = js_str(q, "name");
    int l = strcspn(all, ",");
    if (*n) snprintf(p->name, sizeof(p->name), "%s", n);
    else snprintf(p->name, sizeof(p->name), "%.*s", l, all);
    const char *rest = all;
    if (!strncmp(all, p->name, strlen(p->name)) && all[strlen(p->name)] == ',') rest = all + strlen(p->name) + 1;
    while (*rest == ' ') rest++;
    snprintf(p->about, sizeof(p->about), "%s", rest);
    snprintf(p->kind, sizeof(p->kind), "%s", kind_icon(js_str(q, "category"), js_str(q, "type")));
    const struct js *b = js_get(q, "boundingbox");
    if (b && b->n == 4) {
        double y0 = map_y(js_num(b, "1")), y1 = map_y(js_num(b, "0")), x0 = map_x(js_num(b, "2")),
               x1 = map_x(js_num(b, "3"));
        p->w = clampf(fabs(x1 - x0), 0, 1), p->h = clampf(fabs(y1 - y0), 0, 1);
    }
}

static bool where_ok(const struct place *p) { return fabs(p->lat) <= 90 && fabs(p->lon) <= 180 && (p->lat || p->lon); }

int ask_places(const char *what, double cx, double cy, double w, struct place *o, int most, char *err, int en) {
    char q[900], url[1600];
    quoted(q, sizeof(q), what);
    // places in sight come first, others too
    snprintf(url, sizeof(url), "%s/search?format=jsonv2&limit=%d&q=%s&viewbox=%.5f,%.5f,%.5f,%.5f",
        server() ? server() : "https://nominatim.openstreetmap.org", MIN(most, 20), q, map_lon(MAX(cx - w / 2, 0)),
        map_lat(MAX(cy - w / 2, 0)), map_lon(MIN(cx + w / 2, .999999)), map_lat(MIN(cy + w / 2, 1)));
    struct http_result r;
    struct js *j = answer(url, NULL, &r, err, en);
    if (!j) return -1;
    int n = 0;
    for (const struct js *k = j->type == JS_LIST ? j->first : NULL; k && n < most; k = k->next) {
        place_of(k, &o[n]);
        n += where_ok(&o[n]);
    }
    js_free(j), http_free(&r);
    return n;
}

bool ask_here(double lat, double lon, struct place *o, char *err, int en) {
    char url[300];
    snprintf(url, sizeof(url), "%s/reverse?format=jsonv2&zoom=18&lat=%.6f&lon=%.6f",
        server() ? server() : "https://nominatim.openstreetmap.org", lat, lon);
    struct http_result r;
    struct js *j = answer(url, NULL, &r, err, en);
    if (!j) return false;
    const char *e = js_str(j, "error");
    if (*e) return snprintf(err, en, "Nothing is known about this place."), js_free(j), http_free(&r), false;
    place_of(j, o), o->lat = lat, o->lon = lon;
    js_free(j), http_free(&r);
    return true;
}

int ask_near(
    const char *filter, double x0, double y0, double x1, double y1, struct place *o, int most, char *err, int en) {
    char q[900], body[2800];
    snprintf(q, sizeof(q), "[out:json][timeout:20];nwr%s(%.5f,%.5f,%.5f,%.5f);out center %d;", filter, map_lat(y1),
        map_lon(x0), map_lat(y0), map_lon(MIN(x1, .999999)), most);
    memcpy(body, "data=", 6), quoted(body + 5, sizeof(body) - 5, q);
    struct http_result r;
    struct js *j =
        answer(server() ? sfmt("%s/near", server()) : "https://overpass-api.de/api/interpreter", body, &r, err, en);
    if (!j) return -1;
    int n = 0;
    const struct js *l = js_get(j, "elements");
    for (const struct js *k = l ? l->first : NULL; k && n < most; k = k->next) {
        struct place *p = &o[n];
        memset(p, 0, sizeof(*p));
        const char *at = js_get(k, "center") ? "center." : "";
        p->lat = js_num(k, sfmt("%slat", at)), p->lon = js_num(k, sfmt("%slon", at));
        const struct js *t = js_get(k, "tags");
        const char *nm = js_str(t, "name:en");
        if (!*nm) nm = js_str(t, "name");
        const char *type = js_str(t, "amenity"), *cat = "";
        if (!*type) type = js_str(t, "tourism");
        if (!*type) type = js_str(t, "shop"), cat = "shop";
        char kind[60];
        snprintf(kind, sizeof(kind), "%s", *type ? type : "place");
        for (char *c = kind; *c; c++)
            if (*c == '_') *c = ' ';
        *kind = toupper((unsigned char)*kind);
        snprintf(p->name, sizeof(p->name), "%s", *nm ? nm : kind);
        const char *S[] = { *nm ? kind : "", js_str(t, "cuisine"), js_str(t, "addr:street"), js_str(t, "opening_hours"),
            js_str(t, "phone") };
        for (int i = 0, m = 0; i < LEN(S); i++)
            if (*S[i] && m < (int)sizeof(p->about) - 8)
                m += snprintf(p->about + m, sizeof(p->about) - m, "%s%s", m ? " · " : "", S[i]);
        snprintf(p->kind, sizeof(p->kind), "%s", kind_icon(cat, type));
        n += where_ok(p);
    }
    js_free(j), http_free(&r);
    return n;
}

static int unpack(const char *s, double **q) {  // a line as OSRM packs it: 5 digits after the point
    int n = 0, cap = 0;
    long v[2] = { 0, 0 };
    *q = NULL;
    while (*s) {
        for (int k = 0; k < 2; k++) {
            unsigned long r = 0;
            int sh = 0, c;
            do {
                if (!*s || sh > 40) return n;
                c = *s++ - 63, r |= (unsigned long)(c & 31) << sh, sh += 5;
            } while (c >= 32);
            v[k] += r & 1 ? ~(long)(r >> 1) : (long)(r >> 1);
        }
        if (labs(v[0]) > 9000000 || labs(v[1]) > 18100000) return n;
        if (n == cap) *q = realloc(*q, (cap = cap * 2 + 256) * 16);
        (*q)[n * 2] = map_x(v[1] / 1e5), (*q)[n * 2 + 1] = map_y(v[0] / 1e5), n++;
    }
    return n;
}

static void step_text(const struct js *t, struct mstep *o) {
    const char *type = js_str(t, "maneuver.type"), *mod = js_str(t, "maneuver.modifier"), *name = js_str(t, "name"),
               *ref = js_str(t, "ref");
    char road[120];
    snprintf(road, sizeof(road), "%s%s%s", name, *name && *ref ? ", " : "", ref);
    const char *on = *road ? sfmt(" onto %s", road) : "",
               *to = !strcmp(mod, "uturn") ? "Turn around"
        : strstr(mod, "sharp left")        ? "Turn sharp left"
        : strstr(mod, "slight left")       ? "Bear left"
        : strstr(mod, "left")              ? "Turn left"
        : strstr(mod, "sharp right")       ? "Turn sharp right"
        : strstr(mod, "slight right")      ? "Bear right"
        : strstr(mod, "right")             ? "Turn right"
                                           : "Go straight on";
    o->icon = strstr(mod, "left") ? "arrow-left"
        : strstr(mod, "right")    ? "arrow-right"
        : !strcmp(mod, "uturn")   ? "arrow-down"
                                  : "arrow-up";
    if (!strcmp(type, "depart"))
        snprintf(o->text, sizeof(o->text), "Start%s%s", *road ? " on " : "", road), o->icon = "flag";
    else if (!strcmp(type, "arrive"))
        snprintf(o->text, sizeof(o->text), "You are there%s",
            strstr(mod, "left")        ? ", on the left"
                : strstr(mod, "right") ? ", on the right"
                                       : ""),
            o->icon = "pin";
    else if (!strcmp(type, "roundabout") || !strcmp(type, "rotary")) {
        int e = js_num(t, "maneuver.exit");
        snprintf(o->text, sizeof(o->text), "At the roundabout take the %s exit%s",
            e == 1       ? "first"
                : e == 2 ? "second"
                : e == 3 ? "third"
                : e == 4 ? "fourth"
                : e > 4  ? sfmt("%dth", e)
                         : "right",
            on),
            o->icon = "refresh";
    } else if (!strcmp(type, "merge")) snprintf(o->text, sizeof(o->text), "Merge%s", on);
    else if (!strcmp(type, "on ramp")) snprintf(o->text, sizeof(o->text), "Take the ramp%s", on);
    else if (!strcmp(type, "off ramp")) snprintf(o->text, sizeof(o->text), "Take the exit%s", on);
    else if (!strcmp(type, "fork"))
        snprintf(o->text, sizeof(o->text), "Keep %s%s",
            strstr(mod, "left")        ? "left"
                : strstr(mod, "right") ? "right"
                                       : "straight on",
            on);
    else if (!strcmp(type, "new name") || !strcmp(type, "continue"))
        snprintf(o->text, sizeof(o->text), "%s%s", strstr(mod, "left") || strstr(mod, "right") ? to : "Go on",
            *road ? sfmt(" on %s", road) : "");
    else snprintf(o->text, sizeof(o->text), "%s%s", to, on);
}

int ask_route(int how, const double *xy, int n, struct line *o, int most, char *err, int en) {
    char url[1200];
    static const char *const H[] = { "car", "bike", "foot" };
    int k = snprintf(url, sizeof(url), "%s/routed-%s/route/v1/driving/",
        server() ? server() : "https://routing.openstreetmap.de", H[CLAMP(how, 0, 2)]);
    for (int i = 0; i < n && k < 1000; i++)
        k +=
            snprintf(url + k, sizeof(url) - k, "%s%.6f,%.6f", i ? ";" : "", map_lon(xy[i * 2]), map_lat(xy[i * 2 + 1]));
    snprintf(url + k, sizeof(url) - k, "?overview=full&geometries=polyline&steps=true&alternatives=%s",
        n == 2 && most > 1 ? "true" : "false");
    struct http_result r;
    struct js *j = answer(url, NULL, &r, err, en);
    if (!j) return -1;
    int m = 0;
    const struct js *l = js_get(j, "routes");
    for (const struct js *q = l ? l->first : NULL; q && m < most; q = q->next) {
        struct line *t = &o[m];
        memset(t, 0, sizeof(*t));
        t->m = js_num(q, "distance"), t->s = js_num(q, "duration"), t->n = unpack(js_str(q, "geometry"), &t->q);
        if (t->n < 2) {
            line_free(t);
            continue;
        }
        const struct js *legs = js_get(q, "legs");
        snprintf(t->name, sizeof(t->name), "%s", legs && legs->first ? js_str(legs->first, "summary") : "");
        int cap = 0, at = 0;
        for (const struct js *g = legs ? legs->first : NULL; g; g = g->next)
            for (const struct js *s = js_get(g, "steps") ? js_get(g, "steps")->first : NULL; s; s = s->next) {
                if (t->nst == cap) t->st = realloc(t->st, (cap = cap * 2 + 32) * sizeof(*t->st));
                struct mstep *p = &t->st[t->nst++];
                memset(p, 0, sizeof(*p));
                p->m = js_num(s, "distance"), p->s = js_num(s, "duration"), step_text(s, p);
                double x = map_x(js_num(s, "maneuver.location.0")), y = map_y(js_num(s, "maneuver.location.1")),
                       best = 1e9;
                for (int i = at; i < t->n; i++) {  // the point of the line that belongs to it
                    double d = hypot(t->q[i * 2] - x, t->q[i * 2 + 1] - y);
                    if (d < best) best = d, at = i;
                    if (best < 1e-9) break;
                }
                p->at = at;
            }
        m++;
    }
    js_free(j), http_free(&r);
    if (!m) snprintf(err, en, "No way was found between these places.");
    return m ? m : -1;
}

void line_free(struct line *l) { free(l->q), free(l->st), *l = (struct line){ 0 }; }

// ---- files with recorded ways, and coordinates
// ------------------------------------------------------------------------------------------------------
static bool attribute(const char *tag, const char *end, const char *name, double *v) {
    size_t n = strlen(name);
    for (const char *p = tag; p + n + 2 < end; p++)
        if (!strncmp(p, name, n) && p[n] == '=' && (p[n + 1] == '"' || p[n + 1] == '\'') &&
            (p == tag || isspace((unsigned char)p[-1]))) {
            char *e;
            *v = strtod(p + n + 2, &e);
            return e != p + n + 2;
        }
    return false;
}

static void inner(
    const char *from, const char *to, const char *name, char *o, int size) {  // the text of <name> between these
    char tag[40];
    snprintf(tag, sizeof(tag), "<%s>", name);
    const char *a = memmem(from, to - from, tag, strlen(tag)),
               *b = a ? memchr(a + strlen(tag), '<', to - a - strlen(tag)) : NULL;
    *o = 0;
    if (!b) return;
    if (!strncmp(a + strlen(tag), "<![CDATA[", 9)) a += 9, b = memmem(a, to - a, "]]>", 3);
    if (b) snprintf(o, size, "%.*s", (int)(b - a - strlen(tag)), a + strlen(tag));
}

bool gpx_read(const char *path, struct line *o, struct place *p, int *np, int most, char *err, int en) {
    size_t n;
    char *b = read_file(path, &n);
    memset(o, 0, sizeof(*o));
    int cap = 0, places = 0;
    double low = 1e9, was = 1e9;
    if (!b) return snprintf(err, en, "%s", strerror(errno)), false;
    const char *end = b + n;
    for (const char *s = b; (s = memchr(s, '<', end - s)); s++) {
        bool way = !strncmp(s, "<trkpt", 6) || !strncmp(s, "<rtept", 6), pt = !strncmp(s, "<wpt", 4);
        const char *e = way || pt ? memchr(s, '>', end - s) : NULL;
        if (!e) continue;
        double lat, lon;
        if (!attribute(s, e, "lat", &lat) || !attribute(s, e, "lon", &lon) || !(fabs(lat) <= 90) || !(fabs(lon) <= 180))
            continue;
        const char *close = e[-1] == '/' ? e : memmem(e, end - e, way ? "</" : "</wpt>", way ? 2 : 6);
        if (way) {
            if (o->n == cap) o->q = realloc(o->q, (cap = cap * 2 + 1024) * 16);
            double x = map_x(lon), y = map_y(lat);
            if (o->n) o->m += map_metres(o->q[o->n * 2 - 2], o->q[o->n * 2 - 1], x, y);
            o->q[o->n * 2] = x, o->q[o->n * 2 + 1] = y, o->n++;
            const char *next = memmem(e, end - e, "<ele>", 5), *stop = memmem(e, end - e, "trkpt>", 6);
            if (next && (!stop || next < stop)) {
                double h = strtod(next + 5, NULL);
                if (was > 1e8) low = h;
                if (h > low + 4) o->up += h - low, low = h;  // small steps up and down are only noise
                if (h < low) low = h;
                was = h;
            }
        } else if (places < most && close) {
            struct place *q = &p[places++];
            memset(q, 0, sizeof(*q));
            q->lat = lat, q->lon = lon, snprintf(q->kind, sizeof(q->kind), "flag");
            inner(e, close, "name", q->name, sizeof(q->name)), inner(e, close, "desc", q->about, sizeof(q->about));
            if (!*q->name) snprintf(q->name, sizeof(q->name), "Place %d", places);
        }
    }
    snprintf(o->name, sizeof(o->name), "%s", base_name(path));
    *np = places;
    free(b);
    if (!o->n && !places) return snprintf(err, en, "There is no way and no place in this file."), false;
    return true;
}

int gpx_write(const char *path, const struct line *l) {
    char *b = NULL;
    size_t n;
    FILE *f = open_memstream(&b, &n);
    fputs(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<gpx version=\"1.1\" creator=\"Vectra Maps\" xmlns=\"http://www.topografix.com/GPX/1/1\">\n<trk><name>",
        f);
    for (const char *s = l->name; *s; s++)
        if (*s == '<') fputs("&lt;", f);
        else if (*s == '&') fputs("&amp;", f);
        else fputc(*s, f);
    fputs("</name><trkseg>\n", f);
    for (int i = 0; i < l->n; i++)
        fprintf(f, "<trkpt lat=\"%.6f\" lon=\"%.6f\"/>\n", map_lat(l->q[i * 2 + 1]), map_lon(l->q[i * 2]));
    fputs("</trkseg></trk>\n</gpx>\n", f);
    fclose(f);
    int r = write_file(path, b, n);
    free(b);
    return r;
}

static bool angle(const char **s, double *v, char *side) {  // 28.61, 28°36'50"N, N 28 36.5
    const char *p = *s;
    *side = 0;
    while (*p == ' ' || *p == ',' || *p == ';') p++;
    if (strchr("NSEWnsew", *p) && *p) *side = toupper((unsigned char)*p++);
    while (*p == ' ') p++;
    char *e;
    double d[3] = { 0 }, sign = 1;
    int n = 0;
    if (*p == '-') sign = -1, p++;
    while (n < 3 && (isdigit((unsigned char)*p) != 0 || (*p == '.' && n))) {
        d[n++] = strtod(p, &e), p = e;
        bool mark = false;
        for (;;) {
            if (!strncmp(p, "°", 2) || !strncmp(p, "′", 3) || !strncmp(p, "″", 3))
                p += !strncmp(p, "°", 2) ? 2 : 3, mark = true;
            else if (*p == '\'' || *p == '"') p++, mark = true;
            else break;
        }
        const char *q = p;
        while (*q == ' ') q++;
        if (!mark) break;  // the next number is the other angle
        p = q;
    }
    if (!n) return false;
    while (*p == ' ') p++;
    if (!*side && *p && strchr("NSEWnsew", *p) && !isalpha((unsigned char)p[1])) *side = toupper((unsigned char)*p++);
    *v = sign * (d[0] + d[1] / 60 + d[2] / 3600);
    if (*side == 'S' || *side == 'W') *v = -*v;
    *s = p;
    return true;
}

bool coords_read(const char *s, double *lat, double *lon) {
    const char *q;
    double z;
    char a, b;
    if ((q = strstr(s, "#map=")) && sscanf(q, "#map=%lf/%lf/%lf", &z, lat, lon) == 3)
        return fabs(*lat) <= 90 && fabs(*lon) <= 180;
    if ((q = strstr(s, "mlat=")) && sscanf(q, "mlat=%lf&mlon=%lf", lat, lon) == 2)
        return fabs(*lat) <= 90 && fabs(*lon) <= 180;
    if ((q = strstr(s, "/@")) && sscanf(q, "/@%lf,%lf", lat, lon) == 2) return fabs(*lat) <= 90 && fabs(*lon) <= 180;
    if (!strncmp(s, "geo:", 4)) s += 4;
    if (!angle(&s, lat, &a) || !angle(&s, lon, &b)) return false;
    while (*s == ' ' || *s == ',') s++;
    if (*s && *s != '?') return false;  // a street with numbers
    if (a == 'E' || a == 'W') {
        double t = *lat;
        *lat = *lon, *lon = t;
    }
    return fabs(*lat) <= 90 && fabs(*lon) <= 180;
}
