// SPDX-License-Identifier: GPL-3.0-or-later
// The fonts of PDF files: TrueType, Type 1, CFF and those that are drawn (Type 3). Fonts that a file only names are
// replaced by our own ones, made as wide as the file expects. All of them come from files that may be damaged.
#pragma once
#include "pdfin.h"

enum { P_M, P_L, P_Q, P_C, P_Z };  // with 1, 1, 2, 3 and 0 points

struct ppath {
    float *v;
    u8 *op;
    int nv, cv, n, c;
};
void pp_add(struct ppath *p, int op, const float *v);
void pp_reset(struct ppath *p);
void pp_free(struct ppath *p);
int sign_font(const char *name);  // also in web.h
u32 sign_of(int font, u32 c);

struct cmap;
enum { FK_NONE, FK_TT, FK_CFF, FK_T1, FK_T3 };

struct pfont {
    struct pfont *next;
    int num;  // of the object, 0: written in place
    u32 used;
    u8 kind;
    bool cid, vertical, own, sub, symbolic, bold, italic, serif, mono, failed, dings;
    u8 signs;  // its letters are signs: 1 Symbol, 2 Wingdings, 3 Wingdings 2, 4 Webdings
    char name[64];
    const u8 *data;
    size_t len, bytes;  // bytes: what it takes in memory
    float m[6];         // units of the letters -> 1 = size of the font
    // TrueType
    u32 glyf, glyf_n, loca, loca_n, hmtx, hmtx_n, post, post_n;
    int nglyph, nhm, em;
    bool long_loca;
    u32 cm31, cm30, cm10, cmu;  // where the tables for characters are
    // CFF
    struct cffidx {
        u32 at, data, end;
        int n;
        u8 z;
    } chars, gsub, strs, fds;
    u32 charset, fdsel, encoding;
    bool cid_keyed;
    int npriv;
    struct cffpriv {
        struct cffidx sub;
        float dw, nw;
        float m[6];
        bool has;
    } *priv;
    // Type 1
    struct t1cs {
        u32 name, at;
        u16 n, nn;
    } *cs;
    struct t1sub {
        u32 at;
        u16 n;
    } *subr;
    int ncs, nsubr;
    // characters
    u16 *gid;      // of the 256 codes: number of the glyph + 1
    u16 *nm;       // of the 256 codes: number of the name in glyphs.h + 1
    char **xname;  // names that are not in there
    u32 *uni;
    float *w, dw;  // widths of the 256 codes
    struct cwidth {
        u16 lo, hi;
        float w;
    } *cw;
    int ncw;
    float dw2[2];
    struct cmap *enc, *touni;
    u8 *c2g;  // CID -> glyph
    size_t c2gn;
    // Type 3
    int *proc;
    struct obj res;
    float box[4];
    struct gslot {
        u32 key;
        float adv;
        struct ppath p;
    } *slot;
};

struct pfont *pf_get(struct pdfin *d, const struct obj *raw);  // never NULL; raw: a reference or a dictionary
void pf_trim(struct pdfin *d);                                 // forgets fonts that were not used lately
// takes the next character out of a string: the number of its bytes
int pf_next(const struct pfont *f, const u8 *s, int n, u32 *code, u32 *cid);
int pf_code(struct pfont *f, u32 u, u8 *b);          // the bytes that show a character; 0: the font has none for it
float pf_width(struct pfont *f, u32 code, u32 cid);  // 1 = size of the font
const struct ppath *pf_outline(struct pfont *f, u32 code, u32 cid, float *stretch);  // NULL: nothing to see
int pf_unicode(struct pfont *f, u32 code, u32 cid, u32 *out);                        // up to 8 characters
u32 pf_name_unicode(const char *name, u32 *more, int *n);                            // what the name of a letter means
const char *pf_name_for(u32 c, char *b, int n);                                      // a name of a letter, in b
const u8 *pf_own(bool serif, bool mono, bool bold, bool italic, size_t *n);          // our own font for this
int pf_glyph(struct pfont *f, u32 u);  // number of the outline for a character in one of our own fonts, 0: none
struct pfont *pf_plain(struct pdfin *d, const char *name);  // one of the 14 fonts, for text of our own
