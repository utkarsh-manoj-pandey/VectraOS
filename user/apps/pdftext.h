// SPDX-License-Identifier: GPL-3.0-or-later
// The text of a page of a PDF file: letters in the order they are read, put together to lines (pdftext.c). Places are
// in points from the upper left corner of the page as it is shown.
#pragma once
#include "pdfpaint.h"

enum {
    PT_BOLD = 1,
    PT_ITALIC = 2,
    PT_MONO = 4,
    PT_SERIF = 8,
    PT_HIDDEN = 16,
    PT_ADDED = 32
};  // ADDED: a space nobody wrote

struct pch {
    u32 u, rgb;
    float x, y, w, size;  // start on the base line, length along the line
    int op, at;           // where it is written, see struct prglyph
    u8 flags, font;       // font: number in the list of the page
    u16 under;            // so many shapes and pictures were painted before it (only with "also" of pt_load_at)
};

struct pline {
    int a, n;              // letters
    float ux, uy;          // the way the text runs
    float x0, y0, x1, y1;  // the box around it
    float size;            // of the largest letter
    bool rtl;
};

struct ptext {
    int page;
    float w, h, m[6];  // m: page -> points as shown
    struct pch *c;
    int n, cc;
    struct pline *l;
    int nl, cl;
    char (*font)[48];
    int nfont;
    bool cut;  // too much text, some of it is missing
};

struct ptext *pt_load(struct pdfin *d, int page, unsigned what);  // what: PR_NOTES ...
struct ptext *pt_load_at(
    struct pdfin *d, int page, int turn, unsigned what, const struct prhook *also);  // turned; also: shapes, pictures
void pt_free(struct ptext *t);
int pt_line(const struct ptext *t, int i);                       // the line letter i is on
int pt_at(const struct ptext *t, float x, float y, float near);  // place between letters (0..n), -1: nothing near
void pt_word(const struct ptext *t, int i, int *a, int *b);      // the word around i
int pt_boxes(const struct ptext *t, int a, int b, float (*q)[8],
    int most);  // corners for each line: upper left, right, lower left, right
void pt_copy(const struct ptext *t, int a, int b, struct text *o);  // as UTF-8
u32 fold_letter(u32 c);                                             // small, without accent
// the next place of words (already folded, see pt_fold) from letter i on; false: none
bool pt_find(const struct ptext *t, const u32 *w, int n, int from, bool whole, bool exact, int *a, int *b);
int pt_fold(const char *utf8, u32 *w, int n, bool exact);
