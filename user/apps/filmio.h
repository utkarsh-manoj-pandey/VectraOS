// SPDX-License-Identifier: GPL-3.0-or-later
// Films that need large decoders (MP4, MKV, WebM, …): the program "film" from the extra pack reads and writes them, see
// user/film/film.h. Every open film is a process of its own.
#pragma once
#include "apps.h"
#include "../film/film.h"

bool film_there(void);  // it is installed
bool film_info(const char *path, struct film_info *i);
struct film;  // the pictures
struct film *film_open(const char *path, struct film_info *i, char *err, int en);
// at most w x h pixels, never larger than the film; 1, 0 at the end. In the time of the film: when it is shown, how
// long
int film_next(struct film *f, int w, int h, struct image **m, double *at, double *len);
// how: 0 exactly; 1 the nearest picture that needs no others; 2 exactly, a little further on from the last picture
void film_seek(struct film *f, double t, int how);
void film_close(struct film *f);

struct fsound;  // the sound: two channels, 48 kHz
struct fsound *fsound_open(const char *path, struct film_info *i, char *err, int en);
int fsound_read(struct fsound *f, i16 *out, int frames);  // up to 8192; fewer only at the end
void fsound_seek(struct fsound *f, double t);
void fsound_close(struct fsound *f);

struct filmout;
struct filmout *filmout_open(const struct film_out *o, char *err, int en);
int filmout_picture(struct filmout *f, const struct image *m);  // 0 or -1
int filmout_sound(struct filmout *f, const i16 *pcm, int frames);
int filmout_close(struct filmout *f, bool keep, char *err, int en);  // 0 or -1: the file is gone again
