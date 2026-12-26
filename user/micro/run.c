// SPDX-License-Identifier: GPL-3.0-or-later
// Walks the tree of a program: what the three languages have in common. Everything else is asked of the language
// (struct language).
#include "micro.h"
#include "names.h"
#include <pthread.h>
#include <sys/mman.h>

enum language_id lang;
const struct language *L;
struct frame *F;
struct handler *H;
val *SP, *stack_lo, *stack_hi;
struct cls **classes;
int nclasses, nclean;
bool raii;
struct clean *cleans;
int capclean;
char *c_limit;

// what Micro C++ does in its own way (cpprun.c)
val cpp_bin(struct node *n, struct frame *f), cpp_unary(struct node *n, struct frame *f),
    cpp_index(struct node *n, struct frame *f), cpp_each(struct node *n, struct frame *f),
    cpp_return(struct node *n, struct frame *f);
val cpp_call(struct node *n, struct frame *f), cpp_mcall(struct node *n, struct frame *f),
    cpp_set(struct node *n, struct frame *f), cpp_decl(struct node *n, struct frame *f),
    cpp_lambda(struct node *n, struct frame *f);
val cpp_try(struct node *n, struct frame *f), cpp_field(struct node *n, val a),
    cpp_choose(struct node *n, struct frame *f);

bool unwinding;  // C++: an exception is on its way
static inline val flat(val v) { return UNLIKELY(v.t == T_REF) ? follow(v) : v; }

static inline __attribute__((always_inline)) val EV(struct node *x, struct frame *f) {
    if (x->op == E_CONST) return x->v;
    if (x->op == E_LOCAL) {
        val v = f->fp[x->slot];
        if (LIKELY(v.t != T_REF)) return v;
    } else if (x->op == E_LREF) return f->fp[x->slot];
    return ev(x, f);
}

// ---- the stacks ---------------------------------------------------------------------------------
#ifdef __SANITIZE_ADDRESS__
#define C_STACK ((size_t)60 << 20)  // the sanitizer cannot leave deeper ones by longjmp
#else
#define C_STACK ((size_t)160 << 20)
#endif
#define V_STACK ((size_t)64 << 20)

static void *vm_main(void *arg) {
    char *here = __builtin_frame_address(0);
    c_limit = here - C_STACK + (512 << 10);
    gc_base(here);
    leave(((int (*)(void))arg)());
}

void start_vm(int (*fn)(void)) {
    stack_lo = SP = mmap(NULL, V_STACK, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (stack_lo == MAP_FAILED) out_of_memory();
    stack_hi = stack_lo + V_STACK / sizeof(val);
    pthread_attr_t a;
    pthread_t t;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, C_STACK);
    if (pthread_create(&t, &a, vm_main, (void *)fn)) out_of_memory();
    pthread_join(t, NULL);
}

NOINLINE void stack_full(void) {
    char *old = c_limit;
    c_limit -= 256 << 10;  // room to report it
    SP = MIN(SP, stack_hi - 4096);
    if (F) F = F->up ? F->up : F;
    (void)old;
    L->overflow();
}

void stack_ok(void) { c_limit += 256 << 10; }

int cur_line(void) { return F ? F->line : 0; }

void die(const char *f, ...) {
    char b[1000];
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(b, sizeof b - 1, f, ap);
    va_end(ap);
    n = MIN(n, (int)sizeof b - 2);
    b[n++] = '\n';
    err_out(b, n);
    leave(1);
}

void out_of_memory(void) {
    static const char *const msg[] = { "Exception in thread \"main\" java.lang.OutOfMemoryError: Java heap space\n",
        "terminate called after throwing an instance of 'std::bad_alloc'\n  what():  std::bad_alloc\n",
        "memory allocation failed\n" };
    err_out(msg[lang], (int)strlen(msg[lang]));
    leave(lang == JAVA ? 1 : 134);
}

// ---- cleaning up behind a block (destructors, Drop) ---------------------------------------------
void clean_add(val *slot, val v) {
    if (nclean == capclean && !(cleans = realloc(cleans, (capclean = capclean * 2 + 256) * sizeof *cleans)))
        out_of_memory();
    cleans[nclean++] = (struct clean){ slot, v };
}

void clean_keep(int n, val r) {
    while (nclean > n) {
        struct clean c = cleans[--nclean];
        val v = c.slot ? *c.slot : c.v;
        if (c.v.t == T_TAGS && c.slot) continue;         // Rust: it was moved to somebody else
        if (v.t == T_REF && lang == RUST && v.x == 2) {  // GUARD: a lock or a borrow ends
            if (r.t != T_REF || r.p != v.p) L->destroy(v);
            continue;
        }
        if (v.t < T_STR || v.t == T_REF || (r.t == v.t && r.o == v.o)) continue;
        SP++[0] = r, SP++[0] = v;  // where the collector sees them
        L->destroy(v);
        if (c.slot) c.slot->t = T_NIL;
        SP -= 2;
    }
}

void clean_to(int n) { clean_keep(n, NILV); }
void destroy(val v) { L->destroy(v); }

// ---- exceptions ---------------------------------------------------------------------------------
void throw_val(val e) {
    struct handler *h = H;
    if (!h) L->uncaught(e), leave(1);
    h->exc = e;
    if (nclean > h->nclean) {
        bool was = unwinding;
        unwinding = true;
        clean_keep(h->nclean, e);
        unwinding = was;
    }
    H = h->up;
    longjmp(h->jb, 1);
}

// ---- references ---------------------------------------------------------------------------------
val obj_val(struct obj *o) {
    static const u8 tag[] = { [K_STR] = T_STR,
        [K_ARR] = T_ARR,
        [K_MAP] = T_MAP,
        [K_ENT] = T_ENT,
        [K_INST] = T_OBJ,
        [K_FUN] = T_FUN,
        [K_NAT] = T_NAT,
        [K_IT] = T_IT };
    return o ? vobj(tag[o->kind], o) : NILV;
}

bool beside(val *r, struct arr *w)  // C++: an element behind the end of a row, that is one of the next row; w: all rows

{
    struct arr *a = r->a;
    *w = (struct arr){ .n = 0 };
    if (lang != CPP || a->h.flag != A_ARRAY || !a->b) return false;
    i64 i = (i64)a->off + (i32)r->n;
    if (i < 0 || i > a->cap) return false;
    *w = *a, w->off = 0, w->n = a->cap, r->n = (u32)i;
    return i < a->cap;
}

val load(val r) {
    if (r.t != T_REF && r.t != T_PTR) return r;
    switch (r.k) {
    case AT_SLOT: return r.p ? *r.p : NILV;
    case AT_ELEM:
        if (r.o->kind == K_STR) return r.n < r.s->len ? mk(T_CHAR, r.s->s[r.n]) : mk(T_CHAR, 0);
        if (UNLIKELY(r.n >= r.a->n)) {
            struct arr w;
            val x = r;
            if (!beside(&x, &w)) bad_element(r.a, vlong((i32)r.n));
            return aget(&w, x.n);
        }
        return aget(r.a, r.n);
    case AT_ENT: return r.x ? r.e->k : r.e->v;
    default: return obj_val(r.o);
    }
}

void put(val *p, val v) {
    if (p->t == v.t && p->k == v.k && v.t < T_STR) {
        if (lang == CPP) v.x = p->x;  // an enumeration stays one
        *p = v;
        return;
    }
    if (lang == JAVA) {
        if (p->k || p->t == T_NIL || p->t > T_FLT) {
            if (v.t <= T_FLT && v.t != T_NIL) v.k = 1;
            *p = v;
        } else
            *p = v.t == T_BOOL                ? vbool(v.i)
                : v.t == T_NIL || v.t > T_FLT ? conv(v, prim(p->t), NULL)
                                              : cast_num(v, p->t);
        return;
    }
    if (lang == RUST) {
        if (v.t == T_INT && (IS_INT(*p) || IS_FLT(*p))) v = cast_num(v, p->t);
        else if (v.t == T_FLT && IS_FLT(*p)) v.t = p->t;
        *p = v;
        return;
    }
    if (p->t == T_NIL) {
        *p = v;
        return;
    }
    if (p->t == T_REF) {
        store(*p, v);
        return;
    }
    if (p->t < T_STR)
        *p = p->t == T_I32 && p->x ? (val){ .t = T_I32, .x = p->x, .i = (i32)to_i(v) } : conv(v, prim(p->t), NULL);
    else if (p->t == T_PTR || p->t == T_FUN || p->t == T_TYPE)
        *p = v.t == T_STR || v.t == T_ARR ? conv(v, mktype(TY_PTR), NULL) : v;
    else assign(*p, v);
}

void store(val r, val v) {
    switch (r.k) {
    case AT_SLOT:
        if (r.p) put(r.p, v);
        break;
    case AT_ELEM:
        if (r.o->kind == K_STR) {
            if (r.n < r.s->len) r.s->s[r.n] = (char)to_i(v), r.s->hash = 0, r.s->ascii = 2;
        } else if (UNLIKELY(r.n >= r.a->n)) {
            struct arr w;
            val x = r;
            if (!beside(&x, &w)) bad_element(r.a, vlong((i32)r.n));
            if (w.h.ek) aset(&w, x.n, v.t >= T_STR ? conv(v, prim(w.h.ek), NULL) : v);
            else put(&((val *)adata(&w))[x.n], v);
        } else if (r.a->h.ek) aset(r.a, r.n, lang == CPP && v.t >= T_STR ? conv(v, prim(r.a->h.ek), NULL) : v);
        else {
            if (lang == JAVA && r.a->mod && r.a->h.flag == A_ARRAY) java_array_check(r.a, v);
            put(&((val *)adata(r.a))[r.n], v);
        }
        break;
    case AT_ENT: put(r.x ? &r.e->k : &r.e->v, v); break;
    default: assign(obj_val(r.o), v);
    }
}

void assign(val to, val v)  // C++ and Rust: the object stays where it is and gets a new content

{
    v = follow(v);
    if (to.o == v.o && to.t == v.t) return;
    if (to.t != v.t || (to.t == T_OBJ && to.in->c != v.in->c && lang == CPP)) {
        extern val cpp_like(val to, val v);
        if (lang == CPP) v = cpp_like(to, v);
        if (to.t != v.t) return;
    }
    switch (to.t) {
    case T_STR: {
        struct str *s = to.s, *o = v.s;
        if (o->len + 1 > s->cap) s->len = 0, s->s[0] = 0, str_add(s, o->s, o->len);
        else memmove(s->s, o->s, o->len), s->len = o->len, s->s[s->len] = 0;
        s->hash = 0, s->ascii = o->ascii;
        break;
    }
    case T_ARR: {
        struct arr *a = to.a, *b = v.a;
        struct type *ty = a->ty;
        struct obj h = a->h;
        u32 mod = a->mod;
        *a = *b, a->h = h, a->h.ek = b->h.ek, a->mod = mod + 1;
        if (ty) a->ty = ty;
        break;
    }
    case T_MAP: {
        struct obj h = to.m->h;
        *to.m = *v.m, to.m->h = h;
        break;
    }
    case T_OBJ: {
        int n = to.in->c->nf;
        if (to.in->c != v.in->c) n = MIN(n, v.in->c->nf), lang == RUST ? (void)(to.in->c = v.in->c) : (void)0;
        for (int i = 0; i < n; i++)
            if (lang == CPP) put(&to.in->f[i], v.in->f[i]);
            else to.in->f[i] = v.in->f[i];
        break;
    }
    case T_NAT: {
        struct obj h = to.na->h;
        *to.na = *v.na, to.na->h = h;
        break;
    }
    case T_IT: {
        struct obj h = to.it->h;
        *to.it = *v.it, to.it->h = h;
        break;
    }
    }
}

// ---- numbers ------------------------------------------------------------------------------------
static const char *const type_names[3][T_TAGS] = {
    { [T_NIL] = "null",
        [T_BOOL] = "boolean",
        [T_CHAR] = "char",
        [T_I8] = "byte",
        [T_I16] = "short",
        [T_I32] = "int",
        [T_I64] = "long",
        [T_F32] = "float",
        [T_F64] = "double" },
    { [T_NIL] = "void",
        [T_BOOL] = "bool",
        [T_CHAR] = "char",
        [T_I8] = "signed char",
        [T_I16] = "short int",
        [T_I32] = "int",
        [T_I64] = "long int",
        [T_U8] = "unsigned char",
        [T_U16] = "short unsigned int",
        [T_U32] = "unsigned int",
        [T_U64] = "long unsigned int",
        [T_F32] = "float",
        [T_F64] = "double" },
    { [T_NIL] = "()",
        [T_BOOL] = "bool",
        [T_CHAR] = "char",
        [T_I8] = "i8",
        [T_I16] = "i16",
        [T_I32] = "i32",
        [T_I64] = "i64",
        [T_U8] = "u8",
        [T_U16] = "u16",
        [T_U32] = "u32",
        [T_U64] = "usize",
        [T_INT] = "i32",
        [T_F32] = "f32",
        [T_F64] = "f64",
        [T_FLT] = "f64" },
};

static const u8 bits[T_TAGS] = { [T_BOOL] = 1,
    [T_CHAR] = 16,
    [T_I8] = 8,
    [T_I16] = 16,
    [T_I32] = 32,
    [T_I64] = 64,
    [T_U8] = 8,
    [T_U16] = 16,
    [T_U32] = 32,
    [T_U64] = 64,
    [T_INT] = 64 };
#define UNSIGNED(t) ((t) >= T_U8 && (t) <= T_U64)

static inline i64 narrow(i64 i, int tag) {
    switch (tag) {
    case T_I8: return (i8)i;
    case T_I16: return (i16)i;
    case T_I32: return (i32)i;
    case T_U8: return (u8)i;
    case T_U16: return (u16)i;
    case T_U32: return (u32)i;
    case T_CHAR: return lang == JAVA ? (i64)(u16)i : lang == CPP ? (i64)(i8)i : (i64)(u32)i;
    default: return i;
    }
}

val cast_num(val v, int tag) {
    if (v.t == T_REF) v = follow(v);
    if (tag >= T_F32) {
        double d = IS_FLT(v) ? v.d : v.t == T_U64 ? (double)v.u : (double)v.i;
        return (val){ .t = (u8)tag, .d = tag == T_F32 ? (double)(float)d : d };
    }
    if (tag == T_BOOL) return vbool(IS_FLT(v) ? v.d != 0 : v.i != 0);
    if (!IS_FLT(v)) return mk(tag, narrow(v.i, tag));
    double d = v.d;
    if (d != d) return mk(tag, lang == CPP ? tag == T_I64 ? INT64_MIN : narrow(INT32_MIN, tag) : 0);
    if (lang == CPP) {
        if (tag == T_U64) return mk(tag, d >= 9223372036854775808.0 ? (i64)(u64)d : (i64)d);
        i64 i = fabs(d) < 9.2e18 ? (i64)d : INT64_MIN;
        if (tag == T_I32 && i != (i32)i) i = INT32_MIN;
        return mk(tag, narrow(i, tag));
    }
    if (tag == T_U64) return mk(tag, d <= 0 ? 0 : d >= 18446744073709551615.0 ? -1 : (i64)(u64)d);
    i64 i = to_i(v);
    if (tag == T_I64 || tag == T_INT) return mk(tag, i);
    if (lang == JAVA) return mk(tag, narrow(i > INT32_MAX ? INT32_MAX : i < INT32_MIN ? INT32_MIN : i, tag));
    int b = bits[tag];
    i64 hi = UNSIGNED(tag) ? (i64)((1ull << b) - 1) : (1ll << (b - 1)) - 1, lo = UNSIGNED(tag) ? 0 : -hi - 1;
    return mk(tag, i > hi ? hi : i < lo ? lo : i);
}

static NOINLINE i64 over(i64 r, int tag, const char *what)  // the result does not fit

{
    if (lang == RUST) throw_new("panic", "attempt to %s with overflow", what);
    return narrow(r, tag);
}

static int common(int a, int b) {
    if (lang == RUST) {
        if (a == b) return a;
        if (a == T_INT || a == T_FLT) return a == T_INT || b >= T_F32 ? b : a;
        if (b == T_INT || b == T_FLT) return a;
        return MAX(a, b);
    }
    if (a == T_F64 || b == T_F64) return T_F64;
    if (a == T_F32 || b == T_F32) return T_F32;
    if (lang == JAVA) return a == T_I64 || b == T_I64 ? T_I64 : T_I32;
    if (a == T_U64 || b == T_U64) return T_U64;
    if (a == T_I64 || b == T_I64) return T_I64;
    return a == T_U32 || b == T_U32 ? T_U32 : T_I32;
}

static struct node *op_site;  // the operator that is at work, for messages

static NOINLINE void bad_operands(int op, val a, val b) {
    static const char *const sign[] = { [E_ADD] = "+",
        [E_SUB] = "-",
        [E_MUL] = "*",
        [E_DIV] = "/",
        [E_MOD] = "%",
        [E_BAND] = "&",
        [E_BOR] = "|",
        [E_BXOR] = "^",
        [E_SHL] = "<<",
        [E_SHR] = ">>",
        [E_USHR] = ">>>",
        [E_LT] = "<",
        [E_LE] = "<=",
        [E_GT] = ">",
        [E_GE] = ">=",
        [E_EQ] = "==",
        [E_NE] = "!=",
        [E_CMP3] = "<=>" };
    char ta[200];
    snprintf(ta, sizeof ta, "%s", type_str(type_of(a)));
    if (lang == JAVA && (a.t == T_NIL || b.t == T_NIL))
        java_null_number(op_site ? a.t == T_NIL ? op_site->a : op_site->b : NULL, a.t == T_NIL ? b.t : a.t);
    if (lang == JAVA)
        syntax_error(cur_line(), 1, "bad operand types for binary operator '%s' (%s and %s)", sign[op], ta,
            type_str(type_of(b)));
    if (lang == CPP)
        syntax_error(cur_line(), 1, "no match for 'operator%s' (operand types are '%s' and '%s')", sign[op], ta,
            type_str(type_of(b)));
    syntax_error(cur_line(), 1, "cannot use `%s` with `%s` and `%s`", sign[op], ta, type_str(type_of(b)));
}

static NOINLINE void div_zero(int op) {
    if (lang == JAVA) throw_new("ArithmeticException", "/ by zero");
    if (lang == RUST)
        throw_new("panic",
            op == E_DIV ? "attempt to divide by zero" : "attempt to calculate the remainder with a divisor of zero");
    out_flush();
    err_out("Floating point exception (core dumped)\n", 39);
    leave(136);
}

static val num_arith(int op, val a, val b) {
    if (op == E_SHL || op == E_SHR || op == E_USHR) {
        int t = a.t;
        if (lang != RUST) t = t == T_I64 || t == T_U64 || t == T_U32 ? t : T_I32;
        int w = t == T_INT ? 64 : t == T_CHAR ? 32 : bits[t];
        i64 s = b.i;
        if (s < 0 || s >= w) {
            if (lang == RUST) over(0, t, op == E_SHL ? "shift left" : "shift right");
            s &= w - 1;
        }
        if (op == E_SHL) return mk(t, narrow((i64)(a.u << s), t));
        if (op == E_USHR) return mk(t, t == T_I32 ? (i32)((u32)a.i >> s) : (i64)(a.u >> s));
        return mk(t, t == T_U64 ? (i64)(a.u >> s) : a.i >> s);
    }
    int t = common(a.t, b.t);
    if (t >= T_F32) {
        double x = to_d(a), y = to_d(b), r;
        if (op >= E_BAND) bad_operands(op, a, b);
        if (t == T_F32) {
            float p = (float)x, q = (float)y;
            r = op == E_ADD ? p + q : op == E_SUB ? p - q : op == E_MUL ? p * q : op == E_DIV ? p / q : fmodf(p, q);
        } else r = op == E_ADD ? x + y : op == E_SUB ? x - y : op == E_MUL ? x * y : op == E_DIV ? x / y : fmod(x, y);
        return (val){ .t = (u8)t, .d = r };
    }
    i64 x = a.i, y = b.i, r;
    if (lang == CPP && t == T_U32) x = (u32)x, y = (u32)y;
    switch (op) {
    case E_BAND: return mk(t, x & y);
    case E_BOR: return mk(t, x | y);
    case E_BXOR: return mk(t, x ^ y);
    case E_DIV:
    case E_MOD:
        if (!y) div_zero(op);
        if (t == T_U64) return mk(t, op == E_DIV ? (i64)((u64)x / (u64)y) : (i64)((u64)x % (u64)y));
        if (y == -1) {
            if (op == E_MOD) return mk(t, 0);
            if (t == T_I64 || t == T_INT) return mk(t, x == INT64_MIN ? over(x, t, "divide") : -x);
        }
        r = op == E_DIV ? x / y : x % y;
        break;
    default:
        if (bits[t] == 64) {
            bool o;
            if (t == T_U64) {
                u64 u;
                o = op == E_ADD   ? __builtin_add_overflow(a.u, b.u, &u)
                    : op == E_SUB ? __builtin_sub_overflow(a.u, b.u, &u)
                                  : __builtin_mul_overflow(a.u, b.u, &u);
                r = (i64)u;
            } else
                o = op == E_ADD   ? __builtin_add_overflow(x, y, &r)
                    : op == E_SUB ? __builtin_sub_overflow(x, y, &r)
                                  : __builtin_mul_overflow(x, y, &r);
            return mk(t, UNLIKELY(o) ? over(r, t, op == E_ADD ? "add" : op == E_SUB ? "subtract" : "multiply") : r);
        }
        r = op == E_ADD ? x + y : op == E_SUB ? x - y : (i64)((u64)x * (u64)y);
    }
    i64 q = narrow(r, t);
    return mk(t,
        UNLIKELY(q != r) ? over(r, t,
                               op == E_ADD       ? "add"
                                   : op == E_SUB ? "subtract"
                                   : op == E_DIV ? "divide"
                                                 : "multiply")
                         : q);
}

val arith(int op, val a, val b) {
    if (a.t == T_REF) a = follow(a);
    if (b.t == T_REF) b = follow(b);
    if (IS_NUM(a) && IS_NUM(b)) return num_arith(op, a, b);
    if (a.t == T_BOOL && b.t == T_BOOL && op >= E_BAND && op <= E_BXOR && lang != CPP)
        return vbool(op == E_BAND ? a.i & b.i : op == E_BOR ? a.i | b.i : a.i ^ b.i);
    if (lang == CPP && (a.t == T_BOOL || IS_NUM(a)) && (b.t == T_BOOL || IS_NUM(b))) {
        if (a.t == T_BOOL) a.t = T_I32;
        if (b.t == T_BOOL) b.t = T_I32;
        return num_arith(op, a, b);
    }
    if (op == E_ADD && lang == JAVA && ((a.t == T_STR && !a.o->flag) || (b.t == T_STR && !b.o->flag))) {
        struct str *s = str_room((a.t == T_STR ? (int)a.s->len : 12) + (b.t == T_STR ? (int)b.s->len : 12));
        to_text(s, a), to_text(s, b);
        return vS(s);
    }
    val r;
    if (L->oper(op, a, b, &r)) return r;
    bad_operands(op, a, b);
    return NILV;
}

static inline val arith_at(struct node *n, int op, val a, val b) {
    op_site = n;
    a = arith(op, a, b);
    op_site = NULL;
    return a;
}

val unary(int op, val a) {
    a = follow(a);
    if (a.t == T_BOOL && (op == E_NOT || (op == E_BNOT && lang == RUST))) return vbool(!a.i);
    if (op == E_NOT && lang != RUST) return vbool(!truthy(a));
    if (a.t == T_BOOL && lang == CPP) a.t = T_I32;
    if (IS_NUM(a)) {
        int t = lang == RUST || a.t >= T_I32 ? a.t : T_I32;
        if (UNSIGNED(a.t) && a.t < T_U32 && lang == CPP) t = T_I32;
        if (IS_FLT(a)) {
            if (op == E_BNOT) bad_operands(E_BXOR, a, a);
            return op == E_NEG ? (val){ .t = (u8)t, .d = -a.d } : (val){ .t = (u8)t, .d = a.d };
        }
        if (op == E_POS) return mk(t, a.i);
        if (op == E_NEG) {
            i64 r = (i64)(0 - a.u), q = narrow(r, t);
            if (lang == RUST && (q != r || (r == a.i && r))) over(0, t, "negate");
            return mk(t, q);
        }
        return mk(t, narrow(~a.i, t));  // E_BNOT, and "!" of Rust
    }
    val r;
    if (L->oper(op, a, NILV, &r)) return r;
    if (lang == JAVA && a.t == T_NIL) java_null_number(op_site ? op_site->a : NULL, op == E_NOT ? T_BOOL : T_I32);
    syntax_error(cur_line(), 1,
        lang == JAVA      ? "bad operand type %s for unary operator"
            : lang == CPP ? "no match for the unary operator (operand type is '%s')"
                          : "cannot apply the unary operator to type `%s`",
        type_str(type_of(a)));
}

val compare(int op, val a, val b) {
    if (a.t == T_REF) a = follow(a);
    if (b.t == T_REF) b = follow(b);
    int c;
    if (lang == CPP) {
        if (a.t == T_BOOL) a.t = T_I32;
        if (b.t == T_BOOL) b.t = T_I32;
    }
    if (IS_NUM(a) && IS_NUM(b)) {
        // two different Integer objects
        if (lang == JAVA && a.k && b.k && (op == E_EQ || op == E_NE) && a.t == b.t && a.t != T_CHAR &&
            (IS_FLT(a) || a.i != (i8)a.i))
            return vbool(op == E_NE);
        int t = common(a.t, b.t);
        if (t >= T_F32) {
            double x = to_d(a), y = to_d(b);
            if (t == T_F32) x = (float)x, y = (float)y;
            if (x != x || y != y) return op == E_CMP3 ? L->oper(E_CMP3, a, b, &a) ? a : NILV : vbool(op == E_NE);
            c = (x > y) - (x < y);
        } else if (t == T_U64) c = (a.u > b.u) - (a.u < b.u);
        else if (t == T_U32) c = ((u32)a.i > (u32)b.i) - ((u32)a.i < (u32)b.i);
        else c = (a.i > b.i) - (a.i < b.i);
    } else if (lang == JAVA && (op == E_EQ || op == E_NE)) {
        bool same = a.t == b.t ? a.t == T_NIL || a.i == b.i : false;
        if (a.t == T_REF || a.t == T_FUN) same = a.o == b.o && a.t == b.t;
        return vbool(same == (op == E_EQ));
    } else {
        val r;
        if ((a.t > T_FLT || b.t > T_FLT) && L->oper(op, a, b, &r)) return r;
        if (op == E_EQ || op == E_NE) return vbool(eq_val(a, b) == (op == E_EQ));
        if (lang == JAVA) bad_operands(op, a, b);
        c = cmp_val(a, b);
        if (c == 2) return vbool(false);  // not comparable (NaN inside)
    }
    switch (op) {
    case E_LT: return vbool(c < 0);
    case E_LE: return vbool(c <= 0);
    case E_GT: return vbool(c > 0);
    case E_GE: return vbool(c >= 0);
    case E_EQ: return vbool(c == 0);
    case E_NE: return vbool(c != 0);
    default: return L->oper(E_CMP3, vint(c), NILV, &a) ? a : vint(c);
    }
}

bool eq_val(val a, val b) {
    if (a.t == T_REF) a = follow(a);
    if (b.t == T_REF) b = follow(b);
    if (a.t == b.t) {
        if (a.t == T_STR && a.s->h.flag == b.s->h.flag && !(a.s->h.flag && lang == JAVA))
            return a.s->len == b.s->len && !memcmp(a.s->s, b.s->s, a.s->len);
        if (IS_FLT(a)) return lang == JAVA ? a.i == b.i || (a.d != a.d && b.d != b.d) : a.d == b.d;
        if (a.t < T_F32) return a.t == T_NIL || a.i == b.i;
    } else if (IS_NUM(a) && IS_NUM(b)) return lang != JAVA && compare(E_EQ, a, b).i;
    else if (lang != CPP && (a.t <= T_FLT || b.t <= T_FLT) && lang == JAVA) return false;
    return L->eq(a, b);
}

int cmp_val(val a, val b) {
    if (a.t == T_REF) a = follow(a);
    if (b.t == T_REF) b = follow(b);
    if (a.t == b.t && a.t == T_STR) {
        u32 n = MIN(a.s->len, b.s->len);
        if (lang == JAVA) {
            if (str_ascii(a.s) && str_ascii(b.s)) {
                for (u32 i = 0; i < n; i++)
                    if (a.s->s[i] != b.s->s[i]) return (u8)a.s->s[i] - (u8)b.s->s[i];
                return (int)(a.s->len - b.s->len);
            }
            int x = str_units(a.s), y = str_units(b.s);
            for (int i = 0; i < x && i < y; i++)
                if (str_unit(a.s, i) != str_unit(b.s, i)) return (int)str_unit(a.s, i) - (int)str_unit(b.s, i);
            return x - y;
        }
        int c = memcmp(a.s->s, b.s->s, n);
        return c ? c < 0 ? -1 : 1 : (a.s->len > b.s->len) - (a.s->len < b.s->len);
    }
    if (a.t == T_BOOL && b.t == T_BOOL) return (int)(a.i - b.i);
    if (IS_NUM(a) && IS_NUM(b)) {
        int t = common(a.t, b.t);
        if (t >= T_F32) {
            double x = to_d(a), y = to_d(b);
            if (lang == JAVA)
                return x < y ? -1
                    : x > y  ? 1
                    : x == y ? x != 0 ? 0 : (int)signbit(y) - (int)signbit(x)
                             : (x != x) - (y != y);
            return x != x || y != y ? 2 : (x > y) - (x < y);
        }
        return t == T_U64 ? (a.u > b.u) - (a.u < b.u) : (a.i > b.i) - (a.i < b.i);
    }
    if (a.t == T_NIL && b.t == T_NIL && lang == RUST) return 0;
    return L->cmp(a, b);
}

u64 hash_val(val v) {
    v = follow(v);
    return L->hash(v);
}

bool truthy(val v) {
    if (LIKELY(v.t == T_BOOL)) return v.i;
    if (v.t == T_REF) v = follow(v);
    if (v.t == T_BOOL) return v.i;
    if (lang == CPP) {
        if (IS_FLT(v)) return v.d != 0;
        if (IS_NUM(v)) return v.i != 0;
    }
    return L->truth(v);
}

void to_text(struct str *o, val v) {
    v = follow(v);
    if (v.t == T_STR) str_add(o, v.s->s, v.s->len);
    else if (v.t == T_I32 || v.t == T_I64 || v.t == T_INT || (v.t >= T_I16 && v.t <= T_U64 && v.t != T_U8) ||
        (lang == RUST && (v.t == T_U8 || v.t == T_I8))) {
        char b[24], *p = b + 24;
        u64 u = v.i < 0 && v.t != T_U64 ? -v.u : v.u;
        do *--p = (char)('0' + u % 10);
        while (u /= 10);
        if (v.i < 0 && v.t != T_U64) *--p = '-';
        str_add(o, p, (int)(b + 24 - p));
    } else if (v.t == T_CHAR && lang != CPP) str_ch(o, (u32)v.i);
    else L->text(o, v);
}

struct str *text_of(val v) {
    v = follow(v);
    if (v.t == T_STR && !v.o->flag) return v.s;
    struct str *s = str_room(24);
    to_text(s, v);
    return s;
}

// ---- types --------------------------------------------------------------------------------------
static struct type *types[1024];

struct type *hashed(struct type *t) {
    if (t->hash) return t;
    if (t->k == TY_PRIM) return prim(t->tag);
    u32 h = t->k * 31u + t->tag + (u32)((u64)t->name >> 4) * 7 + (u32)((u64)t->c >> 4) * 13 + (u32)t->num * 17;
    struct type *a[64];
    int n = MIN(t->narg, 64);
    for (int i = 0; i < n; i++) a[i] = t->arg[i] ? hashed(t->arg[i]) : NULL, h = h * 31 + (u32)((u64)a[i] >> 4);
    h ^= h >> 15, h |= 1;
    for (struct type *p = types[h % LEN(types)]; p; p = p->hnext) {
        if (p->hash != h || p->k != t->k || p->tag != t->tag || p->name != t->name || p->c != t->c || p->narg != n ||
            p->num != t->num)
            continue;
        int i = 0;
        while (i < n && p->arg[i] == a[i]) i++;
        if (i == n) return p;
    }
    struct type *p = mktype(t->k);
    *p = *t, p->mut = p->rval = p->pack = 0, p->narg = n, p->inst = NULL, p->te = NULL, p->ends = 0;
    if (lang == JAVA) p->dep = 0;  // elsewhere an open type stays open, also as a part of others
    else
        for (int i = 0; i < n; i++) p->dep |= a[i] && a[i]->dep;
    p->arg = n ? mem(n * sizeof *p->arg) : NULL;
    if (n) memcpy(p->arg, a, n * sizeof *p->arg);
    p->hash = h, p->hnext = types[h % LEN(types)], types[h % LEN(types)] = p;
    return p;
}

struct tenv *tenv_get(struct tenv *up, struct type *self, struct param *tp, struct type **ty, int n) {
    static struct tenv *tab[512];
    u32 h = (u32)((u64)up >> 4) + (u32)((u64)self >> 4) * 3 + (u32)((u64)tp >> 4) * 7;
    for (int i = 0; i < n; i++) h = h * 31 + (u32)((u64)ty[i] >> 4);
    h = (h ^ h >> 13) % LEN(tab);
    for (struct tenv *e = tab[h]; e; e = e->hnext) {
        if (e->up != up || e->self != self || e->n != n) continue;
        int i = 0;
        while (i < n && e->e[i].ty == ty[i] && e->e[i].name == tp[i].name) i++;
        if (i == n) return e;
    }
    struct tenv *e = mem(sizeof *e + n * sizeof e->e[0]);
    e->up = up, e->self = self, e->n = n;
    for (int i = 0; i < n; i++) e->e[i].name = tp[i].name, e->e[i].ty = ty[i];
    e->hnext = tab[h], tab[h] = e;
    return e;
}

struct type *resolve(struct type *t, struct tenv *te) {
    if (!t || !t->dep) return t;
    if (lang == CPP) {
        extern struct type *cpp_resolve(struct type * t, struct tenv * te);
        return cpp_resolve(t, te);
    }
    if (!te) return t;
    static struct {
        struct type *t, *r;
        struct tenv *te;
    } cache[256];
    u32 h = ((u32)((u64)t >> 4) ^ (u32)((u64)te >> 4) * 5) % LEN(cache);
    if (cache[h].t == t && cache[h].te == te) return cache[h].r;
    struct type *r = t;
    if (t->k == TY_NAME && !t->narg && !t->c)
        for (struct tenv *e = te; e; e = e->up)
            for (int i = 0; i < e->n; i++)
                if (e->e[i].name == t->name && e->e[i].ty) {
                    r = e->e[i].ty;
                    goto done;
                }
    if (t->narg) {
        struct type c = *t, *a[64];
        int n = 0;
        for (int i = 0; i < t->narg && n < 60; i++) {
            struct type *x = resolve(t->arg[i], te);
            if (t->arg[i]->pack && x->k == TY_TUPLE)  // a pack of types is put in piece by piece
                for (int j = 0; j < x->narg && n < 60; j++) a[n++] = x->arg[j];
            else a[n++] = x;
        }
        c.arg = a, c.narg = n, c.hash = 0, c.dep = 0;
        for (int i = 0; i < n && lang == RUST; i++) c.dep |= a[i]->dep;  // still open: nothing is known yet
        r = hashed(&c);
    }

done:
    if (t->size && t->k == TY_ARR) {
        struct type *c = mktype(TY_ARR);
        *c = *r, c->size = t->size, c->hash = 0, c->dep = 0;
        r = c;
    }
    cache[h].t = t, cache[h].te = te, cache[h].r = r;
    return r;
}

struct type *type_of(val v) {
    v = follow(v);
    if (v.t <= T_FLT) return prim(v.t);
    return L->type_of(v);
}

static void type_text(struct str *o, struct type *t) {
    if (!t) {
        str_add(o, lang == JAVA ? "Object" : lang == CPP ? "auto" : "_", lang == JAVA ? 6 : lang == CPP ? 4 : 1);
        return;
    }
    switch (t->k) {
    case TY_PRIM: str_fmt(o, "%s", type_names[lang][t->tag] ? type_names[lang][t->tag] : "?"); break;
    case TY_VOID: str_add(o, lang == RUST ? "()" : "void", lang == RUST ? 2 : 4); break;
    case TY_NUM: str_fmt(o, "%lld", (long long)t->num); break;
    case TY_PTR: type_text(o, t->narg ? t->arg[0] : NULL), str_ch(o, '*'); break;
    case TY_REF: type_text(o, t->narg ? t->arg[0] : NULL), str_ch(o, '&'); break;
    case TY_ARR: type_text(o, t->narg ? t->arg[0] : NULL), str_add(o, "[]", 2); break;
    case TY_TUPLE:
        str_ch(o, '(');
        for (int i = 0; i < t->narg; i++) {
            if (i) str_add(o, ", ", 2);
            type_text(o, t->arg[i]);
        }
        str_ch(o, ')');
        break;
    case TY_FN: str_add(o, "function", 8); break;
    case TY_NAME: {
        const char *s = t->c ? t->c->name->s : t->name ? t->name->s : "?";
        if (lang == CPP && !t->c && t->name && !strcmp(s, "string")) str_add(o, "std::string", 11);
        else str_fmt(o, "%s%s", lang == CPP && !t->c && t->narg ? "std::" : "", s);
        if (t->narg && lang != JAVA) {
            str_ch(o, '<');
            for (int i = 0; i < t->narg; i++) {
                if (i) str_add(o, ", ", 2);
                type_text(o, t->arg[i]);
            }
            str_ch(o, '>');
        }
        break;
    }
    default: str_add(o, "auto", 4);
    }
}

const char *type_str(struct type *t) {
    struct str *o = str_room(40);
    type_text(o, t);
    return o->s;
}

val defval(struct type *t, struct tenv *te) {
    if (!t) return NILV;
    if (t->dep) t = resolve(t, te);
    if (t->k == TY_PRIM) return t->boxed ? NILV : t->tag >= T_F32 ? (val){ .t = t->tag } : mk(t->tag, 0);
    return L->dflt(t, te);
}

val conv(val v, struct type *t, struct tenv *te) {
    if (!t) return v;
    if (t->dep) t = resolve(t, te);
    if (t->k == TY_PRIM && !t->boxed) {
        if (v.t == t->tag) {
            v.k = 0;
            return v;
        }
        if (IS_NUM(v) && t->tag != T_BOOL && lang != RUST &&
            !(lang == JAVA && (t->tag < v.t && !(t->tag == T_CHAR && v.t == T_CHAR))))
            return cast_num(v, t->tag);
        if (lang == RUST && (v.t == T_INT || v.t == T_FLT) && t->tag >= T_I8) return cast_num(v, t->tag);
        if (lang == CPP && v.t <= T_FLT && v.t != T_NIL) return cast_num(v, t->tag);
    }
    return L->conv(v, t, te);
}

// ---- classes ------------------------------------------------------------------------------------
struct cls *new_class(struct sym *s, int kind) {
    static int cap;
    if (nclasses == cap) classes = realloc(classes, (cap = cap * 2 + 256) * sizeof *classes);
    if (!classes) out_of_memory();
    struct cls *c = mem(sizeof *c);
    c->name = c->full = s, c->kind = kind, c->id = nclasses, c->line = at && T ? T[at].line : 0;
    classes[nclasses++] = c;
    struct type *t = mktype(TY_NAME);
    t->name = s, t->c = c;
    c->self = hashed(t);
    return c;
}

struct func *new_func(struct sym *s, int line) {
    static int ids;
    struct func *f = mem(sizeof *f);
    f->name = s, f->line = line, f->id = ++ids;
    return f;
}

struct field *add_field(struct cls *c, struct sym *s, struct type *ty, bool stat, int line) {
    struct field **a = stat ? &c->s : &c->f;
    int *n = stat ? &c->ns : &c->nf;
    if ((*n & (*n - 1)) == 0 || !*n) {  // grows at powers of two
        struct field *b = mem(MAX(*n * 2, 1) * sizeof *b);
        if (*n) memcpy(b, *a, *n * sizeof *b);
        *a = b;
    }
    struct field *f = &(*a)[(*n)++];
    *f = (struct field){ .name = s, .ty = ty, .stat = stat, .c = c, .line = line };
    return f;
}

void add_method(struct cls *c, struct func *fn) {
    struct func **p = &c->m;
    while (*p) p = &(*p)->next;
    *p = fn, fn->c = c;
}

void finish_class(struct cls *c) {
    if (c->ready) return;
    c->ready = 1;
    if (c->super) {
        finish_class(c->super);
        struct cls *s = c->super;
        c->heavy |= s->heavy, c->dtor |= s->dtor;
        if (s->nf) {
            struct field *b = mem((s->nf + c->nf) * sizeof *b);
            memcpy(b, s->f, s->nf * sizeof *b);
            if (c->nf) memcpy(b + s->nf, c->f, c->nf * sizeof *b);
            c->f = b, c->nf += s->nf;
        }
    }
    c->own = c->super ? c->super->nf : 0;
    c->proto = mem((c->nf + 1) * sizeof *c->proto);
    for (int i = 0; i < c->nf; i++) {
        struct type *t = c->f[i].ty;
        if (t && t->k == TY_PRIM && !t->boxed && !t->dep) c->proto[i] = defval(t, NULL);
        else if (lang == CPP && t && t->k != TY_REF) c->heavy = 1;
    }
}

bool is_sub(struct cls *c, struct cls *of) {
    if (c == of) return true;
    for (int i = 0; i < c->nifs; i++)
        if (c->ifs[i] && is_sub(c->ifs[i], of)) return true;
    return c->super && is_sub(c->super, of);
}

int field_index(struct cls *c, struct sym *s) {
    for (int i = c->nf - 1; i >= 0; i--)
        if (c->f[i].name == s) return i;
    return -1;
}

struct field *find_static(struct cls *c, struct sym *s) {
    for (; c; c = c->super) {
        for (int i = 0; i < c->ns; i++)
            if (c->s[i].name == s) return &c->s[i];
        for (int i = 0; i < c->nifs; i++) {
            struct field *f = c->ifs[i] ? find_static(c->ifs[i], s) : NULL;
            if (f) return f;
        }
    }
    return NULL;
}

static struct func *next_named(struct func *f, struct sym *s) {
    while (f && f->name != s) f = f->next;
    return f;
}

static int gather(struct cls *c, struct sym *s, struct func **out, int n, int max, bool abstr) {
    for (; c; c = c->super) {
        for (struct func *f = next_named(c->m, s); f && n < max; f = next_named(f->next, s)) {
            if (f->abstr != abstr) continue;
            bool hidden = false;  // replaced by a method of a class below
            for (int i = 0; i < n && !hidden; i++) {
                hidden = out[i]->np == f->np && out[i]->vari == f->vari;
                if (lang == RUST) {  // two impls of one class are both there: From<A>, From<B>
                    hidden &= out[i]->c != f->c;
                    continue;
                }
                for (int j = 0; j < f->np && hidden; j++) {
                    struct type *a = out[i]->ps[j].ty, *b = f->ps[j].ty;
                    if (a && b && a->k == TY_PRIM && b->k == TY_PRIM
                            ? a->tag != b->tag
                            : (a && a->k == TY_PRIM && !a->boxed) != (b && b->k == TY_PRIM && !b->boxed))
                        hidden = false;
                    else if (a && b && a->k == TY_NAME && b->k == TY_NAME && a->name != b->name && lang == JAVA &&
                        a->c && b->c)
                        hidden = false;
                    else if (a && b && a->k == TY_NAME && b->k == TY_NAME && a->name != b->name && out[i]->c == f->c)
                        hidden = false;
                    else if (a && b && a->k != b->k && out[i]->c == f->c) hidden = false;
                }
                if (out[i]->isconst != f->isconst && out[i]->c == f->c) hidden = false;
            }
            if (!hidden) out[n++] = f;
        }
        if (n && lang == CPP) return n;  // names of the parent are hidden
        for (int i = 0; i < c->nifs; i++)
            if (c->ifs[i]) n = gather(c->ifs[i], s, out, n, max, abstr);
    }
    return n;
}

struct func *find_method(struct cls *c, struct sym *s) {
    struct func *f;
    if ((f = next_named(c->m, s)) != NULL && !f->abstr) return f;
    struct func *l[1];
    if (gather(c, s, l, 0, 1, false) || gather(c, s, l, 0, 1, true)) return l[0];
    return NULL;
}

static bool arity(struct func *f, int n) {
    return f->vari ? n >= f->nreq - (lang == JAVA) : n >= f->nreq && n <= f->np;
}

struct node *pick_args;  // Java: the arguments as written, because declared types decide
static struct func *best(struct func **l, int n, val *a, int na, struct tenv *te, bool *one) {
    struct func *r = NULL;
    struct node *args = pick_args;
    int fit = 0, many = 0, low = 1 << 30;
    pick_args = NULL;
    for (int i = 0; i < n; i++)
        if (arity(l[i], na)) r = r ? r : l[i], many++;
    if (one) *one = many == 1;
    if (many <= 1 && (lang != CPP || !r || !r->where)) return r;
    r = NULL;
    struct type *as[16] = { 0 };
    if (args) {
        many = 0;
        for (struct node *x = args; x; x = x->next, many++)
            if (many < 16) as[many] = java_arg_type(x);
        if (many != na || na > 16) memset(as, 0, sizeof as), args = NULL;
    }

again:
    for (int i = 0; i < n; i++) {
        struct func *f = l[i];
        if (!arity(f, na)) continue;
        int sum = f->vari ? 100000 : 0;
        // the array itself
        if (f->vari && lang == JAVA && na == f->np && a[na - 1].t == T_ARR &&
            L->fit(a[na - 1], f->ps[na - 1].ty, te) >= 0)
            sum = 0;
        for (int j = 0; j < na && sum >= 0; j++) {
            struct param *p = &f->ps[MIN(j, f->np - 1)];
            struct type *t = lang == RUST ? rust_param(f, j) : p->ty;
            if (f->vari && j >= f->np - 1 && t && t->k == TY_ARR && lang == JAVA &&
                !(na == f->np && (a[j].t == T_ARR || a[j].t == T_NIL)))
                t = t->arg[0];
            fit = args && as[j] ? java_fit_as(as[j], a[j], t) : L->fit(a[j], t, te);
            if (lang == CPP) {
                extern int cpp_fit_ref(struct func * f, struct param * p, val a, int fit);
                fit = cpp_fit_ref(f, p, a[j], fit);
            }
            sum = fit < 0 ? -1 : sum + fit;
        }
        if (sum < 0) continue;
        if (lang == CPP) {
            extern bool cpp_where(struct func * f, val * a, int n, struct tenv *te);
            if (f->where && !cpp_where(f, a, na, te)) continue;
            sum = sum * 4 + (f->ntp ? 1 : 0) + (f->np > na ? 1 : 0) - (f->where ? 1 : 0);
        }
        if (sum < low) low = sum, r = f;
    }
    if (!r && args) {  // then by what the arguments really are
        args = NULL;
        goto again;
    }
    return r;
}

struct func *pick(struct func *list, val *a, int n, struct tenv *te, bool *one) {
    struct func *l[64];
    int k = 0;
    for (struct func *f = list; f && k < 64; f = next_named(f->next, list->name))
        if (!f->abstr) l[k++] = f;
    return best(l, k, a, n, te, one);
}

struct func *pick_method(struct cls *c, struct sym *s, val *a, int n, struct tenv *te, bool *one) {
    u32 h = (u32)(s->id * 7 + n) % LEN(c->cache);
    if (c->cache[h].s == s && c->cache[h].n == n) {
        if (c->cache[h].one) {
            if (one) *one = true;
            return c->cache[h].f;
        }
    }
    struct func *l[64];
    int k = gather(c, s, l, 0, 64, false);
    bool o = false;
    struct func *f = best(l, k, a, n, te, &o);
    if (!f && (k = gather(c, s, l, 0, 64, true)) > 0) f = best(l, k, a, n, te, NULL), o = false;
    c->cache[h].s = s, c->cache[h].n = n, c->cache[h].f = f, c->cache[h].one = o;
    if (one) *one = o;
    return f;
}

struct inst *new_inst(struct cls *c, struct tenv *te) {
    struct inst *in = gc_new(K_INST, sizeof *in + c->nf * sizeof(val));
    in->c = c, in->te = te;
    if (c->nf) memcpy(in->f, c->proto, c->nf * sizeof(val));
    if (UNLIKELY(c->heavy)) {
        *SP++ = vobj(T_OBJ, in);
        for (int i = 0; i < c->nf; i++)
            if (!in->f[i].t && c->f[i].ty && c->f[i].ty->k != TY_REF) in->f[i] = defval(c->f[i].ty, te);
        SP--;
    }
    return in;
}

// ---- calls --------------------------------------------------------------------------------------
// "return" and "?" in the middle of an expression jump here
static NOINLINE val deep_body(struct func *fn, struct frame *f) {
    jmp_buf jb;
    struct handler *h = H;
    val *sp = SP;
    f->deep = &jb;
    if (setjmp(jb)) {
        H = h, SP = sp, F = f;
        return f->ret;
    }
    val r = ev(fn->body, f);
    return f->ctl == CTL_RETURN ? f->ret : r;
}

static NOINLINE void bind_slow(struct func *fn, val *fp, int n, struct frame *f) {
    for (int i = 0; i < fn->np; i++) {
        struct param *p = &fn->ps[i];
        if (fn->vari && i == fn->np - 1) {  // the rest becomes an array
            if (lang == JAVA && n == fn->np && (fp[i].t == T_ARR || fp[i].t == T_NIL) &&
                (fp[i].t == T_NIL || L->fit(fp[i], p->ty, f->te) >= 0))
                break;
            struct type *et = p->ty && p->ty->narg ? p->ty->arg[0] : NULL;
            struct arr *r =
                arr_new(lang == JAVA ? A_ARRAY : A_PACK, et && et->k == TY_PRIM && !et->boxed ? et->tag : 0, 0);
            r->ty = p->ty;
            areserve(r, MAX(n - i, 1));
            for (int j = i; j < n; j++) apush(r, lang == JAVA ? conv(fp[j], et, f->te) : fp[j]);
            r->mod = 0;
            fp[i] = vA(r);
            break;
        }
        if (i >= n) {
            struct frame *up = F;
            if (p->def) {
                F = f;
                fp[i] = ev(p->def, f);
                F = up;
            } else fp[i] = NILV;
        }
        val v = fp[i];
        if (lang == CPP) {
            extern val cpp_bind_param(struct param * p, val v, struct tenv * te);
            fp[i] = cpp_bind_param(p, v, f->te);
            continue;
        }
        if (p->tag ? v.t != p->tag || v.k : p->ty != NULL) fp[i] = conv(v, p->ty, f->te);
    }
}

val call_func(struct func *fn, val self, val *a, int n, struct fun *clo, struct node *site) {
    if (fn->nat) return fn->nat(self, a, n);
    struct frame f;
    val *fp = a, r;
    if (UNLIKELY(a + n != SP)) {
        fp = SP;
        if (n) memcpy(fp, a, n * sizeof *a);
    }
    SP = fp + MAX(fn->nslots, n);
    if (UNLIKELY(SP + 256 > stack_hi || (char *)&f < c_limit)) stack_full();
    f.fp = fp, f.self = self, f.fn = fn, f.clo = clo, f.up = F, f.ctl = 0, f.line = fn->line, f.nclean = nclean,
    f.label = NULL, f.ret = NILV, f.deep = f.loop = NULL;
    f.te = clo ? clo->te : self.t == T_OBJ ? self.in->te : NULL;
    if (UNLIKELY(fn->gen) && !(lang == RUST && clo && clo->te)) f.te = L->bind(fn, self, fp, n, site);
    // what the call needs ends with the expression around it
    if (lang == CPP) bind_slow(fn, fp, n, &f), f.nclean = nclean;
    else if (UNLIKELY(n != fn->np || fn->vari)) bind_slow(fn, fp, n, &f);
    else
        for (int i = 0; i < n; i++) {
            struct param *p = &fn->ps[i];
            if (p->tag ? fp[i].t != p->tag || fp[i].k : p->ty != NULL) fp[i] = conv(fp[i], p->ty, f.te);
        }
    F = &f;
    if (UNLIKELY(fn->inits != NULL)) ev(fn->inits, &f);
    if (UNLIKELY(fn->deep)) r = deep_body(fn, &f);
    else {
        r = EV(fn->body, &f);
        if (f.ctl == CTL_RETURN || !fn->expr) r = f.ret;
    }
    if (UNLIKELY(nclean > f.nclean)) clean_keep(f.nclean, r);
    if (UNLIKELY(r.t == T_FUN && lang == RUST)) rust_escape(r, fp, SP);
    struct type *t = fn->ret;
    if (t && !fn->retref && lang != CPP) {
        if (t->k == TY_PRIM && !t->boxed && r.t == t->tag) r.k = 0;
        else r = conv(r, t, f.te);
    }
    F = f.up, SP = fp;
    return r;
}

val call_body(struct node *body, struct func *fn, val self, struct tenv *te) {
    struct frame f = { .fp = SP, .self = self, .fn = fn, .te = te, .up = F, .line = body->line, .nclean = nclean };
    SP += fn->nslots;
    if (UNLIKELY(SP + 256 > stack_hi || (char *)&f < c_limit)) stack_full();
    F = &f;
    val r = ev(body, &f);
    if (nclean > f.nclean) clean_keep(f.nclean, r);
    F = f.up, SP = f.fp;
    return r;
}

val call_val(val fn, val *a, int n) {
    fn = follow(fn);
    if (fn.t == T_FUN) {
        if (fn.f->nat) return fn.f->nat(fn.f, a, n);
        return call_func(fn.f->fn, fn.f->self, a, n, fn.f, NULL);
    }
    return L->method(fn, NULL, a, n, NULL);  // an object that can be called
}

val call1(val fn, val a) { return call_val(fn, &a, 1); }

val call2(val fn, val a, val b) {
    val v[2] = { a, b };
    return call_val(fn, v, 2);
}

val call_method(val self, struct sym *m, val *a, int n, struct node *site) {
    val at = self;
    if (lang == RUST && self.t == T_REF) self = follow(self);
    if (self.t == T_OBJ) {
        struct func *fn = pick_method(self.in->c, m, a, n, self.in->te, NULL);
        if (fn && !fn->abstr) return call_func(fn, lang == RUST ? pass_self(fn, at, self) : self, a, n, NULL, site);
    }
    return L->method(at, m, a, n, site);
}

val call_name(val self, const char *m, val *a, int n) {
    return call_method(self, intern(m, (int)strlen(m)), a, n, NULL);
}

// ---- the rest of ev, out of its way so that its own stack frame stays small ---------------------
static int args(struct node *n, struct frame *f, val **base)  // puts the arguments on the stack

{
    val *a = *base = SP;
    int k = 0;
    SP += n->slot;
    for (struct node *x = n->b; x; x = x->next) a[k++] = EV(x, f);
    return k;
}

static NOINLINE val do_call(struct node *n, struct frame *f) {
    if (lang == CPP) return cpp_call(n, f);
    val *a, r, callee = NILV;
    if (n->a) callee = ev(n->a, f);
    int k = args(n, f, &a);
    struct func *fn = n->p;
    f->line = n->line;
    if (n->a) r = call_val(callee, a, k);
    else {
        if (!n->q) {  // more than one function has this name
            bool one;
            if (lang == JAVA) pick_args = n->b;
            fn = pick(fn, a, k, f->te, &one);
            if (!fn) L->method(NOVAL, n->s, a, k, n);
            if (one && !n->lin) n->p = fn, n->q = 1;
        }
        r = call_func(fn, fn->stat || !fn->c ? NILV : f->self, a, k, NULL, n);
    }
    SP = a;
    return r;
}

static NOINLINE val do_method(struct node *n, struct frame *f) {
    if (lang == CPP) return cpp_mcall(n, f);
    val *a, r, self = lang == JAVA ? EV(n->a, f) : place(n->a, f), at = self;
    *SP++ = self;  // the collector must see it while the arguments run
    int k = args(n, f, &a);
    f->line = n->line;
    if (self.t == T_REF) self = follow(self);
    if (LIKELY(self.t == T_OBJ)) {
        struct cls *c = self.in->c;
        struct func *fn;
        if (LIKELY(n->p == c)) fn = n->p2;
        else {
            bool one = false;
            if (lang == JAVA) pick_args = n->b;
            fn = pick_method(c, n->s, a, k, self.in->te, &one);
            pick_args = NULL;
            if (fn && fn->abstr) fn = NULL;
            if (fn && one && !n->lin) n->p = c, n->p2 = fn;
        }
        if (fn) {
            r = call_func(fn,
                fn->stat                                     ? NILV
                    : lang == RUST && (raii || !fn->selfref) ? rust_self(n, fn, at, self, f)
                    : fn->selfref == 2 && at.t == T_REF      ? at
                                                             : self,
                a, k, NULL, n);
            SP = a - 1;
            return r;
        }
    }
    int nc = nclean;
    if (raii && lang == RUST) at = rust_consume(n, at, f);
    r = L->method(lang == JAVA ? self : at, n->s, a, k, n);
    // it gave itself
    if (UNLIKELY(nclean > nc) && !cleans[nc].slot && r.t == at.t && r.o == at.o) r = rust_same(n, r, nc);
    SP = a - 1;
    return r;
}

val new_object(struct cls *c, struct tenv *te, val *a, int n, struct node *site) {
    extern val java_new(struct cls * c, val * a, int n, struct node *site),
        cpp_new(struct cls * c, struct tenv * te, val * a, int n, struct node *site);
    return lang == JAVA ? java_new(c, a, n, site) : cpp_new(c, te, a, n, site);
}

static NOINLINE val do_lambda(struct node *n, struct frame *f) {
    if (lang == CPP) return cpp_lambda(n, f);
    struct func *fn = n->p;
    struct fun *c = gc_new(K_FUN, sizeof *c + fn->ncap * sizeof(val));
    c->fn = fn, c->self = f->self, c->te = f->te, c->ncap = fn->ncap;
    *SP++ = vobj(T_FUN, c);
    for (int i = 0; i < fn->ncap; i++) {
        struct capture *p = &fn->cap[i];
        val *s = p->fromcap ? &f->clo->cap[p->from] : &f->fp[p->from];
        if (p->byref) c->cap[i] = s->t == T_REF && p->fromcap && f->fn->cap[p->from].byref ? *s : ref_slot(s);
        else if (lang == RUST) {
            c->cap[i] = p->fromcap && f->fn->cap[p->from].byref ? load(*s) : *s;
            if (c->cap[i].t >= T_STR && c->cap[i].t != T_REF) {
                extern val rust_take(val * p, val v);
                c->cap[i] = rust_take(s, c->cap[i]);
            }
        } else c->cap[i] = *s;
    }
    SP--;
    return vobj(T_FUN, c);
}

static _Noreturn NOINLINE void no_index(struct node *n, val a, const char *what) {
    if (lang == JAVA && a.t == T_NIL) {
        struct type *t = java_static_type(n->a);
        t = t && t->k == TY_ARR ? t->arg[0] : NULL;
        java_null(n->a, "Cannot %s %s array", what,
            !t || t->k != TY_PRIM || t->boxed        ? "object"
                : t->tag == T_BOOL || t->tag == T_I8 ? "byte/boolean"
                                                     : type_str(t));
    }
    syntax_error(n->line, 1,
        lang == JAVA      ? "array required, but %s found"
            : lang == CPP ? "no match for 'operator[]' (operand type is '%s')"
                          : "cannot index into a value of type `%s`",
        type_str(type_of(a)));
}

static NOINLINE val do_index(struct node *n, struct frame *f) {
    val a = EV(n->a, f);
    SP++[0] = a;
    val i = EV(n->b, f);
    SP--;
    f->line = n->line;
    a = follow(a), i = follow(i);
    if (a.t == T_ARR && IS_INT(i)) {
        if (UNLIKELY(i.u >= a.a->n)) bad_element(a.a, i);
        return aget(a.a, (u32)i.u);
    }
    val r;
    if (L->oper(E_INDEX, a, i, &r)) return lang == RUST ? r : follow(r);
    no_index(n, a, "load from");
}

static struct node *assigning;  // Java: the place "a.x" of "a.x = …", for messages

static NOINLINE val get_field(struct node *n, val o) {
    struct type *t;
    if (o.t == T_REF) o = follow(o);
    if (o.t == T_OBJ) {
        int i = n->lin ? n->slot : field_index(o.in->c, n->s);
        if (i >= 0) {
            n->p = o.in->c, n->slot = i;
            val v = o.in->f[i];
            return v.t == T_REF && lang == CPP ? follow(v) : v;
        }
    }
    val v = L->attr(o, n->s);
    if (v.t != T_TAGS) return v;
    if (o.t == T_NIL && lang == JAVA) {
        if (assigning == n) java_null(n->a, "Cannot assign field \"%s\"", n->s->s);
        java_null(n->a,
            n->s->s[0] == 'l' && !strcmp(n->s->s, "length") && (!(t = java_static_type(n->a)) || t->k == TY_ARR)
                ? "Cannot read the array length"
                : "Cannot read field \"%s\"",
            n->s->s);
    }
    if (lang == JAVA)
        syntax_error(n->line, 1, "cannot find symbol\n  symbol:   variable %s\n  location: class %s", n->s->s,
            type_str(type_of(o)));
    if (lang == CPP) syntax_error(n->line, 1, "'%s' has no member named '%s'", type_str(type_of(o)), n->s->s);
    syntax_error(n->line, 1, "no field `%s` on type `%s`", n->s->s, type_str(type_of(o)));
}

val place(struct node *n, struct frame *f) {
    val *p, a;
    switch (n->op) {
    case E_LOCAL: p = &f->fp[n->slot]; return p->t == T_REF ? *p : ref_slot(p);
    case E_LREF: return ref_slot(&f->fp[n->slot]);
    case E_CAP:
        p = &f->clo->cap[n->slot];
        return p->t == T_REF && (lang == CPP || f->fn->cap[n->slot].byref) ? *p : ref_slot(p);
    case E_TFIELD:
        a = f->self;
        if (a.t == T_REF) a = follow(a);
        p = &a.in->f[n->slot];
        return p->t == T_REF && lang == CPP ? *p : ref_slot(p);
    case E_SFIELD:
        p = &((struct field *)n->p)->sv;
        if (UNLIKELY(n->q)) ev(n, f);
        return p->t == T_REF && lang == CPP ? *p : ref_slot(p);
    case E_FIELD:
        if (lang == CPP) return L->place(n, f);
        a = place(n->a, f);
        if (a.t == T_REF) a = follow(a);
        if (a.t == T_OBJ) {
            int i = a.in->c == n->p || n->lin ? n->slot : field_index(a.in->c, n->s);
            if (i >= 0) {
                n->p = a.in->c, n->slot = i;
                return ref_slot(&a.in->f[i]);
            }
        } else if (a.t == T_ARR && a.a->h.flag == A_TUPLE && !a.a->h.ek && a.a->n) {
            int i = isdigit((u8)n->s->s[0]) ? atoi(n->s->s) : -1;
            if (i >= 0 && i < (int)a.a->n) return ref_slot(&((val *)adata(a.a))[i]);
        }
        if (lang == JAVA || a.t == T_OBJ || a.t == T_ARR) return get_field(n, a);
        return L->place(n, f);
    case E_INDEX: {
        if (lang == CPP) return cpp_index(n, f);
        a = place(n->a, f);
        SP++[0] = a;
        val i = EV(n->b, f), at = a;
        SP--;
        f->line = n->line;
        a = follow(a), i = follow(i);
        if (a.t == T_ARR && IS_INT(i)) {
            if (UNLIKELY(i.u >= a.a->n)) bad_element(a.a, i);
            return ref_elem(a.a, (u32)i.u);
        }
        val r;
        if (L->oper(E_INDEX, at, i, &r)) return r;
        no_index(n, a, assigning == n ? "store to" : "load from");
    }
    case E_CALL: return do_call(n, f);
    case E_METHOD: return do_method(n, f);
    case E_CONST: return n->v;
    default: return L->place(n, f);
    }
}

static NOINLINE val do_opset(struct node *n, struct frame *f) {
    val r = place(n->a, f), v, x;
    if (r.t != T_REF) {
        if (lang == JAVA || r.t < T_STR) syntax_error(n->line, 1, "this value cannot be changed");
        r = (val){ .t = T_REF, .k = AT_OBJ, .o = r.o };
    }
    SP++[0] = r;
    if (lang == JAVA) {
        val old = load(r);
        SP++[0] = old;
        v = EV(n->b, f);
        SP--;
        f->line = n->line;
        x = arith_at(n, n->q, old, v);
        store(r, x);
    } else {
        v = EV(n->b, f);
        f->line = n->line;
        val to = r;
        if (lang == RUST)  // "*r += 1", or "r" is itself a reference
            for (val y; to.t == T_REF && (y = load(to)).t == T_REF;) to = y;
        val old = load(to);
        if (old.t >= T_STR || follow(v).t >= T_STR) {
            if (L->oper(n->q << 8, to, v, &x)) {
                SP--;
                return x;
            }
        }
        x = arith(n->q, old, v);
        store(to, x);
        if (lang == CPP) x = r;
    }
    SP--;
    return lang == JAVA ? load(r) : x;
}

static NOINLINE val do_step(struct node *n, struct frame *f)  // ++ and --

{
    int op = n->op;
    bool inc = op == E_INCPRE || op == E_INCPOST, post = op == E_INCPOST || op == E_DECPOST;
    val r = place(n->a, f), old;
    if (r.t != T_REF) r = (val){ .t = T_REF, .k = AT_OBJ, .o = r.o };
    old = load(r);
    val v = old, x;
    if (!IS_NUM(old)) {
        if (L->oper(op, r, NILV, &x)) return x;
        if (lang == JAVA && old.t == T_NIL) java_null_number(n->a, T_I32);
        bad_operands(E_ADD, old, vint(1));
    }
    if (IS_FLT(v)) v.d += inc ? 1 : -1;
    else v.i = narrow(v.i + (inc ? 1 : -1), v.t);
    store(r, v);
    return post ? old : lang == CPP ? r : v;
}

// Java: an error of close() is noted in the first one
static NOINLINE void run_close(struct node *n, struct frame *f, val exc) {
    struct handler h;
    h.up = H, h.f = f, h.sp = SP, h.nclean = nclean;
    if (setjmp(h.jb)) {
        F = f, SP = h.sp;
        if (h.exc.o != exc.o) call_name(exc, "addSuppressed", &h.exc, 1);
        return;
    }
    H = &h;
    ev(n->c, f);
    H = h.up;
}

static NOINLINE val run_try(struct node *n, struct frame *f) {
    struct handler h;
    volatile int phase = 0;
    volatile bool pending = false;
    val r = NILV;
    h.up = H, h.f = f, h.sp = SP, h.nclean = nclean;
    if (setjmp(h.jb)) {
        struct node *c = NULL;
        F = f, SP = h.sp, f->ctl = 0;
        if (phase == 0) {
            for (c = n->b; c; c = c->next) {
                struct type **t = c->p;
                bool hit = !t;
                for (int i = 0; i < c->q && !hit; i++) {
                    extern bool java_isa(val v, struct type * t);
                    hit = java_isa(h.exc, t[i]);
                }
                if (hit) break;
            }
        }
        if (c) {
            phase = 1;
            if (n->c) H = &h;
            if (c->slot >= 0) f->fp[c->slot] = h.exc;
            r = ev(c->a, f);
            if (n->c) H = h.up;
        } else pending = true;
    } else {
        H = &h;
        r = ev(n->a, f);
        H = h.up;
    }
    if (n->c) {
        int ctl = f->ctl;
        val ret = f->ret, exc = h.exc;
        struct sym *lab = f->label;
        SP++[0] = ret, SP++[0] = exc, SP++[0] = r;
        f->ctl = 0;
        if (n->lin && pending) run_close(n, f, exc);
        else ev(n->c, f);
        SP -= 3;
        if (f->ctl) return NILV;
        f->ctl = ctl, f->ret = ret, f->label = lab;
        if (pending) throw_val(exc);
    }
    if (pending) throw_val(h.exc);
    return r;
}

static NOINLINE val each_number(struct node *n, struct frame *f)  // Rust: for i in a..b

{
    val a = follow(EV(n->a->a, f)), b = follow(EV(n->a->b, f));
    if (f->ctl) return NILV;
    int t = a.t == T_INT ? b.t : a.t, nc = nclean;
    if (!IS_INT(a) || !IS_INT(b)) return NOVAL;
    f->line = n->line;
    if (t == T_U64 ? a.u > b.u : a.i > b.i) return NILV;
    u64 left = b.u - a.u + (n->a->q & 4 ? 1 : 0);
    for (i64 i = a.i; left; left--, i++) {
        if (t == T_CHAR && i == 0xD800) left -= 0x800, i += 0x800;
        val x = mk(t, i);
        f->fp[n->slot] = n->ty ? conv(x, n->ty, f->te) : x;
        if (n->c) L->ev(n, f);
        if (UNLIKELY(--budget < 0)) thr_yield();
        ev(n->d, f);
        if (UNLIKELY(nclean > nc)) clean_to(nc);
        if (UNLIKELY(f->ctl)) {
            bool mine = !f->label || f->label == n->s;
            if (f->ctl == CTL_BREAK && mine) {
                f->ctl = 0, f->label = NULL;
                break;
            }
            if (f->ctl != CTL_CONTINUE || !mine) break;
            f->ctl = 0, f->label = NULL;
        }
    }
    return NILV;
}

static NOINLINE val run_each(struct node *n, struct frame *f) {
    if (lang == CPP) return cpp_each(n, f);
    val src, x;
    if (n->a->op == E_RANGE && lang == RUST && n->a->a && n->a->b) {
        x = each_number(n, f);
        if (x.t != T_TAGS) return NILV;
    }
    src = EV(n->a, f);
    if (UNLIKELY(f->ctl)) return NILV;
    f->line = n->line;
    SP++[0] = src;
    val s = follow(src);
    int nc = nclean;
    if (s.t == T_ARR) {
        struct arr *a = s.a;
        u32 mod = a->mod;
        // Rust: the loop owns the list; what it does not take out ends with it
        bool whole = UNLIKELY(raii) && src.t == T_ARR && s.x != 1 && !a->h.ek;
        if (whole) clean_add(NULL, s), nc++;
        for (u32 i = 0; lang == JAVA ? i != a->n : i < a->n; i++) {
            if (lang == JAVA) {
                if (UNLIKELY(a->mod != mod && a->h.flag != A_ARRAY))
                    throw_new("java.util.ConcurrentModificationException", NULL);
                x = aget(a, i);
            } else {  // Rust: "&mut list" gives references
                x = src.t == T_REF ? ref_elem(a, i) : aget(a, i);
                if (UNLIKELY(raii) && x.t >= T_STR && x.t != T_REF && s.x) x.x = s.x;  // borrowed, like the list
            }
            if (n->ty) x = conv(x, n->ty, f->te);
            if (n->c) L->ev(n, (f->fp[n->slot] = x, f));  // takes it apart
            else f->fp[n->slot] = x;
            if (UNLIKELY(whole)) ((val *)adata(a))[i] = NILV;
            if (UNLIKELY(--budget < 0)) thr_yield();
            ev(n->d, f);
            if (UNLIKELY(nclean > nc)) clean_to(nc);
            if (UNLIKELY(f->ctl)) {
                bool mine = !f->label || f->label == n->s;
                if (f->ctl == CTL_BREAK && mine) {
                    f->ctl = 0, f->label = NULL;
                    break;
                }
                if (f->ctl != CTL_CONTINUE || !mine) break;
                f->ctl = 0, f->label = NULL;
            }
        }
        if (UNLIKELY(whole)) clean_keep(nc - 1, f->ret);
        SP--;
        return NILV;
    }
    val it = iter_of(src, n->q);
    SP[-1] = it;
    while (iter_next(it.it, &x)) {
        if (n->ty) x = conv(x, n->ty, f->te);
        f->fp[n->slot] = x;
        if (n->c) L->ev(n, f);
        if (UNLIKELY(--budget < 0)) thr_yield();
        ev(n->d, f);
        if (UNLIKELY(nclean > nc)) clean_to(nc);
        if (UNLIKELY(f->ctl)) {
            bool mine = !f->label || f->label == n->s;
            if (f->ctl == CTL_BREAK && mine) {
                f->ctl = 0, f->label = NULL;
                break;
            }
            if (f->ctl != CTL_CONTINUE || !mine) break;
            f->ctl = 0, f->label = NULL;
        }
    }
    SP--;
    return NILV;
}

static NOINLINE val deep_loop(struct node *n, struct frame *f)  // a loop with "break" in the middle of an expression

{
    jmp_buf jb, *old = f->loop;
    struct handler *h = H;
    val *sp = SP;
    volatile bool first = true;
    val r = NILV;
    f->loop = &jb;
    n->w = 0;  // from now on as usual
    for (;;) {
        if (!setjmp(jb)) {
            if (!first && n->op == E_FOR) {
                struct node *init = n->a;
                n->a = NULL, r = ev(n, f), n->a = init;
            } else r = ev(n, f);
            break;
        }
        H = h, SP = sp, F = f;
        bool mine = !f->label || f->label == n->s;
        if (f->ctl == CTL_CONTINUE && mine && n->op != E_EACH) {
            f->ctl = 0, f->label = NULL, first = false;
            continue;
        }
        if (f->ctl == CTL_BREAK && mine) f->ctl = 0, f->label = NULL, r = f->ret;
        break;
    }
    n->w = 1, f->loop = old;
    return r;
}

static NOINLINE val jump(struct node *n, struct frame *f)  // break, continue, return

{
    val r = NILV;
    if (n->op == E_RETURN && lang == CPP) return cpp_return(n, f);
    if (n->a) {
        r = EV(n->a, f);
        if (f->ctl) return NILV;
    }
    f->ret = r, f->label = n->s;
    f->ctl = n->op == E_BREAK ? CTL_BREAK
        : n->op == E_CONTINUE ? CTL_CONTINUE
        : n->op == E_YIELD    ? CTL_YIELD
                              : CTL_RETURN;
    if (n->q) longjmp(n->op == E_RETURN ? *f->deep : *f->loop, 1);
    return NILV;
}

// ---- one node -----------------------------------------------------------------------------------
#define FAST_ARITH(OP, WHAT, OVER)                                                                    \
    {                                                                                                 \
        if (lang == CPP) return flat(cpp_bin(n, f));                                                  \
        val a = EV(n->a, f), b = EV(n->b, f);                                                         \
        if (LIKELY(a.t == b.t)) {                                                                     \
            if (LIKELY(a.t == T_I32)) {                                                               \
                i64 r = a.i OP b.i;                                                                   \
                if (UNLIKELY(r != (i32)r)) f->line = n->line, r = over(r, T_I32, WHAT);               \
                return mk(T_I32, r);                                                                  \
            }                                                                                         \
            if (a.t == T_F64) return vdbl(a.d OP b.d);                                                \
            if (lang == RUST) {                                                                       \
                i64 r;                                                                                \
                u64 q;                                                                                \
                if (a.t == T_U64 && LIKELY(!OVER(a.u, b.u, &q))) return vsize(q);                     \
                if ((a.t == T_I64 || a.t == T_INT) && LIKELY(!OVER(a.i, b.i, &r))) return mk(a.t, r); \
            }                                                                                         \
        }                                                                                             \
        f->line = n->line;                                                                            \
        if (a.t >= T_STR) {                                                                           \
            SP++[0] = a, SP++[0] = b;                                                                 \
            a = arith_at(n, n->op, a, b);                                                             \
            SP -= 2;                                                                                  \
            return a;                                                                                 \
        }                                                                                             \
        return arith_at(n, n->op, a, b);                                                              \
    }
#define FAST_CMP(OP)                                                                                                   \
    {                                                                                                                  \
        if (lang == CPP) return flat(cpp_bin(n, f));                                                                   \
        val a = EV(n->a, f), b = EV(n->b, f);                                                                          \
        if (LIKELY(a.t == b.t &&                                                                                       \
                ((1u << a.t) & (1u << T_I32 | 1u << T_I64 | 1u << T_INT | 1u << T_CHAR | 1u << T_U8 | 1u << T_U32)) && \
                !a.k))                                                                                                 \
            return vbool(a.i OP b.i);                                                                                  \
        if (a.t == T_U64 && b.t == T_U64) return vbool(a.u OP b.u);                                                    \
        if (a.t == T_F64 && b.t == T_F64 && !a.k) return vbool(a.d OP b.d);                                            \
        f->line = n->line, op_site = n;                                                                                \
        a = compare(n->op, a, b);                                                                                      \
        op_site = NULL;                                                                                                \
        return a;                                                                                                      \
    }
#define LOOP_CTL()                                        \
    if (UNLIKELY(--budget < 0)) thr_yield();              \
    if (UNLIKELY(f->ctl)) {                               \
        bool mine = !f->label || f->label == n->s;        \
        if (f->ctl == CTL_BREAK && mine) {                \
            f->ctl = 0, f->label = NULL;                  \
            break;                                        \
        }                                                 \
        if (f->ctl != CTL_CONTINUE || !mine) return NILV; \
        f->ctl = 0, f->label = NULL;                      \
    }

val ev(struct node *n, struct frame *f) {
    switch (n->op) {
    case E_NOP: return NILV;
    case E_CONST: return n->v;
    case E_LOCAL: {
        val v = f->fp[n->slot];
        return v.t == T_REF ? follow(v) : v;
    }
    case E_LREF: return f->fp[n->slot];
    case E_CAP: {
        val v = f->clo->cap[n->slot];
        if (v.t != T_REF) return v;
        return lang == CPP ? follow(v) : f->fn->cap[n->slot].byref ? load(v) : v;
    }
    case E_TFIELD: {
        val s = f->self;
        if (s.t == T_REF) s = follow(s);
        val v = s.in->f[n->slot];
        return v.t == T_REF && lang == CPP ? follow(v) : v;
    }
    case E_SFIELD: {
        if (UNLIKELY(n->q)) L->ev(n, f);  // the class may still have to be set up
        val v = ((struct field *)n->p)->sv;
        return v.t == T_REF && lang == CPP ? follow(v) : v;
    }
    case E_FIELD: {
        if (UNLIKELY(!n->p) && lang == CPP) return follow(cpp_field(n, place(n->a, f)));
        val o = EV(n->a, f);
        if (LIKELY(o.t == T_OBJ && o.in->c == n->p)) {
            val v = o.in->f[n->slot];
            return v.t == T_REF && lang == CPP ? follow(v) : v;
        }
        f->line = n->line;
        if (lang == CPP) return follow(cpp_field(n, o));
        return get_field(n, o);
    }
    case E_INDEX: {
        if (lang == CPP) return follow(cpp_index(n, f));
        val a = EV(n->a, f);
        if (UNLIKELY(n->b->op != E_CONST && n->b->op != E_LOCAL && n->b->op != E_LREF)) {
            SP++[0] = a;
            val i = ev(n->b, f);
            SP--;
            if (LIKELY(a.t == T_ARR && i.t == T_I32 && i.u < a.a->n)) return aget(a.a, (u32)i.u);
            f->line = n->line;
            a = follow(a), i = follow(i);
            if (a.t == T_ARR && IS_INT(i)) return i.u < a.a->n ? aget(a.a, (u32)i.u) : (bad_element(a.a, i), NILV);
            val r;
            if (L->oper(E_INDEX, a, i, &r)) return r;
            no_index(n, a, "load from");
        }
        val i = EV(n->b, f);
        if (LIKELY(a.t == T_ARR && IS_INT(i) && i.u < a.a->n)) return aget(a.a, (u32)i.u);
        return do_index(n, f);
    }
    case E_CALL: {
        val r = do_call(n, f);
        return r.t == T_REF && lang == CPP ? follow(r) : r;
    }
    case E_METHOD: {
        val r = do_method(n, f);
        return r.t == T_REF && lang == CPP ? follow(r) : r;
    }
    case E_LAMBDA: return do_lambda(n, f);

    case E_COPY: {  // Rust: the value of a place is used
        val v = EV(n->a, f);
        if (LIKELY(v.t < T_STR || v.t == T_STR)) return v;
        return rust_take_out(n, v, f);
    }
    case E_ADD: FAST_ARITH(+, "add", __builtin_add_overflow)
    case E_SUB: FAST_ARITH(-, "subtract", __builtin_sub_overflow)
    case E_MUL: FAST_ARITH(*, "multiply", __builtin_mul_overflow)
    case E_DIV:
    case E_MOD: {
        if (lang == CPP) return flat(cpp_bin(n, f));
        val a = EV(n->a, f), b = EV(n->b, f);
        if (a.t == T_I32 && b.t == T_I32 && b.i > 0)
            return mk(T_I32, n->op == E_DIV ? (i32)a.i / (i32)b.i : (i32)a.i % (i32)b.i);
        if (a.t == T_F64 && b.t == T_F64 && n->op == E_DIV) return vdbl(a.d / b.d);
        f->line = n->line;
        return arith_at(n, n->op, a, b);
    }
    case E_BAND:
    case E_BOR:
    case E_BXOR:
    case E_SHL:
    case E_SHR:
    case E_USHR: {
        if (lang == CPP) return flat(cpp_bin(n, f));
        val a = EV(n->a, f);
        if (a.t >= T_STR) SP++[0] = a;
        val b = EV(n->b, f);
        if (a.t >= T_STR) SP--;
        f->line = n->line;
        return arith_at(n, n->op, a, b);
    }
    case E_LT: FAST_CMP(<)
    case E_LE: FAST_CMP(<=)
    case E_GT: FAST_CMP(>)
    case E_GE: FAST_CMP(>=)
    case E_EQ: FAST_CMP(==)
    case E_NE: FAST_CMP(!=)
    case E_CMP3: return flat(cpp_bin(n, f));
    case E_NEG: {
        if (lang == CPP) return flat(cpp_unary(n, f));
        val a = EV(n->a, f);
        if (a.t == T_F64) return vdbl(-a.d);
        if (a.t == T_I32 && a.i != INT32_MIN) return mk(T_I32, -a.i);
        f->line = n->line, op_site = n;
        a = unary(E_NEG, a);
        op_site = NULL;
        return a;
    }
    case E_NOT: {
        if (lang == CPP) return flat(cpp_unary(n, f));
        val a = EV(n->a, f);
        if (LIKELY(a.t == T_BOOL)) return vbool(!a.i);
        return unary(E_NOT, a);
    }
    case E_POS:
    case E_BNOT: return lang == CPP ? flat(cpp_unary(n, f)) : unary(n->op, EV(n->a, f));
    case E_AND: return vbool(truthy(EV(n->a, f)) && truthy(EV(n->b, f)));
    case E_OR: return vbool(truthy(EV(n->a, f)) || truthy(EV(n->b, f)));
    case E_COND:
        if (lang == CPP) return follow(cpp_choose(n, f));
        return truthy(EV(n->a, f)) ? EV(n->b, f) : EV(n->c, f);
    case E_COMMA: ev(n->a, f); return EV(n->b, f);

    case E_SET: {
        struct node *t = n->a;
        if (lang == CPP) return follow(cpp_set(n, f));
        if (t->op == E_LOCAL || t->op == E_LREF) {
            val v = EV(n->b, f), *p = &f->fp[t->slot];
            if (UNLIKELY(f->ctl)) return NILV;
            if (LIKELY(p->t == v.t && p->k == v.k && v.t < T_STR)) return *p = v;
            if (raii && lang == RUST) rust_assign_var(p, v, f);
            else put(p, v);
            return *p;
        }
        assigning = t;
        val r = place(t, f);
        assigning = NULL;
        SP++[0] = r;
        val v = EV(n->b, f);
        SP--;
        if (UNLIKELY(f->ctl)) return NILV;
        f->line = n->line;
        if (raii && lang == RUST) {
            if (t->op == E_CAP && r.t == T_REF && r.k == AT_SLOT) return rust_assign_var(r.p, v, NULL), NILV;
            val old = load(r);
            if (old.t >= T_STR) L->destroy(old);
        }
        store(r, v);
        return lang == JAVA ? load(r) : NILV;
    }
    case E_OPSET: {
        struct node *t = n->a;
        if (t->op == E_LOCAL || t->op == E_LREF) {
            val *p = &f->fp[t->slot];
            if (p->t == T_I32 && !p->k && n->q <= E_MUL) {
                val b = EV(n->b, f);
                if (b.t == T_I32) {
                    i64 r = n->q == E_ADD ? p->i + b.i : n->q == E_SUB ? p->i - b.i : p->i * b.i;
                    if (UNLIKELY(r != (i32)r))
                        f->line = n->line,
                        r = over(r, T_I32,
                            n->q == E_ADD       ? "add"
                                : n->q == E_SUB ? "subtract"
                                                : "multiply");
                    return *p = mk(T_I32, r);
                }
                f->line = n->line;
                if (lang == RUST && IS_INT(b)) return *p = arith(n->q, *p, b), NILV;
                if (lang == CPP) b = follow(b);
                if (IS_NUM(b)) {
                    put(p, arith(n->q, *p, b));
                    return *p;
                }
                val x = arith_at(n, n->q, *p, b);
                put(p, x);
                return *p;
            }
        }
        val r = lang == CPP ? L->place(n, f) : do_opset(n, f);
        return r.t == T_REF ? follow(r) : r;
    }
    case E_INCPRE:
    case E_DECPRE:
    case E_INCPOST:
    case E_DECPOST: {
        if (n->a->op == E_LOCAL) {
            val *p = &f->fp[n->a->slot], old = *p;
            if (LIKELY(old.t == T_I32 && !old.x)) {
                p->i = (i32)(n->op == E_INCPRE || n->op == E_INCPOST ? (u32)old.i + 1 : (u32)old.i - 1);
                return n->op >= E_INCPOST ? old : *p;
            }
        }
        f->line = n->line;
        val r = lang == CPP ? L->place(n, f) : do_step(n, f);
        return r.t == T_REF ? follow(r) : r;
    }

    case E_BLOCK: {
        int nc = nclean;
        for (struct node *s = n->a; s; s = s->next) {
            f->line = s->line;
            ev(s, f);
            if (UNLIKELY(f->ctl)) {
                if (nclean > nc) clean_keep(nc, f->ret);
                return NILV;
            }
        }
        val r = NILV;
        if (n->b) f->line = n->b->line, r = EV(n->b, f);
        if (UNLIKELY(nclean > nc)) clean_keep(nc, r);
        return r;
    }
    case E_SEQ:  // statements without a scope of their own
        for (struct node *s = n->a; s; s = s->next) {
            f->line = s->line;
            ev(s, f);
            if (UNLIKELY(f->ctl)) return NILV;
        }
        return NILV;
    case E_DECL: {
        val v;
        if (lang == CPP) return cpp_decl(n, f);
        if (n->a) {
            v = EV(n->a, f);
            if (UNLIKELY(f->ctl)) return NILV;
            if (n->ty) {
                f->line = n->line;
                if (n->ty->k == TY_PRIM && !n->ty->boxed && v.t == n->ty->tag) v.k = 0;
                else if (UNLIKELY(v.t == T_NIL && n->ty->k == TY_PRIM && !n->ty->boxed && lang == JAVA))
                    java_null_number(n->a, n->ty->tag);
                else v = conv(v, n->ty, f->te);
            }
        } else v = defval(n->ty, f->te);
        f->fp[n->slot] = v;
        return NILV;
    }
    case E_IF:
        if (UNLIKELY(raii) && lang == RUST) return rust_scoped(n, f);
        if (truthy(EV(n->a, f))) return ev(n->b, f);
        return n->c && LIKELY(!f->ctl) ? ev(n->c, f) : NILV;
    case E_WHILE:
        if (UNLIKELY(n->w)) return deep_loop(n, f);
        if (UNLIKELY(raii) && lang == RUST) return rust_scoped(n, f);
        while (f->line = n->line, truthy(EV(n->a, f))) {
            ev(n->b, f);
            LOOP_CTL()
        }
        return NILV;
    case E_DO:
        do {
            ev(n->b, f);
            LOOP_CTL()
        } while (truthy(EV(n->a, f)));
        return NILV;
    case E_FOR: {
        int nc = nclean;
        if (n->a) ev(n->a, f);
        for (; !n->b || truthy(EV(n->b, f)); n->c ? (void)ev(n->c, f) : (void)0) {
            ev(n->d, f);
            LOOP_CTL()
            f->line = n->line;
        }
        if (nclean > nc) clean_to(nc);
        return NILV;
    }
    case E_LOOP:
        if (UNLIKELY(n->w)) return deep_loop(n, f);
        f->ret = NILV;
        for (;;) {
            ev(n->b, f);
            LOOP_CTL()
        }
        return f->ret;
    case E_EACH: return UNLIKELY(n->w) ? deep_loop(n, f) : run_each(n, f);
    case E_RETURN:
    case E_BREAK:
    case E_CONTINUE:
    case E_YIELD: return jump(n, f);
    case E_CATCH: return lang == CPP ? cpp_try(n, f) : run_try(n, f);
    default: return L->ev(n, f);
    }
}
