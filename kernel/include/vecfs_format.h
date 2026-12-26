// SPDX-License-Identifier: GPL-3.0-or-later
// VecFS on-disk format, shared by the kernel driver and the vecfs tool. Little endian, 4 KiB blocks.
//
//   block 0          superblock
//   journal          one physical redo transaction: header, target list, block images
//   bitmap           one bit per block, 1 = in use
//   data             file data, directories, the inode table (itself a file), indirect map blocks
//   last block       superblock backup
//
// File data is mapped in 64 KiB clusters. A map entry describes one cluster:
//   bits 0-47  first block       bits 48-52  number of blocks (1-16)
//   bit 62     LZ4 compressed: the data starts with a struct vecfs_zhdr
//   bit 61     fragmented: the entry points at a block holding 16 block numbers
//   0          hole
#pragma once
#define VECFS_MAGIC          "VECFS01"
#define VECFS_BLOCK          4096
#define VECFS_CLUSTER_BLOCKS 16
#define VECFS_CLUSTER        65536
#define VECFS_GROUP_BLOCKS   32768  // blocks covered by one bitmap block
#define VECFS_DIRECT         48
#define VECFS_INLINE_MAX     408  // VECFS_NMAP * 8
#define VECFS_NMAP           51   // direct, then single, double and triple indirect
#define VECFS_ROOT_INO       1

#define VE_BLOCK(e)   ((e) & 0xffffffffffffUL)
#define VE_COUNT(e)   ((unsigned)((e) >> 48) & 31)
#define VE_COMP       (1UL << 62)
#define VE_FRAG       (1UL << 61)
#define VE_MAKE(b, n) ((uint64_t)(b) | (uint64_t)(n) << 48)

#define VI_INLINE     1  // data stored in the inode itself
#define VI_NOCOMPRESS 2
#define VI_FREE       0x8000

struct vecfs_inode {  // 512 bytes
    uint16_t mode, flags;
    uint32_t nlink, uid, gid;
    uint64_t size, blocks;
    int64_t atime, mtime, ctime, btime;  // nanoseconds since 1970
    uint64_t rdev;
    uint64_t next;      // free list or orphan list link
    uint32_t gen, crc;  // crc32c of the inode with this field zero
    union {
        uint64_t map[VECFS_NMAP];
        uint8_t data[VECFS_INLINE_MAX];
    };
    uint8_t pad[16];
};

struct vecfs_super {  // 4096 bytes
    char magic[8];
    uint32_t version, block_size;
    uint64_t nblocks;
    uint8_t uuid[16];
    char label[32];
    uint64_t journal_start, journal_len, bitmap_start, bitmap_len, data_start;
    uint64_t free_blocks, ninodes, free_inodes, free_inode_head, orphan_head;
    int64_t created, mounted;
    uint32_t mount_count, flags;
    struct vecfs_inode itab;  // the inode table file
    uint8_t pad[3404];
    uint32_t crc;
};

#define VECFS_SB_READONLY   1  // a packed image; never written after creation
#define VECFS_SB_NOCOMPRESS 2

struct vecfs_dirent {
    uint64_t ino;
    uint16_t reclen;
    uint8_t namelen, type;
    uint32_t hash;
    char name[];
};

#define VECFS_DIRENT_SIZE(n) ((16 + (n) + 7) & ~7)

struct vecfs_zhdr {
    uint32_t clen, crc;
};

// followed by target block numbers, then images
struct vecfs_journal {
    char magic[8];
    uint64_t seq;
    uint32_t count, crc;
};

#define VECFS_JMAGIC      "VECJRNL"
#define VECFS_JTARGETS(n) (((n) * 8 + 4095) / 4096)

_Static_assert(sizeof(struct vecfs_inode) == 512, "inode size");
_Static_assert(sizeof(struct vecfs_super) == 4096, "superblock size");

static inline uint32_t vecfs_hash(const char *s, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) h = (h ^ (uint8_t)s[i]) * 16777619u;
    return h;
}
