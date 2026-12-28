// SPDX-License-Identifier: GPL-3.0-or-later
#include "aml.h"

typedef struct aml_obj obj;
typedef struct aml_node node;

struct aml_node aml_root;
int aml_errors;
u32 aml_steps;
const struct aml_host *aml_hw;
#define H aml_hw
static bool wide;  // numbers have 64 bits
static int fail;
static char why[160];
static u64 deadline;
static u32 owners;
static int calls, nesting, wrong;

enum { T_NONE, T_NODE, T_CELL, T_INDEX, T_DEBUG };

struct frame {
    const u8 *p, *end;
    node *scope;
    obj *local[8], *arg[7], *ret;
    node **made;  // names that vanish when the method ends
    int nmade, blocks;
    u32 owner;
    enum { GO, BREAK, CONTINUE, RETURN } flow;
};

static obj *term(struct frame *f);
static u64 field_get(obj *f, u32 bit, int bits);
static void field_set(obj *f, u32 bit, int bits, u64 v);

static obj *bad(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static obj *bad(const char *fmt, ...) {
    if (!fail) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(why, sizeof(why), fmt, ap);
        va_end(ap);
    }
    fail = 1;
    return NULL;
}

// ---- objects ------------------------------------------------------------------------------------
static obj *mk(int type) {
    obj *o = calloc(1, sizeof(*o));
    if (!o) exit(1);
    o->refs = 1;
    o->type = type;
    return o;
}

obj *aml_get(obj *o) {
    if (o) o->refs++;
    return o;
}

void aml_put(obj *o) {
    if (!o || --o->refs) return;
    switch (o->type) {
    case AML_STR:
    case AML_BUF: free(o->b.p); break;
    case AML_PKG:
        for (u32 i = 0; i < o->pkg.n; i++) aml_put(o->pkg.e[i]);
        free(o->pkg.e);
        break;
    case AML_FIELD:
        aml_put(o->f.region);
        aml_put(o->f.index);
        aml_put(o->f.data);
        aml_put(o->f.bank);
        break;
    case AML_BUFFIELD: aml_put(o->f.region); break;
    case AML_REF: aml_put(o->ref.o); break;
    case AML_CELL: aml_put(o->v); break;
    }
    free(o);
}

static u64 cut(u64 v) { return wide ? v : (u32)v; }

obj *aml_number(u64 v) {
    obj *o = mk(AML_INT);
    o->i = cut(v);
    return o;
}

static obj *bytes(int type, const void *p, u32 n) {
    obj *o = mk(type);
    o->b.len = n;
    o->b.p = calloc(1, (size_t)n + 1);
    if (!o->b.p) exit(1);
    if (p) memcpy(o->b.p, p, n);
    return o;
}

obj *aml_bytes(const void *p, u32 n) { return bytes(AML_BUF, p, n); }

obj *aml_nothing(void) {  // an empty package
    obj *o = mk(AML_PKG);
    if (!(o->pkg.e = calloc(1, sizeof(obj *)))) exit(1);
    return o;
}

static obj *copy(obj *o) {  // numbers never change, everything else needs its own bytes
    if (!o) return NULL;
    if (o->type == AML_STR || o->type == AML_BUF) return bytes(o->type, o->b.p, o->b.len);
    if (o->type != AML_PKG) return aml_get(o);
    obj *n = mk(AML_PKG);
    n->pkg.n = o->pkg.n;
    n->pkg.e = calloc((size_t)o->pkg.n + 1, sizeof(obj *));
    if (!n->pkg.e || nesting > 200) return n->pkg.e ? n : (exit(1), NULL);
    nesting++;
    for (u32 i = 0; i < o->pkg.n; i++) n->pkg.e[i] = copy(o->pkg.e[i]);
    nesting--;
    return n;
}

// ---- names --------------------------------------------------------------------------------------
struct path {
    const u8 *seg;
    int n, up;
    bool root;
};

static node *deref_alias(node *n) {
    for (int i = 0; n && n->alias && i < 20; i++) n = n->alias;
    return n;
}

static node *child(node *n, const void *name) {
    for (node *c = n->child; c; c = c->next)
        if (!memcmp(c->name, name, 4)) return c;
    return NULL;
}

static node *add(node *parent, const void *name, u32 owner) {
    node *n = calloc(1, sizeof(*n)), **at = &parent->child;
    if (!n) exit(1);
    memcpy(n->name, name, 4);
    n->parent = parent;
    n->owner = owner;
    if (!owner)
        while (*at) at = &(*at)->next;
    n->next = *at;  // names of a running method go first: they hide those of the call around it
    *at = n;
    return n;
}

static void drop(node *n) {
    while (n->child) drop(n->child);
    if (n->parent)
        for (node **at = &n->parent->child; *at; at = &(*at)->next)
            if (*at == n) {
                *at = n->next;
                break;
            }
    aml_put(n->o);
    free(n);
}

static bool is_name(u8 c) {
    return c == '\\' || c == '^' || c == '_' || c == 0x2E || c == 0x2F || (c >= 'A' && c <= 'Z');
}

static bool read_path(struct frame *f, struct path *q) {
    *q = (struct path){ 0 };
    const u8 *p = f->p, *e = f->end;
    if (p < e && *p == '\\') q->root = true, p++;
    while (p < e && *p == '^') q->up++, p++;
    if (p >= e) return bad("a name is cut off"), false;
    q->n = *p == 0 ? 0 : *p == 0x2E ? 2 : *p == 0x2F ? (p + 1 < e ? p[1] : 0) : 1;
    p += *p == 0 || *p == 0x2E ? 1 : *p == 0x2F ? 2 : 0;
    if (e - p < q->n * 4) return bad("a name is cut off"), false;
    q->seg = p;
    f->p = p + q->n * 4;
    return true;
}

static node *walk(node *scope, const struct path *q, bool parent) {
    node *n = q->root ? &aml_root : scope;
    int last = q->n - parent;
    for (int i = 0; i < q->up && n->parent; i++) n = n->parent;
    if (!parent && !q->root && !q->up && q->n == 1) {  // a single name is looked for in all scopes around
        for (; n; n = n->parent) {
            node *c = child(n, q->seg);
            if (c) return deref_alias(c);
        }
        return NULL;
    }
    for (int i = 0; i < last && n; i++) n = deref_alias(child(n, q->seg + i * 4));
    return n;
}

static const char *show(const struct path *q) {
    static char b[80];
    int k = 0;
    if (q->root) b[k++] = '\\';
    for (int i = 0; i < q->up && k < 60; i++) b[k++] = '^';
    for (int i = 0; i < q->n && k < 60; i++) k += sprintf(b + k, "%s%.4s", i ? "." : "", q->seg + i * 4);
    b[k] = 0;
    return b;
}

static node *lookup(struct frame *f) {
    struct path q;
    if (!read_path(f, &q)) return NULL;
    node *n = walk(f->scope, &q, false);
    if (!n) bad("%s does not exist", show(&q));
    return n;
}

static node *create(struct frame *f, obj *o) {  // takes o
    struct path q;
    if (!read_path(f, &q)) {
        aml_put(o);
        return NULL;
    }
    node *p = q.n ? walk(f->scope, &q, true) : NULL;
    if (!p) {
        aml_put(o);
        bad("%s has no parent", show(&q));
        return NULL;
    }
    const u8 *name = q.seg + (q.n - 1) * 4;
    node *n = child(p, name);
    if (!n || (f->owner && n->owner != f->owner)) {
        n = add(p, name, f->owner);
        if (f->owner) {
            if (f->nmade % 16 == 0 && !(f->made = realloc(f->made, (f->nmade + 16) * sizeof(node *)))) exit(1);
            f->made[f->nmade++] = n;
        }
    }
    aml_put(n->o);
    n->alias = NULL;
    n->o = o;
    return n;
}

// ---- conversions --------------------------------------------------------------------------------
static obj *resolve(obj *o);

static u64 text_number(const obj *o, bool any_base) {
    const char *s = (const char *)o->b.p;
    while (*s == ' ' || *s == '\t') s++;
    bool hex = !any_base || (s[0] == '0' && (s[1] | 32) == 'x');
    return cut(strtoull(s, NULL, hex ? 16 : 10));
}

static u64 number(obj *o) {  // takes o
    u64 v = 0;
    o = resolve(o);
    if (!o) return 0;
    if (o->type == AML_INT) v = o->i;
    else if (o->type == AML_STR) v = text_number(o, false);
    else if (o->type == AML_BUF)
        for (u32 i = 0; i < o->b.len && i < (wide ? 8 : 4); i++) v |= (u64)o->b.p[i] << (i * 8);
    else if (o->type != AML_NONE) bad("a number is needed, not type %d", o->type);
    aml_put(o);
    return v;
}

static obj *text(
    obj *o, int how) {  // takes o; how: 0 as the firmware does silently, 10 or 16: ToDecimalString, ToHexString
    char b[32];
    o = resolve(o);
    if (!o || o->type == AML_STR) return o;
    obj *r = NULL;
    if (o->type == AML_INT) {
        snprintf(b, sizeof(b),
            how == 10       ? "%llu"
                : how == 16 ? "0x%llX"
                : wide      ? "%016llX"
                            : "%08llX",
            (unsigned long long)o->i);
        r = bytes(AML_STR, b, strlen(b));
    } else if (o->type == AML_BUF) {
        r = bytes(AML_STR, NULL, o->b.len * 5 + 1);
        int k = 0;
        for (u32 i = 0; i < o->b.len; i++)
            k += sprintf((char *)r->b.p + k,
                how == 10       ? "%s%u"
                    : how == 16 ? "%s0x%02X"
                                : "%s%02X",
                !i ? ""
                    : how ? ","
                          : " ",
                o->b.p[i]);
        r->b.len = k;
    } else {
        bad("text is needed, not type %d", o->type);
    }
    aml_put(o);
    return r;
}

static obj *raw(obj *o) {  // takes o; to a buffer
    o = resolve(o);
    if (!o || o->type == AML_BUF) return o;
    obj *r = NULL;
    if (o->type == AML_INT) r = bytes(AML_BUF, &o->i, wide ? 8 : 4);
    else if (o->type == AML_STR) r = bytes(AML_BUF, o->b.p, o->b.len + 1);
    else bad("a buffer is needed, not type %d", o->type);
    aml_put(o);
    return r;
}

// ---- hardware -----------------------------------------------------------------------------------
static bool root_bridge(node *n) {
    static const char *const ids[] = { "PNP0A03", "PNP0A08" };
    static const u32 eisa[] = { 0x030AD041, 0x080AD041 };
    for (int k = 0; k < 2; k++) {
        node *c = child(n, k ? "_CID" : "_HID");
        obj *o = c ? c->o : NULL;
        for (int i = 0; o && i < 2; i++)
            if ((o->type == AML_INT && o->i == eisa[i]) || (o->type == AML_STR && !strcmp((char *)o->b.p, ids[i])))
                return true;
    }
    return false;
}

u32 aml_pci(node *scope) {
    node *chain[16], *d = scope;
    int n = 0;
    u64 bus = 0, adr;
    int was = fail;
    for (; d && d != &aml_root; d = d->parent) {
        if (root_bridge(d)) break;
        if (child(d, "_ADR") && n < 16) chain[n++] = d;
    }
    if (d && d != &aml_root && !aml_int(d, "_BBN", &bus)) bus = 0;
    u32 at = (u32)bus << 20;
    while (n--) {
        if (!aml_int(chain[n], "_ADR", &adr)) adr = 0;
        at = (at & ~0xFFFFFu) | (adr >> 16 & 31) << 15 | (adr & 7) << 12;
        if (n) at = (u32)H->read(AML_PCI, at | 0x19, 1) << 20;  // behind this bridge
    }
    fail = was;
    return at;
}

static bool place(obj *r) {
    if (r->type != AML_REGION) return bad("not a region"), false;
    if (r->r.late) {
        struct frame f = { .p = r->r.late, .end = r->r.late + 4096, .scope = r->r.scope };
        r->r.late = NULL;
        r->r.base = number(term(&f));
        r->r.len = number(term(&f));
        if (fail) return false;
    }
    if (r->r.space == AML_PCI && !r->r.placed) r->r.pci = aml_pci(r->r.scope);
    r->r.placed = true;
    return true;
}

static int unit_of(const obj *f) {
    int a = f->f.flags & 15;
    return a == 2 ? 16 : a == 3 ? 32 : a == 4 ? 64 : 8;
}

static u64 unit(obj *f, u32 at, int width, bool write, u64 v) {
    if (f->f.index) {
        field_set(f->f.index, 0, f->f.index->f.bits, at);
        if (write) field_set(f->f.data, 0, MIN(width, (int)f->f.data->f.bits), v);
        else v = field_get(f->f.data, 0, MIN(width, (int)f->f.data->f.bits));
        return v;
    }
    obj *r = f->f.region;
    if (!r) return bad("a field without a region"), 0;
    if (f->f.bank) field_set(f->f.bank, 0, f->f.bank->f.bits, f->f.value);
    if (!place(r)) return 0;
    if (at >= r->r.len && r->r.len) return bad("an access behind the end of a region"), 0;
    u64 a = r->r.space == AML_PCI ? r->r.pci | ((r->r.base + at) & 0xfff) : r->r.base + at;
    if (write) H->write(r->r.space, a, width / 8, v);
    else v = H->read(r->r.space, a, width / 8);
    return v;
}

static u64 field_get(obj *f, u32 bit, int bits) {  // up to 64
    u64 out = 0;
    if (f->type == AML_BUFFIELD) {
        obj *b = f->f.region;
        for (int i = 0; i < bits; i++) {
            u32 k = f->f.bit + bit + i;
            if (k / 8 < b->b.len) out |= (u64)(b->b.p[k / 8] >> (k % 8) & 1) << i;
        }
        return out;
    }
    if (f->type != AML_FIELD) return bad("not a field"), 0;
    if (++nesting > 60) return nesting--, bad("fields go in circles"), 0;
    int w = unit_of(f);
    u32 at = f->f.bit + bit;
    for (int done = 0; done < bits && !fail;) {
        u32 u = (at + done) / w, off = (at + done) % w;
        u64 v = unit(f, u * (w / 8), w, false, 0) >> off;
        int n = MIN(w - (int)off, bits - done);
        if (n < 64) v &= (1ULL << n) - 1;
        out |= v << done;
        done += n;
    }
    nesting--;
    return out;
}

static void field_set(obj *f, u32 bit, int bits, u64 v) {
    if (f->type == AML_BUFFIELD) {
        obj *b = f->f.region;
        for (int i = 0; i < bits; i++) {
            u32 k = f->f.bit + bit + i;
            if (k / 8 >= b->b.len) break;
            b->b.p[k / 8] = (b->b.p[k / 8] & ~(1 << (k % 8))) | (v >> i & 1) << (k % 8);
        }
        return;
    }
    if (f->type != AML_FIELD) {
        bad("not a field");
        return;
    }
    if (++nesting > 60) {
        nesting--;
        bad("fields go in circles");
        return;
    }
    int w = unit_of(f), rule = f->f.flags >> 5 & 3;
    u32 at = f->f.bit + bit;
    for (int done = 0; done < bits && !fail;) {
        u32 u = (at + done) / w, off = (at + done) % w;
        int n = MIN(w - (int)off, bits - done);
        u64 mask = (n < 64 ? (1ULL << n) - 1 : ~0ULL) << off, was = 0;
        if (n < w) was = rule == 1 ? ~0ULL : rule == 2 ? 0 : unit(f, u * (w / 8), w, false, 0);
        u64 x = (was & ~mask) | ((v >> done << off) & mask);
        if (w < 64) x &= (1ULL << w) - 1;
        unit(f, u * (w / 8), w, true, x);
        done += n;
    }
    nesting--;
}

static bool serial(const obj *f) {  // devices behind SMBus and the like answer with a status and a packet
    const obj *r = f->type == AML_FIELD ? f->f.region : NULL;
    return r && r->type == AML_REGION && r->r.space != AML_MEMORY && r->r.space != AML_PORTS && r->r.space != AML_PCI &&
        r->r.space != AML_EC && r->r.space != AML_CMOS;
}

static void lock(const obj *f, bool on) {
    if (H->lock && f->type == AML_FIELD && f->f.flags & 16) H->lock(on);
}

static obj *field_read(obj *f) {
    if (serial(f)) {
        obj *o = bytes(AML_BUF, NULL, 34);
        o->b.p[0] = 0x10;  // the device does not answer
        return o;
    }
    if (f->f.bits > 1 << 20) return bad("a field is too large");
    obj *o = f->f.bits <= (wide ? 64 : 32) ? NULL : bytes(AML_BUF, NULL, (f->f.bits + 7) / 8);
    lock(f, true);
    if (!o) o = aml_number(field_get(f, 0, f->f.bits));
    else
        for (u32 i = 0; i < f->f.bits && !fail; i += 8) o->b.p[i / 8] = field_get(f, i, MIN(8u, f->f.bits - i));
    lock(f, false);
    return o;
}

static void field_write(obj *f, obj *v) {  // v stays with the caller
    if (serial(f)) return;
    lock(f, true);
    if (v->type == AML_INT) {
        field_set(f, 0, MIN(f->f.bits, 64u), v->i);
        for (u32 i = 64; i < f->f.bits && !fail; i += 8) field_set(f, i, MIN(8u, f->f.bits - i), 0);
    } else if (v->type == AML_BUF || v->type == AML_STR) {
        if (f->f.bits <= 64) {
            u64 x = 0;
            for (u32 i = 0; i < v->b.len && i < 8; i++) x |= (u64)v->b.p[i] << (i * 8);
            field_set(f, 0, f->f.bits, x);
        } else
            for (u32 i = 0; i < f->f.bits && !fail; i += 8)
                field_set(f, i, MIN(8u, f->f.bits - i), i / 8 < v->b.len ? v->b.p[i / 8] : 0);
    } else {
        bad("type %d cannot be stored in a field", v->type);
    }
    lock(f, false);
}

// ---- references ---------------------------------------------------------------------------------
static obj *call(node *n, int argc, obj **argv);

static obj *mkref(int kind, obj *o, node *n, u32 idx) {  // takes o
    obj *r = mk(AML_REF);
    r->ref.kind = kind;
    r->ref.o = o;
    r->ref.n = n;
    r->ref.idx = idx;
    return r;
}

static obj *value_of(node *n) {  // what a name stands for when it is used in an expression
    obj *o = n->o;
    if (!o) return mkref(T_NODE, NULL, n, 0);
    switch (o->type) {
    case AML_FIELD:
    case AML_BUFFIELD: return field_read(o);
    case AML_METHOD: return o->m.args ? mkref(T_NODE, NULL, n, 0) : call(n, 0, NULL);
    case AML_NONE:
    case AML_INT:
    case AML_STR:
    case AML_BUF:
    case AML_PKG:
    case AML_REF: return aml_get(o);
    default: return mkref(T_NODE, NULL, n, 0);
    }
}

static obj *element(obj *pkg, u32 i) {
    if (i >= pkg->pkg.n) return bad("element %u of %u", i, pkg->pkg.n);
    obj *e = pkg->pkg.e[i];
    if (!e) return mk(AML_NONE);
    if (e->type != AML_REF || e->ref.kind != T_NODE || !e->ref.o) return aml_get(e);
    // a name that is looked up when it is needed
    node *n = aml_find(e->ref.n, (const char *)e->ref.o->b.p);
    if (!n) return mk(AML_NONE);
    int t = n->o ? n->o->type : 0;
    if (t == AML_INT || t == AML_STR || t == AML_BUF || t == AML_PKG || t == AML_FIELD || t == AML_BUFFIELD)
        return value_of(n);
    return mkref(T_NODE, NULL, n, 0);
}

static obj *follow(obj *r) {  // takes a reference, returns what it points to
    obj *o = NULL;
    if (r->ref.kind == T_NODE) {
        node *n = r->ref.o ? aml_find(r->ref.n, (const char *)r->ref.o->b.p) : r->ref.n;
        if (!n) bad("a name in a package does not exist");
        else {
            o = value_of(n);
            if (o && o->type == AML_REF && o->ref.kind == T_NODE && o->ref.n == n) {  // a device: it stands for itself
                aml_put(r);
                return o;
            }
        }
    } else if (r->ref.kind == T_CELL) o = r->ref.o->v ? aml_get(r->ref.o->v) : aml_number(0);
    else if (r->ref.kind == T_INDEX) {
        obj *c = r->ref.o;
        if (c->type == AML_PKG) o = element(c, r->ref.idx);
        else if (r->ref.idx < c->b.len) o = aml_number(c->b.p[r->ref.idx]);
        else bad("byte %u of %u", r->ref.idx, c->b.len);
    } else o = aml_number(0);
    aml_put(r);
    return o;
}

static obj *resolve(obj *o) {  // takes o; follows references until there is a value
    for (int i = 0; o && o->type == AML_REF && i < 8; i++) {
        if (o->ref.kind == T_NODE && !o->ref.o &&
            (!o->ref.n->o || o->ref.n->o->type > AML_BUFFIELD ||
                (o->ref.n->o->type >= AML_DEVICE && o->ref.n->o->type < AML_BUFFIELD)))
            return o;
        o = follow(o);
    }
    return o;
}

struct target {
    int kind;
    obj *o;  // owned
    node *n;
    u32 idx;
    bool arg;
};

static void done(struct target *t) { aml_put(t->o); }

static void from_ref(struct target *t, obj *r) {  // takes r
    if (!r) return;
    if (r->type == AML_REF) {
        t->kind = r->ref.kind;
        t->o = aml_get(r->ref.o);
        t->n = r->ref.n;
        t->idx = r->ref.idx;
        if (t->kind == T_NODE && t->o) {
            t->n = aml_find(t->n, (const char *)t->o->b.p);
            aml_put(t->o);
            t->o = NULL;
            if (!t->n) t->kind = T_NONE;
        }
    } else if (r->type != AML_NONE) {
        bad("a reference is needed, not type %d", r->type);
    }
    aml_put(r);
}

static obj **cell(struct frame *f, u8 op) {
    obj **c = op >= 0x68 ? &f->arg[op - 0x68] : &f->local[op - 0x60];
    if (!*c) *c = mk(AML_CELL);
    return c;
}

static struct target target(struct frame *f) {
    struct target t = { 0 };
    if (f->p >= f->end) return bad("the code is cut off"), t;
    u8 op = *f->p;
    if (op == 0) f->p++;
    else if (op >= 0x60 && op <= 0x6E) {
        f->p++;
        t.kind = T_CELL;
        t.o = aml_get(*cell(f, op));
        t.arg = op >= 0x68;
    } else if (op == 0x5B && f->p + 1 < f->end && f->p[1] == 0x31) {
        f->p += 2;
        t.kind = T_DEBUG;
    } else if (is_name(op)) {
        node *n = lookup(f);
        if (n) t.kind = T_NODE, t.n = n;
    } else {
        from_ref(&t, term(f));
    }
    return t;
}

static obj *load(struct target *t) {
    obj *r = mkref(t->kind, aml_get(t->o), t->n, t->idx);
    return resolve(r);
}

static void store_node(node *n, obj *v, bool convert) {  // v stays with the caller
    obj *o = n->o, *w = NULL;
    int t = o ? o->type : AML_NONE;
    if (convert && v->type == AML_REF &&
        (t == AML_INT || t == AML_STR || t == AML_BUF || t == AML_FIELD || t == AML_BUFFIELD)) {
        v = resolve(aml_get(v));
        if (v && v->type != AML_REF) store_node(n, v, true);
        else bad("a reference cannot be stored in %.4s", n->name);
        aml_put(v);
        return;
    }
    if (convert && (t == AML_FIELD || t == AML_BUFFIELD)) {
        field_write(o, v);
        return;
    }
    if (convert && v->type != AML_REF) {
        if (t == AML_INT) w = aml_number(number(aml_get(v)));
        else if (t == AML_STR) w = v->type == AML_STR ? copy(v) : text(aml_get(v), 0);
        else if (t == AML_BUF) {
            obj *b = raw(aml_get(v));
            if (b && o->b.len) {  // a buffer keeps its size, and whoever points into it sees it
                memset(o->b.p, 0, o->b.len);
                memcpy(o->b.p, b->b.p, MIN(o->b.len, b->b.len));
                aml_put(b);
                return;
            }
            w = copy(b);
            aml_put(b);
        }
    }
    if (fail) {
        aml_put(w);
        return;
    }
    if (!w) {
        if (t >= AML_DEVICE && t <= AML_THERMAL) return;  // devices and methods are not overwritten
        w = copy(v);
    }
    aml_put(n->o);
    n->o = w;
}

static void store(struct target *t, obj *v, bool convert) {  // v stays with the caller
    if (!v || fail) return;
    switch (t->kind) {
    case T_NODE: store_node(t->n, v, convert); break;
    case T_CELL: {
        obj *was = t->o->v;
        if (t->arg && was && was->type == AML_REF) {  // an argument that came as a reference
            struct target in = { 0 };
            from_ref(&in, aml_get(was));
            if (in.kind == T_NODE || in.kind == T_CELL || in.kind == T_INDEX) store(&in, v, convert);
            done(&in);
            break;
        }
        t->o->v = copy(v);
        aml_put(was);
        break;
    }
    case T_INDEX: {
        obj *c = t->o;
        if (c->type == AML_PKG) {
            if (t->idx >= c->pkg.n) {
                bad("element %u of %u", t->idx, c->pkg.n);
                break;
            }
            obj *w = copy(v);
            aml_put(c->pkg.e[t->idx]);
            c->pkg.e[t->idx] = w;
        } else if (t->idx < c->b.len) c->b.p[t->idx] = number(aml_get(v));
        else bad("byte %u of %u", t->idx, c->b.len);
        break;
    }
    }
}

static obj *give(struct frame *f, obj *v) {  // stores the result in the target that follows, and returns it
    struct target t = target(f);
    if (v && t.kind) store(&t, v, true);
    done(&t);
    return v;
}

// ---- parsing ------------------------------------------------------------------------------------
static const u8 *pkg_end(struct frame *f) {  // where the block ends whose length comes next
    const u8 *s = f->p;
    if (s >= f->end) return bad("the code is cut off"), f->end;
    int n = *s >> 6;
    u32 len = n ? *s & 15 : *s & 63;
    if (s + n >= f->end) return bad("the code is cut off"), f->end;
    for (int i = 1; i <= n; i++) len |= (u32)s[i] << (i * 8 - 4);
    f->p = s + n + 1;
    if (len < (u32)n + 1 || len > (u64)(f->end - s)) return bad("a block is longer than what is around it"), f->end;
    return s + len;
}

static u32 plain_length(struct frame *f) {  // the same numbers, used for the width of fields
    const u8 *s = f->p;
    if (s >= f->end) return bad("the code is cut off"), 0;
    int n = *s >> 6;
    u32 len = n ? *s & 15 : *s & 63;
    if (s + n >= f->end) return bad("the code is cut off"), 0;
    for (int i = 1; i <= n; i++) len |= (u32)s[i] << (i * 8 - 4);
    f->p = s + n + 1;
    return len;
}

static u64 constant(struct frame *f, int n) {
    u64 v = 0;
    if (f->end - f->p < n) return bad("the code is cut off"), 0;
    memcpy(&v, f->p, n);
    f->p += n;
    return v;
}

static void report(const char *what) {
    char b[256];
    snprintf(b, sizeof(b), "%s: %s", what, why);
    if (H->log) H->log(b);
    aml_errors++;
    fail = 0;
    why[0] = 0;
}

static void run(struct frame *f, const u8 *end) {  // a list of statements
    const u8 *outer = f->end;
    f->end = end;
    f->blocks++;
    while (f->p < end && !fail && f->flow == GO) {
        obj *o = term(f);
        if (o && f->blocks == 1) {  // Windows returns the last value when a method forgets to
            aml_put(f->ret);
            f->ret = o;
        } else {
            aml_put(o);
        }
    }
    f->blocks--;
    if (fail && !f->owner) {  // a wrong statement in a table costs the rest of its block, not the rest of the table
        report("loading");
        wrong++;
        f->p = end;
    }
    f->end = outer;
}

static void within(struct frame *f, node *n, const u8 *end) {
    node *was = f->scope;
    f->scope = n;
    run(f, end);
    f->scope = was;
}

static void fields(struct frame *f, const u8 *end, obj proto) {
    u32 bit = 0;
    while (f->p < end && !fail) {
        u8 c = *f->p;
        if (c == 0) {
            f->p++;
            bit += plain_length(f);
        } else if (c == 1 || c == 3) {
            if (end - f->p < (c == 1 ? 3 : 4)) break;
            proto.f.flags = (proto.f.flags & ~15) | (f->p[1] & 15);
            f->p += c == 1 ? 3 : 4;
        } else if (c == 2) {  // a connection, for example over I2C
            f->p++;
            if (f->p < end && is_name(*f->p)) {
                struct path q;
                read_path(f, &q);
            } else aml_put(term(f));
        } else {
            obj *o = mk(AML_FIELD);
            o->f = proto.f;
            aml_get(o->f.region);
            aml_get(o->f.index);
            aml_get(o->f.data);
            aml_get(o->f.bank);
            const u8 *name = f->p;
            node *n = create(f, o);
            if (f->p != name + 4) {
                bad("a field with a strange name");
                break;
            }
            u32 w = plain_length(f);
            if (n) {
                n->o->f.bit = bit;
                n->o->f.bits = w;
            }
            bit += w;
        }
    }
    f->p = end;
}

static obj *named(struct frame *f, int type) {  // the field or region that a name stands for
    node *n = lookup(f);
    if (!n || !n->o || n->o->type != type) return n ? bad("%.4s has the wrong type", n->name) : NULL;
    return aml_get(n->o);
}

static obj *package(struct frame *f, bool variable) {
    const u8 *end = pkg_end(f);
    u32 n = variable ? number(term(f)) : constant(f, 1), k = 0;
    if (fail || n > 65535) return bad("a package is damaged");
    obj *o = mk(AML_PKG);
    o->pkg.n = n;
    o->pkg.e = calloc((size_t)n + 1, sizeof(obj *));
    if (!o->pkg.e) exit(1);
    const u8 *outer = f->end;
    f->end = end;
    for (; f->p < end && !fail; k++) {
        obj *e;
        if (is_name(*f->p)) {
            struct path q;
            if (!read_path(f, &q)) break;
            e = mkref(T_NODE, bytes(AML_STR, NULL, q.up + q.n * 5 + 2), f->scope, 0);
            const char *s = show(&q);
            snprintf((char *)e->ref.o->b.p, e->ref.o->b.len, "%s", s);
        } else e = term(f);
        if (k < n) o->pkg.e[k] = e;
        else aml_put(e);
    }
    f->end = outer;
    f->p = end;
    if (fail) {
        aml_put(o);
        return NULL;
    }
    return o;
}

static obj *buffer(struct frame *f) {
    const u8 *end = pkg_end(f);
    const u8 *outer = f->end;
    f->end = end;
    u64 size = number(term(f));
    f->end = outer;
    if (fail || size > 1 << 24) return bad("a buffer is damaged");
    u32 have = end - f->p;
    obj *o = bytes(AML_BUF, NULL, MAX(size, (u64)have));
    memcpy(o->b.p, f->p, have);
    f->p = end;
    return o;
}

static void subfield(struct frame *f, int kind) {  // CreateField and its relatives
    obj *b = resolve(term(f));
    u64 at = number(term(f)), bits = kind;
    if (!kind) bits = number(term(f));
    else if (kind > 1) at *= 8;
    if (b && b->type != AML_BUF) { bad("a field in something that is no buffer"); }
    if (fail || !b) {
        aml_put(b);
        return;
    }
    if ((at + bits + 7) / 8 > b->b.len) {
        aml_put(b);
        bad("a field behind the end of its buffer");
        return;
    }
    obj *o = mk(AML_BUFFIELD);
    o->f.region = b;
    o->f.bit = at;
    o->f.bits = bits;
    create(f, o);
}

static obj *concat(obj *a, obj *b) {  // takes both
    a = resolve(a);
    b = resolve(b);
    obj *r = NULL;
    if (a && b && !fail) {
        int t = a->type;
        if (t == AML_INT) {
            u64 v = number(b);
            int n = wide ? 8 : 4;
            b = NULL;
            r = bytes(AML_BUF, NULL, n * 2);
            memcpy(r->b.p, &a->i, n);
            memcpy(r->b.p + n, &v, n);
        } else if (t == AML_BUF || t == AML_STR) {
            b = t == AML_BUF ? raw(b) : text(b, 0);
            if (b) {
                r = bytes(t, NULL, a->b.len + b->b.len);
                memcpy(r->b.p, a->b.p, a->b.len);
                memcpy(r->b.p + a->b.len, b->b.p, b->b.len);
            }
        } else {
            bad("type %d cannot be joined", t);
        }
    }
    aml_put(a);
    aml_put(b);
    return r;
}

static u32 res_size(const obj *o) {  // of a resource list without its end mark
    u32 i = 0;
    while (i < o->b.len) {
        u8 t = o->b.p[i];
        if ((t & 0x78) == 0x78 && !(t & 0x80)) break;
        i += t & 0x80 ? (i + 2 < o->b.len ? 3 + (o->b.p[i + 1] | o->b.p[i + 2] << 8) : 3) : 1 + (t & 7);
    }
    return MIN(i, o->b.len);
}

static int compare(obj *a, obj *b) {  // takes both
    a = resolve(a);
    b = resolve(b);
    int r = 0;
    if (a && b && !fail) {
        if (a->type == AML_INT || a->type == AML_NONE) {
            u64 x = number(aml_get(a)), y = number(aml_get(b));
            r = x < y ? -1 : x > y;
        } else {
            obj *c = a->type == AML_BUF ? raw(aml_get(b)) : text(aml_get(b), 0);
            if (c && (a->type == AML_BUF || a->type == AML_STR)) {
                r = memcmp(a->b.p, c->b.p, MIN(a->b.len, c->b.len));
                if (!r) r = a->b.len < c->b.len ? -1 : a->b.len > c->b.len;
            } else {
                bad("these cannot be compared");
            }
            aml_put(c);
        }
    }
    aml_put(a);
    aml_put(b);
    return r;
}

static bool match(int op, obj *e, u64 v) {
    if (op == 0) return true;
    if (!e || e->type != AML_INT) return false;
    switch (op) {
    case 1: return e->i == v;
    case 2: return e->i <= v;
    case 3: return e->i < v;
    case 4: return e->i >= v;
    case 5: return e->i > v;
    }
    return false;
}

static obj *truth(bool b) { return aml_number(b ? ~0ULL : 0); }

static void skip(struct frame *f, int deep) {  // passes over an expression of numbers and names without working it out
    if (fail || deep > 30) return (void)bad("the code is nested too deeply");
    if (f->p < f->end && is_name(*f->p)) {
        struct path q;
        if (!read_path(f, &q)) return;
        node *n = walk(f->scope, &q, false);
        for (int i = n && n->o && n->o->type == AML_METHOD ? n->o->m.args : 0; i; i--) skip(f, deep + 1);
        return;
    }
    u8 op = constant(f, 1);
    switch (op) {
    case 0x0A: constant(f, 1); break;
    case 0x0B: constant(f, 2); break;
    case 0x0C: constant(f, 4); break;
    case 0x0E: constant(f, 8); break;
    case 0x78:
        skip(f, deep + 1);  // two operands and two targets
    // fall through
    case 0x72:
    case 0x74:
    case 0x77:
    case 0x79:
    case 0x7A:
    case 0x7B:
    case 0x7C:
    case 0x7D:
    case 0x7E:
    case 0x7F:
    case 0x85: skip(f, deep + 1);
    // fall through
    case 0x70:
    case 0x80:
    case 0x90:
    case 0x91:
    case 0x99: skip(f, deep + 1);
    // fall through
    case 0x83:
    case 0x87:
    case 0x92: skip(f, deep + 1);
    }
}

static void load_table(struct frame *f) {
    obj *src = resolve(term(f));
    struct target t = target(f);
    obj *r = src && src->type == AML_REF && src->ref.kind == T_NODE && src->ref.n->o ? src->ref.n->o : NULL;
    u8 *b = NULL;
    u32 len = 0;
    if (r && r->type == AML_REGION && place(r) && r->r.space == AML_MEMORY && r->r.len >= 36) {
        for (int i = 0; i < 4; i++) len |= (u32)H->read(AML_MEMORY, r->r.base + 4 + i, 1) << (i * 8);
        if (len >= 36 && len <= 1 << 20 && (b = malloc(len)))
            for (u32 i = 0; i < len; i++) b[i] = H->read(AML_MEMORY, r->r.base + i, 1);
    } else if (src && src->type == AML_BUF && src->b.len >= 36) {
        len = src->b.len;
        if ((b = malloc(len))) memcpy(b, src->b.p, len);
    }
    aml_put(src);
    int ok = b && !fail && !aml_load(b, len);  // its code stays in use
    fail = 0;
    obj *v = truth(ok);
    store(&t, v, true);
    aml_put(v);
    done(&t);
}

static obj *extended(struct frame *f) {
    if (f->p >= f->end) return bad("the code is cut off");
    u8 op = *f->p++;
    const u8 *end;
    node *n;
    obj *o;
    struct target t;
    u64 a, v = 0;
    switch (op) {
    case 0x01:
        create(f, mk(AML_MUTEX));
        constant(f, 1);
        return NULL;
    case 0x02: create(f, mk(AML_EVENT)); return NULL;
    case 0x12: {  // CondRefOf
        bool there = true;
        obj *r = NULL;
        if (f->p < f->end && is_name(*f->p)) {
            struct path q;
            if (!read_path(f, &q)) return NULL;
            n = walk(f->scope, &q, false);
            there = n;
            if (n) r = mkref(T_NODE, NULL, n, 0);
        } else {
            t = target(f);
            r = mkref(t.kind, aml_get(t.o), t.n, t.idx);
            done(&t);
        }
        t = target(f);
        if (r && t.kind == T_CELL && !t.arg) {
            aml_put(t.o->v);
            t.o->v = aml_get(r);
        } else if (r && t.kind) store(&t, r, true);
        done(&t);
        aml_put(r);
        return truth(there);
    }
    case 0x13: subfield(f, 0); return NULL;
    case 0x1F:  // LoadTable: six arguments, and none of the tables is hidden from us
        for (int i = 0; i < 6; i++) aml_put(term(f));
        return aml_number(0);
    case 0x20: load_table(f); return NULL;
    case 0x21:
    case 0x22:
        a = number(term(f));
        if (!fail && H->sleep) H->sleep(op == 0x22 ? MIN(a, 10000ULL) * 1000 : MIN(a, 1000ULL));
        return NULL;
    case 0x23:  // there is only one of us: everything can be acquired
        t = target(f);
        done(&t);
        constant(f, 2);
        return aml_number(0);
    case 0x24:
    case 0x26:
    case 0x27:
    case 0x2A:
        t = target(f);
        done(&t);
        return NULL;
    case 0x25:
        t = target(f);
        done(&t);
        number(term(f));
        return truth(true);
    case 0x28:
        a = number(term(f));
        for (int i = 15; i >= 0; i--) v = v * 10 + (a >> (i * 4) & 15);
        return give(f, aml_number(v));
    case 0x29:
        a = number(term(f));
        for (int i = 0; i < 16 && a; i++, a /= 10) v |= a % 10 << (i * 4);
        return give(f, aml_number(v));
    case 0x30: return aml_number(0x20260101);
    case 0x31: return mkref(T_DEBUG, NULL, NULL, 0);
    case 0x32:
        constant(f, 5);
        number(term(f));
        return bad("the firmware reports a fatal error");
    case 0x33: return aml_number(H->now ? H->now() * 10 : 0);
    case 0x80:
        o = mk(AML_REGION);
        n = create(f, o);
        a = constant(f, 1);
        if (n) {
            o->r.space = a;
            o->r.scope = f->scope;
            o->r.late = f->p;
        }
        if (fail) return NULL;
        end = f->p;
        a = number(term(f));
        v = number(term(f));
        if (fail) {  // names that come later are tried again at the first access
            fail = 0;
            f->p = end;
            skip(f, 0);
            skip(f, 0);
        } else if (n) {
            o->r.late = NULL;
            o->r.base = a;
            o->r.len = v;
        }
        return NULL;
    case 0x81:
    case 0x86:
    case 0x87: {
        end = pkg_end(f);
        obj p = { .type = AML_FIELD };
        if (op == 0x86) {
            p.f.index = named(f, AML_FIELD);
            p.f.data = fail ? NULL : named(f, AML_FIELD);
        } else {
            p.f.region = named(f, AML_REGION);
            if (op == 0x87 && !fail) {
                p.f.bank = named(f, AML_FIELD);
                p.f.value = number(term(f));
            }
        }
        if (!fail) {
            p.f.flags = constant(f, 1);
            fields(f, end, p);
        }
        aml_put(p.f.region);
        aml_put(p.f.index);
        aml_put(p.f.data);
        aml_put(p.f.bank);
        f->p = end;
        return NULL;
    }
    case 0x82:
    case 0x83:
    case 0x84:
    case 0x85: {
        end = pkg_end(f);
        n = create(f, mk(op == 0x82 ? AML_DEVICE : op == 0x83 ? AML_CPU : op == 0x84 ? AML_POWER : AML_THERMAL));
        if (op == 0x83) constant(f, 6);
        if (op == 0x84) constant(f, 3);
        if (n && !fail) within(f, n, end);
        f->p = end;
        return NULL;
    }
    case 0x88:
        o = mk(AML_REGION);
        o->r.space = 0x7E;
        create(f, o);
        for (int i = 0; i < 3; i++) aml_put(term(f));
        return NULL;
    }
    return bad("unknown code 5B %02X", op);
}

static obj *index_ref(struct frame *f) {
    obj *c = resolve(term(f));
    u64 i = number(term(f));
    if (!c || fail) {
        aml_put(c);
        return NULL;
    }
    if (c->type != AML_PKG && c->type != AML_BUF && c->type != AML_STR) {
        int t = c->type;
        aml_put(c);
        return bad("type %d has no elements", t);
    }
    if (i >= (c->type == AML_PKG ? c->pkg.n : c->b.len)) {
        u32 n = c->type == AML_PKG ? c->pkg.n : c->b.len;
        aml_put(c);
        return bad("element %llu of %u", (unsigned long long)i, n);
    }
    obj *r = mkref(T_INDEX, c, NULL, i);
    struct target t = target(f);
    if (t.kind == T_CELL && !t.arg) {
        aml_put(t.o->v);
        t.o->v = aml_get(r);
    } else if (t.kind) store(&t, r, true);
    done(&t);
    return r;
}

static obj *invoke(struct frame *f) {
    node *n = lookup(f);
    if (!n) return NULL;
    if (!n->o || n->o->type != AML_METHOD) return value_of(n);
    obj *argv[7] = { 0 };
    int argc = n->o->m.args;
    for (int i = 0; i < argc && !fail; i++) argv[i] = term(f);
    obj *r = fail ? NULL : call(n, argc, argv);
    for (int i = 0; i < argc; i++) aml_put(argv[i]);
    return r;
}

static obj *term_(struct frame *f) {
    if (f->p >= f->end) return bad("the code is cut off");
    u8 op = *f->p;
    if (is_name(op) && op != 0x5B) return invoke(f);
    f->p++;
    const u8 *end;
    node *n;
    obj *o, *p;
    struct target t;
    u64 a, b;
    switch (op) {
    case 0x00: return aml_number(0);
    case 0x01: return aml_number(1);
    case 0xFF: return aml_number(~0ULL);
    case 0x0A: return aml_number(constant(f, 1));
    case 0x0B: return aml_number(constant(f, 2));
    case 0x0C: return aml_number(constant(f, 4));
    case 0x0E: return aml_number(constant(f, 8));
    case 0x0D: {
        const u8 *z = memchr(f->p, 0, f->end - f->p);
        if (!z) return bad("a text without an end");
        o = bytes(AML_STR, f->p, z - f->p);
        f->p = z + 1;
        return o;
    }
    case 0x11: return buffer(f);
    case 0x12: return package(f, false);
    case 0x13: return package(f, true);
    case 0x5B: return extended(f);
    case 0x06: {
        n = lookup(f);
        node *m = create(f, NULL);
        if (m && n && m != n) m->alias = n;
        return NULL;
    }
    case 0x08: {
        const u8 *at = f->p;
        struct path q;
        if (!read_path(f, &q)) return NULL;
        o = term(f);
        const u8 *after = f->p;
        f->p = at;
        if (!fail) create(f, o ? o : mk(AML_NONE));
        f->p = after;
        return NULL;
    }
    case 0x10: {
        end = pkg_end(f);
        n = lookup(f);
        if (!n) {
            fail = f->owner != 0;  // parts for devices that this computer does not have
            f->p = end;
            return NULL;
        }
        within(f, n, end);
        f->p = end;
        return NULL;
    }
    case 0x14: {
        end = pkg_end(f);
        o = mk(AML_METHOD);
        n = create(f, o);
        if (n) {
            o->m.args = constant(f, 1) & 7;
            o->m.code = f->p;
            o->m.end = end;
        }
        f->p = end;
        return NULL;
    }
    case 0x15: {
        struct path q;
        read_path(f, &q);
        constant(f, 2);
        return NULL;
    }
    case 0x60 ... 0x6E: o = (*cell(f, op))->v; return o ? aml_get(o) : aml_number(0);
    case 0x70: return give(f, term(f));
    case 0x9D:
        o = resolve(term(f));
        t = target(f);
        store(&t, o, false);
        done(&t);
        return o;
    case 0x71:
        t = target(f);
        o = fail ? NULL : mkref(t.kind, aml_get(t.o), t.n, t.idx);
        done(&t);
        return o;
    case 0x72: a = number(term(f)); return give(f, aml_number(a + number(term(f))));
    case 0x74: a = number(term(f)); return give(f, aml_number(a - number(term(f))));
    case 0x77: a = number(term(f)); return give(f, aml_number(a * number(term(f))));
    case 0x7B: a = number(term(f)); return give(f, aml_number(a & number(term(f))));
    case 0x7C: a = number(term(f)); return give(f, aml_number(~(a & number(term(f)))));
    case 0x7D: a = number(term(f)); return give(f, aml_number(a | number(term(f))));
    case 0x7E: a = number(term(f)); return give(f, aml_number(~(a | number(term(f)))));
    case 0x7F: a = number(term(f)); return give(f, aml_number(a ^ number(term(f))));
    case 0x79:
        a = number(term(f));
        b = number(term(f));
        return give(f, aml_number(b < 64 ? a << b : 0));
    case 0x7A:
        a = number(term(f));
        b = number(term(f));
        return give(f, aml_number(b < 64 ? a >> b : 0));
    case 0x80: return give(f, aml_number(~number(term(f))));
    case 0x85:
        a = number(term(f));
        b = number(term(f));
        if (!b && !fail) return bad("division by zero");
        return give(f, aml_number(fail ? 0 : a % b));
    case 0x78:
        a = number(term(f));
        b = number(term(f));
        if (!b && !fail) return bad("division by zero");
        if (fail) return NULL;
        aml_put(give(f, aml_number(a % b)));
        return give(f, aml_number(a / b));
    case 0x81: a = number(term(f)); return give(f, aml_number(a ? 64 - __builtin_clzll(a) : 0));
    case 0x82: a = number(term(f)); return give(f, aml_number(a ? __builtin_ctzll(a) + 1 : 0));
    case 0x75:
    case 0x76:
        t = target(f);
        o = fail ? NULL : aml_number(number(load(&t)) + (op == 0x75 ? 1 : -1));
        store(&t, o, true);
        done(&t);
        return o;
    case 0x73:
        o = term(f);
        p = term(f);
        o = concat(o, p);
        return o ? give(f, o) : NULL;
    case 0x84: {
        o = raw(term(f));
        p = raw(term(f));
        obj *r = NULL;
        if (o && p && !fail) {
            u32 x = res_size(o), y = res_size(p);
            r = bytes(AML_BUF, NULL, x + y + 2);
            memcpy(r->b.p, o->b.p, x);
            memcpy(r->b.p + x, p->b.p, y);
            r->b.p[x + y] = 0x79;  // the sum behind it may be zero
        }
        aml_put(o);
        aml_put(p);
        return r ? give(f, r) : NULL;
    }
    case 0x83:
        o = term(f);
        if (!o) return NULL;
        if (o->type == AML_STR) {
            n = aml_find(f->scope, (char *)o->b.p);
            aml_put(o);
            return n ? value_of(n) : bad("DerefOf: no such name");
        }
        return o->type == AML_REF ? follow(o) : o;
    case 0x86: {
        t = target(f);
        a = number(term(f));
        n = t.kind == T_NODE ? t.n : NULL;
        if (t.kind == T_CELL && t.o->v && t.o->v->type == AML_REF) n = t.o->v->ref.n;
        if (n && !fail && H->notify) H->notify(n, a);
        done(&t);
        return NULL;
    }
    case 0x87: {
        t = target(f);
        o = fail ? NULL : load(&t);
        done(&t);
        a = !o ? 0 : o->type == AML_PKG ? o->pkg.n : o->type == AML_BUF || o->type == AML_STR ? o->b.len : wide ? 8 : 4;
        aml_put(o);
        return aml_number(a);
    }
    case 0x88: return index_ref(f);
    case 0x89: {
        obj *pk = resolve(term(f));
        int o1 = constant(f, 1);
        a = number(term(f));
        int o2 = constant(f, 1);
        b = number(term(f));
        u64 from = number(term(f)), found = ~0ULL;
        if (pk && pk->type == AML_PKG && !fail)
            for (u32 i = from; i < pk->pkg.n; i++) {
                obj *e = element(pk, i);
                bool hit = match(o1, e, a) && match(o2, e, b);
                aml_put(e);
                if (hit) {
                    found = i;
                    break;
                }
            }
        aml_put(pk);
        return aml_number(found);
    }
    case 0x8A: subfield(f, 32); return NULL;
    case 0x8B: subfield(f, 16); return NULL;
    case 0x8C: subfield(f, 8); return NULL;
    case 0x8D: subfield(f, 1); return NULL;
    case 0x8F: subfield(f, 64); return NULL;
    case 0x8E: {
        a = AML_NONE;
        if (f->p < f->end && is_name(*f->p)) {
            n = lookup(f);
            if (n && n->o) a = n->o->type;
        } else {
            t = target(f);
            if (t.kind == T_DEBUG) a = AML_DEBUG;
            else if (t.kind == T_CELL) {
                o = t.o->v;
                if (o && o->type == AML_REF) {
                    if (o->ref.kind == T_NODE && !o->ref.o) a = o->ref.n->o ? o->ref.n->o->type : 0;
                    else {
                        p = resolve(aml_get(o));
                        a = p ? p->type : 0;
                        aml_put(p);
                    }
                } else a = o ? o->type : 0;
            } else if (t.kind == T_INDEX) {
                if (t.o->type == AML_PKG) {
                    o = element(t.o, t.idx);
                    a = !o                                                           ? 0
                        : o->type == AML_REF && o->ref.kind == T_NODE && o->ref.n->o ? o->ref.n->o->type
                                                                                     : o->type;
                    aml_put(o);
                } else a = AML_BUFFIELD;
            } else if (t.kind == T_NODE) a = t.n->o ? t.n->o->type : 0;
            done(&t);
        }
        return aml_number(a);
    }
    case 0x90:
        a = number(term(f));
        b = number(term(f));
        return truth(a && b);
    case 0x91:
        a = number(term(f));
        b = number(term(f));
        return truth(a || b);
    case 0x92: return truth(!number(term(f)));
    case 0x93: o = term(f); return truth(compare(o, term(f)) == 0);
    case 0x94: o = term(f); return truth(compare(o, term(f)) > 0);
    case 0x95: o = term(f); return truth(compare(o, term(f)) < 0);
    case 0x96: o = raw(term(f)); return o ? give(f, o) : NULL;
    case 0x97: o = text(term(f), 10); return o ? give(f, o) : NULL;
    case 0x98: o = text(term(f), 16); return o ? give(f, o) : NULL;
    case 0x99:
        o = resolve(term(f));
        if (!o) return NULL;
        a = o->type == AML_STR ? text_number(o, true) : number(aml_get(o));
        aml_put(o);
        return give(f, aml_number(a));
    case 0x9C: {
        o = raw(term(f));
        a = number(term(f));
        if (!o || fail) {
            aml_put(o);
            return NULL;
        }
        u32 k = 0;
        while (k < o->b.len && k < a && o->b.p[k]) k++;
        p = bytes(AML_STR, o->b.p, k);
        aml_put(o);
        return give(f, p);
    }
    case 0x9E: {
        o = resolve(term(f));
        a = number(term(f));
        b = number(term(f));
        if (o && o->type == AML_INT) o = text(o, 0);
        if (!o || fail || (o->type != AML_STR && o->type != AML_BUF)) {
            aml_put(o);
            return bad("Mid of the wrong thing");
        }
        u64 from = MIN(a, (u64)o->b.len), n2 = MIN(b, o->b.len - from);
        p = bytes(o->type, o->b.p + from, n2);
        aml_put(o);
        return give(f, p);
    }
    case 0x9F: f->flow = CONTINUE; return NULL;
    case 0xA5: f->flow = BREAK; return NULL;
    case 0xA0: {
        end = pkg_end(f);
        a = number(term(f));
        if (a && !fail) run(f, end);
        if (f->flow != GO || fail) return NULL;
        f->p = end;
        if (f->p < f->end && *f->p == 0xA1) {
            f->p++;
            end = pkg_end(f);
            if (!a && !fail) run(f, end);
            if (f->flow == GO && !fail) f->p = end;
        }
        return NULL;
    }
    case 0xA1:  // without its If: the condition was true
        end = pkg_end(f);
        f->p = end;
        return NULL;
    case 0xA2: {
        end = pkg_end(f);
        const u8 *top = f->p;
        for (u32 rounds = 0; !fail; rounds++) {
            f->p = top;
            const u8 *outer = f->end;
            f->end = end;
            a = number(term(f));
            f->end = outer;
            if (!a || fail) break;
            run(f, end);
            if (f->flow == BREAK || f->flow == CONTINUE) {
                bool stop = f->flow == BREAK;
                f->flow = GO;
                if (stop) break;
            }
            if (f->flow == RETURN) return NULL;
            if (rounds > 10000000 || (rounds % 64 == 63 && H->now && H->now() > deadline)) bad("a loop does not end");
        }
        f->p = end;
        return NULL;
    }
    case 0xA3:
    case 0xCC: return NULL;
    case 0xA4:
        o = term(f);
        aml_put(f->ret);
        f->ret = o;
        f->flow = RETURN;
        return NULL;
    }
    return bad("unknown code %02X", op);
}

static obj *term(struct frame *f) {
    if (fail) return NULL;
    aml_steps++;
    if (++nesting > 900) return nesting--, bad("the code is nested too deeply");
    obj *o = term_(f);
    nesting--;
    if (fail) {
        aml_put(o);
        return NULL;
    }
    return o;
}

static obj *call(node *n, int argc, obj **argv) {
    obj *m = n->o;
    if (m->m.native) return m->m.native(argv);
    if (calls > 80) return bad("%.4s calls itself without end", n->name);
    if (H->now && H->now() > deadline) return bad("%.4s takes too long", n->name);
    struct frame f = { .p = m->m.code, .end = m->m.end, .scope = n, .owner = ++owners ? owners : ++owners };
    for (int i = 0; i < argc; i++) {
        f.arg[i] = mk(AML_CELL);
        f.arg[i]->v = aml_get(argv[i]);
    }
    aml_get(m);
    calls++;
    run(&f, m->m.end);
    calls--;
    if (fail && calls < 3 && strlen(why) < 110) sprintf(why + strlen(why), ", in %.4s", n->name);
    for (int i = 0; i < 8; i++) aml_put(f.local[i]);
    for (int i = 0; i < 7; i++) aml_put(f.arg[i]);
    obj *r = f.ret ? f.ret : aml_number(0);
    // what is returned may be one of the names that vanish now
    if (r && r->type == AML_REF && r->ref.kind == T_NODE && r->ref.n)
        for (int i = 0; i < f.nmade; i++)
            if (f.made[i] == r->ref.n) {
                aml_put(r);
                r = NULL;
                break;
            }
    while (f.nmade) drop(f.made[--f.nmade]);
    free(f.made);
    aml_put(m);
    if (fail) {
        aml_put(r);
        r = NULL;
    }
    return r;
}

// ---- for the outside ----------------------------------------------------------------------------
static obj *osi(obj **arg) {  // firmware switches parts on and off by what it is told here
    static const char *const yes[] = { "Windows 2000", "Windows 2001", "Windows 2001 SP1", "Windows 2001 SP2",
        "Windows 2001 SP3", "Windows 2001.1", "Windows 2001.1 SP1", "Windows 2006", "Windows 2006.1",
        "Windows 2006 SP1", "Windows 2006 SP2", "Windows 2009", "Windows 2012", "Windows 2013", "Windows 2015",
        "Windows 2016", "Windows 2017", "Windows 2017.2", "Windows 2018", "Windows 2018.2", "Windows 2019",
        "Windows 2020", "Windows 2021", "Windows 2022", "Module Device", "Processor Device", "3.0 Thermal Model",
        "3.0 _SCP Extensions", "Processor Aggregator Device", "Extended Address Space Descriptor" };
    obj *o = resolve(aml_get(arg[0]));
    bool ok = false;
    for (int i = 0; o && o->type == AML_STR && i < LEN(yes); i++) ok |= !strcmp((char *)o->b.p, yes[i]);
    aml_put(o);
    return truth(ok);
}

void aml_init(const struct aml_host *h, int revision) {
    static const char *const scopes[] = { "_GPE", "_PR_", "_SB_", "_SI_", "_TZ_" };
    H = h;
    wide = revision >= 2;
    memcpy(aml_root.name, "\\___", 4);
    for (int i = 0; i < 5; i++) add(&aml_root, scopes[i], 0)->o = mk(AML_DEVICE);
    add(&aml_root, "_OS_", 0)->o = bytes(AML_STR, "Microsoft Windows NT", 20);
    add(&aml_root, "_REV", 0)->o = aml_number(2);
    add(&aml_root, "_GL_", 0)->o = mk(AML_MUTEX);
    obj *m = add(&aml_root, "_OSI", 0)->o = mk(AML_METHOD);
    m->m.native = osi;
    m->m.args = 1;
}

void aml_free(void) {
    while (aml_root.child) drop(aml_root.child);
}

static void begin(void) {
    fail = 0;
    why[0] = 0;
    if (!calls && H->now) deadline = H->now() + 20000000;
}

int aml_load(const u8 *table, u32 len) {
    if (len < 36) return -1;
    begin();
    struct frame f = { .p = table + 36, .end = table + len, .scope = &aml_root };
    wrong = 0;
    run(&f, f.end);
    for (int i = 0; i < 8; i++) aml_put(f.local[i]);
    for (int i = 0; i < 7; i++) aml_put(f.arg[i]);
    aml_put(f.ret);
    return wrong ? -1 : 0;
}

node *aml_child(node *n, const char *name) {
    char s[5] = "____";
    memcpy(s, name, MIN(strlen(name), 4UL));
    return deref_alias(child(n, s));
}

node *aml_find(node *scope, const char *path) {
    node *n = scope;
    bool simple = true;
    if (*path == '\\') n = &aml_root, path++, simple = false;
    while (*path == '^') {
        if (n->parent) n = n->parent;
        path++;
        simple = false;
    }
    if (strchr(path, '.')) simple = false;
    while (*path && n) {
        char s[5] = "____";
        int k = strcspn(path, ".");
        memcpy(s, path, MIN(k, 4));
        path += k;
        path += *path == '.';
        node *c = child(n, s);
        for (node *u = n; simple && !c && u; u = u->parent) c = child(u, s);
        n = deref_alias(c);
    }
    return n;
}

node *aml_next(node *n, node *top) {
    if (n->child) return n->child;
    while (n && n != top && !n->next) n = n->parent;
    return n && n != top ? n->next : NULL;
}

char *aml_path(node *n, char *out, int size) {
    node *up[32];
    int k = 0, at = 0;
    for (; n && n != &aml_root && k < 32; n = n->parent) up[k++] = n;
    at += snprintf(out, size, "\\");
    while (k-- && at < size) {
        int l = 4;
        while (l > 1 && up[k]->name[l - 1] == '_') l--;
        at += snprintf(out + at, size - at, "%.*s%s", l, up[k]->name, k ? "." : "");
    }
    return out;
}

obj *aml_eval(node *n, const char *name, int argc, obj **argv) {
    node *c = name ? aml_child(n, name) : n;
    if (!c || !c->o) return NULL;
    int outer = calls, was = fail;
    if (!outer) begin();
    else fail = 0;
    obj *none[7] = { 0 }, *r;
    for (int i = 0; i < 7; i++)
        if (i < argc) none[i] = argv[i];
    r = c->o->type == AML_METHOD ? call(c, c->o->m.args, none) : value_of(c);
    r = resolve(r);
    if (fail) {
        aml_put(r);
        r = NULL;
        if (!outer) {
            char p[100];
            report(aml_path(c, p, sizeof(p)));
        }
    }
    fail = was;
    return r;
}

bool aml_int(node *n, const char *name, u64 *out) {
    obj *o = aml_eval(n, name, 0, NULL);
    bool ok = o && (o->type == AML_INT || o->type == AML_BUF);
    if (ok) *out = number(aml_get(o));
    aml_put(o);
    return ok;
}

obj *aml_at(obj *pkg, u32 i) {
    if (!pkg || pkg->type != AML_PKG || i >= pkg->pkg.n) return NULL;
    int was = fail;
    fail = 0;
    obj *o = resolve(element(pkg, i));
    fail = was;
    return o;
}

node *aml_node_of(obj *pkg, u32 i) {
    if (!pkg || pkg->type != AML_PKG || i >= pkg->pkg.n || !pkg->pkg.e[i] || pkg->pkg.e[i]->type != AML_REF)
        return NULL;
    obj *e = pkg->pkg.e[i];
    if (e->ref.kind != T_NODE) return NULL;
    return e->ref.o ? aml_find(e->ref.n, (const char *)e->ref.o->b.p) : e->ref.n;
}
