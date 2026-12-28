// SPDX-License-Identifier: GPL-3.0-or-later
// What Writer, Sheets and Slides have in common around a document: opening, saving, recent files, copies for the case
// that the computer goes off, the start page with templates and the questions before something is lost. One document
// per process.
#pragma once
#include "rich.h"
#include "apps.h"

struct office {
    // "writer", "Writer", "document", "docx", all it opens, all it saves
    const char *app, *title, *what, *ext, *reads, *writes;
    const char *kinds;  // for the dialog that saves: "docx Word document|…"
    // templates; ratio: height / width of the pictures
    int ntmpl;
    const char *(*tmpl)(int i);
    float ratio;
    void (*preview)(struct ui *u, struct rect r, int i);
    // 0 or -1; load leaves the open document alone when it fails
    void (*fresh)(int tmpl);
    int (*load)(const char *path, char *err, int n), (*store)(const char *path, char *err, int n),
        (*pdf)(const char *path);
    // loss: what the file contained that would be lost, "" = nothing; poor: what the type of the file has no place for
    // (may be NULL)
    void (*saved)(bool yes);
    bool (*dirty)(void);
    u32 (*rev)(void);
    const char *(*loss)(void);
    const char *(*poor)(const char *path);
    void (*suggest)(char *b, int n);
    void (*picked)(int what, const char *path);
    // state
    char path[PATH_MAX], name[256];
    bool start, asked_loss, close_ask, loss_ask, take_focus;
    int close_after;
    struct picker pick;
    int pick_for;
    double changed_at, kept_at;
    u32 kept_rev;
    struct win *win;
    struct scroll sc;
};

extern struct office *O;
// what the three apps say about themselves, for the common start page (officehome.c)
const struct office *office_writer(void), *office_sheets(void), *office_slides(void);
enum { PICK_OPEN, PICK_SAVE, PICK_EXPORT, PICK_OTHER };  // from PICK_OTHER on: the app's own, see picked()
enum { OF_NONE, OF_MENU, OF_SAVE, OF_UNDO, OF_REDO, OF_PDF };

int of_main(struct office *o, int argc, char **argv, void (*frame)(struct ui *, void *));  // opens the window and runs
void of_new(int tmpl);                                                                     // in this window
void of_new_window(void);  // Ctrl+N: here when nothing is lost, else a new window
bool of_open(const char *path);
void of_open_any(const char *path);                           // here or in a new window
void of_pick(int what, const char *title, const char *exts);  // title, exts: only for PICK_OTHER
bool of_save(void);                                           // false: a question is open, or it did not work
void of_home(void);
int of_bar(struct ui *u, struct rect *b, bool undo, bool redo);  // buttons and the name in the title bar
void of_start(struct ui *u, struct rect r);
void of_warn(struct ui *u, struct rect *r);  // "This file contains …" above the document
void of_keep(struct ui *u);                  // the copy, now and then
bool of_blocked(void);                       // one of the questions below is open
void of_end(struct ui *u);                   // the questions, messages, dropped files; last in the frame function
// the bar below the toolbar; false: closed
bool find_fields(
    struct ui *u, struct rect *r, char *find, int fsize, char *repl, int rsize, bool *cased, int matches, int *what);
enum { FIND_TYPED = 1, FIND_NEXT, FIND_PREV, FIND_CASE, FIND_ONE, FIND_ALL };
