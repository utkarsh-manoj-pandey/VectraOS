// SPDX-License-Identifier: GPL-3.0-or-later
// film: reads and writes films with FFmpeg and x264, for Vectra Video Studio and the players. It is a program of its
// own, so that the desktop does not carry these large libraries around, and so that a broken film can only stop this
// program. See film.h for what it is told and what it answers.
#define _GNU_SOURCE
#include "film.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>

typedef uint8_t u8;
typedef uint32_t u32;
#define MIN_(a, b)    ((a) < (b) ? (a) : (b))
#define MAX_(a, b)    ((a) > (b) ? (a) : (b))
#define CLIP(v, a, b) MIN_(MAX_(v, a), b)
enum { RATE = 48000 };

// ---- talking
// ------------------------------------------------------------------------------------------------------------------
static bool get(void *b, size_t n) {
    for (size_t i = 0; i < n;) {
        ssize_t k = read(0, (u8 *)b + i, n - i);
        if (k == 0 || (k < 0 && errno != EINTR)) return false;
        if (k > 0) i += k;
    }
    return true;
}

static void say(const void *b, size_t n) {
    for (size_t i = 0; i < n;) {
        ssize_t k = write(1, (const u8 *)b + i, n - i);
        if (k < 0 && errno != EINTR) exit(1);
        if (k > 0) i += k;
    }
}

static u8 *mem;
static size_t memn;
static int memfd;

static bool grow(size_t n) {
    if (mem) munmap(mem, memn);
    mem = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, memfd, 0);
    if (mem == MAP_FAILED) mem = NULL;
    memn = mem ? n : 0;
    return mem;
}

static const char *why(int e) {
    static char t[160];
    switch (e) {
    case AVERROR_INVALIDDATA: return "The file is damaged, or it is no film.";
    case AVERROR_DECODER_NOT_FOUND: return "The way this film is packed is not supported.";
    case AVERROR_DEMUXER_NOT_FOUND: return "This kind of file is not supported.";
    case AVERROR_STREAM_NOT_FOUND: return "There is no picture and no sound in it.";
    case AVERROR(ENOMEM): return "There is not enough memory.";
    }
    av_strerror(e, t, sizeof(t));
    return t;
}

// ---- opening
// ---------------------------------------------------------------------------------------------------------------------
static AVFormatContext *F;
static AVCodecContext *C;
static AVStream *S;
static AVPacket *P;
static AVFrame *fr;
static int turn;  // quarters to the right
static bool eof, drained;
static double start_;

static double secs_of(int64_t pts) { return pts * av_q2d(S->time_base) - start_; }

static int file_read(void *a, u8 *b, int n) {
    ssize_t k;
    while ((k = read((int)(intptr_t)a, b, n)) < 0 && errno == EINTR) {}
    return k < 0 ? AVERROR(errno) : k ? k : AVERROR_EOF;
}

static int64_t file_seek(void *a, int64_t to, int how) {
    struct stat st;
    if (how & AVSEEK_SIZE) return fstat((int)(intptr_t)a, &st) ? AVERROR(errno) : st.st_size;
    off_t p = lseek((int)(intptr_t)a, to, how & 3);
    return p < 0 ? AVERROR(errno) : p;
}

static int open_file(const char *path, struct film_info *i) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return AVERROR(errno);
    // From here on this program may only compute, and read and write what is open already: whatever a film with bad
    // intentions does to it, it reaches nothing. (On other systems than VectraOS this call does nothing.)
    syscall(1003, "stdio");
    u8 *b = av_malloc(65536);
    F = avformat_alloc_context();
    if (!b || !F || !(F->pb = avio_alloc_context(b, 65536, 0, (void *)(intptr_t)fd, file_read, NULL, file_seek)))
        return AVERROR(ENOMEM);
    int e = avformat_open_input(&F, path, NULL, NULL);
    if (e < 0) return e;
    F->max_analyze_duration = 4 * AV_TIME_BASE, F->probesize = 6 << 20;
    if ((e = avformat_find_stream_info(F, NULL)) < 0) return e;
    start_ = F->start_time != AV_NOPTS_VALUE ? F->start_time / (double)AV_TIME_BASE : 0;
    int v = av_find_best_stream(F, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0),
        a = av_find_best_stream(F, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    i->magic = FILM_MAGIC, i->ok = 1;
    i->secs = F->duration > 0 ? F->duration / (double)AV_TIME_BASE : 0;
    char *w = i->what;
    int left = sizeof(i->what);
    if (v >= 0) {
        AVStream *s = F->streams[v];
        AVRational r = s->avg_frame_rate.num > 0 ? s->avg_frame_rate : s->r_frame_rate,
                   q = av_guess_sample_aspect_ratio(F, s, NULL);
        i->video = 1, i->w = s->codecpar->width, i->h = s->codecpar->height, i->num = r.num > 0 ? r.num : 25,
        i->den = r.den > 0 ? r.den : 1;
        if ((double)i->num / i->den > 1000) i->num = 25, i->den = 1;
        if (q.num > 0 && q.den > 0 && q.num != q.den && av_q2d(q) > .1 && av_q2d(q) < 10)
            i->w = lrint(i->w * av_q2d(q));
        const AVPacketSideData *m = av_packet_side_data_get(
            s->codecpar->coded_side_data, s->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
        if (m && m->size >= 36) {
            double d = -av_display_rotation_get((const int32_t *)m->data);
            if (!isnan(d)) turn = ((int)lrint(d / 90) % 4 + 4) % 4;
        }
        if (turn & 1) {
            int k = i->w;
            i->w = i->h, i->h = k;
        }
        i->still = (s->disposition & AV_DISPOSITION_ATTACHED_PIC) || (s->nb_frames == 1 && a < 0);
        if (s->disposition & AV_DISPOSITION_ATTACHED_PIC) i->video = 0;
        const AVCodecDescriptor *d = avcodec_descriptor_get(s->codecpar->codec_id);
        int k = snprintf(w, left, "%s, %d × %d, %.4g fps", d ? d->long_name ? d->long_name : d->name : "?", i->w, i->h,
            (double)i->num / i->den);
        w += MIN_(k, left - 1), left -= MIN_(k, left - 1);
    }
    if (a >= 0) {
        AVCodecParameters *c = F->streams[a]->codecpar;
        const AVCodecDescriptor *d = avcodec_descriptor_get(c->codec_id);
        i->audio = 1, i->rate = c->sample_rate, i->channels = c->ch_layout.nb_channels;
        snprintf(w, left, "%s%s, %.4g kHz", i->video ? " · " : "", d ? d->name : "?", c->sample_rate / 1000.);
    }
    if (v < 0 && a < 0) return AVERROR_STREAM_NOT_FOUND;
    const struct {
        const char *name;
        char *to;
    } T[] = { { "title", i->title }, { "artist", i->artist }, { "album", i->album } };
    for (int k = 0; k < 3; k++) {
        const AVDictionaryEntry *t = av_dict_get(F->metadata, T[k].name, NULL, 0);
        if (!t && a >= 0) t = av_dict_get(F->streams[a]->metadata, T[k].name, NULL, 0);
        if (t) snprintf(T[k].to, 160, "%s", t->value);
    }
    return 0;
}

static int open_stream(int kind) {
    const AVCodec *c = NULL;
    int k = av_find_best_stream(F, kind, -1, -1, &c, 0);
    if (k < 0) return k;
    S = F->streams[k];
    for (unsigned i = 0; i < F->nb_streams; i++)
        F->streams[i]->discard = i == (unsigned)k ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    C = avcodec_alloc_context3(c), P = av_packet_alloc(), fr = av_frame_alloc();
    int e = avcodec_parameters_to_context(C, S->codecpar);
    if (e < 0) return e;
    C->pkt_timebase = S->time_base;
    // Two pictures at once are fast enough for 4K, and each more would need a lot of memory.
    size_t n = (size_t)C->width * C->height;
    C->thread_count = n > 500000 ? 2 : 1, C->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    if (getenv("FILM_THREADS")) C->thread_count = CLIP(atoi(getenv("FILM_THREADS")), 1, 16);
    return avcodec_open2(C, c, NULL);
}

static bool next_frame(void) {  // into fr
    while (!drained) {
        int e = avcodec_receive_frame(C, fr);
        if (!e) return true;
        if (e == AVERROR_EOF) break;
        if (e != AVERROR(EAGAIN)) {
            if (eof) break;
        }
        for (;;) {
            if (av_read_frame(F, P) < 0) {
                if (eof) return drained = true, false;
                eof = true, avcodec_send_packet(C, NULL);
                break;
            }
            if (P->stream_index == S->index) {
                avcodec_send_packet(C, P);
                av_packet_unref(P);
                break;
            }
            av_packet_unref(P);
        }
    }
    drained = true;
    return false;
}

static void go_to(double t) {
    int64_t p = llrint((t + start_) / av_q2d(S->time_base));
    if (av_seek_frame(F, S->index, p, AVSEEK_FLAG_BACKWARD) < 0 && av_seek_frame(F, S->index, p, 0) < 0)
        av_seek_frame(F, -1, 0, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(C), eof = drained = false;
}

// ---- pictures: any kind of picture becomes A R G B, scaled
// -----------------------------------------------------------------------------
static u8 *tmp_[4];
static size_t tmpn[4];

static u8 *room(int i, size_t n) {
    if (tmpn[i] < n) free(tmp_[i]), tmp_[i] = malloc(n + 64), tmpn[i] = tmp_[i] ? n : 0;
    return tmp_[i];
}

// one plane to another size: the mean of what falls into a pixel, or straight lines between them when it gets larger
static void plane(const u8 *s, int stride, int sw, int sh, u8 *d, int dw, int dh) {
    if (sw == dw && sh == dh) {
        for (int y = 0; y < dh; y++) memcpy(d + (size_t)y * dw, s + (ptrdiff_t)y * stride, dw);
        return;
    }
    if (sw % dw == 0 && sh % dh == 0) {
        int kx = sw / dw, ky = sh / dh, n = kx * ky;
        if (n == 4 && kx == 2) {
            for (int y = 0; y < dh; y++) {
                const u8 *a = s + (ptrdiff_t)y * 2 * stride, *b = a + stride;
                u8 *o = d + (size_t)y * dw;
                for (int x = 0; x < dw; x++) o[x] = (a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + 2) >> 2;
            }
            return;
        }
    }
    static int *xi, *xw, have;
    if (have < dw + 1) free(xi), free(xw), have = dw + 1, xi = malloc((dw + 1) * 4), xw = malloc((dw + 1) * 4);
    if (sw >= dw &&
        sh >= dh) {  // smaller: first whole rows are added up, then what falls into a pixel; in 1/256 of a pixel
        static uint16_t *rows;
        static int wide;
        if (wide < sw) free(rows), wide = sw, rows = malloc((size_t)(sw + 32) * 2);
        for (int x = 0; x <= dw; x++) {
            int64_t p = (int64_t)x * sw * 256 / dw;
            xi[x] = p >> 8, xw[x] = p & 255;
        }
        for (int y = 0; y < dh; y++) {
            int64_t y0 = (int64_t)y * sh * 256 / dh, y1 = (int64_t)(y + 1) * sh * 256 / dh;
            int all = 0, unit = 1;
            while ((y1 - y0) / unit > 255) unit *= 2;  // so that a sum fits into 16 bits
            memset(rows, 0, (size_t)sw * 2);
            for (int j = y0 >> 8; j < sh && (int64_t)j * 256 < y1; j++) {
                int wy = (MIN_(y1, ((int64_t)j + 1) * 256) - MAX_(y0, (int64_t)j * 256)) / unit;
                if (!wy) continue;
                const u8 *q = s + (ptrdiff_t)j * stride;
                all += wy;
                for (int x = 0; x < sw; x++) rows[x] += q[x] * wy;
            }
            u8 *o = d + (size_t)y * dw;
            float k = all ? 1.f / all : 0;
            for (int x = 0; x < dw; x++) {
                int a = xi[x], b = xi[x + 1], w = (b - a) * 256 + xw[x + 1] - xw[x];
                u32 v;
                if (a == b) v = rows[a] * (xw[x + 1] - xw[x]) >> 8, w >>= 8, w = MAX_(w, 1);
                else {
                    v = rows[a] * (256 - xw[x]) >> 8;
                    for (int i = a + 1; i < b; i++) v += rows[i];
                    if (xw[x + 1] && b < sw) v += rows[b] * xw[x + 1] >> 8;
                }
                o[x] = MIN_(255, (int)(v * k * 256.f / w + .5f));
            }
        }
        return;
    }
    if (sw > 1 && dw == 2 * sw && dh == 2 * sh) {  // the colours of most films: twice as large
        static uint16_t *two;
        static int wide;
        if (wide < sw) free(two), wide = sw, two = malloc((size_t)(sw + 32) * 2);
        for (int y = 0; y < dh; y++) {
            const u8 *a = s + (ptrdiff_t)(y >> 1) * stride,
                     *b = y & 1 ? (y >> 1) + 1 < sh ? a + stride : a
                : y             ? a - stride
                                : a;
            u8 *o = d + (size_t)y * dw;
            for (int x = 0; x < sw; x++) two[x] = a[x] * 3 + b[x];
            o[0] = (two[0] + 2) >> 2, o[dw - 1] = (two[sw - 1] + 2) >> 2;
            for (int x = 0; x < sw - 1; x++)
                o[2 * x + 1] = (two[x] * 3 + two[x + 1] + 8) >> 4, o[2 * x + 2] = (two[x] + two[x + 1] * 3 + 8) >> 4;
        }
        return;
    }
    for (int x = 0; x < dw; x++) {
        int p = MAX_(0, (int)(((int64_t)(2 * x + 1) * sw * 128) / dw) - 128);
        xi[x] = MIN_(p >> 8, sw - 1), xw[x] = xi[x] == sw - 1 ? 0 : p & 255;
    }
    for (int y = 0; y < dh; y++) {
        int p = MAX_(0, (int)(((int64_t)(2 * y + 1) * sh * 128) / dh) - 128), j = MIN_(p >> 8, sh - 1),
            wy = j == sh - 1 ? 0 : p & 255;
        const u8 *a = s + (ptrdiff_t)j * stride, *b = a + (wy ? stride : 0);
        u8 *o = d + (size_t)y * dw;
        for (int x = 0; x < dw; x++) {
            int i = xi[x], w = xw[x], k = i + (w != 0);
            int t = a[i] * (256 - w) + a[k] * w, u = b[i] * (256 - w) + b[k] * w;
            o[x] = (t * (256 - wy) + u * wy + 32768) >> 16;
        }
    }
}

static void mix_row(const u8 *Y, const u8 *U, const u8 *V, u32 *o, int n, const int k[6]) {
    int yo = k[0], ys = k[1], rv = k[2], gu = k[3], gv = k[4], bu = k[5];
    for (int x = 0; x < n; x++) {
        int y = (Y[x] - yo) * ys + 4096, u = U[x] - 128, v = V[x] - 128;
        int r = (y + rv * v) >> 13, g = (y - gu * u - gv * v) >> 13, b = (y + bu * u) >> 13;
        r = r < 0 ? 0 : r, g = g < 0 ? 0 : g, b = b < 0 ? 0 : b;
        r = r > 255 ? 255 : r, g = g > 255 ? 255 : g, b = b > 255 ? 255 : b;
        o[x] = 0xFF000000u | (u32)r << 16 | (u32)g << 8 | (u32)b;
    }
}

static void matrix(const AVFrame *f, int k[6]) {
    bool full = f->color_range == AVCOL_RANGE_JPEG || f->format == AV_PIX_FMT_YUVJ420P ||
        f->format == AV_PIX_FMT_YUVJ422P || f->format == AV_PIX_FMT_YUVJ444P;
    double kr = .299, kb = .114;
    int c = f->colorspace;
    if (c == AVCOL_SPC_BT709 || (c == AVCOL_SPC_UNSPECIFIED && f->height >= 720)) kr = .2126, kb = .0722;
    if (c == AVCOL_SPC_BT2020_NCL || c == AVCOL_SPC_BT2020_CL) kr = .2627, kb = .0593;
    double kg = 1 - kr - kb, ys = full ? 1 : 255 / 219., cs = full ? 1 : 255 / 224.;
    k[0] = full ? 0 : 16, k[1] = lrint(ys * 8192), k[2] = lrint(2 * (1 - kr) * cs * 8192),
    k[5] = lrint(2 * (1 - kb) * cs * 8192);
    k[3] = lrint(2 * kb * (1 - kb) / kg * cs * 8192), k[4] = lrint(2 * kr * (1 - kr) / kg * cs * 8192);
}

static bool to_argb(const AVFrame *f, u32 *out, int w, int h) {
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(f->format);
    if (!d || d->flags & (AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_BAYER)) return false;
    int k[6], cw = AV_CEIL_RSHIFT(f->width, d->log2_chroma_w), ch = AV_CEIL_RSHIFT(f->height, d->log2_chroma_h);
    size_t n = (size_t)w * h;
    bool rgb = d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL), grey = d->nb_components < 3;
    u8 *a = room(0, n), *b = room(1, n), *c = room(2, n);
    if (!a || !b || !c) return false;
    const u8 *p[3] = { f->data[0], f->data[1], f->data[2] };
    int st[3] = { f->linesize[0], f->linesize[1], f->linesize[2] };
    bool easy = !rgb && d->flags & AV_PIX_FMT_FLAG_PLANAR && d->comp[0].depth == 8 && d->nb_components >= 3 &&
        d->comp[1].step == 1;
    if (!easy) {  // everything else through FFmpeg's own reader: one number of one byte for every part of a pixel
        size_t full = (size_t)f->width * f->height, small = rgb ? full : (size_t)cw * ch;
        u8 *q = room(3, full + 2 * small);
        static uint16_t *line;
        static int have;
        if (have < f->width) free(line), line = malloc((f->width + 32) * 2), have = f->width;
        if (!q || !line) return false;
        for (int i = 0; i < 3; i++) {
            int W = i && !rgb ? cw : f->width, H = i && !rgb ? ch : f->height,
                sh = d->flags & AV_PIX_FMT_FLAG_PAL ? 0 : d->comp[MIN_(i, d->nb_components - 1)].depth - 8;
            u8 *o = q + (i ? full + (i - 1) * small : 0);
            p[i] = o, st[i] = W;
            const AVComponentDescriptor *k2 = &d->comp[MIN_(i, d->nb_components - 1)];
            bool pal = d->flags & AV_PIX_FMT_FLAG_PAL,
                 two = k2->step == 2 && !k2->shift && !k2->offset && sh > 0 &&
                !(d->flags & (AV_PIX_FMT_FLAG_BE | AV_PIX_FMT_FLAG_BITSTREAM));
            for (int y = 0; y < H; y++, o += W) {
                if (pal) {
                    const u8 *q8 = f->data[0] + (ptrdiff_t)y * f->linesize[0];
                    for (int x = 0; x < W; x++) o[x] = ((const u32 *)f->data[1])[q8[x]] >> (16 - 8 * i);
                    continue;
                }
                if (i && grey) {
                    memset(o, 128, W);
                    continue;
                }
                if (two) {  // 10 or 12 bits in two bytes, the usual kind of film with many colours
                    const uint16_t *q16 =
                        (const uint16_t *)(f->data[k2->plane] + (ptrdiff_t)y * f->linesize[k2->plane]);
                    for (int x = 0; x < W; x++) o[x] = q16[x] >> sh;
                    continue;
                }
                av_read_image_line2(line, (const u8 **)f->data, f->linesize, d, 0, y, i, W, 0, 2);
                if (sh >= 0)
                    for (int x = 0; x < W; x++) o[x] = line[x] >> sh;
                else
                    for (int x = 0; x < W; x++) o[x] = line[x] * 255 / ((1 << (sh + 8)) - 1);
            }
        }
        if (rgb) cw = f->width, ch = f->height;
    }
    plane(p[0], st[0], f->width, f->height, a, w, h), plane(p[1], st[1], cw, ch, b, w, h),
        plane(p[2], st[2], cw, ch, c, w, h);
    if (rgb) {
        for (size_t i = 0; i < n; i++) out[i] = 0xFF000000u | (u32)a[i] << 16 | (u32)b[i] << 8 | c[i];
        return true;
    }
    matrix(f, k);
    for (int y = 0; y < h; y++)
        mix_row(a + (size_t)y * w, b + (size_t)y * w, c + (size_t)y * w, out + (size_t)y * w, w, k);
    return true;
}

static void turned(const u32 *s, int w, int h, u32 *o) {  // w, h: before
    int W = turn & 1 ? h : w;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int X
            = turn == 1 ? h - 1 - y : turn == 2 ? w - 1 - x : y, Y = turn == 1 ? x : turn == 2 ? h - 1 - y : w - 1 - x;
            o[(size_t)Y * W + X] = s[(size_t)y * w + x];
        }
}

static int pictures(const char *path, struct film_info *i) {
    struct film_cmd c;
    double want = -1, last = 0, len = (double)i->den / MAX_(i->num, 1);
    bool ready = false;
    (void)path;
    while (get(&c, sizeof(c))) {
        struct film_ack a = { 0 };
        if (c.op == 'M') {
            a.ok = grow(c.a > 0 ? (size_t)c.c : 0);
        } else if (c.op == 'S') {
            // A little further on: reading on is quicker than going back to the last complete picture.
            if (c.a != 2 || drained || c.t < last || c.t > last + 2) go_to(MAX_(c.t, 0));
            want = c.a == 1 ? -1 : c.t, ready = false, a.ok = 1;
        } else if (c.op == 'N') {
            bool have = ready;
            while (!have) {
                if (!next_frame()) break;
                int64_t p = fr->best_effort_timestamp;
                double at = p == AV_NOPTS_VALUE ? last + len : secs_of(p),
                       l = fr->duration > 0 ? fr->duration * av_q2d(S->time_base) : len;
                last = at, have = want < 0 || at + l > want + 1e-4;
                a.at = at, a.len = l;
                if (!have) av_frame_unref(fr);
            }
            want = -1, ready = false;
            if (have) {
                int w = i->w, h = i->h;
                double k = MIN_(1, MIN_((double)c.a / w, (double)c.b / h));
                w = MAX_(1, lrint(w * k)), h = MAX_(1, lrint(h * k));
                int fw = turn & 1 ? h : w, fh = turn & 1 ? w : h;
                if (c.c < 0 || (size_t)c.c + (size_t)w * h * 4 > memn) snprintf(a.err, sizeof(a.err), "no room");
                else if (!turn) a.ok = to_argb(fr, (u32 *)(mem + c.c), fw, fh);
                else {
                    static u32 *t;
                    static size_t tn;
                    size_t n = (size_t)w * h;
                    if (tn < n) free(t), t = malloc(n * 4), tn = n;
                    if (t && to_argb(fr, t, fw, fh)) turned(t, fw, fh, (u32 *)(mem + c.c)), a.ok = 1;
                }
                a.w = w, a.h = h;
                av_frame_unref(fr);
            }
        }
        say(&a, sizeof(a));
    }
    return 0;
}

// ---- sound: any kind becomes two channels with 48000 numbers in a second
// -----------------------------------------------------------------
static float *in_;  // stereo in the file's own rate
static int inn, incap;
static double inpos;   // the next one that is needed, between them
static double outsec;  // the time of the next sample that goes out
static bool first = true;
enum { TAPS = 24, PHASES = 256 };
static float (*sinc)[TAPS];

static float sample(const AVFrame *f, int ch, int i) {
    enum AVSampleFormat k = f->format;
    bool pl = av_sample_fmt_is_planar(k);
    const u8 *p = f->extended_data[pl ? ch : 0];
    int j = pl ? i : i * f->ch_layout.nb_channels + ch;
    switch (av_get_packed_sample_fmt(k)) {
    case AV_SAMPLE_FMT_U8: return (p[j] - 128) / 128.f;
    case AV_SAMPLE_FMT_S16: return ((const int16_t *)p)[j] / 32768.f;
    case AV_SAMPLE_FMT_S32: return ((const int32_t *)p)[j] / 2147483648.f;
    case AV_SAMPLE_FMT_S64: return ((const int64_t *)p)[j] / 9223372036854775808.f;
    case AV_SAMPLE_FMT_FLT: return ((const float *)p)[j];
    case AV_SAMPLE_FMT_DBL: return ((const double *)p)[j];
    default: return 0;
    }
}

static void take(double skip) {  // the frame into in_, without its first seconds
    int n = fr->nb_samples, ch = fr->ch_layout.nb_channels, from = CLIP((int)lrint(skip * fr->sample_rate), 0, n);
    if (inn + n - from > incap) in_ = realloc(in_, ((incap = inn + n + 8192) + 8) * 8);
    static const float L6[] = { 1, 0, .7071f, 0, .7071f, 0, .7071f, 0 },
                       R6[] = { 0, 1, .7071f, 0, 0, .7071f, 0, .7071f };
    float k = ch > 2 ? 1 / 1.9f : 1;
    for (int i = from; i < n; i++) {
        float l = 0, r = 0;
        if (ch == 1) l = r = sample(fr, 0, i);
        else if (ch == 2) l = sample(fr, 0, i), r = sample(fr, 1, i);
        else
            for (int c = 0; c < MIN_(ch, 8); c++) {
                float v = sample(fr, c, i);
                l += v * L6[c] * k, r += v * R6[c] * k;
            }
        in_[inn * 2] = l, in_[inn * 2 + 1] = r, inn++;
    }
}

static bool more_sound(int rate, double want) {
    if (!next_frame()) return false;
    int64_t p = fr->best_effort_timestamp;
    double at = p == AV_NOPTS_VALUE ? -1 : secs_of(p), l = (double)fr->nb_samples / rate, skip = 0;
    if (first) {
        double t = at < 0 ? want : at;
        if (t + l <= want) return av_frame_unref(fr), true;  // before the wanted place
        if (t > want + .02 && t < want + 3600) {             // it begins later: silence first
            int n = MIN_((t - want) * rate, rate * 30.);
            if (inn + n > incap) in_ = realloc(in_, ((incap = inn + n + 8192) + 8) * 8);
            memset(in_ + inn * 2, 0, (size_t)n * 8), inn += n;
            if ((t - want) * rate > n) return outsec += 0, av_frame_unref(fr), true;
        }
        skip = MAX_(0, want - t), first = false;
    }
    take(skip), av_frame_unref(fr);
    return true;
}

static int sound(void) {
    int rate = C->sample_rate > 0 ? C->sample_rate : RATE;
    double step = (double)rate / RATE, cut = MIN_(1, 1 / step) * .94;
    sinc = malloc((PHASES + 1) * sizeof(*sinc));
    for (int p = 0; p <= PHASES; p++) {
        double all = 0;
        for (int t = 0; t < TAPS; t++) {
            double x = t - TAPS / 2 + 1 - (double)p / PHASES, w = .5 + .5 * cos(M_PI * x / (TAPS / 2 + .5)),
                   y = x ? sin(M_PI * x * cut) / (M_PI * x * cut) : 1;
            all += sinc[p][t] = fabs(x) < TAPS / 2 + .5 ? y * w : 0;
        }
        for (int t = 0; t < TAPS; t++) sinc[p][t] /= all;
    }
    struct film_cmd c;
    static int16_t out[16384 * 2];
    double want = 0;
    while (get(&c, sizeof(c))) {
        struct film_ack a = { 0 };
        if (c.op == 'S') {
            want = outsec = MAX_(c.t, 0), go_to(MAX_(0, want - .1)), inn = 0, inpos = 0, first = true, a.ok = 1;
            say(&a, sizeof(a));
            continue;
        }
        if (c.op != 'R') continue;
        int n = CLIP(c.a, 0, 16384), k = 0;
        a.at = outsec;
        while (k < n) {
            int i = inpos;
            if (i + TAPS / 2 + 1 >= inn) {
                int drop = MAX_(0, i - TAPS);
                if (drop) memmove(in_, in_ + drop * 2, (size_t)(inn - drop) * 8), inn -= drop, inpos -= drop;
                if (more_sound(rate, want)) continue;
                if (inpos >= inn) break;
                i = inpos;
            }
            float l = 0, r = 0;
            if (step == 1) l = in_[i * 2], r = in_[i * 2 + 1];
            else {
                const float *q = sinc[(int)((inpos - i) * PHASES + .5)];
                for (int t = 0; t < TAPS; t++) {
                    int j = i + t - TAPS / 2 + 1;
                    if (j < 0 || j >= inn) continue;
                    l += in_[j * 2] * q[t], r += in_[j * 2 + 1] * q[t];
                }
            }
            out[k * 2] = lrintf(CLIP(l, -1.f, 1.f) * 32767), out[k * 2 + 1] = lrintf(CLIP(r, -1.f, 1.f) * 32767);
            k++, inpos += step;
        }
        outsec += (double)k / RATE;
        a.ok = k, say(&a, sizeof(a)), say(out, (size_t)k * 4);
    }
    return 0;
}

// ---- writing
// --------------------------------------------------------------------------------------------------------------------------------
static AVFormatContext *O;
static AVCodecContext *vc, *ac;
static AVStream *vs, *as;
static AVFrame *vf, *af;
static int64_t nv, na;

static int drain(AVCodecContext *c, AVStream *s) {
    for (;;) {
        int e = avcodec_receive_packet(c, P);
        if (e == AVERROR(EAGAIN) || e == AVERROR_EOF) return 0;
        if (e < 0) return e;
        if (c == vc && !P->duration)
            P->duration = vc->pix_fmt == AV_PIX_FMT_PAL8 ? MAX_(1, lrint(100 * av_q2d(av_inv_q(vc->framerate)))) : 1;
        av_packet_rescale_ts(P, c->time_base, s->time_base), P->stream_index = s->index;
        if ((e = av_interleaved_write_frame(O, P)) < 0) return e;
    }
}

struct quant {  // colours of one picture of a GIF file
    u32 n[32768];
    uint16_t near[32768];
    u8 pal[256][3];
    int used;
};
static struct quant *Q;
struct qbox {
    u8 lo[3], hi[3];
    u32 n;
};

static void shrink(struct qbox *b) {
    u8 lo[3] = { 31, 31, 31 }, hi[3] = { 0 };
    b->n = 0;
    for (int r = b->lo[0]; r <= b->hi[0]; r++)
        for (int g = b->lo[1]; g <= b->hi[1]; g++)
            for (int l = b->lo[2]; l <= b->hi[2]; l++) {
                u32 c = Q->n[r << 10 | g << 5 | l];
                if (!c) continue;
                b->n += c, lo[0] = MIN_(lo[0], r), hi[0] = MAX_(hi[0], r), lo[1] = MIN_(lo[1], g),
                           hi[1] = MAX_(hi[1], g), lo[2] = MIN_(lo[2], l), hi[2] = MAX_(hi[2], l);
            }
    if (b->n) memcpy(b->lo, lo, 3), memcpy(b->hi, hi, 3);
}

static void palette(const u32 *px, size_t n) {
    memset(Q->n, 0, sizeof(Q->n)), memset(Q->near, 255, sizeof(Q->near));
    size_t step = n > 200000 ? 3 : 1;
    for (size_t i = 0; i < n; i += step) Q->n[(px[i] >> 19 & 31) << 10 | (px[i] >> 11 & 31) << 5 | (px[i] >> 3 & 31)]++;
    struct qbox b[256] = { { .hi = { 31, 31, 31 } } };
    int k = 1;
    shrink(b);
    while (k < 256) {
        int best = -1, ax = 0;
        double sc = 0;
        for (int i = 0; i < k; i++)
            for (int c = 0; c < 3; c++) {
                double s = (b[i].hi[c] - b[i].lo[c]) * (c == 1 ? 1.3 : c ? .8 : 1) * sqrt(b[i].n);
                if (s > sc) sc = s, best = i, ax = c;
            }
        if (best < 0) break;
        struct qbox *a = &b[best], *z = &b[k];
        u32 line[32] = { 0 }, half = 0;
        for (int r = a->lo[0]; r <= a->hi[0]; r++)
            for (int g = a->lo[1]; g <= a->hi[1]; g++)
                for (int l = a->lo[2]; l <= a->hi[2]; l++)
                    line[ax == 0 ? r : ax == 1 ? g : l] += Q->n[r << 10 | g << 5 | l];
        int cut = a->lo[ax];
        for (; cut < a->hi[ax] - 1 && half + line[cut] < a->n / 2; cut++) half += line[cut];
        *z = *a, a->hi[ax] = cut, z->lo[ax] = cut + 1, shrink(a), shrink(z), k++;
    }
    for (int i = 0; i < k; i++) {
        double s[3] = { 0 }, w = 0;
        for (int r = b[i].lo[0]; r <= b[i].hi[0]; r++)
            for (int g = b[i].lo[1]; g <= b[i].hi[1]; g++)
                for (int l = b[i].lo[2]; l <= b[i].hi[2]; l++) {
                    double c = Q->n[r << 10 | g << 5 | l];
                    s[0] += r * c, s[1] += g * c, s[2] += l * c, w += c;
                }
        for (int c = 0; c < 3; c++) Q->pal[i][c] = w ? CLIP(lrint(s[c] / w * 255 / 31), 0, 255) : 0;
    }
    Q->used = k;
}

static int near_(int r, int g, int b) {
    int k = (r >> 3) << 10 | (g >> 3) << 5 | b >> 3, best = 0;
    if (Q->near[k] != 0xFFFF) return Q->near[k];
    long d = 1L << 40;
    r = (r >> 3) * 255 / 31, g = (g >> 3) * 255 / 31, b = (b >> 3) * 255 / 31;
    for (int i = 0; i < Q->used; i++) {
        long e = 3L * (r - Q->pal[i][0]) * (r - Q->pal[i][0]) + 5L * (g - Q->pal[i][1]) * (g - Q->pal[i][1]) +
            2L * (b - Q->pal[i][2]) * (b - Q->pal[i][2]);
        if (e < d) d = e, best = i;
    }
    return Q->near[k] = best;
}

static void fill_picture(const u32 *px) {
    int w = vc->width, h = vc->height;
    if (vc->pix_fmt == AV_PIX_FMT_PAL8) {
        static const u8 B[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
        palette(px, (size_t)w * h);
        for (int i = 0; i < 256; i++)
            ((u32 *)vf->data[1])[i] =
                0xFF000000u | (i < Q->used ? Q->pal[i][0] << 16 | Q->pal[i][1] << 8 | Q->pal[i][2] : 0);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                u32 c = px[(size_t)y * w + x];
                int d = B[(y & 3) * 4 + (x & 3)] - 8, r = CLIP((int)(c >> 16 & 255) + d, 0, 255),
                    g = CLIP((int)(c >> 8 & 255) + d, 0, 255), b = CLIP((int)(c & 255) + d, 0, 255);
                vf->data[0][y * vf->linesize[0] + x] = near_(r, g, b);
            }
        return;
    }
    bool full = vc->color_range == AVCOL_RANGE_JPEG;
    double kr = vc->colorspace == AVCOL_SPC_BT709 ? .2126 : .299, kb = vc->colorspace == AVCOL_SPC_BT709 ? .0722 : .114,
           kg = 1 - kr - kb, ys = full ? 1 : 219 / 255., cs = full ? 1 : 224 / 255.;
    int yr = lrint(kr * ys * 32768), yg = lrint(kg * ys * 32768), yb = lrint(kb * ys * 32768),
        yo = (full ? 0 : 16) * 32768 + 16384;
    double u = cs / (2 * (1 - kb)), v = cs / (2 * (1 - kr));
    int ur = lrint(-kr * u * 32768), ug = lrint(-kg * u * 32768), ub = -ur - ug, vb = lrint(-kb * v * 32768),
        vg = lrint(-kg * v * 32768), vr = -vb - vg;
    for (int y = 0; y < h; y++) {
        const u32 *q = px + (size_t)y * w;
        u8 *o = vf->data[0] + y * vf->linesize[0];
        for (int x = 0; x < w; x++)
            o[x] = ((int)(q[x] >> 16 & 255) * yr + (int)(q[x] >> 8 & 255) * yg + (int)(q[x] & 255) * yb + yo) >> 15;
    }
    for (int y = 0; y < h / 2; y++) {
        const u32 *a = px + (size_t)y * 2 * w, *b = a + w;
        u8 *U = vf->data[1] + y * vf->linesize[1], *V = vf->data[2] + y * vf->linesize[2];
        for (int x = 0; x < w / 2; x++) {
            u32 p = a[2 * x], q = a[2 * x + 1], r = b[2 * x], s = b[2 * x + 1];
            int R = (p >> 16 & 255) + (q >> 16 & 255) + (r >> 16 & 255) + (s >> 16 & 255),
                G = (p >> 8 & 255) + (q >> 8 & 255) + (r >> 8 & 255) + (s >> 8 & 255),
                L = (p & 255) + (q & 255) + (r & 255) + (s & 255);
            U[x] = CLIP((R * ur + G * ug + L * ub + (128 << 17) + 65536) >> 17, 0, 255),
            V[x] = CLIP((R * vr + G * vg + L * vb + (128 << 17) + 65536) >> 17, 0, 255);
        }
    }
}

static int put_sound(const int16_t *s, int n) {  // NULL: what is left
    static int have;
    for (int i = 0; i < n || !s;) {
        int size = ac->frame_size > 0 ? ac->frame_size : 1024, k = s ? MIN_(size - have, n - i) : 0;
        if (s) {
            for (int j = 0; j < k; j++, i++, have++) {
                if (ac->sample_fmt == AV_SAMPLE_FMT_FLTP)
                    ((float *)af->data[0])[have] = s[i * 2] / 32768.f,
                            ((float *)af->data[1])[have] = s[i * 2 + 1] / 32768.f;
                else
                    ((int16_t *)af->data[0])[have * 2] = s[i * 2],
                                                    ((int16_t *)af->data[0])[have * 2 + 1] = s[i * 2 + 1];
            }
            if (have < size) return 0;
        } else if (!have) return 0;
        af->nb_samples = have, af->pts = na, na += have, have = 0;
        int e = avcodec_send_frame(ac, af);
        if (e >= 0) e = drain(ac, as);
        af->nb_samples = size;
        if (e >= 0) e = av_frame_make_writable(af);
        if (e < 0 || !s) return e;
    }
    return 0;
}

static int start_out(const struct film_out *o) {
    bool gif = !strcmp(o->kind, "gif"), avi = !strcmp(o->kind, "avi"),
         only = !strcmp(o->kind, "m4a") || !strcmp(o->kind, "wav") || !strcmp(o->kind, "flac");
    const char *mux = !strcmp(o->kind, "mkv") ? "matroska" : !strcmp(o->kind, "m4a") ? "ipod" : o->kind;
    int e = avformat_alloc_output_context2(&O, NULL, mux, o->path);
    if (e < 0) return e;
    if (*o->title) av_dict_set(&O->metadata, "title", o->title, 0);
    AVRational rate = { o->num, o->den };
    if (!only) {
        const AVCodec *c = avcodec_find_encoder_by_name(gif ? "gif" : avi ? "mjpeg" : "libx264");
        if (!c) return AVERROR_ENCODER_NOT_FOUND;
        vs = avformat_new_stream(O, NULL), vc = avcodec_alloc_context3(c);
        vc->width = o->w, vc->height = o->h, vc->time_base = av_inv_q(rate), vc->framerate = rate,
        vc->thread_count = CLIP(o->threads, 1, 16);
        vc->pix_fmt = gif ? AV_PIX_FMT_PAL8 : avi ? AV_PIX_FMT_YUVJ420P : AV_PIX_FMT_YUV420P;
        vc->color_range = avi ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
        if (gif) vc->time_base = (AVRational){ 1, 100 }, Q = malloc(sizeof(*Q));
        bool hd = o->h >= 720 && !avi;
        if (!gif)
            vc->colorspace = hd ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M,
            vc->color_primaries = hd ? AVCOL_PRI_BT709 : AVCOL_PRI_SMPTE170M,
            vc->color_trc = hd ? AVCOL_TRC_BT709 : AVCOL_TRC_SMPTE170M;
        AVDictionary *d = NULL;
        if (!gif && !avi) {  // little memory: no pictures are kept in advance
            char crf[16];
            snprintf(crf, sizeof(crf), "%d", (int)lrint(36 - CLIP(o->quality, 0, 100) * .21));
            av_dict_set(&d, "preset", "veryfast", 0), av_dict_set(&d, "tune", "zerolatency", 0),
                av_dict_set(&d, "crf", crf, 0);
            vc->gop_size = MAX_(1, (int)lrint(2 * av_q2d(rate))), vc->max_b_frames = 0;
        }
        if (avi)
            vc->flags |= AV_CODEC_FLAG_QSCALE,
                vc->global_quality = FF_QP2LAMBDA * MAX_(2, (int)lrint(20 - o->quality * .18)),
                vc->thread_type = FF_THREAD_SLICE;
        if (O->oformat->flags & AVFMT_GLOBALHEADER) vc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if ((e = avcodec_open2(vc, c, &d)) < 0) return e;
        av_dict_free(&d);
        avcodec_parameters_from_context(vs->codecpar, vc), vs->time_base = vc->time_base, vs->avg_frame_rate = rate;
        vf = av_frame_alloc(), vf->format = vc->pix_fmt, vf->width = o->w, vf->height = o->h,
        vf->color_range = vc->color_range, vf->colorspace = vc->colorspace;
        if ((e = av_frame_get_buffer(vf, 0)) < 0) return e;
    }
    if ((o->sound && !gif) || only) {
        const AVCodec *c = avcodec_find_encoder_by_name(!strcmp(o->kind, "flac") ? "flac"
                : avi || !strcmp(o->kind, "wav")                                 ? "pcm_s16le"
                                                                                 : "aac");
        if (!c) return AVERROR_ENCODER_NOT_FOUND;
        as = avformat_new_stream(O, NULL), ac = avcodec_alloc_context3(c);
        ac->sample_rate = RATE, ac->sample_fmt = !strcmp(c->name, "aac") ? AV_SAMPLE_FMT_FLTP : AV_SAMPLE_FMT_S16,
        ac->bit_rate = o->kbit > 0 ? o->kbit * 1000 : 192000, ac->time_base = (AVRational){ 1, RATE };
        av_channel_layout_default(&ac->ch_layout, 2);
        if (O->oformat->flags & AVFMT_GLOBALHEADER) ac->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if ((e = avcodec_open2(ac, c, NULL)) < 0) return e;
        avcodec_parameters_from_context(as->codecpar, ac), as->time_base = ac->time_base;
        af = av_frame_alloc(), af->format = ac->sample_fmt, af->nb_samples = ac->frame_size > 0 ? ac->frame_size : 1024,
        af->sample_rate = RATE;
        av_channel_layout_copy(&af->ch_layout, &ac->ch_layout);
        if ((e = av_frame_get_buffer(af, 0)) < 0) return e;
    }
    P = av_packet_alloc();
    if ((e = avio_open(&O->pb, o->path, AVIO_FLAG_WRITE)) < 0) return e;
    AVDictionary *d = NULL;
    if (!strcmp(o->kind, "mp4") || !strcmp(o->kind, "mov") || !strcmp(o->kind, "m4a"))
        av_dict_set(&d, "movflags", "+faststart", 0);  // the table in front: it starts at once from the network
    e = avformat_write_header(O, &d);
    av_dict_free(&d);
    return e;
}

static int writing(void) {
    static struct film_out o;
    struct film_ack a = { 0 };
    struct film_cmd c;
    static int16_t snd[16384 * 2];
    if (!get(&o, sizeof(o))) return 1;
    int e = start_out(&o);
    syscall(1003, "stdio rpath");  // it reads its own file again at the end
    a.ok = e >= 0;
    if (e < 0) snprintf(a.err, sizeof(a.err), "%s", why(e));
    say(&a, sizeof(a));
    if (e < 0) return 1;
    e = 0;
    while (get(&c, sizeof(c))) {
        a = (struct film_ack){ .ok = 1 };
        if (c.op == 'A') {  // no answer
            int n = CLIP(c.a, 0, 16384);
            if (!get(snd, (size_t)n * 4)) break;
            if (e >= 0 && ac) e = put_sound(snd, n);
            continue;
        }
        if (c.op == 'M') a.ok = grow(c.c);
        if (c.op == 'F' && vc) {
            if (e >= 0) e = av_frame_make_writable(vf);
            if (c.c < 0 || (size_t)c.c + (size_t)o.w * o.h * 4 > memn) e = AVERROR(EINVAL);
            if (e >= 0) {
                fill_picture((const u32 *)(mem + c.c));
                vf->pts = vc->pix_fmt == AV_PIX_FMT_PAL8 ? llrint(nv * 100. * o.den / o.num) : nv, nv++;
                vf->pict_type = AV_PICTURE_TYPE_NONE, vf->quality = vc->global_quality;
                e = avcodec_send_frame(vc, vf);
                if (e >= 0) e = drain(vc, vs);
            }
        }
        if (c.op == 'E') {
            if (e >= 0 && ac) e = put_sound(NULL, 0);
            if (e >= 0 && ac) avcodec_send_frame(ac, NULL), e = drain(ac, as);
            if (e >= 0 && vc) avcodec_send_frame(vc, NULL), e = drain(vc, vs);
            if (e >= 0) e = av_write_trailer(O);
            if (O->pb) {
                int k = avio_closep(&O->pb);
                if (e >= 0) e = k;
            }
        }
        if (e < 0) a.ok = 0, snprintf(a.err, sizeof(a.err), "%s", why(e));
        say(&a, sizeof(a));
        if (c.op == 'E') return e < 0;
    }
    return 1;
}

int main(int argc, char **argv) {
    static struct film_info i;
    signal(SIGPIPE, SIG_DFL);
    av_log_set_level(getenv("FILM_LOG") ? AV_LOG_INFO : AV_LOG_QUIET);
    const char *w = argc > 1 ? argv[1] : "";
    if (!strcmp(w, "write") && argc > 2) return memfd = atoi(argv[2]), writing();
    if (argc < 3 || (strcmp(w, "info") && strcmp(w, "pictures") && strcmp(w, "sound"))) {
        fprintf(stderr,
            "film reads and writes films for the apps of VectraOS. For people there is \"vidstudio --help\".\n");
        return 2;
    }
    int e = open_file(argv[2], &i);
    if (e >= 0 && !strcmp(w, "pictures")) e = open_stream(AVMEDIA_TYPE_VIDEO);
    if (e >= 0 && !strcmp(w, "sound")) e = open_stream(AVMEDIA_TYPE_AUDIO);
    if (e == AVERROR_STREAM_NOT_FOUND && i.ok)
        snprintf(i.err, sizeof(i.err), "There is no %s in it.", *w == 'p' ? "picture" : "sound"), i.ok = 0;
    else if (e < 0) snprintf(i.err, sizeof(i.err), "%s", why(e));
    i.magic = FILM_MAGIC, i.ok = e >= 0;
    if (!strcmp(w, "info") && isatty(1)) return printf("%s\n", i.ok ? i.what : i.err), !i.ok;
    say(&i, sizeof(i));
    if (e < 0) return 1;
    if (!strcmp(w, "pictures")) return memfd = argc > 3 ? atoi(argv[3]) : -1, pictures(argv[2], &i);
    if (!strcmp(w, "sound")) return sound();
    return 0;
}
