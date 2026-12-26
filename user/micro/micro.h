// SPDX-License-Identifier: GPL-3.0-or-later
// Micro Java, Micro C++ and Micro Rust: one small interpreter with three front ends. A program is parsed into a tree,
// names are looked up once, and the tree is walked. Values carry their type at run time; declared types convert what is
// stored.
#pragma once
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;

#define LEN(a)      (int)(sizeof(a) / sizeof((a)[0]))
#define MIN(a, b)   ((a) < (b) ? (a) : (b))
#define MAX(a, b)   ((a) > (b) ? (a) : (b))
#define NOINLINE    __attribute__((noinline))
#define LIKELY(x)   __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

// ---- values -------------------------------------------------------------------------------------
enum tag {
    T_NIL,
    T_BOOL,
    T_CHAR,
    T_I8,
    T_I16,
    T_I32,
    T_I64,
    T_U8,
    T_U16,
    T_U32,
    T_U64,
    T_INT,  // Rust: a whole number whose type is still open
    T_F32,
    T_F64,
    T_FLT,  // FLT: the same for fractions
    T_STR,
    T_OBJ,
    T_ARR,
    T_MAP,
    T_FUN,
    T_NAT,
    T_IT,
    T_ENT,  // in the heap
    T_REF,  // a reference: the language follows it by itself
    T_PTR,  // a pointer: a value of its own
    T_TYPE,
    T_TAGS
};

// k of a reference or pointer: one value; element n of an array or string; a whole object; an entry of a map
enum { AT_SLOT, AT_ELEM, AT_OBJ, AT_ENT };

typedef struct val {
    u8 t, k;  // k of a Java number: 1 = it is an object (Integer), not a plain int
    u16 x;    // C++: number of the enumeration; pointer: 1 = made by new
    u32 n;
    union {
        i64 i;
        u64 u;
        double d;
        struct obj *o;
        struct str *s;
        struct inst *in;
        struct arr *a;
        struct map *m;
        struct fun *f;
        struct nat *na;
        struct iter *it;
        struct ent *e;
        struct val *p;
        struct type *ty;
    };
} val;

#define NILV      ((val){ 0 })
#define IS_INT(v) ((v).t >= T_CHAR && (v).t <= T_INT)
#define IS_FLT(v) ((v).t >= T_F32 && (v).t <= T_FLT)
#define IS_NUM(v) ((v).t >= T_CHAR && (v).t <= T_FLT)
static inline val mk(int t, i64 i) { return (val){ .t = t, .i = i }; }
static inline val vbool(bool b) { return (val){ .t = T_BOOL, .i = b }; }
static inline val vint(i64 i) { return (val){ .t = T_I32, .i = (i32)i }; }
static inline val vlong(i64 i) { return (val){ .t = T_I64, .i = i }; }
static inline val vsize(u64 i) { return (val){ .t = T_U64, .u = i }; }
static inline val vdbl(double d) { return (val){ .t = T_F64, .d = d }; }
static inline val vobj(int t, void *o) { return (val){ .t = t, .o = o }; }

// ---- heap ---------------------------------------------------------------------------------------
enum { K_FREE, K_STR, K_BUF, K_ARR, K_MAP, K_ENT, K_INST, K_FUN, K_NAT, K_IT };

struct obj {
    u8 kind, mark, flag, ek;
    u32 id;
};

// ascii: 0 no, 1 yes, 2 unknown; flag 1: a text buffer (StringBuilder)
struct str {
    struct obj h;
    u32 len, cap, hash;
    u8 ascii;
    char *s;
    struct buf *b;
    char in[];
};

struct buf {
    struct obj h;
    u32 n;
    u8 data[] __attribute__((aligned(16)));
};

// flag of an array: grows; fixed; tuple; Java's ArrayDeque; C++ parameter pack; cannot be changed; Stack; PriorityQueue
enum { A_LIST, A_ARRAY, A_TUPLE, A_DEQUE, A_PACK, A_CONST, A_STACK, A_HEAP };

// h.ek: tag of the packed elements, 0: whole values; ty: type of the whole container
struct arr {
    struct obj h;
    u32 n, off, cap, mod;
    struct buf *b;
    struct type *ty;
    val cmp;
};

// h.flag: number of ups; hash tables of Java: up[0] is the next one in the bucket; C++: the last one is the map
struct ent {
    struct obj h;
    u64 hash;
    val k, v;
    struct ent *next, *prev, *up[];
};

enum { M_HASH, M_LINKED, M_TREE };

struct map {
    struct obj h;
    u8 kind, set, multi, fixed, order;
    u32 n, nb, mod, want;
    struct buf *b;
    struct ent *head, *tail, *top;
    val cmp, dflt;
    struct type *ty;
};

struct inst {
    struct obj h;
    struct cls *c;
    struct tenv *te;
    val f[];
};

// a closure, or a function of the library
struct fun {
    struct obj h;
    struct func *fn;
    val self;
    val (*nat)(struct fun *me, val *a, int n);
    struct cls *iface;
    struct tenv *te;
    int m, ncap;
    val cap[];
};

// other objects of the libraries
struct nat {
    struct obj h;
    int type;
    i64 i, j;
    double x;
    val a, b, c;
    void *p;
    struct type *ty;
};

// mode: what comes out of maps and arrays; all: C++: the list that begin() and end() of a view belong to
struct iter {
    struct obj h;
    u8 kind, done, peeked, mode, used;
    u32 mod;
    i64 i, n, step;
    val src, fn, x, peek, all;
    struct ent *e;
};

enum { B_DATA, B_VALS, B_PTRS };  // h.ek of a buffer: what the collector finds in it
void *gc_new(int kind, size_t size);
extern bool gc_off;
extern u64 gc_bytes, gc_limit;
void out_of_memory(void);

// ---- names --------------------------------------------------------------------------------------
// each name exists once; id: number in NAMES
struct sym {
    int id, len;
    struct sym *next;
    val *lit;
    char s[];
};

struct sym *intern(const char *s, int n);
struct sym *internf(const char *f, ...);
struct sym *known_name(int id);  // N_vector -> "vector"

// ---- types, functions, classes ------------------------------------------------------------------
// NUM: a number as template argument
enum { TY_AUTO, TY_PRIM, TY_NAME, TY_PTR, TY_REF, TY_ARR, TY_FN, TY_TUPLE, TY_VOID, TY_NUM };

struct type {
    // dep: contains a type parameter; from: the class it is written in
    u8 k, tag, mut, rval, dep, pack, boxed;
    int narg;
    struct sym *name;
    struct type **arg;
    struct node *size;
    struct cls *c;
    i64 num;
    struct cls *from;
    // te, inst: C++: the instance of a class template; ends: 2 = the end of its objects can be noticed, 1 = not
    struct type *hnext;
    u32 hash;
    struct tenv *te;
    struct cls *inst;
    u8 ends;
};

// what the type parameters stand for
struct tenv {
    struct tenv *up;
    struct type *self;
    struct tenv *hnext;
    int n;
    struct {
        struct sym *name;
        struct type *ty;
    } e[];
};

struct param {
    struct sym *name;
    struct type *ty;
    struct node *def, *pat;
    u8 byref, pack, mut, tag;
    int slot;
};

struct capture {
    int from, to;
    u8 byref, fromcap;
    struct sym *s;
    struct node *init;
};

struct func {
    struct sym *name, *trait;
    struct cls *c;
    struct param *ps;
    int np, nreq, nslots, line, id, ntp, ncap;
    struct node *body, *inits;
    struct type *ret;
    struct func *next;
    struct param *tp;
    struct capture *cap;
    val (*nat)(val self, val *a, int n);
    u8 stat, abstr, vari, ctor, retref, selfref, isconst, gen, expr, deleted, dflt, compact, virt, deep, isself, lib,
        linked, dtor, noself, isexpl;
    struct node *where;
    struct tenv *te;
    void *lang;
};

struct field {
    struct sym *name;
    struct type *ty;
    struct node *init;
    u8 stat, isconst, busy, priv, bits, dep;
    val sv;
    struct cls *c;
    int line;
};

enum { C_CLASS, C_IFACE, C_ENUM, C_RECORD, C_VARIANT, C_BUILTIN };

struct cls {
    struct sym *name, *full;
    int kind, nf, ns, nifs, id, line, ntp, nconsts, ncaps, own;
    struct cls *super, *outer, **ifs;
    struct type **ift, *superty, *self;
    struct field *f, *s;
    struct func *m;
    struct param *tp;
    struct node *sinit, *iinit, *init;
    val *consts, *proto;
    u8 state, abstr, inner, copy, local, sealed, tuple, dtor, unnamed, heavy, lib, stat, ready, open;
    u32 derive;
    struct capture *caps;
    struct fctx *ctx;
    void *lang;
    struct func *here;
    struct {
        struct sym *s;
        struct func *f;
        int n;
        bool one;
    } cache[32];
    struct cls *spec, *next;
};

struct func *find_method(struct cls *c, struct sym *s);  // the first of the functions with this name
// the one that fits the arguments; one: always the same
struct func *pick_method(struct cls *c, struct sym *s, val *a, int n, struct tenv *te, bool *one);
struct func *pick(struct func *list, val *a, int n, struct tenv *te, bool *one);
int field_index(struct cls *c, struct sym *s);
struct field *find_static(struct cls *c, struct sym *s);
bool is_sub(struct cls *c, struct cls *of);
struct cls *new_class(struct sym *s, int kind);
struct func *new_func(struct sym *s, int line);
struct field *add_field(struct cls *c, struct sym *s, struct type *ty, bool stat, int line);
void add_method(struct cls *c, struct func *fn);
void finish_class(struct cls *c);  // fields of the parent in front, table of the first values
extern struct cls **classes;
extern int nclasses;

// ---- the tree -----------------------------------------------------------------------------------
// clang-format off
#define NODES(X) \
    X(NOP) X(CONST) X(LOCAL) X(LREF) X(CAP) X(NAME) X(OUTER) X(THIS) X(TFIELD) X(SFIELD) X(FIELD) X(ARROW) X(INDEX) \
    X(TYPEREF) X(FUNCREF) X(CALL) X(METHOD) X(SUPER) X(NEW) X(MAKE) X(SCALL) X(INIT) X(LAMBDA) X(MREF) \
    X(ADD) X(SUB) X(MUL) X(DIV) X(MOD) X(BAND) X(BOR) X(BXOR) X(SHL) X(SHR) X(USHR) X(LT) X(LE) X(GT) X(GE) X(EQ) \
    X(NE) X(CMP3) X(NEG) X(POS) X(NOT) X(BNOT) X(AND) X(OR) X(COND) X(COMMA) \
    X(SET) X(OPSET) X(INCPRE) X(DECPRE) X(INCPOST) X(DECPOST) X(CAST) X(CONV) X(ISA) X(ADDR) X(DEREF) X(COPY) X(MOVE) \
    X(ARRAY) X(LIST) X(NEWARR) X(TUPLE) X(REPEAT) X(RANGE) X(STRUCT) X(FMT) X(TRY) X(LET) X(MATCH) X(EXPAND) X(FOLD) \
    X(BLOCK) X(BODY) X(SEQ) X(EXPR) X(DECL) X(DECLN) X(IF) X(WHILE) X(DO) X(FOR) X(EACH) X(LOOP) X(RETURN) X(BREAK) \
    X(CONTINUE) X(THROW) X(CATCH) X(SWITCH) X(CASE) X(LABEL) X(YIELD) X(DELETE) X(SIZEOF) X(LOCALCLASS) X(ASSERT) \
    X(SYNC) \
    X(PBIND) X(PCONST) X(PRANGE) X(PTUPLE) X(PSTRUCT) X(PSLICE) X(POR) X(PREST) X(PANY) X(PREF) X(PTYPE) X(ARM) \
    X(SETN) X(DEEPB) X(TEMP) X(OWNERS) \
    X(PACK) X(MFIELD) X(TSTATIC) X(STATIC) X(TPARAM) X(TRAIT) X(REQ) X(GOTO) X(LABELS) X(MPTR) X(MACCESS) X(CTOR) \
    X(TYPEID) X(SVAL) X(BRETURN) X(IFC)

// clang-format on
enum {
#define X(n) E_##n,
    NODES(X)
#undef X
        E_COUNT
};

struct node {
    u16 op;
    u8 jumps, q, w, lin;
    int line, slot, col;
    struct node *a, *b, *c, *d, *next;
    struct sym *s;
    struct type *ty;
    val v;
    void *p, *p2;
};

struct node *mknode(int op, int line);

struct frame {
    val *fp, self;
    struct func *fn;
    struct fun *clo;
    struct tenv *te;
    struct frame *up;
    int ctl, line, nclean;
    struct sym *label;
    val ret;
    jmp_buf *deep, *loop;
};

enum { CTL_NONE, CTL_BREAK, CTL_CONTINUE, CTL_RETURN, CTL_YIELD };
extern struct frame *F;
extern val *SP, *stack_lo, *stack_hi;
extern enum language_id { JAVA, CPP, RUST } lang;
#define NOVAL ((val){ .t = T_TAGS })  // "there is no such method or field"

val ev(struct node *n, struct frame *f);
val place(struct node *n, struct frame *f);  // a reference to where the value lives, or the value when it lives nowhere
val call_func(struct func *fn, val self, val *a, int n, struct fun *clo, struct node *site);
val call_val(val fn, val *a, int n);  // anything that can be called
val call1(val fn, val a);
val call2(val fn, val a, val b);
val call_method(val self, struct sym *m, val *a, int n, struct node *site);
val call_name(val self, const char *m, val *a, int n);
// NullPointerException, with the reason
_Noreturn void java_null(struct node *what, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
extern struct node *pick_args;
int java_fit_as(struct type *s, val v, struct type *t);  // like fit, for an argument that is declared as s
// the declared type of an expression, NULL: not known
struct type *java_static_type(struct node *n), *java_arg_type(struct node *x);
_Noreturn void java_null_number(struct node *n, int tag);  // null where a number is needed
void java_array_check(struct arr *a, val v);               // ArrayStoreException
const char *java_class_name(val v);
bool java_is_big(val v);  // BigInteger, BigDecimal: they can be formatted like numbers
bool java_is_decimal(val v);
val new_object(struct cls *c, struct tenv *te, val *a, int n, struct node *site);
struct inst *new_inst(struct cls *c, struct tenv *te);
val call_body(struct node *body, struct func *fn, val self, struct tenv *te);  // initialisers of classes and globals
struct type *resolve(struct type *t, struct tenv *te);  // parameters replaced by what they stand for
struct type *hashed(struct type *t);                    // the one type that is written like this
struct tenv *tenv_get(struct tenv *up, struct type *self, struct param *tp, struct type **ty, int n);
val conv(val v, struct type *t, struct tenv *te);
val defval(struct type *t, struct tenv *te);
struct type *type_of(val v);
const char *type_str(struct type *t);
val copy_val(val v);
void assign(val to, val v);  // overwrites an object in place
void destroy(val v);
extern bool raii;

extern struct clean {
    val *slot, v;
} *cleans;

extern int nclean;
void clean_add(val *slot, val v);
void clean_to(int n);
void clean_keep(int n, val r);  // the same, but r stays alive
val load(val ref);
void store(val ref, val v);
void put(val *p, val v);  // stores into a variable, which keeps its type
bool beside(val *r, struct arr *w);
val obj_val(struct obj *o);

static inline val follow(val v) {
    while (v.t == T_REF) v = load(v);
    return v;
}

static inline val ref_slot(val *p) { return (val){ .t = T_REF, .k = AT_SLOT, .p = p }; }
static inline val ref_elem(void *o, u32 i) { return (val){ .t = T_REF, .k = AT_ELEM, .n = i, .o = o }; }
static inline val ref_ent(struct ent *e) { return (val){ .t = T_REF, .k = AT_ENT, .e = e }; }
val arith(int op, val a, val b);
val compare(int op, val a, val b);
val unary(int op, val a);
val cast_num(val v, int tag);
int run_block(struct node *list, struct frame *f);

struct handler {
    jmp_buf jb;
    struct handler *up;
    struct frame *f;
    val *sp, exc;
    int nclean;
};

extern struct handler *H;
_Noreturn void throw_val(val e);
_Noreturn void throw_new(const char *cls, const char *f, ...);  // an error of the program while it runs
_Noreturn void bad_element(struct arr *a, val i);               // the index is outside of the array
_Noreturn void die(const char *f, ...);                         // a message, and the end
int cur_line(void);
void stack_full(void);
extern jmp_buf *trying;  // C++: where the end of something that is only tried leads to
extern int quiet;        // … while nothing is printed
extern char *c_limit;    // the stack of C must not grow below
extern int capclean;
void *gc_base(void *set);        // where the stack of C begins
void start_vm(int (*fn)(void));  // runs fn on a big stack of its own

// ---- threads of the program (thread.c) ----------------------------------------------------------
extern int budget, nthreads;  // loops count down; at 0 another thread gets its turn
void thr_new(void (*body)(val arg), val arg, bool daemon);
val thr_arg(void);                       // what the running thread was started with
bool thr_block(const void *on, i64 ns);  // waits for thr_wake(on) or some time (< 0: no end); false: the time was over
int thr_wake(const void *on, int n);
void thr_yield(void);
bool thr_stop(val arg, bool main);  // ends the wait of a thread …
bool thr_stopped(void);             // … which sees it here
int thr_state(val arg);             // 0: runs, 1: waits, 2: waits for some time, 3: has ended
void thr_daemon(bool on);
void thr_finish(void);  // waits for all other threads
void thr_mark(void (*range)(const void *, const void *));
void lock_enter(const void *o);
bool lock_try(const void *o);
bool lock_leave(const void *o);
int lock_held(const void *o);
int lock_wait(const void *o, const void *on, i64 ns);

// ---- strings, arrays, maps ----------------------------------------------------------------------
extern u8 tag_size[];
struct str *str_new(const char *s, int n);
struct str *str_room(int cap);
void str_add(struct str *s, const char *t, int n);
void str_ch(struct str *s, u32 cp);
void str_fmt(struct str *s, const char *f, ...);
bool str_ascii(struct str *s);
int str_units(struct str *s);  // length in UTF-16 units (Java)
u32 str_unit(struct str *s, int i);
struct str *str_sub(struct str *s, int from, int to);  // units
val vstr(const char *s);
val vstrn(const char *s, int n);
val vstrf(const char *f, ...);
static inline val vS(struct str *s) { return (val){ .t = T_STR, .s = s }; }
int utf8_put(char *o, u32 c);
u32 utf8_get(const char **s, const char *end);
struct arr *arr_new(int flag, int ek, u32 n);
val aget(const struct arr *a, u32 i);
void aset(struct arr *a, u32 i, val v);
void apush(struct arr *a, val v);
void ainsert(struct arr *a, u32 i, val v);
void adel(struct arr *a, u32 i, u32 n);
void areserve(struct arr *a, u32 n);
void afront(struct arr *a, val v);
void arepack(struct arr *a, int ek);

static inline void *adata(const struct arr *a) {
    return a->b ? a->b->data + (size_t)a->off * (a->h.ek ? tag_size[a->h.ek] : sizeof(val)) : NULL;
}

struct arr *aslice(struct arr *a, u32 i, u32 n);  // a view of a part
struct arr *acopy(const struct arr *a);
static inline val vA(struct arr *a) { return (val){ .t = T_ARR, .a = a }; }
struct map *map_new(int kind, bool set);
struct ent *map_find(struct map *m, val k);
enum { ORD_HASHMAP, ORD_CONCURRENT, ORD_HASHTABLE };            // Java: which class decides the order of the entries
void map_early(struct map *m);                                  // Java: HashMap.merge and compute grow first …
extern bool map_ahead;                                          // … and put a new entry in front of the others
struct ent *map_put(struct map *m, val k, val v, bool *isnew);  // keeps the old value when the key is there
void map_del(struct map *m, struct ent *e);
void map_room(struct map *m, u32 nb);  // hash tables: number of buckets
void map_clear(struct map *m);
struct ent *map_first(const struct map *m);
struct ent *map_last(const struct map *m);
struct ent *map_next(const struct map *m, struct ent *e);
struct ent *map_prev(const struct map *m, struct ent *e);
struct ent *map_bound(struct map *m, val k, bool after);  // tree: the first entry >= k, or > k
struct map *map_copy(struct map *m);
int cmp_val(val a, val b);
bool eq_val(val a, val b);
u64 hash_val(val v);
void sort_vals(val *v, int n, val cmp);
void sort_arr(struct arr *a, u32 from, u32 to, val cmp);
bool before(val cmp, val a, val b);  // a comes before b; cmp: a function or nothing
int order_of(val v);                 // result of a comparison as a number
struct nat *nat_new(int type);
struct fun *fun_nat(val (*fn)(struct fun *, val *, int), int m, val self);

// ---- numbers and text ---------------------------------------------------------------------------
// returns the number of digits; the value is d.ddd * 10^exp10
int shortest(double d, bool f32, char *digits, int *exp10);
int fixed_half_up(char *o, double d, bool f32, int prec);  // the way of Java: rounds the shortest digits
void commas(char *s);
double to_d(val v);
i64 to_i(val v);
bool truthy(val v);
void to_text(struct str *o, val v);  // as the language prints it
struct str *text_of(val v);
void fmt_c(struct str *o, const char *f, val *a, int n);  // printf and String.format

// ---- output, errors, start ----------------------------------------------------------------------
void out(const char *s, int n);
void out_flush(void);
void err_out(const char *s, int n);
bool read_line(struct str *s);  // false at the end; without the line feed
int read_char(void);
void unread_char(void);
int peek_char(void);
_Noreturn void leave(int code);
_Noreturn void syntax_error(int line, int col, const char *f, ...);
void *mem(size_t n);  // zeroed, never freed
extern const char *file_name, *source;
extern char **prog_argv;
extern int prog_argc;

// ---- reading the source -------------------------------------------------------------------------
enum { TK_END, TK_NAME, TK_NUM, TK_STR, TK_CHAR, TK_OP, TK_LIFE };

// id: number of the name, or up to three characters of a sign
struct tok {
    u8 t, spc, raw, byte, bol;
    int line, col, id, len;
    struct sym *s;
    const char *p;
    val v;
};

extern struct tok *T;  // all of the source; the current one is T[at]
extern int at, ntok;
void lex(const char *src);
void preprocess(void);
void names_init(void);
#define OP1(a)       (a)
#define OP2(a, b)    ((a) | (b) << 8)
#define OP3(a, b, c) ((a) | (b) << 8 | (c) << 16)
static inline bool isop(int o) { return T[at].t == TK_OP && T[at].id == o; }
static inline bool isopat(int i, int o) { return T[i].t == TK_OP && T[i].id == o; }
static inline bool isname(int id) { return T[at].t == TK_NAME && T[at].id == id; }
static inline bool isnameat(int i, int id) { return T[i].t == TK_NAME && T[i].id == id; }
bool accept(int o);
bool acceptn(int id);
void expect(int o);
struct sym *expect_name(void);
_Noreturn void unexpected(const char *what);

// variables while parsing
struct var {
    struct sym *s;
    int slot, line, uid;
    u8 byref, isconst, changed, captured, pack;
    struct type *ty;
};

struct fctx {  // mode of captures: 0 by value, 1 by reference; closed: nothing is captured; edge: a class in between
    struct fctx *up;
    struct func *fn;
    struct cls *edge;
    int nv, ncv, slots, max, mode;
    bool closed;
    struct var v[600], cv[80];
    struct capture caps[80];
};

extern struct fctx *C;
void fctx_push(struct fctx *c, struct func *fn);
void fctx_pop(void);
int declare(struct sym *s, struct type *ty, bool byref);
struct var *lookup(struct sym *s, bool *cap);    // also in the functions around, then it is captured
struct node *var_node(struct sym *s, int line);  // NULL when it is no local variable
struct node *bin(int op, struct node *a, struct node *b, int line);
struct node *konst(val v, int line);
struct type *mktype(int k);
struct type *prim(int tag);
struct type *named(struct sym *s);

// ---- what each language brings ------------------------------------------------------------------
struct language {
    const char *name, *title, *ext, *help;
    void (*parse)(void);  // builds classes and functions from the tokens
    int (*run)(void);
    val (*ev)(struct node *n, struct frame *f);  // nodes that only this language has
    val (*place)(struct node *n, struct frame *f);
    val (*method)(val self, struct sym *m, val *a, int n, struct node *site);  // methods of the library
    val (*attr)(val self, struct sym *m);                                      // fields of library objects
    val (*conv)(val v, struct type *t, struct tenv *te);                       // to a type with a name
    val (*dflt)(struct type *t, struct tenv *te);  // first value of a variable of such a type
    // how well an argument fits a parameter: 0 exactly, -1 not at all
    int (*fit)(val v, struct type *t, struct tenv *te);
    bool (*oper)(int op, val a, val b, val *r);  // operators on objects
    bool (*truth)(val v);
    void (*text)(struct str *o, val v);
    int (*cmp)(val a, val b);
    bool (*eq)(val a, val b);
    u64 (*hash)(val v);
    struct tenv *(*bind)(struct func *fn, val self, val *a, int n, struct node *site);  // type parameters of a call
    struct type *(*type_of)(val v);
    void (*uncaught)(val e);
    void (*destroy)(val v);
    void (*overflow)(void);  // the stack is full
};

extern const struct language *L, java, cpp, rust;
val rust_scoped(struct node *n, struct frame *f);  // if and while, when the end of a value matters
val rust_same(struct node *n, val r, int i);       // a method gave its own object, which was a temporary value
void rust_escape(val r, val *fp, val *end);        // a closure leaves the function whose variables it uses
// what a method of Rust gets as its object: at is the place, v the value in it
val pass_self(struct func *fn, val at, val v);
val rust_self(struct node *n, struct func *fn, val at, val self, struct frame *f);
val rust_consume(struct node *n, val at, struct frame *f);
val rust_take_out(struct node *n, val v, struct frame *f);
void rust_assign_var(val *p, val v, struct frame *f);
struct type *rust_param(struct func *fn, int i);  // a parameter as it is written

// iterators, shared by the streams of Java and by Rust
enum {
    I_ARR,
    I_MAP,
    I_CHARS,
    I_BYTES,
    I_RANGE,
    I_ONCE,
    I_USER,
    I_MAPF,
    I_FILTER,
    I_ENUM,
    I_ZIP,
    I_TAKE,
    I_SKIP,
    I_STEP,
    I_CHAIN,
    I_TAKEW,
    I_SKIPW,
    I_FLAT,
    I_PEEK,
    I_SCAN,
    I_CYCLE,
    I_WINDOW,
    I_CHUNK,
    I_INSPECT,
    I_FROMFN,
    I_SUCC,
    I_LINES,
    I_FILTERMAP,
    I_CHARIDX,
    I_MAPW,
    I_REV,
    I_JLIST,
    I_RECV,
    I_REPEAT,
    I_CHUNKX,
    I_CPP
};

enum { IT_VAL, IT_REF, IT_ENT, IT_KEY, IT_VALUE, IT_PAIR, IT_PAIRREF, IT_VALREF };  // modes
struct iter *iter_new(int kind, val src, val fn);
bool iter_next(struct iter *it, val *v);
bool iter_back(struct iter *it, val *v);  // from the other end
i64 iter_len(struct iter *it);            // -1: unknown
val iter_of(val v, int mode);
struct iter *iter_copy(struct iter *it);
struct arr *iter_list(val src);  // everything that comes, as a list
static inline val vI(struct iter *it) { return (val){ .t = T_IT, .it = it }; }
val pair(val a, val b);  // a tuple of two
