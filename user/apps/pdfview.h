// SPDX-License-Identifier: GPL-3.0-or-later
// Pages of PDF files in a window (pdfview.c): a second thread paints them, what is on the screen is kept in small
// packed strips, and the same thread looks for words. One document at a time.
#pragma once
#include "pdfedit.h"

enum { PV_PLAIN, PV_NIGHT, PV_SEPIA };

void pv_open(struct pdoc *e);  // NULL: no document any more; waits until the painter has let go of the old one
// Around everything that touches the document outside of these functions. The painter stops at once
void pv_hold(void);
void pv_go(void);
void pv_lock(void);  // the same from another thread
void pv_unlock(void);
void pv_change(int page);  // this page looks different now, -1: all of them
void pv_look(int look);

// in a frame: pv_begin(), then the pages, the most important ones first, then pv_end()
void pv_begin(void);
// the page with its upper left corner at x, y, which should be a whole pixel of the screen; dots: pixels for one point
void pv_draw(struct canvas *c, float x, float y, int page, float dots);
void pv_size(float w, float h, float dots, int *pw, int *ph);  // how many pixels a page of w x h points has
void pv_soon(int page, float dots);                            // paint it when there is time
struct ptext *pv_text(int page);      // its letters, NULL: not ready yet; valid until the next frame
struct ptext *pv_text_now(int page);  // waits for them; also valid until the next frame
bool pv_busy(void);                   // something that was drawn was not ready yet
void pv_end(struct ui *u);

struct phit {
    int page, a, b;
    char *line;    // the words around it
    int from, to;  // the place in there
};
void pv_find(const char *words, bool whole, bool exact, int from);  // "": stop
int pv_hits(const struct phit **l, bool *done);                     // valid until the next frame
size_t pv_bytes(void);                                              // for tests: what the packed pages take
