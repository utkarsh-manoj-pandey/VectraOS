// SPDX-License-Identifier: GPL-3.0-or-later
// The page cache: a tree of pages per inode, an LRU for reclaim, and a background flusher for dirty data.
#include "syscall.h"

static struct list lru = LIST_INIT(lru);  // reclaimable pages, most recent first
static struct list dirty_inodes = LIST_INIT(dirty_inodes);
static struct waitq page_wq = { LIST_INIT(page_wq.head) }, flush_wq = { LIST_INIT(flush_wq.head) };
static bool flush_now;

// ---- pages --------------------------------------------------------------------------------------
static void page_wait_unlocked(struct page *p) { wait_event(page_wq, !(p->flags & PG_LOCKED)); }

struct page *pagecache_peek(struct inode *i, u64 idx) { return radix_get(&i->pages, idx); }

static void drop_page(struct inode *i, u64 idx, struct page *p) {
    radix_set(&i->pages, idx, NULL);
    page_clean(p);
    if (p->flags & PG_LRU) {
        list_del(&p->lru);
        p->flags &= ~PG_LRU;
        cached_page_count--;
    }
    p->mapping = NULL;
    page_put(p);
}

struct page *pagecache_get(struct inode *i, u64 idx, bool create) {
    struct page *p;

again:
    p = radix_get(&i->pages, idx);
    if (!p) {
        if (!create && (i->flags & INO_ANON)) return NULL;
        p = alloc_page(GFP_ZERO | GFP_USER);
        if (!p) return ERR_PTR(-ENOMEM);
        if (radix_set(&i->pages, idx, p)) {
            page_put(p);
            return ERR_PTR(-ENOMEM);
        }
        p->mapping = i;
        p->index = idx;
        if (i->flags & INO_ANON) p->flags |= PG_UPTODATE;
        else {
            p->flags |= PG_LRU;
            list_add(&lru, &p->lru);
            cached_page_count++;
        }
    }
    page_get(p);
    p->flags |= PG_REFERENCED;
    if (p->flags & PG_UPTODATE) return p;
    if (p->flags & PG_LOCKED) {
        page_wait_unlocked(p);
        if (p->flags & PG_UPTODATE) return p;
        page_put(p);
        goto again;
    }
    p->flags |= PG_LOCKED;
    int e = i->ops && i->ops->readpage ? i->ops->readpage(i, idx, p) : 0;
    p->flags &= ~PG_LOCKED;
    if (!e) p->flags |= PG_UPTODATE;
    wake_all(&page_wq);
    if (e) {
        page_put(p);
        return ERR_PTR(e);
    }
    return p;
}

// Read-ahead support: adds a page with known contents unless one is already cached.
struct page *pagecache_fill(struct inode *i, u64 idx, const void *data) {
    if (radix_get(&i->pages, idx)) return NULL;
    struct page *p = alloc_page(GFP_USER | GFP_ATOMIC);
    if (!p) return NULL;
    if (radix_set(&i->pages, idx, p)) {
        page_put(p);
        return NULL;
    }
    memcpy(page_virt(p), data, PAGE_SIZE);
    p->mapping = i;
    p->index = idx;
    p->flags |= PG_UPTODATE | PG_LRU;
    list_add(&lru, &p->lru);
    cached_page_count++;
    return p;
}

void pagecache_truncate(struct inode *i, u64 from) {
    u64 idx = from;
    struct page *p;
    while ((p = radix_next(&i->pages, &idx))) {
        if (p->flags & PG_LOCKED) {
            page_wait_unlocked(p);
            continue;
        }
        drop_page(i, idx, p);
        idx++;
        if (i->refs) breathe();  // an inode without references may not be met by anybody
    }
}

void pagecache_forget(struct inode *i, u64 from, u64 to) {
    struct page *p;
    if (i->flags & INO_ANON) return;
    for (u64 idx = from; idx < to && (p = radix_next(&i->pages, &idx)) && idx < to; idx++)
        if (p->refs == 1 && !(p->flags & (PG_DIRTY | PG_LOCKED))) drop_page(i, idx, p);
}

long pagecache_reclaim(long want) {
    long freed = 0, scan = cached_page_count * 2;
    bool saw_dirty = false;
    struct list *at = lru.prev;
    while (freed < want && scan-- > 0 && at != &lru) {
        struct page *p = list_entry(at, struct page, lru);
        at = at->prev;
        if (p->flags & PG_DIRTY) {
            saw_dirty = true;
            continue;
        }
        if (p->refs != 1 || (p->flags & PG_LOCKED)) continue;
        if (p->flags & PG_REFERENCED) {
            p->flags &= ~PG_REFERENCED;
            list_del(&p->lru);
            list_add(&lru, &p->lru);
            continue;
        }
        drop_page(p->mapping, p->index, p);
        freed++;
    }
    if (saw_dirty && freed < want) flusher_kick();
    return freed;
}

// ---- writeback ----------------------------------------------------------------------------------
void inode_mark_dirty(struct inode *i) {
    if ((i->flags & (INO_DIRTY | INO_ANON)) || !i->ops || !i->ops->writeback) return;
    i->flags |= INO_DIRTY;
    list_add_tail(&dirty_inodes, &iget(i)->dirty_link);
}

void flusher_kick(void) {
    flush_now = true;
    wake_all(&flush_wq);
}

// Only clean pages can make room for others, so what waits to be written must never fill the memory. Early on the
// flusher is woken; when it does not keep up, whoever writes does the work for the own file, which also slows that
// program down.
void writeback_balance(struct inode *i) {
    u64 cache = MIN(free_page_count + cached_page_count, 2 * GB / PAGE_SIZE);
    if (dirty_page_count <= cache / 8) return;
    flusher_kick();
    if (dirty_page_count > cache / 4 && i->ops && i->ops->writeback) i->ops->writeback(i);
}

static struct waitq done_wq = { LIST_INIT(done_wq.head) };
static int nwriting;

static void writes(struct super *sb, int n) {
    nwriting += n;
    if (sb) sb->writing += n;
    if (n < 0 && (!nwriting || (sb && !sb->writing))) wake_all(&done_wq);
}

void writeback_wait(struct super *only) { wait_event(done_wq, !(only ? only->writing : nwriting)); }

void writeback_all(struct super *only) {
    struct list batch;
    struct inode *d, *next;
    list_init(&batch);
    list_for_each_safe(d, next, &dirty_inodes, dirty_link) {  // detach first: writing may dirty inodes again
        if (only && d->sb != only) continue;
        list_del(&d->dirty_link);
        list_add_tail(&batch, &d->dirty_link);
    }
    writes(only, 1);
    while (!list_empty(&batch)) {
        struct inode *i = list_first(&batch, struct inode, dirty_link);
        struct super *sb = i->sb;
        writes(sb, 1);
        list_del(&i->dirty_link);
        i->flags &= ~INO_DIRTY;
        int e = i->ops->writeback(i);
        if (e) kprintf("writeback: inode %lu on %s failed (%d)\n", i->ino, sb ? sb->source : "?", e);
        iput(i);
        writes(sb, -1);
    }
    writes(only, -1);
}

void sync_supers(void) {
    struct super *sb;
    list_for_each(sb, &all_supers, link) if (sb->sync && !sb->readonly && !sb->closing) {
        writes(sb, 1);  // it stays in the list
        sb->sync(sb);
        writes(sb, -1);
    }
}

static void flusher(void *arg) {
    (void)arg;
    for (;;) {
        wait_event_timeout(flush_wq, flush_now, 4 * NSEC_PER_SEC);
        flush_now = false;
        writeback_all(NULL);
        sync_supers();
        unix_collect();
    }
}

void flusher_start(void) { kthread_create(flusher, NULL, "flusher"); }

// ---- generic file I/O on top of the cache -------------------------------------------------------
ssize_t generic_read(struct file *f, void *buf, size_t n, s64 *pos) {
    struct inode *i = f->inode;
    size_t done = 0;
    if (*pos < 0) return -EINVAL;
    while (done < n) {
        u64 at = *pos;
        if (at >= i->size) break;
        u64 off = at & (PAGE_SIZE - 1);
        size_t c = MIN(MIN(n - done, PAGE_SIZE - off), i->size - at);
        struct page *p = pagecache_get(i, at >> PAGE_SHIFT, false);
        if (IS_ERR(p)) return done ? (ssize_t)done : PTR_ERR(p);
        int e = p ? copy_to_user((u8 *)buf + done, (u8 *)page_virt(p) + off, c) : clear_user((u8 *)buf + done, c);
        if (p) page_put(p);
        if (e) return done ? (ssize_t)done : e;
        done += c;
        *pos += c;
        if (!breathe()) break;
    }
    return done;
}

ssize_t generic_write(struct file *f, const void *buf, size_t n, s64 *pos) {
    struct inode *i = f->inode;
    size_t done = 0;
    int e = 0;
    u8 probe;
    if (!n) return 0;
    if (!S_ISREG(i->mode)) return -EINVAL;
    if (get_user(probe, (u8 *)buf) || get_user(probe, (u8 *)buf + n - 1)) return -EFAULT;
    mutex_lock(&i->lock);
    if (f->flags & O_APPEND) *pos = i->size;
    if (*pos < 0 || *pos + n > (1UL << 46)) {
        mutex_unlock(&i->lock);
        return *pos < 0 ? -EINVAL : -EFBIG;
    }
    if (i->seals & (F_SEAL_WRITE | F_SEAL_FUTURE_WRITE)) {
        mutex_unlock(&i->lock);
        return -EPERM;
    }
    if (i->ops && i->ops->write_begin && (e = i->ops->write_begin(i, *pos, n))) {
        mutex_unlock(&i->lock);
        return e;
    }
    while (done < n) {
        u64 at = *pos, off = at & (PAGE_SIZE - 1), idx = at >> PAGE_SHIFT;
        size_t c = MIN(n - done, PAGE_SIZE - off);
        if ((i->seals & F_SEAL_GROW) && at + c > i->size) {
            e = -EPERM;
            break;
        }
        struct page *p = radix_get(&i->pages, idx);
        if (!p || !(p->flags & PG_UPTODATE)) {
            bool whole = (off == 0 && (c == PAGE_SIZE || at + c >= i->size)) || (at & PAGE_MASK) >= i->size;
            if (whole && !p) {  // nothing on disk is worth reading first
                p = alloc_page(GFP_ZERO | GFP_USER);
                if (!p || radix_set(&i->pages, idx, p)) {
                    if (p) page_put(p);
                    e = -ENOMEM;
                    break;
                }
                p->mapping = i;
                p->index = idx;
                p->flags |= PG_UPTODATE | PG_REFERENCED;
                if (!(i->flags & INO_ANON)) {
                    p->flags |= PG_LRU;
                    list_add(&lru, &p->lru);
                    cached_page_count++;
                }
                page_get(p);
            } else {
                p = pagecache_get(i, idx, true);
                if (IS_ERR(p)) {
                    e = PTR_ERR(p);
                    break;
                }
            }
        } else {
            page_get(p);
        }
        e = copy_from_user((u8 *)page_virt(p) + off, (const u8 *)buf + done, c);
        if (!(i->flags & INO_ANON)) page_dirty(p);
        page_put(p);
        if (e) break;
        done += c;
        *pos += c;
        if ((u64)*pos > i->size) i->size = *pos;
        if (!breathe()) break;
    }
    if (done) {
        i->mtime = i->ctime = now_timespec();
        drop_setid(i);
        inode_mark_dirty(i);
    }
    mutex_unlock(&i->lock);
    return done ? (ssize_t)done : e;
}

const struct file_ops generic_file_ops = { .read = generic_read, .write = generic_write };
