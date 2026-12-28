// SPDX-License-Identifier: GPL-3.0-or-later
// Sound output, songs and their tags, AVI files, MPEG-1 films.
#include "media.h"
#include "filmio.h"
#include <sys/ioctl.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#define DR_MP3_FLOAT_OUTPUT
#define DR_MP3_IMPLEMENTATION
#include "../../third_party/dr_libs/dr_mp3.h"
#define DR_FLAC_NO_OGG
#define DR_FLAC_IMPLEMENTATION
#include "../../third_party/dr_libs/dr_flac.h"
#define DR_WAV_IMPLEMENTATION
#include "../../third_party/dr_libs/dr_wav.h"
#define PLM_MALLOC(n)     calloc(1, (n) + 8192)  // pictures of damaged films point up to one row behind the last one
#define PLM_REALLOC(p, n) realloc(p, n)
#define PLM_FREE(p)       free(p)
#define PL_MPEG_IMPLEMENTATION
#include "../../third_party/pl_mpeg/pl_mpeg.h"
#pragma GCC diagnostic pop

// the usual Huffman tables of JPEG
static const u8 DHT[] = { 255, 196, 0, 31, 0, 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8,
    9, 10, 11, 255, 196, 0, 181, 16, 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 125, 1, 2, 3, 0, 4, 17, 5, 18, 33, 49,
    65, 6, 19, 81, 97, 7, 34, 113, 20, 50, 129, 145, 161, 8, 35, 66, 177, 193, 21, 82, 209, 240, 36, 51, 98, 114, 130,
    9, 10, 22, 23, 24, 25, 26, 37, 38, 39, 40, 41, 42, 52, 53, 54, 55, 56, 57, 58, 67, 68, 69, 70, 71, 72, 73, 74, 83,
    84, 85, 86, 87, 88, 89, 90, 99, 100, 101, 102, 103, 104, 105, 106, 115, 116, 117, 118, 119, 120, 121, 122, 131, 132,
    133, 134, 135, 136, 137, 138, 146, 147, 148, 149, 150, 151, 152, 153, 154, 162, 163, 164, 165, 166, 167, 168, 169,
    170, 178, 179, 180, 181, 182, 183, 184, 185, 186, 194, 195, 196, 197, 198, 199, 200, 201, 202, 210, 211, 212, 213,
    214, 215, 216, 217, 218, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234, 241, 242, 243, 244, 245, 246, 247, 248,
    249, 250, 255, 196, 0, 31, 1, 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11,
    255, 196, 0, 181, 17, 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 119, 0, 1, 2, 3, 17, 4, 5, 33, 49, 6, 18, 65, 81,
    7, 97, 113, 19, 34, 50, 129, 8, 20, 66, 145, 161, 177, 193, 9, 35, 51, 82, 240, 21, 98, 114, 209, 10, 22, 36, 52,
    225, 37, 241, 23, 24, 25, 26, 38, 39, 40, 41, 42, 53, 54, 55, 56, 57, 58, 67, 68, 69, 70, 71, 72, 73, 74, 83, 84,
    85, 86, 87, 88, 89, 90, 99, 100, 101, 102, 103, 104, 105, 106, 115, 116, 117, 118, 119, 120, 121, 122, 130, 131,
    132, 133, 134, 135, 136, 137, 138, 146, 147, 148, 149, 150, 151, 152, 153, 154, 162, 163, 164, 165, 166, 167, 168,
    169, 170, 178, 179, 180, 181, 182, 183, 184, 185, 186, 194, 195, 196, 197, 198, 199, 200, 201, 202, 210, 211, 212,
    213, 214, 215, 216, 217, 218, 226, 227, 228, 229, 230, 231, 232, 233, 234, 242, 243, 244, 245, 246, 247, 248, 249,
    250 };

// ---- output -------------------------------------------------------------------------------------
bool aout_open(struct aout *a) {
    const char *f = getenv("AURA_SOUND_FILE");
    *a = (struct aout){ .fd = f ? open(f, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644)
                                : open("/dev/audio", O_WRONLY | O_CLOEXEC),
        .file = f != NULL };
    return a->fd >= 0;
}

void aout_write(struct aout *a, const i16 *p, int n) {
    if (a->fd < 0) return;
    if (a->file) {
        if (!a->t0 || a->sent / (double)RATE < now_s() - a->t0) a->t0 = now_s() - a->sent / (double)RATE;
        double d;
        while ((d = aout_delay(a)) > 0.17) usleep(MIN(d - 0.16, 0.05) * 1e6);
    }
    size_t o = 0, all = (size_t)n * 4;
    while (o < all) {
        ssize_t w = write(a->fd, (const char *)p + o, all - o);
        if (w <= 0) {
            if (w < 0 && errno == EINTR) continue;
            break;
        }
        o += w;
    }
    a->sent += n;
}

double aout_delay(struct aout *a) {
    if (a->fd < 0) return 0;
    if (a->file) return a->t0 ? MAX(0, a->sent / (double)RATE - (now_s() - a->t0)) : 0;
    int d = ioctl(a->fd, VXAU_DELAY, 0);
    return MAX(d, 0) / (double)RATE + 0.03;
}

void aout_pause(struct aout *a, bool on) {
    if (a->fd >= 0 && !a->file) ioctl(a->fd, VXAU_PAUSE, on);
}

void aout_flush(struct aout *a) {
    if (a->fd >= 0 && !a->file) ioctl(a->fd, VXAU_FLUSH, 0);
}

void aout_volume(struct aout *a, float v) {
    if (a->fd >= 0 && !a->file) ioctl(a->fd, VXAU_VOLUME, (int)(v * v * 256 + 0.5f));
}

void aout_close(struct aout *a) {
    if (a->fd >= 0) close(a->fd);
    a->fd = -1;
}

void ear_listen(struct ear *e, bool keep) {
    i16 b[2048];
    int n;
    if (e->fd < 0) return;
    while ((n = read(e->fd, b, sizeof(b))) > 0)
        for (int i = 0; keep && i < n / 4; i++) {
            if (e->head - e->tail >= RATE) e->tail++;
            e->b[e->head++ % RATE] = (b[i * 2] + b[i * 2 + 1]) / 2;
        }
}

int ear_next(struct ear *e) { return e->head != e->tail ? e->b[e->tail++ % RATE] : 0; }

void ear_catch_up(struct ear *e) {
    if (e->head - e->tail > RATE * 6 / 10) e->tail = e->head - RATE / 5;
}

// ---- from any sampling rate to 48 kHz: windowed sinc --------------------------------------------
enum { TAPS = 32, PH = 128 };

// buf: stereo input that is still needed
struct resampler {
    double step, pos;
    float (*fir)[TAPS];
    float *buf;
    int n, cap;
    bool same;
};

static void rs_init(struct resampler *r, int rate) {
    *r = (struct resampler){ .step = rate / (double)RATE, .same = rate == RATE };
    if (r->same) return;
    r->fir = malloc((PH + 1) * sizeof(*r->fir));
    double cut = MIN(1.0, 1 / r->step) * 0.95;
    for (int p = 0; p <= PH; p++) {
        double sum = 0;
        for (int i = 0; i < TAPS; i++) {
            double x = i - (TAPS / 2 - 1) - p / (double)PH,
                   w = 0.42 + 0.5 * cos(2 * M_PI * x / TAPS) + 0.08 * cos(4 * M_PI * x / TAPS),
                   s = fabs(x) < 1e-9 ? cut : sin(M_PI * x * cut) / (M_PI * x);
            sum += r->fir[p][i] = s * w;
        }
        for (int i = 0; i < TAPS; i++) r->fir[p][i] /= sum;
    }
    r->pos = 0;
    r->n = TAPS / 2 - 1;
    r->cap = 8192;
    r->buf = calloc(r->cap, 8);
}

static void rs_free(struct resampler *r) {
    free(r->fir);
    free(r->buf);
    *r = (struct resampler){ 0 };
}

static void rs_reset(struct resampler *r) {
    if (r->same) return;
    r->pos = 0;
    r->n = TAPS / 2 - 1;
    memset(r->buf, 0, (size_t)r->n * 8);
}

static void rs_push(struct resampler *r, const float *in, int n) {
    if (r->n + n > r->cap) r->buf = realloc(r->buf, (size_t)(r->cap = (r->n + n) * 2) * 8);
    memcpy(r->buf + r->n * 2, in, (size_t)n * 8);
    r->n += n;
}

static int rs_pull(struct resampler *r, float *out, int max) {
    int k = 0;
    while (k < max && (int)r->pos + TAPS <= r->n) {
        int i = (int)r->pos;
        double f = (r->pos - i) * PH;
        int p = (int)f;
        float t = f - p, a = 0, b = 0;
        const float *x = r->buf + i * 2, *u = r->fir[p], *v = r->fir[p + 1];
        for (int j = 0; j < TAPS; j++) {
            float c = u[j] + (v[j] - u[j]) * t;
            a += x[j * 2] * c;
            b += x[j * 2 + 1] * c;
        }
        out[k * 2] = a;
        out[k * 2 + 1] = b;
        k++;
        r->pos += r->step;
    }
    int gone = MIN((int)r->pos, r->n);
    if (gone > 4096 || gone == r->n) {
        memmove(r->buf, r->buf + gone * 2, (size_t)(r->n - gone) * 8);
        r->n -= gone;
        r->pos -= gone;
    }
    return k;
}

static void to_stereo(float *d, const float *s, int n, int ch) {
    if (ch == 2) {
        memmove(d, s, (size_t)n * 8);
        return;
    }
    for (int i = n - 1; i >= 0; i--) {
        float l = s[i * ch], r = ch > 1 ? s[i * ch + 1] : l;
        if (ch >= 6) {
            float c = s[i * ch + 2] * 0.7f;
            l = (l + c + s[i * ch + 4] * 0.5f) * 0.55f;
            r = (r + c + s[i * ch + 5] * 0.5f) * 0.55f;
        }
        d[i * 2] = l;
        d[i * 2 + 1] = r;
    }
}

// ---- songs --------------------------------------------------------------------------------------
enum { K_MP3, K_FLAC, K_WAV, K_FILM };

// buf holds the file from pos - n on
struct mp3 {
    drmp3dec d;
    int fd;
    u8 buf[16384];
    int n, at;
    long pos, end;
    bool over;
};

// mark: where every 32nd frame of an MP3 begins; lead, total: MP3 encoders add silence in front and at the end and
// write down how much
struct track {
    int kind, rate, ch;
    double secs;
    struct mp3 *m;
    long *mark;
    int nmark;
    u64 marked, lead, total, at;
    drflac *f;
    drwav w;
    struct resampler rs;
    float tmp[1152 * 8 * 2];
    u64 skip;
    bool over;
    char info[80];
    struct fsound *fs;  // K_FILM: the program "film" unpacks it
};

// length of the frame that begins here, 0 when none does
static int mp3_frame(const u8 *h, int *rate, int *ch, int *samples, int *kbit) {
    static const u16 BR[2][16] = { { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 },
        { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 } };
    static const int SR[3] = { 44100, 48000, 32000 };
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return 0;
    int v = h[1] >> 3 & 3, layer = h[1] >> 1 & 3, b = h[2] >> 4, s = h[2] >> 2 & 3;
    if (v == 1 || layer != 1 || b == 0 || b == 15 || s == 3) return 0;
    bool low = v != 3;
    *rate = SR[s] >> (v == 3 ? 0 : v == 2 ? 1 : 2);
    *ch = h[3] >> 6 == 3 ? 1 : 2;
    *samples = low ? 576 : 1152;
    *kbit = BR[low][b];
    return *samples / 8 * *kbit * 1000 / *rate + (h[2] >> 1 & 1);
}

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static long id3_size(const u8 *b, size_t n) {
    return n >= 10 && !memcmp(b, "ID3", 3)
        ? 10 + ((long)(b[6] & 127) << 21 | (b[7] & 127) << 14 | (b[8] & 127) << 7 | (b[9] & 127)) + (b[5] & 16 ? 10 : 0)
        : 0;
}

// looks at every frame header once: then the length is right and jumping is quick
static bool mp3_open(struct track *t, const char *path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0) return false;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        close(fd);
        return false;
    }
    u8 *b = malloc(1 << 16);
    long pos = 0, end = st.st_size;
    ssize_t n = pread(fd, b, 1 << 16, 0);
    pos = id3_size(b, MAX(n, 0));
    u8 v1[3];
    if (end > 128 && pread(fd, v1, 3, end - 128) == 3 && !memcmp(v1, "TAG", 3)) end -= 128;
    int cap = 0, frames = 0, bad = 0, samples = 1152;
    long base = -1;
    n = 0;
    double kb = 0;
    int pad = 0;
    while (pos + 4 <= end) {
        if (base < 0 || pos < base || pos + 4 > base + n) {
            n = pread(fd, b, 1 << 16, base = pos);
            if (n < 4) break;
        }
        const u8 *h = b + (pos - base);
        int r, c, s, k, l = mp3_frame(h, &r, &c, &s, &k);
        // this one holds numbers, no sound
        if (l && !frames) {
            u8 h2[4];
            int r2, c2, s2, k2;
            if (pos + l + 4 <= end && (pread(fd, h2, 4, pos + l) != 4 || !mp3_frame(h2, &r2, &c2, &s2, &k2) || r2 != r))
                l = 0;
        }
        if (!l || (frames && r != t->rate)) {
            pos++;
            if (++bad > (frames ? 65536 : 1 << 18)) break;
            continue;
        }
        bad = 0;
        if (!frames) {
            t->rate = r;
            t->ch = c;
            samples = s;
            if (l > 40 && base + n > pos + 200) {
                int o = 4 + (s == 1152 ? c == 1 ? 17 : 32 : c == 1 ? 9 : 17);
                if (!memcmp(h + o, "Xing", 4) || !memcmp(h + o, "Info", 4)) {
                    u32 fl = be32(h + o + 4);
                    int q = o + 8 + (fl & 1 ? 4 : 0) + (fl & 2 ? 4 : 0) + (fl & 4 ? 100 : 0) + (fl & 8 ? 4 : 0);
                    if (q + 24 < l && (h[q] == 'L' || h[q] == 'G')) {
                        int d = h[q + 21] << 4 | h[q + 22] >> 4;
                        pad = (h[q + 22] & 15) << 8 | h[q + 23];
                        if (d < 3000 && pad < 3000) {
                            t->lead = d + 529;
                            pad = MAX(0, pad - 529);
                        } else pad = 0;
                    }
                    pos += l;
                    continue;
                }
            }
        }
        if (frames % 32 == 0) {
            if (t->nmark == cap) t->mark = realloc(t->mark, (cap = cap * 2 + 256) * sizeof(*t->mark));
            t->mark[t->nmark++] = pos;
        }
        frames++;
        kb += k;
        pos += l;
    }
    free(b);
    if (frames < 1) {
        close(fd);
        free(t->mark);
        t->mark = NULL;
        t->nmark = 0;
        return false;
    }
    struct mp3 *m = t->m = calloc(1, sizeof(*m));
    m->fd = fd;
    m->end = end;
    m->pos = t->mark[0];
    drmp3dec_init(&m->d);
    t->marked = 32 * samples;
    t->total = (u64)frames * samples;
    if (t->total > t->lead + pad + samples) t->total -= t->lead + pad;
    else t->lead = 0;
    t->skip = t->lead;
    t->secs = (double)t->total / t->rate;
    snprintf(t->info, sizeof(t->info), "MP3, %d kbit/s", (int)lround(kb / frames));
    return true;
}

static int mp3_read(struct track *t, float *out) {  // one frame; 0 at the end
    struct mp3 *m = t->m;
    for (int tries = 0; tries < 1000;) {
        if (m->n - m->at < 4096 && !m->over) {
            memmove(m->buf, m->buf + m->at, m->n - m->at);
            m->n -= m->at;
            m->at = 0;
            long want = MIN((long)sizeof(m->buf) - m->n, m->end - m->pos);
            ssize_t r = want > 0 ? pread(m->fd, m->buf + m->n, want, m->pos) : 0;
            if (r <= 0) m->over = true;
            else {
                m->n += r;
                m->pos += r;
            }
        }
        // right after a jump the first frames lack the data before them
        if (m->n - m->at < 4) return 0;
        drmp3dec_frame_info i;
        memset(&i, 0, sizeof(i));
        int n = drmp3dec_decode_frame(&m->d, m->buf + m->at, m->n - m->at, out, &i);
        if (!i.frame_bytes) return 0;
        m->at = MIN(m->at + i.frame_bytes, m->n);
        if (n > 0 && i.channels) {
            to_stereo(out, out, n, i.channels);
            return n;
        }
        if (t->skip) {
            memset(out, 0, t->marked / 32 * 8);
            return t->marked / 32;
        }
        tries++;
    }
    return 0;
}

static bool elsewhere(const u8 *h,
    const char *path) {  // only the program "film" knows these: MP4, Ogg, Matroska, Windows Media, plain AAC
    return !memcmp(h + 4, "ftyp", 4) || !memcmp(h, "OggS", 4) || !memcmp(h, "\x1A\x45\xDF\xA3", 4) ||
        !memcmp(h, "\x30\x26\xB2\x75", 4) || (h[0] == 0xFF && (h[1] & 0xF6) == 0xF0) || ext_in(path, "aac");
}

struct track *track_open(const char *path) {
    struct track *t = calloc(1, sizeof(*t));
    u8 h[12] = { 0 };
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0 || read(fd, h, 12) < 12) {
        if (fd >= 0) close(fd);
        free(t);
        return NULL;
    }
    close(fd);
    bool ok = false;
    if (elsewhere(h, path)) {
        struct film_info i;
        char err[200];
        t->kind = K_FILM, t->fs = fsound_open(path, &i, err, sizeof(err));
        if (!t->fs) return free(t), NULL;
        t->secs = i.secs, t->rate = i.rate, t->ch = 2;
        snprintf(t->info, sizeof(t->info), "%.79s",
            i.video ? strstr(i.what, "\xC2\xB7 ") ? strstr(i.what, "\xC2\xB7 ") + 3 : i.what : i.what);
        return t;
    }
    if (!memcmp(h, "RIFF", 4) || !memcmp(h, "RIFX", 4) || !memcmp(h, "RF64", 4) || !memcmp(h, "FORM", 4)) {
        t->kind = K_WAV;
        ok = drwav_init_file(&t->w, path, NULL);
        if (ok && (t->w.channels < 1 || t->w.channels > 8 || t->w.sampleRate < 1000 || t->w.sampleRate > 768000)) {
            drwav_uninit(&t->w);
            ok = false;
        }
        if (ok) {
            t->rate = t->w.sampleRate;
            t->ch = t->w.channels;
            t->secs = t->w.totalPCMFrameCount / (double)t->rate;
            snprintf(t->info, sizeof(t->info), "WAV, %d bit", t->w.bitsPerSample);
        }
    } else if (!memcmp(h, "fLaC", 4) || ext_in(path, "flac")) {
        t->kind = K_FLAC;
        t->f = drflac_open_file(path, NULL);
        if (t->f && (t->f->channels > 8 || t->f->sampleRate < 1000)) {
            drflac_close(t->f);
            t->f = NULL;
        }
        if ((ok = t->f)) {
            t->rate = t->f->sampleRate;
            t->ch = t->f->channels;
            t->secs = t->f->totalPCMFrameCount / (double)t->rate;
            snprintf(t->info, sizeof(t->info), "FLAC, %d bit", t->f->bitsPerSample);
        }
    } else {
        t->kind = K_MP3;
        ok = mp3_open(t, path);
    }
    if (!ok) {
        free(t);
        return NULL;
    }
    int l = strlen(t->info);
    snprintf(t->info + l, sizeof(t->info) - l, ", %g kHz%s", t->rate / 1000.0, t->ch == 1 ? ", mono" : "");
    rs_init(&t->rs, t->rate);
    return t;
}

static int raw_read(struct track *t) {  // into tmp, stereo, at the rate of the file
    int n = 0;
    while (1) {
        if (t->kind == K_MP3) n = mp3_read(t, t->tmp);
        else {
            int max = MIN(4096, LEN(t->tmp) / t->ch);
            n = t->kind == K_FLAC ? (int)drflac_read_pcm_frames_f32(t->f, max, t->tmp)
                                  : (int)drwav_read_pcm_frames_f32(&t->w, max, t->tmp);
            if (n > 0) to_stereo(t->tmp, t->tmp, n, t->ch);
        }
        if (n <= 0) return 0;
        if (t->skip >= (u64)n) {
            t->skip -= n;
            continue;
        }
        int s = t->skip;
        t->skip = 0;
        if (s) memmove(t->tmp, t->tmp + s * 2, (size_t)(n - s) * 8);
        n -= s;
        if (t->total) {
            n = MIN((u64)n, t->total - MIN(t->at, t->total));
            t->at += n;
        }
        return n;
    }
}

int track_read(struct track *t, float *out, int max) {
    int k = 0;
    while (t->fs && k < max) {
        i16 b[1024 * 2];
        int n = fsound_read(t->fs, b, MIN(max - k, 1024));
        for (int i = 0; i < n * 2; i++) out[k * 2 + i] = b[i] / 32768.f;
        if (!n) return k;
        k += n;
    }
    while (k < max) {
        if (t->rs.same) {
            if (!t->rs.cap) {
                t->rs.cap = LEN(t->tmp) / 2;
                t->rs.buf = malloc(sizeof(t->tmp));
                t->rs.n = 0;
                t->rs.pos = 0;
            }
            int have = t->rs.n - (int)t->rs.pos;
            if (have > 0) {
                int c = MIN(have, max - k);
                memcpy(out + k * 2, t->rs.buf + (int)t->rs.pos * 2, (size_t)c * 8);
                t->rs.pos += c;
                k += c;
                continue;
            }
            int n = t->over ? 0 : raw_read(t);
            if (!n) {
                t->over = true;
                break;
            }
            memcpy(t->rs.buf, t->tmp, (size_t)n * 8);
            t->rs.n = n;
            t->rs.pos = 0;
            continue;
        }
        int c = rs_pull(&t->rs, out + k * 2, max - k);
        if (c) {
            k += c;
            continue;
        }
        if (t->over) break;
        int n = raw_read(t);
        if (n) rs_push(&t->rs, t->tmp, n);
        else {
            static const float quiet[TAPS * 2];
            rs_push(&t->rs, quiet, TAPS / 2);
            t->over = true;
        }
    }
    return k;
}

void track_seek(struct track *t, double s) {
    s = clampf(s, 0, t->secs);
    if (t->fs) return fsound_seek(t->fs, s);
    u64 f = (u64)(s * t->rate);
    t->over = false;
    t->skip = 0;
    if (t->rs.same) {
        t->rs.n = 0;
        t->rs.pos = 0;
    } else rs_reset(&t->rs);
    if (t->kind == K_FLAC) drflac_seek_to_pcm_frame(t->f, f);
    else if (t->kind == K_WAV) drwav_seek_to_pcm_frame(&t->w, f);
    else {
        struct mp3 *m = t->m;
        t->at = f;
        f += t->lead;
        int k = MIN((int)(f / t->marked), t->nmark - 1);
        t->skip = f - k * t->marked;
        if (k > 0) {
            k--;
            t->skip += t->marked;
        }
        m->pos = t->mark[k];
        m->n = m->at = 0;
        m->over = false;
        drmp3dec_init(&m->d);
    }
}

double track_secs(const struct track *t) { return t->secs; }
const char *track_info(const struct track *t) { return t->info; }

void track_close(struct track *t) {
    if (!t) return;
    if (t->fs) fsound_close(t->fs);
    else if (t->kind == K_FLAC) drflac_close(t->f);
    else if (t->kind == K_WAV) drwav_uninit(&t->w);
    else {
        close(t->m->fd);
        free(t->m);
        free(t->mark);
    }
    rs_free(&t->rs);
    free(t);
}

// Overlapping pieces of 20 ms, each one taken from where it continues the last one best.
enum { SO = 960, SK = 480 };  // length of the crossfade, how far to search

void stretch_reset(struct stretch *s) {
    s->n = 0;
    s->pos = 0;
    s->started = false;
}

int stretch_run(struct stretch *s, const float *in, int n, double speed, float *out, int max) {
    if (s->n + n > s->cap) s->in = realloc(s->in, (size_t)(s->cap = (s->n + n) * 2) * 8);
    memcpy(s->in + s->n * 2, in, (size_t)n * 8);
    s->n += n;
    int k = 0;
    while (k + SO <= max && (int)s->pos + SO * 2 + SK <= s->n) {
        int at = (int)s->pos;
        if (s->started) {
            float best = -1e30f;
            int bo = 0;
            for (int o = 0; o < SK; o += 4) {
                const float *a = s->in + (at + o) * 2;
                float c = 0, e = 1e-6f;
                for (int i = 0; i < SO; i += 8) {
                    float v = a[i * 2] + a[i * 2 + 1], w = s->tail[i * 2] + s->tail[i * 2 + 1];
                    c += v * w;
                    e += v * v;
                }
                c /= sqrtf(e);
                if (c > best) {
                    best = c;
                    bo = o;
                }
            }
            at += bo;
        }
        for (int i = 0; i < SO; i++) {
            float w = i / (float)SO;
            for (int c = 0; c < 2; c++)
                out[(k + i) * 2 + c] =
                    s->started ? s->tail[i * 2 + c] * (1 - w) + s->in[(at + i) * 2 + c] * w : s->in[(at + i) * 2 + c];
        }
        memcpy(s->tail, s->in + (at + SO) * 2, sizeof(s->tail));
        s->started = true;
        k += SO;
        s->pos += SO * speed;
    }
    int gone = MIN((int)s->pos, s->n);
    if (gone > 0) {
        memmove(s->in, s->in + gone * 2, (size_t)(s->n - gone) * 8);
        s->n -= gone;
        s->pos -= gone;
    }
    return k;
}

// ---- what is written in a song about itself -----------------------------------------------------
// 0 Latin-1, 1 UTF-16 with a mark, 2 UTF-16 big endian, 3 UTF-8
static void utf8_from(char *d, size_t dn, const u8 *s, size_t n, int enc) {
    size_t o = 0;
    if (enc == 3) {
        while (o < n && o < dn - 1 && s[o]) {
            d[o] = s[o];
            o++;
        }
        while (o && (d[o - 1] & 0xC0) == 0x80 && o == dn - 1) o--;
        d[o] = 0;
        return;
    }
    bool be = enc == 2;
    size_t i = 0;
    if (enc == 1 && n >= 2) {
        if (s[0] == 0xFE && s[1] == 0xFF) {
            be = true;
            i = 2;
        } else if (s[0] == 0xFF && s[1] == 0xFE) i = 2;
    }
    while (i < n && o + 5 < dn) {
        u32 c;
        if (enc == 0) c = s[i++];
        else {
            if (i + 1 >= n) break;
            c = be ? s[i] << 8 | s[i + 1] : s[i] | s[i + 1] << 8;
            i += 2;
            if (c >= 0xD800 && c < 0xDC00 && i + 1 < n) {
                u32 l = be ? s[i] << 8 | s[i + 1] : s[i] | s[i + 1] << 8;
                if (l >= 0xDC00 && l < 0xE000) {
                    c = 0x10000 + ((c - 0xD800) << 10) + (l - 0xDC00);
                    i += 2;
                }
            }
        }
        if (!c) break;
        o += utf8_put(d + o, c);
    }
    d[o] = 0;
}

static void set_tag(struct tags *t, const char *k, const char *v) {
    if (!*v) return;
    if (!strcasecmp(k, "TITLE")) snprintf(t->title, sizeof(t->title), "%s", v);
    else if (!strcasecmp(k, "ARTIST")) snprintf(t->artist, sizeof(t->artist), "%s", v);
    else if (!strcasecmp(k, "ALBUM")) snprintf(t->album, sizeof(t->album), "%s", v);
    else if (!strcasecmp(k, "GENRE")) snprintf(t->genre, sizeof(t->genre), "%s", v);
    else if (!strcasecmp(k, "TRACKNUMBER")) t->track = atoi(v);
    else if (!strcasecmp(k, "DISCNUMBER")) t->disc = atoi(v);
    else if (!strcasecmp(k, "DATE")) t->year = atoi(v);
}

static const char *const GENRES[] = { "Blues", "Classic Rock", "Country", "Dance", "Disco", "Funk", "Grunge", "Hip-Hop",
    "Jazz", "Metal", "New Age", "Oldies", "Other", "Pop", "R&B", "Rap", "Reggae", "Rock", "Techno", "Industrial",
    "Alternative", "Ska", "Death Metal", "Pranks", "Soundtrack", "Euro-Techno", "Ambient", "Trip-Hop", "Vocal",
    "Jazz+Funk", "Fusion", "Trance", "Classical", "Instrumental", "Acid", "House" };
static u32 le32(const u8 *p) { return (u32)p[3] << 24 | p[2] << 16 | p[1] << 8 | p[0]; }

static void id3_read(const u8 *b, size_t n, struct tags *t, struct image **cover) {
    int ver = b[3];
    size_t end = MIN(n, (size_t)id3_size(b, n)), i = 10;
    if (ver < 2 || ver > 4) return;
    if (b[5] & 64 && ver > 2 && i + 4 < end) {
        u32 x = ver == 4 ? (b[10] & 127) << 21 | (b[11] & 127) << 14 | (b[12] & 127) << 7 | (b[13] & 127)
                         : be32(b + 10) + 4;
        i += x;
    }
    int hl = ver == 2 ? 6 : 10;
    char g[300];
    while (i + hl < end && b[i]) {
        const u8 *h = b + i;
        size_t l = ver == 2 ? h[3] << 16 | h[4] << 8 | h[5]
            : ver == 4      ? (h[4] & 127) << 21 | (h[5] & 127) << 14 | (h[6] & 127) << 7 | (h[7] & 127)
                            : be32(h + 4);
        i += hl;
        if (l > end - i) break;
        const u8 *d = b + i;
        i += l;
        if (l < 2) continue;
#define F(a, c) (!memcmp(h, ver == 2 ? c : a, ver == 2 ? 3 : 4))
        const char *k = F("TIT2", "TT2")           ? "TITLE"
            : F("TPE1", "TP1")                     ? "ARTIST"
            : F("TALB", "TAL")                     ? "ALBUM"
            : F("TRCK", "TRK")                     ? "TRACKNUMBER"
            : F("TPOS", "TPA")                     ? "DISCNUMBER"
            : F("TYER", "TYE") || F("TDRC", "xxx") ? "DATE"
            : F("TCON", "TCO")                     ? "GENRE"
                                                   : NULL;
        if (k) {
            utf8_from(g, 200, d + 1, l - 1, d[0]);
            if (!strcmp(k, "GENRE")) {
                int x = *g == '(' ? atoi(g + 1) : isdigit((u8)*g) ? atoi(g) : -1;
                if (x >= 0) snprintf(g, sizeof(g), "%s", x < LEN(GENRES) ? GENRES[x] : "");
            }
            set_tag(t, k, g);
        } else if (cover && !*cover && F("APIC", "PIC") && l > 16) {
            int e = d[0];
            size_t o = 1;
            if (ver == 2) o += 3;
            else {
                while (o < l && d[o]) o++;
                o++;
            }
            o++;
            if (e == 1 || e == 2) {
                while (o + 1 < l && (d[o] || d[o + 1])) o += 2;
                o += 2;
            } else {
                while (o < l && d[o]) o++;
                o++;
            }
            if (o < l) *cover = image_decode_fit(d + o, l - o, 800, 800);
        }
#undef F
    }
}

// from the first frame: the count that the encoder wrote, or size and bit rate
static double mp3_guess(const char *path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    u8 b[8192];
    struct stat st;
    fstat(fd, &st);
    ssize_t n = pread(fd, b, sizeof(b), 0);
    long pos = id3_size(b, MAX(n, 0));
    n = pread(fd, b, sizeof(b), pos);
    close(fd);
    for (int i = 0; i + 200 < n; i++) {
        int r, c, s, k, l = mp3_frame(b + i, &r, &c, &s, &k), r2, c2, s2, k2;
        if (!l || (i + l + 4 < n && !mp3_frame(b + i + l, &r2, &c2, &s2, &k2))) continue;
        const u8 *x = b + i + 4 + (s == 1152 ? c == 1 ? 17 : 32 : c == 1 ? 9 : 17);
        if ((!memcmp(x, "Xing", 4) || !memcmp(x, "Info", 4)) && x[7] & 1) return (double)be32(x + 8) * s / r;
        return (st.st_size - pos - i) * 8.0 / (k * 1000.0);
    }
    return 0;
}

bool tags_read(const char *path, struct tags *t, struct image **cover) {
    memset(t, 0, sizeof(*t));
    if (cover) *cover = NULL;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    u8 h[128];
    ssize_t n = read(fd, h, sizeof(h));
    struct stat st;
    fstat(fd, &st);
    if (n < 12) {
        close(fd);
        return false;
    }
    if (elsewhere(h, path)) {
        struct film_info i;
        close(fd);
        if (!film_info(path, &i) || !i.audio) return false;
        snprintf(t->title, sizeof(t->title), "%s", i.title), snprintf(t->artist, sizeof(t->artist), "%s", i.artist),
            snprintf(t->album, sizeof(t->album), "%s", i.album);
        t->secs = i.secs;
        return true;
    }
    long id = id3_size(h, n);
    if (id) {
        size_t l = MIN(id, 24 << 20);
        l = MIN(l, (size_t)st.st_size);
        u8 *b = malloc(l);
        ssize_t r = b ? pread(fd, b, l, 0) : 0;
        if (r > 10) id3_read(b, r, t, cover);
        free(b);
    }
    if (!memcmp(h, "fLaC", 4)) {
        long p = 4;
        for (int guard = 0; guard < 200; guard++) {
            u8 q[4];
            if (pread(fd, q, 4, p) != 4) break;
            u32 l = be32(q) & 0xFFFFFF;
            int k = q[0] & 127;
            p += 4;
            if (l > 20 << 20 || p + l > st.st_size) break;
            if (k == 0 || k == 4 || (k == 6 && cover && !*cover)) {
                u8 *b = malloc(l + 1);
                if (b && pread(fd, b, l, p) == (ssize_t)l) {
                    b[l] = 0;
                    if (k == 0 && l >= 18) {
                        u32 rate = b[10] << 12 | b[11] << 4 | b[12] >> 4;
                        u64 total = (u64)(b[13] & 15) << 32 | be32(b + 14);
                        if (rate) t->secs = total / (double)rate;
                    } else if (k == 4 && l > 8) {
                        u64 i = 4 + (u64)le32(b);
                        if (i + 4 <= l) {
                            u32 c = le32(b + i);
                            i += 4;
                            while (c-- && i + 4 <= l) {
                                u32 m = le32(b + i);
                                i += 4;
                                if (m > l - i) break;
                                char s[512];
                                snprintf(s, sizeof(s), "%.*s", (int)MIN(m, 511u), (char *)b + i);
                                i += m;
                                char *e = strchr(s, '=');
                                if (e) {
                                    *e = 0;
                                    set_tag(t, s, e + 1);
                                }
                            }
                        }
                    } else if (k == 6 && l > 32) {
                        u64 i = 4;
                        i += 4 + (u64)be32(b + i);
                        if (i + 4 <= l) {
                            i += 4 + (u64)be32(b + i);
                            i += 16;
                            if (i + 4 <= l) {
                                u32 m = be32(b + i);
                                i += 4;
                                if (m <= l - i) *cover = image_decode_fit(b + i, m, 800, 800);
                            }
                        }
                    }
                }
                free(b);
            }
            p += l;
            if (q[0] & 128) break;
        }
    } else if (!memcmp(h, "RIFF", 4)) {
        drwav w;
        if (drwav_init_file(&w, path, NULL)) {
            if (w.sampleRate) t->secs = w.totalPCMFrameCount / (double)w.sampleRate;
            drwav_uninit(&w);
        }
    } else {
        t->secs = mp3_guess(path);
        if (st.st_size > 128 && pread(fd, h, 128, st.st_size - 128) == 128 && !memcmp(h, "TAG", 3)) {
            static const struct {
                const char *k;
                int at, n;
            } V[] = { { "TITLE", 3, 30 }, { "ARTIST", 33, 30 }, { "ALBUM", 63, 30 }, { "DATE", 93, 4 } };
            for (int i = 0; i < 4; i++) {
                char u[100];
                utf8_from(u, sizeof(u), h + V[i].at, V[i].n, 0);
                int l = strlen(u);
                while (l && u[l - 1] == ' ') u[--l] = 0;
                if ((i == 0 && !*t->title) || (i == 1 && !*t->artist) || (i == 2 && !*t->album) || (i == 3 && !t->year))
                    set_tag(t, V[i].k, u);
            }
            if (!h[125] && h[126] && !t->track) t->track = h[126];
            if (!*t->genre && h[127] < LEN(GENRES)) snprintf(t->genre, sizeof(t->genre), "%s", GENRES[h[127]]);
        }
    }
    close(fd);
    return true;
}

// ---- AVI, writing -------------------------------------------------------------------------------
// idx: 3 numbers for every chunk
struct avi {
    FILE *f;
    int w, h, fps;
    bool sound, bad;
    u32 *idx;
    int n, cap;
    u32 frames, samples, biggest, movi;
    u64 size;
};

static void p32(u8 *p, u32 v) {
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}

static void avi_head(struct avi *a) {
    u8 b[512] = { 0 };
    int o = 0;
    bool s = a->sound;
#define T4(t) (memcpy(b + o, t, 4), o += 4)
#define N4(v) (p32(b + o, v), o += 4)
    int strl = 4 + 8 + 56 + 8 + 40, strs = 4 + 8 + 56 + 8 + 16;
    T4("RIFF");
    N4((u32)MIN(a->size, 0xFFFFFFFFull) - 8);
    T4("AVI ");
    T4("LIST");
    N4(4 + 8 + 56 + 8 + strl + (s ? 8 + strs : 0));
    T4("hdrl");
    T4("avih");
    N4(56);
    N4(1000000 / a->fps);
    N4(a->biggest * a->fps + (s ? RATE * 2 : 0));
    N4(0);
    N4(0x910);
    N4(a->frames);
    N4(0);
    N4(1 + s);
    N4(a->biggest);
    N4(a->w);
    N4(a->h);
    o += 16;
    T4("LIST");
    N4(strl);
    T4("strl");
    T4("strh");
    N4(56);
    T4("vids");
    T4("MJPG");
    N4(0);
    N4(0);
    N4(0);
    N4(1);
    N4(a->fps);
    N4(0);
    N4(a->frames);
    N4(a->biggest);
    N4(~0u);
    N4(0);
    N4(0);
    N4(a->w | a->h << 16);
    T4("strf");
    N4(40);
    N4(40);
    N4(a->w);
    N4(a->h);
    N4(1 | 24 << 16);
    T4("MJPG");
    N4(a->w * a->h * 3);
    o += 16;
    if (s) {
        T4("LIST");
        N4(strs);
        T4("strl");
        T4("strh");
        N4(56);
        T4("auds");
        N4(0);
        N4(0);
        N4(0);
        N4(0);
        N4(2);
        N4(RATE * 2);
        N4(0);
        N4(a->samples);
        N4(RATE / 2);
        N4(~0u);
        N4(2);
        N4(0);
        N4(0);
        T4("strf");
        N4(16);
        N4(1 | 1 << 16);
        N4(RATE);
        N4(RATE * 2);
        N4(2 | 16 << 16);
    }
    T4("LIST");
    N4(a->movi);
    T4("movi");
    if (fwrite(b, 1, o, a->f) != (size_t)o) a->bad = true;
}

struct avi *avi_create(const char *path, int w, int h, int fps, bool sound) {
    FILE *f = fopen(path, "wbe");
    if (!f) return NULL;
    struct avi *a = calloc(1, sizeof(*a));
    a->f = f;
    a->w = w;
    a->h = h;
    a->fps = fps;
    a->sound = sound;
    avi_head(a);
    a->movi = 4;
    a->size = ftell(f);
    return a;
}

static int avi_chunk(struct avi *a, const char *id, const void *d, size_t n) {
    if (a->bad || a->size + n > 0xF0000000u) return -1;
    if (a->n + 1 > a->cap) a->idx = realloc(a->idx, (a->cap = a->cap * 2 + 1024) * 12);
    u32 *x = a->idx + a->n++ * 3;
    memcpy(x, id, 4);
    x[1] = a->movi;
    x[2] = n;
    u8 h[8];
    memcpy(h, id, 4);
    p32(h + 4, n);
    size_t pad = n & 1;
    if (fwrite(h, 1, 8, a->f) != 8 || (n && fwrite(d, 1, n, a->f) != n) || (pad && fputc(0, a->f) == EOF)) {
        a->bad = true;
        return -1;
    }
    a->movi += 8 + n + pad;
    a->size += 8 + n + pad;
    return 0;
}

int avi_picture(struct avi *a, const void *d, size_t n) {
    a->frames++;
    a->biggest = MAX(a->biggest, n);
    return avi_chunk(a, "00dc", d, n);
}

int avi_sound(struct avi *a, const i16 *d, int n) {
    a->samples += n;
    return avi_chunk(a, "01wb", d, (size_t)n * 2);
}

u64 avi_size(const struct avi *a) { return a->size; }

int avi_close(struct avi *a) {
    for (int i = 0; i < a->n; i++) {
        u32 *x = a->idx + i * 3;
        u8 e[16];
        memcpy(e, x, 4);
        p32(e + 4, 16);
        p32(e + 8, x[1]);
        p32(e + 12, x[2]);
        if (!i) {
            u8 h[8];
            memcpy(h, "idx1", 4);
            p32(h + 4, a->n * 16);
            if (fwrite(h, 1, 8, a->f) != 8) a->bad = true;
        }
        if (fwrite(e, 1, 16, a->f) != 16) a->bad = true;
    }
    a->size += a->n ? 8 + a->n * 16ull : 0;
    if (fseek(a->f, 0, SEEK_SET)) a->bad = true;
    avi_head(a);
    if (fclose(a->f)) a->bad = true;
    int r = a->bad ? -1 : 0;
    free(a->idx);
    free(a);
    return r;
}

// ---- films --------------------------------------------------------------------------------------
enum { V_JPEG, V_RAW, V_MPEG };

struct chunk {
    u64 at;
    u32 n;
};

struct movie_in {
    // AVI: tables of all chunks, the next one of both kinds; ab: bytes of sound before a chunk
    int fd, vk, bits, stride, ach, abits, afmt, arate, abytes;
    bool flip;
    struct chunk *v, *a;
    int nv, na, cv, ca, iv, ia;
    u32 aat;
    u64 *ab;
    plm_t *pv, *pa;
    plm_video_t *vd;
    plm_buffer_t *vb;
    struct resampler rs;
    int rs_rate;
    struct mp3 *mp3;
    float pcm[1152 * 8 * 2];
    int np, pp;
    double at_;
    bool aend;
    struct film *film;  // the program "film" unpacks it
    struct fsound *fs;
};

static bool has_tables(const u8 *d, size_t n) {
    for (size_t i = 2; i + 4 < n && d[i] == 0xFF && d[i + 1] != 0xDA; i += 2 + (d[i + 2] << 8 | d[i + 3]))
        if (d[i + 1] == 0xC4) return true;
    return false;
}

u8 *jpeg_whole(const u8 *d, size_t n, size_t *out) {
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return NULL;
    size_t k = has_tables(d, n) ? 0 : sizeof(DHT);
    u8 *b = malloc(n + k);
    if (!b) return NULL;
    memcpy(b, d, 2);
    memcpy(b + 2, DHT, k);
    memcpy(b + 2 + k, d + 2, n - 2);
    *out = n + k;
    return b;
}

struct image *jpeg_open(const u8 *d, size_t n) {
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return NULL;
    if (has_tables(d, n)) return image_decode(d, n);
    size_t k;
    u8 *b = jpeg_whole(d, n, &k);
    struct image *m = b ? image_decode(b, k) : NULL;
    free(b);
    return m;
}

static void add_chunk(struct chunk **c, int *n, int *cap, u64 at, u32 len) {
    if (*n == *cap) *c = realloc(*c, (*cap = *cap * 2 + 1024) * sizeof(**c));
    (*c)[(*n)++] = (struct chunk){ at, len };
}

static struct movie *avi_open(int fd, u64 size, char *err, int en) {
    struct movie *m = calloc(1, sizeof(*m));
    struct movie_in *in = m->in = calloc(1, sizeof(*in));
    in->fd = fd;
    u64 pos = 12;
    int streams = 0, vs = -1, as = -1, kind = 0;
    u8 h[12];
    char cc[5] = "";
    double scale = 1, rate = 25;
    u32 comp = 0;
    while (pos + 8 <= size && pread(fd, h, 12, pos) >= 8) {
        u32 l = le32(h + 4);
        if (!memcmp(h, "RIFF", 4) || !memcmp(h, "LIST", 4)) {
            if (!memcmp(h, "LIST", 4) && !memcmp(h + 8, "INFO", 4)) {
                pos += 8 + (u64)l + (l & 1);
                continue;
            }
            if (!memcmp(h + 8, "strl", 4)) {
                streams++;
                kind = 0;
            }
            pos += 12;
            continue;
        }
        if (!memcmp(h, "strh", 4)) {
            u8 b[56] = { 0 };
            pread(fd, b, MIN(l, 56u), pos + 8);
            kind = !memcmp(b, "vids", 4) ? 1 : !memcmp(b, "auds", 4) ? 2 : 0;
            if (kind == 1 && vs < 0) {
                vs = streams - 1;
                scale = le32(b + 20);
                rate = le32(b + 24);
                snprintf(cc, sizeof(cc), "%.4s", b + 4);
            } else if (kind == 2 && as < 0) as = streams - 1;
            else kind = 0;
        } else if (!memcmp(h, "strf", 4)) {
            u8 b[64] = { 0 };
            pread(fd, b, MIN(l, 64u), pos + 8);
            if (kind == 1) {
                m->w = (i32)le32(b + 4);
                i32 hh = (i32)le32(b + 8);
                in->flip = hh > 0;
                m->h = hh == INT_MIN ? 0 : abs(hh);
                in->bits = b[14] | b[15] << 8;
                comp = le32(b + 16);
                if (comp) {
                    memcpy(cc, b + 16, 4);
                    cc[4] = 0;
                }
            } else if (kind == 2) {
                in->afmt = b[0] | b[1] << 8;
                in->ach = b[2] | b[3] << 8;
                in->arate = le32(b + 4);
                in->abytes = le32(b + 8);
                in->abits = b[14] | b[15] << 8;
                if (in->afmt == 0xFFFE) in->afmt = b[24] | b[25] << 8;
            }
        } else if (isdigit(h[0]) && isdigit(h[1]) && memcmp(h + 2, "ix", 2)) {
            int s = (h[0] - '0') * 10 + h[1] - '0';
            if (pos + 8 + l > size) l = size - pos - 8;
            if (s == vs && (h[2] == 'd' || h[2] == 'D')) add_chunk(&in->v, &in->nv, &in->cv, pos + 8, l);
            else if (s == as && h[2] == 'w' && l) add_chunk(&in->a, &in->na, &in->ca, pos + 8, l);
            if (in->nv > 5000000 || in->na > 5000000) break;
        } else if (memcmp(h, "avih", 4) && memcmp(h, "idx1", 4) && memcmp(h, "JUNK", 4) && !isalnum(h[0]) && in->nv)
            break;
        pos += 8 + (u64)l + (l & 1);
    }
    m->fps = scale > 0 && rate > 0 ? rate / scale : 25;
    if (!(m->fps > 0.01 && m->fps < 1000)) m->fps = 25;
    if (vs < 0 || !in->nv || m->w < 1 || m->h < 1 || m->w > 16384 || m->h > 16384) {
        snprintf(err, en, "There are no pictures in this film, or it is damaged.");
        movie_close(m);
        return NULL;
    }
    if (!strcasecmp(cc, "MJPG") || !strcasecmp(cc, "JPEG") || !strcasecmp(cc, "AVRN") || !strcasecmp(cc, "DMB1") ||
        !strcasecmp(cc, "MJPA"))
        in->vk = V_JPEG;
    else if ((!comp || !strcasecmp(cc, "DIB ") || !strcasecmp(cc, "RGB ")) &&
        (in->bits == 24 || in->bits == 32 || in->bits == 16)) {
        in->vk = V_RAW;
        in->stride = (m->w * in->bits / 8 + 3) & ~3;
    } else if (!strcasecmp(cc, "MPG1") || !strcasecmp(cc, "PIM1") || !strcasecmp(cc, "MPEG")) in->vk = V_MPEG;
    else {
        snprintf(err, en, "The pictures are packed as “%.4s”, which this player does not know.", cc);
        movie_close(m);
        return NULL;
    }
    if (in->na && in->arate >= 1000 && in->arate <= 384000 && in->ach >= 1 && in->ach <= 8 &&
        ((in->afmt == 1 && (in->abits == 8 || in->abits == 16 || in->abits == 24)) ||
            (in->afmt == 3 && in->abits == 32) || in->afmt == 0x55)) {
        m->sound = true;
        in->ab = malloc((in->na + 1) * sizeof(u64));
        u64 s = 0;
        for (int i = 0; i < in->na; i++) {
            in->ab[i] = s;
            s += in->a[i].n;
        }
        in->ab[in->na] = s;
        if (in->afmt == 0x55) {
            in->mp3 = calloc(1, sizeof(*in->mp3));
            drmp3dec_init(&in->mp3->d);
        } else in->abytes = in->arate * in->ach * in->abits / 8;
        if (in->abytes < 1) in->abytes = 16000;
    }
    m->secs = in->nv / m->fps;
    snprintf(m->what, sizeof(m->what), "%s, %d × %d, %g pictures per second",
        in->vk == V_JPEG      ? "Motion JPEG"
            : in->vk == V_RAW ? "Plain pictures"
                              : "MPEG-1",
        m->w, m->h, round(m->fps * 100) / 100);
    return m;
}

static struct movie *far_open(const char *path, char *err, int en) {
    struct film_info i;
    struct film *f = film_open(path, &i, err, en);
    if (!f) return NULL;
    struct movie *m = calloc(1, sizeof(*m));
    struct movie_in *in = m->in = calloc(1, sizeof(*in));
    char e[200];
    in->fd = -1, in->film = f, m->far_ = true;
    m->w = i.w, m->h = i.h, m->fps = (double)i.num / i.den, m->secs = i.secs;
    snprintf(m->what, sizeof(m->what), "%s", i.what);
    if (i.audio) in->fs = fsound_open(path, NULL, e, sizeof(e)), m->sound = in->fs;
    return m;
}

struct movie *movie_open(const char *path, char *err, int en) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) {
        snprintf(err, en, "%s", strerror(errno));
        if (fd >= 0) close(fd);
        return NULL;
    }
    u8 h[12] = { 0 };
    pread(fd, h, 12, 0);
    if (!memcmp(h, "RIFF", 4) && !memcmp(h + 8, "AVI ", 4)) {
        struct movie *m = avi_open(fd, st.st_size, err, en);
        return m || !film_there() ? m : far_open(path, err, en);
    }
    close(fd);
    if (be32(h) != 0x1BA && be32(h) != 0x1B3) return far_open(path, err, en);
    struct movie *m = calloc(1, sizeof(*m));
    struct movie_in *in = m->in = calloc(1, sizeof(*in));
    in->fd = -1;
    in->vk = V_MPEG;
    if (be32(h) == 0x1B3) {
        in->vb = plm_buffer_create_with_filename(path);
        in->vd = in->vb ? plm_video_create_with_buffer(in->vb, 1) : NULL;
        if (!in->vd || !plm_video_has_header(in->vd)) {
            snprintf(err, en, "The film is damaged.");
            movie_close(m);
            return NULL;
        }
        m->w = plm_video_get_width(in->vd);
        m->h = plm_video_get_height(in->vd);
        m->fps = plm_video_get_framerate(in->vd);
        m->secs = 0;
    } else {
        in->pv = plm_create_with_filename(path);
        if (!in->pv || !plm_probe(in->pv, 5000 * 1024) || !plm_get_num_video_streams(in->pv) ||
            plm_get_width(in->pv) < 1) {
            snprintf(err, en, "There are no pictures in this film, or it is damaged.");
            movie_close(m);
            return NULL;
        }
        m->w = plm_get_width(in->pv);
        m->h = plm_get_height(in->pv);
        m->fps = plm_get_framerate(in->pv);
        m->secs = plm_get_duration(in->pv);
        plm_set_audio_enabled(in->pv, 0);
        plm_set_loop(in->pv, 0);
        if (plm_get_num_audio_streams(in->pv) > 0) {
            in->pa = plm_create_with_filename(path);
            if (in->pa && plm_probe(in->pa, 5000 * 1024) && plm_get_samplerate(in->pa) > 0) {
                m->sound = true;
                in->arate = plm_get_samplerate(in->pa);
                plm_set_loop(in->pa, 0);
            }
        }
    }
    if (!(m->fps > 1 && m->fps < 200)) m->fps = 25;
    if (!(m->secs >= 0)) m->secs = 0;
    snprintf(
        m->what, sizeof(m->what), "MPEG-1, %d × %d, %g pictures per second", m->w, m->h, round(m->fps * 100) / 100);
    return m;
}

static void mpeg_more(plm_buffer_t *b, void *arg) {
    struct movie_in *in = arg;
    if (in->iv >= in->nv) {
        plm_buffer_signal_end(b);
        return;
    }
    struct chunk c = in->v[in->iv++];
    u8 *d = c.n < 64 << 20 ? malloc(c.n + 1) : NULL;
    if (d && pread(in->fd, d, c.n, c.at) == (ssize_t)c.n) plm_buffer_write(b, d, c.n);
    free(d);
}

static struct image *from_plm(plm_frame_t *f) {
    struct image *m = image_new(f->width, f->height);
    if (m) {
        memset(m->px, 255, (size_t)m->w * m->h * 4);
        plm_frame_to_bgra(f, (u8 *)m->px, m->w * 4);
        for (size_t i = 0, n = (size_t)m->w * m->h; i < n; i++) m->px[i] |= 0xFF000000;
    }
    return m;
}

bool movie_next(struct movie *m, struct packet *p) {
    struct movie_in *in = m->in;
    *p = (struct packet){ .len = 1 / m->fps };
    if (in->film)
        return film_next(in->film, m->most_w ? m->most_w : m->w, m->most_h ? m->most_h : m->h, &p->im, &p->at, &p->len);
    if (in->pv) {
        plm_frame_t *f = plm_decode_video(in->pv);
        if (!f) return false;
        p->at = f->time;
        p->im = from_plm(f);
        return p->im;
    }
    if (in->vk == V_MPEG) {
        if (!in->vd) {
            in->vb = plm_buffer_create_with_capacity(1 << 17);
            plm_buffer_set_load_callback(in->vb, mpeg_more, in);
            in->vd = plm_video_create_with_buffer(in->vb, 1);
        }
        plm_frame_t *f = plm_video_decode(in->vd);
        if (!f) return false;
        p->at = f->time;
        p->im = from_plm(f);
        return p->im;
    }
    if (in->iv >= in->nv) return false;
    struct chunk c = in->v[in->iv];
    p->at = in->iv / m->fps;
    in->iv++;
    if (c.n < 8 || c.n > 256 << 20) {
        p->same = true;
        return true;
    }
    p->d = malloc(c.n);
    ssize_t r = p->d ? pread(in->fd, p->d, c.n, c.at) : 0;
    if (r < 8) {
        free(p->d);
        p->d = NULL;
        p->same = true;
    }
    p->n = MAX(r, 0);
    return true;
}

struct image *packet_open(struct movie *m, struct packet *p) {
    if (p->im || p->same || !p->d) return p->im;
    struct movie_in *in = m->in;
    if (in->vk == V_JPEG) p->im = jpeg_open(p->d, p->n);
    else if (in->vk == V_RAW && p->n >= (size_t)in->stride * m->h && (p->im = image_new(m->w, m->h)))
        for (int y = 0; y < m->h; y++) {
            const u8 *s = p->d + (size_t)in->stride * (in->flip ? m->h - 1 - y : y);
            u32 *d = p->im->px + (size_t)y * m->w;
            for (int x = 0; x < m->w; x++)
                if (in->bits == 16) {
                    u32 v = s[x * 2] | s[x * 2 + 1] << 8;
                    d[x] = 0xFF000000 | (v >> 10 & 31) * 255 / 31 << 16 | (v >> 5 & 31) * 255 / 31 << 8 |
                        (v & 31) * 255 / 31;
                } else {
                    const u8 *q = s + x * (in->bits / 8);
                    d[x] = 0xFF000000 | q[2] << 16 | q[1] << 8 | q[0];
                }
        }
    free(p->d);
    p->d = NULL;
    if (!p->im) p->same = true;
    return p->im;
}

static int sound_part(struct movie *m) {  // the next piece at the rate of the film into pcm, stereo; 0 at the end
    struct movie_in *in = m->in;
    if (in->pa) {
        plm_samples_t *s = plm_decode_audio(in->pa);
        if (!s) return 0;
        if (in->at_ < 0) in->at_ = s->time;
        memcpy(in->pcm, s->interleaved, s->count * 8);
        return s->count;
    }
    if (in->afmt == 0x55) {
        struct mp3 *q = in->mp3;
        for (int tries = 0; tries < 2000; tries++) {
            while (q->n - q->at < 4096 && in->ia < in->na) {
                memmove(q->buf, q->buf + q->at, q->n - q->at);
                q->n -= q->at;
                q->at = 0;
                struct chunk c = in->a[in->ia];
                u32 l = MIN(c.n - in->aat, (u32)sizeof(q->buf) - q->n);
                ssize_t r = l ? pread(in->fd, q->buf + q->n, l, c.at + in->aat) : 0;
                if (r > 0) {
                    q->n += r;
                    in->aat += r;
                }
                if (r <= 0 || in->aat >= c.n) {
                    in->ia++;
                    in->aat = 0;
                }
            }
            if (q->n - q->at < 4) return 0;
            drmp3dec_frame_info i;
            memset(&i, 0, sizeof(i));
            int n = drmp3dec_decode_frame(&q->d, q->buf + q->at, q->n - q->at, in->pcm, &i);
            if (!i.frame_bytes) {
                if (in->ia >= in->na) return 0;
                q->at = q->n;
                continue;
            }
            q->at = MIN(q->at + i.frame_bytes, q->n);
            if (n > 0 && i.channels) {
                if (i.sample_rate > 1000) in->arate = i.sample_rate;
                to_stereo(in->pcm, in->pcm, n, i.channels);
                return n;
            }
        }
        return 0;
    }
    int fs = in->ach * in->abits / 8;
    for (; in->ia < in->na; in->ia++, in->aat = 0) {
        struct chunk c = in->a[in->ia];
        u32 l = MIN((c.n - in->aat) / fs, 1024u) * fs;
        if (!l) continue;
        u8 b[1024 * 32];
        ssize_t r = pread(in->fd, b, l, c.at + in->aat);
        if (r < fs) continue;
        int n = r / fs;
        in->aat += n * fs;
        for (int i = 0; i < n * in->ach; i++) {
            const u8 *s = b + i * in->abits / 8;
            float f;
            in->pcm[i] = in->afmt == 3 ? (memcpy(&f, s, 4), isfinite(f) ? clampf(f, -4, 4) : 0)
                : in->abits == 8       ? (s[0] - 128) / 128.0f
                : in->abits == 16      ? (i16)(s[0] | s[1] << 8) / 32768.0f
                                       : (i32)((u32)s[0] << 8 | (u32)s[1] << 16 | (u32)s[2] << 24) / 2147483648.0f;
        }
        to_stereo(in->pcm, in->pcm, n, in->ach);
        return n;
    }
    return 0;
}

int movie_sound(struct movie *m, float *out, int max, double *at) {
    struct movie_in *in = m->in;
    if (!m->sound) return 0;
    int k = 0;
    if (in->fs) {
        i16 b[1024 * 2];
        *at = in->at_;
        k = fsound_read(in->fs, b, MIN(max, 1024));
        for (int i = 0; i < k * 2; i++) out[i] = b[i] / 32768.f;
        in->at_ += k / (double)RATE;
        return k;
    }
    while (k < max) {
        if (in->rs_rate != in->arate) {
            rs_free(&in->rs);
            rs_init(&in->rs, in->rs_rate = in->arate);
        }
        int c;
        if (in->rs.same) {
            c = MIN(in->np - in->pp, max - k);
            if (c > 0) {
                memcpy(out + k * 2, in->pcm + in->pp * 2, (size_t)c * 8);
                in->pp += c;
            }
        } else c = rs_pull(&in->rs, out + k * 2, max - k);
        if (c > 0) {
            k += c;
            continue;
        }
        if (in->aend) break;
        int n = sound_part(m);
        if (!n) {
            in->aend = true;
            continue;
        }
        if (in->rs_rate != in->arate) {
            rs_free(&in->rs);
            rs_init(&in->rs, in->rs_rate = in->arate);
        }
        if (in->rs.same) {
            in->np = n;
            in->pp = 0;
        } else rs_push(&in->rs, in->pcm, n);
    }
    *at = MAX(in->at_, 0);
    in->at_ = MAX(in->at_, 0) + k / (double)RATE;
    return k;
}

void movie_seek(struct movie *m, double t, bool sound) {
    struct movie_in *in = m->in;
    t = MAX(t, 0);
    if (in->film) {
        if (!sound) film_seek(in->film, t, false);
        else if (in->fs) fsound_seek(in->fs, t), in->at_ = t;
        return;
    }
    if (sound) {
        if (!m->sound) return;
        in->aend = false;
        in->np = in->pp = 0;
        if (!in->rs.same && in->rs.buf) rs_reset(&in->rs);
        if (in->pa) {
            if (t < 0.01) plm_rewind(in->pa);
            else plm_seek(in->pa, t, 0);
            in->at_ = -1;
            return;
        }
        u64 b = (u64)(t * in->abytes);
        int lo = 0, hi = in->na;
        while (lo < hi) {
            int mid = (lo + hi) / 2;
            if (in->ab[mid + 1] <= b) lo = mid + 1;
            else hi = mid;
        }
        in->ia = lo;
        in->aat = 0;
        if (lo < in->na) {
            u32 o = b - in->ab[lo];
            if (in->afmt != 0x55) {
                int fs = in->ach * in->abits / 8;
                o -= o % fs;
            }
            in->aat = MIN(o, in->a[lo].n);
        }
        if (in->mp3) {
            in->mp3->n = in->mp3->at = 0;
            drmp3dec_init(&in->mp3->d);
        }
        in->at_ = lo < in->na ? (in->ab[lo] + in->aat) / (double)in->abytes : t;
        return;
    }
    if (in->pv) {
        if (t < 0.01) plm_rewind(in->pv);
        else plm_seek(in->pv, t, 1);
    } else if (in->vd && !in->nv) plm_video_rewind(in->vd);
    else if (in->vk == V_MPEG) {
        if (in->vd) {
            plm_video_destroy(in->vd);
            in->vd = NULL;
        }
        in->iv = 0;
    } else {
        in->iv = CLAMP((int)(t * m->fps + 0.001), 0, in->nv);
        while (in->iv > 0 && in->iv < in->nv && in->v[in->iv].n < 8) in->iv--;
    }
}

void movie_close(struct movie *m) {
    if (!m) return;
    struct movie_in *in = m->in;
    film_close(in->film), fsound_close(in->fs);
    if (in->pv) plm_destroy(in->pv);
    if (in->pa) plm_destroy(in->pa);
    if (in->vd) plm_video_destroy(in->vd);
    if (in->fd >= 0) close(in->fd);
    free(in->v);
    free(in->a);
    free(in->ab);
    free(in->mp3);
    rs_free(&in->rs);
    free(in);
    free(m);
}
