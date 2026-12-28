// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Game Studio: what a game looks like to the studio (gamestudio.c), and what the studio does for it.
#pragma once
#include "apps.h"
#include "blip.h"

enum { G_ARCADE, G_PUZZLE, G_BOARD, G_CARDS, G_SPORT, NGROUPS };
enum { RES_NONE, RES_HIGH, RES_LOW, RES_WINS };  // what counts: many points, little time, won games

struct game {
    const char *id, *name, *about;
    int group;
    color a, b;         // of its picture
    const char *modes;  // "Easy|Middle|Hard" or NULL
    const char *keys;   // "Left, Right\tmove\nSpace\tfires"
    int res;
    const char *unit;
    void (*start)(void);
    void (*frame)(struct ui *u, struct rect r);  // draws, and moves by G.dt
    void (*tile)(struct canvas *c, float t);     // its picture, 160 x 100
    bool now;                                    // begins without a page that explains the keys
    int (*save)(char *b, int n);                 // the position as text, to go on another day
    bool (*load)(char *b);
    const char *app;    // a program of its own
    void (*bot)(void);  // plays by itself, only for tests: sets VX and presses keys with bot_key()
};

#ifdef VX_HOST
#define BOT(f) .bot = f
void bot_key(int key, bool down);
#else
#define BOT(f) .bot = NULL
#endif

extern const struct game GS_ARCADE[], GS_ACTION[], GS_PUZZLE[], GS_CHESS[], GS_BOARD[], GS_CARDS[], GS_TABLE[],
    GS_SPORT[];

extern struct play {
    int mode, score;
    float dt;   // seconds since the last picture, 0 while the game stands still
    int steps;  // the same in steps of 1/120 s
    double t;   // seconds played
    bool over, won, record;
    char title[48], text[160];
} G;

void game_again(void);                                         // a new game, like the button
void game_end(bool won, const char *title, const char *text);  // the panel with "Once more"
bool game_key(struct ui *u, int key);                          // pressed just now, not while the game stands still
bool game_down(struct ui *u, int key, int other);              // held down; the second one is another key for the same
bool game_undo(struct ui *u);                                  // Z, Ctrl+Z or Backspace
int rnd(int n);                                                // 0 to n - 1
float rndf(float a, float b);

// The game in its own units: draws into an area of w x h, as large as fits into r
struct view {
    struct canvas c;
    float x, y, k;
};
struct view view_begin(struct ui *u, struct rect r, float w, float h);
void view_end(struct ui *u, const struct view *v);
extern float VX, VY;  // the mouse in these units
extern bool VCLICK;   // pressed inside of the area, while the game runs
void vtext(struct canvas *c, float x, float y, float size, int font, const char *s, color col);  // centred at x, y

// The place for buttons and numbers beside a board: at the right, or below it in a narrow window
struct side {
    struct rect r;
    bool row;
};
struct side game_side(struct ui *u, struct rect *r, float w);  // cuts it off from r
bool side_button(struct ui *u, struct side *s, const char *label, int flags);
void side_fact(struct ui *u, struct side *s, const char *name, const char *value);
void side_gap(struct side *s, float h);

const char *word_list(void);    // everyday words with a space between them (passwords.c)
int dict_knows(const char *w);  // 1 yes, 0 no, -1 there is no dictionary (dictionary.c)

// small pieces that fly away
void bits_clear(void);
void bits(float x, float y, int n, float speed, float size, float secs, color c);
void bits_pop(float x, float y, const char *s, color c);  // "+100" that rises
void bits_draw(struct canvas *c, float fall);
bool bits_busy(void);

// playing pieces that more than one game needs
void haze(struct canvas *c, float x, float y, float rx, float ry, color col);  // a soft cloud of light
void ball3d(struct canvas *c, float x, float y, float r, color col);
void panel3d(struct canvas *c, struct rect r, float rad, color col);

#ifdef VX_HOST
int gs_check(void), chess_check(void), board_check(void), cards_check(void),
    table_check(const char *part);  // puzzles and rules, for tests: gamestudio --check
#endif

#define DARKER(c, k)  mix(c, 0xFF000000, k)
#define LIGHTER(c, k) mix(c, 0xFFFFFFFF, k)
