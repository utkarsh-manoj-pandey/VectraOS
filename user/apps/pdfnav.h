// SPDX-License-Identifier: GPL-3.0-or-later
// Finding the way in a PDF file: its table of contents, links, names of pages, files that are attached (pdfnav.c)
#pragma once
#include "pdfin.h"

struct pplace {
    int page;    // -1: nowhere in this file
    float x, y;  // in points from the upper left corner of the page as it is shown; y < 0: the whole page
};
void pd_matrix(const struct pdpage *p, float *m);  // units of the page -> points as shown
bool pd_dest(struct pdfin *d, const struct obj *o, struct pplace *p);

struct pmark {  // a line of the table of contents
    char *title;
    int level;
    struct pplace to;
    char *url;
    bool bold, italic, kids, open;
};
int pd_outline(struct pdfin *d, struct pmark **l);  // how many; free with pd_marks_free()
void pd_marks_free(struct pmark *l, int n);

struct plink {
    float r[4];  // in units of the page
    struct pplace to;
    char *url;
};
int pd_links(struct pdfin *d, int page, struct plink **l);
void pd_links_free(struct plink *l, int n);

struct plabel {
    int from, start;
    char style, before[24];
};
int pd_labels(struct pdfin *d, struct plabel **l);  // 0: the pages are just counted
void pd_label(const struct plabel *l, int n, int page, char *b, int size);

struct pfile {
    char *name;
    int num;  // of the stream
    i64 size;
};
int pd_files(struct pdfin *d, struct pfile **l);
void pd_files_free(struct pfile *l, int n);
