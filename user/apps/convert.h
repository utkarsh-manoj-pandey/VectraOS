// SPDX-License-Identifier: GPL-3.0-or-later
// Turns documents into documents of another kind (convert.c). A file is read into one of three forms (text: struct
// rdoc, table: struct book, slides: struct deck; PDF files with pdfdoc.c), goes over into the form of the wanted kind,
// and is written there. converter.c is the app and the command line around it.
#pragma once
#include "deck.h"

enum { CG_NONE, CG_TEXT, CG_TABLE, CG_SLIDES, CG_PDF, CG_PICTURE };  // what a file is
enum {
    CK_PDF,
    CK_DOCX,
    CK_ODT,
    CK_RTF,
    CK_EPUB,
    CK_HTML,
    CK_MD,
    CK_TXT,
    CK_XLSX,
    CK_ODS,
    CK_CSV,
    CK_TSV,
    CK_PPTX,
    CK_ODP,
    CK_PNG,
    CK_JPG,
    CK_WEBP,
    CK_TIFF,
    CK_GIF,
    CK_BMP,
    NCK
};
struct ckind {
    const char *ext, *name, *also;  // also: other words for it
    int group;
};
extern const struct ckind CKIND[NCK];
int ck_of(const char *word);  // "docx", ".DOCX", "word"; -1

struct cvopt {
    bool alone;    // every table on a sheet of its own, without the text around it
    bool notes;    // the notes of slides too
    bool exact;    // PDF: pages look as they are, texts lie in boxes at their places (slides), or pages are pictures
    bool one;      // all files become one
    int from, to;  // pages of a PDF file, from 1; 0: all
    int dpi;       // of pictures, 0: 150
    int quality;   // of JPEG pictures, 0: 88
    int design;    // of new slides
    int paper;     // for pictures: 0 A4, 1 as large as the picture, 2 US Letter
    char pw[128];  // of a PDF file
};

u8 *png_of(struct image *m, size_t *n);  // the file of a picture that was drawn; frees m
u8 *chart_png(struct book *b, const struct chart *k, float w, float h, size_t *n);  // points

struct tcell {  // a cell of a table that knows its edges but not its column; join: belongs to the one on its left
    int row;
    float x0, x1;
    bool join;
};
void tbl_grid(struct rdoc *d, u32 id, const struct tcell *c, int n);  // sorted by row; docfmt.c

int cv_group(const char *path);         // by its contents; CG_NONE: nothing that can be read
const char *cv_what(const char *path);  // "Word document", static buffer
bool cv_can(int group, int kind);       // there is something to gain
// 0, or -1 with a reason. out: the file, or for pictures of several pages the pattern of their names. made: the files
// that were written, one on each line; notes: what was left out, one on each line
int cv_run(char *const *in, int n, const char *out, int kind, const struct cvopt *o, struct str *made,
    struct str *notes, char *err, int en);
extern void (*cv_tell)(float part, const char *what);
void cv_part(float part);  // 0..1 of the current step

// pdfhub.c: what is on the pages of a PDF file
enum { PD_PICTURES = 1, PD_TABLES = 2 };  // the pictures too; words next to each other are more likely a table
struct rdoc *pdf_doc(const char *path, const struct cvopt *o, int what, char *err, int n);
struct deck *pdf_deck(const char *path, const struct cvopt *o, char *err, int n);
int pdf_pages(const char *path, const struct cvopt *o, const char *out, int kind, struct str *made, char *err,
    int n);  // as pictures
int pdf_join(char *const *in, int n, const char *out, const struct cvopt *o, char *err,
    int en);                                                             // the pages of all files as one file
void cv_note(const char *f, ...) __attribute__((format(printf, 1, 2)));  // something is left out

// plain.c
int md_save(struct rdoc *d, const char *path);  // pictures go into a folder next to it
int txt_save(struct rdoc *d, const char *path);
int text_cols(const char *s, int n);            // columns that a text takes on a terminal
u8 *pic_png(const u8 *b, size_t n, size_t *m);  // any picture as PNG
// textout.c
int rtf_save(struct rdoc *d, const char *path);
int epub_save(struct rdoc *d, const char *path);
int epub_load(struct rdoc *d, struct zipf *z, char *err, int en);
// olddoc.c, oldxls.c, oldppt.c: files of Office 97 to 2003
struct ole;
int doc97_load(struct rdoc *d, const u8 *b, size_t n, char *err, int en);
struct zipf *doc97_parts(
    const u8 *b, size_t n, void **keep, char *err, int en);  // as the parts of a .docx file; doc97_shut() after that
void doc97_shut(void *keep);
int xls97_load(struct book *b, const u8 *f, size_t n, char *err, int en);
int ppt97_load(struct deck *d, const u8 *b, size_t n, char *err, int en);
struct zipf;
int pptx_load(struct deck *d, struct zipf *z, char *err, int en);
int docx_load(struct rdoc *d, struct zipf *z, char *err, int en);  // docfmt.c
// webbook.c: files that call themselves .xls and are an XML table or a web page
bool x2003_is(const char *s, size_t n);
int x2003_load(struct book *b, const char *s, size_t n, char *err, int en);
bool web_is(const char *s, size_t n);  // a page with a table
int web_load(struct book *b, const char *path, char *err, int en);
void doc_cells(struct book *b, struct rdoc *d, bool alone);  // a text in an empty book, everything below each other
int ole_kind(const u8 *b, size_t n);                         // CG_TEXT, CG_TABLE, CG_SLIDES or CG_NONE
