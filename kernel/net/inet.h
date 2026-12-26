// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "net.h"
#define htons(x)    __builtin_bswap16(x)
#define ntohs(x)    __builtin_bswap16(x)
#define htonl(x)    __builtin_bswap32(x)
#define ntohl(x)    __builtin_bswap32(x)
#define FALLTHROUGH __attribute__((fallthrough))
extern struct list ihash[256];  // IPv4 sockets by local port
u32 csum_add(const void *p, int n, u32 sum);
u16 csum_fold(u32 s);
u16 l4_csum(u32 src, u32 dst, u8 proto, const void *p, int n);
struct netdev *route(u32 dst, u32 *src, u32 *hop);
u8 *ip_payload(void);
int ip_send(struct netdev *nd, u32 src, u32 dst, u32 hop, u8 proto, int len);
int inet_autobind(struct sock *s);
bool fw_allows(struct netdev *nd, u16 port);
void net_arm(u64 when);
void tcp_input(struct netdev *nd, const u8 *ip, const u8 *p, int len);
void tcp_icmp(struct sock *s, int code, int mtu);
u64 tcp_timers(u64 now);
int tcp_connect(struct sock *s, const struct sockaddr_in *a, struct msg *m);
int tcp_listen(struct sock *s);
long tcp_sendmsg(struct sock *s, struct msg *m);
long tcp_recvmsg(struct sock *s, struct msg *m);
u32 tcp_poll(struct sock *s);
int tcp_shutdown(struct sock *s, int how);
void tcp_release(struct sock *s);
int tcp_state(struct sock *s);
