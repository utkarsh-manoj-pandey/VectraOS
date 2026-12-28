// SPDX-License-Identifier: GPL-3.0-or-later
// User/kernel ABI. VectraOS implements the Linux x86-64 system call interface (numbers, struct layouts and
// errno values) with its own code, so unmodified toolchains and languages can run. Vectra-only calls start at 1000.
#pragma once
#include "kernel.h"

// ---- errno ----
enum {
    EPERM = 1,
    ENOENT = 2,
    ESRCH = 3,
    EINTR = 4,
    EIO = 5,
    ENXIO = 6,
    E2BIG = 7,
    ENOEXEC = 8,
    EBADF = 9,
    ECHILD = 10,
    EAGAIN = 11,
    ENOMEM = 12,
    EACCES = 13,
    EFAULT = 14,
    ENOTBLK = 15,
    EBUSY = 16,
    EEXIST = 17,
    EXDEV = 18,
    ENODEV = 19,
    ENOTDIR = 20,
    EISDIR = 21,
    EINVAL = 22,
    ENFILE = 23,
    EMFILE = 24,
    ENOTTY = 25,
    ETXTBSY = 26,
    EFBIG = 27,
    ENOSPC = 28,
    ESPIPE = 29,
    EROFS = 30,
    EMLINK = 31,
    EPIPE = 32,
    EDOM = 33,
    ERANGE = 34,
    EDEADLK = 35,
    ENAMETOOLONG = 36,
    ENOLCK = 37,
    ENOSYS = 38,
    ENOTEMPTY = 39,
    ELOOP = 40,
    ENODATA = 61,
    ETIME = 62,
    EPROTO = 71,
    EBADMSG = 74,
    EOVERFLOW = 75,
    EILSEQ = 84,
    ENOTSOCK = 88,
    EDESTADDRREQ = 89,
    EMSGSIZE = 90,
    EPROTOTYPE = 91,
    ENOPROTOOPT = 92,
    EPROTONOSUPPORT = 93,
    ESOCKTNOSUPPORT = 94,
    EOPNOTSUPP = 95,
    EAFNOSUPPORT = 97,
    EADDRINUSE = 98,
    EADDRNOTAVAIL = 99,
    ENETDOWN = 100,
    ENETUNREACH = 101,
    ECONNABORTED = 103,
    ECONNRESET = 104,
    ENOBUFS = 105,
    EISCONN = 106,
    ENOTCONN = 107,
    ETIMEDOUT = 110,
    ECONNREFUSED = 111,
    EHOSTUNREACH = 113,
    EALREADY = 114,
    EINPROGRESS = 115,
    EREMOTEIO = 121,
    ENOMEDIUM = 123,
    ENOKEY = 126,
    ERESTARTSYS = 512,  // internal: restart the call after signal handling
};

// ---- files ----
#define O_ACCMODE   3
#define O_RDONLY    0
#define O_WRONLY    1
#define O_RDWR      2
#define O_CREAT     0100
#define O_EXCL      0200
#define O_NOCTTY    0400
#define O_TRUNC     01000
#define O_APPEND    02000
#define O_NONBLOCK  04000
#define O_DIRECTORY 0200000
#define O_NOFOLLOW  0400000
#define O_CLOEXEC   02000000
#define O_PATH      010000000
#define O_TMPFILE   020200000

#define S_IFMT      0170000
#define S_IFSOCK    0140000
#define S_IFLNK     0120000
#define S_IFREG     0100000
#define S_IFBLK     0060000
#define S_IFDIR     0040000
#define S_IFCHR     0020000
#define S_IFIFO     0010000
#define S_ISUID     04000
#define S_ISGID     02000
#define S_ISVTX     01000
#define S_ISREG(m)  (((m) & S_IFMT) == S_IFREG)
#define S_ISDIR(m)  (((m) & S_IFMT) == S_IFDIR)
#define S_ISLNK(m)  (((m) & S_IFMT) == S_IFLNK)
#define S_ISCHR(m)  (((m) & S_IFMT) == S_IFCHR)
#define S_ISBLK(m)  (((m) & S_IFMT) == S_IFBLK)
#define S_ISFIFO(m) (((m) & S_IFMT) == S_IFIFO)
#define S_ISSOCK(m) (((m) & S_IFMT) == S_IFSOCK)

#define AT_FDCWD            -100
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_REMOVEDIR        0x200
#define AT_EACCESS          0x200
#define AT_SYMLINK_FOLLOW   0x400
#define AT_EMPTY_PATH       0x1000

#define SEEK_SET  0
#define SEEK_CUR  1
#define SEEK_END  2
#define SEEK_DATA 3
#define SEEK_HOLE 4

#define DT_UNKNOWN 0
#define DT_FIFO    1
#define DT_CHR     2
#define DT_DIR     4
#define DT_BLK     6
#define DT_REG     8
#define DT_LNK     10
#define DT_SOCK    12

struct timespec {
    s64 tv_sec, tv_nsec;
};

struct timeval {
    s64 tv_sec, tv_usec;
};

struct stat {
    u64 st_dev, st_ino, st_nlink;
    u32 st_mode, st_uid, st_gid, __pad0;
    u64 st_rdev;
    s64 st_size, st_blksize, st_blocks;
    struct timespec st_atim, st_mtim, st_ctim;
    s64 __unused_[3];
};

_Static_assert(sizeof(struct stat) == 144, "stat ABI");

struct statx_ts {
    s64 tv_sec;
    u32 tv_nsec;
    s32 __res;
};

struct statx {
    u32 stx_mask, stx_blksize;
    u64 stx_attributes;
    u32 stx_nlink, stx_uid, stx_gid;
    u16 stx_mode, __spare0;
    u64 stx_ino, stx_size, stx_blocks, stx_attributes_mask;
    struct statx_ts stx_atime, stx_btime, stx_ctime, stx_mtime;
    u32 stx_rdev_major, stx_rdev_minor, stx_dev_major, stx_dev_minor;
    u64 __spare2[14];
};

_Static_assert(sizeof(struct statx) == 256, "statx ABI");

struct statfs {
    s64 f_type, f_bsize;
    u64 f_blocks, f_bfree, f_bavail, f_files, f_ffree;
    s32 f_fsid[2];
    s64 f_namelen, f_frsize, f_flags, f_spare[4];
};

struct dirent64 {
    u64 d_ino;
    s64 d_off;
    u16 d_reclen;
    u8 d_type;
    char d_name[];
} __packed;

struct iovec {
    void *iov_base;
    u64 iov_len;
};

struct flock {
    s16 l_type, l_whence;
    s64 l_start, l_len;
    s32 l_pid;
};

#define F_SEAL_SEAL         1
#define F_SEAL_SHRINK       2
#define F_SEAL_GROW         4
#define F_SEAL_WRITE        8
#define F_SEAL_FUTURE_WRITE 16

// ---- memory ----
#define PROT_READ           1
#define PROT_WRITE          2
#define PROT_EXEC           4
#define MAP_SHARED          1
#define MAP_PRIVATE         2
#define MAP_SHARED_VALIDATE 3
#define MAP_FIXED           0x10
#define MAP_ANONYMOUS       0x20
#define MAP_GROWSDOWN       0x100
#define MAP_POPULATE        0x8000
#define MAP_FIXED_NOREPLACE 0x100000

// ---- signals ----
enum {
    SIGHUP = 1,
    SIGINT,
    SIGQUIT,
    SIGILL,
    SIGTRAP,
    SIGABRT,
    SIGBUS,
    SIGFPE,
    SIGKILL,
    SIGUSR1,
    SIGSEGV,
    SIGUSR2,
    SIGPIPE,
    SIGALRM,
    SIGTERM,
    SIGSTKFLT,
    SIGCHLD,
    SIGCONT,
    SIGSTOP,
    SIGTSTP,
    SIGTTIN,
    SIGTTOU,
    SIGURG,
    SIGXCPU,
    SIGXFSZ,
    SIGVTALRM,
    SIGPROF,
    SIGWINCH,
    SIGIO,
    SIGPWR,
    SIGSYS,
};

#define SIG_DFL      0UL
#define SIG_IGN      1UL
#define SA_NOCLDSTOP 1
#define SA_NOCLDWAIT 2
#define SA_SIGINFO   4
#define SA_ONSTACK   0x08000000
#define SA_RESTART   0x10000000
#define SA_NODEFER   0x40000000
#define SA_RESETHAND 0x80000000
#define SA_RESTORER  0x04000000

struct ksigaction {
    u64 handler, flags, restorer, mask;
};

struct siginfo {
    s32 si_signo, si_errno, si_code, __pad;
    union {
        struct {
            s32 si_pid;
            u32 si_uid;
            union {
                struct {
                    s32 si_status;
                    s64 si_utime, si_stime;
                };
                u64 si_value;
            };
        };
        struct {
            u64 si_addr;
        };
        struct {
            s32 si_tid, si_overrun;
            u64 si_tvalue;
        };
        u8 raw[112];
    };
};

_Static_assert(sizeof(struct siginfo) == 128, "siginfo ABI");
#define SI_USER   0
#define SI_KERNEL 0x80
#define SI_TIMER  -2
#define SI_TKILL  -6

struct stack_t {
    u64 ss_sp;
    s32 ss_flags;
    s32 __pad;
    u64 ss_size;
};

#define SS_ONSTACK 1
#define SS_DISABLE 2

struct sigcontext {
    u64 r8, r9, r10, r11, r12, r13, r14, r15, rdi, rsi, rbp, rbx, rdx, rax, rcx, rsp, rip, rflags;
    u16 cs, gs, fs, ss;
    u64 err, trapno, oldmask, cr2, fpstate, reserved1[8];
};

struct ucontext {
    u64 uc_flags, uc_link;
    struct stack_t uc_stack;
    struct sigcontext uc_mcontext;
    u64 uc_sigmask;
};

// ---- processes ----
#define CLONE_VM             0x100
#define CLONE_FS             0x200
#define CLONE_FILES          0x400
#define CLONE_SIGHAND        0x800
#define CLONE_VFORK          0x4000
#define CLONE_PARENT         0x8000
#define CLONE_THREAD         0x10000
#define CLONE_SETTLS         0x80000
#define CLONE_PARENT_SETTID  0x100000
#define CLONE_CHILD_CLEARTID 0x200000
#define CLONE_CHILD_SETTID   0x1000000
#define WNOHANG              1
#define WUNTRACED            2
#define WEXITED              4
#define WCONTINUED           8
#define WNOWAIT              0x01000000
#define __WNOTHREAD          0x20000000
#define __WALL               0x40000000
#define __WCLONE             0x80000000

struct rusage {
    struct timeval ru_utime, ru_stime;
    s64 ru_maxrss, ru_ixrss, ru_idrss, ru_isrss, ru_minflt, ru_majflt, ru_nswap, ru_inblock, ru_oublock, ru_msgsnd,
        ru_msgrcv, ru_nsignals, ru_nvcsw, ru_nivcsw;
};

struct rlimit {
    u64 cur, max;
};

struct utsname {
    char sysname[65], nodename[65], release[65], version[65], machine[65], domainname[65];
};

struct sysinfo {
    s64 uptime;
    u64 loads[3], totalram, freeram, sharedram, bufferram, totalswap, freeswap;
    u16 procs, pad;
    u32 pad2;
    u64 totalhigh, freehigh;
    u32 mem_unit;
    u32 pad3;
};

// ---- poll / epoll ----
struct pollfd {
    s32 fd;
    s16 events, revents;
};

#define POLLIN     1
#define POLLPRI    2
#define POLLOUT    4
#define POLLERR    8
#define POLLHUP    0x10
#define POLLNVAL   0x20
#define POLLRDNORM 0x40
#define POLLWRNORM 0x100
#define POLLRDHUP  0x2000

struct epoll_event {
    u32 events;
    u64 data;
} __packed;

#define EPOLL_CTL_ADD 1
#define EPOLL_CTL_DEL 2
#define EPOLL_CTL_MOD 3
#define EPOLLET       (1u << 31)
#define EPOLLONESHOT  (1u << 30)

// ---- terminals ----
struct termios {
    u32 c_iflag, c_oflag, c_cflag, c_lflag;
    u8 c_line, c_cc[19];
};

struct winsize {
    u16 ws_row, ws_col, ws_xpixel, ws_ypixel;
};

// ---- sockets ----
#define AF_UNIX          1
#define AF_INET          2
#define AF_INET6         10
#define AF_NETLINK       16
#define SOCK_STREAM      1
#define SOCK_DGRAM       2
#define SOCK_RAW         3
#define SOCK_SEQPACKET   5
#define SOCK_NONBLOCK    04000
#define SOCK_CLOEXEC     02000000
#define SOL_SOCKET       1
#define SCM_RIGHTS       1
#define MSG_OOB          1
#define MSG_PEEK         2
#define MSG_CTRUNC       8
#define MSG_TRUNC        0x20
#define MSG_DONTWAIT     0x40
#define MSG_WAITALL      0x100
#define MSG_NOSIGNAL     0x4000
#define MSG_CMSG_CLOEXEC 0x40000000

struct sockaddr_un {
    u16 sun_family;
    char sun_path[108];
};

struct sockaddr_in {
    u16 sin_family;
    u16 sin_port;
    u32 sin_addr;
    u8 sin_zero[8];
};

struct msghdr {
    void *msg_name;
    u32 msg_namelen, __pad1;
    struct iovec *msg_iov;
    u64 msg_iovlen;
    void *msg_control;
    u64 msg_controllen;
    s32 msg_flags, __pad2;
};

struct mmsghdr {
    struct msghdr msg_hdr;
    u32 msg_len, __pad;
};

struct cmsghdr {
    u64 cmsg_len;
    s32 cmsg_level, cmsg_type;
};

struct ucred {
    s32 pid;
    u32 uid, gid;
};

// ---- Vectra-specific ----
// /dev/input/events delivers these; codes are the standard evdev KEY_/BTN_/REL_/ABS_ values.
struct vx_input {
    u64 time_ns;
    u16 type, code;
    s32 value;
};

#define VX_KEY 1  // value 1 = press, 0 = release, 2 = autorepeat
#define VX_REL 2  // code 0 = x, 1 = y, 8 = vertical wheel, 6 = horizontal wheel
#define VX_ABS 3  // code 0 = x, 1 = y; value scaled to 0..65535
// A finger on a touchpad: code = its number, + 0x100 when it looks like a palm; value = x | y << 16, both 0..65535.
// After those of one moment comes the end: code = buttons | fingers << 8, value = the size of the pad in 0.1 mm,
// width | height << 16.
#define VX_TOUCH     4
#define VX_TOUCH_END 5
#define VX_LED       17  // write only; value: bit 0 num lock, 1 caps lock, 2 scroll lock

// /dev/hotplug: every read returns the current counters; poll() reports POLLIN when one changed since the last read.
// the last two: how many are switched on right now
struct vx_hotplug {
    u32 block, net, input, audio, video, cameras, microphones;
};

// /dev/audio: each open file is one stream of signed 16-bit stereo frames at 48 kHz. Write to play, read to record.
// /dev/audiomix: read only, everything that is being played, before the volume of the loudspeakers; silent while
// nothing plays.
#define VXAU_DELAY      0x5701  // -> frames written but not played yet
#define VXAU_VOLUME     0x5702  // arg 0..256: volume of this stream
#define VXAU_FLUSH      0x5703  // forget what has not been played
#define VXAU_PAUSE      0x5704  // arg 1 pause, 0 continue
#define VXAU_DRAIN      0x5705  // wait until everything is played
#define VXAU_MASTER_GET 0x5706  // struct vx_master *
#define VXAU_MASTER_SET 0x5707  // struct vx_master *

// volumes in percent; name of the sound card
struct vx_master {
    u32 volume, muted, mic_gain, headphones;
    char name[48];
};

// /dev/video0, /dev/video1, …: USB cameras, for one program at a time. After VXCAM_START every read() returns the next
// picture: struct vx_cam_frame, then its data.
enum { VX_CAM_JPEG = 1, VX_CAM_YUYV, VX_CAM_NV12 };

// what a camera may let you set; FLICKER: 0 off, 1 for 50 Hz, 2 for 60 Hz
enum {
    VX_CAM_BRIGHTNESS,
    VX_CAM_CONTRAST,
    VX_CAM_SATURATION,
    VX_CAM_HUE,
    VX_CAM_SHARPNESS,
    VX_CAM_GAMMA,
    VX_CAM_BACKLIGHT,
    VX_CAM_GAIN,
    VX_CAM_FLICKER,
    VX_CAM_WHITE_AUTO,
    VX_CAM_WHITE,
    VX_CAM_EXPOSURE_AUTO,
    VX_CAM_EXPOSURE,
    VX_CAM_FOCUS_AUTO,
    VX_CAM_FOCUS,
    VX_CAM_ZOOM,
    VX_CAM_CONTROLS
};

struct vx_cam_mode {
    u16 w, h;
    u8 format, fps;
    u16 pad;
};

// controls: one bit for each that the camera has
struct vx_cam_info {
    char name[64];
    u32 nmodes, controls;
    struct vx_cam_mode mode[64];
};

struct vx_cam_frame {
    u32 size, seq;
    u16 w, h;
    u8 format, damaged;
    u16 pad;
    u64 time_ns;
};

struct vx_cam_control {
    u32 id;
    s32 min, max, step, def, value;
};

#define VXCAM_INFO  0x5801  // struct vx_cam_info *
#define VXCAM_START 0x5802  // number of the mode
#define VXCAM_STOP  0x5803
#define VXCAM_GET   0x5804  // struct vx_cam_control *: id goes in, the rest comes out
#define VXCAM_SET   0x5805  // struct vx_cam_control *: id and value

struct vx_fbinfo {
    u32 width, height, pitch, bpp;
    u8 rs, gs, bs, rsz, gsz, bsz, can_modeset, needs_flush;
    u32 pad;
};

#define VXFB_INFO    0x5601  // struct vx_fbinfo *
#define VXFB_SETMODE 0x5602  // u32[2]: width, height
#define VXFB_MODES   0x5603  // u32[64][2], zero terminated; returns count
#define VXFB_FLUSH   0x5604  // u32[4]: x, y, width, height that was drawn; only when needs_flush is set

// /dev/acpi, for the service that runs the firmware's own code (user/base/vacpi.c). read() waits for the interrupt of
// the firmware and returns how often it came (u32); from then on it stays off until the next read() or poll().
#define VXACPI_TABLE  0x5901  // struct vx_acpi_table *: copies a table -> its length, -ENOENT behind the last one
#define VXACPI_ACCESS 0x5902  // struct vx_acpi_access *
#define VXACPI_PAD 0x5903  // struct vx_i2c_hid *: a touchpad, touch screen or keyboard that the kernel shall look after
struct vx_acpi_table {
    u32 index, size;  // 0: the DSDT; size of the buffer
    u64 data;
};

struct vx_acpi_access {
    u32 space;  // 0 memory that no program uses, 1 ports, 2 PCI configuration: bus << 20 | device << 15 | function <<
                // 12
    u32 bytes;
    u32 what;  // 0 read, 1 write, 2 write only if `expect` is there; `value` returns what was there
    u32 expect;
    u64 addr, value;
};

struct vx_i2c_hid {
    char name[40];
    u64 regs;             // the I2C controller
    s32 irq, irq_flags;   // its interrupt, -1: none; flags: 1 level, 2 active low
    u32 clock;            // that it counts with, in Hz; 0: unknown
    u16 high, low, hold;  // timing for 400 kHz from the firmware; 0: unknown
    u16 address, descriptor;
    u16 pin;               // of the controller at `pins` that tells of news
    u64 pins;              // 0: no such controller, or one of an unknown kind
    s32 news, news_flags;  // interrupt of the device itself or of the pin controller, -1: none
    u32 pad;
};

struct vx_procinfo {  // one record per process from SYS_vx_proclist
    s32 pid, ppid, threads, state;
    u32 uid, nice;
    u64 rss, vsize, cpu_ns, start_ns;
    char name[32];
    u32 flags, pad;
};

struct vx_sysstat {  // SYS_vx_sysstat
    u64 mem_total, mem_free, mem_cached, mem_anon, mem_kernel, zram_orig, zram_comp;
    u64 net_rx, net_tx, disk_read, disk_write, uptime_ns, ctxsw, irqs;
    u32 ncpu, nproc, nthread, pad;
    struct {
        u64 busy_ns, idle_ns;
    } cpu[64];
};

struct vx_blkinfo {  // SYS_vx_blklist
    char name[32], model[48];
    u64 sectors;
    u32 sector_size;
    u32 is_part;
    u64 start_lba;
    char parent[32];
    u8 type_guid[16], part_guid[16];
    char label[40];
    u32 removable, readonly;
    char fstype[16];
    char mountpoint[64];
};

enum {
    SYS_vx_proclist = 1000,     // (struct vx_procinfo *buf, int max) -> count
    SYS_vx_sysstat = 1001,      // (struct vx_sysstat *)
    SYS_vx_blklist = 1002,      // (struct vx_blkinfo *buf, int max) -> count
    SYS_vx_pledge = 1003,       // (const char *promises) irrevocably drops capabilities
    SYS_vx_unveil = 1004,       // (const char *path, const char *perms) restricts the visible filesystem
    SYS_vx_klog = 1005,         // (char *buf, size_t n, size_t off) -> bytes
    SYS_vx_cryptunlock = 1006,  // (const char *dev, const char *pass, size_t len, const char *mapname)
    SYS_vx_cryptformat = 1007,  // (const char *dev, const char *pass, size_t len)
    SYS_vx_rescan = 1008,       // (const char *dev) re-read a partition table
    SYS_vx_kdf = 1009,          // (const void *pass, size_t len, const void *salt16, void *out32) Argon2id
    SYS_vx_netcfg = 1010,       // (int op, void *arg)
    SYS_vx_beep = 1011,
    SYS_vx_cryptchpass = 1012,  // (const char *dev, const char *old, const char *new)
    // (0, int fd, int readonly) a disk image becomes /dev/loopN -> N; (1, int n) takes it away again
    SYS_vx_loop = 1013,
    SYS_vx_cryptlock = 1014,  // (const char *mapname) closes an encrypted volume and forgets its key
};

// SYS_vx_netcfg operations
#define VX_NET_LIST   0  // (struct vx_netif *, int max) -> count
#define VX_NET_SET    1  // (struct vx_netset *) root only
#define VX_NET_FW_GET 2  // (struct vx_firewall *)
#define VX_NET_FW_SET 3  // (struct vx_firewall *) root only
#define VX_NET_PING   4  // (u32 address, int timeout_ms) -> round trip in microseconds
#define VX_NET_WAIT   5  // (int generation) blocks until the configuration changes -> new generation
#define VX_NET_CONNS  6  // (struct vx_conn *, int max) -> count

// addresses in network order
struct vx_netif {
    char name[16], driver[16];
    u8 mac[6];
    u8 link, up, dhcp, loopback;
    u16 mtu;
    u32 ip, mask, gateway, dns;
    u64 rx, tx;
};

struct vx_netset {
    char name[16];
    u32 up, dhcp, ip, mask, gateway, dns;
};

// inbound connections: only these ports
struct vx_firewall {
    u32 enabled, nports;
    u16 ports[32];
    u64 dropped;
};

struct vx_conn {
    u32 laddr, raddr;
    u16 lport, rport;
    u8 proto, state;
    u16 pad;
};
