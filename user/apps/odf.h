// SPDX-License-Identifier: GPL-3.0-or-later
// The packages of the OpenDocument formats (odt, ods, odp), what writing them has in common (odf.c).
#pragma once
#include "rich.h"

struct odf {
    struct zipw *z;
    struct str body, sty, man, fonts;  // contents, automatic styles, list of files, declared fonts
    struct str master;                 // automatic styles that belong to styles.xml
    char **key;                        // the styles that exist already
    int *num, nkey, ckey, count;
    char font[64][48];
    int nfont, npic;
    const void *pic[1024];
    bool in_master;  // new automatic styles go to styles.xml
};

void odf_open(struct odf *o, const char *type);
// an automatic style: its name, valid until the next 8 calls; inner: all below <style:style …>; more: further
// attributes
const char *odf_style(
    struct odf *o, const char *prefix, const char *family, const char *parent, const char *inner, const char *more);
const char *odf_list(struct odf *o, const char *inner);  // an automatic list style; inner: its levels
const char *odf_font(struct odf *o, const char *name);   // declares it
const char *odf_pic(struct odf *o, const u8 *data, size_t n, const char *ext);  // "Pictures/3.png"
void odf_xml(struct odf *o, const char *name, struct str *s);                   // a part, packed; empties s
void odf_file(struct odf *o, const char *name, const char *type, const void *b, size_t n, bool pack);
void odf_head(struct str *s, const char *root);  // <?xml …?><office:ROOT with all name spaces
void odf_meta(struct odf *o, const char *title, const char *author);
int odf_save(struct odf *o, const char *path);       // frees everything
void odf_span(struct str *o, const char *s, int n);  // text with <text:s/>, tabs and line ends
void odf_look(struct odf *f, struct str *o, const struct rdoc *d, struct cattr a, struct cattr b,
    bool full);  // attributes of text-properties
void odf_para(
    struct str *o, const struct pattr *a, const struct pattr *b, bool full);  // attributes of paragraph-properties
void odf_tabs(struct str *o, const struct pattr *a);                          // what stands in it, "/>" without tabs
void odf_number(struct str *o, const struct pattr *a, bool head);             // attributes of a list level with numbers
double odf_len(const char *v, double other);                                  // "2.5cm" in points

int odt_save(struct rdoc *d, const char *path);
struct book;
int ods_save(struct book *b, const char *path);
struct chart;
struct chart *odf_chart(
    struct book *b, struct zipf *z, const struct xn *frame);  // of a text or a slide: b gets the data
struct chart *ods_chart(struct book *b, struct zipf *z, int sh,
    const struct xn *frame);  // x, y as in the file; NULL: no chart, or one with its data elsewhere
void ods_view(struct book *b, struct zipf *z);
void odf_chart_out(struct odf *f, struct book *b, const struct chart *k, int id,
    u32 ink);  // "Object <id>" for a text or a slide, with its data; ink: of the texts
struct deck;
int odp_save(struct deck *d, const char *path);
struct pict;
float pic_inch(const struct pict *p);  // dots per inch that a picture asks for, or 96
int odp_load(struct deck *d, struct zipf *z, char *err, int en);
