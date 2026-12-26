// SPDX-License-Identifier: GPL-3.0-or-later
// Between the language (java.c) and the library (javalib.c) of Micro Java.
#pragma once
extern struct sym *S_init, *S_name, *S_ordinal, *S_super;
extern struct cls *java_main;
int java_box_tag(int id);
const char *java_box_name(int tag);  // Integer
const char *java_box_full(int tag);  // java.lang.Integer
const char *java_full_name(struct sym *s);
const char *java_class_name(val v);
struct cls *java_find_class(struct cls *from, struct sym *s);
bool java_known(struct sym *s);  // a class of the library that is not written in Java
val java_new(struct cls *c, val *a, int n, struct node *site);
val java_make(struct sym *c, struct type *t, val *a, int n, struct node *site);
val java_array(struct type *elem, int n);
val java_static(struct sym *c, struct sym *m, val *a, int n, struct node *site);
val java_static_field(struct sym *c, struct sym *s);
val java_enum_static(struct cls *c, struct sym *m, val *a, int n);
void java_class_init(struct cls *c);
bool java_isa(val v, struct type *t);
val java_exception(const char *name, const char *msg);
val java_method(val self, struct sym *m, val *a, int n, struct node *site);
val java_object_method(val self, struct sym *m, val *a, int n, struct node *site, bool super);
val java_attr(val self, struct sym *m);
val java_literal(struct str *s);
bool java_oper(int op, val a, val b, val *r);
void java_text(struct str *o, val v);
int java_cmp(val a, val b);
bool java_eq(val a, val b);
u64 java_hash(val v);
struct type *java_type_of(val v);
void java_uncaught(val e);
_Noreturn void java_bad_cast(val v, struct type *t);
const void *java_lock(val v);  // the lock of an object
