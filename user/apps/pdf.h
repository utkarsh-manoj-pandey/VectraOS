// SPDX-License-Identifier: GPL-3.0-or-later
// Writes PDF files. A page is an ordinary canvas (one unit = one point), so everything that can be drawn on the screen
// can be exported: text stays text (fonts are embedded, reduced to the letters in use), shapes stay shapes.
#pragma once
#include "apps.h"
struct pdf;
struct pdf *pdf_new(const char *title);
struct canvas *pdf_page(struct pdf *d, float w, float h);             // starts a page
void pdf_link(struct pdf *d, struct rect r, const char *url);         // on the current page
void pdf_goto(struct pdf *d, struct rect r, int page, float y);       // a link inside the document, pages from 0
void pdf_mark(struct pdf *d, int level, const char *title, float y);  // an entry of the outline, on the current page
int pdf_save(struct pdf *d, const char *path);                        // 0 or -1 with errno; frees d
