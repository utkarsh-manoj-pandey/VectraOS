// SPDX-License-Identifier: GPL-3.0-or-later
// Sound and moving pictures: output, decoding, information about songs, AVI files.
#pragma once
#include "apps.h"
enum { RATE = 48000 };

// ---- output: signed 16 bit stereo at 48 kHz ----
// file: tests write the sound into a file, at the speed of real playing
struct aout {
    int fd;
    bool file;
    double t0;
    u64 sent;
};

bool aout_open(struct aout *a);                               // false without a sound device
void aout_write(struct aout *a, const i16 *pcm, int frames);  // waits while the device is full
double aout_delay(struct aout *a);                            // seconds that have been written, but not heard
void aout_pause(struct aout *a, bool on);
void aout_flush(struct aout *a);            // forgets what has not been heard
void aout_volume(struct aout *a, float v);  // 0 to 1
void aout_close(struct aout *a);

// a source of sound, as mono; up to one second waits in b
struct ear {
    int fd;
    i16 b[RATE];
    u32 head, tail;
};

void ear_listen(struct ear *e, bool keep);  // takes everything that the device has; keep: into b
int ear_next(struct ear *e);                // the next sample, 0 when there is none
void ear_catch_up(struct ear *e);           // the clocks of sound and computer drift apart: forgets what has piled up

// ---- songs: mp3, flac, wav ----
#define SONG_EXTS "mp3 flac wav m4a aac ogg oga opus wma"
struct track;
struct track *track_open(const char *path);               // NULL when it is not music
int track_read(struct track *t, float *out, int frames);  // stereo at 48 kHz; fewer than asked for only at the end
void track_seek(struct track *t, double s);
double track_secs(const struct track *t);
const char *track_info(const struct track *t);  // "MP3, 192 kbit/s, 44.1 kHz"
void track_close(struct track *t);

struct tags {
    char title[200], artist[200], album[200], genre[64];
    int track, disc, year;
    double secs;
};

// cover may be NULL; fast, it does not decode the song
bool tags_read(const char *path, struct tags *t, struct image **cover);

// Faster or slower without changing the pitch.
struct stretch {
    float *in;
    int n, cap;
    double pos;
    float tail[960 * 2];
    bool started;
};

// stereo frames; returns how many came out
int stretch_run(struct stretch *s, const float *in, int frames, double speed, float *out, int max);
void stretch_reset(struct stretch *s);

// ---- films: AVI with Motion JPEG, MPEG-1 or plain pictures, MPEG-1 files, and with filmio.c everything else ----
#define FILM_EXTS "mp4 m4v mov mkv webm avi mpg mpeg m1v m2v wmv asf flv ts mts m2ts 3gp ogv"

struct movie {
    int w, h;
    double fps, secs;
    bool sound, far_;    // far_: another program unpacks it
    int most_w, most_h;  // then its pictures are made no larger than this; 0: as they are
    char what[200];
    struct movie_in *in;
};

// a picture, still packed (d) or ready (im); same: like the one before
struct packet {
    u8 *d;
    size_t n;
    double at, len;
    struct image *im;
    bool same;
};

struct movie *movie_open(const char *path, char *err, int en);
bool movie_next(struct movie *m, struct packet *p);            // from one thread
struct image *packet_open(struct movie *m, struct packet *p);  // from any thread
// from another thread; stereo at 48 kHz; 0 at the end
int movie_sound(struct movie *m, float *out, int frames, double *at);
void movie_seek(struct movie *m, double t, bool sound);  // for the pictures or for the sound
void movie_close(struct movie *m);
struct image *jpeg_open(const u8 *d, size_t n);  // also without its tables, as cameras and old films leave them out
// the same picture with its tables, so that every program can read it; malloc'ed, NULL when it is none
u8 *jpeg_whole(const u8 *d, size_t n, size_t *out);

struct avi;
struct avi *avi_create(const char *path, int w, int h, int fps, bool sound);  // Motion JPEG and mono sound with 48 kHz
int avi_picture(struct avi *a, const void *jpeg, size_t n);  // n = 0: the picture before is shown again; 0 or -1
int avi_sound(struct avi *a, const i16 *mono, int frames);
u64 avi_size(const struct avi *a);
int avi_close(struct avi *a);  // 0 or -1

// ---- writing sound (sndout.c): .wav or .flac, by the name of the file; 48 kHz, 16 bit ----
struct sndout;
struct sndout *sndout_open(const char *path, int channels);      // NULL with errno
int sndout_write(struct sndout *s, const i16 *pcm, int frames);  // interleaved; 0 or -1
int sndout_keep(struct sndout *s);                               // what was written so far is a complete file
int sndout_close(struct sndout *s);                              // 0 or -1
