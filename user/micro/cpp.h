// SPDX-License-Identifier: GPL-3.0-or-later
// Micro C++: what its parts know of each other. cpp.c reads declarations and statements, cppexpr.c expressions;
// cpprun.c gives them their meaning; cpplib.c, cppcoll.c and cppmore.c are the library, prelude.cpp the part of it that
// is written in C++.
#pragma once
#include "micro.h"
#include "names.h"

#define C_SPACE  100  // cls->kind of a namespace
#define DCOLON   OP2(':', ':')
#define ELLIPSIS OP3('.', '.', '.')

// ---- names --------------------------------------------------------------------------------------
// N…: known to the library; TVAR: a template of a variable
enum { D_FIELD = 1, D_VAR, D_FUNC, D_CLASS, D_TYPE, D_SPACE, D_VALUE, D_CONCEPT, D_NTYPE, D_NFUNC, D_TVAR };

struct dcl {  // what a name means in a namespace, class or function
    struct sym *s;
    u8 kind, ntp, konst;
    struct dcl *next, *lnext;
    struct cls *in;
    struct param *tp;
    struct field *f;
    struct func *fn;
    struct cls *c;
    struct type *ty;
    struct node *x;
    val v;
};

// template parameters that can be seen; as: their names in the class
struct tps {
    struct param *tp;
    int n;
    struct tps *up;
    struct sym **as;
};

enum {
    SP_USER,
    SP_STD,
    SP_CHRONO,
    SP_RANGES,
    SP_VIEWS,
    SP_THREAD,
    SP_FS,
    SP_NUMBERS,
    SP_HOLDERS,
    SP_LITERALS,
    SP_REGEX,
    SP_OTHER
};

struct ccls {  // cls->lang: classes and namespaces
    struct {
        struct type *ty;
        struct cls *c;
        bool virt;
    } *bases;
    int nbases;
    // where the own fields of every class above are
    struct {
        struct cls *c;
        int off;
    } *parts;
    int nparts;
    struct func *copy, *move, *assign, *massign, *dtor;  // written by the program
    // using namespace; SP_…
    struct cls **uses;
    int nuses, space;
    // specialisations and the arguments they are for
    struct cls *general, *specs, *nextspec;
    struct type **sargs;
    int nsargs;
    struct param *stp;
    int nstp;
    struct node *where;
    struct cls **friends;
    // enumerations: type of the numbers; nown: parameters of its own, behind them those of the scopes around
    int etag, bits, nown;
    // loud: copies can be noticed; ends: so can the end; moved: somewhere it does not lie at the start of the object
    bool hasctor, poly, loud, moved, scoped, isunion, final, done, deleted, local, plain, cmp3, eq, ends, noagg, ptr;
    struct sym *ctor;
    // deduction guides; struct X : T...: the bases are in one field
    struct func *guides;
    bool packed;
    struct node **tfields;
    int ntf;
    // static members of the instances
    struct {
        struct type *t;
        val *v;
        struct tenv *te;
    } *inst;
    int ninst;
    struct field *var;  // a specialisation of a variable: its value
    // struct X : T: read again for every T, from here
    int from, key;
    bool mixin;
    int wide, dense;  // alignas(wide); dense: #pragma pack, packed
};

int pack_at(int line);
#define RAW(a) ((val *)adata(a))  // the elements of an array of whole values
#define CC(c)  ((struct ccls *)(c)->lang)

struct cfn {  // func->lang
    struct func *pool;
    struct type **xargs;
    int nx, at, end;
    struct tps *tps;
    struct type *cty;
    struct cls *scope;
    struct dcl *loc;
    bool noexc, rref, lref, priv, declared, friend_, isfinal, override, dflt;
    struct node *trail;
};

#define FN(f) ((struct cfn *)(f)->lang)
extern struct cls *CUR, *cpp_global, *cpp_std;
extern struct tps *TP;
extern struct dcl *LOC;
extern int no_gt;               // inside <…>: ">" is the end
extern int pack_seen;           // counts the names of parameter packs
extern struct node *last_pack;  // the last one that was read …
extern struct sym *last_tpack;  // … and the last one of types
extern struct type *t_auto;
struct dcl *find_in(struct cls *in, struct sym *s), *find_member(struct cls *c, struct sym *s),
    *find_space(struct cls *c, struct sym *s, int depth), *look_name(struct sym *s);
struct dcl *new_dcl(int kind, struct cls *in, struct sym *s);
struct dcl *std_dcl(struct cls *space, struct sym *s);
bool std_fn(struct sym *s);
struct func *pool_of(struct sym *s);  // all functions outside of classes with this name
struct cls *std_space(int sp);
bool var_visible(struct sym *s);
struct func *func_new(struct sym *s, int line);

// ---- types (cpp.c) ------------------------------------------------------------------------------
// type.mut: const; rval: &&; dep: it has to be resolved; boxed on TY_NAME: the member "name" of the type arg[0];
// TY_AUTO with size: decltype
struct type *mk_ptr(struct type *t), *mk_ref(struct type *t, bool rval),
    *mk_arr(struct type *t, struct node *size, i64 n), *mk_num(val v), *mk_const(struct type *t);
struct type *mk_name(struct sym *s, struct cls *c, struct type **a, int n);
// numbers as template arguments get the type of their parameter
void typed_nums(struct sym *s, struct cls *c, struct type **a, int n);
struct type *mk_member(struct type *t, struct sym *s);
bool type_start(int i), inside_of(struct cls *c);
struct type *type_id(void), *type_name(bool want), *type_prefix(void), *pointers(struct type *t);
void func_tail(struct func *fn, struct type *ret);
int returns_open(void);
void returns_close(int from);
struct type **targs(int *n);
bool targs_follow(int i);  // is this "<" the start of arguments?
int skip_bracket(int i);
struct var *cdeclare(struct sym *s, struct type *ty, bool byref);
struct node *block(void), *statement(void), *compound(void);
void params(struct func *fn);
void read_body(struct func *fn);
struct node *decl_stmt(bool *isdecl);
struct param *template_params(int *n, struct node **where);

struct spec {
    struct type *ty;
    struct node *con;
    u8 stat, konst, cexpr, virt, expl, tdef, frnd, ext, inl, mut, tl;
};

struct cls *class_def(int key, struct spec *sp), *class_again(struct cls *c, struct type *full);
void read_spec(struct spec *p);

// ---- expressions (cppexpr.c) --------------------------------------------------------------------
struct node *nd(int op);
struct node *expr(void), *assign_expr(void), *cond_expr(void), *brace_list(void),
    *call_args(int close, int *n, u8 *lin);
struct node *constraint(void);  // requires …
struct sym *operator_name(struct type **conv);
struct node *make_node(struct type *t, struct node *args, int n, bool braces, int line);
struct node *temp(struct node *n);
struct node *and_node(struct node *a, struct node *b);
void late_names(void);  // names that were not known when they were read
extern bool all_read;   // the whole program has been read

// ---- running (cpprun.c) -------------------------------------------------------------------------
#define RV    0x8000  // of a reference: it may be taken apart (std::move)
#define KONST 0x4000  // what it refers to is const
#define CLSID 0x3FFF  // 1 + number of the class that it was declared with
static inline u16 rflags(val r) { return r.k == AT_ENT ? (u16)r.n : r.x; }

static inline val rset(val r, u32 fl) {
    if (r.k == AT_ENT) r.n = fl;
    else r.x = (u16)fl;
    return r;
}

static inline val rv(val r) { return r.t == T_REF ? rset(r, rflags(r) | RV) : r; }
static inline val lv(val r) { return r.t == T_REF ? rset(r, rflags(r) & ~RV) : r; }
static inline bool is_rv(val r) { return r.t != T_REF || (rflags(r) & RV); }
static inline val ref_obj(val v) { return (val){ .t = T_REF, .k = AT_OBJ, .o = v.o }; }
#define DECAY(v) ((v).t == T_ARR && (v).a->h.flag == A_ARRAY)
extern int pack_i;  // which element of a pack is meant
extern struct node *call_site;
// more flags of arrays: {…}; std::queue; std::span; bitset; initializer_list
enum { A_BRACE = 20, A_QUEUE, A_SPAN, A_BITS, A_ILIST };
enum { M_LIST = 7 };                      // more kinds of maps: std::list
val pv(struct node *x, struct frame *f);  // a value or a reference, like place(); objects always come as references
// a new value of type t from v, which is copied, moved or taken over
val cpp_init(struct type *t, struct tenv *te, val v);
val cpp_make(struct type *t, struct tenv *te, val *a, int n, bool braces);  // T(a, b) and T{a, b}
val cpp_dflt(struct type *t, struct tenv *te);
val cpp_alloc(struct type *t, i64 n), cpp_put_at(val p, val v);  // room for values that do not exist yet; new (p) T
val cpp_own(val v);                                              // a temporary value gets an owner
val cpp_temp(val v);                                             // a value that ends with the expression
val cpp_take(val r);                                             // the value that r leads to, for somebody who keeps it
val cpp_moved(val v);                                            // a new value with the content of v
val construct(struct cls *c, struct tenv *te, val *a, int n, bool braces);
struct type *cpp_resolve(struct type *t, struct tenv *te);
struct type *cpp_type_of(val v), *decayed(struct type *t), *static_type(struct node *n, struct frame *f);
struct cls *cls_for(struct type *t, struct tenv **te);  // class and environment of an instance, with specialisations
struct tenv *te_part(struct tenv *te, struct cls *in, struct cls *c);  // the environment of the class c above in
struct tenv *te_find(struct tenv *te, struct cls *c);
int part_off(struct cls *c, struct cls *of);
int cpp_fit(val v, struct type *t, struct tenv *te);
bool cpp_ends(val v);  // does its end matter?
bool type_ends(struct type *t);
void cpp_assign(val to, val v);  // *to = v; v may be moved
void cpp_destroy(val v);
val cpp_oper2(int op, val a, val b);
bool cpp_oper(int op, val a, val b, val *r);
struct func *find_named(struct cls *c, struct sym *s, struct cls **in);
struct func *cpp_method(struct cls *c, val at, struct node *n, val *a, int k, bool *one);
val meth(val self, struct func *fn, val *a, int n);
val user_call(val o, struct sym *m, val *a, int n);  // a method of the program; NOVAL: there is none
bool has_method(val o, struct sym *m);
// calls something and cleans up behind it
val fcall(val fn, val *a, int n), fcall1(val fn, val a), fcall2(val fn, val a, val b);
val cpp_deref(val p);  // *p: a reference
val cpp_ptr(val r);    // &r
val ptr_to(val o, struct cls *c);
val cpp_trial(struct node *n, struct frame *f, bool *ok);  // tries an expression whose types may not fit
val run_static(struct node *n, struct frame *f, val **slot);
bool is_a(struct type *t, int id);  // the type std::id<…>
struct sym *op_sym(int op);
_Noreturn void bad_type(const char *f, ...);
val num_val(struct type *t);
i64 type_size(struct type *t, int *align), std_size(struct type *u, int *align);
// the same for a class, with the places of its fields
i64 cpp_layout(struct cls *c, struct tenv *te, i64 *at, int *align);
val cut_bits(val v, int bits);
enum { NEW_UNIT = 255 };  // bits of a field: int : 0
val zero_of(struct type *t);
val cpp_copy(val v), cpp_index(struct node *n, struct frame *f), cpp_exception(const char *cls, const char *msg);
extern bool sampling;                              // only a type is wanted: nothing is changed
extern val cpp_exc;                                // the exception that is being handled
val cpp_conv_op(val o, struct type *t, bool *ok);  // operator T()
// std::vector v{1, 2}: the arguments decide the type
val deduce_make(struct type *t, struct tenv *te, val *a, int n, bool braces);
val cpp_fun_of(struct func *fn);
void cpp_run_init(void);
extern struct func *cpp_main;
void global_ends(val *slot);  // to be destroyed at the end of the program
_Noreturn void cpp_exit(int code, bool ends);
_Noreturn void terminate_now(void);

// ---- the library --------------------------------------------------------------------------------
enum {
    R_NONE,
    R_STREAM,
    R_MANIP,
    R_UNIQUE,
    R_SHARED,
    R_WEAK,
    R_CTRL,
    R_OPT,
    R_VARIANT,
    R_ANY,
    R_EXPECT,
    R_RITER,
    R_INSERT,
    R_SITER,
    R_THREAD,
    R_MUTEX,
    R_LOCK,
    R_COND,
    R_ATOMIC,
    R_FUTURE,
    R_PROMISE,
    R_TASK,
    R_STATE,
    R_BIG,
    R_VARGS,
    R_DUR,
    R_TIME,
    R_RNG,
    R_DIST,
    R_REGEX,
    R_MATCH,
    R_TYPE,
    R_LATCH,
    R_SEM,
    R_ONCE,
    R_EXC,
    R_PATH,
    R_RITEM,
    R_VIEW,
    R_CTX,
    R_REND,
    R_SLICE,
    R_ORDER,
    R_STOP,
    R_NODE,
    R_HASHER,
    R_FILE,
    R_CLOCK,
    R_UNEXP,
    R_MVITER,
    R_RXIT,
    R_REFW,
    R_SUB,
    R_DIR
};

val cpp_std_call(int id, int space, val *a, int n, struct node *site, struct frame *f);  // std::name(…)
val std_method(val at, struct sym *s, val *a, int n, struct node *site);
val std_attr(val o, struct sym *s);
bool std_oper(int op, val a, val b, val *r);
val std_init(struct type *t, val v);  // like cpp_init, for the types of the library
val std_make(struct type *t, val *a, int n, bool braces);
int std_fit(val v, struct type *t);
val std_copy(val v), std_move(val v);
void std_assign(val to, val v, bool move);
void std_destroy(val v);
bool std_eq(val a, val b);
int std_cmp(val a, val b);
u64 std_hash(val v), cpp_hash(struct map *m, val k);  // cpp_hash: with the hasher of this table
struct type *std_type_of(val v);
void std_text(struct str *o, val v);
bool std_truth(val v);
val cpp_std_const(int id, int space);                                          // values with a name; NOVAL: none
struct type *std_typedef(int id, int space);                                   // int32_t …
struct type *std_member_type(struct type *t, struct sym *s, struct tenv *te);  // vector<T>::value_type
val std_static(struct type *t, struct sym *s, val *a, int n, bool call);       // numeric_limits<int>::max()
void std_init_tables(void);
bool std_trait(int id, struct type **t, int n, val *r);
struct type *std_type_fn(int id, struct type **t, int n);  // remove_reference_t<T> …; NULL: no such name
bool is_type_fn(int id), is_trait(int id);

val it_begin(val v), it_end(val v);  // iterators (cppcoll.c)
val it_get(val it), it_inc(val it, i64 n);
bool it_eq(val a, val b);
i64 it_diff(val a, val b);
bool arr_range(val a, val b, struct arr **r, u32 *from, u32 *to);  // two iterators into one array
val coll_new(struct type *t);
val coll_init(struct type *t, val v);
val coll_make(struct type *t, val *a, int n, bool braces);
val coll_method(val at, struct sym *s, val *a, int n, struct node *site);
val coll_call(int id, int space, val *a, int n, struct node *site, bool *ok);
bool coll_fit(val v, struct type *t);
void vpush(struct arr *a, val v);  // v: a reference, or a value that is taken over
struct type *cpp_elem_type(struct arr *a);
val cmp_of(struct type *t, int i);  // the i-th argument is a class that compares
val ent_ref(struct ent *e, bool key);
void vgrow(struct arr *a, u32 n);
struct ent *map_at(struct map *m, val k, bool make);
struct map *owner_of(struct ent *e);
val view_list(val v);  // everything a view gives, as an array
val cpp_view_of(val v), view_call(int id, val *a, int n, struct node *site), to_container(struct type *t, val range);
void one_block(struct arr *a);                  // the rows of an array of arrays lie behind each other
val cpp_slice(struct arr *a, u32 from, u32 n);  // a part of an array that belongs to somebody else
// undefined behaviour ends the program, with the reason
_Noreturn void misuse(const char *f, ...) __attribute__((format(printf, 1, 2)));
void cpp_end_object(val p);  // the destructor of an object in place
void drop_val(val v);        // its end, when that matters
bool loud_val(val v);        // can the program notice that it is copied or moved?
val arg_ref(val v), at_ref(struct arr *a, u32 i), lib_sample(struct type *t);
void verase(struct arr *a, u32 i, u32 k);
val functor_new(int id), closure_like(struct type *t);  // std::less …; something that can be called and has this type
int functor_id(val f);
bool less_val(val cmp, val a, val b);
void closure_seen(struct fun *f);
struct type *iter_type(struct ent *e);
bool is_range(val v);

// a range that can be read and written by number
struct rng {
    struct obj *o;
    u32 from;
    i64 n;
    bool rev;
    struct arr *refs;
    val first, last;
};

void rng_of(struct rng *r, val first, val last), rng_all(struct rng *r, val v), rng_put(struct rng *r, i64 i, val v);
val rng_ref(struct rng *r, i64 i), rng_get(struct rng *r, i64 i), rng_it(struct rng *r, i64 i);
val subrange_new(val a, val b), tuple_new(val *a, int n), pair_new(val a, val b);
// back_inserter …; reverse_iterator, move_iterator
val iter_new_insert(int how, val cont, val at), iter_wrap(int type, val a);
void insert_out(struct nat *it, val v);                    // *it = v, for the iterators that write
val cpp_nat_method(val at, struct sym *s, val *a, int n);  // iterators, subranges and nodes of maps
val coll_attr(val o, struct sym *s), coll_copy(val v, bool move);
void coll_assign(val to, val v, bool move);
bool coll_oper(int op, val a, val b, val *r);
int coll_fits(val v, struct type *t);
void swap_vals(val a, val b), put_raw(val p, val v);  // cppalgo.c
void heap_make(struct arr *a, val cmp), heap_push(struct arr *a, val cmp), heap_pop(struct arr *a, val cmp);

val cpp_str_method(val at, struct sym *s, val *a, int n, struct node *site);  // strings and streams (cpplib.c)
val cstr(struct str *s, u32 at);                                              // const char*
struct str *to_str(val v);  // the text of a string, a char pointer or an array of char
bool is_text(val v);
bool is_cstr(val v);
bool stream_put(struct nat *st, val v);
bool stream_get(struct nat *st, val to);
void stream_text(struct nat *st, const char *s, int n);
bool stream_ok(struct nat *st);
int stream_getc(struct nat *st), stream_peek(struct nat *st);
bool stream_line(struct nat *st, struct str *o, int delim);
val stream_method(val at, struct sym *s, val *a, int n, struct node *site);
val stream_make(struct type *t, val *a, int n);
void stream_close(struct nat *st);
void double_text(struct str *o, double d, int prec, int style, bool upper, bool point);  // style: 0 %g, 'f', 'e', 'a'
void streams_flush(void);
struct type *lib_type(int id, const char *s, struct type **a, int n);  // the type std::id<…>, or std::s<…>
struct type *call_targ(struct node *site, int i);                      // f<T>: the template argument i
val stream_std(int which);                                             // 0 cout, 1 cerr, 2 cin
static inline struct type *bare_type(struct type *t) { return t->k == TY_REF ? t->arg[0] : t; }
void put_bytes(val p, const u8 *b, i64 n);  // n bytes to where p points
bool a_row(val v);                          // is it an array inside of an array?
struct str *bytes_of(val p, i64 n);         // n bytes behind a pointer
extern struct field cpp_errno;              // errno of the program
extern val term_handler;                    // set_terminate

val more_call(int id, int space, val *a, int n, struct node *site, bool *ok);  // cppmore.c
val more_method(val at, struct sym *s, val *a, int n, struct node *site);
val more_make(struct type *t, val *a, int n, bool braces);
val more_static(struct type *t, struct sym *s, val *a, int n, bool call);
val more_get(val v), more_begin(val v, bool end), more_attr(val o, struct sym *s);
val more_copy(val v, bool move);
void more_assign(val to, val v, bool move);
int more_fits(val v, struct type *t);
bool more_eq(val a, val b), more_truth(val v);
int more_cmp(val a, val b);
u64 more_hash(val v);
val more_number(val v, struct type *t);  // to a plain number; NOVAL: that is not possible
val opt_new(val v);                      // std::optional with v; NIL: empty
bool regex_step(struct nat *it);         // the next match; false: there is none
struct type *common_duration(struct type *a, struct type *b);
val c_tm(int id, val *a, int n);  // <ctime>
void tm_text(struct str *o, val tm, const char *f);
bool tm_read(struct nat *st, val tm, const char *f);
bool more_oper(int op, val a, val b, val *r);
void more_text(struct str *o, val v);
void more_destroy(val v);
val format_text(struct str *o, const char *f, int len, val *a, int n);
struct type *more_type(val v);
val shared_new(struct type *t, val ptr, val deleter);
i64 dur_ns(val d), time_left(val t);            // chrono (cpptext.c): nanoseconds; those until a point of time
u64 rnd_span(val g), rnd_upto(val g, u64 top);  // max - min of a generator; 0 ... top, every number equally often
struct str *sub_text(struct nat *m);            // the text of a part of a regex match
val dur_new(struct type *t, val count);
bool dur_text(struct str *o, val v);
val type_info(struct type *t);
const char *mangled(struct type *t);
extern const char cpp_prelude[], cpp_prelude_end[];
