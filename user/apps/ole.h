// SPDX-License-Identifier: GPL-3.0-or-later
// Files of Office 97 to 2003: what doc, xls and ppt have in common. ole.c reads the container, finds pictures and the
// title; olddoc.c, oldxls.c and oldppt.c know the contents.
#pragma once
#include "convert.h"

// a range of bytes; reading behind its end gives 0
struct cut {
    const u8 *b;
    size_t n;
};
static inline u32 g8(struct cut c, size_t at) { return at < c.n ? c.b[at] : 0; }
static inline u32 g16(struct cut c, size_t at) { return at + 2 <= c.n ? c.b[at] | c.b[at + 1] << 8 : 0; }
static inline int g16s(struct cut c, size_t at) { return (i16)g16(c, at); }
static inline u32 g32(struct cut c, size_t at) {
    return at + 4 <= c.n ? c.b[at] | c.b[at + 1] << 8 | c.b[at + 2] << 16 | (u32)c.b[at + 3] << 24 : 0;
}
static inline int g32s(struct cut c, size_t at) { return (int)g32(c, at); }
static inline double gf64(struct cut c, size_t at) {
    double d = 0;
    if (at + 8 <= c.n) memcpy(&d, c.b + at, 8);
    return d;
}
static inline struct cut part_of(struct cut c, size_t at, size_t n) {
    if (at >= c.n) return (struct cut){ NULL, 0 };
    return (struct cut){ c.b + at, n < c.n - at ? n : c.n - at };
}

struct ole;
struct ole *ole_open(const u8 *b, size_t n);  // b stays in use; NULL: this is no container
void ole_close(struct ole *o);
struct cut ole_get(
    struct ole *o, const char *path);  // "ObjectPool/_12/CONTENTS"; valid until ole_close(); b NULL: not there
void ole_info(struct ole *o, char *title, int tn, char *author, int an);

char *u16_text(struct cut c, size_t at, int n);  // n letters UTF-16 as UTF-8, malloc'ed; ends at a 0

// records of drawings and slides: a container has others inside
struct orec {
    int type, inst, ver;
    struct cut c;
};
bool orec_next(struct cut *c, struct orec *r);           // takes one from the front
bool orec_find(struct cut c, int type, struct orec *r);  // the first one of this type at this level
#define REC_BOX(r) ((r).ver == 15)

// a picture of a drawing as a file, malloc'ed; b: starts with its record (0xF01A to 0xF117)
u8 *art_file(struct cut b, size_t *n, char ext[8]);
// the pictures of a document (the container 0xF001); more: the stream where those are that are not in it
struct arts {
    struct cut store, more;
};
u8 *art_at(const struct arts *s, int no, size_t *n, char ext[8]);  // no from 1
bool art_ext(struct cut b, char ext[8]);                           // what kind of file art_file() will make of it
bool art_name(const struct arts *s, u32 no, char ext[8]);          // and art_at()

// properties of a shape: a list of numbers with values; the data of large ones follow
struct props {
    struct cut c;
    int n;
};
bool prop_get(const struct props *p, int id, u32 *v);
struct cut prop_data(const struct props *p, int id);
