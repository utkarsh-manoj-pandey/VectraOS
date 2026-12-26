// SPDX-License-Identifier: GPL-3.0-or-later
// Inside the library of Micro Java: javalib.c (classes, objects, exceptions), javacoll.c (collections, streams),
// javatext.c (numbers, text, files).
#pragma once
#include "micro.h"
#include "names.h"
#include "java.h"

// type of a T_NAT
enum {
    J_OUT,
    J_ERR,
    J_IN,
    J_LOCALE,
    J_RUNTIME,
    J_SCANNER,
    J_READER,
    J_WRITER,
    J_VIEW,
    J_PATTERN,
    J_MATCHER,
    J_PATH,
    J_BIG
};

enum { S_ITER, S_OBJ, S_INT, S_LONG, S_DBL };  // flag of an iterator: which kind of stream it is
enum { A_FIXED = 8 };                          // flag of an array: Arrays.asList(), its elements can only be set
#define ARG(i) ((i32)to_i(a[i]))

static inline val box(val v) {
    if (v.t <= T_FLT && v.t != T_NIL) v.k = 1;
    return v;
}

static inline val list_new(void) { return vA(arr_new(A_LIST, 0, 0)); }
static inline val map_val(int kind, bool set) { return vobj(T_MAP, map_new(kind, set)); }
static inline val self_text(val v) { return vS(text_of(v)); }

// javalib.c
struct cls *j_class(const char *name);  // a class of the prelude
struct type *j_type(const char *name);
struct func *j_user_method(struct cls *c, int id, int np);
val j_native_base(struct inst *in);                           // class X extends ArrayList<…>: the list inside
val j_static(const char *cls, const char *m, val *a, int n);  // calls a method that is written in Java
u64 j_random(void);
u32 j_ident(struct obj *o);
val j_nat(int type);  // System.out and other objects that exist once

// javacoll.c
val j_as_list(val v);  // any collection as an array of values
val j_map_iter(val m, int mode);
val j_stream(struct iter *it, int kind);
val j_stream_method(val self, struct sym *m, val *a, int n);
val j_list_method(val self, struct sym *m, val *a, int n);
val j_map_method(val self, struct sym *m, val *a, int n, struct inst *owner);
val j_view_method(struct nat *v, struct sym *m, val *a, int n);
val j_coll_static(int cls, struct sym *m, val *a, int n);
val j_coll_new(int cls, val *a, int n);
struct arr *j_view_list(struct nat *v);

// javatext.c
val j_num_static(int tag, struct sym *m, val *a, int n);
val j_text_static(int cls, struct sym *m, val *a, int n);
val j_text_new(int cls, val *a, int n);
val j_str_method(val self, struct sym *m, val *a, int n);
val j_nat_method(struct nat *w, struct sym *m, val *a, int n);
val j_big_int(i64 v);
u32 j_big_hash(struct nat *b);
int j_big_cmp(struct nat *a, struct nat *b);
u32 j_big_hash(struct nat *b);
void j_big_text(struct str *o, struct nat *a, int radix);
void j_dbl_text(struct str *o, double d, bool f);
val j_case(struct str *s, bool up);
struct str *j_str_arg(val v);
