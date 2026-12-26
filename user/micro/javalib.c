// SPDX-License-Identifier: GPL-3.0-or-later
// The library of Micro Java, first part: classes, objects, exceptions. What is easier to say in Java stands in
// prelude.java.
#include "javalib.h"
#include "../apps/zones.h"

__asm__(".section .rodata\n.globl java_prelude\njava_prelude:\n.incbin \"user/micro/prelude.java\"\n.byte 0\n.text\n");

struct cls *j_class(const char *name) {
    const char *p = strrchr(name, '.');
    struct sym *s = intern(p ? p + 1 : name, (int)strlen(p ? p + 1 : name));
    for (int i = 0; i < nclasses; i++)
        if (classes[i]->name == s && classes[i]->lib) return classes[i];
    die("internal error: there is no class %s", name);
}

val j_static(const char *cls, const char *m, val *a, int n) {
    struct cls *c = j_class(cls);
    if (c->state != 2) java_class_init(c);
    return call_func(pick_method(c, intern(m, (int)strlen(m)), a, n, NULL, NULL), NILV, a, n, NULL, NULL);
}

val j_nat(int type) {
    static val *v;
    if (!v) v = mem(16 * sizeof *v);
    if (!v[type].t) v[type] = vobj(T_NAT, nat_new(type));
    return v[type];
}

// ---- names of classes ---------------------------------------------------------------------------
const char *java_box_name(int tag) {
    static const char *const n[T_TAGS] = { [T_BOOL] = "Boolean",
        [T_CHAR] = "Character",
        [T_I8] = "Byte",
        [T_I16] = "Short",
        [T_I32] = "Integer",
        [T_I64] = "Long",
        [T_F32] = "Float",
        [T_F64] = "Double" };
    return n[tag] ? n[tag] : "Object";
}

const char *java_box_full(int tag) {
    static char b[40];
    sprintf(b, "java.lang.%s", java_box_name(tag));
    return b;
}

// clang-format off
#define LIB(X) \
    X(java.lang, Object) X(java.lang, String) X(java.lang, StringBuilder) X(java.lang, StringBuffer) \
    X(java.lang, Math) X(java.lang, StrictMath) X(java.lang, System) X(java.lang, Number) X(java.lang, Record) \
    X(java.lang, Enum) X(java.lang, Class) X(java.lang, Runtime) X(java.lang, IO) X(java.lang, VM) X(java.lang, Void) \
    X(java.util, List) X(java.util, ArrayList) X(java.util, LinkedList) X(java.util, Vector) X(java.util, Stack) \
    X(java.util, Collection) X(java.util, SequencedCollection) X(java.util, AbstractList) X(java.util, Queue) \
    X(java.util, Deque) X(java.util, ArrayDeque) X(java.util, PriorityQueue) \
    X(java.util, Map) X(java.util, HashMap) X(java.util, LinkedHashMap) X(java.util, TreeMap) X(java.util, SortedMap) \
    X(java.util, NavigableMap) X(java.util, Hashtable) X(java.util, IdentityHashMap) X(java.util, WeakHashMap) \
    X(java.util, EnumMap) X(java.util, AbstractMap) X(java.util, Properties) \
    X(java.util, Set) X(java.util, HashSet) X(java.util, LinkedHashSet) X(java.util, TreeSet) X(java.util, SortedSet) \
    X(java.util, NavigableSet) X(java.util, EnumSet) X(java.util, Entry) X(java.util, SimpleEntry) \
    X(java.util, SimpleImmutableEntry) X(java.util, ListIterator) X(java.util, Arrays) X(java.util, Collections) \
    X(java.util, Scanner) X(java.util, Locale) \
    X(java.util.concurrent, ConcurrentHashMap) X(java.util.concurrent, ConcurrentMap) \
    X(java.util.concurrent, ConcurrentSkipListMap) X(java.util.concurrent, ConcurrentLinkedQueue) \
    X(java.util.concurrent, ConcurrentLinkedDeque) X(java.util.concurrent, CopyOnWriteArrayList) \
    X(java.util.stream, Stream) X(java.util.stream, IntStream) X(java.util.stream, LongStream) \
    X(java.util.stream, DoubleStream) X(java.util.regex, Pattern) X(java.util.regex, Matcher) \
    X(java.math, BigInteger) \
    X(java.io, BufferedReader) X(java.io, InputStreamReader) X(java.io, InputStream) X(java.io, FileReader) \
    X(java.io, FileWriter) X(java.io, BufferedWriter) X(java.io, PrintWriter) X(java.io, PrintStream) \
    X(java.io, StringReader) X(java.io, StringWriter) X(java.io, File) X(java.nio.file, Files) X(java.nio.file, Path) \
    X(java.nio.file, Paths) X(java.nio.charset, StandardCharsets) X(java.nio.charset, Charset)

// clang-format on
const char *java_full_name(struct sym *s) {
    if (java_box_tag(s->id)) return java_box_full(java_box_tag(s->id));
#define X(p, n) \
    if (s->id == N_##n) return #p "." #n;
    LIB(X)
#undef X
    return s->s;
}

bool java_known(struct sym *s) {
    if (java_box_tag(s->id)) return true;
    switch (s->id) {
#define X(p, n) case N_##n:
        LIB(X)
#undef X
        return true;
    }
    return false;
}

bool java_is_big(val v) { return v.t == T_NAT && v.na->type == J_BIG; }
bool java_is_decimal(val v) { return v.t == T_OBJ && v.in->c->lib && v.in->c->name->id == N_BigDecimal; }
struct type *j_type(const char *s) { return named(intern(s, (int)strlen(s))); }

struct type *java_type_of(val v) {
    static const char *const stream[] = { "Iterator", "Stream", "IntStream", "LongStream", "DoubleStream" };
    static const char *const other[] = { [J_OUT] = "PrintStream",
        [J_ERR] = "PrintStream",
        [J_IN] = "InputStream",
        [J_LOCALE] = "Locale",
        [J_RUNTIME] = "Runtime",
        [J_SCANNER] = "Scanner",
        [J_READER] = "BufferedReader",
        [J_WRITER] = "PrintWriter",
        [J_VIEW] = "Collection",
        [J_PATTERN] = "Pattern",
        [J_MATCHER] = "Matcher",
        [J_PATH] = "Path",
        [J_BIG] = "BigInteger" };
    if (v.t && v.t <= T_FLT) {  // the class of a number is Integer, not int
        static struct type *box[T_TAGS];
        if (!box[v.t]) box[v.t] = mktype(TY_PRIM), box[v.t]->tag = v.t, box[v.t]->boxed = 1;
        return box[v.t];
    }
    switch (v.t) {
    case T_STR: return j_type(v.o->flag ? "StringBuilder" : "String");
    case T_OBJ: return v.in->c->self;
    case T_FUN: return v.f->iface ? v.f->iface->self : j_type("Object");
    case T_ARR:
        if (v.a->h.flag == A_ARRAY) return v.a->ty;
        return j_type(v.a->h.flag == A_DEQUE ? "ArrayDeque"
                : v.a->h.flag == A_STACK     ? "Stack"
                : v.a->h.flag == A_HEAP      ? "PriorityQueue"
                : v.a->ty                    ? "LinkedList"
                                             : "ArrayList");
    case T_MAP:
        if (v.m->set)
            return j_type(v.m->kind == M_TREE ? "TreeSet" : v.m->kind == M_LINKED ? "LinkedHashSet" : "HashSet");
        return j_type(v.m->kind == M_TREE ? "TreeMap" : v.m->kind == M_LINKED ? "LinkedHashMap" : "HashMap");
    case T_ENT: return j_type("Entry");
    case T_IT: return j_type(stream[v.o->flag]);
    case T_TYPE: return j_type("Class");
    case T_NAT: return j_type(other[v.na->type]);
    }
    return j_type("Object");
}

static void class_text(struct str *o, struct type *t, bool full) {
    if (t->k == TY_ARR) {
        struct type *e = t->arg[0];
        if (!full) class_text(o, e, false), str_add(o, "[]", 2);
        else {
            static const char code[T_TAGS] = { [T_BOOL] = 'Z',
                [T_CHAR] = 'C',
                [T_I8] = 'B',
                [T_I16] = 'S',
                [T_I32] = 'I',
                [T_I64] = 'J',
                [T_F32] = 'F',
                [T_F64] = 'D' };
            str_ch(o, '[');
            if (e->k == TY_PRIM && !e->boxed) str_ch(o, (u32)code[e->tag]);
            else if (e->k == TY_ARR) class_text(o, e, true);
            else str_ch(o, 'L'), class_text(o, e, true), str_ch(o, ';');
        }
    } else if (t->k == TY_PRIM)
        str_fmt(o, "%s", t->boxed ? full ? java_box_full(t->tag) : java_box_name(t->tag) : type_str(t));
    else {
        struct cls *c = t->c ? t->c : java_known(t->name) ? NULL : java_find_class(NULL, t->name);
        str_fmt(o, "%s", c ? full ? c->full->s : c->name->s : full ? java_full_name(t->name) : t->name->s);
    }
}

const char *java_class_name(val v) {
    if (v.t <= T_FLT) return v.t == T_NIL ? "null" : java_box_full(v.t);
    struct str *o = str_room(40);
    class_text(o, java_type_of(v), true);
    return o->s;
}

// ---- values as text -----------------------------------------------------------------------------
u32 j_ident(struct obj *o) {
    static u32 next = 0x1b6d3586;
    if (!o->id) o->id = (next = next * 1103515245u + 12345u) & 0x7fffffff;
    return o->id;
}

struct func *j_user_method(struct cls *c, int id, int np) {
    for (; c; c = c->super)
        for (struct func *f = c->m; f; f = f->next)
            if (f->name->id == id && f->np == np && !f->stat && f->body) return f;
    return NULL;
}

val j_native_base(struct inst *in) {
    int i = in->c->lang ? field_index(in->c, S_super) : -1;
    return i < 0 ? NILV : in->f[i];
}

static struct cls *enum_class(struct cls *c)  // constants with a body have a class of their own

{
    while (c && c->unnamed && c->super && c->super->kind == C_ENUM) c = c->super;
    return c;
}

static void each_text(struct str *o, val it, val self) {
    val x;
    for (bool first = true; iter_next(it.it, &x); first = false) {
        if (!first) str_add(o, ", ", 2);
        if (x.t == self.t && x.o == self.o && x.t >= T_STR)
            str_add(o, self.t == T_MAP ? "(this Map)" : "(this Collection)", self.t == T_MAP ? 10 : 17);
        else to_text(o, x);
    }
}

void java_text(struct str *o, val v) {
    switch (v.t) {
    case T_NIL: str_add(o, "null", 4); break;
    case T_BOOL: str_fmt(o, v.i ? "true" : "false"); break;
    case T_I8: str_fmt(o, "%d", (int)v.i); break;
    case T_F32:
    case T_F64: j_dbl_text(o, v.d, v.t == T_F32); break;
    case T_ARR:
        if (v.a->h.flag == A_ARRAY) class_text(o, v.a->ty, true), str_fmt(o, "@%x", j_ident(v.o));
        else str_ch(o, '['), each_text(o, iter_of(v, 0), v), str_ch(o, ']');
        break;
    case T_MAP: str_ch(o, v.m->set ? '[' : '{'), each_text(o, iter_of(v, 0), v), str_ch(o, v.m->set ? ']' : '}'); break;
    case T_ENT: to_text(o, v.e->k), str_ch(o, '='), to_text(o, v.e->v); break;
    case T_OBJ: {
        struct func *f = j_user_method(v.in->c, N_toString, 0);
        if (f) {
            val r = call_func(f, v, SP, 0, NULL, NULL);
            if (r.t == T_STR) str_add(o, r.s->s, (int)r.s->len);
            else str_add(o, "null", 4);
            break;
        }
        struct cls *c = enum_class(v.in->c);
        if (c->kind == C_ENUM) to_text(o, v.in->f[0]);
        else if (c->kind == C_RECORD) {
            str_fmt(o, "%s[", c->name->s);
            for (int i = 0; i < c->nconsts; i++)
                str_fmt(o, "%s%s=", i ? ", " : "", c->f[i].name->s), to_text(o, v.in->f[i]);
            str_ch(o, ']');
        } else {
            val b = j_native_base(v.in);
            if (b.t) to_text(o, b);
            else str_fmt(o, "%s@%x", c->full->s, (u32)java_hash(v));
        }
        break;
    }
    case T_FUN: str_fmt(o, "%s$$Lambda@%x", java_main ? java_main->full->s : "Main", j_ident(v.o)); break;
    case T_TYPE: {
        struct type *t = v.ty;
        str_fmt(o, "%s", t->k == TY_PRIM && !t->boxed ? "" : t->c && t->c->kind == C_IFACE ? "interface " : "class ");
        class_text(o, t, true);
        break;
    }
    case T_NAT:
        if (v.na->type == J_VIEW) str_ch(o, '['), each_text(o, iter_of(v, 0), v), str_ch(o, ']');
        else if (v.na->type == J_BIG) j_big_text(o, v.na, 10);
        else if (v.na->type == J_PATTERN || v.na->type == J_PATH) to_text(o, v.na->a);
        else if (v.na->type == J_WRITER) to_text(o, v.na->b);
        else if (v.na->type == J_LOCALE) str_add(o, "en_US", 5);
        else str_fmt(o, "%s@%x", java_class_name(v), j_ident(v.o));
        break;
    default: str_fmt(o, "%s@%x", java_class_name(v), v.o ? j_ident(v.o) : 0);
    }
}

// ---- compareTo, equals, hashCode, instanceof ----------------------------------------------------
int java_cmp(val a, val b) {
    if (a.t == T_NIL)
        throw_new(
            "NullPointerException", "Cannot invoke \"java.lang.Comparable.compareTo(Object)\" because \"c1\" is null");
    if (b.t == T_NIL)
        throw_new("NullPointerException",
            a.t == T_STR       ? "Cannot read field \"value\" because \"anotherString\" is null"
                : a.t == T_I32 ? "Cannot read field \"value\" because \"anotherInteger\" is null"
                               : NULL);
    if (a.t == T_NIL || b.t == T_NIL) throw_new("NullPointerException", NULL);
    if (a.t == T_OBJ) {
        struct func *f = j_user_method(a.in->c, N_compareTo, 1);
        if (f) return (int)to_i(call_func(f, a, (val[]){ b }, 1, NULL, NULL));
        if (b.t == T_OBJ && a.in->c->nf > 1 && a.in->c->f[1].name == S_ordinal)
            return (int)(a.in->f[1].i - b.in->f[1].i);
    }
    if (a.t == T_NAT && b.t == T_NAT && a.na->type == J_BIG && b.na->type == J_BIG) return j_big_cmp(a.na, b.na);
    if (a.t == T_NAT && b.t == T_NAT && a.na->type == J_PATH) return cmp_val(a.na->a, b.na->a);
    if (a.t == b.t && a.t == T_STR) return cmp_val(a, b);
    java_bad_cast(a.t == T_OBJ ? a : b,
        a.t == T_OBJ       ? j_type("Comparable")
            : a.t <= T_FLT ? java_type_of(a)
                           : j_type(java_class_name(a)));
}

static bool list_like(val v) {
    return v.t == T_ARR && v.a->h.flag != A_ARRAY && v.a->h.flag != A_HEAP && v.a->h.flag != A_DEQUE;
}

bool java_eq(val a, val b) {
    if (a.t == T_OBJ) {
        if (b.t == T_OBJ && a.o == b.o) return true;
        struct func *f = j_user_method(a.in->c, N_equals, 1);
        if (f) return truthy(call_func(f, a, (val[]){ b }, 1, NULL, NULL));
        struct cls *c = a.in->c;
        if (c->kind == C_RECORD && b.t == T_OBJ && b.in->c == c) {
            for (int i = 0; i < c->nconsts; i++)
                if (!eq_val(a.in->f[i], b.in->f[i])) return false;
            return true;
        }
        val n = j_native_base(a.in);
        return n.t ? eq_val(n, b) : false;
    }
    if (b.t == T_OBJ && j_native_base(b.in).t) b = j_native_base(b.in);
    if (a.t == T_NAT && a.na->type == J_VIEW && a.na->i != IT_VALUE) a = vA(j_view_list(a.na));
    if (b.t == T_NAT && b.na->type == J_VIEW && b.na->i != IT_VALUE) b = vA(j_view_list(b.na));
    if (a.t == T_MAP && b.t == T_ARR && a.m->set) {  // a set and a view of keys
        val t = a;
        a = b, b = t;
    }
    if (a.t == T_ARR && b.t == T_MAP && b.m->set && a.a->h.flag == A_LIST) {
        if (a.a->n != b.m->n) return false;
        for (u32 i = 0; i < a.a->n; i++)
            if (!map_find(b.m, aget(a.a, i))) return false;
        return true;
    }
    if (a.t != b.t) return false;
    if (a.o == b.o) return true;
    switch (a.t) {
    case T_ARR:
        if (!list_like(a) || !list_like(b) || a.a->n != b.a->n) return false;
        for (u32 i = 0; i < a.a->n; i++)
            if (!eq_val(aget(a.a, i), aget(b.a, i))) return false;
        return true;
    case T_MAP:
        if (a.m->n != b.m->n || a.m->set != b.m->set) return false;
        for (struct ent *e = map_first(a.m), *g; e; e = map_next(a.m, e))
            if (!(g = map_find(b.m, e->k)) || (!a.m->set && !eq_val(e->v, g->v))) return false;
        return true;
    case T_ENT: return eq_val(a.e->k, b.e->k) && eq_val(a.e->v, b.e->v);
    case T_TYPE:
        return a.ty == b.ty || (a.ty->c && a.ty->c == b.ty->c) ||
            (!a.ty->c && !b.ty->c && a.ty->k == b.ty->k && a.ty->tag == b.ty->tag && a.ty->name == b.ty->name);
    case T_NAT:
        if (a.na->type == J_BIG && b.na->type == J_BIG) return j_big_cmp(a.na, b.na) == 0;
        if (a.na->type == J_PATH && b.na->type == J_PATH) return eq_val(a.na->a, b.na->a);
    }
    return false;
}

u64 java_hash(val v) {
    u32 h = 0;
    switch (v.t) {
    case T_NIL: return 0;
    case T_BOOL: return v.i ? 1231 : 1237;
    case T_I64: return (u32)(v.u ^ v.u >> 32);
    case T_F64: return v.d != v.d ? 0x7ff80000 : (u32)(v.u ^ v.u >> 32);
    case T_F32: {
        float f = (float)v.d;
        if (f != f) return 0x7fc00000;
        memcpy(&h, &f, 4);
        return h;
    }
    case T_STR:
        if (v.o->flag) return j_ident(v.o);
        if (v.s->hash) return v.s->hash;
        if (str_ascii(v.s))
            for (u32 i = 0; i < v.s->len; i++) h = h * 31 + (u8)v.s->s[i];
        else
            for (int i = 0, n = str_units(v.s); i < n; i++) h = h * 31 + str_unit(v.s, i);
        return v.s->hash = h;
    case T_OBJ: {
        struct func *f = j_user_method(v.in->c, N_hashCode, 0);
        if (f) return (u32)to_i(call_func(f, v, SP, 0, NULL, NULL));
        struct cls *c = v.in->c;
        if (c->kind == C_RECORD) {
            for (int i = 0; i < c->nconsts; i++) h = h * 31 + (u32)hash_val(v.in->f[i]);
            return h;
        }
        val n = j_native_base(v.in);
        return n.t ? hash_val(n) : j_ident(v.o);
    }
    case T_ARR:
        if (!list_like(v)) return j_ident(v.o);
        h = 1;
        for (u32 i = 0; i < v.a->n; i++) h = h * 31 + (u32)hash_val(aget(v.a, i));
        return h;
    case T_MAP:
        for (struct ent *e = map_first(v.m); e; e = map_next(v.m, e))
            h += (u32)hash_val(e->k) ^ (v.m->set ? 0 : (u32)hash_val(e->v));
        return h;
    case T_ENT: return (u32)hash_val(v.e->k) ^ (u32)hash_val(v.e->v);
    case T_TYPE: return (u32)((u64)v.ty >> 4);
    case T_NAT:
        if (v.na->type == J_BIG) return j_big_hash(v.na);
        if (v.na->type == J_PATH) return java_hash(self_text(v));
        return j_ident(v.o);
    default: return v.t < T_STR ? (u32)v.i : j_ident(v.o);
    }
}

bool java_isa(val v, struct type *t) {
    if (!t) return true;
    if (t->k == TY_PRIM) return v.t == t->tag;
    if (v.t == T_NIL) return false;
    if (t->k == TY_ARR)
        return v.t == T_ARR && v.a->h.flag == A_ARRAY &&
            ((t->arg[0]->k == TY_PRIM && !t->arg[0]->boxed ? t->arg[0]->tag : 0) == v.a->h.ek);
    int f = v.t == T_ARR ? v.a->h.flag : -1, nat = v.t == T_NAT ? v.na->type : -1;
    if (t->c) {
        if (v.t == T_OBJ) return is_sub(v.in->c, t->c);
        if (v.t == T_FUN) return t->c->kind == C_IFACE && (!v.f->iface || is_sub(v.f->iface, t->c));
        switch (t->c->name->id) {
        case N_Comparable: return v.t < T_OBJ || nat == J_BIG || nat == J_PATH;
        case N_CharSequence: return v.t == T_STR;
        case N_Iterable: return (f >= 0 && f != A_ARRAY) || (v.t == T_MAP && v.m->set) || nat == J_VIEW;
        case N_Iterator: return v.t == T_IT;
        case N_AutoCloseable:
        case N_Closeable:
        case N_Serializable:
        case N_Cloneable: return true;
        }
        return false;
    }
    int id = t->name->id;
    if (id == N_Object) return true;
    if (v.t == T_OBJ) {
        if (id == N_Record) return v.in->c->kind == C_RECORD;
        if (id == N_Enum) return v.in->c->nf > 1 && v.in->c->f[0].name == S_name;
        val b = j_native_base(v.in);
        return b.t ? java_isa(b, t) : false;
    }
    bool linked = f == A_LIST && v.a->ty, map = v.t == T_MAP && !v.m->set, set = v.t == T_MAP && v.m->set;
    switch (id) {
    case N_String: return v.t == T_STR && !v.o->flag;
    case N_StringBuilder:
    case N_StringBuffer: return v.t == T_STR && v.o->flag;
    case N_Number: return (IS_NUM(v) && v.t != T_CHAR) || nat == J_BIG;
    case N_List: return f == A_LIST || f == A_CONST || f == A_FIXED || f == A_STACK;
    case N_ArrayList: return f == A_LIST && !linked;
    case N_LinkedList: return linked;
    case N_Stack:
    case N_Vector: return f == A_STACK;
    case N_Queue: return f == A_DEQUE || f == A_HEAP || linked;
    case N_Deque: return f == A_DEQUE || linked;
    case N_ArrayDeque: return f == A_DEQUE;
    case N_PriorityQueue: return f == A_HEAP;
    case N_Collection: return (f >= 0 && f != A_ARRAY) || set || nat == J_VIEW;
    case N_Map: return map;
    case N_HashMap: return map && v.m->kind != M_TREE;
    case N_LinkedHashMap: return map && v.m->kind == M_LINKED;
    case N_TreeMap:
    case N_SortedMap:
    case N_NavigableMap: return map && v.m->kind == M_TREE;
    case N_Set: return set || (nat == J_VIEW && v.na->i != IT_VALUE);
    case N_HashSet: return set && v.m->kind != M_TREE;
    case N_LinkedHashSet: return set && v.m->kind == M_LINKED;
    case N_TreeSet:
    case N_SortedSet:
    case N_NavigableSet: return set && v.m->kind == M_TREE;
    case N_Entry: return v.t == T_ENT;
    case N_Stream: return v.t == T_IT && v.o->flag == S_OBJ;
    case N_IntStream: return v.t == T_IT && v.o->flag == S_INT;
    case N_LongStream: return v.t == T_IT && v.o->flag == S_LONG;
    case N_DoubleStream: return v.t == T_IT && v.o->flag == S_DBL;
    case N_Class: return v.t == T_TYPE;
    case N_Scanner: return nat == J_SCANNER;
    case N_BigInteger: return nat == J_BIG;
    }
    return v.t == T_NAT || v.t == T_IT || (v.t == T_ARR && f != A_ARRAY) || v.t == T_MAP || v.t == T_TYPE;
}

// ---- exceptions ---------------------------------------------------------------------------------
enum { X_MESSAGE, X_CAUSE, X_TRACE, X_SUPPRESSED };  // the fields of Throwable in prelude.java

static struct cls *throwable(void) {
    static struct cls *c;
    if (!c) c = j_class("Throwable");
    return c;
}

static val take_trace(void)  // pairs: function, line

{
    static struct type *longs;
    if (!longs) longs = mktype(TY_ARR), longs->narg = 1, longs->arg = mem(8), longs->arg[0] = prim(T_I64);
    struct arr *a = arr_new(A_ARRAY, T_I64, 0);
    struct frame *f = F;
    // the constructors of the exception itself
    while (f && f->fn && f->fn->c && f->fn->c->lib && is_sub(f->fn->c, throwable())) f = f->up;
    while (f && f->fn && f->fn->ctor && is_sub(f->fn->c, throwable())) f = f->up;
    for (int i = 0; f && i < 1024; f = f->up)
        if (f->fn && !f->fn->lib) apush(a, vlong((i64)f->fn)), apush(a, vlong(f->line)), i++;
    a->ty = longs;
    return vA(a);
}

val java_exception(const char *name, const char *msg) {
    val e = vobj(T_OBJ, new_inst(j_class(name), NULL));
    e.in->f[X_MESSAGE] = msg ? vstr(msg) : NILV;
    e.in->f[X_TRACE] = take_trace();
    return e;
}

static const char *func_name(struct func *f) { return !strcmp(f->name->s, "lambda") ? "lambda$main$0" : f->name->s; }

static const char *base_name(void) {
    const char *b = strrchr(file_name, '/');
    return b ? b + 1 : file_name;
}

static void trace_one(struct str *o, val e, const char *cap, int in, struct arr *outer, int depth) {
    if (e.t != T_OBJ || !is_sub(e.in->c, throwable()) || depth > 10) return;
    for (int i = 0; i < in; i++) str_ch(o, '\t');
    str_fmt(o, "%s", cap), to_text(o, e), str_ch(o, '\n');
    struct arr *t = e.in->f[X_TRACE].t == T_ARR ? e.in->f[X_TRACE].a : NULL;
    u32 n = t ? t->n / 2 : 0, same = 0;
    while (outer && same < n && same < outer->n / 2 &&
        aget(t, (n - same) * 2 - 1).i == aget(outer, outer->n - same * 2 - 1).i &&
        aget(t, (n - same) * 2 - 2).i == aget(outer, outer->n - same * 2 - 2).i)
        same++;
    for (u32 i = 0; i < n - same; i++) {
        struct func *f = (struct func *)aget(t, i * 2).i;
        for (int k = 0; k < in; k++) str_ch(o, '\t');
        str_fmt(o, "\tat %s.%s(%s:%d)\n", f->c ? f->c->full->s : "Main", func_name(f), base_name(),
            (int)aget(t, i * 2 + 1).i);
    }
    if (same) {
        for (int k = 0; k < in; k++) str_ch(o, '\t');
        str_fmt(o, "\t... %u more\n", same);
    }
    val s = e.in->f[X_SUPPRESSED];
    if (s.t == T_ARR)
        for (u32 i = 0; i < s.a->n; i++) trace_one(o, aget(s.a, i), "Suppressed: ", in + 1, t, depth + 1);
    trace_one(o, e.in->f[X_CAUSE], "Caused by: ", in, t, depth + 1);
}

static void trace_text(struct str *o, val e) { trace_one(o, e, "", 0, NULL, 0); }

void java_uncaught(val e) {
    struct str *o = str_new("Exception in thread \"main\" ", 27);
    trace_text(o, e);
    err_out(o->s, (int)o->len);
}

// ---- what prelude.java needs from below ---------------------------------------------------------
u64 j_random(void) {
    static u64 s;
    if (!s) {
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        s = (u64)t.tv_nsec * 1000003 ^ (u64)t.tv_sec ^ (u64)getpid() << 32;
    }
    u64 z = s += 0x9E3779B97F4A7C15ull;
    z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9ull, z = (z ^ z >> 27) * 0x94D049BB133111EBull;
    return z ^ z >> 31;
}

static i64 now_ns(int clock) {
    struct timespec t;
    clock_gettime(clock, &t);
    return t.tv_sec * 1000000000ll + t.tv_nsec;
}

const void *java_lock(val v) {
    static const char num[T_STR];
    return v.t == T_TYPE ? v.ty->c ? (const void *)v.ty->c : (const void *)v.ty
        : v.t < T_STR    ? (const void *)&num[v.t]
                         : (const void *)v.o;
}

static void thread_body(val t) { call_name(t, "go", NULL, 0); }

// seconds east of Greenwich at some time, and what the zone is called then
static val j_zone(const char *id, i64 at, bool name) {
    static const struct {
        const char *city, *country, *rule;
    } zones[] = { ZONES };
    const char *city = strrchr(id, '/'), *rule = NULL;
    char b[64], old[128], *had = getenv("TZ");
    snprintf(b, sizeof b, "%s", city ? city + 1 : id);
    for (char *p = b; *p; p++)
        if (*p == '_') *p = ' ';
    for (u32 i = 0; i < LEN(zones); i++)
        if (!strcmp(zones[i].city, b)) rule = zones[i].rule;
    if (!strcmp(id, "Z") || !strncmp(id, "GMT", 3) || !strncmp(id, "UT", 2) || *id == '+' || *id == '-')
        return name ? vstr(id) : vint(0);
    if (!rule) return name ? vstr(id) : vint(-1000000);
    if (had) snprintf(old, sizeof old, "%s", had);
    setenv("TZ", rule, 1), tzset();
    struct tm t = { 0 };
    time_t s = at;
    localtime_r(&s, &t);
    val r = name ? vstr(t.tm_zone) : vint(t.tm_gmtoff);
    if (had) setenv("TZ", old, 1);
    else unsetenv("TZ");
    tzset();
    return r;
}

static val vm_static(struct sym *m, val *a) {
    switch (m->id) {
    case N_trace: return take_trace();
    case N_printTrace: {
        struct str *o = str_room(200);
        trace_text(o, a[0]);
        err_out(o->s, (int)o->len);
        return NILV;
    }
    case N_traceText: {
        struct str *o = str_room(200);
        trace_text(o, a[0]);
        return vS(o);
    }
    case N_elements: {
        struct arr *t = a[0].a;
        struct cls *c = j_class("StackTraceElement");
        val r = java_array(c->self, (int)t->n / 2);
        for (u32 i = 0; i < t->n / 2; i++) {
            struct func *f = (struct func *)aget(t, i * 2).i;
            val v[4] = { vstr(f->c ? f->c->full->s : "Main"), vstr(func_name(f)), vstr(base_name()),
                vint(aget(t, i * 2 + 1).i) };
            aset(r.a, i, java_new(c, v, 4, NULL));
        }
        return r;
    }
    case N_threadDied: {
        struct str *o = str_room(200);
        str_fmt(o, "Exception in thread \"%s\" ", text_of(a[0])->s);
        trace_text(o, a[1]);
        err_out(o->s, (int)o->len);
        return NILV;
    }
    case N_compare: return vint(cmp_val(a[0], a[1]));
    case N_arity: {
        val f = a[0];
        if (f.t != T_FUN) return vint(2);
        if (f.f->fn) return vint(f.f->fn->np);
        if (f.f->ncap != 3) return vint(2);
        struct type *t = f.f->cap[0].ty;  // a method reference
        struct sym *s = (struct sym *)f.f->cap[1].p;
        if (!t) return vint(1);
        if (t->c) {
            struct func *g = find_method(t->c, s);
            return vint(g ? g->np + !g->stat : 1);
        }
        return vint(s->id == N_compareTo || s->id == N_compare || s->id == N_compareToIgnoreCase ? 2 : 1);
    }
    case N_sleep: thr_block("sleep", MAX(to_i(a[0]), 0) * 1000000); return vbool(thr_stopped());
    case N_start: thr_new(thread_body, a[0], truthy(a[1])); return NILV;
    case N_self: return thr_arg();
    case N_yield: thr_yield(); return NILV;
    case N_wait: return vint(lock_wait(java_lock(a[0]), java_lock(a[0]), to_i(a[1]) <= 0 ? -1 : to_i(a[1]) * 1000000));
    case N_owned: return vbool(lock_held(java_lock(a[0])) > 0);
    case N_interrupt: thr_stop(a[0], truthy(a[1])); return NILV;
    case N_state: return vint(thr_state(a[0]));
    case N_daemon: thr_daemon(truthy(a[0])); return NILV;
    case N_random: return vlong((i64)j_random());
    case N_now: return vlong(now_ns(CLOCK_REALTIME));
    case N_localNanos: {
        i64 t = now_ns(CLOCK_REALTIME);
        time_t s = t / 1000000000;
        struct tm tm;
        localtime_r(&s, &tm);
        return vlong(t + tm.tm_gmtoff * 1000000000ll);
    }
    case N_zone:
    case N_zoneName: return j_zone(j_str_arg(a[0])->s, to_i(a[1]), m->id == N_zoneName);
    case N_call: return call_val(a[0], NULL, 0);
    }
    return NOVAL;
}

// ---- static fields and methods ------------------------------------------------------------------
static val nocase(struct fun *me, val *a, int n) {
    return (void)me, (void)n, vint(cmp_val(j_case(a[0].s, false), j_case(a[1].s, false)));
}

val java_static_field(struct sym *c, struct sym *s) {
    int tag = java_box_tag(c->id);
    if (tag) {
        static const i64 lo[T_TAGS] = { [T_I8] = INT8_MIN,
            [T_I16] = INT16_MIN,
            [T_I32] = INT32_MIN,
            [T_I64] = INT64_MIN },
                         hi[T_TAGS] = { [T_CHAR] = 65535,
                             [T_I8] = INT8_MAX,
                             [T_I16] = INT16_MAX,
                             [T_I32] = INT32_MAX,
                             [T_I64] = INT64_MAX };
        switch (s->id) {
        case N_MAX_VALUE:
            return tag == T_F64 ? vdbl(1.7976931348623157e308)
                : tag == T_F32  ? (val){ .t = T_F32, .d = 3.4028234663852886e38 }
                                : mk(tag, hi[tag]);
        case N_MIN_VALUE:
            return tag == T_F64 ? vdbl(4.9406564584124654e-324)
                : tag == T_F32  ? (val){ .t = T_F32, .d = 1.401298464324817e-45 }
                                : mk(tag, lo[tag]);
        case N_MIN_NORMAL: return vdbl(2.2250738585072014e-308);
        case N_POSITIVE_INFINITY: return (val){ .t = (u8)tag, .d = INFINITY };
        case N_NEGATIVE_INFINITY: return (val){ .t = (u8)tag, .d = -INFINITY };
        case N_NaN: return (val){ .t = (u8)tag, .d = NAN };
        case N_TRUE: return box(vbool(true));
        case N_FALSE: return box(vbool(false));
        case N_SIZE: return vint(tag_size[tag] * 8);
        case N_BYTES: return vint(tag_size[tag]);
        }
        return NOVAL;
    }
    switch (c->id) {
    case N_Math:
    case N_StrictMath:
        return s->id == N_PI ? vdbl(M_PI) : s->id == N_E ? vdbl(M_E) : s->id == N_TAU ? vdbl(2 * M_PI) : NOVAL;
    case N_System:
        return s->id == N_out ? j_nat(J_OUT) : s->id == N_err ? j_nat(J_ERR) : s->id == N_in ? j_nat(J_IN) : NOVAL;
    case N_BigInteger:
        return s->id == N_ZERO ? j_big_int(0)
            : s->id == N_ONE   ? j_big_int(1)
            : s->id == N_TWO   ? j_big_int(2)
            : s->id == N_TEN   ? j_big_int(10)
                               : NOVAL;
    case N_StandardCharsets: return vstr("UTF-8");
    case N_Locale: return j_nat(J_LOCALE);
    case N_Pattern:
        return s->id == N_CASE_INSENSITIVE ? vint(2)
            : s->id == N_COMMENTS          ? vint(4)
            : s->id == N_MULTILINE         ? vint(8)
            : s->id == N_DOTALL            ? vint(32)
                                           : NOVAL;
    case N_String: return s->id == N_CASE_INSENSITIVE_ORDER ? vobj(T_FUN, fun_nat(nocase, 0, NILV)) : NOVAL;
    case N_File: return s->id == N_separator ? vstr("/") : s->id == N_separatorChar ? mk(T_CHAR, '/') : NOVAL;
    }
    return NOVAL;
}

val java_enum_static(struct cls *c, struct sym *m, val *a, int n) {
    if (c->state != 2) java_class_init(c);
    if (m->id == N_values) {
        val r = java_array(c->self, c->nconsts);
        for (int i = 0; i < c->nconsts; i++) aset(r.a, (u32)i, c->consts[i]);
        return r;
    }
    if (m->id == N_valueOf && n) {
        if (a[n - 1].t == T_NIL) throw_new("NullPointerException", "Name is null");
        for (int i = 0; i < c->nconsts; i++)
            if (eq_val(c->consts[i].in->f[0], a[n - 1])) return c->consts[i];
        char full[300];
        snprintf(full, sizeof full, "%s", c->full->s);
        for (char *p = full; *p; p++)
            if (*p == '$') *p = '.';
        throw_new("IllegalArgumentException", "No enum constant %s.%s", full, text_of(a[n - 1])->s);
    }
    return NOVAL;
}

static val system_static(struct sym *m, val *a, int n) {
    switch (m->id) {
    case N_currentTimeMillis: return vlong(now_ns(CLOCK_REALTIME) / 1000000);
    case N_nanoTime: return vlong(now_ns(CLOCK_MONOTONIC));
    case N_exit: leave(ARG(0));
    case N_lineSeparator: return vstr("\n");
    case N_identityHashCode: return vint(a[0].t >= T_STR ? (i64)j_ident(a[0].o) : 0);
    case N_gc: return NILV;
    case N_getenv: {
        const char *e = n ? getenv(j_str_arg(a[0])->s) : NULL;
        return e ? vstr(e) : NILV;
    }
    case N_getProperty: {
        const char *k = j_str_arg(a[0])->s, *v = NULL;
        char b[4096];
        if (!strcmp(k, "java.version")) v = "25";
        else if (!strcmp(k, "java.vendor")) v = "Micro Java";
        else if (!strcmp(k, "os.name")) v = "Linux";
        else if (!strcmp(k, "os.arch")) v = "amd64";
        else if (!strcmp(k, "user.name")) v = getenv("USER");
        else if (!strcmp(k, "user.home")) v = getenv("HOME");
        else if (!strcmp(k, "user.dir")) v = getcwd(b, sizeof b);
        else if (!strcmp(k, "java.io.tmpdir")) v = "/tmp";
        else if (!strcmp(k, "line.separator")) v = "\n";
        else if (!strcmp(k, "file.separator")) v = "/";
        return v ? vstr(v) : n > 1 ? a[1] : NILV;
    }
    case N_arraycopy: {
        if (a[0].t != T_ARR || a[2].t != T_ARR) throw_new("NullPointerException", NULL);
        struct arr *s = a[0].a, *d = a[2].a;
        i64 sp = to_i(a[1]), dp = to_i(a[3]), k = to_i(a[4]);
        const char *et =
            s->ty && s->ty->arg[0]->k == TY_PRIM && !s->ty->arg[0]->boxed ? type_str(s->ty->arg[0]) : "object array";
        if (sp < 0 || dp < 0 || k < 0 || sp + k > s->n || dp + k > d->n) {
            bool src = sp < 0 || sp + k > s->n;
            if (k < 0) throw_new("ArrayIndexOutOfBoundsException", "arraycopy: length %lld is negative", (long long)k);
            if (sp < 0 || dp < 0)
                throw_new("ArrayIndexOutOfBoundsException", "arraycopy: %s index %lld out of bounds for %s[%u]",
                    sp < 0 ? "source" : "destination", (long long)(sp < 0 ? sp : dp), et, sp < 0 ? s->n : d->n);
            throw_new("ArrayIndexOutOfBoundsException", "arraycopy: last %s index %lld out of bounds for %s[%u]",
                src ? "source" : "destination", (long long)(src ? sp + k : dp + k), et, src ? s->n : d->n);
        }
        if (s == d && sp < dp)
            for (i64 i = k - 1; i >= 0; i--) aset(d, (u32)(dp + i), aget(s, (u32)(sp + i)));
        else
            for (i64 i = 0; i < k; i++) aset(d, (u32)(dp + i), aget(s, (u32)(sp + i)));
        return NILV;
    }
    }
    return NOVAL;
}

val java_static(struct sym *c, struct sym *m, val *a, int n, struct node *site) {
    (void)site;
    int tag = java_box_tag(c->id);
    if (tag) return j_num_static(tag, m, a, n);
    if (c->id == N_VM) return vm_static(m, a);
    if (c->id == N_System) return system_static(m, a, n);
    if (c->id == N_Runtime) return j_nat(J_RUNTIME);
    if (c->id == N_Enum && m->id == N_valueOf && n == 2 && a[0].t == T_TYPE && a[0].ty->c)
        return java_enum_static(a[0].ty->c, m, a + 1, 1);
    if (c->id == N_Class && m->id == N_forName) {
        struct str *s = j_str_arg(a[0]);
        const char *dot = strrchr(s->s, '.');
        struct sym *y = intern(dot ? dot + 1 : s->s, (int)strlen(dot ? dot + 1 : s->s));
        for (int i = 0; i < nclasses; i++)
            if (!strcmp(classes[i]->full->s, s->s)) return (val){ .t = T_TYPE, .ty = classes[i]->self };
        if (java_known(y) && !strcmp(java_full_name(y), s->s)) return (val){ .t = T_TYPE, .ty = named(y) };
        throw_new("ClassNotFoundException", "%s", s->s);
    }
    val r = j_text_static(c->id, m, a, n);
    return r.t == T_TAGS ? j_coll_static(c->id, m, a, n) : r;
}

val java_make(struct sym *c, struct type *t, val *a, int n, struct node *site) {
    (void)t;
    if (n && a[0].t == T_OBJ && j_native_base(a[0].in).t) a[0] = j_native_base(a[0].in);
    if (c->id == N_Object) {
        static struct cls *o;
        if (!o)
            o = new_class(c, C_CLASS), finish_class(o), o->state = 2, o->lib = 1,
            o->full = intern("java.lang.Object", 16);
        return vobj(T_OBJ, new_inst(o, NULL));
    }
    if (java_box_tag(c->id)) return j_num_static(java_box_tag(c->id), intern("valueOf", 7), a, n);
    val r = j_text_new(c->id, a, n);
    if (r.t == T_TAGS) r = j_coll_new(c->id, a, n);
    if (r.t == T_TAGS)
        syntax_error(site ? site->line : cur_line(), site && site->col ? site->col : 1,
            "%s is abstract; cannot be instantiated", c->s);
    return r;
}

// ---- methods of all objects ---------------------------------------------------------------------
static struct func *functional(struct cls *c)  // the one abstract method of an interface

{
    for (struct func *f = c->m; f; f = f->next)
        if (f->abstr) return f;
    for (int i = 0; i < c->nifs; i++) {
        struct func *f = c->ifs[i] ? functional(c->ifs[i]) : NULL;
        if (f) return f;
    }
    return NULL;
}

val java_object_method(val self, struct sym *m, val *a, int n, struct node *site, bool super) {
    (void)site;
    val b = self.t == T_OBJ ? j_native_base(self.in) : NILV;
    if (b.t) {
        val r = b.t == T_MAP ? j_map_method(b, m, a, n, self.in)
            : b.t == T_ARR   ? j_list_method(b, m, a, n)
                             : java_method(b, m, a, n, NULL);
        if (r.t != T_TAGS) return r;
    }
    switch (m->id) {
    case N_toString:
        if (super && self.t == T_OBJ)
            return self.in->c->nf > 1 && self.in->c->f[0].name == S_name
                ? self.in->f[0]
                : vstrf("%s@%x", self.in->c->full->s, j_ident(self.o));
        return self_text(self);
    case N_equals: return super ? vbool(self.t == a[0].t && self.o == a[0].o) : vbool(eq_val(self, a[0]));
    case N_hashCode: return vint((i32)(super ? j_ident(self.o) : (u32)hash_val(self)));
    case N_getClass:
        return (val){ .t = T_TYPE, .ty = self.t == T_OBJ ? enum_class(self.in->c)->self : java_type_of(self) };
    case N_wait: {
        if (lock_held(java_lock(self)) <= 0) throw_new("IllegalMonitorStateException", "current thread is not owner");
        val v[2] = { self, n ? vlong(to_i(a[0])) : vlong(0) };
        struct cls *t = j_class("Thread");
        call_func(pick_method(t, intern("waitOn", 6), v, 2, NULL, NULL), NILV, v, 2, NULL, site);
        return NILV;
    }
    case N_notify:
    case N_notifyAll:
        if (lock_held(java_lock(self)) <= 0) throw_new("IllegalMonitorStateException", "current thread is not owner");
        thr_wake(java_lock(self), m->id == N_notify ? 1 : INT32_MAX);
        return NILV;
    case N_finalize: return NILV;
    }
    if (self.t != T_OBJ) return NOVAL;
    struct inst *in = self.in;
    if (in->c->nf > 1 && in->c->f[0].name == S_name) {
        switch (m->id) {
        case N_name: return in->f[0];
        case N_ordinal: return in->f[1];
        case N_compareTo: return vint(in->f[1].i - a[0].in->f[1].i);
        case N_getDeclaringClass: return (val){ .t = T_TYPE, .ty = enum_class(in->c)->self };
        }
    }
    if (in->c->kind == C_RECORD && !n)
        for (int i = 0; i < in->c->nconsts; i++)
            if (in->c->f[i].name == m) return in->f[i];
    if (m->id == N_clone) {
        val r = vobj(T_OBJ, new_inst(in->c, NULL));
        memcpy(r.in->f, in->f, in->c->nf * sizeof(val));
        return r;
    }
    return NOVAL;
}

static val class_method(struct type *t, struct sym *m, val *a, int n) {
    struct str *o = str_room(40);
    switch (m->id) {
    case N_getSimpleName:
        if (!(t->c && t->c->unnamed)) class_text(o, t, false);
        return vS(o);
    case N_getName:
    case N_getTypeName: class_text(o, t, true); return vS(o);
    case N_isInstance: return vbool(java_isa(a[0], t));
    case N_isInterface: return vbool(t->c && t->c->kind == C_IFACE);
    case N_isRecord: return vbool(t->c && t->c->kind == C_RECORD);
    case N_isEnum: return vbool(t->c && t->c->kind == C_ENUM);
    case N_isArray: return vbool(t->k == TY_ARR);
    case N_getSuperclass: return (val){ .t = T_TYPE, .ty = t->c && t->c->super ? t->c->super->self : j_type("Object") };
    case N_getEnumConstants: return java_enum_static(t->c, intern("values", 6), NULL, 0);
    case N_getPackageName: {
        class_text(o, t, true);
        const char *p = strrchr(o->s, '.');
        return vstrn(o->s, p ? (int)(p - o->s) : 0);
    }
    case N_cast:
        if (a[0].t && !java_isa(a[0], t))
            throw_new("ClassCastException", "Cannot cast %s to %s", internf("%s", java_class_name(a[0]))->s,
                (class_text(o, t, true), o->s));
        return a[0];
    case N_getDeclaredConstructor:
    case N_getConstructor: return (val){ .t = T_TYPE, .ty = t };
    case N_newInstance: return t->c ? java_new(t->c, a, n, NULL) : java_make(t->name, t, a, n, NULL);
    case N_desiredAssertionStatus: return vbool(false);
    }
    return NOVAL;
}

static _Noreturn void no_method(val self, struct sym *m, val *a, int n, struct node *site) {
    struct str *s = str_room(40);
    for (int i = 0; i < n; i++) str_fmt(s, "%s%s", i ? "," : "", a[i].t == T_NIL ? "<null>" : type_str(type_of(a[i])));
    const char *where = self.t == T_TAGS ? java_main ? java_main->name->s : "Main"
        : self.t <= T_FLT                ? type_str(type_of(self))
        : self.t == T_OBJ                ? self.in->c->name->s
                                         : type_str(java_type_of(self));
    struct cls *c = self.t == T_OBJ ? self.in->c : NULL;
    struct func *f = c && m ? find_method(c, m) : NULL;
    if (f) {  // the name exists, the arguments are wrong
        struct str *p = str_room(40);
        for (int i = 0; i < f->np; i++) str_fmt(p, "%s%s", i ? "," : "", type_str(f->ps[i].ty));
        syntax_error(site ? site->line : cur_line(), site && site->col ? site->col : 1,
            "method %s in class %s cannot be applied to given types;\n  required: %s\n  found:    %s\n  reason: %s",
            m->s, f->c->name->s, f->np ? p->s : "no arguments", n ? s->s : "no arguments",
            f->np != n ? "actual and formal argument lists differ in length" : "argument mismatch");
    }
    syntax_error(site ? site->line : cur_line(), site && site->col ? site->col : 1,
        "cannot find symbol\n  symbol:   method %s(%s)\n  location: class %s", m ? m->s : "?", s->s, where);
}

static const char *short_name(const char *s) {
    return !strcmp(s, "java.lang.String") || !strcmp(s, "java.lang.Object") ? s + 10 : s;
}

static void type_words(struct str *o, struct type *t)  // as in "java.util.Map.get(Object)"

{
    int dims = 0;
    for (; t && t->k == TY_ARR; t = t->arg[0]) dims++;
    if (!t) str_add(o, "Object", 6);
    else if (t->k == TY_PRIM) str_fmt(o, "%s", t->boxed ? java_box_full(t->tag) : type_str(t));
    else if (t->k == TY_NAME && (t->c || java_known(t->name)))
        str_fmt(o, "%s", short_name(t->c ? t->c->full->s : java_full_name(t->name)));
    else {
        struct cls *c = t->k == TY_NAME ? java_find_class(NULL, t->name) : NULL;
        str_fmt(o, "%s", c ? c->full->s : "Object");
    }
    while (dims-- > 0) str_add(o, "[]", 2);
}

static void call_words(struct str *o, struct node *n)  // Class.method(types) of a call

{
    struct func *fn = NULL;
    struct type *t = NULL;
    int k = 0, i = 0;
    for (struct node *x = n->b; x; x = x->next) k++;
    if (n->op == E_CALL) fn = n->q && n->p2 ? n->p2 : n->p;
    else {
        t = java_static_type(n->a);
        struct cls *c = t && t->k == TY_NAME ? t->c ? t->c : java_find_class(F->fn ? F->fn->c : NULL, t->name) : NULL;
        for (fn = c ? find_method(c, n->s) : NULL; fn && !(fn->name == n->s && fn->np == k);) fn = fn->next;
        if (t) type_words(o, t), str_ch(o, '.');
    }
    if (!o->len && fn && fn->c) str_fmt(o, "%s.", fn->c->full->s);
    str_fmt(o, "%s(", n->s ? n->s->s : fn ? fn->name->s : "");
    bool text = t && t->k == TY_NAME && t->name->id == N_String;
    for (struct node *x = n->b; x; x = x->next, i++) {
        if (i) str_add(o, ", ", 2);
        struct type *y = fn && i < fn->np ? fn->ps[i].ty : java_static_type(x);
        if (fn && i < fn->np) type_words(o, y);
        else if (x->op == E_CONST && IS_NUM(x->v)) str_fmt(o, "%s", type_str(type_of(x->v)));
        else if (y && y->k == TY_PRIM && !y->boxed) type_words(o, y);
        else if (text && n->s->id == N_contains) str_fmt(o, "java.lang.CharSequence");
        else if (text && n->s->id != N_equals && y) type_words(o, y);
        else str_add(o, "Object", 6);
    }
    str_ch(o, ')');
}

static bool value_words(struct str *o, struct node *n)  // where a value came from: a.next[i]

{
    if (!n) return false;
    switch (n->op) {
    case E_THIS: str_add(o, "this", 4); return true;
    case E_LOCAL:
    case E_CAP:
        if (!n->s) return false;
        str_add(o, n->s->s, n->s->len);
        return true;
    case E_CONST:
        if (n->v.t != T_NIL && !IS_INT(n->v)) return false;
        to_text(o, n->v);
        return true;
    case E_TFIELD:
        str_fmt(o, "this.%s",
            F->fn && F->fn->c && n->slot < F->fn->c->nf ? F->fn->c->f[n->slot].name->s
                : n->s                                  ? n->s->s
                                                        : "?");
        return true;
    case E_SFIELD: {
        struct field *f = n->p;
        str_fmt(o, "%s.%s", f->c ? f->c->full->s : java_main ? java_main->full->s : "Main", f->name->s);
        return true;
    }
    case E_FIELD:
        if (!value_words(o, n->a)) return false;
        str_fmt(o, ".%s", n->s->s);
        return true;
    case E_INDEX:
        if (!value_words(o, n->a)) return false;
        str_ch(o, '[');
        if (!value_words(o, n->b)) str_add(o, "...", 3);
        str_ch(o, ']');
        return true;
    case E_CAST: return value_words(o, n->a);
    case E_CALL:
    case E_METHOD: {
        struct str *c = str_room(40);
        call_words(c, n);
        str_add(o, c->s, (int)c->len);
        return true;
    }
    }
    return false;
}

_Noreturn void java_null(struct node *what, const char *fmt, ...) {
    struct str *o = str_room(80), *w = str_room(40);
    va_list ap;
    va_start(ap, fmt);
    char *b = NULL;
    if (vasprintf(&b, fmt, ap) < 0) b = NULL;
    va_end(ap);
    if (b) str_add(o, b, (int)strlen(b));
    free(b);
    while (what && what->op == E_CAST) what = what->a;
    if (value_words(w, what))
        str_fmt(o,
            what->op == E_CALL || what->op == E_METHOD ? " because the return value of \"%s\" is null"
                                                       : " because \"%s\" is null",
            w->s);
    throw_new("NullPointerException", "%s", o->s);
}

_Noreturn void java_null_number(struct node *n, int tag) {
    struct type *t = java_static_type(n);
    if (t && t->k == TY_PRIM) tag = t->tag;
    if (!java_box_full(tag)) tag = T_I32;
    java_null(n, "Cannot invoke \"%s.%sValue()\"", java_box_full(tag), type_str(prim(tag)));
}

_Noreturn void java_bad_cast(val v, struct type *t) {
    struct str *a = str_room(40), *b = str_room(40);
    struct type *x = v.t == T_OBJ ? v.in->c->self : java_type_of(v);
    str_fmt(a, "%s", java_class_name(v));
    if (t->k == TY_PRIM && !t->boxed) str_fmt(b, "%s", java_box_full(t->tag));
    else class_text(b, t, true);
    struct type *y = t;
    while (x->k == TY_ARR) x = x->arg[0];
    while (y->k == TY_ARR) y = y->arg[0];
    struct cls *yc = y->k == TY_NAME ? y->c ? y->c : java_find_class(NULL, y->name) : NULL;
    bool own = x->k == TY_NAME && x->c && !x->c->lib, to = yc && !yc->lib;
    static const char *const at[] = { "module java.base of loader 'bootstrap'", "unnamed module of loader 'app'" };
    if (own == to)
        throw_new("ClassCastException", "class %s cannot be cast to class %s (%s and %s are in %s)", a->s, b->s, a->s,
            b->s, at[own]);
    throw_new("ClassCastException", "class %s cannot be cast to class %s (%s is in %s; %s is in %s)", a->s, b->s, a->s,
        at[own], b->s, at[to]);
}

static _Noreturn void null_call(struct sym *m, val *a, int n, struct node *site)  // the helpful message of the real one

{
    if (site && site->op == E_METHOD) {
        struct str *s = str_room(40);
        call_words(s, site);
        java_null(site->a, "Cannot invoke \"%s\"", s->s);
    }
    (void)a, (void)n;
    throw_new("NullPointerException", "Cannot invoke \"%s()\"", m->s);
}

static val fun_method(val self, struct sym *m, val *a, int n, struct node *site)  // a lambda

{
    struct cls *c = self.f->iface;
    if (m->id == N_getClass || m->id == N_hashCode || m->id == N_toString || m->id == N_equals) return NOVAL;
    if (c) {
        struct func *f = pick_method(c, m, a, n, NULL, NULL);
        if (f && !f->abstr) return call_func(f, self, a, n, NULL, site);
        if (!f) no_method(self, m, a, n, site);
        val *v = SP, r;  // the abstract one: its types convert arguments and result
        SP += n;
        for (int i = 0; i < n; i++) v[i] = i < f->np && f->ps[i].ty ? conv(a[i], f->ps[i].ty, NULL) : a[i];
        r = call_val(self, v, n);
        SP = v;
        return f->ret ? conv(r, f->ret, NULL) : r;
    }
    static const struct {
        int id;
        const char *c;
    } dflt[] = { { N_reversed, "Comparator" }, { N_thenComparing, "Comparator" }, { N_thenComparingInt, "Comparator" },
        { N_thenComparingDouble, "Comparator" }, { N_thenComparingLong, "Comparator" }, { N_andThen, "Function" },
        { N_compose, "Function" }, { N_negate, "Predicate" }, { N_and, "Predicate" }, { N_or, "Predicate" } };
    for (int i = 0; i < LEN(dflt); i++)
        if (dflt[i].id == m->id) {
            self.f->iface = j_class(dflt[i].c);
            return fun_method(self, m, a, n, site);
        }
    return call_val(self, a, n);
}

val java_method(val self, struct sym *m, val *a, int n, struct node *site) {
    val r = NOVAL;
    if (!m) {  // an object used as a function
        if (self.t == T_NIL) throw_new("NullPointerException", NULL);
        struct func *f = NULL;
        if (self.t == T_OBJ)
            for (struct cls *c = self.in->c; c && !f; c = c->super)
                for (int i = 0; i < c->nifs && !f; i++)
                    if (c->ifs[i]) f = functional(c->ifs[i]);
        if (!f) throw_new("ClassCastException", "class %s cannot be used as a function", java_class_name(self));
        return call_method(self, f->name, a, n, NULL);
    }
    switch (self.t) {
    case T_TAGS: no_method(self, m, a, n, site);
    case T_NIL: null_call(m, a, n, site);
    case T_STR: r = j_str_method(self, m, a, n); break;
    case T_ARR: r = j_list_method(self, m, a, n); break;
    case T_MAP: r = j_map_method(self, m, a, n, NULL); break;
    case T_ENT:
        switch (m->id) {
        case N_getKey: return self.e->k;
        case N_getValue: return self.e->v;
        case N_setValue: r = self.e->v, self.e->v = box(a[0]); return r;
        }
        break;
    case T_IT: r = j_stream_method(self, m, a, n); break;
    case T_FUN: r = fun_method(self, m, a, n, site); break;
    case T_NAT: r = j_nat_method(self.na, m, a, n); break;
    case T_TYPE: r = class_method(self.ty, m, a, n); break;
    case T_OBJ: break;
    default:  // Integer, Double, Character, Boolean
        switch (m->id) {
        case N_intValue: return cast_num(self, T_I32);
        case N_longValue: return cast_num(self, T_I64);
        case N_doubleValue: return cast_num(self, T_F64);
        case N_floatValue: return cast_num(self, T_F32);
        case N_shortValue: return cast_num(self, T_I16);
        case N_byteValue: return cast_num(self, T_I8);
        case N_charValue:
        case N_booleanValue: self.k = 0; return self;
        case N_compareTo:
        case N_compare: return vint(self.t == T_CHAR || self.t == T_BOOL ? self.i - a[0].i : cmp_val(self, a[0]));
        case N_equals: return vbool(self.t == a[0].t && eq_val(self, a[0]));
        case N_hashCode: return vint((i32)(u32)java_hash(self));
        case N_toString: return self_text(self);
        case N_isNaN: return vbool(self.d != self.d);
        case N_isInfinite: return vbool(isinf(self.d) != 0);
        }
        if (!self.k && m->id != N_getClass)
            syntax_error(site ? site->line : cur_line(), site && site->col ? site->col : 1, "%s cannot be dereferenced",
                type_str(type_of(self)));
    }
    if (r.t == T_TAGS) r = java_object_method(self, m, a, n, site, false);
    if (r.t == T_TAGS) no_method(self, m, a, n, site);
    return r;
}

val java_attr(val self, struct sym *m) {
    if (self.t == T_ARR && self.a->h.flag == A_ARRAY && m->id == N_length) return vint(self.a->n);
    return NOVAL;
}

bool java_oper(int op, val a, val b, val *r) { return (void)op, (void)a, (void)b, (void)r, false; }

val java_iter(val v) {
    if (v.t == T_NIL) throw_new("NullPointerException", NULL);
    if (v.t == T_NAT && v.na->type == J_VIEW) return j_map_iter(v.na->a, (int)v.na->i);
    if (v.t == T_OBJ) {
        val b = j_native_base(v.in);
        if (b.t && !j_user_method(v.in->c, N_iterator, 0)) return iter_of(b, 0);
        val it = call_name(v, "iterator", NULL, 0);
        return it.t == T_IT ? it : vI(iter_new(I_USER, it, NILV));
    }
    if (v.t == T_FUN) return iter_of(call_val(v, NULL, 0), 0);  // a lambda as Iterable
    syntax_error(cur_line(), 1,
        "for-each not applicable to expression type\n  required: array or java.lang.Iterable\n  found:    %s",
        type_str(type_of(v)));
}

bool java_next(val v, val *x) {
    if (!truthy(call_name(v, "hasNext", NULL, 0))) return false;
    *x = call_name(v, "next", NULL, 0);
    return true;
}
