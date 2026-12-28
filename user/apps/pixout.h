// SPDX-License-Identifier: GPL-3.0-or-later
// Writes picture files row by row, so that a large picture never has to be in memory as a whole (pixout.c). The file
// appears under its name when it is complete.
#pragma once
#include "apps.h"

enum { PO_PNG, PO_JPEG, PO_WEBP, PO_GIF, PO_TIFF, PO_BMP, PO_TGA, PO_PPM, PO_QOI, PO_ICO, NPO };
struct pohow {
    int quality;  // JPEG and WebP: 1..100, 0: 88; WebP: 100 is without loss
    bool alpha;   // transparent parts are kept where the format can do that; else everything lies on paper
    bool grey;
    u32 paper;  // 0: white
    float dpi;  // 0: the file does not say
};
struct pixout;
struct pixout *po_open(const char *path, int kind, int w, int h, const struct pohow *how, char *err, int n);
int po_passes(const struct pixout *p);                                // so often all of the rows are needed
bool po_rows(struct pixout *p, const u32 *px, int rows, int stride);  // as everywhere: ARGB, multiplied; false: stop
bool po_close(struct pixout *p, bool keep, char *err, int n);         // false: there is no file
int po_kind(const char *path);                                        // by its name, -1
const char *po_ext(int kind);
const char *po_name(int kind);  // "PNG"
bool po_can(int kind);          // it is built in
