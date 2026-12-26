// SPDX-License-Identifier: GPL-3.0-or-later
// A sparse array of pointers: nodes with 64 slots each, only as deep as the largest index needs. Holds the pages of a
// file and the metadata blocks of VecFS. tests/radix_host.c compares it with a plain table.
#include "fs.h"

static bool fits(struct radix *r, u64 idx) { return r->height && (r->height >= 11 || idx >> (6 * r->height) == 0); }

void *radix_get(struct radix *r, u64 idx) {
    if (!fits(r, idx)) return NULL;
    struct rnode *n = r->root;
    for (int h = r->height - 1; h > 0 && n; h--) n = n->slot[(idx >> (6 * h)) & 63];
    return n ? n->slot[idx & 63] : NULL;
}

// How many nodes are missing on the way to idx.
static int radix_missing(struct radix *r, u64 idx) {
    int h = r->height;
    while (!h || (h < 11 && idx >> (6 * h))) h++;
    if (h != r->height) return h - r->height + h - 1;
    struct rnode *n = r->root;
    for (h--; h > 0 && n; h--) n = n->slot[(idx >> (6 * h)) & 63];
    return n ? 0 : h + 1;
}

static struct rnode *radix_take(struct rnode **spare) {
    struct rnode *n = *spare;
    *spare = n->slot[0];
    n->slot[0] = NULL;
    return n;
}

int radix_set(struct radix *r, u64 idx, void *v) {
    if (!v) {
        struct rnode *path[12] = { 0 }, *n = r->root;
        if (!fits(r, idx)) return 0;
        for (int h = r->height - 1; h >= 0; h--) {
            path[h] = n;
            if (h) {
                n = n->slot[(idx >> (6 * h)) & 63];
                if (!n) return 0;
            }
        }
        if (!path[0]->slot[idx & 63]) return 0;
        r->count--;
        for (int h = 0; h < r->height; h++) {
            path[h]->slot[(idx >> (6 * h)) & 63] = NULL;
            if (--path[h]->count) break;
            kfree(path[h]);
            if (h == r->height - 1) {
                r->root = NULL;
                r->height = 0;
                break;
            }
        }
        return 0;
    }
    // All nodes are made before the tree is touched: an allocation may reclaim memory and so take pages and nodes out
    // of this very tree.
    struct rnode *spare = NULL;
    for (int have = 0; have < radix_missing(r, idx); have++) {
        struct rnode *n = kzalloc(sizeof(*n));
        if (!n) {
            while (spare) kfree(radix_take(&spare));
            return -ENOMEM;
        }
        n->slot[0] = spare;
        spare = n;
    }
    while (!fits(r, idx)) {
        struct rnode *n = radix_take(&spare);
        if (r->root) {
            n->slot[0] = r->root;
            n->count = 1;
        }
        r->root = n;
        r->height++;
    }
    struct rnode *n = r->root;
    for (int h = r->height - 1; h > 0; h--) {
        struct rnode **s = (struct rnode **)&n->slot[(idx >> (6 * h)) & 63];
        if (!*s) {
            *s = radix_take(&spare);
            n->count++;
        }
        n = *s;
    }
    while (spare) kfree(radix_take(&spare));
    if (!n->slot[idx & 63]) {
        n->count++;
        r->count++;
    }
    n->slot[idx & 63] = v;
    return 0;
}

// The first entry at or after *idx below this node. If there is none, *idx ends up as the first index behind the node.
static void *next_in(struct rnode *n, int h, u64 *idx) {
    do {
        void *s = n->slot[(*idx >> (6 * h)) & 63];
        if (s && h) s = next_in(s, h - 1, idx);  // finding nothing, it has moved on to the next slot already
        else if (!s) *idx = ((*idx >> (6 * h)) + 1) << (6 * h);
        if (s) return s;
    } while ((*idx >> (6 * h)) & 63);
    return NULL;
}

void *radix_next(struct radix *r, u64 *idx) {
    if (!r->root || !fits(r, *idx)) return NULL;
    return next_in(r->root, r->height - 1, idx);
}
