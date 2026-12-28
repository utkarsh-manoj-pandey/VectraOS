// SPDX-License-Identifier: GPL-3.0-or-later
// How the apps talk to "film", the program that reads and writes films with FFmpeg (film.c). It is started for one file
// and gets commands on its standard input, answers on its standard output; pictures go through shared memory.
//
//     film info FILE            struct film_info
//     film pictures FILE FD     struct film_info, then a film_ack for each command:
//                               N the next picture into the memory at c, at most a x b pixels · S go to t (a = 1: the
//                               nearest complete picture will do, 2: not back from where it is) · M the memory has
//                               grown to a bytes
//     film sound FILE           struct film_info, then: R a frames, answered by film_ack and ok frames of sound · S go
//     to t film write FD             struct film_out first, answered by film_ack, then: F a picture at c · A sound, a
//     frames follow ·
//                               M · E the end
#pragma once
#include <stdint.h>

enum { FILM_MAGIC = 0x314d4c46 };
struct film_info {
    uint32_t magic;
    int32_t ok;        // 0: err says why
    int32_t w, h;      // as it is shown
    int32_t num, den;  // pictures in a second
    double secs;
    int32_t video, audio, still;  // still: only the cover of a song, or one picture
    int32_t rate, channels;
    char what[160], err[160];
    char title[160], artist[160], album[160];
};
struct film_cmd {
    int32_t op, a, b;
    int64_t c;
    double t;
};
struct film_ack {
    int32_t ok, w, h, same;
    double at, len;
    char err[160];
};
struct film_out {
    char path[1024], kind[8];  // mp4 mov mkv avi gif m4a wav flac
    int32_t w, h, num, den;
    int32_t quality;  // 0..100
    int32_t sound, kbit, threads;
    char title[160];
};
