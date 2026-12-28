// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Maps: mapcore.c gets map tiles, places and routes from the servers of OpenStreetMap and keeps the tiles on the
// disk; maps.c is the window. Positions are 0..1 from west to east and from north to south (Mercator).
#pragma once
#include "apps.h"

struct place {
    double lat, lon;
    char name[140], about[220];
    char kind[24];  // icon
    float w, h;     // how large it is, in parts of the world
};
struct mstep {
    char text[170];
    const char *icon;
    double m, s;
    int at;  // its first point
};
struct line {         // a route or a recorded way
    double m, s, up;  // metres, seconds, metres upwards
    double *q;        // x, y
    int n;
    struct mstep *st;
    int nst;
    char name[120];
};
enum { MS_STANDARD, MS_TOPO, MS_HUMAN, MS_BIKE, NMS };
struct mstyle {
    const char *name, *dir, *url, *credit, *link;
    int most;  // zoom
};
extern const struct mstyle MSTYLE[NMS];

double map_x(double lon);
double map_y(double lat);
double map_lon(double x);
double map_lat(double y);
double map_metres(double x0, double y0, double x1, double y1);  // along the ground
const char *map_length(double m);                               // "850 m", "12.4 km"
const char *map_time(double s);                                 // "1 h 25 min"

// tiles; from the window's thread
void tiles_start(void (*news)(void));  // news: from any thread, something new is there
void tiles_stop(void);
void tiles_begin(int style, bool dark, double cx, double cy);  // before a frame
const struct image *tile_get(int z, long x, long y);           // NULL: not there yet; it is being fetched
const struct image *tile_have(int z, long x, long y);          // only when it is in memory
void tiles_end(void);                                          // what was not wanted in this frame may go
const char *tiles_error(void);                                 // why nothing comes, "" when all is well
int tiles_waiting(void);

// questions; these take their time, so they are asked from a thread of their own. n or -1 with err
int ask_places(const char *what, double cx, double cy, double w, struct place *o, int most, char *err, int en);
int ask_near(
    const char *filter, double x0, double y0, double x1, double y1, struct place *o, int most, char *err, int en);
bool ask_here(double lat, double lon, struct place *o, char *err, int en);
int ask_route(
    int how, const double *xy, int n, struct line *o, int most, char *err, int en);  // how: 0 car, 1 bicycle, 2 on foot
void line_free(struct line *l);
bool gpx_read(const char *path, struct line *o, struct place *p, int *np, int most, char *err, int en);
int gpx_write(const char *path, const struct line *l);
bool coords_read(
    const char *s, double *lat, double *lon);  // "28.61, 77.21", "28°36'50\"N 77°12'32\"E", a link with them
