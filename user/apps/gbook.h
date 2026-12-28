// SPDX-License-Identifier: GPL-3.0-or-later
// The text of Vectra System Guide, for the app of that name and for the assistant. tools/mkguide.py describes the file.
#pragma once
#include "apps.h"

struct entry {
    const char *name, *kind, *what, *use;  // kind: "" a program, or shell, code, apps, topic, system, users, disks
    char **line;                           // the rest; the halves of a line are strings of their own: see second()
    int n, group;
};

struct book {
    struct entry *e;
    int n, ngroups;
    const char *group[16];
    int first[17];  // where a group begins
};

struct hit {
    int entry, line;  // line: a task ("> …") that fits, or -1
    float score;
};

const struct book *book_open(void);         // NULL when the file is missing
int book_index(const char *name, int n);    // of an entry, n = letters of the name, -1: all; -1 when there is none
const char *second(const char *line);       // what stands after the tab, "" when there is nothing
bool line_is(const char *line, char kind);  // '$' and '>' with or without "!"
const char *line_text(const char *line);    // without the mark at the beginning
int book_find(const char *words, struct hit *out, int max);  // the best first

struct part {  // of a command line
    char text[96];
    char what[256];
    int entry;  // when it is a command, else -1
    int kind;   // 0 a command, 1 an option, 2 something given to it, 3 what joins commands, 4 unknown
};

bool looks_like_command(const char *s);                    // and not like a question
int explain(const char *line, struct part *out, int max);  // what every part of it means
bool dangerous(const char *line, char *why, int size);     // it could destroy something: say so before it is typed
