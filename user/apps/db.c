// SPDX-License-Identifier: GPL-3.0-or-later
// Databases, see db.h.
#include "db.h"
#include "sheet.h"
#include "edit.h"
#include <regex.h>
#include <ctype.h>
#include <termios.h>
#include <sys/ioctl.h>

// ---- rows ---------------------------------------------------------------------------------------------------
void rows_free(struct rows *r) {
    for (int i = 0; i < r->ncol; i++) free(r->name[i]), free(r->decl[i]);
    free(r->name), free(r->decl), free(r->mem), free(r->at);
    memset(r, 0, sizeof(*r));
}

void rows_head(struct rows *r, sqlite3_stmt *st) {
    rows_free(r);
    r->ncol = sqlite3_column_count(st);
    r->name = calloc(r->ncol + 1, sizeof(char *)), r->decl = calloc(r->ncol + 1, sizeof(char *));
    for (int i = 0; i < r->ncol; i++) {
        const char *n = sqlite3_column_name(st, i), *d = sqlite3_column_decltype(st, i);
        r->name[i] = strdup(n ? n : ""), r->decl[i] = strdup(d ? d : "");
    }
}

static void put_mem(struct rows *r, const void *p, size_t n) {
    if (r->len + n > r->size) {
        r->size = MAX(r->size * 3 / 2, r->len + n + 4096);
        r->mem = realloc(r->mem, r->size);
    }
    memcpy(r->mem + r->len, p, n), r->len += n;
}

bool rows_add(struct rows *r, sqlite3_stmt *st, size_t most) {
    if (r->len > most || r->n >= 1000000) return !(r->cut = true);
    if (r->n == r->cap) r->at = realloc(r->at, (r->cap = MAX(64, r->cap * 3 / 2)) * sizeof(u32));
    r->at[r->n++] = r->len;
    for (int i = 0; i < r->ncol; i++) {
        u8 t = sqlite3_column_type(st, i);
        put_mem(r, &t, 1);
        if (t == SQLITE_INTEGER) {
            i64 v = sqlite3_column_int64(st, i);
            put_mem(r, &v, 8);
        } else if (t == SQLITE_FLOAT) {
            double v = sqlite3_column_double(st, i);
            put_mem(r, &v, 8);
        } else if (t != SQLITE_NULL) {
            const void *p = t == SQLITE_TEXT ? (const void *)sqlite3_column_text(st, i) : sqlite3_column_blob(st, i);
            u32 h[2] = { 0, sqlite3_column_bytes(st, i) };
            h[0] = MIN(h[1], 400u);
            if (t == SQLITE_TEXT)
                while (h[0] < h[1] && h[0] > 0 && (((const u8 *)p)[h[0]] & 0xC0) == 0x80) h[0]--;
            put_mem(r, h, 8);
            if (h[0]) put_mem(r, p, h[0]);
            put_mem(r, "", 1);
        }
    }
    return true;
}

struct cell rows_at(const struct rows *r, int row, int col) {
    struct cell c = { .t = SQLITE_NULL };
    if (row < 0 || row >= r->n || col < 0 || col >= r->ncol) return c;
    const char *p = r->mem + r->at[row];
    for (int i = 0;; i++) {
        int t = *p++;
        u32 h[2] = { 0 };
        if (t == SQLITE_TEXT || t == SQLITE_BLOB) memcpy(h, p, 8);
        if (i == col) {
            c.t = t;
            if (t == SQLITE_INTEGER) memcpy(&c.i, p, 8), c.r = c.i;
            else if (t == SQLITE_FLOAT) memcpy(&c.r, p, 8);
            else if (t != SQLITE_NULL) c.s = p + 8, c.n = h[0], c.whole = h[1];
            return c;
        }
        p += t == SQLITE_NULL ? 0 : t == SQLITE_TEXT || t == SQLITE_BLOB ? 9 + h[0] : 8;
    }
}

static const char *real_str(double r) {  // 5.0 stays 5.0
    const char *s = num_str(r);
    return strpbrk(s, ".eEn") ? s : sfmt("%s.0", s);
}

const char *cell_line(const struct cell *c) {
    static char buf[8][420];
    static int k;
    char *o = buf[k++ & 7];
    if (c->t == SQLITE_NULL) return "NULL";
    if (c->t == SQLITE_INTEGER) snprintf(o, 420, "%lld", (long long)c->i);
    else if (c->t == SQLITE_FLOAT) snprintf(o, 420, "%s", real_str(c->r));
    else if (c->t == SQLITE_BLOB) {
        const u8 *b = (const u8 *)c->s;
        bool pic = c->n > 8 &&
            (!memcmp(b, "\x89PNG", 4) || !memcmp(b, "\xFF\xD8\xFF", 3) || !memcmp(b, "GIF8", 4) || !memcmp(b, "BM", 2));
        snprintf(o, 420, "%s, %s", pic ? "picture" : "BLOB", size_str(c->whole));
    } else {
        int n = 0;
        for (int i = 0; i < c->n && n < 400; i++) {
            u8 b = c->s[i];
            if (b == '\n') n += sprintf(o + n, "↵ ");
            else if (b >= 32) o[n++] = b;
            else o[n++] = ' ';
        }
        o[n] = 0;
        if (c->whole > c->n) strcpy(o + n, " …");
    }
    return o;
}

bool cell_same(const struct cell *a, const struct cell *b) {
    bool na = a->t == SQLITE_INTEGER || a->t == SQLITE_FLOAT, nb = b->t == SQLITE_INTEGER || b->t == SQLITE_FLOAT;
    if (na && nb) return fabs(a->r - b->r) <= 1e-9 * MAX(1, fabs(a->r));
    if (a->t != b->t) return false;
    return a->t == SQLITE_NULL || (a->n == b->n && a->whole == b->whole && !memcmp(a->s, b->s, a->n));
}

// ---- the file --------------------------------------------------------------------------------------------------
bool db_warn(struct db *d) {
    snprintf(d->err, sizeof(d->err), "%s", d->h ? sqlite3_errmsg(d->h) : "The file is not open");
    d->off = d->h ? sqlite3_error_offset(d->h) : -1;
    return false;
}

static void pattern_end(void *re) { regfree(re), free(re); }

static void regexp(sqlite3_context *x, int n, sqlite3_value **v) {  // text REGEXP pattern
    (void)n;
    const char *p = (const char *)sqlite3_value_text(v[0]), *s = (const char *)sqlite3_value_text(v[1]);
    if (!p || !s) return;
    regex_t *re = sqlite3_get_auxdata(x, 0);
    if (!re) {
        re = malloc(sizeof(*re));
        if (regcomp(re, p, REG_EXTENDED | REG_NOSUB))
            return free(re), sqlite3_result_error(x, "this pattern cannot be read", -1);
        sqlite3_result_int(x, regexec(re, s, 0, NULL, 0) == 0);
        sqlite3_set_auxdata(x, 0, re, pattern_end);
        return;
    }
    sqlite3_result_int(x, regexec(re, s, 0, NULL, 0) == 0);
}

bool db_do(struct db *d, const char *f, ...) {
    va_list a;
    va_start(a, f);
    char *q = sqlite3_vmprintf(f, a), *e = NULL;
    va_end(a);
    int r = sqlite3_exec(d->h, q, NULL, NULL, &e);
    if (r) snprintf(d->err, sizeof(d->err), "%s", e ? e : sqlite3_errmsg(d->h)), d->off = -1;
    sqlite3_free(e), sqlite3_free(q);
    return !r;
}

i64 db_num(struct db *d, const char *f, ...) {
    va_list a;
    va_start(a, f);
    char *q = sqlite3_vmprintf(f, a);
    va_end(a);
    sqlite3_stmt *st = NULL;
    i64 v = -1;
    if (sqlite3_prepare_v2(d->h, q, -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
        v = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st), sqlite3_free(q);
    return v;
}

char *db_str(struct db *d, const char *f, ...) {
    va_list a;
    va_start(a, f);
    char *q = sqlite3_vmprintf(f, a), *v = NULL;
    va_end(a);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(d->h, q, -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
        sqlite3_column_type(st, 0) != SQLITE_NULL)
        v = strdup((const char *)sqlite3_column_text(st, 0));
    sqlite3_finalize(st), sqlite3_free(q);
    return v;
}

bool db_open(struct db *d, const char *path) {
    db_close(d);
    snprintf(d->path, sizeof(d->path), "%s", path);
    d->off = -1;
    int r = sqlite3_open_v2(path, &d->h, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL);
    if (r) {  // perhaps it may only be read
        sqlite3_close(d->h);
        r = sqlite3_open_v2(path, &d->h, SQLITE_OPEN_READONLY, NULL);
    }
    if (!r) {
        sqlite3_busy_timeout(d->h, 2500);
        sqlite3_create_function(d->h, "regexp", 2, SQLITE_UTF8 | SQLITE_DETERMINISTIC, NULL, regexp, NULL, NULL);
        r = sqlite3_exec(d->h,
            "PRAGMA foreign_keys = ON; PRAGMA cache_size = -1500; SELECT count(*) FROM sqlite_schema", NULL, NULL,
            NULL);
        if (r == SQLITE_CANTOPEN || r == SQLITE_IOERR ||
            r == SQLITE_PROTOCOL)  // a journal of the kind WAL without shared memory
            r = sqlite3_exec(
                d->h, "PRAGMA locking_mode = EXCLUSIVE; SELECT count(*) FROM sqlite_schema", NULL, NULL, NULL);
    }
    if (r) {
        db_warn(d);
        if (r == SQLITE_NOTADB)
            snprintf(d->err, sizeof(d->err), "This file is not a SQLite database, or it is encrypted.");
        sqlite3_close(d->h), d->h = NULL;
        return false;
    }
    d->fixed = sqlite3_db_readonly(d->h, "main") == 1;
    db_look(d);
    return true;
}

static void forget(struct db *d) {
    for (int i = 0; i < d->n; i++) {
        struct dobj *o = &d->o[i];
        for (int k = 0; k < o->nc; k++)
            free(o->c[k].name), free(o->c[k].type), free(o->c[k].dflt), free(o->c[k].to), free(o->c[k].to_col);
        free(o->c), free(o->name), free(o->sql), free(o->of);
    }
    free(d->o), d->o = NULL, d->n = 0;
}

void db_close(struct db *d) {
    forget(d);
    if (d->h) sqlite3_close_v2(d->h);
    d->h = NULL, d->path[0] = 0, d->fixed = false;
}

static char *col_dup(sqlite3_stmt *st, int i) {
    const char *s = (const char *)sqlite3_column_text(st, i);
    return strdup(s ? s : "");
}

static sqlite3_stmt *ask(struct db *d, const char *f, ...) {
    va_list a;
    va_start(a, f);
    char *q = sqlite3_vmprintf(f, a);
    va_end(a);
    sqlite3_stmt *st = NULL;
    sqlite3_prepare_v2(d->h, q, -1, &st, NULL);
    sqlite3_free(q);
    return st;
}

void db_look(struct db *d) {
    char *open = calloc(1, 1);  // what is shown with its columns stays so
    for (int i = 0; i < d->n; i++)
        if (d->o[i].open) {
            char *m;
            asprintf(&m, "%s\n%s\n", open, d->o[i].name), free(open), open = m;
        }
    forget(d);
    if (!d->h) return free(open);
    sqlite3_stmt *st =
        ask(d, "SELECT type, name, tbl_name, coalesce(sql, '') FROM sqlite_schema ORDER BY name COLLATE NOCASE");
    int cap = 0;
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        if (d->n == cap) d->o = realloc(d->o, (cap = MAX(32, cap * 2)) * sizeof(*d->o));
        struct dobj *o = &d->o[d->n++];
        memset(o, 0, sizeof(*o));
        const char *t = (const char *)sqlite3_column_text(st, 0);
        o->kind = !strcmp(t, "table") ? O_TABLE
            : !strcmp(t, "view")      ? O_VIEW
            : !strcmp(t, "index")     ? O_INDEX
                                      : O_TRIGGER;
        o->name = col_dup(st, 1), o->of = col_dup(st, 2), o->sql = col_dup(st, 3);
        o->own = !strncmp(o->name, "sqlite_", 7);
    }
    sqlite3_finalize(st);
    st = ask(d, "PRAGMA main.table_list");
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        struct dobj *o = db_obj(d, (const char *)sqlite3_column_text(st, 1));
        if (!o) continue;
        o->norow = sqlite3_column_int(st, 4);
        if (!strcmp((const char *)sqlite3_column_text(st, 2), "shadow")) o->own = true;
    }
    sqlite3_finalize(st);
    for (int i = 0; i < d->n; i++) {
        struct dobj *o = &d->o[i];
        if (o->kind > O_VIEW) continue;
        o->open = strstr(open, sfmt("%s\n", o->name)) != NULL;
        st = ask(d, "PRAGMA table_xinfo(\"%w\")", o->name);
        while (st && sqlite3_step(st) == SQLITE_ROW) {
            if (sqlite3_column_int(st, 6) == 1) continue;
            o->c = realloc(o->c, (o->nc + 1) * sizeof(*o->c));
            struct dcol *c = &o->c[o->nc++];
            *c = (struct dcol){ .name = col_dup(st, 1),
                .type = col_dup(st, 2),
                .need = sqlite3_column_int(st, 3),
                .pk = sqlite3_column_int(st, 5),
                .made = sqlite3_column_int(st, 6) > 1 };
            if (sqlite3_column_type(st, 4) != SQLITE_NULL) c->dflt = col_dup(st, 4);
        }
        sqlite3_finalize(st);
        if (o->kind != O_TABLE || o->own) continue;
        st = ask(d, "PRAGMA foreign_key_list(\"%w\")", o->name);
        while (st && sqlite3_step(st) == SQLITE_ROW) {
            int k = db_col(o, (const char *)sqlite3_column_text(st, 3));
            if (k >= 0 && !o->c[k].to) o->c[k].to = col_dup(st, 2), o->c[k].to_col = col_dup(st, 4);
        }
        sqlite3_finalize(st);
        st = ask(d,
            "SELECT i.name, (SELECT count(*) FROM pragma_index_info(l.name)) FROM pragma_index_list(%Q) l, pragma_index_info(l.name) i WHERE l.\"unique\" AND l.origin = 'u'",
            o->name);
        while (st && sqlite3_step(st) == SQLITE_ROW) {
            const char *n = (const char *)sqlite3_column_text(st, 0);
            int k = n && sqlite3_column_int(st, 1) == 1 ? db_col(o, n) : -1;
            if (k >= 0) o->c[k].uniq = true;
        }
        sqlite3_finalize(st);
    }
    for (int i = 0; i < d->n; i++)  // a foreign key without a column means the primary key
        for (int k = 0; k < d->o[i].nc; k++) {
            struct dcol *c = &d->o[i].c[k];
            struct dobj *t = c->to && !*c->to_col ? db_obj(d, c->to) : NULL;
            for (int j = 0; t && j < t->nc; j++)
                if (t->c[j].pk == 1) free(c->to_col), c->to_col = strdup(t->c[j].name);
        }
    free(open);
}

struct dobj *db_obj(struct db *d, const char *name) {
    for (int i = 0; i < d->n && name; i++)
        if (!strcasecmp(d->o[i].name, name)) return &d->o[i];
    return NULL;
}

int db_col(const struct dobj *o, const char *name) {
    for (int i = 0; i < o->nc && name; i++)
        if (!strcasecmp(o->c[i].name, name)) return i;
    return -1;
}

const char *db_key(const struct dobj *o) {
    static const char *const K[] = { "rowid", "_rowid_", "oid" };
    for (int i = 0; i < 3; i++)
        if (db_col(o, K[i]) < 0) return K[i];
    return "rowid";
}

static bool begun(struct db *d) { return d->h && !sqlite3_get_autocommit(d->h); }
bool db_open_changes(struct db *d) {
    return d->busy ? d->changes : (d->changes = begun(d));
}  // that would wait for the thread
bool db_begin(struct db *d) { return d->direct || begun(d) || db_do(d, "BEGIN"); }

bool db_step(struct db *d) {
    if (d->fixed) return snprintf(d->err, sizeof(d->err), "This file may only be read."), false;
    if (d->direct) return true;
    if (!begun(d)) d->steps = d->merged = 0;
    if (!db_begin(d)) return false;
    if (d->steps == 100) db_do(d, "RELEASE vectra_0"), d->steps = 0, d->merged = true;
    return db_do(d, "SAVEPOINT vectra_%d", d->steps) && ++d->steps;
}

bool db_undo(struct db *d) {
    char err[sizeof(d->err)];
    strcpy(err, d->err);
    bool ok = begun(d) && d->steps > 0;
    if (ok) {
        d->steps--;
        ok = db_do(d, "ROLLBACK TO vectra_%d", d->steps) && db_do(d, "RELEASE vectra_%d", d->steps);
        if (ok && !d->steps && !d->merged) db_do(d, "ROLLBACK");
    }
    if (!ok) d->steps = 0;
    strcpy(d->err, err);
    return ok;
}

bool db_end(struct db *d, bool keep) {
    if (!begun(d)) return true;
    if (!db_do(d, keep ? "COMMIT" : "ROLLBACK")) return false;
    d->steps = d->merged = 0;
    return true;
}

bool db_control(const char *s) {
    for (;;) {  // after spaces and remarks
        while (isspace((u8)*s) || *s == ';') s++;
        if (s[0] == '-' && s[1] == '-') s += strcspn(s, "\n");
        else if (s[0] == '/' && s[1] == '*') s = strstr(s + 2, "*/") ? strstr(s + 2, "*/") + 2 : s + strlen(s);
        else break;
    }
    static const char *const W[] = { "BEGIN", "COMMIT", "END", "ROLLBACK", "SAVEPOINT", "RELEASE", "VACUUM", "ATTACH",
        "DETACH", "PRAGMA" };
    for (int i = 0; i < LEN(W); i++)
        if (!strncasecmp(s, W[i], strlen(W[i])) && !isalnum((u8)s[strlen(W[i])]) && s[strlen(W[i])] != '_') return true;
    return false;
}

// ---- statements
// ------------------------------------------------------------------------------------------------------
static int waits(void *p) { return ((struct dbrun *)p)->stop; }

void dbrun_free(struct dbrun *r) {
    for (int i = 0; i < r->n; i++) rows_free(&r->res[i].r), free(r->res[i].sql), free(r->res[i].err);
    free(r->sql);
    memset(r, 0, sizeof(*r));
}

void dbrun_all(struct dbrun *r) {
    struct db *d = r->d;
    sqlite3_progress_handler(d->h, 2000, waits, r);
    size_t room = 7 << 20;
    bool step = false;  // all its changes are taken back together
    int done = 0;
    for (const char *s = r->sql, *next; *s && !r->stop; s = next) {
        sqlite3_stmt *st = NULL;
        struct result *q = &r->res[r->n];
        double t0 = now_s();
        while (isspace((u8)*s)) s++;
        int e = sqlite3_prepare_v2(d->h, s, -1, &st, &next);
        if (!e && !st) {
            if (next == s || !*next) break;
            continue;
        }
        if (r->n == LEN(r->res) - 1) {  // only the last results are kept
            rows_free(&r->res[0].r), free(r->res[0].sql), free(r->res[0].err);
            memmove(r->res, r->res + 1, (LEN(r->res) - 1) * sizeof(r->res[0])), r->n--, q--;
        }
        memset(q, 0, sizeof(*q));
        r->n++;
        q->off = s - r->sql;
        q->sql = strndup(s, e ? strlen(s) : (size_t)(next - s));
        if (!e && r->plan) {
            sqlite3_finalize(st), st = NULL;
            char *p = sqlite3_mprintf("EXPLAIN QUERY PLAN %s", q->sql);
            e = sqlite3_prepare_v2(d->h, p, -1, &st, NULL);
            sqlite3_free(p);
        }
        bool writes = !e && !sqlite3_stmt_readonly(st) && !db_control(q->sql), refused = false;
        r->risky = writes && (d->steps > step || d->merged);
        if (writes && !(step && (d->direct || begun(d))) && !(step = db_step(d))) e = SQLITE_ERROR, refused = true;
        if (!e) {
            i64 was = sqlite3_total_changes64(d->h);
            if (sqlite3_column_count(st)) rows_head(&q->r, st), q->rows = true;
            while ((e = sqlite3_step(st)) == SQLITE_ROW)
                if (!rows_add(&q->r, st, room)) break;
            q->changes = sqlite3_total_changes64(d->h) - was;
            if (e == SQLITE_ROW || e == SQLITE_DONE) e = 0;
            room -= MIN(q->r.len, room), done += writes && !e;
        }
        r->risky = false;
        if (e) {
            if (!refused) db_warn(d);
            q->err = strdup(r->stop ? "Stopped" : d->err);
            q->rows = false;
            if (d->off >= 0 && !r->plan) q->off += d->off;
        }
        sqlite3_finalize(st);
        q->ms = (now_s() - t0) * 1000;
        if (e) break;
    }
    sqlite3_progress_handler(d->h, 0, NULL, NULL);
    if (step && !done && !d->direct) db_undo(d);
}

bool db_script(struct db *d, const char *sql) {
    char *e = NULL;
    int r = sqlite3_exec(d->h, sql, NULL, NULL, &e);
    if (r) snprintf(d->err, sizeof(d->err), "%s", e ? e : "The statements could not be run");
    sqlite3_free(e);
    return !r;
}

// ---- what goes out
// --------------------------------------------------------------------------------------------------------
const char *const X_EXT[NX] = { "csv", "tsv", "json", "sql", "md", "html", "xlsx" };

const char *sql_name(const char *s) {
    static char buf[8][200];
    static int k;
    bool plain = isalpha((u8)*s) || *s == '_';
    for (const char *p = s; *p; p++) plain &= isalnum((u8)*p) || *p == '_';
    if (plain) plain = !sqlite3_keyword_check(s, strlen(s));
    char *o = buf[k++ & 7];
    return sqlite3_snprintf(200, o, plain ? "%s" : "\"%w\"", s);
}

static void json_text(FILE *f, const char *s, int n) {
    putc('"', f);
    for (int i = 0; i < n; i++) {
        u8 c = s[i];
        if (c == '"' || c == '\\') putc('\\', f), putc(c, f);
        else if (c == '\n') fputs("\\n", f);
        else if (c == '\t') fputs("\\t", f);
        else if (c < 32) fprintf(f, "\\u%04x", c);
        else putc(c, f);
    }
    putc('"', f);
}

static void field(FILE *f, const char *s, int n, char sep) {  // of a CSV file
    bool q = false;
    for (int i = 0; i < n; i++) q |= s[i] == sep || s[i] == '"' || s[i] == '\n' || s[i] == '\r';
    if (!n || !q) {
        fwrite(s, 1, n, f);
        return;
    }
    putc('"', f);
    for (int i = 0; i < n; i++) {
        if (s[i] == '"') putc('"', f);
        putc(s[i], f);
    }
    putc('"', f);
}

static void literal(FILE *f, sqlite3_stmt *st, int i) {  // a value as SQL
    int t = sqlite3_column_type(st, i);
    if (t == SQLITE_NULL) fputs("NULL", f);
    else if (t == SQLITE_INTEGER) fprintf(f, "%lld", (long long)sqlite3_column_int64(st, i));
    else if (t == SQLITE_FLOAT) {
        double v = sqlite3_column_double(st, i);
        fputs(isinf(v) ? (v < 0 ? "-9.0e999" : "9.0e999") : real_str(v), f);
    } else if (t == SQLITE_BLOB) {
        const u8 *b = sqlite3_column_blob(st, i);
        fputs("X'", f);
        for (int n = sqlite3_column_bytes(st, i), k = 0; k < n; k++) fprintf(f, "%02X", b[k]);
        putc('\'', f);
    } else {
        const char *s = (const char *)sqlite3_column_text(st, i);
        putc('\'', f);
        for (; *s; s++) {
            if (*s == '\'') putc('\'', f);
            putc(*s, f);
        }
        putc('\'', f);
    }
}

static void row_out(FILE *f, sqlite3_stmt *st, int kind, const char *table, i64 row) {
    int n = sqlite3_column_count(st);
    if (kind == X_JSON) fputs(row ? ",\n  {" : "\n  {", f);
    if (kind == X_SQL) fprintf(f, "INSERT INTO %s VALUES (", sql_name(table));
    if (kind == X_MD) fputs("|", f);
    if (kind == X_HTML) fputs("<tr>", f);
    for (int i = 0; i < n; i++) {
        int t = sqlite3_column_type(st, i);
        if (kind == X_SQL) {
            if (i) fputs(", ", f);
            literal(f, st, i);
            continue;
        }
        const char *s = t == SQLITE_BLOB ? NULL
            : t == SQLITE_FLOAT          ? real_str(sqlite3_column_double(st, i))
                                         : (const char *)sqlite3_column_text(st, i);
        char hex[4];
        if (kind == X_CSV || kind == X_TSV) {
            if (i) putc(kind == X_CSV ? ',' : '\t', f);
            if (t == SQLITE_BLOB)
                for (int b = sqlite3_column_bytes(st, i), k = 0; k < b; k++)
                    snprintf(hex, 4, "%02x", ((const u8 *)sqlite3_column_blob(st, i))[k]), fputs(hex, f);
            else if (s) field(f, s, strlen(s), kind == X_CSV ? ',' : '\t');
        } else if (kind == X_JSON) {
            const char *name = sqlite3_column_name(st, i);
            fputs(i ? ", " : "", f), json_text(f, name, strlen(name)), fputs(": ", f);
            if (t == SQLITE_NULL) fputs("null", f);
            else if (t == SQLITE_TEXT) json_text(f, s, sqlite3_column_bytes(st, i));
            else if (t == SQLITE_BLOB) {
                putc('"', f);
                for (int b = sqlite3_column_bytes(st, i), k = 0; k < b; k++)
                    fprintf(f, "%02x", ((const u8 *)sqlite3_column_blob(st, i))[k]);
                putc('"', f);
            } else fputs(s, f);
        } else {
            if (kind == X_HTML) fputs(t == SQLITE_INTEGER || t == SQLITE_FLOAT ? "<td class=\"n\">" : "<td>", f);
            else putc(' ', f);
            for (const char *p = s ? s : t == SQLITE_BLOB ? "(blob)" : ""; *p; p++) {
                if (kind == X_HTML && (*p == '<' || *p == '>' || *p == '&'))
                    fputs(*p == '<' ? "&lt;" : *p == '>' ? "&gt;" : "&amp;", f);
                else if (kind == X_MD && *p == '|') fputs("\\|", f);
                else if (*p == '\n') fputs(kind == X_MD ? "<br>" : "<br>\n", f);
                else putc(*p, f);
            }
            fputs(kind == X_HTML ? "</td>" : " |", f);
        }
    }
    fputs(kind == X_JSON ? "}" : kind == X_SQL ? ");\n" : kind == X_HTML ? "</tr>\n" : "\n", f);
}

static void head_out(FILE *f, sqlite3_stmt *st, int kind, const char *title) {
    int n = sqlite3_column_count(st);
    if (kind == X_JSON) fputs("[", f);
    if (kind == X_HTML)
        fprintf(f,
            "<!DOCTYPE html>\n<meta charset=\"utf-8\">\n<title>%s</title>\n<style>body{font:15px sans-serif;margin:2em}table{border-collapse:collapse}td,th{border:1px solid #ccd;padding:.35em .7em;text-align:left}th{background:#eef}.n{text-align:right}</style>\n<table>\n<tr>",
            title);
    if (kind == X_MD) fputs("|", f);
    for (int i = 0; i < n && kind != X_JSON && kind != X_SQL; i++) {
        const char *s = sqlite3_column_name(st, i);
        if (kind == X_CSV || kind == X_TSV) {
            if (i) putc(kind == X_CSV ? ',' : '\t', f);
            field(f, s, strlen(s), kind == X_CSV ? ',' : '\t');
        } else fprintf(f, kind == X_MD ? " %s |" : "<th>%s</th>", s);
    }
    if (kind == X_CSV || kind == X_TSV) putc('\n', f);
    if (kind == X_HTML) fputs("</tr>\n", f);
    if (kind == X_MD) {
        fputs("\n|", f);
        for (int i = 0; i < n; i++) fputs(" --- |", f);
        putc('\n', f);
    }
}

i64 db_export(struct db *d, const char *sql, const char *path, int kind, const char *table) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(d->h, sql, -1, &st, NULL) || !st) return db_warn(d), sqlite3_finalize(st), -1;
    i64 n = 0;
    int e;
    if (kind == X_XLSX) {
        struct book *b = bk_new();
        ws_name(b, 0, table);
        int nc = sqlite3_column_count(st);
        for (int i = 0; i < nc; i++)
            cell_set(own_ws(b, 0), 0, i, (struct val){ .t = V_TEXT, .s = sqlite3_column_name(st, i) });
        struct xf look = { .fl = C_BOLD };
        area_look(b, 0, (struct area){ 0, 0, 0, nc - 1 }, XF_FL, look, C_BOLD);
        while ((e = sqlite3_step(st)) == SQLITE_ROW && n < 200000) {
            n++;
            for (int i = 0; i < nc; i++) {
                int t = sqlite3_column_type(st, i);
                if (t == SQLITE_INTEGER || t == SQLITE_FLOAT)
                    cell_set(own_ws(b, 0), n, i, (struct val){ .t = V_NUM, .n = sqlite3_column_double(st, i) });
                else if (t == SQLITE_TEXT)
                    cell_set(
                        own_ws(b, 0), n, i, (struct val){ .t = V_TEXT, .s = (const char *)sqlite3_column_text(st, i) });
            }
        }
        if (e != SQLITE_DONE && e != SQLITE_ROW) db_warn(d), n = -1;
        else if (book_save(b, path, d->err, sizeof(d->err))) n = -1;
        bk_free(b), sqlite3_finalize(st);
        return n;
    }
    char tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof(tmp), "%s.part", path);
    FILE *f = !strcmp(path, "-") ? stdout : fopen(tmp, "w");
    if (!f)
        return snprintf(d->err, sizeof(d->err), "%s: %s", short_path(path), strerror(errno)), sqlite3_finalize(st), -1;
    head_out(f, st, kind, table);
    while ((e = sqlite3_step(st)) == SQLITE_ROW) row_out(f, st, kind, table, n++);
    if (kind == X_JSON) fputs(n ? "\n]\n" : "]\n", f);
    if (kind == X_HTML) fputs("</table>\n", f);
    if (e != SQLITE_DONE) db_warn(d), n = -1;
    sqlite3_finalize(st);
    if (f == stdout) return fflush(f), n;
    bool bad = ferror(f);
    if (fclose(f) || bad || (n >= 0 && rename(tmp, path)))
        snprintf(d->err, sizeof(d->err), "%s: %s", short_path(path), strerror(errno)), n = -1;
    if (n < 0) unlink(tmp);
    return n;
}

i64 db_dump(struct db *d, FILE *f, const char *only) {
    i64 n = 0;
    if (!only) fputs("PRAGMA foreign_keys = OFF;\nBEGIN TRANSACTION;\n", f);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < d->n; i++) {
            struct dobj *o = &d->o[i];
            if (o->own || (only && strcasecmp(o->of, only)) || (o->kind == O_TABLE) != !pass || !*o->sql) continue;
            fprintf(f, "%s;\n", o->sql);
            if (pass) continue;
            char *cols = strdup("");
            for (int k = 0; k < o->nc; k++) {
                if (o->c[k].made) continue;
                char *m = sqlite3_mprintf("%s%s\"%w\"", cols, *cols ? ", " : "", o->c[k].name);
                free(cols), cols = strdup(m), sqlite3_free(m);
            }
            sqlite3_stmt *st = ask(d, "SELECT %s FROM \"%w\"", cols, o->name);
            bool all = true;
            for (int k = 0; k < o->nc; k++) all &= !o->c[k].made;
            while (st && sqlite3_step(st) == SQLITE_ROW) {
                fprintf(f, all ? "INSERT INTO %s VALUES (" : "INSERT INTO %s (", sql_name(o->name));
                if (!all) fprintf(f, "%s) VALUES (", cols);
                for (int k = 0; k < sqlite3_column_count(st); k++) fputs(k ? ", " : "", f), literal(f, st, k);
                fputs(");\n", f), n++;
            }
            sqlite3_finalize(st), free(cols);
        }
    if (!only) fputs("COMMIT;\n", f);
    return n;
}

// ---- what comes in
// -----------------------------------------------------------------------------------------------------------
static bool number(const char *s, bool *real) {
    const char *p = s + (*s == '-' || *s == '+');
    if (!isdigit((u8)*p) && *p != '.') return false;
    if (*p == '0' && isdigit((u8)p[1])) return false;  // 007 and telephone numbers stay as they are
    if (strspn(p, "0123456789") == strlen(p) && strlen(p) < 19) return true;
    char *e;
    strtod(s, &e);
    if (*e || strpbrk(s, "xXnNiI") || strspn(p, "0123456789") == strlen(p)) return false;
    return *real = true;
}

bool csv_next(struct csv *c) {
    if (c->at >= c->n) return false;
    size_t o = 0, i = c->at;
    c->nf = 0;
#define OUT(x) \
    (o + 4 > c->cline ? (void)(c->line = realloc(c->line, c->cline = c->cline * 2 + 256)) : (void)0, c->line[o++] = (x))
    size_t *at = NULL;
    int cap = 0;
    for (bool more = true; more;) {
        if (c->nf == cap) at = realloc(at, (cap = cap * 2 + 16) * sizeof(*at));
        at[c->nf++] = o;
        more = false;
        bool q = i < c->n && c->b[i] == '"';
        if (q) i++;
        for (; i < c->n; i++) {
            char k = c->b[i];
            if (q && k == '"') {
                if (i + 1 < c->n && c->b[i + 1] == '"') i++, OUT('"');
                else q = false;
            } else if (!q && k == c->sep) {
                i++, more = true;
                break;
            } else if (!q && (k == '\n' || k == '\r')) {
                i += k == '\r' && i + 1 < c->n && c->b[i + 1] == '\n' ? 2 : 1;
                break;
            } else if (k) OUT(k);
        }
        OUT(0);
    }
#undef OUT
    if (c->nf > c->cf) c->f = realloc(c->f, (c->cf = c->nf) * sizeof(char *));
    for (int k = 0; k < c->nf; k++) c->f[k] = c->line + at[k];
    free(at);
    c->at = i;
    return true;
}

void csv_head(struct csv *c, bool on) {
    c->at = c->n > 3 && !memcmp(c->b, "\xEF\xBB\xBF", 3) ? 3 : 0, c->head = on;
    if (on) csv_next(c);
    for (int i = 0; i < c->nc; i++) {
        const char *s = on && i < c->nf ? c->f[i] : "";
        bool taken = !*s;
        for (int k = 0; k < i && !taken; k++) taken = !strcasecmp(c->name[k], s);
        s = strdup(taken ? *s ? sfmt("%s_%d", s, i + 1) : sfmt("field%d", i + 1) : s);
        free(c->name[i]), c->name[i] = (char *)s;
    }
}

bool csv_start(struct csv *c, const char *path) {
    memset(c, 0, sizeof(*c));
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat s;
    if (fd < 0 || fstat(fd, &s) || !S_ISREG(s.st_mode) || !s.st_size) return close(fd), false;
    c->b = mmap(NULL, s.st_size, PROT_READ, MAP_PRIVATE, fd, 0);  // only the part that is read takes memory
    close(fd);
    if (c->b == MAP_FAILED) return c->b = NULL, false;
    c->n = s.st_size;
    size_t from = c->n > 3 && !memcmp(c->b, "\xEF\xBB\xBF", 3) ? 3 : 0, best = 0;
    char sep = ',';
    for (const char *p = ",;\t|"; *p; p++) {  // the separator that gives the same number of fields in every line
        c->sep = *p, c->at = from;
        int first = 0, same = 0;
        for (int i = 0; i < 20 && csv_next(c); i++) first = i ? first : c->nf, same += c->nf == first;
        size_t mark = first > 1 ? (size_t)same * 100 + first : 0;
        if (mark > best) best = mark, sep = *p;
    }
    c->sep = sep;
    c->at = from;
    if (!csv_next(c)) return csv_end(c), false;
    c->nc = c->nf;
    c->name = calloc(c->nc, sizeof(char *)), c->type = calloc(c->nc, sizeof(char *));
    c->head = true;
    bool real;
    for (int i = 0; i < c->nc; i++) c->name[i] = strdup(c->f[i]), c->head &= *c->f[i] && !number(c->f[i], &real);
    u8 *kind = calloc(c->nc, 1);  // 0 empty, 1 whole numbers, 2 numbers, 3 text
    if (!c->head) c->at = from;
    for (int r = 0; r < 3000 && csv_next(c); r++)
        for (int i = 0; i < MIN(c->nf, c->nc); i++) {
            if (!*c->f[i]) continue;
            real = false;
            kind[i] = MAX(kind[i], number(c->f[i], &real) ? (real ? 2 : 1) : 3);
        }
    for (int i = 0; i < c->nc; i++) c->type[i] = strdup(kind[i] == 1 ? "INTEGER" : kind[i] == 2 ? "REAL" : "TEXT");
    csv_head(c, c->head);
    free(kind);
    return true;
}

void csv_end(struct csv *c) {
    for (int i = 0; i < c->nc && c->name; i++) free(c->name[i]), free(c->type[i]);
    free(c->name), free(c->type), free(c->f), free(c->line);
    if (c->b) munmap(c->b, c->n);
    memset(c, 0, sizeof(*c));
}

i64 csv_import(struct db *d, struct csv *c, const char *table, bool fresh, struct task *t) {
    if (!db_begin(d) || !db_do(d, "SAVEPOINT import")) return -1;
    char *q = sqlite3_mprintf("CREATE TABLE \"%w\" (", table),
         *v = sqlite3_mprintf("INSERT INTO \"%w\" VALUES (", table), *m;
    for (int i = 0; i < c->nc; i++) {
        m = sqlite3_mprintf("%s%s\"%w\" %s", q, i ? ", " : "", c->name[i], c->type[i]), sqlite3_free(q), q = m;
        m = sqlite3_mprintf("%s%s?", v, i ? ", " : ""), sqlite3_free(v), v = m;
    }
    m = sqlite3_mprintf("%s)", v), sqlite3_free(v), v = m;
    bool ok = !fresh || db_do(d, "%s)", q);
    sqlite3_stmt *st = NULL;
    if (ok && sqlite3_prepare_v2(d->h, v, -1, &st, NULL)) ok = db_warn(d);
    i64 n = 0;
    while (ok && csv_next(c)) {
        if (c->nf == 1 && !*c->f[0] && c->nc > 1) continue;  // an empty line
        for (int i = 0; i < c->nc; i++) {
            const char *s = i < c->nf ? c->f[i] : "";
            if (!*s && *c->type[i] != 'T') sqlite3_bind_null(st, i + 1);
            else sqlite3_bind_text(st, i + 1, s, -1, SQLITE_TRANSIENT);
        }
        if (sqlite3_step(st) != SQLITE_DONE) ok = db_warn(d);
        sqlite3_reset(st), n++;
        if (t && !(n & 1023)) {
            t->progress = (float)c->at / c->n;
            if (t->stop) snprintf(d->err, sizeof(d->err), "Stopped"), ok = false;
        }
    }
    sqlite3_finalize(st), sqlite3_free(q), sqlite3_free(v);
    if (!ok) {
        char keep[sizeof(d->err)];
        strcpy(keep, d->err);
        db_do(d, "ROLLBACK TO import"), db_do(d, "RELEASE import"), strcpy(d->err, keep);
        return -1;
    }
    db_do(d, "RELEASE import");
    return n;
}

// Another shape for a table: a new one is made, filled from the old one, and takes its name; indexes and triggers
// follow
bool db_rebuild(struct db *d, const char *old, const char *create, const char *into, const char *from) {
    char *keep = calloc(1, 1), name[256];
    struct dobj *t = db_obj(d, old);
    if (!t) return false;
    snprintf(name, sizeof(name), "%s", t->name);
    for (int i = 0; i < d->n; i++) {
        struct dobj *o = &d->o[i];
        if (o->kind < O_INDEX || strcasecmp(o->of, name) || !*o->sql) continue;
        char *m;
        asprintf(&m, "%s%s;\n", keep, o->sql), free(keep), keep = m;
    }
    i64 fk = db_num(d, "PRAGMA foreign_keys");
    db_do(d, "PRAGMA foreign_keys = OFF");
    bool ok = db_do(d, "BEGIN") && db_do(d, "PRAGMA legacy_alter_table = ON") && db_script(d, create) &&
        db_do(d, "INSERT INTO \"vectra_new\" (%s) SELECT %s FROM \"%w\"", into, from, name) &&
        db_do(d, "DROP TABLE \"%w\"", name) && db_do(d, "ALTER TABLE \"vectra_new\" RENAME TO \"%w\"", name);
    if (ok && *keep) ok = db_script(d, keep);
    if (ok && db_num(d, "SELECT count(*) FROM pragma_foreign_key_check") > 0)
        snprintf(d->err, sizeof(d->err), "Other tables point to rows that would be missing then."), ok = false;
    char err[sizeof(d->err)];
    strcpy(err, d->err);
    db_do(d, ok ? "COMMIT" : "ROLLBACK");
    db_do(d, "PRAGMA legacy_alter_table = OFF");
    if (fk) db_do(d, "PRAGMA foreign_keys = ON");
    strcpy(d->err, err), free(keep);
    db_look(d);
    return ok;
}

// ---- how SQL is written
// ----------------------------------------------------------------------------------------------------
static bool in_words(const char *list, const char *w, int n) {
    for (const char *p = list; *p;) {
        int k = strcspn(p, " ");
        if (k == n && !strncasecmp(p, w, n)) return true;
        p += k;
        while (*p == ' ') p++;
    }
    return false;
}

char *sql_neat(const char *s) {
    const char *kw = lang_by_id("sql")->kw;
    char *o = NULL;
    size_t len;
    FILE *f = open_memstream(&o, &len);
    struct {
        bool list, sub;
        int ind;
    } st[32] = { 0 };
    int depth = 0, ind = 0;
    bool line = true, space = false, between = false, create = false, where = false;
    char last[24] = "", prev = 0;
    while (*s) {
        if (isspace((u8)*s)) {
            s++;
            continue;
        }
        int n = 1;
        bool word = false, remark = false;
        if (s[0] == '-' && s[1] == '-') n = strcspn(s, "\n"), remark = true;
        else if (s[0] == '/' && s[1] == '*')
            n = strstr(s + 2, "*/") ? strstr(s + 2, "*/") + 2 - s : (int)strlen(s), remark = true;
        else if (*s == '\'' || *s == '"' || *s == '`') {
            for (n = 1; s[n] && (s[n] != *s || s[n + 1] == *s); n++) n += s[n] == *s;
            n += s[n] != 0;
        } else if (*s == '[') n = strcspn(s, "]") + 1;
        else if (isalpha((u8)*s) || *s == '_' || (u8)*s > 127) {
            while (isalnum((u8)s[n]) || s[n] == '_' || s[n] == '$' || (u8)s[n] > 127) n++;
            word = true;
        } else if (isdigit((u8)*s)) {
            while (isalnum((u8)s[n]) || s[n] == '.') n++;
        } else if (strchr("<>=!|", *s) && s[1] && strchr("<>=|", s[1]))
            n = 2 + (s[0] == '-' && s[1] == '>' && s[2] == '>');
        bool key = word && prev != '.' && in_words(kw, s, n);
#define IS(x)  (key && n == (int)strlen(x) && !strncasecmp(s, x, n))
#define WAS(x) (!strcasecmp(last, x))
        bool brk = false;
        int at = ind;
        if (remark) brk = !line && s[0] == '-' ? false : true;
        if (key && !(IS("replace") && !line && strcasecmp(last, "or"))) {
            bool joins =
                IS("join") || IS("left") || IS("right") || IS("full") || IS("inner") || IS("cross") || IS("natural");
            if (IS("select") || IS("from") || IS("where") || IS("group") || IS("having") || IS("order") ||
                IS("limit") || IS("union") || IS("except") || IS("intersect") || IS("values") || IS("set") ||
                IS("returning") || IS("window")) {
                brk = !(IS("from") && (WAS("delete") || WAS("distinct"))) && !(IS("select") && WAS("as") && false) &&
                    !(depth && !st[depth].sub);
                if (IS("set") && (WAS("on") || WAS("delete") || WAS("update"))) brk = false;
                where = IS("where") || IS("having");
            } else if (joins)
                brk = !(WAS("left") || WAS("right") || WAS("full") || WAS("inner") || WAS("outer") || WAS("cross") ||
                          WAS("natural")) &&
                    s[n] != '(',
                where = false;
            else if (IS("between")) between = true;
            else if ((IS("and") || IS("or")) && where && !(depth && !st[depth].sub)) {
                if (IS("and") && between) between = false;
                else brk = true, at = ind + 2;
            } else if (IS("create") || IS("table")) create = true;
        }
        if (*s == ')' && depth && st[depth].list) brk = true, at = st[depth].ind;
        if (brk && !line) putc('\n', f), line = true;
        if (line) fprintf(f, "%*s", at, "");
        else if (space && !strchr(",;).", *s) && prev != '(' && prev != '.' && !(*s == '(' && word)) putc(' ', f);
        for (int i = 0; i < n; i++) putc(key ? toupper((u8)s[i]) : s[i], f);
        line = false;
        prev = s[n - 1];
        space = true;
        if (*s == '(') {
            const char *p = s + 1;
            while (isspace((u8)*p)) p++;
            bool sub = !strncasecmp(p, "select", 6) || !strncasecmp(p, "with", 4), list = create && !depth;
            if (depth < 31) depth++;
            st[depth].ind = ind, st[depth].list = list, st[depth].sub = sub;
            if (list || sub) ind += 4;
            if (list) putc('\n', f), line = true;
        } else if (*s == ')' && depth) ind = st[depth].ind, depth--;
        else if (*s == ',' && depth && st[depth].list) putc('\n', f), line = true;
        else if (*s == ';') putc('\n', f), line = true, depth = ind = 0, create = where = between = false, last[0] = 0;
        else if (remark && (s[0] == '-' || s[n] == '\n')) putc('\n', f), line = true;
        if (word) snprintf(last, sizeof(last), "%.*s", n, s);
        // a word before "(" is a function when it is no keyword: no space between them
        space = !(word && !key && s[n] == '(') && !(key && s[n] == '(' && (IS("replace") || IS("left") || IS("right")));
        s += n;
    }
#undef IS
#undef WAS
    if (!line) putc('\n', f);
    fclose(f);
    return o;
}

// ---- in the terminal
// ---------------------------------------------------------------------------------------------------
enum { M_LIST, M_TABLE, M_BOX, M_LINE, M_QUOTE };  // and the kinds of files from 10 on
static struct {
    int mode, heads, back;  // back: the real output, while something is written to a file; or -1
    bool timer, told, bail, echo, once, pair;
    char sep[16], null[40], into[200];
} S = { .back = -1, .sep = "|", .into = "table" };

static int cells(const char *s) {  // how wide it is on the screen
    int n = 0;
    for (; *s; s++) n += (*s & 0xC0) != 0x80;
    return n;
}

static void rule(const int *w, int nc, const char *l, const char *m, const char *r) {
    fputs(l, stdout);
    for (int k = 0; k < nc; k++) {
        for (int i = 0; i < w[k] + 2; i++) fputs("─", stdout);
        fputs(k + 1 < nc ? m : r, stdout);
    }
}

static void show(struct db *d, sqlite3_stmt *st, int e) {
    int nc = sqlite3_column_count(st);
    if (S.mode >= 10) {
        i64 n = 0;
        if (S.heads || S.mode - 10 > X_TSV) head_out(stdout, st, S.mode - 10, S.into);
        for (; e == SQLITE_ROW; e = sqlite3_step(st)) row_out(stdout, st, S.mode - 10, S.into, n++);
        if (S.mode == 10 + X_JSON) fputs(n ? "\n]\n" : "]\n", stdout);
        if (S.mode == 10 + X_HTML) fputs("</table>\n", stdout);
    } else if (S.mode == M_TABLE || S.mode == M_BOX) {
        struct rows r = { 0 };
        rows_head(&r, st);
        for (; e == SQLITE_ROW && rows_add(&r, st, 16 << 20); e = sqlite3_step(st)) {}
        int *w = calloc(nc + 1, sizeof(int));
        for (int k = 0; k < nc; k++) {
            w[k] = cells(r.name[k]);
            for (int i = 0; i < r.n; i++) {
                struct cell c = rows_at(&r, i, k);
                w[k] = MIN(60, MAX(w[k], cells(c.t == SQLITE_NULL ? S.null : cell_line(&c))));
            }
        }
        bool box = S.mode == M_BOX;
        const char *mid = box ? " │ " : "  ";
        if (box) rule(w, nc, "┌", "┬", "┐\n"), fputs("│ ", stdout);
        for (int k = 0; k < nc; k++)
            printf("%s%s%*s", k ? mid : "", r.name[k], k + 1 < nc || box ? MAX(0, w[k] - cells(r.name[k])) : 0, "");
        if (box) fputs(" │\n", stdout), rule(w, nc, "├", "┼", "┤\n");
        else {
            putchar('\n');
            for (int k = 0; k < nc; k++) {
                if (k) fputs("  ", stdout);
                for (int i = 0; i < w[k]; i++) fputs("─", stdout);
            }
            putchar('\n');
        }
        for (int i = 0; i < r.n; i++, fputs(box ? " │\n" : "\n", stdout))
            for (int k = 0; k < nc; k++) {
                struct cell c = rows_at(&r, i, k);
                const char *s = c.t == SQLITE_NULL ? S.null : cell_line(&c);
                int pad = MAX(0, w[k] - cells(s));
                bool num = c.t == SQLITE_INTEGER || c.t == SQLITE_FLOAT;
                printf("%s%*s%s%*s",
                    k ? mid
                        : box ? "│ "
                              : "",
                    num ? pad : 0, "", s, !num && (k + 1 < nc || box) ? pad : 0, "");
            }
        if (box) rule(w, nc, "└", "┴", "┘\n");
        if (e == SQLITE_ROW) fputs("… (the rest is too much for a table: .mode list shows everything)\n", stdout);
        free(w), rows_free(&r);
        if (e == SQLITE_ROW) return;
    } else
        for (i64 n = 0; e == SQLITE_ROW; e = sqlite3_step(st), n++) {
            if (!n && S.heads && S.mode != M_LINE)
                for (int k = 0; k < nc; k++)
                    printf("%s%s", k ? S.mode == M_QUOTE ? "," : S.sep : "",
                        S.mode == M_QUOTE ? sfmt("'%s'", sqlite3_column_name(st, k)) : sqlite3_column_name(st, k)),
                        k + 1 == nc ? putchar('\n') : 0;
            int wide = 0;
            for (int k = 0; k < nc && S.mode == M_LINE; k++) wide = MAX(wide, cells(sqlite3_column_name(st, k)));
            for (int k = 0; k < nc; k++) {
                if (S.mode == M_QUOTE) {
                    if (k) putchar(',');
                    literal(stdout, st, k);
                    continue;
                }
                int t = sqlite3_column_type(st, k);
                const char *s = t == SQLITE_NULL ? S.null : (const char *)sqlite3_column_text(st, k),
                           *name = sqlite3_column_name(st, k);
                if (S.mode == M_LINE)
                    printf("%s%*s%s = %s\n", n && !k ? "\n" : "", wide - cells(name), "", name, s ? s : "");
                else printf("%s%s", k ? S.sep : "", s ? s : "");
            }
            if (S.mode != M_LINE) putchar('\n');
        }
    if (e != SQLITE_DONE && e != SQLITE_ROW) db_warn(d);
}

static void plan_out(sqlite3_stmt *st, int e) {  // EXPLAIN QUERY PLAN as a tree
    struct step {
        int id, up;
        char *s;
    } *p = NULL;
    int n = 0;
    for (; e == SQLITE_ROW; e = sqlite3_step(st)) {
        if (!(n & 63)) p = realloc(p, (n + 64) * sizeof(*p));
        p[n++] = (struct step){ sqlite3_column_int(st, 0), sqlite3_column_int(st, 1),
            strdup((const char *)sqlite3_column_text(st, 3) ?: "") };
    }
    puts("QUERY PLAN");
    for (int i = 0; i < n; i++) {
        char line[200] = "";
        for (int k = i, at = 0; at < 32; at++) {  // from this step up to the first one
            bool last = true;
            for (int j = k + 1; j < n; j++) last &= p[j].up != p[k].up;
            char was[200];
            strcpy(was, line);
            snprintf(line, sizeof(line), "%s%s", k == i ? last ? "└─ " : "├─ " : last ? "   " : "│  ", was);
            int j = 0;
            while (j < n && p[j].id != p[k].up) j++;
            if (j == n || !p[k].up) break;
            k = j;
        }
        printf("%s%s\n", line, p[i].s);
    }
    while (n) free(p[--n].s);
    free(p);
}

static void out_end(void) {
    fflush(stdout);
    if (S.back >= 0) dup2(S.back, 1), close(S.back), S.back = -1;
    S.once = false;
}

static bool out_to(const char *path) {  // everything goes to a file from now on
    out_end();
    if (!path || !strcmp(path, "stdout")) return true;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return fprintf(stderr, "Error: cannot write %s: %s\n", path, strerror(errno)), false;
    S.back = dup(1), dup2(fd, 1), close(fd);
    return true;
}

static int wrong(struct db *d, const char *all, int line) {
    char at[24] = "";
    if (line) snprintf(at, sizeof(at), " in line %d", line);
    fflush(stdout), fprintf(stderr, "Error%s: %s\n", at, sqlite3_errmsg(d->h));
    int o = sqlite3_error_offset(d->h);
    if (o >= 0 && o <= (int)strlen(all)) {  // the line with the mistake, and an arrow below it
        int a = o, b = o;
        while (a && all[a - 1] != '\n') a--;
        while (all[b] && all[b] != '\n') b++;
        while (o - a > 50) a++;
        while (a < o && (all[a] & 0xC0) == 0x80) a++;
        b = MIN(b, a + 74);
        while (b > a && (all[b] & 0xC0) == 0x80) b--;
        char *l = strndup(all + a, o - a);
        fprintf(stderr, "  %.*s\n  %*s^--- here\n", b - a, all + a, cells(l), ""), free(l);
    }
    return 1;
}

static int say_sql(struct db *d, const char *s, int line) {
    while (*s) {
        sqlite3_stmt *st = NULL;
        const char *from = s;
        int e = sqlite3_prepare_v2(d->h, s, -1, &st, &s);
        if (e) return wrong(d, from, line);
        if (!st) continue;
        if (S.echo) {
            const char *b = from + strspn(from, " \t\r\n"), *e = s;
            while (e > b && isspace((u8)e[-1])) e--;
            printf("%.*s\n", (int)(e - b), b);
        }
        double t = now_s();
        i64 was = sqlite3_total_changes64(d->h);
        e = sqlite3_step(st);
        if (sqlite3_stmt_isexplain(st) == 2 && S.mode < 10) plan_out(st, e);
        else if (sqlite3_column_count(st)) show(d, st, e);
        bool wrote = !sqlite3_stmt_readonly(st);
        e = sqlite3_finalize(st);
        if (e) return wrong(d, "", line);
        if (S.told && wrote)
            printf("changes: %lld   total_changes: %lld\n", (long long)(sqlite3_total_changes64(d->h) - was),
                (long long)sqlite3_total_changes64(d->h));
        if (S.timer) printf("Run Time: real %.3f\n", now_s() - t);
        if (S.once) out_end();
    }
    return 0;
}

static int split(
    char *s, char **a, int most) {  // words; "…" and '…' keep spaces together, \t and the like work inside "…"
    int n = 0;
    while (n < most) {
        s += strspn(s, " \t\r\n");
        if (!*s) break;
        char q = *s == '"' || *s == '\'' ? *s++ : 0, *o = s;
        a[n++] = s;
        for (; *s && (q ? *s != q : !strchr(" \t\r\n", *s)); s++) {
            if (q == '"' && *s == '\\' && s[1]) s++, *o++ = *s == 't' ? '\t' : *s == 'n' ? '\n' : *s;
            else *o++ = *s;
        }
        bool more = *s;
        *o = 0;
        if (more) s++;
    }
    return n;
}

static bool copy_db(struct db *d, const char *path, bool in) {  // the whole contents, also while others work with it
    sqlite3 *o = NULL;
    int e = sqlite3_open_v2(path, &o, in ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL);
    sqlite3_backup *b = e ? NULL
        : in              ? sqlite3_backup_init(d->h, "main", o, "main")
                          : sqlite3_backup_init(o, "main", d->h, "main");
    if (b) {
        while ((e = sqlite3_backup_step(b, 256)) == SQLITE_OK || e == SQLITE_BUSY || e == SQLITE_LOCKED)
            if (e) usleep(20000);
        e = sqlite3_backup_finish(b);
    }
    if (e || !b) fprintf(stderr, "Error: %s: %s\n", path, sqlite3_errmsg(in && b ? d->h : o)), e = 1;
    sqlite3_close(o);
    return !e;
}

static int feed(struct db *d, FILE *in, bool tty);
static bool on(const char *s, bool was) {
    return !s ? !was : !strcasecmp(s, "on") || !strcasecmp(s, "yes") || !strcmp(s, "1");
}

static const struct {
    const char *name, *args, *what;
} DOTS[] = {
    { ".tables", "[PATTERN]", "the tables and views" },
    { ".schema", "[TABLE]", "how they were made" },
    { ".indexes", "[TABLE]", "the indexes" },
    { ".databases", "", "the files that are open" },
    { ".dump", "[TABLE]", "everything as SQL" },
    { ".import", "FILE TABLE", "reads a CSV file into a table" },
    { ".read", "FILE", "runs the statements of a file" },
    { ".mode", "KIND [TABLE]", "table box list line csv tsv json insert markdown html quote" },
    { ".headers", "on|off", "the names of the columns" },
    { ".separator", "TEXT", "between the columns of the mode list" },
    { ".nullvalue", "TEXT", "what is shown for NULL" },
    { ".output", "[FILE]", "writes what follows to a file, without a name to the screen again" },
    { ".once", "FILE", "the same for the next statement only" },
    { ".open", "FILE", "another database" },
    { ".save", "FILE", "copies the database, also while others use it (.backup is the same)" },
    { ".restore", "FILE", "replaces the contents by those of a copy" },
    { ".timer", "on|off", "how long each statement took" },
    { ".changes", "on|off", "how many rows were changed" },
    { ".echo", "on|off", "prints each statement before it runs" },
    { ".bail", "on|off", "stops at the first mistake" },
    { ".print", "TEXT", "prints a text" },
    { ".shell", "COMMAND", "runs a command of the system" },
    { ".help", "", "this list" },
    { ".quit", "", "ends (Ctrl+D as well)" },
};

static bool set_mode(const char *s, const char *table) {
    static const char *const M[] = { "list", "table", "box", "line", "quote" },
                             *const ALSO[][2] = { { "column", "table" }, { "qbox", "box" }, { "tabs", "tsv" },
                                 { "markdown", "md" }, { "insert", "sql" } };
    for (int i = 0; i < LEN(ALSO); i++)
        if (!strcmp(s, ALSO[i][0])) s = ALSO[i][1];
    if (table) snprintf(S.into, sizeof(S.into), "%s", table);
    for (int i = 0; i < LEN(M); i++)
        if (!strcmp(s, M[i])) return S.mode = i, true;
    for (int i = 0; i < X_XLSX; i++)
        if (!strcmp(s, X_EXT[i])) return S.mode = 10 + i, true;
    return false;
}

static int dot(struct db *d, char *s) {  // .tables and the like; -1: the end
    if (S.echo) printf("%.*s\n", (int)strcspn(s, "\n"), s);
    char rest[4000], *a[8] = { 0 };
    const char *w = s + strcspn(s, " \t\r\n");
    snprintf(rest, sizeof(rest), "%s", w + strspn(w, " \t"));
    rest[strcspn(rest, "\r\n")] = 0;
    int n = split(s, a, 7), hit = -1, l = strlen(a[0]);
    if (!strcmp(a[0], ".q") || !strcmp(a[0], ".exit")) a[0] = ".quit";
    if (!strcmp(a[0], ".backup") || !strcmp(a[0], ".clone")) a[0] = ".save";
    if (!strcmp(a[0], ".system")) a[0] = ".shell";
    if (!strcmp(a[0], ".fullschema")) a[0] = ".schema";
    for (int i = 0; i < LEN(DOTS); i++)
        if (!strcmp(a[0], DOTS[i].name)) hit = i, i = LEN(DOTS);
        else if (l > 1 && !strncmp(a[0], DOTS[i].name, l))
            hit = hit == -1 ? i : -2;  // a beginning is enough when it is the only one
#define IS(x) (hit >= 0 && !strcmp(DOTS[hit].name, x))
    if (hit >= 0 && n < 2 && isupper(*DOTS[hit].args))
        return fprintf(stderr, "usage: %s %s\n", DOTS[hit].name, DOTS[hit].args), 1;
    if (IS(".quit")) return -1;
    if (IS(".tables") || IS(".schema") || IS(".indexes")) {
        db_look(d);
        for (int i = 0; i < d->n; i++) {
            struct dobj *o = &d->o[i];
            const char *name = IS(".tables") ? o->name : o->of && *o->of ? o->of : o->name;
            if (o->own || (IS(".tables") ? o->kind > O_VIEW : IS(".indexes") ? o->kind != O_INDEX : !*o->sql)) continue;
            if (a[1] && sqlite3_strlike(a[1], name, 0) && strcasecmp(o->name, a[1])) continue;
            printf(IS(".schema") ? "%s;\n" : "%s\n", IS(".schema") ? o->sql : o->name);
        }
    } else if (IS(".databases")) {
        sqlite3_stmt *st = NULL;
        sqlite3_prepare_v2(d->h, "PRAGMA database_list", -1, &st, NULL);
        while (st && sqlite3_step(st) == SQLITE_ROW) {
            const char *nm = (const char *)sqlite3_column_text(st, 1), *p = (const char *)sqlite3_column_text(st, 2);
            printf("%s: %s %s\n", nm, p && *p ? p : "\"\"", sqlite3_db_readonly(d->h, nm) ? "r/o" : "r/w");
        }
        sqlite3_finalize(st);
    } else if (IS(".dump")) db_look(d), db_dump(d, stdout, a[1]);
    else if (IS(".headers")) S.heads = on(a[1], S.heads);
    else if (IS(".timer")) S.timer = on(a[1], S.timer);
    else if (IS(".changes")) S.told = on(a[1], S.told);
    else if (IS(".echo")) S.echo = on(a[1], S.echo);
    else if (IS(".bail")) S.bail = on(a[1], S.bail);
    else if (IS(".separator")) snprintf(S.sep, sizeof(S.sep), "%s", a[1]);
    else if (IS(".nullvalue")) snprintf(S.null, sizeof(S.null), "%s", a[1]);
    else if (IS(".print")) puts(a[1] && (*rest == '"' || *rest == '\'') ? a[1] : rest);
    else if (IS(".mode")) {
        if (!set_mode(a[1], a[2])) return fprintf(stderr, "Modes: %s\n", DOTS[hit].what), 1;
    } else if (IS(".output")) return !out_to(a[1]);
    else if (IS(".once")) return !(S.once = out_to(a[1]));
    else if (IS(".open")) {
        const char *p = a[n - 1];
        if (!strcmp(a[1], "--new")) unlink(p);
        if (!db_open(d, p)) return fprintf(stderr, "Error: %s\n", d->err), db_open(d, ":memory:"), 1;
        d->direct = true;
    } else if (IS(".save")) return !copy_db(d, a[n - 1], false);
    else if (IS(".restore")) return !copy_db(d, a[n - 1], true);
    else if (IS(".shell")) fflush(stdout), (void)!system(rest);
    else if (IS(".read")) {
        FILE *f = fopen(a[1], "r");
        if (!f) return fprintf(stderr, "Error: cannot read %s\n", a[1]), 1;
        int r = feed(d, f, false);
        return fclose(f), r;
    } else if (IS(".import")) {
        const char *file = NULL, *table = NULL;
        bool csv = false;
        for (int i = 1; i < n; i++) {
            if (!strcmp(a[i], "--csv") || !strcmp(a[i], "-csv")) csv = true;
            else if (!file) file = a[i];
            else table = a[i];
        }
        struct csv c;
        db_look(d), (void)csv;
        if (!table) return fprintf(stderr, "usage: .import FILE TABLE\n"), 1;
        if (!csv_start(&c, file)) return fprintf(stderr, "Error: cannot read %s\n", file), 1;
        bool was = d->direct;
        d->direct = true;
        i64 k = csv_import(d, &c, table, !db_obj(d, table), NULL);
        d->direct = was;
        csv_end(&c);
        if (k < 0) return fprintf(stderr, "Error: %s\n", d->err), 1;
        if (isatty(1)) printf("%lld rows\n", (long long)k);
    } else {
        if (hit < 0)
            return fprintf(stderr,
                       hit == -2 ? "\"%s\" is the beginning of more than one command\n"
                                 : "No such command: %s   (.help lists them)\n",
                       a[0]),
                   1;
        for (int i = 0; i < LEN(DOTS); i++)
            printf("%-24s%s\n", sfmt("%s %s", DOTS[i].name, DOTS[i].args), DOTS[i].what);
    }
#undef IS
    return 0;
}

// A line that can be changed with the arrow keys, and the ones before it with Up and Down
static char *old_[100];
static int nold;

static bool line_in(const char *ask, char **out) {
    struct termios was, raw;
    if (tcgetattr(0, &was)) return false;
    raw = was;
    raw.c_lflag &= ~(ICANON | ECHO | ISIG);
    raw.c_iflag &= ~(ICRNL | INLCR);
    raw.c_cc[VMIN] = 1, raw.c_cc[VTIME] = 0;
    static char b[8192];
    int n = 0, at = 0, pick = nold, wide = cells(ask);
    bool go = true, ok = true;
    char part[64];
    *b = 0;
    fflush(stdout), tcsetattr(0, TCSADRAIN, &raw);
    while (go) {
        struct winsize ws = { 0 };
        ioctl(1, TIOCGWINSZ, &ws);
        int room = MAX(10, (ws.ws_col ? ws.ws_col : 80) - wide - 1), a = 0;
        int col = 0, e = 0;
        for (int k = 0; k < at; k++) col += (b[k] & 0xC0) != 0x80;
        for (; col >= room; col--) do
                a++;
            while ((b[a] & 0xC0) == 0x80);  // long lines move to the left
        e = a;
        for (int k = 0; b[e] && k < room; k++) do
                e++;
            while ((b[e] & 0xC0) == 0x80);
        printf("\r%s%.*s\33[K\r\33[%dC", ask, e - a, b + a, wide + col), fflush(stdout);
        int k = read(0, part, sizeof(part));
        if (k <= 0) {
            ok = n > 0;
            break;
        }
        for (int i = 0; i < k && go;) {
            u8 ch = part[i++];
#define LEFT(x) \
    do x--;     \
    while (x > 0 && (b[x] & 0xC0) == 0x80)
#define RIGHT(x) \
    do x++;      \
    while ((b[x] & 0xC0) == 0x80)
#define CUT(from, to) memmove(b + (from), b + (to), n - (to) + 1), n -= (to) - (from), at = (from)
            int key = 0;
            if (ch == 27 && i + 1 < k && (part[i] == '[' || part[i] == 'O')) {
                i++;
                int num = 0;
                while (i < k && (isdigit((u8)part[i]) || part[i] == ';'))
                    num = part[i] == ';' ? num : num * 10 + part[i] - '0', i++;
                key = i < k ? part[i++] : 0;
                if (key == '~') key = num == 1 || num == 7 ? 'H' : num == 4 || num == 8 ? 'F' : num == 3 ? 'X' : 0;
            } else if (ch == 27) continue;
            if (key == 'D' || ch == 2) {
                if (at) LEFT(at);
            } else if (key == 'C' || ch == 6) {
                if (at < n) RIGHT(at);
            } else if (key == 'H' || ch == 1) at = 0;
            else if (key == 'F' || ch == 5) at = n;
            else if ((key == 'A' || ch == 16 || key == 'B' || ch == 14) && nold) {
                pick = CLAMP(pick + (key == 'A' || ch == 16 ? -1 : 1), 0, nold);
                snprintf(b, sizeof(b), "%s", pick < nold ? old_[pick] : ""), n = at = strlen(b);
            } else if (key == 'X' || (ch == 4 && n)) {
                if (at < n) {
                    int to = at;
                    RIGHT(to);
                    CUT(at, to);
                }
            } else if (key) continue;
            else if (ch == 4) ok = go = false;
            else if (ch == 3) *b = 0, n = at = 0, fputs("^C\n", stdout);
            else if (ch == '\r' || ch == '\n') go = false;
            else if (ch == 127 || ch == 8) {
                if (at) {
                    int to = at;
                    LEFT(at);
                    CUT(at, to);
                }
            } else if (ch == 21) CUT(0, at);
            else if (ch == 11) b[n = at] = 0;
            else if (ch == 23) {
                int to = at;
                while (at && b[at - 1] == ' ') at--;
                while (at && b[at - 1] != ' ') at--;
                CUT(at, to);
            } else if (ch == 12) fputs("\33[H\33[2J", stdout);
            else if ((ch >= 32 || ch == '\t') && n + 1 < (int)sizeof(b))
                memmove(b + at + 1, b + at, n - at + 1), b[at++] = ch == '\t' ? ' ' : ch, n++;
#undef LEFT
#undef RIGHT
#undef CUT
        }
    }
    tcsetattr(0, TCSADRAIN, &was);
    putchar('\n');
    if (!ok) return false;
    if (n && (!nold || strcmp(old_[nold - 1], b))) {
        if (nold == LEN(old_)) free(old_[0]), memmove(old_, old_ + 1, sizeof(old_) - sizeof(*old_)), nold--;
        old_[nold++] = strdup(b);
    }
    asprintf(out, "%s\n", b);
    return true;
}

static int feed(struct db *d, FILE *in, bool tty) {
    char *all = strdup(""), *l = NULL;
    size_t cap = 0;
    int r = 0, line = 0, from = 1;
    for (;;) {
        if (tty) {
            free(l), l = NULL;
            if (!line_in(*all ? " ...> " : "sql> ", &l)) break;
        } else if (getline(&l, &cap, in) < 0) break;
        line++;
        if (!*all && *l == '.') {
            int k = dot(d, l);
            if (k < 0) {
                r = -1 - r;
                break;
            }
            r |= k;
            if (r && S.bail) break;
            continue;
        }
        if (!*all && !l[strspn(l, " \t\r\n")]) continue;
        if (!*all) from = line;
        char *m;
        asprintf(&m, "%s%s", all, l), free(all), all = m;
        if (!strchr(l, ';') || !sqlite3_complete(all)) continue;
        r |= say_sql(d, all, tty ? 0 : from), *all = 0;
        if (tty) d->err[0] = 0;
        else if (r && S.bail) break;
    }
    if (*all && all[strspn(all, " \t\r\n")] && !(r && S.bail)) r |= say_sql(d, all, tty ? 0 : from);
    free(all), free(l);
    return r;
}

int db_shell(int c, char **v) {
    struct db d = { .direct = true };
    int i = 1, r = 0;
    const char *cmd[8];
    int nc = 0;
    bool fixed = false;
    S.mode = isatty(1) ? M_BOX : M_LIST;
    for (; i < c && v[i][0] == '-' && v[i][1]; i++) {
        const char *o = v[i] + 1 + (v[i][1] == '-'), *val = i + 1 < c ? v[i + 1] : NULL;
        if (set_mode(o, NULL)) continue;
        if (!strcmp(o, "header")) S.heads = 1;
        else if (!strcmp(o, "noheader")) S.heads = 0;
        else if (!strcmp(o, "bail")) S.bail = true;
        else if (!strcmp(o, "echo")) S.echo = true;
        else if (!strcmp(o, "readonly")) fixed = true;
        else if (!strcmp(o, "batch") || !strcmp(o, "interactive")) {
        } else if (!strcmp(o, "separator") && val)
            snprintf(S.sep, sizeof(S.sep), "%s", !strcmp(val, "\\t") ? "\t" : val), i++;
        else if (!strcmp(o, "nullvalue") && val) snprintf(S.null, sizeof(S.null), "%s", val), i++;
        else if (!strcmp(o, "cmd") && val && nc < LEN(cmd)) cmd[nc++] = val, i++;
        else if (!strcmp(o, "version")) return puts(sqlite3_libversion()), 0;
        else
            return fprintf(strcmp(o, "help") ? stderr : stdout,
                       "usage: sqlite3 [-box|-table|-list|-line|-csv|-tsv|-json|-insert|-markdown|-html|-quote] [-header] [-separator X]\n               [-nullvalue X] [-readonly] [-bail] [-echo] [-cmd COMMAND] [FILE [SQL ...]]\nWithout SQL it reads statements from the input; .help tells what else it can do.\n"),
                   strcmp(o, "help") ? 2 : 0;
    }
    const char *path = i < c ? v[i] : ":memory:";
    if (!db_open(&d, path)) return fprintf(stderr, "Error: %s: %s\n", path, d.err), 1;
    if (fixed) db_do(&d, "PRAGMA query_only = ON");
    for (int k = 0; k < nc && r >= 0; k++) r |= *cmd[k] == '.' ? dot(&d, strdupa(cmd[k])) : say_sql(&d, cmd[k], 0);
    if (++i < c) {
        for (; i < c && !r; i++) r = *v[i] == '.' ? dot(&d, strdupa(v[i])) : say_sql(&d, v[i], 0);
        r = MAX(r, 0);
    } else {
        bool tty = isatty(0) && isatty(1);
        if (tty) printf("SQLite %s. The statements end with a semicolon; .help tells more.\n", sqlite3_libversion());
        r = feed(&d, stdin, tty);
        if (r < 0) r = -1 - r;
        if (tty) r = 0;
    }
    out_end();
    for (int k = 0; k < nold; k++) free(old_[k]);
    nold = 0;
    db_close(&d);
    return r > 0;
}

// ---- an example
// -----------------------------------------------------------------------------------------------------------
void db_sample(struct db *d) {
    static const char SQL[] =
        "CREATE TABLE authors (\n  id INTEGER PRIMARY KEY,\n  name TEXT NOT NULL,\n  country TEXT,\n  born INTEGER\n);\n"
        "CREATE TABLE books (\n  id INTEGER PRIMARY KEY,\n  title TEXT NOT NULL,\n  author_id INTEGER NOT NULL REFERENCES authors(id),\n  genre TEXT,\n  year INTEGER,\n  price REAL NOT NULL CHECK (price > 0),\n  stock INTEGER NOT NULL DEFAULT 0\n);\n"
        "CREATE TABLE customers (\n  id INTEGER PRIMARY KEY,\n  name TEXT NOT NULL,\n  city TEXT,\n  email TEXT UNIQUE,\n  since DATE\n);\n"
        "CREATE TABLE orders (\n  id INTEGER PRIMARY KEY,\n  customer_id INTEGER NOT NULL REFERENCES customers(id) ON DELETE CASCADE,\n  day DATE NOT NULL,\n  paid BOOLEAN NOT NULL DEFAULT 0\n);\n"
        "CREATE TABLE order_items (\n  order_id INTEGER NOT NULL REFERENCES orders(id) ON DELETE CASCADE,\n  book_id INTEGER NOT NULL REFERENCES books(id),\n  count INTEGER NOT NULL DEFAULT 1,\n  price REAL NOT NULL,\n  PRIMARY KEY (order_id, book_id)\n) WITHOUT ROWID;\n"
        "CREATE INDEX orders_by_day ON orders (day);\nCREATE INDEX books_by_author ON books (author_id);\n"
        "CREATE VIEW sales AS\n  SELECT o.id AS order_id, o.day, c.name AS customer, sum(i.count) AS books, round(sum(i.count * i.price), 2) AS total\n  FROM orders o JOIN customers c ON c.id = o.customer_id JOIN order_items i ON i.order_id = o.id\n  GROUP BY o.id;\n"
        "INSERT INTO authors VALUES (1,'Jane Austen','England',1775),(2,'Charles Dickens','England',1812),(3,'Rabindranath Tagore','India',1861),(4,'Premchand','India',1880),(5,'Jules Verne','France',1828),(6,'Mary Shelley','England',1797),"
        "(7,'Leo Tolstoy','Russia',1828),(8,'Mark Twain','United States',1835),(9,'Fyodor Dostoevsky','Russia',1821),(10,'Victor Hugo','France',1802),(11,'Louisa May Alcott','United States',1832),(12,'Arthur Conan Doyle','Scotland',1859),(13,'Homer','Greece',NULL);\n"
        "INSERT INTO books (title, author_id, genre, year, price, stock) VALUES ('Sense and Sensibility',1,'Novel',1811,8.5,12),('Pride and Prejudice',1,'Novel',1813,9.9,31),('Oliver Twist',2,'Novel',1838,8.9,9),('A Christmas Carol',2,'Story',1843,6.5,40),('David Copperfield',2,'Novel',1850,12.9,7),"
        "('Great Expectations',2,'Novel',1861,11.5,14),('Gitanjali',3,'Poems',1910,7.2,18),('Gora',3,'Novel',1910,10.9,5),('The Home and the World',3,'Novel',1916,9.4,8),('Nirmala',4,'Novel',1927,6.9,11),('Gaban',4,'Novel',1931,7.4,6),('Godaan',4,'Novel',1936,8.8,22),"
        "('Journey to the Centre of the Earth',5,'Adventure',1864,8.2,16),('Twenty Thousand Leagues Under the Seas',5,'Adventure',1870,10.4,13),('Around the World in Eighty Days',5,'Adventure',1872,7.9,27),('Frankenstein',6,'Horror',1818,8.6,19),('The Last Man',6,'Science fiction',1826,9.1,2),"
        "('War and Peace',7,'Novel',1869,18.9,8),('Anna Karenina',7,'Novel',1878,14.5,10),('The Adventures of Tom Sawyer',8,'Adventure',1876,7.6,21),('Adventures of Huckleberry Finn',8,'Adventure',1884,8.1,15),('Crime and Punishment',9,'Novel',1866,12.4,17),('The Idiot',9,'Novel',1869,13.2,4),"
        "('The Brothers Karamazov',9,'Novel',1880,15.9,9),('The Hunchback of Notre-Dame',10,'Novel',1831,11.8,6),('Les Misérables',10,'Novel',1862,17.5,12),('Little Women',11,'Novel',1868,9.2,20),('A Study in Scarlet',12,'Crime',1887,6.8,14),('The Adventures of Sherlock Holmes',12,'Crime',1892,9.8,33),"
        "('The Hound of the Baskervilles',12,'Crime',1902,8.4,25);\n"
        "WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n WHERE i < 39),\n"
        " f(k, v) AS (VALUES (0,'Asha'),(1,'Daniel'),(2,'Meera'),(3,'Lucas'),(4,'Priya'),(5,'Emma'),(6,'Arjun'),(7,'Sofia'),(8,'Kabir'),(9,'Hannah')),\n"
        " l(k, v) AS (VALUES (0,'Rao'),(1,'Berg'),(2,'Sharma'),(3,'Martin'),(4,'Iyer'),(5,'Novak'),(6,'Das'),(7,'Silva')),\n"
        " c(k, v) AS (VALUES (0,'Pune'),(1,'Berlin'),(2,'Delhi'),(3,'Lisbon'),(4,'Chennai'),(5,'Prague'),(6,'Kolkata'))\n"
        "INSERT INTO customers SELECT i + 1, f.v || ' ' || l.v, CASE WHEN i % 13 = 5 THEN NULL ELSE c.v END, lower(f.v) || (i + 1) || '@example.org', date('2023-02-01', '+' || (i * 23 % 700) || ' days')\n"
        " FROM n JOIN f ON f.k = i % 10 JOIN l ON l.k = (i * 3 + i / 10) % 8 JOIN c ON c.k = i * 5 % 7;\n"
        "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 300)\nINSERT INTO orders SELECT i, 1 + (i * i + 3 * i) % 37, date('2026-01-02', '+' || (i * 355 / 300) || ' days'), i % 9 <> 0 FROM n;\n"
        "WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n WHERE i < 899)\nINSERT OR IGNORE INTO order_items SELECT 1 + i / 3, b.id, 1 + i * 7 % 3 / 2, b.price FROM n JOIN books b ON b.id = 1 + (i * 17 + i * i) % 30 WHERE i % 3 < 1 + (i / 3) % 3;\n";
    db_do(d, "BEGIN");
    if (!db_script(d, SQL)) fprintf(stderr, "sample: %s\n", d->err);
    db_do(d, "COMMIT");
    db_look(d);
}
