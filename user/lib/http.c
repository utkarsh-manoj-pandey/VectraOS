// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include "http.h"
#include <bearssl.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "../../third_party/miniz/miniz.h"

// ---- certificates -------------------------------------------------------------------------------
static br_x509_trust_anchor *anchors;
static size_t nanchors;
static pthread_once_t once = PTHREAD_ONCE_INIT;

struct buf {
    unsigned char *p;
    size_t n, cap;
};

static void add(void *a, const void *d, size_t n) {
    struct buf *b = a;
    if (b->n + n > b->cap) {
        b->cap = (b->n + n) * 2 + 256;
        b->p = realloc(b->p, b->cap);
    }
    if (!b->p) abort();
    memcpy(b->p + b->n, d, n);
    b->n += n;
}

static void *dup_mem(const void *p, size_t n) {
    void *q = malloc(n + 1);
    if (q) memcpy(q, p, n);
    return q;
}

static void add_anchor(const unsigned char *der, size_t n) {
    br_x509_decoder_context dc;
    struct buf dn = { 0 };
    br_x509_decoder_init(&dc, add, &dn);
    br_x509_decoder_push(&dc, der, n);
    br_x509_pkey *pk = br_x509_decoder_get_pkey(&dc);
    if (!pk) {
        free(dn.p);
        return;
    }
    anchors = realloc(anchors, (nanchors + 1) * sizeof(*anchors));
    br_x509_trust_anchor *t = &anchors[nanchors];
    memset(t, 0, sizeof(*t));
    t->dn.data = dn.p;
    t->dn.len = dn.n;
    t->flags = br_x509_decoder_isCA(&dc) ? BR_X509_TA_CA : 0;
    t->pkey.key_type = pk->key_type;
    if (pk->key_type == BR_KEYTYPE_RSA) {
        t->pkey.key.rsa.n = dup_mem(pk->key.rsa.n, pk->key.rsa.nlen);
        t->pkey.key.rsa.nlen = pk->key.rsa.nlen;
        t->pkey.key.rsa.e = dup_mem(pk->key.rsa.e, pk->key.rsa.elen);
        t->pkey.key.rsa.elen = pk->key.rsa.elen;
    } else {
        t->pkey.key.ec.curve = pk->key.ec.curve;
        t->pkey.key.ec.q = dup_mem(pk->key.ec.q, pk->key.ec.qlen);
        t->pkey.key.ec.qlen = pk->key.ec.qlen;
    }
    nanchors++;
}

static void load_anchors(void) {
    const char *path = getenv("SSL_CERT_FILE");
    FILE *f = fopen(path && *path ? path : "/system/share/ca.pem", "r");
    if (!f) f = fopen("/etc/ssl/certs/ca-certificates.crt", "r");
    if (!f) return;
    br_pem_decoder_context pc;
    br_pem_decoder_init(&pc);
    struct buf der = { 0 };
    char b[4096];
    size_t n;
    int in = 0;
    while ((n = fread(b, 1, sizeof(b), f)) > 0)
        for (size_t o = 0; o < n;) {
            o += br_pem_decoder_push(&pc, b + o, n - o);
            switch (br_pem_decoder_event(&pc)) {
            case BR_PEM_BEGIN_OBJ:
                in = !strcmp(br_pem_decoder_name(&pc), "CERTIFICATE") ||
                    !strcmp(br_pem_decoder_name(&pc), "TRUSTED CERTIFICATE");
                der.n = 0;
                br_pem_decoder_setdest(&pc, in ? add : NULL, &der);
                break;
            case BR_PEM_END_OBJ:
                if (in) add_anchor(der.p, der.n);
                in = 0;
                break;
            case BR_PEM_ERROR: goto out;
            }
        }

out:
    free(der.p);
    fclose(f);
}

// ---- connections --------------------------------------------------------------------------------
// takes the key out of the first certificate and checks nothing
struct any {
    const br_x509_class *vt;
    br_x509_decoder_context dc;
    int n;
};

static void any_start(const br_x509_class **c, const char *name) { ((struct any *)(void *)c)->n = 0; }

static void any_cert(const br_x509_class **c, uint32_t len) {
    struct any *a = (void *)c;
    if (!a->n) br_x509_decoder_init(&a->dc, NULL, NULL);
}

static void any_add(const br_x509_class **c, const unsigned char *b, size_t n) {
    struct any *a = (void *)c;
    if (!a->n) br_x509_decoder_push(&a->dc, b, n);
}

static void any_end(const br_x509_class **c) { ((struct any *)(void *)c)->n++; }

static unsigned any_done(const br_x509_class **c) {
    struct any *a = (void *)c;
    return a->n && br_x509_decoder_get_pkey(&a->dc) ? 0 : BR_ERR_X509_EMPTY_CHAIN;
}

static const br_x509_pkey *any_key(const br_x509_class *const *c, unsigned *use) {
    struct any *a = (void *)c;
    if (use) *use = BR_KEYTYPE_KEYX | BR_KEYTYPE_SIGN;
    return br_x509_decoder_get_pkey(&a->dc);
}

static const br_x509_class ANY = { sizeof(struct any), any_start, any_cert, any_add, any_end, any_done, any_key };

struct conn {
    int fd, tls;
    struct any any;
    char host[256], port[8];
    br_ssl_client_context sc;
    br_x509_minimal_context xc;
    br_sslio_context io;
    unsigned char iobuf[BR_SSL_BUFSIZE_BIDI];
    unsigned char in[16384];
    size_t ip, in_n;
    time_t idle;
    int timeout;
};

static struct conn *pool[8];
static pthread_mutex_t pool_lock = PTHREAD_MUTEX_INITIALIZER;

static int wait_fd(struct conn *c, int ev) {
    struct pollfd p = { c->fd, ev, 0 };
    int r;
    do r = poll(&p, 1, c->timeout * 1000);
    while (r < 0 && errno == EINTR);
    if (!r) errno = ETIMEDOUT;
    return r > 0 ? 0 : -1;
}

static int low_read(void *x, unsigned char *d, size_t n) {
    struct conn *c = x;
    for (;;) {
        ssize_t r = recv(c->fd, d, n, MSG_DONTWAIT);
        if (r > 0) return r;
        if (!r) return -1;
        if (errno != EAGAIN && errno != EINTR) return -1;
        if (wait_fd(c, POLLIN)) return -1;
    }
}

static int low_write(void *x, const unsigned char *d, size_t n) {
    struct conn *c = x;
    for (;;) {
        ssize_t r = send(c->fd, d, n, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (r > 0) return r;
        if (r < 0 && errno != EAGAIN && errno != EINTR) return -1;
        if (wait_fd(c, POLLOUT)) return -1;
    }
}

static void conn_close(struct conn *c) {
    if (!c) return;
    if (c->fd >= 0) close(c->fd);
    free(c);
}

static const char *tls_error(int e) {
    switch (e) {
    case BR_ERR_X509_EXPIRED: return "the certificate of this site has expired, or the clock of this computer is wrong";
    case BR_ERR_X509_BAD_SERVER_NAME: return "the certificate belongs to another site";
    case BR_ERR_X509_NOT_TRUSTED: return "the certificate is not signed by an authority this system trusts";
    case BR_ERR_BAD_VERSION:
    case BR_ERR_UNSUPPORTED_VERSION: return "the site needs a newer TLS version than 1.2";
    case BR_ERR_BAD_CIPHER_SUITE:
    case BR_ERR_BAD_HANDSHAKE: return "no common encryption method";
    case 256 + 256 + 40:
    case 256 + 40: return "the site refused the connection (no common encryption method, possibly TLS 1.3 only)";
    case 256 + 70: return "the site only accepts TLS 1.3";
    case BR_ERR_IO: return "the connection was interrupted";
    }
    return NULL;
}

static struct conn *conn_open(
    const char *host, const char *port, int tls, const struct http_opts *o, struct http_result *r, int *reused) {
    pthread_mutex_lock(&pool_lock);
    *reused = 0;
    time_t now = time(NULL);
    for (int i = 0; i < 8; i++)
        if (pool[i]) {
            struct conn *c = pool[i];
            if (now - c->idle > 20) {
                pool[i] = NULL;
                conn_close(c);
                continue;
            }
            if (c->tls == tls && !strcmp(c->host, host) && !strcmp(c->port, port)) {
                pool[i] = NULL;
                pthread_mutex_unlock(&pool_lock);
                struct pollfd p = { c->fd, POLLIN, 0 };
                if (poll(&p, 1, 0)) {
                    conn_close(c);
                    return conn_open(host, port, tls, o, r, reused);
                }
                *reused = 1;
                c->timeout = o->timeout ? o->timeout : 30;
                return c;
            }
        }
    pthread_mutex_unlock(&pool_lock);
    const char *to = host, *at = port;
#ifdef VX_TEST  // the tests have servers of their own: VX_SERVERS=PORT,TLSPORT leads every name there
    char tp[2][8];
    const char *sv = getenv("VX_SERVERS");
    if (sv && sscanf(sv, "%7[0-9],%7[0-9]", tp[0], tp[1]) == 2 && strcmp(host, "127.0.0.1")) {
        to = "127.0.0.1";
        at = tp[!!tls];
    }
#endif
    struct addrinfo h = { .ai_socktype = SOCK_STREAM, .ai_family = AF_INET }, *a;
    int e = getaddrinfo(to, at, &h, &a);
    if (e) {
        snprintf(r->error, sizeof(r->error),
            e == EAI_AGAIN || e == EAI_SYSTEM ? "no answer from the name server, is the network connected?"
                                              : "there is no server called %.90s",
            host);
        return NULL;
    }
    struct conn *c = calloc(1, sizeof(*c));
    if (!c) {
        freeaddrinfo(a);
        return NULL;
    }
    c->fd = -1;
    c->timeout = o->timeout ? o->timeout : 30;
    int err = 0;
    for (struct addrinfo *x = a; x; x = x->ai_next) {
        if (o->no_local && to == host) {
            unsigned ip = ntohl(((struct sockaddr_in *)x->ai_addr)->sin_addr.s_addr), k = ip >> 24;
            if (k == 127 || k == 10 || k == 0 || ip >> 16 == 0xC0A8 || ip >> 20 == 0xAC1 || ip >> 16 == 0xA9FE) {
                err = EACCES;
                continue;
            }
        }
        c->fd = socket(x->ai_family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (c->fd < 0) {
            err = errno;
            continue;
        }
        int one = 1;
        setsockopt(c->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        if (!connect(c->fd, x->ai_addr, x->ai_addrlen)) break;
        if (errno == EINPROGRESS) {
            struct pollfd p = { c->fd, POLLOUT, 0 };
            int k = poll(&p, 1, (c->timeout < 12 ? c->timeout : 12) * 1000);
            socklen_t l = sizeof(err);
            err = ETIMEDOUT;
            if (k > 0) getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &err, &l);
            if (!err) break;
        } else err = errno;
        close(c->fd);
        c->fd = -1;
    }
    freeaddrinfo(a);
    if (c->fd < 0) {
        snprintf(r->error, sizeof(r->error), "cannot connect to %.90s: %s", host, strerror(err));
        free(c);
        return NULL;
    }
    snprintf(c->host, sizeof(c->host), "%s", host);
    snprintf(c->port, sizeof(c->port), "%s", port);
    c->tls = tls;
    if (!tls) return c;
    pthread_once(&once, load_anchors);
    if (!nanchors && !o->trust) {
        snprintf(r->error, sizeof(r->error), "the list of trusted certificate authorities is missing");
        conn_close(c);
        return NULL;
    }
    br_ssl_client_init_full(&c->sc, &c->xc, anchors, nanchors);
    br_ssl_engine_set_versions(&c->sc.eng, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_buffer(&c->sc.eng, c->iobuf, sizeof(c->iobuf), 1);
    unsigned char seed[32];
    if (getrandom(seed, 32, 0) == 32) br_ssl_engine_inject_entropy(&c->sc.eng, seed, 32);
    static const char *alpn[] = { "http/1.1" };
    br_ssl_engine_set_protocol_names(&c->sc.eng, alpn, 1);
    if (o->trust) {
        c->any.vt = &ANY;
        br_ssl_engine_set_x509(&c->sc.eng, &c->any.vt);
    }
    br_ssl_client_reset(&c->sc, host, 0);
    br_sslio_init(&c->io, &c->sc.eng, low_read, c, low_write, c);
    br_sslio_flush(&c->io);
    int s = br_ssl_engine_last_error(&c->sc.eng);
    if (s) {
        const char *t = tls_error(s);
        if (t) snprintf(r->error, sizeof(r->error), "%s", t);
        else snprintf(r->error, sizeof(r->error), "no secure connection (TLS error %d)", s);
        conn_close(c);
        return NULL;
    }
    return c;
}

static int conn_write(struct conn *c, const char *d, size_t n) {
    if (c->tls) return br_sslio_write_all(&c->io, d, n) < 0 ? -1 : 0;
    while (n) {
        int k = low_write(c, (const unsigned char *)d, n);
        if (k < 0) return -1;
        d += k;
        n -= k;
    }
    return 0;
}

static int conn_flush(struct conn *c) { return c->tls ? br_sslio_flush(&c->io) : 0; }

static int conn_fill(struct conn *c) {
    if (c->ip < c->in_n) return 1;
    int k = c->tls ? br_sslio_read(&c->io, c->in, sizeof(c->in)) : low_read(c, c->in, sizeof(c->in));
    c->ip = 0;
    c->in_n = k > 0 ? k : 0;
    return k > 0;
}

static int conn_line(struct conn *c, char *b, size_t n) {
    size_t k = 0;
    for (;;) {
        if (!conn_fill(c)) return -1;
        char x = c->in[c->ip++];
        if (x == '\n') {
            if (k && b[k - 1] == '\r') k--;
            b[k] = 0;
            return k;
        }
        if (k + 1 < n) b[k++] = x;
    }
}

static void conn_keep(struct conn *c) {
    c->idle = time(NULL);
    pthread_mutex_lock(&pool_lock);
    int k = -1;
    for (int i = 0; i < 8; i++) {
        if (!pool[i]) {
            k = i;
            break;
        }
        if (k < 0 || pool[i]->idle < pool[k]->idle) k = i;
    }
    struct conn *old = pool[k];
    pool[k] = c;
    pthread_mutex_unlock(&pool_lock);
    conn_close(old);
}

// ---- URLs ---------------------------------------------------------------------------------------
static int split_url(const char *u, int *tls, char *host, char *port, const char **path) {
    if (!strncasecmp(u, "https://", 8)) {
        *tls = 1;
        u += 8;
    } else if (!strncasecmp(u, "http://", 7)) {
        *tls = 0;
        u += 7;
    } else return -1;
    size_t n = strcspn(u, "/?#");
    const char *at = memrchr(u, '@', n);
    size_t s = at ? at - u + 1 : 0;
    const char *c = memchr(u + s, ':', n - s);
    size_t hn = c ? (size_t)(c - u - s) : n - s;
    if (!hn || hn > 253) return -1;
    memcpy(host, u + s, hn);
    host[hn] = 0;
    for (char *p = host; *p; p++) {
        *p = tolower((unsigned char)*p);
        if (!isalnum((unsigned char)*p) && *p != '-' && *p != '.' && *p != '_') return -1;
    }
    if (c && u + n - c - 1 > 0) snprintf(port, 8, "%.*s", (int)(u + n - c - 1), c + 1);
    else strcpy(port, *tls ? "443" : "80");
    *path = u + n;
    return 0;
}

int url_join(const char *base, const char *ref, char *out, size_t n) {
    while (isspace((unsigned char)*ref)) ref++;
    const char *p = ref;
    while (isalnum((unsigned char)*p) || *p == '+' || *p == '-' || *p == '.') p++;
    if (*p == ':' && p > ref) {
        snprintf(out, n, "%s", ref);
        return 0;
    }
    const char *s = strstr(base, "://");
    if (!s) {
        snprintf(out, n, "%s", ref);
        return -1;
    }
    if (!strncmp(ref, "//", 2)) {
        snprintf(out, n, "%.*s%s", (int)(s - base + 1), base, ref);
        return 0;
    }
    const char *path = s + 3 + strcspn(s + 3, "/?#");
    size_t pl = strcspn(path, "?#");
    if (!*ref) {
        snprintf(out, n, "%.*s", (int)strcspn(base, "#"), base);
        return 0;
    }
    if (*ref == '#') {
        snprintf(out, n, "%.*s%s", (int)strcspn(base, "#"), base, ref);
        return 0;
    }
    if (*ref == '?') {
        snprintf(out, n, "%.*s%s%s", (int)(path - base + pl), base, pl ? "" : "/", ref);
        return 0;
    }
    char t[4096], o[4096];
    if (*ref == '/') snprintf(t, sizeof(t), "%s", ref);
    else {
        const char *sl = memrchr(path, '/', pl);
        snprintf(t, sizeof(t), "%.*s%s", sl ? (int)(sl - path + 1) : 1, sl ? path : "/", ref);
    }
    // remove "." and ".." segments
    size_t q = strcspn(t, "?#"), k = 0;
    char tail[4096];
    snprintf(tail, sizeof(tail), "%s", t + q);
    t[q] = 0;
    for (char *c = t; *c;) {
        char *e = strchrnul(c + 1, '/');
        size_t l = e - c;
        if (l == 2 && c[1] == '.') {
            if (!*e) o[k++] = '/';
        } else if (l == 3 && c[1] == '.' && c[2] == '.') {
            while (k && o[--k] != '/');
            if (!*e) o[k++] = '/';
        } else {
            memcpy(o + k, c, l);
            k += l;
        }
        c = e;
    }
    o[k] = 0;
    snprintf(out, n, "%.*s%s%s", (int)(path - base), base, *o ? o : "/", tail);
    return 0;
}

const char *http_header(const struct http_result *r, const char *name, char *out, size_t n) {
    size_t l = strlen(name);
    for (const char *p = r->headers; p && *p;) {
        size_t e = strcspn(p, "\n");
        if (!strncasecmp(p, name, l) && p[l] == ':') {
            p += l + 1;
            while (*p == ' ' || *p == '\t') p++;
            size_t k = strcspn(p, "\n");
            if (k >= n) k = n - 1;
            memcpy(out, p, k);
            out[k] = 0;
            return out;
        }
        p += e + (p[e] == '\n');
    }
    return NULL;
}

void http_free(struct http_result *r) {
    free(r->headers);
    free(r->body);
    r->headers = r->body = NULL;
    r->len = 0;
}

// ---- requests -----------------------------------------------------------------------------------
struct sink {
    struct buf b;
    int fd;
    long long got;
    mz_stream z;
    int gz, zinit, zdone, skip, failed;
    size_t max;
};

static int sink_out(struct sink *s, const void *p, size_t n) {
    if (s->fd >= 0) {
        while (n) {
            ssize_t w = write(s->fd, p, n);
            if (w < 0) {
                if (errno == EINTR) continue;
                return -1;
            }
            p = (const char *)p + w;
            n -= w;
        }
        return 0;
    }
    if (s->max && s->b.n + n > s->max) return -2;
    add(&s->b, p, n);
    return 0;
}

static int sink_put(struct sink *s, const unsigned char *p, size_t n) {
    s->got += n;
    if (!s->gz) return sink_out(s, p, n);
    if (s->zdone) return 0;
    if (!s->zinit) {  // the gzip header may arrive in pieces, so it is collected first
        static const int need = 10;
        add(&s->b, p, n);
        if (s->b.n < (size_t)need) return 0;
        unsigned char *h = s->b.p;
        size_t k = 0, N = s->b.n;
        if (h[0] == 0x1f && h[1] == 0x8b) {
            k = 10;
            if (h[3] & 4) {
                if (N < k + 2) return 0;
                k += 2 + (h[k] | h[k + 1] << 8);
            }
            for (int f = 8; f <= 16; f *= 2)
                if (h[3] & f) {
                    while (k < N && h[k]) k++;
                    k++;
                }
            if (h[3] & 2) k += 2;
            if (k > N) return 0;
            mz_inflateInit2(&s->z, -15);
        } else mz_inflateInit2(&s->z, (h[0] & 15) == 8 && !((h[0] << 8 | h[1]) % 31) ? 15 : -15);
        s->zinit = 1;
        struct buf t = s->b;
        memset(&s->b, 0, sizeof(s->b));
        s->got -= t.n;
        int r = sink_put(s, t.p + k, t.n - k);
        s->got += k;
        free(t.p);
        return r;
    }
    unsigned char o[32768];
    s->z.next_in = p;
    s->z.avail_in = n;
    do {
        s->z.next_out = o;
        s->z.avail_out = sizeof(o);
        int e = mz_inflate(&s->z, MZ_SYNC_FLUSH);
        int r = sink_out(s, o, sizeof(o) - s->z.avail_out);
        if (r) return r;
        if (e == MZ_STREAM_END) {
            s->zdone = 1;
            break;
        }
        if (e != MZ_OK) return e == MZ_BUF_ERROR ? 0 : -3;
    } while (s->z.avail_in || !s->z.avail_out);
    return 0;
}

static int one_request(const struct http_opts *o, struct http_result *r, char *location, size_t ln) {
    int tls, reused;
    char host[256], port[8], line[8192];
    const char *path;
    if (split_url(r->url, &tls, host, port, &path)) {
        snprintf(r->error, sizeof(r->error), "this is not a web address");
        return -1;
    }
    r->secure = tls;

retry:;
    struct conn *c = conn_open(host, port, tls && o->trust ? 2 : tls, o, r, &reused);
    if (!c) return -1;
    const char *m = o->method ? o->method : "GET";
    size_t pl = strcspn(path, "#");
    struct buf q = { 0 };
    int std = !strcmp(port, tls ? "443" : "80");
    int n = snprintf(line, sizeof(line),
        "%s %s%.*s HTTP/1.1\r\nHost: %s%s%s\r\nUser-Agent: %s\r\nAccept-Encoding: gzip\r\nConnection: keep-alive\r\n",
        m, *path == '/' ? "" : "/", (int)(pl < 6000 ? pl : 6000), path, host, std ? "" : ":", std ? "" : port,
        o->agent ? o->agent : "Mozilla/5.0 (X11; Linux x86_64)");
    add(&q, line, n);
    if (!o->headers || !strcasestr(o->headers, "accept:")) add(&q, "Accept: */*\r\n", 13);
    if (o->headers) add(&q, o->headers, strlen(o->headers));
    if (o->body) {
        n = snprintf(line, sizeof(line), "Content-Length: %zu\r\n", o->body_len);
        add(&q, line, n);
    }
    if (o->resume > 0) {
        n = snprintf(line, sizeof(line), "Range: bytes=%lld-\r\n", o->resume);
        add(&q, line, n);
    }
    add(&q, "\r\n", 2);
    if (o->body) add(&q, o->body, o->body_len);
    int bad = conn_write(c, (char *)q.p, q.n) || conn_flush(c);
    free(q.p);
    // an idle connection may have been closed meanwhile
    do {
        if (bad || conn_line(c, line, sizeof(line)) < 0) {
            conn_close(c);
            if (reused) goto retry;
            snprintf(r->error, sizeof(r->error),
                errno == ETIMEDOUT ? "the server does not answer" : "the server closed the connection");
            return -1;
        }
        if (sscanf(line, "HTTP/%*d.%*d %d", &r->status) != 1) {
            conn_close(c);
            snprintf(r->error, sizeof(r->error), "the answer is not HTTP");
            return -1;
        }
        int old = !strncmp(line, "HTTP/1.0", 8);
        struct buf h = { 0 };
        int k;
        while ((k = conn_line(c, line, sizeof(line))) > 0) {
            add(&h, line, k);
            add(&h, "\n", 1);
            if (h.n > 1 << 20) break;
        }
        add(&h, "", 1);
        free(r->headers);
        r->headers = (char *)h.p;
        if (k < 0) {
            conn_close(c);
            snprintf(r->error, sizeof(r->error), "the answer is incomplete");
            return -1;
        }
        if (old) add(&h, "", 0);
    } while (r->status >= 100 && r->status < 200);
    char v[4096];
    long long len = -1;
    int chunked = 0, keep = 1, gz = 0;
    if (http_header(r, "content-length", v, sizeof(v))) len = atoll(v);
    if (http_header(r, "transfer-encoding", v, sizeof(v)) && strcasestr(v, "chunked")) {
        chunked = 1;
        len = -1;
    }
    if (http_header(r, "connection", v, sizeof(v)) && strcasestr(v, "close")) keep = 0;
    if (http_header(r, "content-encoding", v, sizeof(v)) && (strcasestr(v, "gzip") || strcasestr(v, "deflate"))) gz = 1;
    *r->type = *r->charset = 0;
    if (http_header(r, "content-type", v, sizeof(v))) {
        snprintf(r->type, sizeof(r->type), "%.*s", (int)strcspn(v, "; "), v);
        char *cs = strcasestr(v, "charset=");
        if (cs) {
            cs += 8;
            if (*cs == '"') cs++;
            snprintf(r->charset, sizeof(r->charset), "%.*s", (int)strcspn(cs, "\"; "), cs);
        }
    }
    *location = 0;
    if (r->status >= 300 && r->status < 400 && r->status != 304) http_header(r, "location", location, ln);
    r->total = len;
    if (tls) {
        br_ssl_session_parameters sp;
        br_ssl_engine_get_session_parameters(&c->sc.eng, &sp);
        int q = sp.cipher_suite;
        snprintf(r->tls, sizeof(r->tls), "TLS 1.2, %s",
            (q >= 0xCCA8 && q <= 0xCCAA)                                                ? "ChaCha20-Poly1305"
                : q == 0x9C || q == 0xC02B || q == 0xC02F || q == 0xC0AC || q == 0xC0AE ? "AES-128"
                : q == 0x9D || q == 0xC02C || q == 0xC030 || q == 0xC0AD || q == 0xC0AF ? "AES-256"
                                                                                        : "AES");
    }
    const char *save = o->save;
    struct sink s = { .fd = -1, .gz = gz, .max = o->max_size ? o->max_size : 64u << 20 };
    int none = !strcmp(m, "HEAD") || r->status == 204 || r->status == 304, res = 0, whole = 0;
    if (*location) s.max = 1 << 20;
    else if (!save && o->choose && !none) save = o->choose(o->arg, r);
    if (!*location && save && !none && r->status < 300) {
        s.fd =
            open(save, O_WRONLY | O_CREAT | O_CLOEXEC | (o->resume > 0 && r->status == 206 ? O_APPEND : O_TRUNC), 0644);
        if (s.fd < 0) {
            snprintf(r->error, sizeof(r->error), "%.100s: %s", save, strerror(errno));
            conn_close(c);
            return -1;
        }
    }
    if (none || len == 0) whole = 1;
    else
        for (;;) {
            long long want = len >= 0 ? len - s.got : -1;
            if (len >= 0 && !want) {
                whole = 1;
                break;
            }
            if (chunked) {
                if (conn_line(c, line, sizeof(line)) < 0) break;
                want = strtoll(line, NULL, 16);
                if (want <= 0) {
                    while (conn_line(c, line, sizeof(line)) > 0);
                    whole = want == 0;
                    break;
                }
            }
            long long left = want;
            while (left && conn_fill(c)) {
                size_t k = c->in_n - c->ip;
                if (left > 0 && (long long)k > left) k = left;
                res = sink_put(&s, c->in + c->ip, k);
                c->ip += k;
                if (left > 0) left -= k;
                if (!res && o->progress && !*location && o->progress(o->arg, s.got, len)) res = -4;
                if (res) break;
            }
            if (res) break;
            if (left > 0) break;
            if (left < 0) {
                whole = 1;
                keep = 0;
                break;
            }
            if (chunked && conn_line(c, line, sizeof(line)) < 0) break;
        }
    if (s.zinit) mz_inflateEnd(&s.z);
    if (s.fd >= 0 && close(s.fd) && !res) res = -1;
    if (whole && keep && !res) conn_keep(c);
    else conn_close(c);
    if (res || !whole) {
        snprintf(r->error, sizeof(r->error), "%s",
            res == -1       ? strerror(errno)
                : res == -2 ? "the answer is too large"
                : res == -3 ? "the compressed answer is damaged"
                : res == -4 ? "stopped"
                            : "the connection broke before everything arrived");
        if (res == -4 || res == -1 || save) {
            free(s.b.p);
            return -1;
        }
    }
    if (save && !none && r->status < 300 && !*location) {
        r->len = s.got;
        free(s.b.p);
    } else {
        add(&s.b, "", 1);
        r->body = (char *)s.b.p;
        r->len = s.b.n - 1;
    }
    return 0;
}

int http_get(const char *url, const struct http_opts *o0, struct http_result *r) {
    static const struct http_opts def;
    struct http_opts o = o0 ? *o0 : def;
    memset(r, 0, sizeof(*r));
    snprintf(r->url, sizeof(r->url), "%s%s", strstr(url, "://") ? "" : "http://", url);
    int max = o.redirects ? o.redirects : 10;
    char loc[2048], next[2048];
    for (int i = 0;; i++) {
        http_free(r);
        if (one_request(&o, r, loc, sizeof(loc))) return -1;
        if (!*loc || o.redirects < 0) return 0;
        if (i >= max) {
            snprintf(r->error, sizeof(r->error), "too many redirects");
            return -1;
        }
        int was = r->secure;
        url_join(r->url, loc, next, sizeof(next));
        if (was && !strncasecmp(next, "http://", 7) && !o.insecure) {
            snprintf(r->error, sizeof(r->error), "the site redirects from a secure to an insecure address");
            return -1;
        }
        snprintf(r->url, sizeof(r->url), "%s", next);
        if (r->status != 307 && r->status != 308 && o.body) {
            o.body = NULL;
            o.body_len = 0;
            o.method = NULL;
        }
    }
}
