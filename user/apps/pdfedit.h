// SPDX-License-Identifier: GPL-3.0-or-later
// PDF files that are being changed: a list of pages out of one or several files, steps that can be taken back, and a
// new file at the end (pdfedit.c); notes, forms, text and pictures on the pages (pdfwork.c)
#pragma once
#include "pdftext.h"

struct psrc {
    struct pdfin *d;
    char *path;
};
struct ppage {
    int src, num;  // the file it is from, its object in there
};
struct pstep;

struct pdoc {
    struct psrc *src;
    int nsrc;
    struct ppage *pg;
    int npg;
    u32 news;  // another one whenever something looks different
    struct pstep *st;
    int nst, at, saved;  // the steps, how many of them are in force, how many were when the file was written
    bool shut;           // the next change starts a step of its own
};

struct pdoc *pe_open(const char *path, char *err, int n);  // NULL and a message; src[0].d->locked: needs a password
bool pe_unlock(struct pdoc *e, int src, const char *password);
int pe_add(struct pdoc *e, const char *path, char *err, int n);  // one more file to take pages from; its number or -1
void pe_close(struct pdoc *e);
bool pe_dirty(const struct pdoc *e);
struct pdfin *pe_d(const struct pdoc *e, int page);
int pe_i(const struct pdoc *e, int page);  // the number for pr_begin() and pt_load()
const struct obj *pe_dict(const struct pdoc *e, int page);

void pe_step(struct pdoc *e, const char *label);         // the changes that follow belong together
void pe_same(struct pdoc *e, const char *label);         // go on with the last step, if it has this label
const char *pe_undo(struct pdoc *e, bool again);         // takes a step back or makes it again; its label or NULL
const char *pe_label(const struct pdoc *e, bool again);  // what pe_undo would do
void pe_put(struct pdoc *e, int src, int num, const char *text, size_t n, const void *bytes, size_t nb);
int pe_new(
    struct pdoc *e, int src, const char *text, size_t n, const void *bytes, size_t nb);  // a new object, its number

void pe_move(struct pdoc *e, const int *list, int n, int to);  // pages, in the order of the list, before page to
void pe_delete(struct pdoc *e, const int *list, int n);
void pe_turn(struct pdoc *e, const int *list, int n, int by);
void pe_double(struct pdoc *e, const int *list, int n);  // each copy behind its page
void pe_blank(struct pdoc *e, int at, float w, float h);
void pe_insert(struct pdoc *e, int at, int src, const int *which, int n);  // pages of another file; which: NULL = all
void pe_crop(struct pdoc *e, int page, const float *box);                  // in units of the page; NULL: whole again

struct pmade {                 // how the new file is made
    const char *user, *owner;  // passwords; both NULL: as the first file was
    bool open;                 // without any protection
    int allow;                 // PD_...
    int dots;                  // pictures get no more dots than this per inch, 0: as they are
    const int *list;           // these pages only
    int n;
    volatile int *done;  // 0..1000, may be NULL
    volatile bool *stop;
};
bool pe_save(struct pdoc *e, const char *path, const struct pmade *how, char *err, int n);
bool pe_info(struct pdoc *e, const char *key, char *b, int n);  // Title Author Subject Keywords ...
void pe_inform(struct pdoc *e, const char *const *kv, int n);   // sets them

// ---- on the pages (pdfwork.c)
// ---------------------------------------------------------------------------------------------
struct pnote {
    int num, at;  // the object, 0 when it is written into the list of the page; its place in there
    char kind[20], who[48], when[24], name[40];
    float r[4];  // in units of the page
    u32 rgb;
    bool colored, movable, picture;
    char *text;  // malloc'ed, may be NULL
};
int pe_notes(const struct pdoc *e, int page, struct pnote **list);  // how many; free with pe_notes_free
void pe_notes_free(struct pnote *l, int n);
int pe_note_add(struct pdoc *e, int page, const char *dict, size_t n);  // everything but AP, P, NM, M
void pe_note_set(
    struct pdoc *e, int page, int num, const char *const *kv, int n, bool look);  // look: the picture is made again
void pe_note_place(struct pdoc *e, int page, int num, const float *r);            // moved or made larger
void pe_note_delete(struct pdoc *e, int page, int num);
int pe_note_own(struct pdoc *e, int page, int at);      // makes a note an object of its own, returns its number
void pe_flatten(struct pdoc *e, int page, bool forms);  // notes become a part of the page

enum { PF_TEXT, PF_CHECK, PF_RADIO, PF_COMBO, PF_LIST, PF_BUTTON, PF_SIGN };
struct pfield {
    int num, field, kind;  // num: the box on the page, field: the object with the value
    float r[4];
    int flags, limit;  // Ff, MaxLen
    bool on, fixed, many, secret, comb, needed;
    char *value, *name, *tip;
    char state[48];  // of a check box: what stands for on
    char **opt;
    int nopt;
    float size;
};
int pe_fields(const struct pdoc *e, int page, struct pfield **list);
void pe_fields_free(struct pfield *l, int n);
void pe_fill(
    struct pdoc *e, int page, const struct pfield *f, const char *value);  // text, choice; a check box: "" is off

int pe_picture(
    struct pdoc *e, int src, const char *path, int *w, int *h, char *err, int n);  // an image object, 0: failed
// text that stands in the page: replaces letters a..b of t. false and a message when this cannot be done
bool pe_retype(struct pdoc *e, int page, const struct ptext *t, int a, int b, const char *utf8, char *err, int n);
bool pe_can_type(const struct pdoc *e, int page, const struct ptext *t, int a, int b);
// commands put on top of a page (or below it): ops in units of the page; res: what they need, like "/Font<</F1 5 0 R>>"
void pe_overlay(struct pdoc *e, int page, const char *ops, size_t n, const char *const *res, int nres, bool below);
// a line of text on many pages: %p page, %n pages, %d date, %f name of the file
struct pband {
    const char *text;
    int place;
    float size;
    u32 rgb;
    float margin;
    int first;
    bool big;
    float alpha;
};  // place: 0..2 top, 3..5 bottom
void pe_band(struct pdoc *e, const int *list, int n, const struct pband *b);
