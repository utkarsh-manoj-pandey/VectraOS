// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Wellbeing: what its two parts share (wellbeing.c: journal, plans, habits, water; wellplay.c: breathing, games,
// quotes).
#pragma once
#include "days.h"
#include "scenery.h"

struct wday_ {  // one day
    int d, water, mood, energy, sleep,
        focus;   // mood and energy 1 to 5, sleep in half hours, focus in minutes; 0 = unknown
    u32 habits;  // bit = its number
};

struct habit {
    int id, days, col;  // days: bit 0 Sunday
    char name[48], icon[16];
};

struct todo {
    int id, prio, due, rep,
        done;  // prio: 1 important, 2 urgent; due and done are days, 0 = none; rep: 1 every day, 2 week, 3 month
    char title[160];
};

struct block {
    int id, day, from, to, col;
    bool done;
    char title[96];
};

struct meal {
    int day, kind;
    char text[120];
};

struct buy {
    bool got;
    char text[80];
};

enum { G_PAIRS, G_PAIRS2, G_PAIRS3, G_PADS, G_NUMBER, G_TILES, G_WORDS, G_SHADE, G_REACT, G_SUMS, NBEST };

struct well {
    struct wday_ *day;
    struct habit habit[24];
    struct todo *todo;
    struct block *block;
    struct meal *meal;
    struct buy *buy;
    int ndays, nhabits, ntodos, nblocks, nmeals, nbuys, last_id;
    int goal, every, from, to;  // water: millilitres a day, a message every so many minutes from one to the other
    int remind, evening, still, breath, breaths, sound;
    int best[NBEST];
    char fav[2048], own[8192];  // quotes: numbers; "text|author\n"
    bool changed;
};

extern struct well W;
extern int today;
extern struct win *well_win;
extern const color WCOL[8], MOOD[6];
struct wday_ *day_get(int d, bool make);  // without make NULL when nothing is known
void well_card(struct ui *u, struct rect r);
struct rect well_title(
    struct ui *u, struct rect *r, const char *title, const char *text);  // the top of a page; returns room at its right

// wellplay.c
void page_breathe(struct ui *u, struct rect r);
void page_games(struct ui *u, struct rect r);
void page_quotes(struct ui *u, struct rect r);
const char *quote_of_day(int day, const char **author);
void tone(float freq, float secs, float vol);  // a soft sound, at once
void breath_sound(bool on, float level);       // the sea, as loud as the breath
void play_end(void);                           // the pages of wellplay.c are left
