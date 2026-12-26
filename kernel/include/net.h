// SPDX-License-Identifier: GPL-3.0-or-later
// Sockets and the IPv4 stack. All of it runs in thread context under the big kernel lock.
#pragma once
#include "drivers.h"
#include "syscall.h"

struct skb {
    struct list link;
    u32 len, off;  // payload bytes and how many were consumed
    // TCP
    u32 seq;
    bool fin;
    struct sockaddr_in from;  // UDP
    // Unix
    struct ucred cred;
    struct file **fds;
    int nfds, nsocks;  // descriptors on their way, and how many of them are Unix sockets
    u32 namelen;       // of the sender, whose address follows the data
    u8 *data;
    u8 buf[];
};

struct tcp;

struct sock {
    int family, type, proto, refs;
    struct waitq wq;
    struct mutex turn;  // readers: what one of them copies out must not be freed by another
    struct list rx;
    u32 rx_bytes, rx_max;
    int err;
    bool rd_shut, wr_shut, listening, connecting, connected, closed;
    int backlog, naccept;
    struct list acceptq, accept_link;
    u64 rcvtimeo, sndtimeo;
    // Unix
    struct sock *peer;
    struct ucred cred, peercred;
    struct sockaddr_un name, peername;
    u32 namelen, peernamelen;
    struct inode *bound;
    bool binding;
    struct list ulink;
    struct file *file;   // while it is open; for unix_collect():
    struct list olink;   // all open ones
    struct sock *queue;  // to be looked at
    int held;            // references that do not come from another queue
    bool reached;
    // IPv4
    u32 laddr, raddr;
    u16 lport, rport;
    bool reuse, broadcast, nodelay, keepalive;
    struct list ilink;
    struct tcp *tcp;
};

struct msg {
    struct iovec *iov;
    int niov;
    size_t len;
    void *name;
    u32 namelen;
    void *control;
    size_t controllen;
    int flags;
    u64 deadline;
    bool nonblock;
};

struct sock *sock_new(int family, int type, int proto);
void sock_put(struct sock *s);
struct file *sock_file(struct sock *s, int flags);
struct skb *skb_new(u32 len);
void skb_free(struct skb *b);
int iov_in(void *dst, const struct msg *m, size_t off, size_t n);
int iov_out(const struct msg *m, size_t off, const void *src, size_t n);
long sock_wait(struct sock *s, bool (*ready)(struct sock *), struct msg *m);  // 0, -EAGAIN, -ERESTARTSYS
long recv_wait(
    struct sock *s, bool (*ready)(struct sock *), struct msg *m);  // the same for the reader whose turn it is

int inet_bind(struct sock *s, const struct sockaddr_in *a);
int inet_connect(struct sock *s, const struct sockaddr_in *a, struct msg *m);
int inet_listen(struct sock *s);
long inet_sendmsg(struct sock *s, struct msg *m);
long inet_recvmsg(struct sock *s, struct msg *m);
u32 inet_poll(struct sock *s);
int inet_shutdown(struct sock *s, int how);
void inet_release(struct sock *s);
void inet_name(struct sock *s, struct sockaddr_in *a, bool peer);
long inet_ioctl(struct sock *s, u32 cmd, u64 arg);
