// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Documents, between its files: viewer.c (the window, the pages, the tools) and viewmore.c (what is beside the
// pages, their order, the dialogs)
#pragma once
#include "pdfview.h"
#include "pdfnav.h"
#include "edit.h"

enum {
    TL_SELECT,
    TL_HAND,
    TL_MARK,
    TL_UNDER,
    TL_STRIKE,
    TL_PEN,
    TL_LINE,
    TL_ARROW,
    TL_BOX,
    TL_OVAL,
    TL_TEXT,
    TL_NOTE,
    TL_RETYPE,
    TL_PICTURE,
    TL_SIGN,
    TL_STAMP,
    TL_ERASE,
    NTL
};
enum { SIDE_NONE, SIDE_PAGES, SIDE_MARKS, SIDE_NOTES, SIDE_FOUND };
enum {
    ASK_NONE,
    ASK_FACTS,
    ASK_LOCK,
    ASK_EXPORT,
    ASK_BAND,
    ASK_WATER,
    ASK_SIGN,
    ASK_STAMP,
    ASK_CLOSE,
    ASK_OWNER,
    ASK_NAME
};
enum { FIT_NOT, FIT_WIDTH, FIT_PAGE };

struct vinfo {  // what is on a page besides its contents
    int src, num;
    u32 news, seen;
    struct pnote *n;
    struct pfield *f;
    struct plink *l;
    int nn, nf, nl;
    float m[6], back[6], w, h;  // units of the page -> points as shown, and back
    int turn;
};

struct viewer {
    struct pdoc *e;
    struct win *win;
    char path[PATH_MAX], name[256], made_from[PATH_MAX];  // path: "" for a document that has no file yet
    struct vpage {
        float w, h, x, y;  // points; the place in the long sheet of paper, in units of the window
    } *pg;
    int npg, cur, cols, cover, fit, side, last_side, look, tool, ask, nlabel;
    u32 news;
    float z, wide, tall, sx, side_w;  // z: units of the window for one point
    struct scroll sc;
    struct rect view;
    bool editing, organise, showing, finding, exact, whole, leaving, tint;
    int page_note, note;  // the note that is chosen, its object; 0: none
    struct plabel *label;
    struct task job;
    const char *job_name;
    char query[200], author[60];
    struct picker pick;
    int pick_for;
    void (*after)(void);  // when a file has been written
};
extern struct viewer VW;
enum { FOR_OPEN, FOR_SAVE, FOR_COPY, FOR_INSERT, FOR_PICTURE, FOR_EXPORT, FOR_PART, FOR_FILE, FOR_ATTACHED };

// viewer.c
struct vinfo *vw_info(int page);         // NULL: not now
void vw_keep(void);                      // writes the preferences
bool vw_may(int what);                   // false, and says so, when the author of the file does not allow it
void vw_did(int page);                   // something was changed there, -1: anywhere
void vw_refresh(void);                   // the list of pages is another one
void vw_go(int page, float x, float y);  // y < 0: the top of the page
void vw_open(const char *path);
void vw_save(const char *path, const struct pmade *how, bool main_);
void vw_note(int page, int num);  // chooses a note
void vw_insert(const char *path, int at);
const char *vw_label(int page);
void vw_pick(int what, const char *title, const char *exts, bool save, const char *name);
void vw_leave(void);                                         // the document is closed, the start page appears
struct rect vw_rect(const struct vinfo *f, const float *r);  // units of the page -> points as shown
void vw_rgb(struct text *t, const char *key, u32 rgb);
void vw_tool(int tool);
bool vw_new(float w, float h);  // an empty document
int vw_where(int page);         // where a page of the first file is now, -1: gone
void vw_visit(int hit);         // goes to a place where the words were found
int vw_found(void);             // the last one of them
void vw_close(bool save);       // the window is to be closed

// viewmore.c
void vw_side(struct ui *u, struct rect r);
void vw_side_reset(void);
void vw_organise(struct ui *u, struct rect r);
void vw_card(struct ui *u, struct rect view);  // about the note that is chosen
void vw_card_take(void);                       // the text of the note gets the keys
void vw_dialogs(struct ui *u);
void vw_export(const char *dir);
void vw_lock_save(const char *path);  // a protected or smaller copy
void vw_part_save(const char *path);  // the pages that are chosen
void vw_attached(const char *path);
struct vsign {
    float w, h;
    int n;
    struct {
        float x, y;
    } *p;  // x < 0: the pen is lifted
};
const struct vsign *vw_sign(void);  // the signature that is in use, NULL: none
const char *vw_stamp(void);
int vw_range(const char *s, int *list, int most);  // "1-3, 7": how many pages, from 0; 0: not understood
extern const char *const VW_KIND[][3];             // name in the file, name for people, icon
