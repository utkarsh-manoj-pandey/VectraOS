// SPDX-License-Identifier: GPL-3.0-or-later
// Veil: the browser. Tabs, the address field, loading, and everything that keeps visits private. The engine in web_*.c
// draws the pages.
//
// What Veil never does: run scripts, contact known trackers, send cookies to anybody but the site in the address field,
// tell a site where the visitor came from, write the history, cookies or pages to the disk. What it asks first: opening
// a site that has no encryption.
#include "web.h"
#include "http.h"
#include <semaphore.h>

static struct {
    char search[24], home[256];
    int bar, pics, zoom;
} O = { "", "about:start", 0, 1, 100 };

static char dir_conf[PATH_MAX], dir_down[PATH_MAX];
static struct ui *UI;
static bool locked;

static const struct {
    const char *name, *url;
} ENGINES[] = { { "DuckDuckGo", "https://html.duckduckgo.com/html/?q=" },
    { "Startpage", "https://www.startpage.com/do/search?query=" }, { "Brave", "https://search.brave.com/search?q=" },
    { "Mojeek", "https://www.mojeek.com/search?q=" },
    { "Marginalia", "https://old-search.marginalia.nu/search?query=" },
    { "Wikipedia", "https://en.wikipedia.org/w/index.php?search=" } };

// ---- small sets of names, used by all threads ---------------------------------------------------
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

// hosts the user has allowed without encryption, with a bad certificate, on the tracker list; sites without blocking
struct set {
    char *v[128];
    int n;
};

static struct set plain_ok, cert_ok, track_ok, shield_off;

static bool in_set(struct set *s, const char *h) {
    pthread_mutex_lock(&lock);
    bool r = false;
    for (int i = 0; i < s->n && !r; i++) r = !strcmp(s->v[i], h);
    pthread_mutex_unlock(&lock);
    return r;
}

static void set_add(struct set *s, const char *h) {
    if (in_set(s, h)) return;
    pthread_mutex_lock(&lock);
    if (s->n == LEN(s->v)) {
        free(s->v[0]);
        memmove(s->v, s->v + 1, sizeof(*s->v) * --s->n);
    }
    s->v[s->n++] = strdup(h);
    pthread_mutex_unlock(&lock);
}

static void set_del(struct set *s, const char *h) {
    pthread_mutex_lock(&lock);
    for (int i = 0; i < s->n; i++)
        if (!strcmp(s->v[i], h)) {
            free(s->v[i]);
            s->v[i] = s->v[--s->n];
            break;
        }
    pthread_mutex_unlock(&lock);
}

static void set_clear(struct set *s) {
    pthread_mutex_lock(&lock);
    for (int i = 0; i < s->n; i++) free(s->v[i]);
    s->n = 0;
    pthread_mutex_unlock(&lock);
}

// ---- addresses ----------------------------------------------------------------------------------
static bool is_web(const char *u) { return !strncasecmp(u, "http://", 7) || !strncasecmp(u, "https://", 8); }

static void host_of(const char *u, char o[256]) {
    *o = 0;
    const char *s = strstr(u, "://");
    if (!s) return;
    s += 3;
    int n = strcspn(s, "/?#");
    const char *at = memrchr(s, '@', n);
    if (at) {
        n -= at + 1 - s;
        s = at + 1;
    }
    int k = 0;
    while (k < n && k < 254 && s[k] != ':') {
        o[k] = tolower((u8)s[k]);
        k++;
    }
    while (k && o[k - 1] == '.') k--;
    o[k] = 0;
}

static bool has_port(const char *u) {
    const char *s = strstr(u, "://");
    if (!s) return false;
    s += 3;
    int n = strcspn(s, "/?#");
    const char *at = memrchr(s, '@', n), *c = at ? at : s;
    return memchr(c, ':', n - (c - s)) != NULL;
}

static bool numeric(const char *h) {
    int d = 0;
    for (const char *p = h; *p; p++)
        if (*p == '.') d++;
        else if (!isdigit((u8)*p)) return false;
    return d == 3;
}

static bool is_local(const char *h) {
    int a = 0, b = 0;
    size_t n = strlen(h);
    if (numeric(h)) {
        sscanf(h, "%d.%d", &a, &b);
        return a == 127 || a == 10 || a == 0 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b < 32) ||
            (a == 169 && b == 254);
    }
    return !strchr(h, '.') || (n > 6 && !strcmp(h + n - 6, ".local")) || (n > 4 && !strcmp(h + n - 4, ".lan")) ||
        (n > 5 && !strcmp(h + n - 5, ".home")) || (n > 10 && !strcmp(h + n - 10, ".localhost"));
}

// The part of a name that belongs to one owner: "news.bbc.co.uk" -> "bbc.co.uk". Cookies and addresses are only shared
// inside it.
static const char *site_of(const char *h) {
    static const char *const SECOND[] = { "co", "com", "org", "net", "gov", "edu", "ac", "or", "ne", "go", "gob",
        "gouv", "nom", "mil", "sch", "ltd", "plc", "me", "id", "res", "nic", "web", "in" },
                             *const SHARED[] = { "github.io", "gitlab.io", "pages.dev", "workers.dev", "netlify.app",
                                 "vercel.app", "web.app", "firebaseapp.com", "herokuapp.com", "blogspot.com",
                                 "wordpress.com", "cloudfront.net", "amazonaws.com", "azurewebsites.net",
                                 "neocities.org", "codeberg.page", "sourceforge.io", "readthedocs.io", "fly.dev",
                                 "onrender.com", "myshopify.com", "tumblr.com", "substack.com" };
    if (numeric(h)) return h;
    const char *l[8];
    int n = 0;
    for (const char *p = h + strlen(h); p > h && n < 8; p--)
        if (p[-1] == '.' || p - 1 == h) { l[n++] = p[-1] == '.' ? p : p - 1; }
    if (n < 3) return n == 2 && *h != '.' ? h : n ? l[n - 1] : h;
    const char *two = l[1];
    for (int i = 0; i < LEN(SHARED); i++)
        if (!strcmp(two, SHARED[i])) return l[2];
    int k = strcspn(two, ".");
    if (strlen(l[0]) == 2)
        for (int i = 0; i < LEN(SECOND); i++)
            if ((int)strlen(SECOND[i]) == k && !strncmp(SECOND[i], two, k)) return l[2];
    return two;
}

static bool same_site(const char *a, const char *b) { return !strcmp(site_of(a), site_of(b)); }
static const char *const TRACKERS =  // advertising, analytics and data trade; subdomains are included
    " google-analytics.com googletagmanager.com googletagservices.com googlesyndication.com googleadservices.com doubleclick.net 2mdn.net admob.com app-measurement.com crashlytics.com adservice.google.com analytics.google.com facebook.net connect.facebook.net pixel.facebook.com atdmt.com hotjar.com hotjar.io mixpanel.com segment.com segment.io amplitude.com fullstory.com mouseflow.com crazyegg.com clicktale.net inspectlet.com luckyorange.com"
    " quantserve.com quantcount.com scorecardresearch.com chartbeat.com chartbeat.net nr-data.net optimizely.com adnxs.com adsrvr.org rubiconproject.com pubmatic.com openx.net criteo.com criteo.net taboola.com outbrain.com casalemedia.com indexww.com bidswitch.net smartadserver.com adform.net adroll.com amazon-adsystem.com media.net moatads.com moatpixel.com doubleverify.com adsafeprotected.com bluekai.com bkrtx.com demdex.net omtrdc.net everesttech.net 2o7.net adobedtm.com"
    " krxd.net exelator.com agkn.com rlcdn.com tapad.com crwdcntrl.net eyeota.net mathtag.com turn.com w55c.net serving-sys.com flashtalking.com yieldmo.com sharethrough.com 3lift.com teads.tv spotxchange.com springserve.com gumgum.com lijit.com contextweb.com sonobi.com emxdgt.com 33across.com id5-sync.com adkernel.com adition.com mc.yandex.ru an.yandex.ru top-fwz1.mail.ru counter.yadro.ru hm.baidu.com cnzz.com umeng.com statcounter.com histats.com getclicky.com heapanalytics.com"
    " kissmetrics.com pardot.com marketo.net marketo.com hs-analytics.net hs-scripts.com hsadspixel.net track.hubspot.com bat.bing.com clarity.ms ads-twitter.com analytics.twitter.com ads.linkedin.com px.ads.linkedin.com snap.licdn.com analytics.tiktok.com ct.pinterest.com tr.snapchat.com sc-static.net branch.io appsflyer.com adjust.com kochava.com singular.net onesignal.com addthis.com sharethis.com matomo.cloud piwik.pro parsely.com permutive.com cxense.com klaviyo.com exoclick.com popads.net"
    " popcash.net propellerads.com trafficjunky.net juicyads.com adcolony.com unityads.unity3d.com vungle.com applovin.com inmobi.com mopub.com smaato.net zedo.com revcontent.com mgid.com infolinks.com bidvertiser.com buysellads.com ad-delivery.net adsymptotic.com simpli.fi stackadapt.com tribalfusion.com undertone.com yieldlab.net zemanta.com nuggad.net ioam.de etracker.com webtrekk.net wt-eu02.net econda-monitor.de xiti.com weborama.fr eulerian.net ligatus.com plista.com emetriq.de theadex.com"
    " tiqcdn.com tealiumiq.com ensighten.com bounceexchange.com bouncex.net visualwebsiteoptimizer.com abtasty.com kameleoon.eu dynamicyield.com monetate.net evergage.com sitescout.com tremorhub.com bttrack.com adgrx.com adtechus.com advertising.com atwola.com ads.yahoo.com analytics.yahoo.com flurry.com imrworldwide.com betweendigital.com adriver.ru adfox.ru tns-counter.ru counter.rambler.ru openstat.net gemius.pl creativecdn.com mparticle.com rudderlabs.com posthog.com logrocket.io smartlook.com"
    " contentsquare.net glassboxdigital.io quantummetric.com sessioncam.com foresee.com siteintercept.qualtrics.com adblade.com adzerk.net servedby-buysellads.com liadm.com pippio.com bidr.io rfihub.com rfihub.net innovid.com videologygroup.com brightcove-analytics.com conviva.com nielsen-online.com adlightning.com confiant-integrations.net truoptik.com zeotap.com adhigh.net admixer.net adtelligent.com advertserve.com aniview.com audienceproject.com netmng.com owneriq.net semasio.net sitemeter.com ";
static u32 th[1024];

static u32 hash_n(const char *s, int n) {
    u32 h = 2166136261u;
    for (int i = 0; i < n; i++) h = (h ^ (u8)s[i]) * 16777619u;
    return h | 1;
}

static void trackers_init(void) {
    for (const char *p = TRACKERS; *p;) {
        while (*p == ' ') p++;
        int n = strcspn(p, " ");
        if (!n) break;
        u32 h = hash_n(p, n), i = h & 1023;
        while (th[i]) i = (i + 1) & 1023;
        th[i] = h;
        p += n;
    }
}

static bool tracker(const char *h) {
    if (!P.tracker_block) return false;
    for (const char *p = h; p; p = strchr(p, '.'), p += p != NULL) {
        int n = strlen(p);
        u32 k = hash_n(p, n);
        for (u32 i = k & 1023; th[i]; i = (i + 1) & 1023)
            if (th[i] == k) {
                const char *f = strstr(TRACKERS, p);
                while (f && !(f[-1] == ' ' && f[n] == ' ')) f = strstr(f + 1, p);
                if (f) return !in_set(&track_ok, h);
            }
        if (!strchr(p, '.')) break;
    }
    return false;
}

static void unquote(const char *s, int n, char *o, int size) {
    int k = 0;
    for (int i = 0; i < n && k < size - 1; i++)
        if (s[i] == '%' && i + 2 < n + 0 && isxdigit((u8)s[i + 1]) && isxdigit((u8)s[i + 2])) {
            char h[3] = { s[i + 1], s[i + 2], 0 };
            char c = strtol(h, NULL, 16);
            if (c) o[k++] = c;
            i += 2;
        } else o[k++] = s[i] == '+' ? ' ' : s[i];
    o[k] = 0;
}

static bool arg_of(const char *u, const char *name, char *o, int size) {
    const char *q = strchr(u, '?');
    int l = strlen(name);
    while (q && *q && *q != '#') {
        q++;
        int n = strcspn(q, "&#");
        if (n > l && !strncmp(q, name, l) && q[l] == '=') {
            unquote(q + l + 1, n - l - 1, o, size);
            return true;
        }
        q += n;
    }
    return false;
}

static bool ad_param(const char *s, int n) {
    static const char *const BAD[] = { "fbclid", "gclid", "gclsrc", "dclid", "wbraid", "gbraid", "msclkid", "yclid",
        "twclid", "ttclid", "igshid", "igsh", "mc_cid", "mc_eid", "_hsenc", "_hsmi", "__hstc", "__hsfp", "mkt_tok",
        "vero_id", "vero_conv", "oly_anon_id", "oly_enc_id", "_openstat", "wickedid", "rb_clickid", "epik", "s_cid",
        "ref_src", "_ga", "_gl", "_kx", "_branch_match_id", "srsltid", "ml_subscriber", "ml_subscriber_hash" };
    n = MIN(n, (int)strcspn(s, "="));
    if (n > 4 && !strncmp(s, "utm_", 4)) return true;
    for (int i = 0; i < LEN(BAD); i++)
        if ((int)strlen(BAD[i]) == n && !strncmp(BAD[i], s, n)) return true;
    return false;
}

// without the marks that follow a visitor from site to site, and straight to the goal of a counting link
static void clean(char *u, size_t size) {
    char h[256], t[2048];
    for (int i = 0; i < 3; i++) {
        host_of(u, h);
        const char *p = strstr(u, "://");
        if (!p) return;
        p += 3;
        p += strcspn(p, "/?#");
        bool go = (strstr(h, "duckduckgo.com") && !strncmp(p, "/l/", 3) && arg_of(u, "uddg", t, sizeof(t))) ||
            (!strncmp(site_of(h), "google.", 7) && !strncmp(p, "/url", 4) &&
                (arg_of(u, "q", t, sizeof(t)) || arg_of(u, "url", t, sizeof(t)))) ||
            (!strcmp(site_of(h), "facebook.com") && !strncmp(p, "/l.php", 6) && arg_of(u, "u", t, sizeof(t))) ||
            (!strcmp(h, "out.reddit.com") && arg_of(u, "url", t, sizeof(t)));
        if (!go || !is_web(t)) break;
        snprintf(u, size, "%s", t);
    }
    char *q = strchr(u, '?'), *f = strchr(u, '#');
    if (!q || (f && f < q)) return;
    char *o = q + 1, *s = q + 1;
    bool any = false;
    while (*s && *s != '#') {
        int n = strcspn(s, "&#");
        if (n && !ad_param(s, n)) {
            if (any) *o++ = '&';
            memmove(o, s, n);
            o += n;
            any = true;
        }
        s += n;
        if (*s == '&') s++;
    }
    if (!any) o--;
    memmove(o, s, strlen(s) + 1);
}

static void quote(struct str *o, const char *s) {
    for (; *s; s++)
        if (isalnum((u8)*s) || strchr("-_.~", *s)) put(o, s, 1);
        else if (*s == ' ') put(o, "+", 1);
        else putf(o, "%%%02X", (u8)*s);
}

static void search_for(const char *q, char *o, size_t n) {
    int e = 0;
    for (int i = 0; i < LEN(ENGINES); i++)
        if (!strcmp(ENGINES[i].name, O.search)) e = i;
    struct str s = { 0 };
    put(&s, ENGINES[e].url, -1);
    quote(&s, q);
    snprintf(o, n, "%s", s.b);
    free(s.b);
}

// what was typed: an address, or words to search for (returns true)
static bool to_address(const char *in, char *o, size_t n) {
    while (isspace((u8)*in)) in++;
    char s[2048];
    snprintf(s, sizeof(s), "%s", in);
    int l = strlen(s);
    while (l && isspace((u8)s[l - 1])) s[--l] = 0;
    if (!l) {
        snprintf(o, n, "about:blank");
        return false;
    }
    if (*s == '?') {
        search_for(s + 1 + strspn(s + 1, " "), o, n);
        return true;
    }
    if (*s == '/') {
        snprintf(o, n, "file://%s", s);
        return false;
    }
    static const char *const OWN[] = { "http://", "https://", "file://", "about:", "view-source:" };
    for (int i = 0; i < LEN(OWN); i++)
        if (!strncasecmp(s, OWN[i], strlen(OWN[i]))) {
            snprintf(o, n, "%s", s);
            return false;
        }
    if (strpbrk(s, " \"<>{}|\\^`")) {
        search_for(s, o, n);
        return true;
    }
    char h[256];
    int k = strcspn(s, "/?#:");
    snprintf(h, sizeof(h), "%.*s", MIN(k, 255), s);
    const char *dot = strrchr(h, '.');
    bool port = s[k] == ':' && isdigit((u8)s[k + 1]),
         ok = port || !strcasecmp(h, "localhost") || numeric(h) ||
        (dot && dot > h && strlen(dot + 1) >= 2 && !strstr(h, "..") && !isdigit((u8)dot[1]));
    if (!ok || strchr(h, '@')) {
        search_for(s, o, n);
        return true;
    }
    snprintf(o, n, "http://%s", s);
    return false;
}

// ---- cookies: in memory, and only for the site in the address field -----------------------------
struct cookie {
    char *name, *val;
    char domain[128], path[128];
    bool own, secure;
    time_t end;
};

static struct cookie jar[400];
static int njar;

static void cookie_del(int i) {
    free(jar[i].name);
    free(jar[i].val);
    jar[i] = jar[--njar];
}

static bool cookie_fits(const struct cookie *c, const char *h) {
    int n = strlen(h), k = strlen(c->domain);
    return !strcmp(h, c->domain) || (!c->own && n > k && h[n - k - 1] == '.' && !strcmp(h + n - k, c->domain));
}

static void path_of(const char *u, char *o, int n) {
    const char *s = strstr(u, "://");
    s = s ? s + 3 : u;
    s += strcspn(s, "/?#");
    if (*s != '/') {
        strcpy(o, "/");
        return;
    }
    snprintf(o, n, "%.*s", MIN((int)strcspn(s, "?#"), n - 1), s);
}

static void cookies_take(const char *u, const char *h, const struct http_result *r) {
    char dp[128];
    path_of(u, dp, sizeof(dp));
    char *sl = strrchr(dp, '/');
    if (sl) sl[sl == dp] = 0;
    time_t now = time(NULL);
    pthread_mutex_lock(&lock);
    for (const char *p = r->headers; p && *p;) {
        size_t e = strcspn(p, "\n");
        if (strncasecmp(p, "set-cookie:", 11)) {
            p += e + (p[e] == '\n');
            continue;
        }
        char b[5000];
        snprintf(b, sizeof(b), "%.*s", (int)MIN(e - 11, sizeof(b) - 1), p + 11);
        p += e + (p[e] == '\n');
        char *save = NULL, *t = strtok_r(b, ";", &save);
        if (!t) continue;
        while (*t == ' ') t++;
        char *eq = strchr(t, '=');
        if (!eq || eq == t) continue;
        *eq = 0;
        struct cookie c = { .own = true };
        snprintf(c.domain, sizeof(c.domain), "%s", h);
        snprintf(c.path, sizeof(c.path), "%s", dp);
        bool bad = false, age = false;
        char *val = eq + 1;
        int vl = strlen(val);
        while (vl && val[vl - 1] == ' ') val[--vl] = 0;
        while ((t = strtok_r(NULL, ";", &save))) {
            while (*t == ' ') t++;
            char *v = strchr(t, '=');
            if (v) *v++ = 0;
            else v = "";
            if (!strcasecmp(t, "domain")) {
                if (*v == '.') v++;
                struct cookie k = { 0 };
                snprintf(k.domain, sizeof(k.domain), "%s", v);
                for (char *q = k.domain; *q; q++) *q = tolower((u8)*q);
                if (!*v) continue;
                if (!cookie_fits(&k, h) || strlen(k.domain) < strlen(site_of(h))) bad = true;
                else {
                    strcpy(c.domain, k.domain);
                    c.own = false;
                }
            } else if (!strcasecmp(t, "path")) {
                if (*v == '/') snprintf(c.path, sizeof(c.path), "%s", v);
            } else if (!strcasecmp(t, "secure")) c.secure = true;
            else if (!strcasecmp(t, "max-age")) {
                long a = atol(v);
                c.end = a <= 0 ? 1 : now + a;
                age = true;
            } else if (!strcasecmp(t, "expires") && !age) {
                struct tm m = { 0 };
                char mon[4] = "";
                static const char MO[] = "janfebmaraprmayjunjulaugsepoctnovdec";
                const char *q = v;
                while (*q && !isdigit((u8)*q)) q++;
                if (sscanf(q, "%d%*[ -]%3[A-Za-z]%*[ -]%d %d:%d:%d", &m.tm_mday, mon, &m.tm_year, &m.tm_hour, &m.tm_min,
                        &m.tm_sec) >= 3) {
                    for (char *z = mon; *z; z++) *z = tolower((u8)*z);
                    const char *f = strstr(MO, mon);
                    m.tm_mon = f ? (f - MO) / 3 : 0;
                    if (m.tm_year < 70) m.tm_year += 100;
                    else if (m.tm_year >= 1900) m.tm_year -= 1900;
                    c.end = timegm(&m);
                    if (c.end <= 0) c.end = 1;
                }
            }
        }
        if (bad || (c.secure && !r->secure)) continue;
        for (int i = 0; i < njar; i++)
            if (!strcmp(jar[i].name, eq - strlen(b) >= b ? b + strspn(b, " ") : b) &&
                !strcmp(jar[i].domain, c.domain) && !strcmp(jar[i].path, c.path)) {
                cookie_del(i);
                break;
            }
        if (c.end && c.end <= now) continue;
        if (njar == LEN(jar)) cookie_del(0);
        c.name = strdup(b + strspn(b, " "));
        c.val = strdup(val);
        jar[njar++] = c;
    }
    pthread_mutex_unlock(&lock);
}

static int cookies_give(const char *u, const char *h, bool secure, char *o, int size) {
    char p[1024];
    path_of(u, p, sizeof(p));
    int n = 0;
    time_t now = time(NULL);
    pthread_mutex_lock(&lock);
    for (int i = njar - 1; i >= 0; i--)
        if (jar[i].end && jar[i].end <= now) cookie_del(i);
    for (int i = 0; i < njar; i++) {
        struct cookie *c = &jar[i];
        int l = strlen(c->path);
        if (!cookie_fits(c, h) || (c->secure && !secure) || strncmp(p, c->path, l) ||
            (c->path[l - 1] != '/' && p[l] && p[l] != '/'))
            continue;
        int k = strlen(c->name) + strlen(c->val) + 3;
        if (n + k + 16 > size) break;
        n += sprintf(o + n, "%s%s=%s", n ? "; " : "Cookie: ", c->name, c->val);
    }
    pthread_mutex_unlock(&lock);
    if (n) n += sprintf(o + n, "\r\n");
    return n;
}

static int cookies_of(const char *site, bool erase) {
    int n = 0;
    pthread_mutex_lock(&lock);
    for (int i = njar - 1; i >= 0; i--)
        if (!site || !strcmp(site_of(jar[i].domain), site)) {
            n++;
            if (erase) cookie_del(i);
        }
    pthread_mutex_unlock(&lock);
    return n;
}

// ---- style sheets and pictures of this session, in memory ---------------------------------------
static struct kept {
    char *key, *data, type[64], charset[32];
    size_t n;
    double used;
} cache[300];

static int ncache;
static size_t cached, cache_max = 12 << 20;

static void cache_drop(int i) {
    cached -= cache[i].n;
    free(cache[i].key);
    free(cache[i].data);
    cache[i] = cache[--ncache];
}

// every site has its own, so that no site can find out what another one has loaded
static char *cache_key(const char *site, const char *url) {
    char *k;
    return asprintf(&k, "%s %s", site ? site : "", url) < 0 ? NULL : k;
}

// ---- loading ------------------------------------------------------------------------------------
enum { J_PAGE, J_SHEET, J_PIC, J_ICON, J_SAVE };
enum { E_OK, E_NET, E_PLAINTEXT, E_CERT, E_TRACKER, E_STOP, E_READ };

struct job {
    // the question
    struct job *next;
    int kind, tab, how, to;
    bool fresh, cross, shield;
    struct page *page;
    double born, t0;
    char *url, *body, *from, *site;
    // the answer
    int err, status, w, h;
    bool secure;
    char final[2048], type[128], charset[32], error[200], tls[64];
    char *data;
    size_t n;
    struct image *m;
    char *file, *name;
    // down: it became a download
    volatile long long got, total;
    volatile bool stop, down, done;
};

static pthread_mutex_t name_lock = PTHREAD_MUTEX_INITIALIZER;
static struct job *queue, *finished, *running[8];
static pthread_mutex_t qlock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t qcond = PTHREAD_COND_INITIALIZER;
static int pipe_[2], nthreads, nidle;
static sem_t decoders;
static volatile int stopped_total;

static void job_free(struct job *j) {
    free(j->url);
    free(j->body);
    free(j->from);
    free(j->site);
    free(j->data);
    image_free(j->m);
    free(j->file);
    free(j->name);
    free(j);
}

static void poke(void) {
    char c = 0;
    write(pipe_[1], &c, 1);
}

static int moving(void *a, long long got, long long total) {
    struct job *j = a;
    j->got = got;
    j->total = total;
    static double last;
    double n = now_s();
    if ((j->down || j->kind == J_SAVE) && n - last > 0.12) {
        last = n;
        poke();
    }
    return j->stop;
}

static bool shows(const char *t) {
    static const char *const OK[] = { "text/", "application/xhtml", "application/xml", "application/json",
        "application/javascript", "application/x-javascript", "application/rss", "application/atom", "image/png",
        "image/jpeg", "image/gif", "image/bmp", "image/svg", "image/x-icon", "image/vnd.microsoft.icon",
        "application/x-sh" };
    if (!*t) return true;
    for (int i = 0; i < LEN(OK); i++)
        if (!strncasecmp(t, OK[i], strlen(OK[i]))) return true;
    return false;
}

static void name_for(const struct http_result *r, const char *url, char *o, int size) {
    char d[1024] = "", *p;
    *o = 0;
    if (r && http_header(r, "content-disposition", d, sizeof(d))) {
        if ((p = strcasestr(d, "filename*="))) {
            p += 10;
            char *q = strstr(p, "''");
            if (q) p = q + 2;
            unquote(p, strcspn(p, "; "), o, size);
        } else if ((p = strcasestr(d, "filename="))) {
            p += 9;
            if (*p == '"') p++;
            snprintf(o, size, "%.*s", (int)strcspn(p, p[-1] == '"' ? "\"" : "; "), p);
        }
    }
    if (!*o) {
        char t[1024];
        path_of(url, t, sizeof(t));
        p = strrchr(t, '/');
        p = p ? p + 1 : t;
        for (char *q = p; *q; q++)
            if (*q == '+') *q = '-';
        unquote(p, strlen(p), o, size);
    }
    for (p = o; *p; p++)
        if (*p == '/' || (u8)*p < 32 || *p == 127) *p = '_';
    if (*o == '.') *o = '_';
    if (!*o) snprintf(o, size, "download");
    if (strlen(o) > 180) {
        const char *e = strrchr(o, '.');
        char x[24] = "";
        if (e && strlen(e) < 20) strcpy(x, e);
        int k = 160;
        while (k > 0 && (o[k] & 0xC0) == 0x80) k--;
        strcpy(o + k, x);
    }
}

static void *worker(void *);

static void more_threads(void) {
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512 << 10);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    if (!pthread_create(&t, &a, worker, NULL)) nthreads++;
    pthread_attr_destroy(&a);
}

// the headers are here: is this a page, or a file to keep?
static const char *choose(void *a, const struct http_result *r) {
    struct job *j = a;
    char d[64] = "";
    http_header(r, "content-disposition", d, sizeof(d));
    if (r->status >= 300 || (j->kind == J_PAGE && strncasecmp(d, "attachment", 10) && shows(r->type))) return NULL;
    char nm[256], p[PATH_MAX];
    name_for(r, r->url, nm, sizeof(nm));
    pthread_mutex_lock(&name_lock);
    snprintf(p, sizeof(p), "%s", free_name(dir_down, nm));
    int f = open(p, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (f >= 0) close(f);
    pthread_mutex_unlock(&name_lock);
    if (f < 0) return p[0] ? "/nowhere/file" : NULL;
    j->name = strdup(p);
    snprintf(p + strlen(p), sizeof(p) - strlen(p), ".part");
    j->file = strdup(p);
    if (j->kind == J_PAGE) {
        pthread_mutex_lock(&qlock);
        j->down = true;
        nthreads--;
        more_threads();
        pthread_mutex_unlock(&qlock);
    }
    poke();
    return j->file;
}

// one address with all its redirections, every step under the same rules
static int web(struct job *j, struct http_result *r) {
    char u[2048], h[256], upped[256] = "", head[7000];
    if (snprintf(u, sizeof(u), "%s", j->url) > 2040) {
        snprintf(j->error, sizeof(j->error), "the address is too long");
        return E_NET;
    }
    const char *body = j->body;
    bool top = j->kind == J_PAGE || j->kind == J_SAVE;
    static const char *const ACC[] = { "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
        "text/css,*/*;q=0.1", "image/png,image/jpeg,image/gif,image/svg+xml,image/*;q=0.5",
        "image/x-icon,image/png,image/svg+xml,image/*;q=0.5", "*/*" };
    char form[160] = "";
    int bl = body ? strcspn(body, "\r") : 0;
    if (body && !strncmp(body, "--------------------", 20) && body[bl] && bl < 80)
        snprintf(form, sizeof(form), "Content-Type: multipart/form-data; boundary=%.*s\r\n", bl - 2, body + 2);
    else if (body) strcpy(form, "Content-Type: application/x-www-form-urlencoded\r\n");
    for (int hop = 0; hop < 20; hop++) {
        if (j->stop) return E_STOP;
        host_of(u, h);
        snprintf(j->final, sizeof(j->final), "%s", u);
        if (!*h || !is_web(u)) {
            snprintf(j->error, sizeof(j->error), "this is not a web address");
            return E_NET;
        }
        if (j->shield && tracker(h) && !(top && same_site(h, j->site))) return E_TRACKER;
        if (!top && is_local(h) && !is_local(j->site)) return E_TRACKER;
        bool up = false;
        if (!strncasecmp(u, "http://", 7) && !is_local(h) && !in_set(&plain_ok, h)) {
            if (has_port(u) || !strcmp(upped, h)) return E_PLAINTEXT;
            memmove(u + 5, u + 4, strlen(u + 4) + 1);
            u[4] = 's';
            up = true;
            strcpy(upped, h);
        }
        bool sec = !strncasecmp(u, "https:", 6);
        char fh[256] = "";
        if (j->from) host_of(j->from, fh);
        int k = snprintf(head, sizeof(head), "Accept: %s\r\nAccept-Language: en-US,en;q=0.5\r\nSec-GPC: 1\r\n%s",
            ACC[j->kind], form);
        bool near = *fh && same_site(fh, h) && (sec || strncasecmp(j->from, "https:", 6));
        if (near) k += snprintf(head + k, 2100, "Referer: %.*s\r\n", (int)MIN(strcspn(j->from, "#"), 2000), j->from);
        if (body && *fh) {
            const char *s = strstr(j->from, "://") + 3;
            k += near
                ? snprintf(head + k, 300, "Origin: %.*s\r\n", (int)MIN(s - j->from + strcspn(s, "/?#"), 270), j->from)
                : snprintf(head + k, 30, "Origin: null\r\n");
        }
        if ((top ? !(body && j->cross) : same_site(h, j->site)) && k < 4000)
            cookies_give(u, h, sec, head + k, sizeof(head) - k);
        struct http_opts o = { .method = body ? "POST" : NULL,
            .headers = head,
            .body = body,
            .body_len = body ? strlen(body) : 0,
            .redirects = -1,
            .insecure = 1,
            .timeout = up ? 9 : 30,
            .progress = moving,
            .arg = j,
            .choose = top ? choose : NULL,
            .max_size = j->kind == J_SHEET ? 8 << 20
                : j->kind == J_PAGE        ? 24 << 20
                                           : 40 << 20,
            .trust = in_set(&cert_ok, h),
            .no_local = !top && !is_local(h) };
        int e = http_get(u, &o, r);
        if (j->stop) return E_STOP;
        if (e) {
            snprintf(j->error, sizeof(j->error), "%s", r->error);
            if (up && !strstr(r->error, "server called") && !strstr(r->error, "name server")) return E_PLAINTEXT;
            snprintf(j->final, sizeof(j->final), "%s", u);
            return strstr(r->error, "certificate") && !strstr(r->error, "list of") ? E_CERT : E_NET;
        }
        if (strstr(r->error, "too large")) {
            snprintf(j->error, sizeof(j->error), "%s", r->error);
            return E_NET;
        }
        snprintf(j->final, sizeof(j->final), "%s", u);
        if (top || same_site(h, j->site)) cookies_take(u, h, r);
        char loc[2048], next[2048];
        int s = r->status;
        if ((s == 301 || s == 302 || s == 303 || s == 307 || s == 308) &&
            http_header(r, "location", loc, sizeof(loc)) && *loc) {
            if (url_join(u, loc, next, sizeof(next)) || !is_web(next)) {
                snprintf(j->error, sizeof(j->error), "the site sends visitors to an address that is not on the web");
                return E_NET;
            }
            const char *f = strchr(u, '#');
            if (f && !strchr(next, '#')) snprintf(next + strlen(next), sizeof(next) - strlen(next), "%s", f);
            if (s < 307) {
                body = NULL;
                *form = 0;
            }
            clean(next, sizeof(next));
            strcpy(u, next);
            http_free(r);
            continue;
        }
        j->status = s;
        j->secure = r->secure;
        snprintf(j->type, sizeof(j->type), "%s", r->type);
        snprintf(j->charset, sizeof(j->charset), "%s", r->charset);
        snprintf(j->tls, sizeof(j->tls), "%s", r->tls);
        return E_OK;
    }
    snprintf(j->error, sizeof(j->error), "the site sends visitors around in a circle");
    return E_NET;
}

static void data_url(struct job *j) {
    const char *s = j->url + 5, *c = strchr(s, ',');
    if (!c) {
        j->err = E_NET;
        return;
    }
    snprintf(j->type, sizeof(j->type), "%.*s", MIN((int)strcspn(s, ";,"), 100), s);
    bool b64 = c - s >= 6 && !strncasecmp(c - 6, "base64", 6);
    size_t l = strlen(++c), k = 0;
    char *o = malloc(l + 4);
    u32 v = 0;
    int b = 0;
    for (size_t i = 0; i < l; i++) {
        u8 x = c[i];
        if (x == '%' && i + 2 < l && isxdigit((u8)c[i + 1]) && isxdigit((u8)c[i + 2])) {
            char h[3] = { c[i + 1], c[i + 2], 0 };
            x = strtol(h, NULL, 16);
            i += 2;
        }
        if (!b64) {
            o[k++] = x;
            continue;
        }
        int d = x >= 'A' && x <= 'Z' ? x - 'A'
            : x >= 'a' && x <= 'z'   ? x - 'a' + 26
            : isdigit(x)             ? x - '0' + 52
            : x == '+' || x == '-'   ? 62
            : x == '/' || x == '_'   ? 63
                                     : -1;
        if (d < 0) continue;
        v = v << 6 | d;
        b += 6;
        if (b >= 8) {
            b -= 8;
            o[k++] = v >> b;
        }
    }
    o[k] = 0;
    j->data = o;
    j->n = k;
}

static void from_disk(struct job *j) {
    const char *p = j->url + 5;
    while (!strncmp(p, "//", 2)) p++;
    char path[PATH_MAX];
    for (int i = 0, k = strcspn(p, "?#"); i <= k; i++)
        if (i < PATH_MAX) path[i] = i < k ? p[i] : 0;
    char q[PATH_MAX];
    int k = 0;
    for (char *s = path; *s && k < PATH_MAX - 1; s++)
        if (*s == '%' && isxdigit((u8)s[1]) && isxdigit((u8)s[2])) {
            char h[3] = { s[1], s[2], 0 };
            q[k++] = strtol(h, NULL, 16);
            s += 2;
        } else q[k++] = *s;
    q[k] = 0;
    struct stat st;
    snprintf(j->final, sizeof(j->final), "%s", j->url);
    if (stat(q, &st) || S_ISDIR(st.st_mode) || st.st_size > 64 << 20) {
        j->err = E_READ;
        snprintf(j->error, sizeof(j->error), "%s", errno ? strerror(errno) : "this is a folder");
        return;
    }
    j->data = read_file(q, &j->n);
    if (!j->data) {
        j->err = E_READ;
        snprintf(j->error, sizeof(j->error), "%s", strerror(errno));
        return;
    }
    const char *x = file_ext(q);
    snprintf(j->type, sizeof(j->type), "%s",
        !strcasecmp(x, "html") || !strcasecmp(x, "htm") || !strcasecmp(x, "xhtml") ? "text/html"
            : !strcasecmp(x, "md") || !strcasecmp(x, "markdown")                   ? "text/markdown"
            : !strcasecmp(x, "svg")                                                ? "image/svg+xml"
            : !strcasecmp(x, "css")                                                ? "text/css"
            : ext_in(q, "png jpg jpeg gif bmp ico webp")                           ? "image/png"
            : memchr(j->data, 0, MIN(j->n, 4096))                                  ? ""
                                                                                   : "text/plain");
}

#ifdef VEIL_RECORD  // for tests: answers are written to a folder and played back from there
#include "veil_record.h"
#else
static bool replay(struct job *j) { return false; }
static void record(const struct job *j) {}
#endif

static void run(struct job *j) {
    j->t0 = now_s();
    bool keep_it = (j->kind == J_SHEET || j->kind == J_PIC || j->kind == J_ICON) && is_web(j->url);
    char *key = keep_it ? cache_key(j->site, j->url) : NULL;
    bool had = false;
    if (key && !j->fresh) {
        pthread_mutex_lock(&lock);
        for (int i = 0; i < ncache; i++)
            if (!strcmp(cache[i].key, key)) {
                if ((j->data = malloc(cache[i].n + 1))) {
                    memcpy(j->data, cache[i].data, cache[i].n + 1);
                    j->n = cache[i].n;
                    had = true;
                    snprintf(j->type, sizeof(j->type), "%s", cache[i].type);
                    snprintf(j->charset, sizeof(j->charset), "%s", cache[i].charset);
                    cache[i].used = j->t0;
                }
                break;
            }
        pthread_mutex_unlock(&lock);
    }
    if (!had) {
        if (!strncasecmp(j->url, "data:", 5)) data_url(j);
        else if (!strncasecmp(j->url, "file:", 5)) from_disk(j);
        else if (!replay(j)) {
            struct http_result r;
            memset(&r, 0, sizeof(r));
            j->err = web(j, &r);
            if (!j->err && j->kind != J_PAGE && j->kind != J_SAVE && j->status >= 400) j->err = E_NET;
            if (!j->err) {
                j->data = r.body;
                r.body = NULL;
                j->n = r.len;
            }
            record(j);
            char cc[128] = "";
            http_header(&r, "cache-control", cc, sizeof(cc));
            http_free(&r);
            if (key && !j->err && j->data && j->n < cache_max / 6 && !strcasestr(cc, "no-store")) {
                pthread_mutex_lock(&lock);
                for (int i = 0; i < ncache; i++)
                    if (!strcmp(cache[i].key, key)) {
                        cache_drop(i);
                        break;
                    }
                while (ncache && (ncache == LEN(cache) || cached + j->n > cache_max)) {
                    int o = 0;
                    for (int i = 1; i < ncache; i++)
                        if (cache[i].used < cache[o].used) o = i;
                    cache_drop(o);
                }
                struct kept *c = &cache[ncache];
                memset(c, 0, sizeof(*c));
                if ((c->data = malloc(j->n + 1))) {
                    memcpy(c->data, j->data, j->n + 1);
                    c->key = key;
                    key = NULL;
                    c->n = j->n;
                    c->used = j->t0;
                    snprintf(c->type, sizeof(c->type), "%.60s", j->type);
                    snprintf(c->charset, sizeof(c->charset), "%s", j->charset);
                    ncache++;
                    cached += j->n;
                }
                pthread_mutex_unlock(&lock);
            }
        }
    }
    if (j->kind == J_SAVE && !j->err && !j->file) {
        if (j->data && !strncasecmp(j->url, "data:", 5)) {
            char p[PATH_MAX];
            const char *x = strstr(j->type, "png") ? "png"
                : strstr(j->type, "jpeg")          ? "jpg"
                : strstr(j->type, "gif")           ? "gif"
                : strstr(j->type, "svg")           ? "svg"
                                                   : "bin";
            char nm[32];
            snprintf(nm, sizeof(nm), "picture.%s", x);
            pthread_mutex_lock(&name_lock);
            snprintf(p, sizeof(p), "%s", free_name(dir_down, nm));
            pthread_mutex_unlock(&name_lock);
            j->name = strdup(p);
            j->got = j->total = j->n;
            if (write_file(p, j->data, j->n)) {
                j->err = E_NET;
                snprintf(j->error, sizeof(j->error), "%s", strerror(errno));
            }
        } else {
            j->err = E_NET;
            snprintf(j->error, sizeof(j->error), "the server answered with error %d", j->status);
        }
    }
    free(key);
    if ((j->kind == J_PIC || j->kind == J_ICON) && j->data) {
        if (!j->stop) {
            sem_wait(&decoders);
            j->m = web_picture(j->data, j->n, j->type, &j->w, &j->h);
            sem_post(&decoders);
        }
        free(j->data);
        j->data = NULL;
        if (!j->m && !j->err) j->err = E_NET;
    }
    if (j->file) {
        if (j->err || j->stop) {
            unlink(j->file);
            unlink(j->name);
        } else if (rename(j->file, j->name)) {
            j->err = E_NET;
            snprintf(j->error, sizeof(j->error), "%s", strerror(errno));
        }
    }
}

static void finish(struct job *j) {
    pthread_mutex_lock(&qlock);
    j->done = true;
    struct job **p = &finished;
    while (*p) p = &(*p)->next;
    j->next = NULL;
    *p = j;
    pthread_mutex_unlock(&qlock);
    poke();
}

static void *worker(void *x) {
    pthread_mutex_lock(&qlock);
    for (;;) {
        while (!queue) {
            nidle++;
            pthread_cond_wait(&qcond, &qlock);
            nidle--;
        }
        struct job **p = &queue;
        for (struct job **q = &queue; *q; q = &(*q)->next)
            if ((*q)->kind < (*p)->kind) p = q;
        struct job *j = *p;
        *p = j->next;
        int slot = -1;
        for (int i = 0; i < LEN(running); i++)
            if (!running[i]) {
                running[i] = j;
                slot = i;
                break;
            }
        pthread_mutex_unlock(&qlock);
        run(j);
        bool away = j->down;
        pthread_mutex_lock(&qlock);
        if (slot >= 0) running[slot] = NULL;
        pthread_mutex_unlock(&qlock);
        finish(j);
        if (away) return NULL;
        pthread_mutex_lock(&qlock);
    }
}

static void *saver(void *x) {
    struct job *j = x;
    run(j);
    finish(j);
    return NULL;
}

static void enqueue(struct job *j) {
    pthread_mutex_lock(&qlock);
    struct job **p = &queue;
    while (*p) p = &(*p)->next;
    *p = j;
    if (!nidle && nthreads < 6) more_threads();
    pthread_cond_signal(&qcond);
    pthread_mutex_unlock(&qlock);
}

// ---- documents, tabs and their history ----------------------------------------------------------
enum { SEC_NONE, SEC_OWN, SEC_FILE, SEC_PLAIN, SEC_TLS, SEC_TRUST };

struct doc {
    struct page *p, *rd;
    char *src, *article;
    size_t n;
    int sec, nbl, blocked;
    char tls[64], host[256], *bl[12];
    struct image *icon;
    bool judged, reading, error, fresh, moved_on;
    double shown;
    float want_y;
};

struct entry {
    struct doc *d;
    char *url, *title, *post;
    float y;
};

enum { N_NEW, N_SAME, N_MOVE };

struct tab {
    int id, nh, at, hops;
    struct entry *h;
    char addr[2048], goal[2048];
    bool typing;
    struct job *nav;
    struct doc *coming;
    int how, to;
    char *post;
    float zoom;
    struct edit *code;
    char name[128];
    double t0;
};

static struct tab *tabs[64];
static int ntabs, cur, next_id = 1;
static struct doc *making;

static struct {
    char *url, *title;
    time_t t;
} seen[500];

static int nseen;
static u32 been[8192];
static int nbeen;
static char *shut[20];
static int nshut;
static struct job *downs[64];
static int ndowns;
static bool find_on, code_focus, shield_open, downs_open, conf_open, forget_ask, focus_addr;
static char find_text[128];
static int blocked_total;
static struct tab *tab(void) { return tabs[cur]; }
static struct entry *here(struct tab *t) { return t->nh ? &t->h[t->at] : NULL; }
static struct doc *doc(struct tab *t) { return t->nh ? t->h[t->at].d : NULL; }
static struct page *shown(struct doc *d) { return d->reading && d->rd ? d->rd : d->p; }

static struct doc *doc_of(const struct page *p) {
    if (making && (making->p == p || !making->p)) return making;
    for (int i = 0; i < ntabs; i++) {
        struct tab *t = tabs[i];
        if (t->coming && t->coming->p == p) return t->coming;
        for (int k = 0; k < t->nh; k++)
            if (t->h[k].d && (t->h[k].d->p == p || t->h[k].d->rd == p)) return t->h[k].d;
    }
    return NULL;
}

static struct tab *tab_by(int id) {
    for (int i = 0; i < ntabs; i++)
        if (tabs[i]->id == id) return tabs[i];
    return NULL;
}

static void jobs_stop(const struct page *p) {
    pthread_mutex_lock(&qlock);
    for (struct job **q = &queue; *q;)
        if ((*q)->page == p) {
            struct job *j = *q;
            *q = j->next;
            job_free(j);
        } else q = &(*q)->next;
    for (int i = 0; i < LEN(running); i++)
        if (running[i] && running[i]->page == p) running[i]->stop = true;
    pthread_mutex_unlock(&qlock);
}

static void doc_free(struct doc *d) {
    if (!d) return;
    if (d->p) jobs_stop(d->p);
    if (d->rd) jobs_stop(d->rd);
    page_free(d->p);
    page_free(d->rd);
    free(d->src);
    free(d->article);
    image_free(d->icon);
    for (int i = 0; i < MIN(d->nbl, LEN(d->bl)); i++) free(d->bl[i]);
    free(d);
}

static bool been_there(const char *u, bool put_) {
    u32 h = hash_n(u, strcspn(u, "#")), i = h & 8191;
    while (been[i]) {
        if (been[i] == h) return true;
        i = (i + 1) & 8191;
    }
    if (put_ && nbeen < 7000) {
        been[i] = h;
        nbeen++;
    }
    return false;
}

static struct job *job_new(int kind, const char *url, const struct page *p) {
    struct job *j = calloc(1, sizeof(*j));
    j->kind = kind;
    j->url = strdup(url);
    j->shield = true;
    j->total = -1;
    if (p) {
        j->page = (struct page *)p;
        j->born = p->born;
        char h[256];
        host_of(p->url, h);
        if (*h) {
            j->from = strdup(p->url);
            j->site = strdup(site_of(h));
            j->shield = !in_set(&shield_off, site_of(h));
        }
    }
    if (!j->site) j->site = strdup("");
    return j;
}

static void note_block(struct doc *d, const char *url) {
    if (!d) return;
    d->blocked++;
    blocked_total++;
    char h[256];
    host_of(url, h);
    for (int i = 0; i < MIN(d->nbl, LEN(d->bl)); i++)
        if (!strcmp(d->bl[i], h)) return;
    if (d->nbl < LEN(d->bl)) d->bl[d->nbl] = strdup(h);
    d->nbl++;
}

static void need(void *arg, struct page *p, const char *url, int kind) {  // the page wants a style sheet or a picture
    char h[256];
    host_of(url, h);
    struct doc *d = doc_of(p);
    bool file = !strncasecmp(url, "file:", 5), data = !strncasecmp(url, "data:", 5);
    if ((!is_web(url) && !file && !data) || (file && strncasecmp(p->url, "file:", 5)) ||
        (kind == 2 && !O.pics && !data && !p->internal && !file)) {
        page_got(p, url, kind, NULL, 0, NULL, 0, 0);
        return;
    }
    struct job *j = job_new(kind == 1 ? J_SHEET : J_PIC, url, p);
    if (is_web(url) && j->shield && tracker(h)) {
        note_block(d, url);
        job_free(j);
        page_got(p, url, kind, NULL, 0, NULL, 0, 0);
        return;
    }
    if (data && kind == 2 && strlen(url) < 40000) {
        run(j);
        struct image *m = j->m;
        j->m = NULL;
        page_got(p, url, 2, NULL, 0, m, j->w, j->h);
        job_free(j);
        return;
    }
    j->fresh = d && d->fresh;
    enqueue(j);
}

static struct {
    char *url, *body;
    int how;
    struct page *from;
} want;

static struct {
    char *link, *img, *sel;
} ctx;

static struct page *acting;

static void go(void *arg, const char *url, const char *body, int how) {
    free(want.url);
    free(want.body);
    want.url = strdup(url);
    want.body = body ? strdup(body) : NULL;
    want.how = how;
    want.from = acting;
}

static bool visited(void *arg, const char *url) { return been_there(url, false); }

static void on_menu(void *arg, struct node *link, struct node *img, const char *sel) {
    free(ctx.link);
    free(ctx.img);
    free(ctx.sel);
    memset(&ctx, 0, sizeof(ctx));
    char u[4096];
    const char *v;
    if (link && (v = attr(link, "href")) && !url_join(acting->base, v, u, sizeof(u))) ctx.link = strdup(u);
    if (img)
        for (int i = 0; i < acting->npics; i++)
            if (acting->pics[i]->n == img && acting->pics[i]->img) ctx.img = strdup(acting->pics[i]->img->url);
    if (sel) ctx.sel = strdup(sel);
    menu_open(UI, "page");
}

static struct page *page_make(struct tab *t, const char *url, const char *html, size_t n) {
    char b[256];
    host_of(url, b);
    struct page_host h = { t, need, go, on_menu, visited, P.tracker_block && *b && !in_set(&shield_off, site_of(b)) };
    return page_new(url, html, n, &h);
}

// ---- pages of Veil itself -----------------------------------------------------------------------
static struct fav {
    char *url, *title;
} *favs;

static int nfavs;

static void favs_load(void) {
    size_t n;
    char *s = read_file(sfmt("%s/bookmarks", dir_conf), &n);
    if (!s)
        s = strdup(
            "https://en.wikipedia.org/\tWikipedia\nhttps://news.ycombinator.com/\tHacker News\nhttps://www.bbc.com/news\tBBC News\nhttps://wiki.archlinux.org/\tArch Wiki\nhttps://docs.python.org/3/\tPython\nhttps://en.cppreference.com/w/\tC and C++\nhttps://www.gutenberg.org/\tFree books\n");
    for (char *l = strtok(s, "\n"); l; l = strtok(NULL, "\n")) {
        char *t = strchr(l, '\t');
        if (t) *t++ = 0;
        favs = realloc(favs, (nfavs + 1) * sizeof(*favs));
        favs[nfavs++] = (struct fav){ strdup(l), strdup(t && *t ? t : l) };
    }
    free(s);
}

static void favs_save(void) {
    struct str o = { 0 };
    put(&o, "", 0);
    for (int i = 0; i < nfavs; i++) putf(&o, "%.1900s\t%.300s\n", favs[i].url, favs[i].title);
    if (write_file(sfmt("%s/bookmarks", dir_conf), o.b, o.n))
        say(sfmt("The bookmarks could not be saved: %s", strerror(errno)), true);
    free(o.b);
}

static int fav_find(const char *u) {
    for (int i = 0; i < nfavs; i++)
        if (!strcmp(favs[i].url, u)) return i;
    return -1;
}

static void fav_toggle(const char *u, const char *title) {
    int i = fav_find(u);
    if (i >= 0) {
        free(favs[i].url);
        free(favs[i].title);
        memmove(favs + i, favs + i + 1, sizeof(*favs) * (--nfavs - i));
        say("The bookmark is gone", false);
    } else {
        favs = realloc(favs, (nfavs + 1) * sizeof(*favs));
        char t[200];
        snprintf(t, sizeof(t), "%s", title && *title ? title : u);
        for (char *p = t; *p; p++)
            if (*p == '\t' || *p == '\n') *p = ' ';
        favs[nfavs++] = (struct fav){ strdup(u), strdup(t) };
        say("Saved in the bookmarks", false);
    }
    favs_save();
}

static void conf_load(void) {
    size_t n;
    char *s = read_file(sfmt("%s/options", dir_conf), &n);
    snprintf(O.search, sizeof(O.search), "%s", P.search);
    snprintf(O.home, sizeof(O.home), "%s", *P.home_page ? P.home_page : "about:start");
    if (!s) return;
    for (char *l = strtok(s, "\n"); l; l = strtok(NULL, "\n")) {
        char *v = strchr(l, '=');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(l, "search")) snprintf(O.search, sizeof(O.search), "%s", v);
        else if (!strcmp(l, "home")) snprintf(O.home, sizeof(O.home), "%s", v);
        else if (!strcmp(l, "bar")) O.bar = atoi(v);
        else if (!strcmp(l, "pictures")) O.pics = atoi(v);
        else if (!strcmp(l, "zoom")) O.zoom = CLAMP(atoi(v), 50, 300);
    }
    free(s);
}

static void conf_save(void) {
    const char *b = sfmt("search=%s\nhome=%s\nbar=%d\npictures=%d\nzoom=%d\n", O.search, O.home, O.bar, O.pics, O.zoom);
    write_file(sfmt("%s/options", dir_conf), b, strlen(b));
}

#define HEX(c) ((c) & 0xFFFFFF)
static const char MASK[] =
    "M4 9.5C7 6 17 6 20 9.5c0 4-2 7-5 7-1.5 0-2-1.5-3-1.5s-1.5 1.5-3 1.5c-3 0-5-3-5-7zM7 11.2c.8.9 2.500.9 3.500 0-.8-.9-2.700-.9-3.500 0zM13.500 11.200c1 .9 2.700.9 3.500 0-1-.9-2.500-.9-3.500 0z";

static void head(struct str *o, const char *title) {
    color bg = T.bg | 0xFF000000, ln = mix(bg, T.line | 0xFF000000, (T.line >> 24) / 255.0f);
    put(o, "<!DOCTYPE html><meta charset=utf-8><title>", -1);
    esc(o, title, -1);
    putf(o,
        "</title><style>:root{color-scheme:%s}body{margin:0;background:#%06x;color:#%06x;font:15px/1.6 sans-serif}a{color:#%06x;text-decoration:none}h1{font-size:26px;line-height:1.3;margin:0 0 8px}h2{font-size:17px;margin:30px 0 8px}p{margin:10px 0}.w{max-width:700px;margin:0 auto;padding:52px 26px 70px}.d{color:#%06x}.c{background:#%06x;border:1px solid #%06x;border-radius:14px;padding:6px 18px;margin:14px 0}",
        T.dark ? "dark" : "light", HEX(bg), HEX(T.text), HEX(T.accent), HEX(T.dim), HEX(T.card), HEX(ln));
    putf(o,
        ".r{display:flex;gap:12px;align-items:baseline;padding:9px 0;border-top:1px solid #%06x}.r:first-child{border-top:0}.r a.u{flex:1;color:inherit;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.r .d{font-size:13px;white-space:nowrap}.b{display:inline-block;background:#%06x;color:#%06x;border-radius:9px;padding:8px 18px;font-weight:500;margin:14px 10px 0 0}.b.q{background:#%06x;color:#%06x;border:1px solid #%06x;padding:7px 17px}</style>",
        HEX(ln), HEX(T.accent), HEX(T.on_accent), HEX(T.card), HEX(T.text), HEX(ln));
}

static color tint(const char *h) {
    u32 k = hash_n(h, strlen(h));
    return hsv((k >> 8 & 255) / 256.0f, 0.55f, T.dark ? 0.62f : 0.68f);
}

static const char *plain_host(const char *u) {
    static char h[256];
    host_of(u, h);
    return !strncmp(h, "www.", 4) ? h + 4 : h;
}

static void start_page(struct str *o) {
    head(o, "New tab");
    putf(o,
        "<style>body{text-align:center}.w{padding-top:9vh}form{margin:26px auto 0;max-width:560px}input{width:100%%;box-sizing:border-box;height:50px;border-radius:25px;border:1px solid #%06x;background:#%06x;color:inherit;font-size:16px;padding:0 24px}.t{display:flex;flex-wrap:wrap;justify-content:center;gap:10px;margin:38px 0 34px}.t a{width:112px;color:inherit;padding:12px 4px;border-radius:12px;font-size:13px}.t i{display:block;width:48px;height:48px;line-height:48px;border-radius:14px;margin:0 auto 8px;color:#fff;font-style:normal;font-weight:600;font-size:21px}.t span{display:block;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}h1{font-size:30px;margin:4px 0 0}</style>",
        HEX(mix(T.bg | 0xFF000000, T.text, 0.18f)), HEX(T.card));
    putf(o,
        "<div class=w><svg width=76 height=76 viewBox=\"0 0 24 24\"><defs><linearGradient id=g x1=0 y1=0 x2=1 y2=1><stop offset=0 stop-color=\"#8B5CF6\"/><stop offset=1 stop-color=\"#06B6D4\"/></linearGradient></defs><path fill=\"url(#g)\" fill-rule=evenodd d=\"%s\"/></svg><h1>Veil</h1><form action=\"veil:search\"><input name=q placeholder=\"Search with %s, or type an address\"></form><div class=t>",
        MASK, O.search);
    for (int i = 0; i < MIN(nfavs, 15); i++) {
        const char *h = plain_host(favs[i].url);
        const char *t = favs[i].title;
        while (*t && !isalnum((u8)*t) && !(*t & 0x80)) t++;
        u32 cp;
        int l = utf8_get(t, &cp);
        put(o, "<a href=\"", -1);
        esc(o, favs[i].url, -1);
        putf(o, "\"><i style=\"background:#%06x\">%.*s</i><span>", HEX(tint(h)), l,
            l == 1 ? sfmt("%c", toupper((u8)*t)) : t);
        esc(o, favs[i].title, -1);
        put(o, "</span></a>", -1);
    }
    putf(o,
        "</div><p class=d>%s<br>Pages, cookies and the history are forgotten when Veil is closed. <a href=\"about:privacy\">How Veil protects you</a></p></div>",
        !P.tracker_block ? "Blocking trackers is switched off in the settings."
            : blocked_total
            ? sfmt("%d request%s to trackers stopped in this session.", blocked_total, blocked_total == 1 ? "" : "s")
            : "Trackers are blocked.");
}

static void history_page(struct str *o) {
    head(o, "History");
    put(o, "<div class=w><h1>History</h1><p class=d>Of this session. It is only kept in memory.</p>", -1);
    if (nseen) {
        put(o, "<a class=b href=\"veil:forget\">Forget everything…</a><div class=c>", -1);
        for (int i = nseen - 1; i >= 0; i--) {
            struct tm m;
            localtime_r(&seen[i].t, &m);
            putf(o, "<div class=r><span class=d>%02d:%02d</span><a class=u href=\"", m.tm_hour, m.tm_min);
            esc(o, seen[i].url, -1);
            put(o, "\">", -1);
            esc(o, seen[i].title, -1);
            put(o, "</a><span class=d>", -1);
            esc(o, plain_host(seen[i].url), -1);
            put(o, "</span></div>", -1);
        }
        put(o, "</div>", -1);
    } else put(o, "<p>Nothing yet.</p>", -1);
    put(o, "</div>", -1);
}

static void favs_page(struct str *o) {
    head(o, "Bookmarks");
    put(o,
        "<div class=w><h1>Bookmarks</h1><p class=d>The star in the address field adds the page you are looking at.</p>",
        -1);
    if (nfavs) {
        put(o, "<div class=c>", -1);
        for (int i = 0; i < nfavs; i++) {
            put(o, "<div class=r><a class=u href=\"", -1);
            esc(o, favs[i].url, -1);
            put(o, "\">", -1);
            esc(o, favs[i].title, -1);
            put(o, "</a><span class=d>", -1);
            esc(o, plain_host(favs[i].url), -1);
            putf(o, "</span><span class=d>%s<a href=\"veil:unmark?%d\">Remove</a></span></div>",
                i ? sfmt("<a href=\"veil:raise?%d\">Up</a> &nbsp; ", i) : "", i);
        }
        put(o, "</div>", -1);
    } else put(o, "<p>There are none.</p>", -1);
    put(o, "</div>", -1);
}

static void privacy_page(struct str *o) {
    head(o, "How Veil protects you");
    put(o,
        "<div class=w><h1>How Veil protects you</h1><div class=c style=\"padding:4px 22px 14px\"><h2>No scripts</h2><p>Veil does not run JavaScript at all. That is what makes it light, and it removes most of the ways in which sites follow and attack their visitors. Some sites need scripts and will not work.</p><h2>No trackers</h2><p>Requests to known advertising and tracking servers are never sent. Invisible pictures are not loaded. Marks like <code>utm_source</code> or <code>fbclid</code> are removed from links, and counting links lead straight to their goal.</p>"
        "<h2>Encryption first</h2><p>Every address is tried with encryption. Veil asks before it opens a site that has none.</p><h2>Nothing stays</h2><p>Pages, pictures, cookies and the history are only kept in memory and are gone when Veil is closed. Only bookmarks, the options of Veil and your downloads are written to the disk. Cookies are only given to the site in the address field, and no site learns which other site you came from.</p><h2>Locked in</h2><p>",
        -1);
    put(o,
        locked
            ? "Once its window is open, Veil gives up the right to start programs and to open files, except your Downloads folder. A page that found an error in Veil could still not reach your documents."
            : "In VectraOS, Veil gives up the right to start programs and to open files once its window is open. This is not active here.",
        -1);
    put(o,
        "</p><h2>What Veil cannot do</h2><p>It does not hide the address of your computer from the sites you visit, and your provider can see which servers you talk to. The search service you use sees what you search for.</p></div></div>",
        -1);
}

static char *inner(const char *u, size_t *n) {
    struct str o = { 0 };
    put(&o, "", 0);
    if (!strcmp(u, "about:start") || !strcmp(u, "about:home") || !strcmp(u, "about:newtab")) start_page(&o);
    else if (!strcmp(u, "about:history")) history_page(&o);
    else if (!strcmp(u, "about:bookmarks")) favs_page(&o);
    else if (!strcmp(u, "about:privacy") || !strcmp(u, "about:veil")) privacy_page(&o);
    else if (!strcmp(u, "about:blank")) head(&o, "New tab");
    else {
        head(&o, "Not found");
        put(&o,
            "<div class=w><h1>There is no such page</h1><p>Veil has <a href=\"about:start\">about:start</a>, <a href=\"about:bookmarks\">about:bookmarks</a>, <a href=\"about:history\">about:history</a> and <a href=\"about:privacy\">about:privacy</a>.</p></div>",
            -1);
    }
    *n = o.n;
    return o.b;
}

static char *error_page(const struct job *j, size_t *n) {
    struct str o = { 0 };
    char h[256], e[256];
    host_of(j->final, h);
    snprintf(e, sizeof(e), "%s", j->error);
    *e = toupper((u8)*e);
    const char *t = j->err == E_PLAINTEXT ? "No encryption"
        : j->err == E_CERT                ? "This may be somebody else"
        : j->err == E_TRACKER             ? "This is a tracker"
        : j->err == E_READ                ? "The file cannot be opened"
                                          : "The page cannot be opened";
    head(&o, t);
    static const char *const PIC[] = { [E_NET] = "M12 21a9 9 0 1 0 0-18 9 9 0 0 0 0 18zM12 7v6M12 16.500v.2",
        [E_PLAINTEXT] = "M6 11h12v9H6zM8.500 11V7.500a3.500 3.500 0 0 1 6.800-1.200",
        [E_CERT] = "M12 3l8 3v6c0 5-3.500 8-8 9.500C7.500 20 4 17 4 12V6zM12 8v5M12 16v.2",
        [E_TRACKER] =
            "M12 5c5 0 8.500 4 9.500 7-1 3-4.500 7-9.500 7S3.500 15 2.500 12C3.500 9 7 5 12 5zM12 15a3 3 0 1 0 0-6 3 3 0 0 0 0 6zM4 4l16 16",
        [E_STOP] = "",
        [E_READ] = "M6 3h8l4 4v14H6zM14 3v4h4M12 11v5M12 18v.2" };
    putf(&o,
        "<style>.w{padding-top:14vh;max-width:560px}</style><div class=w><svg width=58 height=58 viewBox=\"0 0 24 24\" fill=none stroke=\"#%06x\" stroke-width=1.5 stroke-linecap=round stroke-linejoin=round><path d=\"%s\"/></svg><h1 style=\"margin-top:14px\">%s</h1><p>",
        HEX(j->err == E_NET || j->err == E_READ ? T.dim : T.warn), PIC[j->err] ? PIC[j->err] : PIC[E_NET], t);
    if (j->err == E_PLAINTEXT) {
        put(&o, "<b>", -1);
        esc(&o, h, -1);
        put(&o,
            "</b> does not offer an encrypted connection. Everybody between this computer and the site could read what you open and type, and change what you see.</p>",
            -1);
    } else if (j->err == E_CERT) {
        esc(&o, e, -1);
        put(&o, ". Somebody could be pretending to be <b>", -1);
        esc(&o, h, -1);
        put(&o, "</b>. Do not enter passwords.</p>", -1);
    } else if (j->err == E_TRACKER) {
        put(&o, "<b>", -1);
        esc(&o, h, -1);
        put(&o, "</b> is on the list of servers that collect data about visitors or show advertising.</p>", -1);
    } else if (j->err == E_READ) {
        esc(&o, e, -1);
        put(&o,
            locked
                ? ".</p><p>Veil can only read your Downloads folder and the file it was started with. To open another one, choose it in Files.</p>"
                : ".</p>",
            -1);
    } else {
        esc(&o, e, -1);
        put(&o, ".</p>", -1);
        if (*h) {
            put(&o, "<p class=d>", -1);
            esc(&o, h, -1);
            put(&o, "</p>", -1);
        }
    }
    if (j->err == E_NET) put(&o, "<a class=b href=\"veil:retry\">Try again</a>", -1);
    else if (j->err != E_READ) {
        put(&o, "<a class=b href=\"veil:back\">Go back</a><a class=\"b q\" href=\"veil:", -1);
        put(&o, j->err == E_PLAINTEXT ? "plain" : j->err == E_CERT ? "cert" : "track", -1);
        put(&o, "?", 1);
        esc(&o, h, -1);
        put(&o, "\">Open it anyway</a>", -1);
    }
    put(&o, "</div>", -1);
    *n = o.n;
    return o.b;
}

static void reader_make(struct tab *t, struct doc *d) {
    if (!d->article || d->rd) return;
    struct str o = { 0 };
    color bg = T.dark ? 0xFF1B1B20 : 0xFFFBFAF7, tx = T.dark ? 0xFFD8D6D0 : 0xFF2A2926;
    int words = 0;
    bool in = false, tag = false;
    for (const char *p = d->article; *p; p++) {
        if (*p == '<') tag = true;
        bool w = !tag && !isspace((u8)*p);
        if (w && !in) words++;
        in = w;
        if (*p == '>') tag = false;
    }
    put(&o, "<!DOCTYPE html><title>", -1);
    esc(&o, d->p->title, -1);
    putf(&o,
        "</title><style>:root{color-scheme:%s}body{max-width:680px;margin:0 auto;padding:44px 26px 100px;background:#%06x;color:#%06x;font:18px/1.7 serif}h1{font:700 32px/1.25 sans-serif;margin:0 0 10px}h2,h3,h4,h5{font-family:sans-serif;line-height:1.3;margin:1.6em 0 .5em}h2{font-size:24px}h3{font-size:20px}a{color:#%06x}.m{color:#%06x;font:14px sans-serif;padding-bottom:18px;border-bottom:1px solid #%06x;margin-bottom:26px}img{display:block;max-width:100%%;height:auto;margin:20px auto;border-radius:8px}figure{margin:20px 0}figcaption{font:14px/1.5 sans-serif;color:#%06x;text-align:center}pre{overflow:auto;background:#%06x;padding:14px 16px;border-radius:10px;font-size:14px;line-height:1.5}code,kbd,samp{font-size:.86em}blockquote{margin:20px 0;padding:2px 20px;border-left:3px solid #%06x}table{border-collapse:collapse;font:15px/1.5 sans-serif}td,th{border:1px solid #%06x;padding:5px 10px}sup{font-size:.7em}</style><h1>",
        T.dark ? "dark" : "light", HEX(bg), HEX(tx), HEX(T.accent), HEX(T.dim), HEX(mix(bg, tx, 0.15f)), HEX(T.dim),
        HEX(mix(bg, tx, 0.06f)), HEX(T.accent), HEX(mix(bg, tx, 0.2f)));
    esc(&o, *d->p->title ? d->p->title : d->host, -1);
    put(&o, "</h1><div class=m>", -1);
    esc(&o, d->host, -1);
    putf(&o, " &nbsp;·&nbsp; %d minute%s</div>", MAX(1, words / 220), words / 220 > 1 ? "s" : "");
    put(&o, d->article, -1);
    making = d;
    d->rd = page_make(t, d->p->url, o.b, o.n);
    making = NULL;
    free(o.b);
}

// ---- opening pages ------------------------------------------------------------------------------
static void doc_drop(struct tab *t, struct doc *d) {
    for (int i = 0; i < t->nh; i++)
        if (t->h[i].d == d) t->h[i].d = NULL;
    doc_free(d);
}

static void entry_free(struct entry *e) {
    free(e->url);
    free(e->title);
    free(e->post);
}

static void prune(struct tab *t) {  // the last pages stay in memory, so that going back takes no time
    for (;;) {
        struct doc *old = NULL, *now = doc(t);
        int n = 0;
        for (int i = 0; i < t->nh; i++) {
            struct doc *d = t->h[i].d;
            if (!d || d == now || (i && t->h[i - 1].d == d)) continue;
            n++;
            if (!old || d->shown < old->shown) old = d;
        }
        if (n <= 3) return;
        doc_drop(t, old);
    }
}

static void remember(struct tab *t) {
    struct entry *e = here(t);
    if (e && e->d && !e->d->reading) e->y = e->d->p->sc.y;
}

static void icon_ask(struct doc *d) {
    if (!is_web(d->p->url) || d->error) return;
    char u[2048] = "";
    int best = -1;
    for (struct node *k = d->p->root; k && k->tag != T_body; k = next_node(k, d->p->root))
        if (k->tag == T_link) {
            const char *r = attr(k, "rel"), *h = attr(k, "href"), *z = attr(k, "sizes");
            if (!r || !h) continue;
            int q = strcasestr(r, "apple-touch-icon")             ? 1
                : strcasestr(r, "icon") && !strcasestr(r, "mask") ? 2 + (z && (atoi(z) == 32 || atoi(z) == 48))
                                                                  : -1;
            if (q > best && (!strncasecmp(h, "data:", 5) ? strlen(h) < sizeof(u) - 1 : true) &&
                !url_join(d->p->base, h, u, sizeof(u)))
                best = q;
        }
    if (best < 0) url_join(d->p->url, "/favicon.ico", u, sizeof(u));
    if (!is_web(u) && strncasecmp(u, "data:", 5)) return;
    struct job *j = job_new(J_ICON, u, d->p);
    char h[256];
    host_of(u, h);
    if (is_web(u) && j->shield && tracker(h)) {
        job_free(j);
        return;
    }
    enqueue(j);
}

static void commit(struct tab *t) {
    struct doc *d = t->coming;
    if (!d) return;
    t->coming = NULL;
    remember(t);
    if (t->code) {
        ed_free(t->code);
        free(t->code);
        t->code = NULL;
    }
    float y = 0;
    if (t->how == N_NEW || !t->nh) {
        for (int i = t->nh - 1; i > t->at; i--) {
            struct doc *o = t->h[i].d;
            if (o) {
                bool used = false;
                for (int k = 0; k <= t->at; k++) used |= t->h[k].d == o;
                if (!used) doc_drop(t, o);
            }
            entry_free(&t->h[i]);
            t->nh--;
        }
        t->h = realloc(t->h, (t->nh + 1) * sizeof(*t->h));
        memset(&t->h[t->nh], 0, sizeof(*t->h));
        t->at = t->nh++;
        if (t->nh > 60) {
            struct doc *o = t->h[0].d;
            if (o && o != t->h[1].d) doc_drop(t, o);
            entry_free(&t->h[0]);
            memmove(t->h, t->h + 1, --t->nh * sizeof(*t->h));
            t->at--;
        }
    } else {
        if (t->how == N_MOVE && t->to < t->nh) t->at = t->to;
        struct entry *e = here(t);
        y = e->y;
        if (e->d) doc_drop(t, e->d);
        entry_free(e);
        memset(e, 0, sizeof(*e));
    }
    struct entry *e = here(t);
    e->d = d;
    e->url = strdup(d->p->url);
    e->post = t->post;
    t->post = NULL;
    e->title = strdup(*d->p->title ? d->p->title : *d->host ? plain_host(d->p->url) : base_name(d->p->url));
    e->y = y;
    d->want_y = d->p->jump ? 0 : y;
    d->shown = now_s();
    d->p->zoom = t->zoom * O.zoom / 100;
    if (!t->typing)
        snprintf(t->addr, sizeof(t->addr), "%s",
            !strncmp(e->url, "about:start", 11) || !strcmp(e->url, "about:blank") ? "" : e->url);
    if (!d->error && is_web(e->url)) {
        been_there(e->url, true);
        if (!nseen || strcmp(seen[nseen - 1].url, e->url)) {
            if (nseen == LEN(seen)) {
                free(seen[0].url);
                free(seen[0].title);
                memmove(seen, seen + 1, --nseen * sizeof(*seen));
            }
            seen[nseen].url = strdup(e->url);
            seen[nseen].title = strdup(e->title);
            seen[nseen++].t = time(NULL);
        }
        icon_ask(d);
    }
    prune(t);
    if (find_on && t == tab()) *d->p->find = 0;
}

static void present(struct tab *t, struct doc *d, int how, int to, const char *post) {
    if (t->coming) doc_free(t->coming);
    t->coming = d;
    t->how = how;
    t->to = to;
    free(t->post);
    t->post = post ? strdup(post) : NULL;
}

static const char TEXT_HEAD[] =
    "<!DOCTYPE html><meta name=color-scheme content=\"light dark\"><style>:root{color-scheme:light dark}body{margin:18px 22px}pre{white-space:pre-wrap;font:13px/1.55 monospace;margin:0}</style>";
static const char MD_HEAD[] =
    "<!DOCTYPE html><style>:root{color-scheme:light dark}body{max-width:760px;margin:0 auto;padding:34px 26px 80px;font:16px/1.65 sans-serif}h1,h2{border-bottom:1px solid #8884;padding-bottom:.25em}h1,h2,h3{line-height:1.3;margin:1.4em 0 .6em}h1:first-child{margin-top:0}pre{background:#8882;padding:14px 16px;border-radius:9px;overflow:auto;font-size:13.5px;line-height:1.5}code{background:#8882;padding:.12em .35em;border-radius:5px;font-size:.88em}pre code{background:none;padding:0;font-size:1em}table{border-collapse:collapse;margin:14px 0}td,th{border:1px solid #8886;padding:6px 12px}blockquote{margin:14px 0;padding:1px 18px;border-left:4px solid #8886;color:#888}img{max-width:100%}hr{border:0;border-top:1px solid #8886}</style>";

static void arrived(struct tab *t, struct job *j) {  // turns an answer into a document
    struct doc *d = calloc(1, sizeof(*d));
    making = d;
    host_of(j->final, d->host);
    d->fresh = j->fresh;
    snprintf(d->tls, sizeof(d->tls), "%s", j->tls);
    bool file = !strncasecmp(j->final, "file:", 5);
    d->sec = file ? SEC_FILE : j->secure ? in_set(&cert_ok, d->host) ? SEC_TRUST : SEC_TLS : SEC_PLAIN;
    const char *ty = j->type;
    struct str o = { 0 };
    struct image *pic = NULL;
    int pw = 0, ph = 0;
    if (!j->err && !j->n && j->status >= 400) {
        j->err = E_NET;
        snprintf(j->error, sizeof(j->error),
            j->status == 404 ? "the server has no page with this address (error 404)"
                             : "the server answered with error %d",
            j->status);
    }
    if (j->err) {
        char *h;
        size_t n;
        h = error_page(j, &n);
        d->p = page_make(t, j->final, h, n);
        d->p->internal = true;
        d->error = true;
        d->sec = SEC_NONE;
        free(h);
        making = NULL;
        present(t, d, j->how, j->to, j->body);
        return;
    }
    if (!strncasecmp(ty, "image/", 6) && !strstr(ty, "svg+xml-page")) {
        pic = web_picture(j->data, j->n, ty, &pw, &ph);
        put(&o, "<!DOCTYPE html><title>", -1);
        char nm[256];
        name_for(NULL, j->final, nm, sizeof(nm));
        esc(&o, nm, -1);
        putf(&o,
            "%s</title><style>:root{color-scheme:dark}body{margin:0;background:#16161a;color:#aaa;min-height:100vh;display:flex;align-items:center;justify-content:center;font:15px sans-serif}img{max-width:100%%;max-height:100vh}</style>",
            pw ? sfmt(" (%d × %d)", pw, ph) : "");
        if (pic) {
            put(&o, "<img src=\"", -1);
            esc(&o, j->final, -1);
            put(&o, "\">", -1);
        } else put(&o, "<p>This picture is damaged, or its format is not known.</p>", -1);
    } else {
        d->src = to_utf8(j->data ? j->data : "", j->data ? j->n : 0, j->charset, ty, &d->n);
        int i = 0;
        while (d->src[i] && isspace((u8)d->src[i])) i++;
        bool html = strstr(ty, "html") || (!*ty && d->src[i] == '<');
        if (strstr(ty, "markdown")) {
            put(&o, MD_HEAD, -1);
            char *m = markdown_html(d->src, d->n);
            put(&o, m, -1);
            free(m);
        } else if (!html) {
            put(&o, TEXT_HEAD, -1);
            put(&o, "<pre>", -1);
            esc(&o, d->src, d->n);
            put(&o, "</pre>", -1);
        }
    }
    d->p = page_make(t, j->final, o.b ? o.b : d->src, o.b ? o.n : d->n);
    if (pic) {
        page_picture(d->p, j->final);
        page_got(d->p, d->p->imgs ? d->p->imgs->url : "", 2, NULL, 0, pic, pw, ph);
    }
    if (!*d->p->title && o.b && !pic) snprintf(d->p->title, sizeof(d->p->title), "%s", base_name(d->p->url));
    making = NULL;
    free(o.b);
    present(t, d, j->how, j->to, j->body);
}

static void stop(struct tab *t) {
    if (t->nav) {
        t->nav->stop = true;
        t->nav = NULL;
    }
    if (t->coming) commit(t);
}

static bool files_ok(const struct page *from) { return !from || from->internal || !strncasecmp(from->url, "file:", 5); }

static void tab_go(struct tab *t, const char *url, const char *body, int how, int to, const struct page *from) {
    char u[2048];
    snprintf(u, sizeof(u), "%s", url);
    if (is_web(u)) clean(u, sizeof(u));
    if (t->nav) {
        t->nav->stop = true;
        t->nav = NULL;
    }
    if (t->coming) {
        doc_free(t->coming);
        t->coming = NULL;
    }
    snprintf(t->goal, sizeof(t->goal), "%s", u);
    t->typing = false;
    t->t0 = now_s();
    if (t == tab()) UI->again = true;
    if (!strncasecmp(u, "about:", 6)) {
        struct doc *d = calloc(1, sizeof(*d));
        size_t n;
        char *f = strchr(u, '#');
        if (f) *f = 0;
        char *h = inner(u, &n);
        d->sec = SEC_OWN;
        making = d;
        d->p = page_make(t, u, h, n);
        d->p->internal = true;
        making = NULL;
        free(h);
        present(t, d, how, to, NULL);
        commit(t);
        return;
    }
    bool file = !strncasecmp(u, "file:", 5);
    if (!is_web(u) && !file) {
        say(sfmt("Veil cannot open this kind of address: %.60s", u), true);
        return;
    }
    if (file && !files_ok(from)) {
        say("A page from the web may not open your files", true);
        return;
    }
    char h[256], fh[256] = "";
    host_of(u, h);
    if (from) host_of(from->url, fh);
    if (body && *fh && is_local(h) && !is_local(fh)) {
        say("A page from the web may not send anything into your own network", true);
        return;
    }
    if (!t->typing) snprintf(t->addr, sizeof(t->addr), "%s", u);
    struct job *j = job_new(J_PAGE, u, NULL);
    free(j->site);
    j->site = strdup(site_of(h));
    j->shield = !in_set(&shield_off, j->site);
    j->tab = t->id;
    j->how = how;
    j->to = to;
    j->body = body ? strdup(body) : NULL;
    j->fresh = how == N_SAME;
    if (from && is_web(from->url) && !from->internal) j->from = strdup(from->url);
    j->cross = !*fh || !same_site(fh, h);
    t->nav = j;
    enqueue(j);
}

static struct tab *tab_new(const char *url, bool front, const struct page *from) {
    if (ntabs == LEN(tabs)) {
        say("64 tabs are enough. Close some first.", true);
        return NULL;
    }
    struct tab *t = calloc(1, sizeof(*t));
    t->id = next_id++;
    t->zoom = 1;
    int at = ntabs ? cur + 1 : 0;
    memmove(tabs + at + 1, tabs + at, (ntabs - at) * sizeof(*tabs));
    tabs[at] = t;
    ntabs++;
    if (front || ntabs == 1) {
        cur = at;
        find_on = false;
    }
    if (url) {
        tab_go(t, url, NULL, N_NEW, 0, from);
        if (front && !strcmp(url, "about:start")) focus_addr = true;
    }
    return t;
}

static void tab_close(int i) {
    struct tab *t = tabs[i];
    struct entry *e = here(t);
    if (e && !t->code && strncmp(e->url, "about:", 6)) {
        if (nshut == LEN(shut)) {
            free(shut[0]);
            memmove(shut, shut + 1, sizeof(*shut) * --nshut);
        }
        shut[nshut++] = strdup(e->url);
    }
    if (t->nav) t->nav->stop = true;
    if (t->coming) doc_free(t->coming);
    for (int k = 0; k < t->nh; k++) {
        if (t->h[k].d) doc_drop(t, t->h[k].d);
        entry_free(&t->h[k]);
    }
    if (t->code) {
        ed_free(t->code);
        free(t->code);
    }
    free(t->h);
    free(t->post);
    free(t);
    memmove(tabs + i, tabs + i + 1, (--ntabs - i) * sizeof(*tabs));
    if (i < cur || cur >= ntabs) cur = MAX(cur - 1, 0);
    find_on = false;
    if (!ntabs) {
        if (UI->win) win_close(UI->win);
        tab_new("about:blank", true, NULL);
    }
}

static void tab_move(struct tab *t, int to) {
    if (to < 0 || to >= t->nh || to == t->at) return;
    remember(t);
    struct entry *e = &t->h[to];
    if (t->nav) stop(t);
    if (t->code) {
        ed_free(t->code);
        free(t->code);
        t->code = NULL;
    }
    if (!e->d) {
        tab_go(t, e->url, e->post, N_MOVE, to, NULL);
        return;
    }
    bool same = e->d == t->h[t->at].d;
    t->at = to;
    e->d->reading = false;
    e->d->shown = now_s();
    struct page *p = e->d->p;
    if (same) {
        snprintf(p->url, sizeof(p->url), "%s", e->url);
        p->sc.to = p->sc.y = e->y;
    }
    p->zoom = t->zoom * O.zoom / 100;
    t->typing = false;
    snprintf(t->addr, sizeof(t->addr), "%s", strncmp(e->url, "about:start", 11) ? e->url : "");
    find_on = false;
}

static void reload(struct tab *t) {
    struct entry *e = here(t);
    if (t->nav || !e) return;
    remember(t);
    tab_go(t, e->url, e->post, N_SAME, 0, NULL);
}

static void forget_all(void) {
    cookies_of(NULL, true);
    pthread_mutex_lock(&lock);
    while (ncache) cache_drop(ncache - 1);
    pthread_mutex_unlock(&lock);
    for (int i = 0; i < nseen; i++) {
        free(seen[i].url);
        free(seen[i].title);
    }
    nseen = 0;
    memset(been, 0, sizeof(been));
    nbeen = 0;
    set_clear(&plain_ok);
    set_clear(&cert_ok);
    set_clear(&track_ok);
    set_clear(&shield_off);
    struct tab *t = tab_new("about:start", true, NULL);
    if (t)
        for (int i = ntabs - 1; i >= 0; i--)
            if (tabs[i] != t) tab_close(i);
    while (nshut) free(shut[--nshut]);
    cur = 0;
    clipboard_set("", 0);
    say("Everything is forgotten", false);
}

// ---- downloads and answers ----------------------------------------------------------------------
static bool listed(const struct job *j) {
    for (int i = 0; i < ndowns; i++)
        if (downs[i] == j) return true;
    return false;
}

static void down_add(struct job *j) {
    if (listed(j)) return;
    if (ndowns == LEN(downs))
        for (int i = 0; i < ndowns; i++)
            if (downs[i]->done) {
                job_free(downs[i]);
                memmove(downs + i, downs + i + 1, (--ndowns - i) * sizeof(*downs));
                break;
            }
    if (ndowns < LEN(downs)) {
        downs[ndowns++] = j;
        downs_open = true;
    }
}

static void save_url(const char *url, const struct page *from) {
    if (!is_web(url) && strncasecmp(url, "data:", 5)) {
        say("This cannot be downloaded", true);
        return;
    }
    char u[2048];
    if (strlen(url) < sizeof(u)) {
        snprintf(u, sizeof(u), "%s", url);
        if (is_web(u)) clean(u, sizeof(u));
    }
    struct job *j = job_new(J_SAVE, strlen(url) < sizeof(u) ? u : url, from);
    j->page = NULL;
    down_add(j);
    if (!listed(j)) {
        job_free(j);
        return;
    }
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512 << 10);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &a, saver, j)) {
        j->err = E_NET;
        j->done = true;
        snprintf(j->error, sizeof(j->error), "too many downloads at the same time");
    }
    pthread_attr_destroy(&a);
}

static void answer(struct job *j) {
    if (j->kind == J_PAGE && !j->down) {
        struct tab *t = tab_by(j->tab);
        if (t && t->nav == j) {
            t->nav = NULL;
            if (j->err != E_STOP) arrived(t, j);
        }
        job_free(j);
        return;
    }
    if (j->down || j->kind == J_SAVE) {
        struct tab *t = tab_by(j->tab);
        if (t && t->nav == j) t->nav = NULL;
        if (listed(j)) {
            if (!j->err && !downs_open) notify("Download finished", base_name(j->name), "download");
            else if (j->err && j->err != E_STOP && !*j->error)
                snprintf(j->error, sizeof(j->error), "%s",
                    j->err == E_PLAINTEXT     ? "this server has no encryption"
                        : j->err == E_TRACKER ? "this server is on the list of trackers"
                                              : "it could not be loaded");
        } else job_free(j);
        return;
    }
    struct doc *d = doc_of(j->page);
    struct page *p = d ? j->page : NULL;
    if (!p || p->born != j->born || (p != d->p && p != d->rd)) {
        job_free(j);
        return;
    }
    if (j->err == E_TRACKER) note_block(d, j->final);
    if (j->kind == J_ICON) {
        image_free(d->icon);
        d->icon = j->m;
        j->m = NULL;
    } else if (j->kind == J_PIC) {
        page_got(p, j->url, 2, NULL, 0, j->m, j->w, j->h);
        j->m = NULL;
    } else {
        size_t n = 0;
        char *s = j->err || !j->data ? NULL : to_utf8(j->data, j->n, j->charset, "text/css", &n);
        bool css = !strstr(j->type, "html");
        page_got(p, j->url, 1, css ? s : NULL, n, NULL, 0, 0);
        free(s);
    }
    job_free(j);
}

static void deliver(int fd, void *x) {
    char b[256];
    while (read(fd, b, sizeof(b)) == (ssize_t)sizeof(b)) {}
    pthread_mutex_lock(&qlock);
    struct job *l = finished;
    finished = NULL;
    struct job *fresh[8];
    int nf = 0;
    for (int i = 0; i < LEN(running); i++)
        if (running[i] && running[i]->down && nf < 8) fresh[nf++] = running[i];
    pthread_mutex_unlock(&qlock);
    for (int i = 0; i < nf; i++)
        if (!listed(fresh[i])) {
            struct tab *t = tab_by(fresh[i]->tab);
            if (t && t->nav == fresh[i]) {
                t->nav = NULL;
                if (!t->nh && ntabs > 1)
                    for (int k = 0; k < ntabs; k++)
                        if (tabs[k] == t) {
                            tab_close(k);
                            break;
                        }
            }
            down_add(fresh[i]);
        }
    for (struct job *j; (j = l);) {
        l = j->next;
        if (j->down && !listed(j)) {
            down_add(j);
            struct tab *t = tab_by(j->tab);
            if (t && t->nav == j) t->nav = NULL;
        }
        answer(j);
    }
    all_dirty();
}

// ---- the window ---------------------------------------------------------------------------------
static u64 addr_id(struct ui *u, struct tab *t) { return ptr_id(u, t->addr); }

static struct {
    char title[200], url[1024];
    const char *ic;
} sug[9];

static int nsug, sug_sel;
static char sug_for[2048];

static void sug_add(const char *ic, const char *title, const char *url) {
    if (nsug == LEN(sug)) return;
    for (int i = 1; i < nsug; i++)
        if (!strcmp(sug[i].url, url)) return;
    sug[nsug].ic = ic;
    snprintf(sug[nsug].title, sizeof(sug[0].title), "%s", title);
    snprintf(sug[nsug++].url, sizeof(sug[0].url), "%s", url);
}

// from the bookmarks and this session only: nothing that is typed is sent anywhere
static void suggest(const char *q) {
    snprintf(sug_for, sizeof(sug_for), "%s", q);
    nsug = 0;
    sug_sel = 0;
    if (!*q || strlen(q) > 200) return;
    char u[2048];
    bool words = to_address(q, u, sizeof(u));
    sug_add(words ? "search" : "globe", words ? sfmt("%s — search with %s", q + (*q == '?'), O.search) : q, u);
    for (int i = 0; i < nfavs && nsug < 6; i++)
        if (strcasestr(favs[i].title, q) || strcasestr(plain_host(favs[i].url), q))
            sug_add("star", favs[i].title, favs[i].url);
    for (int i = nseen - 1; i >= 0 && nsug < LEN(sug); i--)
        if (strcasestr(seen[i].title, q) || strcasestr(seen[i].url, q)) sug_add("history", seen[i].title, seen[i].url);
}

static void address(struct ui *u, const char *text, bool aside) {
    struct tab *t = tab();
    char a[2048];
    to_address(text, a, sizeof(a));
    u->focus = 0;
    t->typing = false;
    t->hops = 0;
    if (!strncmp(a, "view-source:", 12)) memmove(a, a + 12, strlen(a + 12) + 1);
    if (aside) tab_new(a, true, NULL);
    else tab_go(t, a, NULL, N_NEW, 0, NULL);
}

static void source(void) {
    struct doc *d = doc(tab());
    if (!d || !d->src) {
        say("There is no source text", false);
        return;
    }
    struct tab *o = tab(), *t = tab_new(NULL, true, NULL);
    if (!t) return;
    d = doc(o);
    t->code = calloc(1, sizeof(*t->code));
    ed_init(t->code);
    ed_set(t->code, d->src, d->n);
    t->code->lang = lang_by_id("html");
    t->code->ro = true;
    t->code->nums = true;
    t->code->wrap = true;
    t->code->code = true;
    code_focus = true;
    snprintf(t->name, sizeof(t->name), "Source of %.90s", *d->p->title ? d->p->title : d->host);
    snprintf(t->addr, sizeof(t->addr), "view-source:%.2000s", d->p->url);
}

static void save_page(void) {
    struct doc *d = doc(tab());
    if (!d) return;
    if (!d->src) {
        save_url(d->p->url, d->p);
        return;
    }
    char n[200];
    snprintf(n, sizeof(n), "%.150s", *d->p->title ? d->p->title : "page");
    for (char *p = n; *p; p++)
        if (*p == '/' || (u8)*p < 32) *p = '-';
    if (*n == '.') *n = '_';
    int k = strlen(n);
    while (k && (n[k - 1] & 0xC0) == 0x80) k--;
    if (k && (n[k - 1] & 0x80)) n[k - 1] = 0;
    strcat(n, strstr(d->src, "<") ? ".html" : ".txt");
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s", free_name(dir_down, n));
    if (write_file(p, d->src, d->n)) say(sfmt("The page could not be saved: %s", strerror(errno)), true);
    else say(sfmt("Saved in Downloads as %.80s", base_name(p)), false);
}

static void zoom_by(int dir) {
    struct tab *t = tab();
    static const float Z[] = { 0.5f, 0.67f, 0.8f, 0.9f, 1, 1.1f, 1.25f, 1.5f, 1.75f, 2, 2.5f, 3 };
    int k = 4;
    for (int i = 0; i < LEN(Z); i++)
        if (fabsf(Z[i] - t->zoom) < 0.02f) k = i;
    t->zoom = dir ? Z[CLAMP(k + dir, 0, LEN(Z) - 1)] : 1;
    struct doc *d = doc(t);
    if (d) {
        float r = t->zoom * O.zoom / 100 / d->p->zoom;
        struct page *q[2] = { d->p, d->rd };
        for (int i = 0; i < 2; i++)
            if (q[i]) {
                q[i]->zoom *= r;
                q[i]->sc.y *= r;
                q[i]->sc.to = q[i]->sc.y;
            }
    }
}

static void reader(void) {
    struct tab *t = tab();
    struct doc *d = doc(t);
    if (!d) return;
    if (d->reading) {
        d->reading = false;
        return;
    }
    if (!d->judged) {
        d->judged = true;
        d->article = page_article(d->p);
    }
    if (!d->article) {
        say("There is no article on this page", false);
        return;
    }
    reader_make(t, d);
    d->rd->zoom = d->p->zoom;
    d->reading = true;
}

static void quiet_open(const char *u, struct page *from) {
    struct tab *t = tab_new(u, false, from);
    (void)t;
}

static void site_icon(struct ui *u, struct rect r, struct doc *d, const char *url) {
    if (d && d->icon) {
        draw_image(u->c, d->icon, r, 3, 1);
        return;
    }
    if (d && (d->sec == SEC_OWN || d->error)) {
        icon(u->c, d->error ? "warning" : "g-veil", r, d->error ? T.warn : T.accent);
        return;
    }
    if (!d || d->sec == SEC_FILE) {
        icon(u->c, "file-text", r, T.dim);
        return;
    }
    const char *h = plain_host(url);
    round_fill(u->c, r, 4, tint(h));
    text_in(u->c, r, A_CENTER, F_BOLD, r.h * 0.66f, sfmt("%c", toupper((u8)*h)), 0xFFFFFFFF);
}

static void tab_strip(struct ui *u, struct rect b) {
    static int menu_tab;
    struct rect plus = cut_right(&b, 34);
    float w = clampf(b.w / ntabs, 58, 216);
    static float off;
    float over = MAX(0, w * ntabs - b.w);
    if (cur * w - off < 0) off = cur * w;
    if ((cur + 1) * w - off > b.w) off = (cur + 1) * w - b.w;
    off = clampf(off, 0, over);
    struct box all = clip_to(u->c, b);
    struct rect old = u->clip;
    u->clip = b;
    int shut_ = -1;
    static int drag = -1;
    if (over > 0 && inside(b, u->mx, u->my) && u->wheel) {
        off = clampf(off + u->wheel * 60, 0, over);
        u->wheel = 0;
    }
    if (!u->down) drag = -1;
    for (int i = 0; i < ntabs; i++) {
        struct tab *t = tabs[i];
        struct entry *e = here(t);
        struct doc *d = doc(t);
        struct rect q = R(b.x + i * w - off, 6, w - 4, 30);
        if (q.x + q.w < b.x || q.x > b.x + b.w) continue;
        int h = ui_hit(u, 0x7ab000 + t->id * 2, q);
        bool on = i == cur;
        if (on || h & H_HOVER) round_fill(u->c, q, T.style == ST_CLASSIC ? 0 : 8, on ? T.press : T.hover);
        struct rect ic = R(q.x + 9, q.y + 7, 16, 16);
        if (t->nav || t->coming) spinner(u, ic);
        else if (t->code) icon(u->c, "code", ic, T.dim);
        else site_icon(u, ic, d, e ? e->url : "");
        const char *name = t->code ? t->name : t->nav && !e ? plain_host(t->goal) : e ? e->title : "New tab";
        bool roomy = w > 92 || on;
        text_in(u->c, R(q.x + 32, q.y, q.w - (roomy ? 58 : 38), 30), A_LEFT, on ? F_MED : F_REG, T.fs - 0.5f, name,
            on ? T.text : T.dim);
        struct rect x = R(q.x + q.w - 26, q.y + 4, 22, 22);
        if (roomy && (on || h & H_HOVER || inside(x, u->mx, u->my)) &&
            icon_button(u, x, "close", "Close (Ctrl+W)", B_SMALL))
            shut_ = i;
        if (h & H_PRESS) {
            cur = i;
            drag = i;
            find_on = false;
            u->again = true;
        }
        if (h & H_RCLICK) {
            menu_tab = t->id;
            menu_open(u, "tab");
        }
        if (inside(q, u->mx, u->my) && u->mpressed) {
            shut_ = i;
            u->mpressed = false;
        }
        if (h & H_HOVER && w < 150 && !u->down) tooltip(u, q, name);
    }
    if (drag >= 0 && u->down && drag == cur && fabsf(u->mx - u->press_x) > 8) {
        int k = CLAMP((int)((u->mx - b.x + off) / w), 0, ntabs - 1);
        if (k != cur) {
            struct tab *t = tabs[cur];
            memmove(tabs + cur, tabs + cur + 1, (ntabs - 1 - cur) * sizeof(*tabs));
            memmove(tabs + k + 1, tabs + k, (ntabs - 1 - k) * sizeof(*tabs));
            tabs[k] = t;
            cur = drag = k;
            u->again = true;
        }
    }
    u->c->clip = all;
    u->clip = old;
    float px = MIN(b.x + w * ntabs - off + 2, plus.x + 2);
    if (icon_button(u, R(px, 6, 30, 30), "plus", "New tab (Ctrl+T)", 0)) tab_new("about:start", true, NULL);
    int m = menu(u, "tab",
        "refresh:Reload|copy:Open once more|-|close:Close\tCtrl+W|Close the others|undo:Open the last closed tab again\tCtrl+Shift+T");
    struct tab *t = tab_by(menu_tab);
    if (m >= 0 && t) {
        int i = 0;
        while (tabs[i] != t) i++;
        struct entry *e = here(t);
        if (m == 0) reload(t);
        else if (m == 1 && e) tab_new(e->url, true, NULL);
        else if (m == 3) shut_ = i;
        else if (m == 4) {
            for (int k = ntabs - 1; k >= 0; k--)
                if (tabs[k] != t) tab_close(k);
            cur = 0;
        } else if (m == 5 && nshut) {
            char *s = shut[--nshut];
            tab_new(s, true, NULL);
            free(s);
        }
    }
    if (shut_ >= 0) {
        tab_close(shut_);
        u->again = true;
    }
}

static struct rect shield_at, downs_at;

static void address_field(struct ui *u, struct rect r, struct tab *t) {
    struct doc *d = doc(t);
    struct entry *e = here(t);
    u64 id = addr_id(u, t);
    bool f = u->focus == id;
    float rad = T.style == ST_CLASSIC ? 0 : T.style == ST_FLAT ? 6 : r.h / 2;
    round_fill(u->c, r, rad, T.field);
    if (f) round_line(u->c, inset(r, -1), rad + 1, 2, T.accent);
    else if (T.style == ST_OUTLINE || T.style == ST_CLASSIC) round_line(u->c, r, rad, 1, T.line);
    struct rect in = inset2(r, 6, 0);
    int sec = d ? d->sec : SEC_NONE, n = d ? d->blocked : 0;
    bool web = sec >= SEC_PLAIN;
    char cnt[16] = "";
    if (web && n) snprintf(cnt, sizeof(cnt), "%d", n);
    float cw = *cnt ? text_w(F_MED, T.fs - 1.5f, cnt) + 5 : 0;
    struct rect s = cut_left(&in, 28 + cw);
    shield_at = s;
    const char *ic = sec == SEC_OWN            ? "g-veil"
        : sec == SEC_FILE                      ? "file"
        : sec == SEC_PLAIN || sec == SEC_TRUST ? "unlock"
        : sec == SEC_TLS                       ? "shield"
                                               : "search";
    color c = sec == SEC_TLS                   ? T.good
        : sec == SEC_PLAIN || sec == SEC_TRUST ? T.bad
        : sec == SEC_OWN                       ? T.accent
                                               : T.dim;
    if (web) {
        int h = ui_hit(u, 0x5e1d, s);
        if (h & H_HOVER) round_fill(u->c, inset2(s, 0, 4), T.rad_s, T.hover);
        if (h & H_CLICK) shield_open = true;
        tooltip(u, s,
            sec == SEC_TLS ? "Encrypted connection. Click for details"
                           : "This connection is not safe. Click for details");
    }
    icon(u->c, ic, R(s.x + 5, s.y + s.h / 2 - 8.5f, 17, 17), c);
    if (*cnt) text_in(u->c, R(s.x + 25, s.y, cw, s.h), A_LEFT, F_MED, T.fs - 1.5f, cnt, T.dim);
    cut_left(&in, 4);
    if (d && !t->code && web && !d->error) {
        if (icon_button(u, center(cut_right(&in, 30), 28, 28), fav_find(e->url) >= 0 ? "star-fill" : "star",
                fav_find(e->url) >= 0 ? "Remove the bookmark (Ctrl+D)" : "Bookmark this page (Ctrl+D)", 0))
            fav_toggle(e->url, e->title);
        if (d->article &&
            icon_button(u, center(cut_right(&in, 30), 28, 28), "file-text",
                d->reading ? "Show the page as it is" : "Reader: only the text (Ctrl+Alt+R)", d->reading ? B_ON : 0))
            reader();
    }
    if (fabsf(t->zoom - 1) > 0.01f) {
        struct rect z = inset2(cut_right(&in, 66), 2, 5);
        if (button(u, z, sfmt("%.0f %%", t->zoom * 100), B_GHOST | B_SMALL)) zoom_by(0);
        tooltip(u, z, "Back to 100 % (Ctrl+0)");
    }
    if (focus_addr) {
        focus_addr = false;
        u->focus = id;
        u->tb.id = 0;
        f = true;
    }
    if (f) {
        int k = textbox(u, in, t->addr, sizeof(t->addr), sfmt("Search with %s, or type an address", O.search), E_PLAIN);
        if (k == 1) t->typing = true;
        if (t->typing && strcmp(t->addr, sug_for)) suggest(t->addr);
        if (!t->typing) nsug = 0;
        if (nsug && u->key == KEY_DOWN && !u->key_used) {
            sug_sel = (sug_sel + 1) % nsug;
            u->key_used = true;
        }
        if (nsug && u->key == KEY_UP && !u->key_used) {
            sug_sel = (sug_sel + nsug - 1) % nsug;
            u->key_used = true;
        }
        if (k == 2 && *t->addr) {
            char a[2048];
            snprintf(a, sizeof(a), "%s", nsug && t->typing && sug_sel > 0 ? sug[sug_sel].url : t->addr);
            nsug = 0;
            address(u, a, u->mods & M_ALT);
        }
        if (!u->focus && u->key == KEY_ESC) {
            t->typing = false;
            nsug = 0;
            snprintf(t->addr, sizeof(t->addr), "%s", e && strncmp(e->url, "about:start", 11) ? e->url : "");
        }
    } else {
        nsug = 0;
        int h = ui_hit(u, id ^ 6, in);
        if (h & H_HOVER) u->cursor = CUR_TEXT;
        if (h & H_CLICK) {
            u->focus = id;
            u->tb.id = 0;
            u->again = true;
        }
        if (h & H_RCLICK) menu_open(u, "addr");
        const char *a = t->nav && !t->typing ? t->goal : t->addr;
        if (!*a) text_in(u->c, in, A_LEFT, F_REG, T.fs, sfmt("Search with %s, or type an address", O.search), T.faint);
        else {
            const char *p = strstr(a, "://");
            float x = in.x + 2;
            struct box old = clip_to(u->c, in);
            if (!is_web(a) || !p) text_in(u->c, R(x, in.y, in.w, in.h), A_LEFT, F_REG, T.fs, a, T.text);
            else {
                p += 3;
                if (!strncmp(p, "www.", 4)) p += 4;
                int k = strcspn(p, "/?#");
                float y = in.y + (in.h - line_h(F_REG, T.fs)) / 2;
                x += text_n(u->c, F_REG, T.fs, x, y, p, k, T.text);
                const char *rest = !strcmp(p + k, "/") ? "" : p + k;
                text_in(u->c, R(x, in.y, in.x + in.w - x, in.h), A_LEFT, F_REG, T.fs, rest, T.dim);
            }
            u->c->clip = old;
        }
    }
    int m = menu(u, "addr", "copy:Copy the address|paste:Paste and go");
    if (m == 0 && e) clipboard_set(e->url, -1);
    else if (m == 1 && *clipboard_text()) address(u, clipboard_text(), false);
}

static void toolbar(struct ui *u, struct rect r, struct tab *t) {
    struct rect b = inset2(r, 8, 0);
    cut_bottom(&b, 6);
    bool l = t->at > 0, n = t->at + 1 < t->nh, busy = t->nav || t->coming;
    struct rect k = center(cut_left(&b, 34), 32, 32), k2 = center(cut_left(&b, 34), 32, 32),
                k3 = center(cut_left(&b, 34), 32, 32), k4 = center(cut_left(&b, 34), 32, 32);
    if (icon_button(u, k, "arrow-left", "Back (Alt+Left)", l ? 0 : B_OFF) && l) tab_move(t, t->at - 1);
    if (icon_button(u, k2, "arrow-right", "Forward (Alt+Right)", n ? 0 : B_OFF) && n) tab_move(t, t->at + 1);
    if (icon_button(
            u, k3, busy ? "close" : "refresh", busy ? "Stop (Esc)" : "Reload (Ctrl+R)", t->nh || busy ? 0 : B_OFF)) {
        if (busy) stop(t);
        else reload(t);
    }
    if (icon_button(u, k4, "home", "Start page (Alt+Home)", 0)) address(u, O.home, false);
    if (u->rpressed && t->nh > 1 && (inside(k, u->mx, u->my) || inside(k2, u->mx, u->my))) menu_open(u, "steps");
    static struct str list;
    list.n = 0;
    put(&list, "", 0);
    int from = MAX(0, t->nh - 14);
    for (int i = t->nh - 1; i >= from; i--) {
        char x[80];
        snprintf(x, sizeof(x), "%.70s", t->h[i].title);
        for (char *q = x; *q; q++)
            if (*q == '|' || *q == '\t') *q = ' ';
        int z = strlen(x);
        while (z && (x[z - 1] & 0xC0) == 0x80) z--;
        if (z && (x[z - 1] & 0x80) && strlen(x) >= 69) x[z - 1] = 0;
        putf(&list, "%s%s %s", i == t->nh - 1 ? "" : "|", i == t->at ? "*" : "", x);
    }
    int m = menu(u, "steps", list.b);
    if (m >= 0) tab_move(t, t->nh - 1 - m);
    struct rect mo = center(cut_right(&b, 36), 32, 32);
    if (icon_button(u, mo, "menu", "Menu", 0)) menu_open(u, "main");
    int run_ = 0;
    for (int i = 0; i < ndowns; i++) run_ += !downs[i]->done;
    if (ndowns) {
        downs_at = center(cut_right(&b, 36), 32, 32);
        if (icon_button(u, downs_at, "download", "Downloads (Ctrl+J)", run_ ? B_ON : 0)) downs_open = !downs_open;
    }
    cut_left(&b, 6);
    cut_right(&b, 6);
    address_field(u, center(b, b.w, 32), t);
}

static void fav_bar(struct ui *u, struct rect r) {
    struct rect b = inset2(r, 10, 2);
    static int which;
    for (int i = 0; i < nfavs; i++) {
        float w = MIN(text_w(F_REG, T.fs - 1, favs[i].title) + 34, 170);
        if (w > b.w) break;
        struct rect q = cut_left(&b, w);
        int h = ui_hit(u, 0xfa7000 + i, q);
        if (h & H_HOVER) {
            round_fill(u->c, q, T.rad_s, T.hover);
            u->cursor = CUR_HAND;
        }
        const char *s = plain_host(favs[i].url);
        struct rect k = R(q.x + 8, q.y + q.h / 2 - 7, 14, 14);
        round_fill(u->c, k, 4, tint(s));
        text_in(u->c, k, A_CENTER, F_BOLD, 9.5f, sfmt("%c", toupper((u8)*s)), 0xFFFFFFFF);
        text_in(u->c, R(q.x + 27, q.y, q.w - 31, q.h), A_LEFT, F_REG, T.fs - 1, favs[i].title, T.text);
        if (h & H_CLICK) {
            if (u->mods & M_CTRL) quiet_open(favs[i].url, NULL);
            else tab_go(tab(), favs[i].url, NULL, N_NEW, 0, NULL);
        }
        if (h & H_RCLICK) {
            which = i;
            menu_open(u, "fav");
        }
        if (h & H_HOVER && u->mpressed) quiet_open(favs[i].url, NULL);
    }
    int m = menu(u, "fav", "plus:Open in a new tab|copy:Copy the address|trash:Remove");
    if (m >= 0 && which < nfavs) {
        if (m == 0) quiet_open(favs[which].url, NULL);
        else if (m == 1) clipboard_set(favs[which].url, -1);
        else fav_toggle(favs[which].url, NULL);
    }
}

static void shield_panel(struct ui *u, struct tab *t) {
    struct doc *d = doc(t);
    if (!d) {
        shield_open = false;
        return;
    }
    int k = MIN(d->nbl, 8);
    bool ok = d->sec == SEC_TLS;
    char how[160];
    snprintf(how, sizeof(how),
        ok ? "Encrypted (%s), identity checked"
            : d->sec == SEC_TRUST ? "Encrypted, but nobody vouches for the identity of this site"
                                  : "Not encrypted: others can read and change this page",
        d->tls);
    float hh = text_wrap(NULL, R(0, 0, 350 - 28 - 24, 400), 0, F_REG, T.fs, how, 0) + 8;
    struct rect r = popover(
        u, shield_at, 350, 28 + 24 + hh + 13 + 28 + 24 + k * 20 + (d->nbl ? 2 : 0) + 13 + 30 + 6 + 30, &shield_open);
    text_in(u->c, cut_top(&r, 24), A_LEFT, F_BOLD, T.fs + 2, plain_host(d->p->url), T.text);
    struct rect l = cut_top(&r, hh);
    icon(u->c, ok ? "lock" : "unlock", R(l.x, l.y + 4, 16, 16), ok ? T.good : T.bad);
    text_wrap(u->c, R(l.x + 24, l.y + 3, l.w - 24, hh), 0, F_REG, T.fs, how, ok ? T.text : T.bad);
    separator(u, cut_top(&r, 13));
    const char *s = site_of(d->host);
    bool on = !in_set(&shield_off, s);
    int v = on;
    l = cut_top(&r, 28);
    text_in(u->c, l, A_LEFT, F_MED, T.fs, "Block trackers on this site", T.text);
    if (P.tracker_block) {
        if (toggle(u, R(l.x + l.w - 42, l.y + 2, 42, 24), &v)) {
            if (v) set_del(&shield_off, s);
            else set_add(&shield_off, s);
            reload(t);
        }
    } else text_in(u->c, l, A_RIGHT, F_REG, T.fs, "off in the settings", T.dim);
    l = cut_top(&r, 24);
    text_in(u->c, l, A_LEFT, F_REG, T.fs,
        d->blocked ? sfmt("%d request%s to trackers stopped", d->blocked, d->blocked == 1 ? "" : "s")
                   : "This page contacts no known tracker",
        T.dim);
    for (int i = 0; i < k; i++) text_in(u->c, inset2(cut_top(&r, 20), 12, 0), A_LEFT, F_REG, T.fs - 1, d->bl[i], T.dim);
    if (d->nbl) cut_top(&r, 2);
    separator(u, cut_top(&r, 13));
    l = cut_top(&r, 30);
    int c = cookies_of(s, false);
    text_in(u->c, l, A_LEFT, F_REG, T.fs,
        c ? sfmt("%d cookie%s, until Veil is closed", c, c == 1 ? "" : "s") : "No cookies from this site", T.text);
    if (c && button(u, inset2(cut_right(&l, 76), 0, 1), "Delete", B_SMALL)) {
        cookies_of(s, true);
        say("The cookies of this site are gone", false);
    }
    cut_top(&r, 6);
    l = cut_top(&r, 30);
    if (button(u, l, "How Veil protects you", B_GHOST)) {
        shield_open = false;
        tab_new("about:privacy", true, NULL);
    }
    popover_end(u);
}

static void downs_panel(struct ui *u) {
    if (!ndowns) {
        downs_open = false;
        return;
    }
    int n = MIN(ndowns, 7);
    struct rect r = popover(u, downs_at, 380, 28 + 36 + n * 54 + 20, &downs_open);
    text_in(u->c, cut_top(&r, 26), A_LEFT, F_BOLD, T.fs + 1, "Downloads", T.text);
    int gone = -1;
    for (int i = ndowns - 1; i >= ndowns - n; i--) {
        struct job *j = downs[i];
        struct rect q = cut_top(&r, 54);
        q = inset2(q, 0, 3);
        bool ok = j->done && !j->err;
        const char *nm = j->name ? base_name(j->name) : plain_host(j->url);
        int h = ok ? ui_hit(u, 0xd0000 + i, q) : 0;
        if (h & H_HOVER) {
            round_fill(u->c, inset2(q, -6, 0), T.rad_s, T.hover);
            u->cursor = CUR_HAND;
        }
        file_icon(u->c, nm, false, R(q.x, q.y + 8, 30, 30));
        text_in(u->c, R(q.x + 40, q.y + 3, q.w - 112, 22), A_LEFT, F_MED, T.fs, nm, T.text);
        char a[24];
        snprintf(a, sizeof(a), "%s", size_str(j->got));
        double el = now_s() - j->t0;
        const char *sp = el > 1 ? size_str(j->got / el) : "";
        text_in(u->c, R(q.x + 40, q.y + 24, q.w - 112, 18), A_LEFT, F_REG, T.fs - 1.5f,
            !j->done ? j->total > 0 ? sfmt("%s, %d %%%s%s%s", a, (int)(j->got * 100 / j->total), *sp ? ", " : "", sp,
                                          *sp ? " per second" : "")
                                    : a
                : j->err == E_STOP || j->stop ? "Stopped"
                : j->err                      ? j->error
                                              : a,
            j->done && j->err && j->err != E_STOP ? T.bad : T.dim);
        if (!j->done) {
            if (j->total > 0) progress(u, R(q.x + 40, q.y + 43, q.w - 112, 3), (float)j->got / j->total);
            if (icon_button(u, R(q.x + q.w - 32, q.y + 8, 30, 30), "close", "Stop", 0)) j->stop = true;
        } else {
            if (ok && icon_button(u, R(q.x + q.w - 64, q.y + 8, 30, 30), "folder", "Show in Files", 0))
                launch(sfmt("files %s", shell_quote(dir_down)));
            if (icon_button(u, R(q.x + q.w - 32, q.y + 8, 30, 30), "close", "Remove from this list", 0)) gone = i;
        }
        if (h & H_CLICK) {
            launch(sfmt("open %s", shell_quote(j->name)));
            downs_open = false;
        }
    }
    if (gone >= 0) {
        job_free(downs[gone]);
        memmove(downs + gone, downs + gone + 1, (--ndowns - gone) * sizeof(*downs));
        u->again = true;
    }
    struct rect l = cut_top(&r, 30);
    if (button(u, cut_left(&l, 130), "Open the folder", B_GHOST | B_SMALL)) {
        launch(sfmt("files %s", shell_quote(dir_down)));
        downs_open = false;
    }
    if (button(u, cut_right(&l, 100), "Clear list", B_GHOST | B_SMALL))
        for (int i = ndowns - 1; i >= 0; i--)
            if (downs[i]->done) {
                job_free(downs[i]);
                memmove(downs + i, downs + i + 1, (--ndowns - i) * sizeof(*downs));
            }
    popover_end(u);
    ui_wake(u, 0.5);
}

static void sug_list(struct ui *u, struct rect f) {
    if (!nsug) return;
    struct rect r = R(f.x, f.y + f.h + 5, f.w, nsug * 34 + 10);
    shadow(u->c, r, T.rad, 24, 8, 0x60000000);
    round_fill(u->c, r, T.rad, T.dark ? mix(T.card, RGB(0xFFFFFF), 0.035f) : RGB(0xFFFFFF));
    round_line(u->c, r, T.rad, 1, T.dark ? 0x26FFFFFF : 0x22101828);
    for (int i = 0; i < nsug; i++) {
        struct rect q = R(r.x + 5, r.y + 5 + i * 34, r.w - 10, 34);
        int h = ui_hit(u, 0x5b9000 + i, q);
        if (h & H_HOVER && (u->dx || u->dy)) sug_sel = i;
        if (sug_sel == i) round_fill(u->c, q, T.rad_s, alpha(T.accent, 0.2f));
        icon(u->c, sug[i].ic, R(q.x + 10, q.y + 9, 16, 16), T.dim);
        float w = MIN(text_w(F_REG, T.fs, sug[i].title), q.w - 50);
        text_in(u->c, R(q.x + 36, q.y, q.w - 46, 34), A_LEFT, F_REG, T.fs, sug[i].title, T.text);
        if (i && w + 120 < q.w)
            text_in(
                u->c, R(q.x + 48 + w, q.y, q.w - w - 60, 34), A_LEFT, F_REG, T.fs - 1, plain_host(sug[i].url), T.faint);
        if (h & H_PRESS) {
            char a[1024];
            strcpy(a, sug[i].url);
            nsug = 0;
            address(u, a, u->mods & M_CTRL);
            return;
        }
    }
}

static void find_bar(struct ui *u, struct rect r, struct tab *t) {
    struct doc *d = doc(t);
    struct page *p = d ? shown(d) : NULL;
    struct rect b = R(r.x + r.w - 372, r.y + 10, 356, 44);
    if (!p && !t->code) return;
    shadow(u->c, b, T.rad, 16, 4, 0x50000000);
    round_fill(u->c, b, T.rad, T.card);
    round_line(u->c, b, T.rad, 1, T.line);
    ui_hit(u, 0xf19d, b);
    b = inset2(b, 8, 7);
    if (icon_button(u, cut_right(&b, 30), "close", "Close (Esc)", 0) || ui_key(u, 0, KEY_ESC)) {
        find_on = false;
        if (p) {
            if (p->find_at >= 0 && p->find_at < p->find_n) p->sel = p->found[p->find_at];
            page_find(p, "", 0);
        }
        u->focus = 0;
        u->again = true;
        return;
    }
    int dir = 0;
    if (icon_button(u, cut_right(&b, 30), "chevron-down", "Next (Enter)", 0)) dir = 1;
    if (icon_button(u, cut_right(&b, 30), "chevron-up", "Previous (Shift+Enter)", 0)) dir = -1;
    int n = 0, at = 0;
    if (p) {
        n = p->find_n;
        at = p->find_at + 1;
    } else {
        n = t->code->f_n;
        at = n ? ed_where(t->code) : 0;
    }
    struct rect c = cut_right(&b, 72);
    int e = textbox(u, b, find_text, sizeof(find_text), "Find in this page", E_FOCUS);
    if (*find_text)
        text_in(u->c, c, A_CENTER, F_REG, T.fs - 1, n ? sfmt("%d of %d", at, n) : "not found", n ? T.dim : T.bad);
    if (e == 2) dir = u->mods & M_SHIFT ? -1 : 1;
    if (ui_key(u, 0, KEY_F3) || ui_key(u, M_CTRL, 'G')) dir = 1;
    if (ui_key(u, M_SHIFT, KEY_F3) || ui_key(u, M_CTRL | M_SHIFT, 'G')) dir = -1;
    if (p) {
        if (e == 1 || dir || strcmp(p->find, find_text)) {
            page_find(p, find_text, dir);
            u->again = true;
        }
    } else if (e == 1 || dir) {
        snprintf(t->code->find, sizeof(t->code->find), "%s", find_text);
        ed_find(t->code, dir ? dir : 1, e == 1);
        u->again = true;
    }
}

static void options_panel(struct ui *u) {
    struct rect r = modal(u, 500, 396, "Veil"), b = cut_bottom(&r, 34);
    struct rect l = cut_top(&r, 40);
    label(u, l, "Search with", A_LEFT);
    int e = 0;
    static char items[200];
    *items = 0;
    for (int i = 0; i < LEN(ENGINES); i++) {
        if (!strcmp(ENGINES[i].name, O.search)) e = i;
        if (i) strcat(items, "|");
        strcat(items, ENGINES[i].name);
    }
    static int sel;
    sel = e;
    if (dropdown(u, inset2(cut_right(&l, 230), 0, 3), items, &sel)) {
        snprintf(O.search, sizeof(O.search), "%s", ENGINES[sel].name);
        conf_save();
        struct entry *x = here(tab());
        if (x && !strcmp(x->url, "about:start")) reload(tab());
    }
    l = cut_top(&r, 40);
    label(u, l, "Start page", A_LEFT);
    if (textbox(u, inset2(cut_right(&l, 230), 0, 3), O.home, sizeof(O.home), "about:start", 0)) conf_save();
    static const int Z[] = { 80, 90, 100, 110, 125, 150 };
    l = cut_top(&r, 40);
    label(u, l, "Size of pages", A_LEFT);
    static int zi;
    zi = 2;
    for (int i = 0; i < LEN(Z); i++)
        if (Z[i] == O.zoom) zi = i;
    if (dropdown(u, inset2(cut_right(&l, 230), 0, 3), " 80 %| 90 %| 100 %| 110 %| 125 %| 150 %", &zi)) {
        float k = (float)Z[zi] / O.zoom;
        O.zoom = Z[zi];
        conf_save();
        for (int i = 0; i < ntabs; i++)
            for (int j = 0; j < tabs[i]->nh; j++) {
                struct doc *d = tabs[i]->h[j].d;
                if (d && (!j || tabs[i]->h[j - 1].d != d)) {
                    d->p->zoom *= k;
                    if (d->rd) d->rd->zoom *= k;
                }
            }
    }
    l = cut_top(&r, 40);
    label(u, l, "Load pictures", A_LEFT);
    if (toggle(u, R(l.x + l.w - 42, l.y + 8, 42, 24), &O.pics)) {
        conf_save();
        reload(tab());
    }
    l = cut_top(&r, 40);
    label(u, l, "Show the bookmarks below the address", A_LEFT);
    if (toggle(u, R(l.x + l.w - 42, l.y + 8, 42, 24), &O.bar)) conf_save();
    l = cut_top(&r, 40);
    label(u, l, P.tracker_block ? "Trackers are blocked" : "Trackers are not blocked", A_LEFT);
    if (button(u, inset2(cut_right(&l, 230), 0, 4), "Change in the settings", 0)) launch("settings security");
    if (button(u, cut_right(&b, 100), "Done", B_PRIMARY) || ui_key(u, 0, KEY_ESC)) {
        conf_open = false;
        u->again = true;
    }
    if (button(u, cut_left(&b, 190), "trash|Forget everything…", B_GHOST)) {
        conf_open = false;
        forget_ask = true;
    }
    modal_end(u);
}

static void command(const char *c) {  // links in Veil's own pages
    struct tab *t = tab();
    char q[1024] = "";
    const char *a = strchr(c, '?');
    if (a) unquote(a + 1, strlen(a + 1), q, sizeof(q));
    int i = atoi(q);
    if (!strncmp(c, "veil:search", 11)) {
        if (a && !strncmp(a, "?q=", 3) && a[3]) address(UI, q + 2, false);
    } else if (!strcmp(c, "veil:retry")) reload(t);
    else if (!strcmp(c, "veil:back")) {
        if (t->at > 0) tab_move(t, t->at - 1);
        else tab_go(t, O.home, NULL, N_SAME, 0, NULL);
    } else if (!strncmp(c, "veil:plain?", 11)) {
        set_add(&plain_ok, q);
        reload(t);
    } else if (!strncmp(c, "veil:cert?", 10)) {
        set_add(&cert_ok, q);
        reload(t);
    } else if (!strncmp(c, "veil:track?", 11)) {
        set_add(&track_ok, q);
        reload(t);
    } else if (!strcmp(c, "veil:forget")) forget_ask = true;
    else if (!strncmp(c, "veil:unmark?", 12) && i >= 0 && i < nfavs) {
        fav_toggle(favs[i].url, NULL);
        reload(t);
    } else if (!strncmp(c, "veil:raise?", 11) && i > 0 && i < nfavs) {
        struct fav f = favs[i];
        favs[i] = favs[i - 1];
        favs[i - 1] = f;
        favs_save();
        reload(t);
    }
}

static void keys(struct ui *u) {
    struct tab *t = tab();
    if (ui_key(u, M_CTRL, 'T')) tab_new("about:start", true, NULL);
    else if (ui_key(u, M_CTRL, 'W')) tab_close(cur);
    else if (ui_key(u, M_CTRL, KEY_TAB) || ui_key(u, M_CTRL, KEY_PGDN)) {
        cur = (cur + 1) % ntabs;
        find_on = false;
    } else if (ui_key(u, M_CTRL | M_SHIFT, KEY_TAB) || ui_key(u, M_CTRL, KEY_PGUP)) {
        cur = (cur + ntabs - 1) % ntabs;
        find_on = false;
    } else if (ui_key(u, M_CTRL, 'L') || ui_key(u, 0, KEY_F6) || ui_key(u, M_ALT, 'D')) focus_addr = true;
    else if (ui_key(u, M_CTRL, 'R') || ui_key(u, 0, KEY_F5) || ui_key(u, M_CTRL, KEY_F5)) reload(t);
    else if (ui_key(u, M_ALT, KEY_LEFT)) tab_move(t, t->at - 1);
    else if (ui_key(u, M_ALT, KEY_RIGHT)) tab_move(t, t->at + 1);
    else if (ui_key(u, M_ALT, KEY_HOME)) address(u, O.home, false);
    else if (ui_key(u, M_CTRL, 'F')) {
        find_on = true;
        u->focus = 0;
        u->tb.id = 0;
    } else if (ui_key(u, M_CTRL, 'D')) {
        struct entry *e = here(t);
        if (e && is_web(e->url)) fav_toggle(e->url, e->title);
    } else if (ui_key(u, M_CTRL, 'U')) source();
    else if (ui_key(u, M_CTRL, 'S')) save_page();
    else if (ui_key(u, M_CTRL, 'J')) {
        if (ndowns) downs_open = !downs_open;
        else say("There are no downloads yet", false);
    } else if (ui_key(u, M_CTRL, 'H')) tab_new("about:history", true, NULL);
    else if (ui_key(u, M_CTRL, 'B')) tab_new("about:bookmarks", true, NULL);
    else if (ui_key(u, M_CTRL | M_SHIFT, 'T')) {
        if (nshut) {
            char *s = shut[--nshut];
            tab_new(s, true, NULL);
            free(s);
        }
    } else if (ui_key(u, M_CTRL, '=') || ui_key(u, M_CTRL, '+') || ui_key(u, M_CTRL | M_SHIFT, '+')) zoom_by(1);
    else if (ui_key(u, M_CTRL, '-')) zoom_by(-1);
    else if (ui_key(u, M_CTRL, '0')) zoom_by(0);
    else if (ui_key(u, 0, KEY_F11)) win_state(u->win, 3);
    else if (ui_key(u, M_CTRL | M_ALT, 'R') || ui_key(u, 0, KEY_F9)) reader();
    else if (ui_key(u, M_CTRL | M_SHIFT, KEY_DELETE)) forget_ask = true;
    else
        for (int i = 1; i < 10; i++)
            if (ui_key(u, M_CTRL, '0' + i)) {
                cur = i == 9 ? ntabs - 1 : MIN(i - 1, ntabs - 1);
                find_on = false;
            }
}

static void page_menu(struct ui *u) {
    static struct str it;
    it.n = 0;
    put(&it, "", 0);
    static int act[24];
    int n = 0;
    struct tab *t = tab();
#define ITEM(id, s) (n ? put(&it, "|", 1) : (void)0, put(&it, s, -1), act[n++] = id)
    if (ctx.link) {
        bool w = is_web(ctx.link);
        ITEM(1, w ? "plus:Open in a new tab" : "plus:!Open in a new tab");
        ITEM(2, "copy:Copy the address");
        ITEM(3, w ? "download:Download" : "download:!Download");
    }
    if (ctx.img) {
        if (n) ITEM(0, "-");
        ITEM(4, "image:Open the picture");
        ITEM(5, "download:Save the picture");
        ITEM(6, "Copy the address of the picture");
    }
    if (ctx.sel) {
        if (n) ITEM(0, "-");
        ITEM(7, "copy:Copy\tCtrl+C");
        char s[60];
        snprintf(s, sizeof(s), "%.30s", ctx.sel);
        for (char *p = s; *p; p++)
            if (*p == '|' || *p == '\n' || *p == '\t') *p = ' ';
        int k = strlen(s);
        while (k && (s[k - 1] & 0xC0) == 0x80) k--;
        if (k && s[k - 1] & 0x80) s[k - 1] = 0;
        ITEM(8, sfmt("search:Search for “%s”", s));
    }
    if (!n) {
        ITEM(9, t->at > 0 ? "arrow-left:Back\tAlt+Left" : "arrow-left:!Back\tAlt+Left");
        ITEM(10, t->at + 1 < t->nh ? "arrow-right:Forward\tAlt+Right" : "arrow-right:!Forward\tAlt+Right");
        ITEM(11, "refresh:Reload\tCtrl+R");
        ITEM(0, "-");
        ITEM(12, "save:Save the page\tCtrl+S");
        ITEM(13, "code:Source text\tCtrl+U");
    }
    int m = menu(u, "page", it.b);
    if (m < 0 || m >= n) return;
    struct doc *d = doc(t);
    struct page *from = d ? d->p : NULL;
    struct entry *e = here(t);
    switch (act[m]) {
    case 1: quiet_open(ctx.link, from); break;
    case 2: clipboard_set(ctx.link, -1); break;
    case 3: save_url(ctx.link, from); break;
    case 4:
        if (is_web(ctx.img) || !strncasecmp(ctx.img, "file:", 5)) tab_new(ctx.img, true, from);
        else say("This picture is part of the page", false);
        break;
    case 5: save_url(ctx.img, from); break;
    case 6: clipboard_set(ctx.img, -1); break;
    case 7: clipboard_set(ctx.sel, -1); break;
    case 8: {
        char a[2048];
        search_for(ctx.sel, a, sizeof(a));
        tab_new(a, true, NULL);
        break;
    }
    case 9: tab_move(t, t->at - 1); break;
    case 10: tab_move(t, t->at + 1); break;
    case 11: reload(t); break;
    case 12: save_page(); break;
    case 13: source(); break;
    }
    (void)e;
}

static void main_menu(struct ui *u) {
    struct tab *t = tab();
    struct doc *d = doc(t);
    int m = menu(u, "main",
        nshut
            ? "plus:New tab\tCtrl+T|undo:Open the last closed tab again\tCtrl+Shift+T|-|star:Bookmarks\tCtrl+B|history:History of this session\tCtrl+H|download:Downloads\tCtrl+J|-|search:Find in this page\tCtrl+F|file-text:Reader\tF9|zoom-in:Larger\tCtrl++|zoom-out:Smaller\tCtrl+-|-|save:Save the page\tCtrl+S|code:Source text\tCtrl+U|-|trash:Forget everything…\tCtrl+Shift+Del|sliders:Options…|shield:How Veil protects you"
            : "plus:New tab\tCtrl+T|undo:!Open the last closed tab again\tCtrl+Shift+T|-|star:Bookmarks\tCtrl+B|history:History of this session\tCtrl+H|download:Downloads\tCtrl+J|-|search:Find in this page\tCtrl+F|file-text:Reader\tF9|zoom-in:Larger\tCtrl++|zoom-out:Smaller\tCtrl+-|-|save:Save the page\tCtrl+S|code:Source text\tCtrl+U|-|trash:Forget everything…\tCtrl+Shift+Del|sliders:Options…|shield:How Veil protects you");
    (void)d;
    switch (m) {
    case 0: tab_new("about:start", true, NULL); break;
    case 1:
        if (nshut) {
            char *s = shut[--nshut];
            tab_new(s, true, NULL);
            free(s);
        }
        break;
    case 3: tab_new("about:bookmarks", true, NULL); break;
    case 4: tab_new("about:history", true, NULL); break;
    case 5:
        if (ndowns) downs_open = true;
        else say("There are no downloads yet", false);
        break;
    case 7:
        find_on = true;
        u->focus = 0;
        break;
    case 8: reader(); break;
    case 9: zoom_by(1); break;
    case 10: zoom_by(-1); break;
    case 12: save_page(); break;
    case 13: source(); break;
    case 15: forget_ask = true; break;
    case 16: conf_open = true; break;
    case 17: tab_new("about:privacy", true, NULL); break;
    }
}

static void frame(struct ui *u, void *x) {
    UI = u;
    keys(u);
    struct tab *t = tab();
    bool full = u->state & 4, bars = !full || u->my < 88 || u->focus == addr_id(u, t) || u->pop.id;
    struct rect r = R(0, 0, u->w, u->h), field = { 0 };
    if (bars) {
        struct rect b;
        r = header_bar(u, 84, &b);
        b.h = 42;
        tab_strip(u, b);
        t = tab();
        struct rect tb = R(0, 42, u->w, 42);
        toolbar(u, tb, t);
        field = R(8 + 34 * 4 + 6, 45, u->w - 16 - 34 * 4 - 12 - 36 - (ndowns ? 36 : 0), 32);
        if (O.bar && nfavs) {
            struct rect f = cut_top(&r, 32);
            fill(u->c, f, T.side);
            fill(u->c, R(f.x, f.y + f.h - 1 / u->c->s, f.w, 1 / u->c->s), T.line);
            fav_bar(u, f);
        }
    }
    t = tab();
    for (int i = 0; i < ntabs; i++)
        if (tabs[i]->coming) {
            if (page_waits(tabs[i]->coming->p)) ui_wake(u, 0.1);
            else commit(tabs[i]);
        }
    struct doc *d = doc(t);
    struct entry *e = here(t);
    double now = now_s();
    const char *title = t->code ? t->name : e ? e->title : "Veil";
    if (u->win) win_title(u->win, sfmt("%.90s – Veil", title));
    if (t->code) {
        if (code_focus) u->focus = ptr_id(u, t->code);
        code_focus = false;
        ed_view(u, r, t->code);
    } else if (d) {
        struct page *p = shown(d);
        acting = p;
        if (d->want_y > 0) {
            if (u->wheel || u->pressed || u->key || now - d->shown > 5) d->want_y = 0;
            else if (p->sc.h >= d->want_y + r.h || now - d->shown > 2) {
                p->sc.to = p->sc.y = d->want_y;
                d->want_y = 0;
            } else ui_wake(u, 0.1);
        }
        if (u->mods & M_CTRL && u->wheel && inside(r, u->mx, u->my) && u->layer >= u->top_layer) {
            int n = wheel_steps(u, 1);
            for (; n; n += n < 0 ? 1 : -1) zoom_by(n < 0 ? 1 : -1);
        }
        page_view(u, r, p);
        acting = NULL;
        if (p == d->p && strcmp(p->url, e->url)) {
            char nu[2048];
            snprintf(nu, sizeof(nu), "%s", p->url);
            float y = p->sc.y;
            for (int i = t->nh - 1; i > t->at; i--) {
                struct doc *o = t->h[i].d;
                bool used = o == d;
                for (int k = 0; k <= t->at; k++) used |= t->h[k].d == o;
                if (o && !used) doc_drop(t, o);
                entry_free(&t->h[i]);
                t->nh--;
            }
            e->y = y;
            t->h = realloc(t->h, (t->nh + 1) * sizeof(*t->h));
            e = &t->h[t->nh];
            memset(e, 0, sizeof(*e));
            e->d = d;
            e->url = strdup(nu);
            e->title = strdup(t->h[t->at].title);
            t->at = t->nh++;
            if (!t->typing) snprintf(t->addr, sizeof(t->addr), "%s", nu);
            been_there(nu, true);
        }
        if (!d->judged && !page_waits(p) && now - d->shown > 0.4 && d->sec >= SEC_PLAIN && !d->error) {
            d->judged = true;
            d->article = page_article(d->p);
            u->again |= d->article != NULL;
        } else if (!d->judged) ui_wake(u, 0.45);
        if (*p->refresh && !d->moved_on && !t->nav && p->refresh_s < 30) {
            double left = d->shown + p->refresh_s - now;
            if (left > 0) ui_wake(u, left + 0.01);
            else {
                d->moved_on = true;
                if (t->hops++ < 8 && strcmp(p->refresh, p->url)) {
                    static char to[2048];
                    strcpy(to, p->refresh);
                    go(NULL, to, NULL, p->refresh_s < 3 ? 4 : 0);
                    want.from = p;
                }
            }
        }
        if (u->pressed || u->key) t->hops = 0;
        if (*p->over) {
            float w = MIN(text_w(F_REG, T.fs - 1, p->over) + 18, r.w * 0.7f);
            struct rect b = R(r.x + 6, r.y + r.h - 30, w, 24);
            round_fill(u->c, b, 6, T.card);
            round_line(u->c, b, 6, 1, T.line);
            text_in(u->c, inset2(b, 9, 0), A_LEFT, F_REG, T.fs - 1, p->over, T.dim);
        }
    } else fill(u->c, r, T.bg);
    if (t->nav || t->coming) {
        float k = fmodf(u->t - t->t0, 1.2f) / 1.2f, w = u->w * 0.25f;
        struct box o = clip_to(u->c, R(0, r.y - 2, u->w, 2));
        if (bars) round_fill(u->c, R(-w + (u->w + w) * smooth(k), r.y - 2, w, 2), 1, T.accent);
        u->c->clip = o;
        if (P.anim) ui_wake(u, 0.03);
    }
    if (u->key == KEY_ESC && !u->key_used && !find_on && (t->nav || t->coming)) {
        stop(t);
        u->key_used = true;
    }
    if (find_on) find_bar(u, r, t);
    if (bars) sug_list(u, field);
    page_menu(u);
    main_menu(u);
    if (shield_open) shield_panel(u, tab());
    if (downs_open) downs_panel(u);
    if (conf_open) options_panel(u);
    if (forget_ask) {
        int c = confirm(u, "Forget everything?",
            "All tabs are closed. The history, cookies and pages of this session are erased from memory. Bookmarks and downloaded files stay.",
            "Forget", "Cancel", 0);
        if (c) {
            forget_ask = false;
            if (c == 1) forget_all();
        }
    }
    if (want.url) {
        char *url = want.url, *body = want.body;
        int how = want.how;
        struct page *from = want.from;
        memset(&want, 0, sizeof(want));
        t = tab();
        struct doc *o = from ? doc_of(from) : NULL;
        if (!strncmp(url, "veil:", 5)) {
            if (o && from->internal) command(url);
        } else if (!strncasecmp(url, "mailto:", 7) || !strncasecmp(url, "tel:", 4)) {
            const char *a = strchr(url, ':') + 1;
            char s[256];
            unquote(a, strcspn(a, "?"), s, sizeof(s));
            clipboard_set(s, -1);
            say(sfmt("Copied: %.90s", s), false);
        } else if (how == 2 || how == 3) save_url(url, from);
        else if (how == 1) quiet_open(url, from);
        else tab_go(t, url, body, how == 4 ? N_SAME : N_NEW, 0, from);
        free(url);
        free(body);
        u->again = true;
    }
    // this window may not read the files of the user, a new one may read this one file
    if (u->dropped) {
        char f[PATH_MAX + 16];
        snprintf(f, sizeof(f), "file://%s", u->dropped);
        if (is_web(u->dropped)) address(u, u->dropped, false);
        else if (access(u->dropped, R_OK)) launch(sfmt("browser %s", shell_quote(u->dropped)));
        else tab_go(tab(), f, NULL, N_NEW, 0, NULL);
    }
    for (int i = 0; i < ntabs; i++)
        if (i != cur) {
            struct doc *b = doc(tabs[i]);
            if (b && b->shown > 0 && now - b->shown > 90) {
                page_sleep(b->p);
                if (b->rd) page_sleep(b->rd);
                b->shown = -b->shown;
            }
        }
    if (d && t == tab() && doc(t) == d) d->shown = d->shown < 0 ? now : d->shown;
    say_frame(u);
    if (find_on && tab()->code) {}
}

static void restyled(void) {
    for (int i = 0; i < ntabs; i++) {
        struct entry *e = here(tabs[i]);
        if (e && e->d && e->d->p->internal && !e->d->error && !tabs[i]->nav)
            tab_go(tabs[i], e->url, NULL, N_SAME, 0, NULL);
    }
}

// from here on a mistake in the page engine cannot reach the files or programs of the user
static void lock_in(const char *file) {
    char d[PATH_MAX], own[PATH_MAX];
    vx_unveil("/system", "r");
    vx_unveil("/packs/extra/fonts", "r");
    vx_unveil("/etc", "r");
    vx_unveil("/dev/urandom", "r");
    vx_unveil("/dev/null", "rw");
    snprintf(own, sizeof(own), "%s/.config/aura/settings.conf", home_dir());
    vx_unveil(own, "r");
    vx_unveil(dir_conf, "rwc");
    vx_unveil(dir_down, "rwc");
    if (file) {
        snprintf(d, sizeof(d), "%s", file);
        char *s = strrchr(d, '/');
        if (s) *s = 0;
        bool wide = !*d || !strcmp(d, home_dir()) || !strcmp(d, "/tmp") || !strcmp(d, "/home");
        vx_unveil(wide ? file : d, "r");
    }
    locked = !vx_unveil(NULL, NULL) && !vx_pledge("stdio rpath wpath inet unix");
}

int app_browser(int argc, char **argv) {
    snprintf(dir_conf, sizeof(dir_conf), "%s/.config/aura/veil", home_dir());
    snprintf(dir_down, sizeof(dir_down), "%s/Downloads", home_dir());
    mkdirs(dir_conf);
    mkdirs(dir_down);
    trackers_init();
    struct vx_sysstat st;
    int slots = 2;
    if (!vx_sysstat(&st) && st.mem_total > 1ull << 30) {
        slots = 4;
        cache_max = 48 << 20;
    }
    sem_init(&decoders, 0, slots);
    if (pipe2(pipe_, O_CLOEXEC | O_NONBLOCK)) return 1;
    signal(SIGPIPE, SIG_IGN);
    struct win *w = win_open("Veil", "browser", 1120, 760, 0, frame, NULL);
    UI = &w->ui;
    app_theme_changed(restyled);
    app_watch(pipe_[0], deliver, NULL);
    conf_load();
    favs_load();
    char first[PATH_MAX] = "";
    for (int i = 1; i < argc; i++) {
        char a[PATH_MAX + 16], p[PATH_MAX];
        const char *f = !strncmp(argv[i], "file://", 7) ? argv[i] + 7 : argv[i];
        if (*argv[i] != '?' && !strstr(f, "://") && !access(f, F_OK) && realpath(f, p)) {
            if (!*first) strcpy(first, p);
            struct str q = { 0 };
            put(&q, "file://", -1);
            for (const char *s = p; *s; s++)
                if (strchr("%?#", *s)) putf(&q, "%%%02X", *s);
                else put(&q, s, 1);
            snprintf(a, sizeof(a), "%s", q.b);
            free(q.b);
        } else to_address(argv[i], a, sizeof(a));
        if (ntabs) cur = ntabs - 1;
        tab_new(a, !ntabs, NULL);
    }
    cur = 0;
    if (!ntabs) {
        tab_new(!strcmp(O.home, "about:start") ? O.home : "about:blank", true, NULL);
        if (strcmp(O.home, "about:start")) address(UI, O.home, false);
    }
    text_w(F_REG, 13, "a");
    home_dir();
    lock_in(*first ? first : NULL);
    return app_run();
}
