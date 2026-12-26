// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "fs.h"
typedef long (*syscall_fn)(u64, u64, u64, u64, u64, u64);
#define SYS(name) long name(u64 a0, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5)
static inline struct regs *current_regs(void) { return (struct regs *)((u64)current->kstack - sizeof(struct regs)); }
char *getname(u64 upath);  // kmalloc'ed copy or ERR_PTR
int get_iovec(u64 uiov, u64 n, struct iovec **out, size_t *total);
struct sock;
extern const struct file_ops sock_ops;
void unix_collect(void);  // frees Unix sockets that only hold each other
ssize_t sock_writev(struct file *f, struct iovec *iov, int n);
ssize_t sock_readv(struct file *f, struct iovec *iov, int n);
// Each file lists its calls here; syscall.c builds the table.
// clang-format off
#define FS_CALLS(X) X(0, sys_read) X(1, sys_write) X(2, sys_open) X(3, sys_close) X(4, sys_stat) X(5, sys_fstat) \
    X(6, sys_lstat) X(7, sys_poll) X(8, sys_lseek) X(16, sys_ioctl) X(17, sys_pread) X(18, sys_pwrite) \
    X(19, sys_readv) X(20, sys_writev) X(21, sys_access) X(22, sys_pipe) X(23, sys_select) X(32, sys_dup) \
    X(33, sys_dup2) X(40, sys_sendfile) X(72, sys_fcntl) X(73, sys_flock) X(74, sys_fsync) X(75, sys_fsync) \
    X(76, sys_truncate) X(77, sys_ftruncate) X(79, sys_getcwd) X(80, sys_chdir) X(81, sys_fchdir) X(82, sys_rename) \
    X(83, sys_mkdir) X(84, sys_rmdir) X(85, sys_creat) X(86, sys_link) X(87, sys_unlink) X(88, sys_symlink) \
    X(89, sys_readlink) X(90, sys_chmod) X(91, sys_fchmod) X(92, sys_chown) X(93, sys_fchown) X(94, sys_lchown) \
    X(95, sys_umask) X(132, sys_utime) X(133, sys_mknod) X(137, sys_statfs) X(138, sys_fstatfs) X(161, sys_chroot) \
    X(162, sys_sync) X(165, sys_mount) X(166, sys_umount) X(187, sys_zero) X(188, sys_xattr) X(189, sys_xattr) \
    X(190, sys_xattr) X(191, sys_xattr) X(192, sys_xattr) X(193, sys_xattr) X(194, sys_xattr) X(195, sys_xattr) \
    X(196, sys_xattr) X(197, sys_xattr) X(198, sys_xattr) X(199, sys_xattr) X(213, sys_epoll_create) \
    X(217, sys_getdents64) X(221, sys_fadvise) X(232, sys_epoll_wait) X(233, sys_epoll_ctl) X(235, sys_utimes) \
    X(253, sys_inotify_init) X(254, sys_inotify_add) X(255, sys_inotify_remove) X(257, sys_openat) X(258, sys_mkdirat) \
    X(259, sys_mknodat) X(260, sys_fchownat) X(261, sys_futimesat) X(262, sys_newfstatat) X(263, sys_unlinkat) \
    X(264, sys_renameat) X(265, sys_linkat) X(266, sys_symlinkat) X(267, sys_readlinkat) X(268, sys_fchmodat) \
    X(269, sys_faccessat) X(270, sys_pselect6) X(271, sys_ppoll) X(277, sys_fsync) X(280, sys_utimensat) \
    X(281, sys_epoll_pwait) X(283, sys_timerfd_create) X(284, sys_eventfd) X(285, sys_fallocate) \
    X(286, sys_timerfd_settime) X(287, sys_timerfd_gettime) X(289, sys_signalfd4) X(290, sys_eventfd2) \
    X(291, sys_epoll_create1) X(292, sys_dup3) X(293, sys_pipe2) X(294, sys_inotify_init1) X(295, sys_preadv) \
    X(296, sys_pwritev) X(306, sys_sync) X(316, sys_renameat2) X(319, sys_memfd_create) X(326, sys_copy_file_range) \
    X(327, sys_preadv2) X(328, sys_pwritev2) X(332, sys_statx) X(436, sys_close_range) X(439, sys_faccessat2) \
    X(441, sys_epoll_pwait2) X(452, sys_fchmodat2)
#define PROC_CALLS(X) X(9, sys_mmap) X(10, sys_mprotect) X(11, sys_munmap) X(12, sys_brk) X(13, sys_sigaction) \
    X(14, sys_sigprocmask) X(15, sys_sigreturn) X(24, sys_sched_yield) X(25, sys_mremap) X(26, sys_msync) \
    X(27, sys_mincore) X(28, sys_madvise) X(34, sys_pause) X(35, sys_nanosleep) X(36, sys_getitimer) X(37, sys_alarm) \
    X(38, sys_setitimer) X(39, sys_getpid) X(56, sys_clone) X(57, sys_fork) X(58, sys_vfork) X(59, sys_execve) \
    X(60, sys_exit) X(61, sys_wait4) X(62, sys_kill) X(63, sys_uname) X(96, sys_gettimeofday) X(97, sys_getrlimit) \
    X(98, sys_getrusage) X(99, sys_sysinfo) X(100, sys_times) X(102, sys_getuid) X(103, sys_syslog) \
    X(104, sys_getgid) X(105, sys_setuid) X(106, sys_setgid) X(107, sys_geteuid) X(108, sys_getegid) \
    X(109, sys_setpgid) X(110, sys_getppid) X(111, sys_getpgrp) X(112, sys_setsid) X(113, sys_setreuid) \
    X(114, sys_setregid) X(115, sys_getgroups) X(116, sys_setgroups) X(117, sys_setresuid) X(118, sys_getresuid) \
    X(119, sys_setresgid) X(120, sys_getresgid) X(121, sys_getpgid) X(122, sys_geteuid) X(123, sys_getegid) \
    X(124, sys_getsid) X(125, sys_capget) X(126, sys_zero) X(127, sys_sigpending) X(128, sys_sigtimedwait) \
    X(129, sys_sigqueueinfo) X(130, sys_sigsuspend) X(131, sys_sigaltstack) X(140, sys_getpriority) \
    X(141, sys_setpriority) X(142, sys_zero) X(143, sys_sched_getparam) X(144, sys_zero) X(145, sys_zero) \
    X(146, sys_sched_max) X(147, sys_sched_min) X(148, sys_sched_interval) X(149, sys_zero) X(150, sys_zero) \
    X(151, sys_zero) X(152, sys_zero) X(157, sys_prctl) X(158, sys_arch_prctl) X(160, sys_setrlimit) \
    X(164, sys_settimeofday) X(169, sys_reboot) X(170, sys_sethostname) X(186, sys_gettid) X(200, sys_tkill) \
    X(201, sys_time) X(202, sys_futex_) X(203, sys_setaffinity) X(204, sys_getaffinity) X(218, sys_set_tid_address) \
    X(227, sys_clock_settime) X(228, sys_clock_gettime) X(229, sys_clock_getres) X(230, sys_clock_nanosleep) \
    X(231, sys_exit_group) X(234, sys_tgkill) X(247, sys_waitid) X(273, sys_set_robust_list) X(302, sys_prlimit64) \
    X(309, sys_getcpu) X(318, sys_getrandom) X(322, sys_execveat) X(1000, sys_vx_proclist_) X(1001, sys_vx_sysstat_) \
    X(1002, sys_vx_blklist_) X(1003, sys_vx_pledge_) X(1004, sys_vx_unveil_) X(1005, sys_vx_klog_) \
    X(1006, sys_vx_cryptunlock_) X(1007, sys_vx_cryptformat_) X(1008, sys_vx_rescan_) X(1009, sys_vx_kdf_) \
    X(1012, sys_vx_cryptchpass_) X(1013, sys_vx_loop_) X(1014, sys_vx_cryptlock_)
#define NET_CALLS(X) X(41, sys_socket) X(42, sys_connect) X(43, sys_accept) X(44, sys_sendto) X(45, sys_recvfrom) \
    X(46, sys_sendmsg) X(47, sys_recvmsg) X(48, sys_shutdown) X(49, sys_bind) X(50, sys_listen) \
    X(51, sys_getsockname) X(52, sys_getpeername) X(53, sys_socketpair) X(54, sys_setsockopt) X(55, sys_getsockopt) \
    X(288, sys_accept4) X(299, sys_recvmmsg) X(307, sys_sendmmsg) X(1010, sys_vx_netcfg_)
// clang-format on
#define DECLARE_SYS(nr, fn) SYS(fn);
FS_CALLS(DECLARE_SYS)
PROC_CALLS(DECLARE_SYS)
NET_CALLS(DECLARE_SYS)
