// SPDX-License-Identifier: GPL-3.0-or-later
// Virtual filesystem: inodes, dentries, open files, the page cache, block devices.
#pragma once
#include "sched.h"

struct super;
struct blkdev;
struct dirctx;
struct poll_table;

struct rnode {
    void *slot[64];
    int count;
};

// height 0 = empty
struct radix {
    struct rnode *root;
    int height;
    u64 count;
};

void *radix_get(struct radix *r, u64 idx);
int radix_set(struct radix *r, u64 idx, void *v);  // v == NULL deletes
void *radix_next(struct radix *r, u64 *idx);       // first entry at or after *idx

struct inode_ops {
    int (*lookup)(struct inode *dir, const char *name, int len, struct inode **out);
    int (*create)(
        struct inode *dir, const char *name, int len, u32 mode, u64 rdev, const char *target, struct inode **out);
    int (*link)(struct inode *dir, const char *name, int len, struct inode *target);
    int (*unlink)(struct inode *dir, const char *name, int len, struct inode *victim);
    int (*rename)(struct inode *od, const char *on, int ol, struct inode *nd, const char *nn, int nl, struct inode *ino,
        struct inode *victim);
    int (*readlink)(struct inode *ino, char *buf, int n);
    int (*truncate)(struct inode *ino, u64 size);
    int (*readpage)(struct inode *ino, u64 index, struct page *pg);
    int (*writeback)(struct inode *ino);                      // flush dirty pages and metadata
    int (*write_begin)(struct inode *ino, u64 pos, u64 len);  // reserve space; may fail with -ENOSPC
    void (*dirty)(struct inode *ino);                         // metadata changed
    void (*evict)(struct inode *ino);                         // last reference dropped
    int (*readdir)(struct inode *dir, struct dirctx *c);
    int (*open)(struct inode *ino, struct file *f);
    struct dentry *(*jump)(
        struct inode *ino);  // a link to what /proc knows by itself, not by its name; NULL: use readlink
};

#define INO_DIRTY     1u
#define INO_ANON      2u  // memory backed (tmpfs, memfd): pages are never written back or dropped
#define INO_DEAD      4u
#define INO_IMMUTABLE 8u
#define INO_NOCACHE   16u  // procfs: dentries must be revalidated
#define INO_WATCHED   32u  // somebody wants to know about changes (inotify)
#define INO_NAMED     64u  // every name holds a reference (memory file systems)

struct inode {
    struct super *sb;
    u64 ino;
    u32 mode, uid, gid, nlink;
    u64 size, blocks, rdev;
    struct timespec atime, mtime, ctime;
    int refs;
    u32 flags;
    const struct inode_ops *ops;
    const struct file_ops *fops;
    struct radix pages;
    void *priv;         // belongs to the file system
    struct pipe *pipe;  // a named pipe that is open
    struct list hash_link, dirty_link, sb_link;
    struct mutex lock;
    int mapcount;  // live file mappings; lets truncate skip the reverse-map walk
    int writers;   // open for writing so often; negative: so many processes run it, and nobody may change it
    int seals;     // F_SEAL_*: what can no longer be done with a memory file
    int wmaps;     // shared mappings of descriptors that may write
    struct list flocks;
};

struct dentry {
    struct dentry *parent;
    struct inode *inode;  // NULL = cached negative lookup
    char *name;
    int len;
    u32 hash;
    int refs;
    struct list hash_link, lru, children, sibling;
    struct super *mounted;  // a filesystem is mounted on this directory
    bool hashed;
};

struct super {
    const char *fstype;
    char source[64];
    u64 dev;
    u32 magic;
    bool readonly, nosuid, nodev, noexec, closing;
    int writing;  // how many are writing back its files right now; unmounting waits for them
    struct dentry *root;
    struct dentry *mountpoint;
    void *priv;
    struct blkdev *bd;  // the device below, NULL for tmpfs and the like
    struct list link, inodes;
    int (*sync)(struct super *sb);
    int (*statfs)(struct super *sb, struct statfs *st);
    void (*umount)(struct super *sb);
};

struct dirctx {
    s64 pos;  // opaque cursor, 0 = start; the VFS supplies "." and ".."
    int (*emit)(struct dirctx *c, const char *name, int len, u64 ino, int type, s64 next_pos);  // nonzero = stop
};

struct file_ops {
    int (*open)(struct file *f);  // character devices: may replace ops and priv
    ssize_t (*read)(struct file *f, void *buf, size_t n, s64 *pos);
    ssize_t (*write)(struct file *f, const void *buf, size_t n, s64 *pos);
    u32 (*poll)(struct file *f, struct poll_table *pt);
    long (*ioctl)(struct file *f, u32 cmd, u64 arg);
    int (*mmap)(struct file *f, struct mm *mm, u64 *addr, u64 len, int prot, int flags, u64 off);
    void (*release)(struct file *f);
    s64 (*lseek)(struct file *f, s64 off, int whence);
};

struct file {
    const struct file_ops *ops;
    struct inode *inode;
    struct dentry *dentry;
    u32 flags;
    s64 pos;
    int refs;
    void *priv;
    struct list epitems;  // epoll registrations watching this file
    s64 dir_pos;
    u64 ra_next;  // sequential read-ahead detector
    int flock_type;
    bool ofd_locks;  // it has record locks of its own (F_OFD_SETLK)
    bool writer;     // counted in inode->writers
};

// ---- path lookup and files ----------------------------------------------------------------------
#define LOOKUP_FOLLOW 1
#define LOOKUP_PARENT 2  // stop at the parent; last component returned in name/len
#define LOOKUP_DIR    4

struct lookup {
    struct dentry *d;
    char last[256];
    int last_len, dots;  // dots: it was "." or ".."
    bool last_dir;
};

void vfs_init(void);
int path_lookup(struct dentry *base, const char *path, int flags, struct lookup *out);
struct dentry *path_get(const char *path, int flags);  // from the root; ERR_PTR on failure
struct dentry *dget(struct dentry *d);
void dput(struct dentry *d);
struct dentry *d_lookup_child(struct dentry *dir, const char *name, int len);  // ERR_PTR or dentry (maybe negative)
int d_path(struct dentry *d, char *buf, int n);
struct inode *inode_new(struct super *sb);
struct inode *iget(struct inode *i);
void iput(struct inode *i);
void inode_mark_dirty(struct inode *i);
struct file *file_new(const struct file_ops *ops, struct inode *ino, struct dentry *d, u32 flags, void *priv);
#define OPEN_EXEC (1u << 30)  // to run it: needs the right to execute, not to read. Only for the kernel itself
struct file *file_open(struct dentry *base, const char *path, u32 flags, u32 mode);
struct file *file_reopen(struct file *f, u32 flags);
struct file *file_exec(struct file *f);  // the same for an open file, which may be only a name (O_PATH)
struct file *file_get(struct file *f);
void file_put(struct file *f);
ssize_t file_read(struct file *f, void *buf, size_t n, s64 *pos);
ssize_t file_write(struct file *f, const void *buf, size_t n, s64 *pos);
ssize_t kernel_read(struct file *f, void *buf, size_t n, s64 pos);
ssize_t kernel_write(struct file *f, const void *buf, size_t n, s64 pos);
int inode_permission(struct inode *i, int mask);  // 4 read, 2 write, 1 exec
u32 setgid_lost(struct inode *i);
void drop_setid(struct inode *i);     // somebody else than root has changed the contents
int vfs_free_name(struct lookup *l);  // 0 if something other than a folder may be created with this name
int vfs_create(struct lookup *l, u32 mode, u64 rdev, const char *target, struct dentry **out);
int vfs_mkdir(const char *path, u32 mode);
int vfs_symlink(const char *target, const char *path);
int vfs_mknod(
    struct dentry *dir, const char *name, int len, u32 mode, u64 rdev, const char *target, struct dentry **out);
int vfs_truncate(struct inode *i, u64 size, bool touch);  // touch: the time changes even if the size stays the same
int vfs_unlink(struct dentry *dir, const char *name, int len, bool rmdir, bool slash);  // slash: called "name/"
#define RENAME_NOREPLACE 1u
#define RENAME_SLASH     0x100u  // one of the names ends with a slash
int vfs_rename(struct dentry *od, const char *on, int ol, struct dentry *nd, const char *nn, int nl, u32 flags);
int vfs_link(struct inode *target, struct dentry *dir, const char *name, int len);
bool vfs_unveil_ok(struct dentry *d, int want);
int vfs_unveil(const char *path, int perms);
void flock_release(struct file *f);
long do_flock(struct file *f, int op);
long do_record_lock(struct file *f, int fd, int cmd, bool ofd, struct flock *l);
void posix_locks_release(struct inode *i, struct fdtable *owner);
void fill_stat(struct inode *i, struct stat *st);
struct timespec now_timespec(void);
u64 make_dev(u32 major, u32 minor);

int fd_alloc(struct file *f, bool cloexec, int min);  // consumes the reference on success
struct file *fd_get(int fd);      // new reference, or NULL if there is no such descriptor or it is only a name (O_PATH)
struct file *fd_get_any(int fd);  // for calls that need no more than the name or the descriptor itself
int fd_close(int fd);
int fd_replace(int fd, struct file *f, bool cloexec);
void fd_undo(int fd, struct file *f);  // closes it if it still is this file
struct fdtable *fdtable_new(void);
struct fdtable *fdtable_dup(struct fdtable *t);
void fdtable_put(struct fdtable *t);
void fdtable_close_exec(struct fdtable *t);

// ---- telling programs about changes (watch.c) ----------------------------------------------------
#define IN_ACCESS        0x1u
#define IN_MODIFY        0x2u
#define IN_ATTRIB        0x4u
#define IN_CLOSE_WRITE   0x8u
#define IN_CLOSE_NOWRITE 0x10u
#define IN_OPEN          0x20u
#define IN_MOVED_FROM    0x40u
#define IN_MOVED_TO      0x80u
#define IN_CREATE        0x100u
#define IN_DELETE        0x200u
#define IN_DELETE_SELF   0x400u
#define IN_MOVE_SELF     0x800u
#define IN_ALL_EVENTS    0xFFFu
#define IN_UNMOUNT       0x2000u
#define IN_Q_OVERFLOW    0x4000u
#define IN_IGNORED       0x8000u
#define IN_ONLYDIR       0x1000000u
#define IN_DONT_FOLLOW   0x2000000u
#define IN_EXCL_UNLINK   0x4000000u
#define IN_MASK_CREATE   0x10000000u
#define IN_MASK_ADD      0x20000000u
#define IN_ISDIR         0x40000000u
#define IN_ONESHOT       0x80000000u
extern int nr_watches;
struct file *inotify_new(int flags);
void watch_name(struct inode *dir, u32 what, u32 cookie, const char *name, int len);  // something in a folder
void watch_inode(struct inode *i, u32 what);                                          // a file itself
void watch_spread(struct dentry *d, u32 what);
void watch_iput(struct inode *i);
int watch_refs(struct inode *i);  // how many of the references are watches
void watch_umount(struct super *sb);

static inline void watch_file(struct dentry *d, u32 what) {  // a file, for itself and for the folder it is in
    if (nr_watches && d && d->inode) watch_spread(d, what);
}

// ---- page cache ---------------------------------------------------------------------------------
struct page *pagecache_get(struct inode *i, u64 index, bool create);  // referenced; ERR_PTR on I/O error, NULL = hole
struct page *pagecache_peek(struct inode *i, u64 index);              // no I/O, no reference
void pagecache_truncate(struct inode *i, u64 from_index);
void pagecache_forget(struct inode *i, u64 from, u64 to);  // what can be read again
long pagecache_reclaim(long want);
ssize_t generic_read(struct file *f, void *buf, size_t n, s64 *pos);
ssize_t generic_write(struct file *f, const void *buf, size_t n, s64 *pos);
extern const struct file_ops generic_file_ops;
void writeback_all(struct super *only);   // NULL: every file system
void writeback_wait(struct super *only);  // until nobody else writes back any more
void sync_supers(void);
void flusher_kick(void);
void writeback_balance(struct inode *i);  // after a program has written to a file; may sleep

// ---- mounting -----------------------------------------------------------------------------------
int vfs_mount(const char *source, const char *target, const char *fstype, u64 flags, const char *opts);
int vfs_umount(const char *target);
void vfs_sync_all(void);
extern struct list all_supers;
extern struct dentry *root_dentry;
struct super *tmpfs_mount(u32 mode);
struct inode *tmpfs_new_file(const char *name, u32 mode);  // memfd / shared anonymous memory
struct super *devfs_mount(void);
struct super *procfs_mount(void);
struct super *sysfs_mount(void);
void sysfs_populate(void);
void flusher_start(void);
struct super *vecfs_mount(struct blkdev *bd, bool readonly, int *err);
struct super *fat_mount(struct blkdev *bd, bool readonly, const char *opts, int *err);
struct super *iso9660_mount(struct blkdev *bd, int *err);

int devfs_add(const char *name, u32 mode, u64 rdev, const struct file_ops *ops, void *priv);
void devfs_remove(const char *name);
struct inode *devfs_find(u32 mode, u64 rdev);

// ---- poll ---------------------------------------------------------------------------------------
struct poll_table {
    void (*queue)(struct poll_table *pt, struct waitq *q);
    void *priv;
};

static inline void poll_wait(struct waitq *q, struct poll_table *pt) {
    if (pt && pt->queue) pt->queue(pt, q);
}

void epoll_file_closed(struct file *f);
struct file *epoll_new(int flags);
long epoll_ctl(struct file *ep, int op, struct file *f, int fd, struct epoll_event *ev);
long epoll_wait(struct file *ep, struct epoll_event *uev, int max, s64 timeout_ms);
long do_poll(struct pollfd *fds, int n, s64 timeout_ns);

// ---- pipes, ttys, sockets, misc file types ------------------------------------------------------
int pipe_create(struct file **r, struct file **w, u32 flags);
struct file *fifo_open(struct dentry *d, u32 flags);
struct file *eventfd_new(u32 init, int flags);
struct file *timerfd_new(int clock, int flags);
long timerfd_settime(struct file *f, int flags, const s64 *it, s64 *old);
long timerfd_gettime(struct file *f, s64 *cur);
struct file *signalfd_new(u64 mask, int flags);
int signalfd_change(struct file *f, u64 mask);
int memfd_seal(struct file *f, u32 add);
struct file *memfd_new(const char *name, int flags);
struct file *anon_file(const struct file_ops *ops, u32 flags, void *priv);  // without a name; ERR_PTR on failure
void signalfd_wake(void);                                                   // a signal has been queued
void tty_init(void);
int tty_open_hook(struct file *f, u32 flags);
void console_input(int c);
void tty_hangup_session(struct proc *leader);

// ---- block devices ------------------------------------------------------------------------------
struct blkdev {
    char name[32];
    char model[48];
    u64 sectors;  // in units of sector_size
    u32 sector_size;
    u32 max_sectors;  // per request
    bool readonly, removable;
    // kernel virtual (HHDM) buffer
    int (*rw)(struct blkdev *bd, u64 lba, u32 count, u64 phys_or_virt_kbuf, bool write);
    int (*flush)(struct blkdev *bd);
    void *priv;
    struct blkdev *parent;  // for partitions and mappings
    u64 start;              // partition offset in parent sectors
    int partno;
    u8 type_guid[16], part_guid[16];
    char label[40];
    struct inode *inode;  // page cache for raw access through /dev
    struct list link;
    int users;                        // mounted file systems and mappings on top of it
    int opens;                        // open files in /dev
    int pins;                         // someone reads from it just now: not a use, but it must not vanish
    bool dead;                        // gone, every access fails
    bool autoclear;                   // a loop device made by mount(): goes away with the file system
    void (*free)(struct blkdev *bd);  // when it is dead and nobody uses it any more; NULL: belongs to its driver
    struct mutex lock;
};

extern struct list all_blkdevs;
extern u64 disk_read_bytes, disk_write_bytes;
int blkdev_register(struct blkdev *bd);
void blkdev_unregister(struct blkdev *bd);
void blkdev_put(struct blkdev *bd);             // after taking something off users, opens or pins
bool blkdev_busy(struct blkdev *bd);            // it or anything on it is mounted or open
bool blkdev_taken(struct blkdev *bd, bool ro);  // a file system or a mapping on it would meet another one
struct blkdev *loop_find(struct inode *image);
int blkdev_scan_partitions(struct blkdev *bd);
struct blkdev *blkdev_find(const char *name);                        // "sda1", "/dev/sda1", "PARTUUID=...", "LABEL=..."
int blk_read(struct blkdev *bd, u64 byte_off, void *buf, size_t n);  // kernel buffer, any alignment
int blk_write(struct blkdev *bd, u64 byte_off, const void *buf, size_t n);
int blk_rw(struct blkdev *bd, u64 lba, u32 count, void *buf, bool write);  // whole sectors, HHDM buffer
int blk_flush(struct blkdev *bd);
struct blkdev *ramdisk_create(const char *name, void *data, u64 size, bool readonly);
struct blkdev *loop_create(struct file *f, const char *name);
long crypt_format(const char *dev, const char *pass, size_t len);
long crypt_unlock(const char *dev, const char *pass, size_t len, const char *mapname);
long crypt_change_pass(const char *dev, const char *oldp, const char *newp);
long crypt_lock(const char *mapname);
long loop_attach(int fd, bool readonly);  // the number of the new device or an error
long loop_detach(int no);
bool crypt_probe(struct blkdev *bd);
const char *blkdev_fstype(struct blkdev *bd, char *label);
