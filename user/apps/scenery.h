// SPDX-License-Identifier: GPL-3.0-or-later
// A small animated landscape, put together from what can be heard in it: rain, a fire, the sea, a train …
#pragma once
#include "aura.h"

enum {
    SKY_DAY,
    SKY_DUSK,
    SKY_NIGHT,
    SKY_STORM,
    SKY_GREY,
    SKY_WINTER,
    SKY_FOREST,
    SKY_SPACE,
    SKY_DEEP,
    SKY_CAVE,
    SKY_QUIET,
    NSKIES
};

struct scenery {
    int sky;
    bool plain;   // without stars
    bool room;    // seen through a window, with things on the sill
    float ride;   // the land passes by: a train, a car
    float flash;  // lightning, 1 = now
    // how much there is of it, 0 = nothing
    float rain, snow, wind, trees, birds, gulls, flies, city, sea, boat, whale, stream, fall, pond, fire, tent, train,
        plane, road, farm;
    float bubbles, drips, chords, notes, rings, noise, chimes;
    // things in a room
    float cup, clock, cat, disc, fan, laptop, drum, heart;
};

void scenery_draw(struct canvas *c, struct rect r, const struct scenery *s, double t);
