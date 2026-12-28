// SPDX-License-Identifier: GPL-3.0-or-later
// What is on the pages of a PDF file, in the order in which it is read: paragraphs, tables, pictures, lines (pdflay.c),
// and what can be made of a PDF file without knowing that: pictures of its pages, fewer or more pages (pdfdoc.c). The
// files that read PDF and those that know texts and slides use the same names for different things, so neither knows
// the other; pdfhub.c brings them together. All places are points from the upper left corner of the page.
#pragma once
#include "apps.h"

struct pdfin;
struct pbfile {
    struct pdfin *d;
    int n, from, to;  // pages in the file; the wanted ones: from..to-1
    float dpi;        // of pictures of whole pages, 0: 150
};
struct pbfile *pb_open(
    const char *path, const char *password, int from, int to, bool copy, char *err, int n);  // from 1; to 0: all
void pb_close(struct pbfile *f);
// a picture of every page. out: the name; with several pages they get numbers
int pb_pictures(struct pbfile *f, const char *out, int po, float dpi, int quality,
    void (*made)(void *arg, const char *path), void *arg, char *err, int n);
int pb_join(char *const *in, int n, const char *out, const char *password, int from, int to, char *err, int en);

// ---- a page
// ------------------------------------------------------------------------------------------------------------
enum { PB_PARA, PB_TABLE, PB_PICTURE, PB_RULE };
enum { PB_BOLD = 1, PB_ITALIC = 2, PB_UNDER = 4, PB_STRIKE = 8, PB_SUPER = 16, PB_SUB = 32 };
enum { PB_LEFT, PB_CENTER, PB_RIGHT, PB_JUSTIFY };  // like A_LEFT ...
enum { PZ_BODY, PZ_TOP, PZ_FOOT, PZ_NOTE };         // above and below the text of the page; footnotes

struct pbfont {
    char name[48];  // "Times New Roman", "" when the file does not say
    u8 kind;        // 0 without serifs, 1 with serifs, 2 letters of the same width
};
struct pbrun {  // n bytes look like this
    int n;
    u32 rgb, hi;  // hi: marked with this colour, 0: not
    float size;
    u8 fl, font;
    u16 link;  // number in the list of the page, 0: none
};
struct pbtab {  // where the text behind a tab starts (0), around which place it stands (1) or where it ends (2), from
                // the left edge of the column
    float at;
    u8 how;
    bool dots;
};
struct pbpara {
    char *s;  // UTF-8; \v: a new line in the paragraph
    int n;
    struct pbrun *r;
    int nr;
    char mark[24];             // "3." or "•" in front of an entry of a list
    u32 mrgb;                  // its colour
    float x0, y0, x1, y1;      // the box around the letters
    float b0, b1;              // the first and the last base line
    float size, lead;          // of most letters; from line to line, 0: there is only one
    float left, first, right;  // room between the column and the text; more room for the first line
    float gap;                 // free room above it, more than between its lines
    float wide;                // all its letters together, without the room between the words
    float text;                // where the text starts, behind the mark
    int align, lines;
    u8 zone, turn;   // turn: 0..3 quarters, clockwise
    bool rtl, full;  // full: the last line goes to the end
    bool goes;       // starts in the middle of a sentence
    u32 shade;
    struct pbtab tab[6];
    int ntab;
};
struct pblock;
struct pbcell {
    int row, col, span, down;
    u32 shade;
    struct pblock *b;
    int nb;
};
struct pbtable {
    int rows, cols;
    float *x, *y;  // the lines between the columns and rows
    bool lines, head;
    u32 rgb;
    struct pbcell *c;
    int nc;
};
struct pbpic {
    u8 *data;
    size_t n;
    char ext[8];
    bool whole;  // the page is nothing but this picture
};
struct pblock {
    int kind, flow;  // blocks of one column have the same flow
    float x0, y0, x1, y1;
    float cx0, cx1;  // the edges of the column that a table or picture stands in, 0 0: not known
    int in;          // slides: the number of the shape that a text lies in, 0: none
    struct pbpara *p;
    struct pbtable *t;
    struct pbpic *pic;
    u32 rgb;  // of a line
    float w;
};
struct pbshape {  // for slides: something that is painted, in the order of the file; at: its number
    char *op;     // M L C Z
    float *xy;    // points on the page
    int n, nxy, at;
    float b[4];         // the box around it
    struct pbpic *pic;  // a picture instead of a path
    bool fill, stroke, eo;
    u32 rgb, srgb;
    float fa, sa, w;
    int dash;  // 0 none, 1 dashes, 2 dots
};
struct pbpage {
    int page, turn;  // turn: quarters that it was turned so that the text can be read
    float w, h;
    struct pblock *b;
    int nb, half;  // half: the blocks from here on are on the right page of the two that this sheet has
    struct pbfont *font;
    int nfont;
    char **link;  // "#12": page 12 of this file
    int nlink;
    bool scan;  // a picture without any text
    // for slides
    struct pbshape *sh;
    int nsh;
    u32 paper;
};

struct pbhead {  // a line of the table of contents that the file has for programs
    char *text;
    int page, level;
};

// what the pages have in common, found out before they are read one by one
struct pbbook {
    char title[200], author[100];
    struct pbhead *cont;
    int ncont;
    float w, h, body, lead;          // size of most pages, of most letters; from line to line, 1 = size of the letters
    float left, right, top, bottom;  // free room around the text
    int font;                        // the page and number of the most frequent font
    char face[48];
    u8 kind;
    char *head, *foot;    // "left|centre|right" with {page}, or NULL
    struct pbline *band;  // the lines above and below the text that come again and again
    int nband;
    float size[4];  // of headings
    bool spread;    // two pages on every sheet: everything here is about one of them
};
struct pbbook *pb_survey(struct pbfile *f);
float pb_natural(
    const char *font, int kind);  // from line to line, 1 = size of the letters, when nobody has said how much
void pb_book_free(struct pbbook *b);

// with pictures; for a slide; tables are more likely; nothing but one picture of the page
enum { PBW_PICTURES = 1, PBW_SLIDE = 2, PBW_TABLES = 4, PBW_WHOLE = 8 };
struct pbpage *pb_page(struct pbfile *f, int page, const struct pbbook *b, unsigned what);
void pb_page_free(struct pbpage *p);

// convert.c
void cv_part(float part);
void cv_note(const char *f, ...) __attribute__((format(printf, 1, 2)));
u8 *png_of(struct image *m, size_t *n);
