// SPDX-License-Identifier: GPL-3.0-or-later
// Short sounds that are made while they play: tones, noises, small melodies, and quiet music for games.
#pragma once
#include "aura.h"

enum { W_SINE, W_TRI, W_SQUARE, W_SAW, W_NOISE };
// a tone that glides from one pitch to another (Hz; for noise: how bright it is) and fades within so many seconds
void blip(int wave, float from, float to, float secs, float vol);
void blip_at(float delay, int wave, float from, float to, float secs, float vol);
void blip_sea(float level);  // a soft rushing until it is set to 0
enum {
    SFX_CLICK,
    SFX_HIT,
    SFX_BREAK,
    SFX_COIN,
    SFX_JUMP,
    SFX_SHOT,
    SFX_BOOM,
    SFX_LOSE,
    SFX_WIN,
    SFX_DROP,
    SFX_CARD,
    SFX_LEVEL,
    SFX_TICK,
    SFX_BAD,
    SFX_POWER,
    SFX_ROLL
};
void sfx(int what);
void sfx_pitch(int what, float pitch);
void blip_music(int tune);  // 0 none
extern bool blip_off;       // nothing is heard
