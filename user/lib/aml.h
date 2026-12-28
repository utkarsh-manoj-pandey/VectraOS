// SPDX-License-Identifier: GPL-3.0-or-later
// An interpreter for the ACPI machine language, in which firmware describes how batteries, lids and touchpads are
// reached. It never touches hardware itself: everything goes through the functions of struct aml_host.
#pragma once
#include "vx.h"
#include <stdbool.h>

// the numbers are those that ObjectType() returns
enum {
    AML_NONE,
    AML_INT,
    AML_STR,
    AML_BUF,
    AML_PKG,
    AML_FIELD,
    AML_DEVICE,
    AML_EVENT,
    AML_METHOD,
    AML_MUTEX,
    AML_REGION,
    AML_POWER,
    AML_CPU,
    AML_THERMAL,
    AML_BUFFIELD,
    AML_DDB,
    AML_DEBUG,
    AML_REF,   // to a name, a variable or a part of a buffer or package
    AML_PATH,  // a name inside a package that is looked up when it is used
    AML_CELL,  // a variable of a method
};

enum { AML_MEMORY, AML_PORTS, AML_PCI, AML_EC, AML_SMBUS, AML_CMOS };
struct aml_node;

struct aml_obj {
    int refs;
    u8 type;
    union {
        u64 i;
        // string (with a zero behind it) or buffer
        struct {
            u32 len;
            u8 *p;
        } b;
        struct {
            u32 n;
            struct aml_obj **e;
        } pkg;
        struct {
            const u8 *code, *end;
            struct aml_obj *(*native)(struct aml_obj **arg);
            u8 args;
        } m;
        struct {
            const u8 *late;  // where its address and size are written, until they could be worked out
            struct aml_node *scope;
            u64 base, len;
            u32 pci;
            u8 space;
            bool placed;
        } r;
        struct {
            struct aml_obj *region, *index, *data, *bank;
            u64 value;
            u32 bit, bits;
            u8 flags;
        } f;
        struct {
            struct aml_obj *o;
            struct aml_node *n;
            u32 idx;
            u8 kind;
        } ref;
        struct aml_obj *v;
    };
};

struct aml_node {
    char name[4];
    u32 owner;
    struct aml_node *parent, *child, *next, *alias;
    struct aml_obj *o;
};

struct aml_host {
    // PCI addresses are bus << 20 | device << 15 | function << 12 | register
    u64 (*read)(int space, u64 addr, int bytes);
    void (*write)(int space, u64 addr, int bytes, u64 v);
    void (*notify)(struct aml_node *n, u64 what);
    void (*sleep)(u64 us);
    u64 (*now)(void);  // microseconds
    void (*log)(const char *text);
    void (*lock)(bool on);  // around fields that the firmware uses behind our back as well; may be NULL
};

extern struct aml_node aml_root;
extern const struct aml_host *aml_hw;
void aml_init(const struct aml_host *h, int revision);  // revision of the DSDT: below 2 numbers have 32 bits
int aml_load(const u8 *table, u32 len);                 // with its header; 0, or -1 when something was wrong in it
void aml_free(void);
struct aml_node *aml_find(struct aml_node *scope, const char *path);  // from scope upwards like the firmware does
struct aml_node *aml_child(struct aml_node *n, const char *name);     // directly below n
struct aml_node *aml_next(struct aml_node *n, struct aml_node *top);  // all below top, parents first; NULL at the end
char *aml_path(struct aml_node *n, char *out, int size);
// Runs a method or reads a value directly below n. NULL when there is none or it failed; give the result back.
struct aml_obj *aml_eval(struct aml_node *n, const char *name, int argc, struct aml_obj **argv);
bool aml_int(struct aml_node *n, const char *name, u64 *out);
u32 aml_pci(struct aml_node *n);  // the PCI function it is or belongs to, as an address of its register 0
struct aml_obj *aml_number(u64 v);
struct aml_obj *aml_bytes(const void *p, u32 n);
struct aml_obj *aml_nothing(void);  // an empty package
struct aml_obj *aml_get(struct aml_obj *o);
void aml_put(struct aml_obj *o);
struct aml_obj *aml_at(struct aml_obj *pkg, u32 i);        // element with names looked up; give it back
struct aml_node *aml_node_of(struct aml_obj *pkg, u32 i);  // the device or power resource an element names
extern int aml_errors;                                     // how many calls failed
extern u32 aml_steps;
