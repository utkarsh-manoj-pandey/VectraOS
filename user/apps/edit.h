// SPDX-License-Identifier: GPL-3.0-or-later
// The text engine of Forge and Notes: a buffer of lines, several cursors, undo, syntax colours, and the widget that
// shows it.
#pragma once
#include "apps.h"

enum {
    HK_TEXT,
    HK_KEYWORD,
    HK_TYPE,
    HK_CONST,
    HK_STRING,
    HK_NUMBER,
    HK_COMMENT,
    HK_FUNC,
    HK_PRE,
    HK_TAG,
    HK_ATTR,
    HK_VAR,
    HK_HEAD,
    HK_EMPH,
    HK_PUNCT,
    HK_ESC,
    HK_N
};

enum {
    LF_PRE = 1 << 0,
    LF_TRIPLE = 1 << 1,
    LF_BACK = 1 << 2,
    LF_LIFE = 1 << 3,
    LF_DOLLAR = 1 << 4,
    LF_AT = 1 << 5,
    LF_TAGS = 1 << 6,
    LF_MD = 1 << 7,
    LF_NOCASE = 1 << 8,
    LF_NEST = 1 << 9,
    LF_KEYS = 1 << 10,
    LF_CAP = 1 << 11,
    LF_FUNC = 1 << 12,
    LF_RAWSQ = 1 << 13,
    LF_MULTI = 1 << 14,
    LF_LISP = 1 << 15,
    LF_LONG = 1 << 16,
    LF_REGEX = 1 << 17,
    LF_COLON = 1 << 18,
    LF_TABS = 1 << 19,
    LF_NOSQ = 1 << 20,
    LF_WORDHASH = 1 << 21,
    LF_CSS = 1 << 22,
    LF_BANG = 1 << 23,
    LF_DIFF = 1 << 24
};

// One language: how it looks (comment marks, words, flags) and how it runs. In commands %f is the file, %o a program in
// /tmp, %d the folder.
struct lang {
    const char *id, *name, *exts, *files, *cm, *bo, *bc, *kw, *ty, *co;
    u32 flags;
    const char *full, *micro, *tool, *hello;
};

extern const struct lang langs[];
extern const int nlangs;
const struct lang *lang_for(const char *path, const char *first_line);  // never NULL, langs[0] is plain text
const struct lang *lang_by_id(const char *id);
// fills in one of its commands
void lang_cmd(char *o, size_t max, const char *f, const char *file, const char *prog, const char *args);
// a first program and the name of its file
void lang_hello(const struct lang *L, const char *stem, char name[32], char text[2048]);
// colours of one line; returns the state for the next one
int hl_line(const struct lang *L, const char *s, int n, int state, u8 *kind);

// line and byte
struct pos {
    int l, c;
};

struct eline {
    char *s;
    int n, cap;
    u16 rows;
    u8 st, diag;
};

// p = the cursor, a = the other end of the selection
struct caret {
    struct pos p, a;
    float want;
};

struct uop {
    struct pos at;
    char *del, *ins;
    int nd, ni;
    u32 grp;
    struct caret *cs;
    int ncs;
};

struct diag {
    int l;
    bool warn;
    char msg[200];
};

struct edit {
    struct eline *ln;
    int nl, capl;
    struct caret c[64];
    int nc;
    struct uop *u;
    int nu, capu, at, saved;
    size_t umem;
    u32 grp;
    int kind;
    double last;
    const struct lang *lang;
    // more words for the completion, separated by spaces: all, or what may stand after "OF."
    const char *(*words)(struct edit *e, const char *of, int n);
    int hl_ok, rev, spaced;
    struct scroll sc;
    float sx, wrap_w, size, map;  // map: width of the small map beside the text, 0 = none
    int font, tab;
    bool wrap, nums, ro, spaces, crlf, code, complete, reveal, plain;
    int enc;  // ENC_…: how the file writes its letters
    const struct scheme *sch;
    char find[256], repl[256];
    bool f_case, f_word, f_re;
    int f_n, f_rev;
    struct diag *dg;
    int ndg;
    double blink;
    int drag;
    struct pos drag_a, drag_b;
    struct {
        bool on;
        int n, sel, plen, rev;
        struct pos at;
        char w[8][64];
    } ac;
};

enum { ENC_UTF8, ENC_MARK, ENC_16LE, ENC_16BE, ENC_1252 };  // in memory all texts are UTF-8

void ed_init(struct edit *e);
void ed_free(struct edit *e);
void ed_set(struct edit *e, const char *s, size_t n);  // new contents, forgets the undo history
char *ed_text(struct edit *e, size_t *n);              // malloc'ed, with the line ends of the file
int ed_load(struct edit *e, const char *path);         // 0, or -1 with errno (EILSEQ: not a text file)
int ed_save(struct edit *e, const char *path);
bool ed_dirty(const struct edit *e);
const char *ed_enc(const struct edit *e);                        // "UTF-8"
void ed_enc_menu(struct ui *u, struct edit *e, const char *id);  // opened with menu_open(u, id)
void ed_insert(struct edit *e, const char *s, int n);            // at all cursors, replaces the selections
char *ed_sel(struct edit *e);                                    // selected text or NULL
void ed_goto(struct edit *e, int line, int col);                 // from 0
void ed_undo(struct edit *e, bool redo);
void ed_diag(struct edit *e, int line, bool warn, const char *msg);  // marks a line; line -1 removes all marks
int ed_find(struct edit *e, int dir, bool from_start);  // selects the next match; returns the number of matches
int ed_replace(struct edit *e, bool all);
int ed_where(struct edit *e);  // which match is selected, from 1; 0 = none

enum {
    ED_UNDO = 1,
    ED_REDO,
    ED_CUT,
    ED_COPY,
    ED_PASTE,
    ED_ALL,
    ED_COMMENT,
    ED_DUP,
    ED_DELLINE,
    ED_UP,
    ED_DOWN,
    ED_NEXT,
    ED_INDENT,
    ED_OUTDENT,
    ED_UPPER,
    ED_LOWER,
    ED_SORT,
    ED_TRIM
};

void ed_do(struct ui *u, struct edit *e, int what);
// draws the text and handles mouse and keys; true when it was changed. To give it the keys: u->focus = ptr_id(u, e)
bool ed_view(struct ui *u, struct rect r, struct edit *e);
color hk_color(const struct scheme *s, int kind);

// one thing that a file defines, for the outline and the path above the text
struct sym {
    int l, end, ind, depth;
    char kind;  // f function, c class or type, m module or section, h heading, k key or rule, t note marked TODO
    char name[104];
};
int code_outline(struct edit *e, struct sym *o, int max);  // returns how many
