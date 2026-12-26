// SPDX-License-Identifier: GPL-3.0-or-later
// What the parts of Micro Rust share: rust.c reads the source, rustlink.c finds out what names mean and which types
// numbers get, rustrun.c walks the tree, rustlib.c and rustcoll.c are the library, rustfmt.c is println! and its
// family, prelude.rs is library in Rust.
//
// Values: "&x" is the value of x itself (an alias), "&mut x" is a T_REF to the place. Box is transparent. String and
// &str are the same kind of value. Whole numbers without a known type stay "open" (T_INT) until they meet one that has
// a type. When a program looks at the end of life of its values (Drop, reference counts, locks), "raii" is on:
// variables are cleaned up, and an alias carries LENT.
#pragma once
#include "micro.h"
#include "names.h"

#define POS(t)   ((t)->line | MIN((t)->col, 2000) << 20)  // line and column in one number, for messages
#define LENT     1                                        // x of a value: borrowed, somebody else owns it
#define GUARD    2  // x of a T_REF: a lock or a borrow that ends with it (n = 1: shared)
#define SCOPE_OP OP2(':', ':')
#define ARROW_OP OP2('-', '>')
#define FAT_OP   OP2('=', '>')

// ---- names --------------------------------------------------------------------------------------
enum { D_FN = 1, D_CLS, D_MOD, D_CONST, D_USE, D_TYPE, D_STD, D_PARAM, D_ASSOC };

struct item {
    struct item *next;
    struct sym *name;
    int kind;
    void *p;
    struct rpath *path;
    struct type *ty;
    struct generics *g;
    struct rmod *in;
    u8 busy, glob;
};

struct rmod {
    struct sym *name;
    struct rmod *up;
    struct item *items;
    bool block;
};

// self: <T as Trait>::name
struct rpath {
    int n, pos;
    struct sym *s[10];
    struct type **ga[10];
    int nga[10];
    struct type *self, *as;
    struct rmod *m;
    struct generics *g;
    bool root;
};

// the type parameters that can be seen, and what Self is
struct generics {
    struct generics *up;
    struct param *tp;
    int n;
    struct type *self;
    struct cls *trait;
};

// shape: 0 unit, 1 tuple, 2 with names; u: what the program says about ==, {} and so on
struct rcls {
    struct cls *c;
    i64 disc;
    struct node *discx;
    u8 shape, wrap, dflt, special;
    struct item *assoc;
    struct generics *g;
    struct type **bounds;
    int nb;
    struct func *u[16];
    bool looked;
};

enum {
    U_EQ,
    U_CMP,
    U_PCMP,
    U_HASH,
    U_DISPLAY,
    U_DEBUG,
    U_DROP,
    U_CLONE,
    U_NEXT,
    U_BACK,
    U_DEREF,
    U_DEREFM,
    U_DEFAULT,
    U_INTOITER,
    U_COUNT
};

struct func *user_fn(struct cls *c, int which);

// types as they are written
struct rfn {
    struct type **pty, *ret, *self, *traitty;
    struct generics *g;
    struct node *pre;
    struct rmod *m;
    u8 selfmut, main;
    int nga;
};

// what is written at a call: f::<T>(), Type::<T>::f()
struct rcall {
    struct type **ga;
    int nga;
    struct type *self, *hint;
};

// hex: {:x?}
struct fspec {
    u32 fill;
    char align, ty, hex;
    u8 plus, alt, zero;
    int width, prec;
};

struct fpiece {
    const char *lit;
    int nlit, arg, warg, parg;
    struct fspec s;
};

struct rfmt {
    struct fpiece *p;
    int n;
};

enum {
    F_FORMAT,
    F_PRINT,
    F_PRINTLN,
    F_EPRINT,
    F_EPRINTLN,
    F_WRITE,
    F_WRITELN,
    F_PANIC,
    F_UNREACHABLE,
    F_TODO,
    F_UNIMPL
};

enum { AS_EQ = 1, AS_NE, AS_TRUE, AS_MATCHES, AS_DBG };  // q of E_ASSERT
enum { DV_DEBUG = 1, DV_CLONE = 2, DV_COPY = 4, DV_EQ = 8, DV_ORD = 16, DV_HASH = 32, DV_DEFAULT = 64 };

struct impl {
    struct impl *next;
    struct type *target, *trait;
    struct generics *g;
    struct rmod *m;
    struct func *fns;
    struct item *assoc;
    int pos;
};

extern struct rmod *root, *stdmod;
extern struct generics *G;
extern struct impl *impls;
extern struct type **rtypes;
extern struct func **rfns;
extern int nrtypes, nrfns;
extern struct type *ty_str, *ty_auto;  // String and &str; "_"
extern struct cls *C_opt, *C_some, *C_none, *C_res, *C_ok, *C_err, *C_ordering, *C_any, *C_reverse, *C_display,
    *C_debug, *C_fmterr, *C_cow;
// q of E_SCALL: a function of the library, a method of a trait, T::f(), T::NAME
enum { SC_STD, SC_TRAIT, SC_DYN, SC_CONST };
#define RC(cl) ((struct rcls *)(cl)->lang)
#define RF(fn) ((struct rfn *)(fn)->lang)
void rust_parse(void);
struct item *add_item(struct rmod *m, struct sym *s, int kind, void *p);
struct cls *rclass(struct sym *s, int kind);
struct type *path_type(struct rpath *p);
struct type *tyname(int id, int n, struct type *a, struct type *b);  // a type of the library
struct node *fmt_node(int q, struct tok *t, struct node *args, struct sym **names, int nargs);
struct item *find_item(struct rmod *m, struct sym *s, bool up, bool value);
struct cls *type_class(struct type *t);  // where methods for this type are kept (also i32, String, Vec …)
struct cls *kind_class(int id);
struct type *strip(struct type *t);  // without &
struct type *elem_type(struct type *t);
void link_all(void);
struct func *trait_method(struct cls *c, struct sym *trait, struct sym *name);  // the method that belongs to this trait
bool has_trait(struct cls *c, struct cls *trait);
struct type *assoc_type(struct cls *c, struct sym *s);
struct func *rust_main(void);
const char *module_path(struct rmod *m);

// ---- running ------------------------------------------------------------------------------------
bool pmatch(struct node *p, val v, val *home, struct frame *f);
val own(val v);  // what a by-value use gives: small Copy objects are copied
val rclone(val v);
bool std_known(int parent, int name);
val std_call(int parent, int name, struct node *n, val *a, int k, struct rcall *rc);
val std_const(int parent, int name);  // NOVAL: there is none
val rust_method(val self, struct sym *m, val *a, int n, struct node *site);
val rust_conv(val v, struct type *t, struct tenv *te);
val rust_dflt(struct type *t, struct tenv *te);
val rust_from(val v, struct type *t);         // T::from(v)
val parse_as(struct str *s, struct type *t);  // Result
val collect_as(val it, struct type *t);
val some(val x);
val none(void);
val ok(val x);
val err(val x);
val opt(bool there, val x);
val wrap1(struct cls *c, val x);            // an object with one field
val order(int c);                           // Less, Equal, Greater
val unit_of(struct cls *c);                 // the one object of a class without fields
val lib_make(const char *cls, int n, ...);  // an object of a class in prelude.rs
val lib_enum(const char *cls, const char *variant);
bool char_is(int id, u32 c);                                             // char::is_alphabetic and its family
val num_common(val v, struct sym *m, val *a, int n, struct node *site);  // what every value has: clone, cmp, into …
val call_assoc(struct func *fn, struct type *self, val *a, int n);       // T::f(…) for a type that is known now
val unshare(val v, val o);                 // the only object with this content, stored in the place v
val range_end(struct iter *r, bool last);  // the start or the end of a range
void fmt_escape(struct str *o, const char *s, int n, char q);
void rust_drop_nat(struct nat *n);  // the end of a sender or a receiver
bool rust_recv(struct nat *ch, val *x);
const char *rust_thread_name(void);
val rust_iter(val v);
val rust_panic(const char *msg);
u64 hash_finish(struct nat *h);
void hash_into(val v, val hasher);
extern bool rust_panicking;   // the stack is being cleaned up
bool is_some(val v, val *x);  // Some(x) or Ok(x)
val lend(val v);
val deref(val v);      // *v
val inner(val v);      // through Rc, guards and the like, down to the value itself
val inner_ref(val v);  // the same as a reference
void bind_var(val *slot, val v);
bool droppable(val v);
val own_str(val at);  // the string at a place, ready to be changed
val lib_get(val o, const char *field);
struct item *rust_assoc(struct type *t, struct sym *s);
int rcmp(val a, val b);
bool req(val a, val b);
_Noreturn void rpanic(const char *f, ...) __attribute__((format(printf, 1, 2)));
void fmt_val(struct str *o, val v, const struct fspec *s);
void fmt_run(struct str *o, struct rfmt *r, val *a, int n);
extern bool fmt_bad;  // a fmt() of the program gave Err
val fmt_method(val self, struct sym *m, val *a, int n, struct node *site);
val fmt_call(val v, int ty, val f);  // v.fmt(f)
val ok_unit(void);                   // Ok(())
bool derives(struct cls *c, int what);
val lent(val v);  // lend(), when it matters
u64 rust_hash(val v);
val iter_lent(val v);               // iter(): the elements stay where they are
struct type *here(struct type *t);  // with the type parameters of the running function
void rust_set_hook(val h);
struct cls *lib_cls(const char *s);
val fmt_dest(struct str *o, const struct fspec *s);
struct str *fmt_str(val v, char ty);  // as {} or {:?} show it
void fmt_pad(struct str *o, const char *s, int n, const struct fspec *f, char dflt);
val big_new(__int128 x, int tag);  // i128 and u128
bool is_big(val v);
__int128 big_of(val v);
struct cls *class_of_val(val v, struct sym *m);  // the class with methods for this kind of value, or NULL
bool val_is(val v, struct type *t);              // downcast_ref
int rust_fit(val v, struct type *t, struct tenv *te);
struct type *rust_type_of(val v);
_Noreturn void no_method(struct node *site, struct sym *m, val self);
val iter_method(val self, struct sym *m, val *a, int n, struct node *site);
val nat_method(val at, struct sym *m, val *a, int n, struct node *site);
val num_method(val self, struct sym *m, val *a, int n, struct node *site);
val str_method(val at, struct sym *m, val *a, int n, struct node *site);
val vec_method(val at, struct sym *m, val *a, int n, struct node *site);
val map_method(val at, struct sym *m, val *a, int n, struct node *site);
val opt_method(val at, struct sym *m, val *a, int n, struct node *site);
val index_range(val a, val r, bool take);           // a[r]
bool range_of(val r, u64 len, u64 *from, u64 *to);  // the numbers of a range, checked against a length
val range_new(val a, val b, int kind);              // kind: 1 a start, 2 an end, 4 the end is included
val call0(val fn);
bool consumes(struct sym *m);  // a method of the library that takes its object by value
void rust_release(val g);
val elem_conv(struct arr *a, val v);
extern u8 rust_raii_locks;

enum {
    R_RC = 1,
    R_WEAK,
    R_CELL,
    R_REFCELL,
    R_MUTEX,
    R_RWLOCK,
    R_FMT,
    R_STDIN,
    R_STDOUT,
    R_STDERR,
    R_HANDLE,
    R_SENDER,
    R_RECEIVER,
    R_BIG,
    R_ONCE,
    R_ATOMIC,
    R_ENTRY,
    R_FILE,
    R_SCOPE,
    R_CONDVAR,
    R_DEBUGB,
    R_THREAD,
    R_LAZY,
    R_HASHER,
    R_READER,
    R_CHANNEL,
    R_BARRIER,
    R_INSTANT,
    R_PANIC,
    R_TYPEID
};
