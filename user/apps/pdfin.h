// SPDX-License-Identifier: GPL-3.0-or-later
// Reads PDF files. Nothing is read before it is needed, and large streams run through small buffers, so a file of
// 100 MB needs no more memory than a small one. Files may be broken or made to do harm: every number is checked.
#pragma once
#include "apps.h"

enum { O_NULL, O_BOOL, O_NUM, O_NAME, O_STR, O_ARR, O_DICT, O_STREAM, O_REF, O_KEY };

struct obj {
    u8 t;
    int n;  // bytes of a string, members of an array, pairs of a dictionary, generation of a reference
    union {
        double v;
        const char *s;
        struct obj *a;  // of a dictionary: name, value, name, value
        int ref;
        struct ostream *st;
    };
};

struct ostream {
    struct obj dict;
    i64 at;  // in the file
    size_t len;
    int num, gen;
    const u8 *mem;  // an inline picture: its bytes
};

struct mem {  // things that are thrown away together
    struct mblk *b;
    size_t used, all;
};
void *mem_get(struct mem *m, size_t n);
void mem_reset(struct mem *m);  // keeps one block
void mem_free(struct mem *m);

// bytes that come out of a stream one after the other
struct flow {
    int (*read)(struct flow *f, u8 *b, int n);  // 0: the end
    void (*close)(struct flow *f);
    struct flow *src;
};
int flow_all(struct flow *f, u8 *b, int n);  // reads until n bytes are there or the end
void flow_close(struct flow *f);

struct xr {
    u32 off;  // or the object stream it lies in
    u16 gen;  // or the place in there
    u8 kind;  // 0 free, 1 in the file, 2 in an object stream
};

struct change {  // an object that is no longer as in the file. It is never altered, only replaced by another
    int num;
    struct mem m;
    struct obj o;
};

struct pdfin {
    int fd;
    i64 size, head;
    struct xr *x;
    int nx;
    struct mem keep, work;  // for as long as the file is open; until pd_trim()
    struct obj trailer;
    struct {
        int num;
        struct obj *o;
    } *got;
    u32 gcap, gn;
    struct {
        int num, n, first;
        u8 *b;
        size_t len;
        int *off;
        u32 used;
    } os[3];
    u32 tick;
    int *page, npage;
    struct crypt *cr;
    bool locked, mended, copy_ok;
    int deep;
    volatile bool stop;  // set by another thread: give up what you are doing
    struct pfont *fonts;
    size_t font_bytes;
    struct pcursor *cursors;
    struct kept *kept;     // large pictures of this page in a smaller size
    int *hidden, nhidden;  // layers that are switched off
    bool layers;
    struct change **ch;  // by number
    int nch, cch, top;   // top: the first number that nobody has
};

struct pdfin *pd_open(const char *path, char *err, int n);  // NULL and a message; locked: a password is needed
bool pd_unlock(struct pdfin *d, const char *password);
void pd_close(struct pdfin *d);
void pd_trim(struct pdfin *d);  // forgets objects; nobody may hold one
void pd_rest(struct pdfin *d);  // the same with everything that can be read again, fonts too

const struct obj *pd_load(struct pdfin *d, int num);                              // never NULL
const struct obj *pd_real(struct pdfin *d, const struct obj *o);                  // follows a reference
const struct obj *pd_get(struct pdfin *d, const struct obj *o, const char *key);  // of a dictionary or stream, followed
const struct obj *pd_raw(const struct obj *o, const char *key);                   // the same, a reference stays one
const struct obj *pd_at(struct pdfin *d, const struct obj *o, int i);             // member of an array
double pd_num(const struct obj *o, double other);
int pd_int(const struct obj *o, int other);
bool pd_is(const struct obj *o, const char *name);
const char *pd_name(const struct obj *o);                              // "" when it is no name
int pd_floats(struct pdfin *d, const struct obj *o, float *v, int n);  // of an array; how many
char *pd_str(const struct obj *o, char *b, int n);                     // text for people, as UTF-8
extern const struct obj pd_nil;

// changes. text is written as in a PDF file; bytes: the contents of a stream, whose dictionary the text is
struct change *pd_make(struct pdfin *d, int num, const char *text, size_t n, const void *bytes, size_t nb);
struct change *pd_swap(
    struct pdfin *d, int num, struct change *c);  // puts it in place, returns what was there; NULL: the file
void change_free(struct change *c);
int pd_fresh(struct pdfin *d);  // a number for a new object

// objects as text
struct text {
    char *s;  // malloc'ed
    size_t n, c;
};
void tx_add(struct text *t, const void *s, size_t n);
void tx_f(struct text *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));  // short things only
void tx_num(struct text *t, double v);
void tx_name(struct text *t, const char *s);
void tx_str(struct text *t, const void *b, size_t n);  // bytes
void tx_say(struct text *t, const char *utf8);         // words for people
struct spell {
    void *arg;
    int (*ref)(void *arg, int num);                                // new numbers, 0: null
    void (*str)(void *arg, struct text *t, const char *b, int n);  // writes a string
};
void pd_spell(struct text *t, const struct obj *o, const struct spell *how);  // how: may be NULL
void pd_with(struct text *t, const struct obj *dict, int n,
    const char *const *kv);  // the dictionary with n other keys; NULL: without

// opens a stream; codec: the name of a picture format that is left over, or NULL, and what belongs to it
struct flow *pd_flow(struct pdfin *d, const struct obj *o, const char **codec, const struct obj **parms);
struct flow *pd_straight(struct pdfin *d, const struct obj *o);              // as it is in the file, but not encrypted
u8 *pd_bytes(struct pdfin *d, const struct obj *o, size_t *n, size_t most);  // all of it, malloc'ed, a zero behind it

struct lex {
    struct pdfin *d;
    const u8 *p, *e;
    i64 at;  // in the file, of e
    struct flow *f;
    u8 *buf;
    int cap;
    bool all;      // p..e is everything
    int num, gen;  // strings are encrypted for this object
    struct mem *m;
    struct obj *v;  // while an array is being read
    int nv, cv;
    char key[16];
    i64 count;  // bytes that have left the flow, of e
};
void lex_mem(struct lex *l, struct pdfin *d, struct mem *m, const void *p, size_t n);
void lex_flow(struct lex *l, struct pdfin *d, struct mem *m, struct flow *f);
struct obj lex_next(struct lex *l);  // an object, or O_KEY with the word in key; n < 0: the end
int lex_byte(struct lex *l);
i64 lex_pos(const struct lex *l);  // in the flow or memory
void lex_done(struct lex *l);

struct pdpage {
    int num;               // of the object
    float x0, y0, x1, y1;  // what is shown, in units of the page
    int turn;              // 0 90 180 270, clockwise
    float w, h;            // as it is shown, in points
    const struct obj *dict, *res;
};
bool pd_page(struct pdfin *d, int i, struct pdpage *p);
const struct obj *pd_up(struct pdfin *d, const struct obj *dict, const char *key);  // also from the parents
int pd_page_of(struct pdfin *d, int num);                                           // number of a page object, -1
int pd_page_new(struct pdfin *d, int num);             // a page object that was made; its number
bool pd_shown(struct pdfin *d, const struct obj *oc);  // false: its layer is switched off

enum { PD_PRINT = 4, PD_EDIT = 8, PD_COPY = 16, PD_NOTES = 32, PD_FILL = 256, PD_PAGES = 1024 };
bool pd_may(const struct pdfin *d, int what);          // what the author allows
bool pd_owner(struct pdfin *d, const char *password);  // with this password everything

struct crypt {
    int v, r, n;
    bool owner, stm_aes, str_aes, stm_none, str_none, meta;
    u8 key[32], o[48], u[48], oe[32], ue[32], id[64];
    int idn;
    i32 p;
};
void pd_md5(u8 *out, const void *a, size_t n);
struct prc4 {
    u8 s[256], i, j;
};
void pd_rc4_key(struct prc4 *r, const u8 *key, int kn);
void pd_rc4_run(struct prc4 *r, const u8 *in, u8 *out, size_t n);
void pd_rc4(const u8 *key, int kn, const u8 *in, u8 *out, size_t n);
void pd_hash6(const u8 *pw, int n, const u8 *salt, const u8 *u, u8 *out);  // for AES-256 passwords
int pd_objkey(const struct crypt *c, int num, int gen, bool aes, u8 *key);
