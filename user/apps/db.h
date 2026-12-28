// SPDX-License-Identifier: GPL-3.0-or-later
// Databases: files, tables, statements, and what comes in and goes out. SQLite does the work; dbstudio.c is the window.
#pragma once
#include "apps.h"
#include "sqlite3.h"

// One value; texts and blobs longer than 400 bytes are cut in lists, `whole` is their real length
struct cell {
    int t, n, whole;  // SQLITE_INTEGER, _FLOAT, _TEXT, _BLOB, _NULL
    i64 i;
    double r;
    const char *s;
};

// Rows in memory, packed: what a query gave, or a part of a table
struct rows {
    int ncol, n, cap;
    char **name, **decl;
    char *mem;
    size_t len, size;
    u32 *at;
    bool cut;  // it became too large, the rest is missing
};
void rows_head(struct rows *r, sqlite3_stmt *st);
bool rows_add(struct rows *r, sqlite3_stmt *st, size_t most);  // false: full
struct cell rows_at(const struct rows *r, int row, int col);
void rows_free(struct rows *r);
const char *cell_line(const struct cell *c);  // for one line of a list; rotating static buffers
bool cell_same(const struct cell *a, const struct cell *b);

struct dcol {
    char *name, *type, *dflt, *to, *to_col;  // to: the table that it points to
    int pk;                                  // its place in the primary key, from 1
    bool need, uniq, made;                   // NOT NULL, UNIQUE, computed from others
};
enum { O_TABLE, O_VIEW, O_INDEX, O_TRIGGER };
struct dobj {
    int kind, nc;
    char *name, *sql, *of;
    struct dcol *c;
    bool norow, own, open;  // WITHOUT ROWID; belongs to SQLite; shown with its columns
    i64 count;              // of rows + 1, when somebody has counted them; -1: too many
};
struct db {
    sqlite3 *h;
    char path[PATH_MAX], err[700];
    struct dobj *o;
    int n, off;          // off: where in the text the mistake is, or -1
    bool fixed;          // may only be read
    bool direct;         // every change is saved at once
    int steps;           // changes that can be taken back one by one
    bool merged;         // there were more before them
    bool changes;        // as it was when db_open_changes() asked last
    volatile bool busy;  // a thread works with it, and nobody else may ask SQLite anything
};

bool db_open(struct db *d, const char *path);  // makes a new file when there is none
void db_close(struct db *d);
void db_look(struct db *d);  // reads what the file contains
struct dobj *db_obj(struct db *d, const char *name);
int db_col(const struct dobj *o, const char *name);
bool db_do(struct db *d, const char *fmt, ...);  // %Q text, %w inside of "…"; false: d->err
i64 db_num(struct db *d, const char *fmt, ...);
char *db_str(struct db *d, const char *fmt, ...);  // malloc'ed, NULL without a row
bool db_begin(struct db *d);                       // before a change: nothing is saved until COMMIT
bool db_step(struct db *d);                        // the same, and this change can be taken back alone
bool db_undo(struct db *d);                        // takes back the last one; false: there is none
bool db_open_changes(struct db *d);                // there is something to save
bool db_end(struct db *d, bool keep);              // saves or forgets them all
const char *db_key(const struct dobj *o);          // the name of the row number: rowid, _rowid_ or oid
bool db_warn(struct db *d);                        // keeps the message of the last error; false
bool db_control(const char *sql);                  // BEGIN, VACUUM, PRAGMA …: nothing is begun before them

// statements one after the other, in a thread
struct result {
    struct rows r;
    char *sql, *err;
    int off, changes;  // off: where the statement, or its mistake, is in the text
    double ms;
    bool rows;
};
struct dbrun {
    struct db *d;
    char *sql;
    bool plan;
    volatile bool stop, risky;  // risky: stopping it now would forget earlier changes too
    struct result res[24];
    int n;
};
void dbrun_all(struct dbrun *r);
void dbrun_free(struct dbrun *r);

enum { X_CSV, X_TSV, X_JSON, X_SQL, X_MD, X_HTML, X_XLSX, NX };
extern const char *const X_EXT[NX];
i64 db_export(
    struct db *d, const char *sql, const char *path, int kind, const char *table);  // number of rows, -1: d->err
i64 db_dump(struct db *d, FILE *f, const char *only);  // as SQL text; only: one table, or NULL
bool db_script(struct db *d, const char *sql);         // many statements, nothing is shown

struct csv {
    char *b;
    size_t n, at;
    char sep;
    bool head;
    char **name, **type;
    int nc;
    char **f;  // fields of the present line
    int nf, cf;
    char *line;
    size_t cline;
    i64 rows;
};
bool csv_start(struct csv *c, const char *path);  // finds out separator, heading, kinds of values
bool csv_next(struct csv *c);
void csv_head(struct csv *c, bool on);  // the first line contains names, or it does not
void csv_end(struct csv *c);
i64 csv_import(struct db *d, struct csv *c, const char *table, bool fresh, struct task *t);

char *sql_neat(const char *s);        // keywords in capitals, one line for each part; malloc'ed
const char *sql_name(const char *s);  // with quotes when it needs them; rotating static buffers
int db_shell(int c, char **v);        // for the terminal: sqlite3 FILE [SQL]
void db_sample(struct db *d);         // the bookshop
bool db_rebuild(struct db *d, const char *old, const char *create, const char *into, const char *from);
