// SPDX-License-Identifier: GPL-3.0-or-later
// Notes on the pages of PDF files: marks, drawings, text boxes, fields of forms (pdfnote.c)
#pragma once
#include "pdfin.h"

// Makes the picture of a note from its other values: a form in units of the page, whose BBox may be a little larger
// than the Rect of the note. num: the number the object gets. NULL: nothing to see.
struct change *note_look(struct pdfin *d, const struct obj *a, int num);

const struct obj *field_up(
    struct pdfin *d, const struct obj *a, const char *key);  // a value of a field, also from its parents
bool field_makes_look(struct pdfin *d);                      // the pictures in the file are out of date

// text of our own in one of the 14 fonts that every program has
struct ntext {
    struct pdfin *d;
    char face[24];
    u32 uni[256];  // what the codes mean
    bool used[256];
    u32 miss[200];  // letters that are not in the usual table
    int nmiss;
    struct change *obj;  // the font
    float w[256];
};
void nt_begin(struct ntext *t, struct pdfin *d, const char *font, bool bold, bool italic);  // font: any name
void nt_scan(struct ntext *t, const char *utf8);  // all of the text comes by here first
void nt_ready(struct ntext *t);
int nt_code(const struct ntext *t, const char *utf8, u8 *b, int n);  // UTF-8 -> codes, how many
float nt_width(const struct ntext *t, const u8 *s, int n, float size);
struct nline {
    int a, b;
    float w;
};
int nt_wrap(const struct ntext *t, const u8 *s, int n, float size, float width, struct nline *l, int most);
void nt_end(struct ntext *t);
