// SPDX-License-Identifier: GPL-3.0-or-later
// Reads JSON: js_read() makes a tree of a text that it changes (the strings stay where they are, without their
// escapes).
#pragma once
#include <stdbool.h>
#include <stddef.h>
enum { JS_NULL, JS_FALSE, JS_TRUE, JS_NUM, JS_STR, JS_LIST, JS_OBJ };
struct js {
    int type, n;          // n: how many are in it
    const char *key, *s;  // s: a string
    double num;
    struct js *first, *next;
};
struct js *js_read(char *text);                                 // NULL when it is broken
void js_free(struct js *root);                                  // only what js_read() returned
const struct js *js_get(const struct js *o, const char *path);  // "address.city", "0.lat"; NULL when it is not there
const char *js_str(const struct js *o, const char *path);       // "" when it is no string
double js_num(const struct js *o, const char *path);            // also of strings with a number; 0
