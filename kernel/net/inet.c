// SPDX-License-Identifier: GPL-3.0-or-later
// IPv4: devices and routing, ARP, ICMP, UDP, DHCP client, inbound firewall. TCP lives in tcp.c.
#include "inet.h"

struct netdev *netdevs;
static struct netdev *volatile polling;  // the driver the network thread is inside of
struct list ihash[256];
static struct waitq net_wq = { LIST_INIT(net_wq.head) }, cfg_wq = { LIST_INIT(cfg_wq.head) },
                    ping_wq = { LIST_INIT(ping_wq.head) };
static volatile bool net_work;
static u64 net_next;  // when the network thread plans to wake up by itself
static u32 cfg_gen = 1, loss;
static struct vx_firewall fw = { .enabled = 1 };
static u8 frame[17000] __aligned(16);  // the packet being built; nothing sleeps while it is in use
static struct list loq = LIST_INIT(loq);
static u32 lobytes;

static struct {
    u16 id, seq;
    bool done;
    u64 at;
} ping;

void netdev_kick(void) {
    net_work = true;
    wake_all(&net_wq);
}

void net_arm(u64 when) {
    if (when < net_next) netdev_kick();
}

static void cfg_changed(void) {
    cfg_gen++;
    wake_all(&cfg_wq);
    hotplug_notify(HP_NET);
}

u32 csum_add(const void *p, int n, u32 sum) {
    const u8 *b = p;
    u64 s = sum;
    while (n >= 8) {
        u64 v;
        memcpy(&v, b, 8);
        s += v & 0xffffffff;
        s += v >> 32;
        b += 8;
        n -= 8;
    }
    while (n >= 2) {
        u16 v;
        memcpy(&v, b, 2);
        s += v;
        b += 2;
        n -= 2;
    }
    if (n) s += *b;
    while (s >> 32) s = (s & 0xffffffff) + (s >> 32);
    s = (s & 0xffff) + (s >> 16);
    s = (s & 0xffff) + (s >> 16);
    return s;
}

u16 csum_fold(u32 s) {
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    return ~s;
}

u16 l4_csum(u32 src, u32 dst, u8 proto, const void *p, int n) {
    struct {
        u32 s, d;
        u8 z, p;
        u16 l;
    } __packed ph = { src, dst, 0, proto, htons(n) };
    return csum_fold(csum_add(p, n, csum_add(&ph, 12, 0)));
}

// ---- devices and routes -------------------------------------------------------------------------
struct dhcp {
    int state, tries;
    u32 xid, offer, server;
    u64 next, renew, expire;
    bool link;
};

enum { D_OFF, D_DISCOVER, D_REQUEST, D_BOUND, D_RENEW };

static int lo_send(struct netdev *nd, const void *f, int len) {
    if (lobytes > 4 * MB) return -ENOBUFS;
    struct skb *b = skb_new(len);
    (void)nd;
    if (!b) return -ENOBUFS;
    memcpy(b->data, f, len);
    list_add_tail(&loq, &b->link);
    lobytes += len;
    netdev_kick();
    return 0;
}

static struct netdev lo = {
    .name = "lo", .driver = "loopback", .link = true, .up = true, .mtu = 16000, .send = lo_send
};

struct netdev *route(u32 dst, u32 *src, u32 *hop) {
    struct netdev *n, *best = NULL;
    *hop = dst;
    if ((dst & 0xff) == 127) {
        *src = htonl(0x7f000001);
        return &lo;
    }
    for (n = netdevs; n; n = n->next)
        if (n->ip && n->ip == dst) {
            *src = dst;
            return &lo;
        }
    for (n = netdevs; n; n = n->next)
        if (n != &lo && n->up && n->link && n->ip) {
            if (dst == 0xffffffff || !((dst ^ n->ip) & n->mask)) {
                *src = n->ip;
                return n;
            }
            if (n->gateway && !best) best = n;
        }
    if (best) {
        *src = best->ip;
        *hop = best->gateway;
    }
    return best;
}

void netdev_register(struct netdev *nd) {
    struct netdev **p = &netdevs;
    struct dhcp *d = kzalloc(sizeof(*d));
    nd->np = d;
    if (!nd->mtu) nd->mtu = 1500;
    if (nd != &lo) {
        nd->up = nd->dhcp = true;
        kprintf("net: %s: %s, %02x:%02x:%02x:%02x:%02x:%02x\n", nd->name, nd->driver, nd->mac[0], nd->mac[1],
            nd->mac[2], nd->mac[3], nd->mac[4], nd->mac[5]);
    }
    nd->next = NULL;
    while (*p) p = &(*p)->next;
    *p = nd;
    cfg_changed();
    netdev_kick();
}

static void arp_forget(struct netdev *nd);

void netdev_unregister(struct netdev *nd) {
    while (polling == nd) ksleep_ms(1);
    struct netdev **p = &netdevs;
    while (*p && *p != nd) p = &(*p)->next;
    if (*p) *p = nd->next;
    kfree(nd->np);
    nd->np = NULL;
    arp_forget(nd);
    cfg_changed();
}

// ---- ARP ----------------------------------------------------------------------------------------
static struct arp {
    u32 ip;
    u8 mac[6];
    bool ok;
    int tries, nq;
    u64 next, used;
    struct netdev *nd;
    struct skb *q[4];
} arps[64];

static void arp_forget(struct netdev *nd) {
    for (int i = 0; i < 64; i++)
        if (arps[i].nd == nd) {
            for (int k = 0; k < arps[i].nq; k++) skb_free(arps[i].q[k]);
            memset(&arps[i], 0, sizeof(arps[i]));
        }
}

// f has 14 free bytes in front of the payload
static void eth_send(struct netdev *nd, const u8 *dmac, u16 type, u8 *f, int len) {
    memcpy(f, dmac, 6);
    memcpy(f + 6, nd->mac, 6);
    f[12] = type >> 8;
    f[13] = type;
    nd->tx_bytes += len + 14;
    nd->send(nd, f, len + 14);
}

static void arp_tx(struct netdev *nd, int op, const u8 *tmac, u32 tip, u32 sip) {
    static u8 f[14 + 46];
    static const u8 bc[6] = { 255, 255, 255, 255, 255, 255 };
    u8 *a = f + 14;
    memset(f, 0, sizeof(f));
    a[1] = 1;
    a[2] = 8;
    a[4] = 6;
    a[5] = 4;
    a[7] = op;
    memcpy(a + 8, nd->mac, 6);
    memcpy(a + 14, &sip, 4);
    if (tmac) memcpy(a + 18, tmac, 6);
    memcpy(a + 24, &tip, 4);
    eth_send(nd, tmac ? tmac : bc, 0x0806, f, 46);
}

static struct arp *arp_get(u32 ip) {
    struct arp *old = &arps[0];
    for (int i = 0; i < 64; i++) {
        if (arps[i].ip == ip) return &arps[i];
        if (arps[i].used < old->used) old = &arps[i];
    }
    for (int i = 0; i < old->nq; i++) skb_free(old->q[i]);
    memset(old, 0, sizeof(*old));
    old->ip = ip;
    return old;
}

static void arp_learn(struct netdev *nd, u32 ip, const u8 *mac, bool create) {
    struct arp *a = NULL;
    for (int i = 0; i < 64; i++)
        if (arps[i].ip == ip) a = &arps[i];
    if (!a) {
        if (!create || !ip) return;
        a = arp_get(ip);
    }
    memcpy(a->mac, mac, 6);
    a->ok = true;
    a->nd = nd;
    a->tries = 0;
    a->used = now_ns();
    a->next = now_ns() + 300 * NSEC_PER_SEC;
    int n = a->nq;
    a->nq = 0;
    for (int i = 0; i < n; i++) {
        eth_send(nd, mac, 0x0800, a->q[i]->data, a->q[i]->len - 14);
        skb_free(a->q[i]);
    }
}

static void arp_input(struct netdev *nd, const u8 *a, int len) {
    u32 sip, tip;
    if (len < 28 || a[4] != 6 || a[5] != 4) return;
    memcpy(&sip, a + 14, 4);
    memcpy(&tip, a + 24, 4);
    bool mine = nd->ip && tip == nd->ip;
    arp_learn(nd, sip, a + 8, mine);
    if (a[7] == 1 && mine) arp_tx(nd, 2, a + 8, sip, nd->ip);
}

static u64 arp_timers(u64 now) {
    u64 next = now + 60 * NSEC_PER_SEC;
    for (int i = 0; i < 64; i++) {
        struct arp *a = &arps[i];
        if (!a->ip || !a->nd) continue;
        if (now >= a->next) {
            if (a->tries >= 4 || (a->ok && now - a->used > 600 * NSEC_PER_SEC)) {
                for (int k = 0; k < a->nq; k++) skb_free(a->q[k]);
                memset(a, 0, sizeof(*a));
                continue;
            }
            arp_tx(a->nd, 1, NULL, a->ip, a->nd->ip);
            a->tries++;
            a->next = now + NSEC_PER_SEC;
        }
        next = MIN(next, a->next);
    }
    return next;
}

// ---- IP output ----------------------------------------------------------------------------------
u8 *ip_payload(void) { return frame + 34; }  // transport header and data go here

int ip_send(struct netdev *nd, u32 src, u32 dst, u32 hop, u8 proto, int len) {
    static u16 id;
    u8 *h = frame + 14;
    static const u8 bc[6] = { 255, 255, 255, 255, 255, 255 };
    if (len + 20 > nd->mtu) return -EMSGSIZE;
    h[0] = 0x45;
    h[1] = 0;
    *(u16 *)(h + 2) = htons(len + 20);
    *(u16 *)(h + 4) = htons(id++);
    *(u16 *)(h + 6) = htons(0x4000);
    h[8] = 64;
    h[9] = proto;
    *(u16 *)(h + 10) = 0;
    memcpy(h + 12, &src, 4);
    memcpy(h + 16, &dst, 4);
    *(u16 *)(h + 10) = csum_fold(csum_add(h, 20, 0));
    if (nd == &lo) {
        eth_send(nd, nd->mac, 0x0800, frame, len + 20);
        return 0;
    }
    if (dst == 0xffffffff || (nd->mask && (dst | nd->mask) == 0xffffffff)) {
        eth_send(nd, bc, 0x0800, frame, len + 20);
        return 0;
    }
    if ((dst & 0xf0) == 0xe0) {
        u8 mc[6] = { 1, 0, 0x5e, (dst >> 8) & 0x7f, dst >> 16, dst >> 24 };
        eth_send(nd, mc, 0x0800, frame, len + 20);
        return 0;
    }
    struct arp *a = arp_get(hop);
    a->used = now_ns();
    a->nd = nd;
    if (a->ok) {
        eth_send(nd, a->mac, 0x0800, frame, len + 20);
        return 0;
    }
    struct skb *b = a->nq < 4 ? skb_new(len + 34) : NULL;
    if (b) {
        memcpy(b->data, frame, len + 34);
        a->q[a->nq++] = b;
    }
    if (!a->next) {
        arp_tx(nd, 1, NULL, hop, nd->ip);
        a->next = now_ns() + NSEC_PER_SEC;
        a->tries = 1;
        net_arm(a->next);
    }
    return 0;
}

// ---- ICMP ---------------------------------------------------------------------------------------
static void icmp_unreachable(struct netdev *nd, const u8 *ip, int code) {
    u8 *p = ip_payload();
    u32 src, dst, hop;
    memcpy(&dst, ip + 12, 4);
    struct netdev *out = route(dst, &src, &hop);
    if (!out || (nd != &lo && fw.enabled)) return;
    memset(p, 0, 8);
    p[0] = 3;
    p[1] = code;
    memcpy(p + 8, ip, 28);
    *(u16 *)(p + 2) = csum_fold(csum_add(p, 36, 0));
    ip_send(out, src, dst, hop, 1, 36);
}

static void icmp_input(const u8 *ip, const u8 *p, int len) {
    u32 src, me, hop;
    memcpy(&src, ip + 12, 4);
    if (len < 8 || csum_fold(csum_add(p, len, 0))) return;
    if (p[0] == 8 && len <= 1480) {
        struct netdev *out = route(src, &me, &hop);
        if (!out) return;
        u8 *q = ip_payload();
        memcpy(q, p, len);
        q[0] = 0;
        *(u16 *)(q + 2) = 0;
        *(u16 *)(q + 2) = csum_fold(csum_add(q, len, 0));
        memcpy(&me, ip + 16, 4);
        ip_send(out, me, src, hop, 1, len);
    } else if (p[0] == 0) {
        u16 id, seq;
        memcpy(&id, p + 4, 2);
        memcpy(&seq, p + 6, 2);
        if (id == ping.id && seq == ping.seq && !ping.done) {
            ping.done = true;
            ping.at = now_ns();
            wake_all(&ping_wq);
        }
    } else if (p[0] == 3 && len >= 36) {  // about a packet of ours
        const u8 *o = p + 8, *t = o + (o[0] & 15) * 4;
        u32 dst;
        u16 sp, dp;
        struct sock *s;
        if (t + 4 > p + len) return;
        memcpy(&dst, o + 16, 4);
        sp = t[0] << 8 | t[1];
        dp = t[2] << 8 | t[3];
        list_for_each(s, &ihash[sp & 255], ilink) if (s->lport == sp && s->rport == dp && s->raddr == dst) {
            if (o[9] == 17 && s->type == SOCK_DGRAM) {
                s->err = p[1] == 3 ? -ECONNREFUSED : -EHOSTUNREACH;
                wake_all(&s->wq);
                return;
            }
            if (o[9] == 6 && s->tcp) {
                tcp_icmp(s, p[1], p[6] << 8 | p[7]);
                return;
            }
        }
    }
}

// ---- UDP ----------------------------------------------------------------------------------------
static bool fw_open(u16 port) {
    if (!fw.enabled) return true;
    for (u32 i = 0; i < fw.nports && i < 32; i++)
        if (fw.ports[i] == port) return true;
    return false;
}

bool fw_allows(struct netdev *nd, u16 port) {
    if (nd == &lo || fw_open(port)) return true;
    fw.dropped++;
    return false;
}

static void dhcp_input(struct netdev *nd, const u8 *p, int len);

static void udp_input(struct netdev *nd, const u8 *ip, const u8 *p, int len) {
    u32 src, dst;
    struct sock *s;
    bool hit = false;
    if (len < 8) return;
    int ul = p[4] << 8 | p[5];
    if (ul < 8 || ul > len) return;
    memcpy(&src, ip + 12, 4);
    memcpy(&dst, ip + 16, 4);
    if ((p[6] | p[7]) && l4_csum(src, dst, 17, p, ul)) return;
    u16 sp = p[0] << 8 | p[1], dp = p[2] << 8 | p[3];
    if (dp == 68 && sp == 67) {
        dhcp_input(nd, p + 8, ul - 8);
        return;
    }
    bool bcast = dst == 0xffffffff || (dst & 0xf0) == 0xe0 || (nd->mask && dst == (nd->ip | ~nd->mask));
    list_for_each(s, &ihash[dp & 255], ilink) {
        if (s->type != SOCK_DGRAM || s->lport != dp || (s->laddr && s->laddr != dst && !bcast) ||
            (s->rport && (s->rport != sp || s->raddr != src)))
            continue;
        hit = true;
        if (s->reuse && !s->rport && !fw_allows(nd, dp)) break;  // reuse marks an explicitly bound (service) port here
        if (s->rx_bytes + ul > s->rx_max) break;
        struct skb *b = skb_new(ul - 8);
        if (!b) break;
        memcpy(b->data, p + 8, ul - 8);
        b->from = (struct sockaddr_in){ .sin_family = AF_INET, .sin_port = htons(sp), .sin_addr = src };
        list_add_tail(&s->rx, &b->link);
        s->rx_bytes += b->len;
        wake_all(&s->wq);
        if (!bcast) break;
    }
    if (!hit && !bcast) icmp_unreachable(nd, ip, 3);
}

// ---- input --------------------------------------------------------------------------------------
void net_receive(struct netdev *nd, const void *fr, int len) {
    const u8 *f = fr, *ip = f + 14;
    if (len < 14 || !nd->up) return;
    // test option netloss=N: drops one packet in N
    if (loss) {
        u32 r;
        random_bytes(&r, 4);
        if (r % loss == 0) return;
    }
    nd->rx_bytes += len;
    u16 type = f[12] << 8 | f[13];
    len -= 14;
    if (type == 0x0806) {
        arp_input(nd, ip, len);
        return;
    }
    if (type != 0x0800 || len < 20 || (ip[0] >> 4) != 4) return;
    int hl = (ip[0] & 15) * 4, tl = ip[2] << 8 | ip[3];
    u32 dst;
    if (hl < 20 || tl < hl || tl > len || csum_fold(csum_add(ip, hl, 0))) return;
    if ((ip[6] << 8 | ip[7]) & 0x3fff) return;  // fragments are not reassembled
    memcpy(&dst, ip + 16, 4);
    bool dhcp = ip[9] == 17 && tl >= hl + 8 && (ip[hl + 2] << 8 | ip[hl + 3]) == 68;
    if (nd != &lo && !dhcp && dst != nd->ip && dst != 0xffffffff && (dst & 0xf0) != 0xe0 && dst != (nd->ip | ~nd->mask))
        return;
    if (ip[9] == 1) icmp_input(ip, ip + hl, tl - hl);
    else if (ip[9] == 17) udp_input(nd, ip, ip + hl, tl - hl);
    else if (ip[9] == 6) tcp_input(nd, ip, ip + hl, tl - hl);
}

// ---- DHCP client --------------------------------------------------------------------------------
static void dhcp_send(struct netdev *nd, int type) {
    struct dhcp *d = nd->np;
    u8 *u = ip_payload(), *p = u + 8, *o;
    bool renew = d->state == D_RENEW;
    extern char hostname[65];
    int hl = strlen(hostname);
    memset(u, 0, 8 + 300);
    p[0] = 1;
    p[1] = 1;
    p[2] = 6;
    memcpy(p + 4, &d->xid, 4);
    if (renew) memcpy(p + 12, &nd->ip, 4);
    else p[10] = 0x80;
    memcpy(p + 28, nd->mac, 6);
    p[236] = 0x63;
    p[237] = 0x82;
    p[238] = 0x53;
    p[239] = 0x63;
    o = p + 240;
    *o++ = 53;
    *o++ = 1;
    *o++ = type;
    if (type == 3 && !renew) {
        *o++ = 50;
        *o++ = 4;
        memcpy(o, &d->offer, 4);
        o += 4;
        *o++ = 54;
        *o++ = 4;
        memcpy(o, &d->server, 4);
        o += 4;
    }
    *o++ = 12;
    *o++ = hl;
    memcpy(o, hostname, hl);
    o += hl;
    *o++ = 55;
    *o++ = 5;
    *o++ = 1;
    *o++ = 3;
    *o++ = 6;
    *o++ = 51;
    *o++ = 58;
    *o++ = 255;
    int len = MAX((int)(o - p), 300) + 8;
    u[1] = 68;
    u[3] = 67;
    u[4] = len >> 8;
    u[5] = len;
    if (renew) {
        u32 src, hop;
        struct netdev *out = route(d->server, &src, &hop);
        if (out == nd) {
            ip_send(nd, nd->ip, d->server, hop, 17, len);
            return;
        }
    }
    ip_send(nd, 0, 0xffffffff, 0xffffffff, 17, len);
}

static void dhcp_input(struct netdev *nd, const u8 *p, int len) {
    struct dhcp *d = nd->np;
    int type = 0;
    u32 mask = 0, gw = 0, dns = 0, lease = 3600, t1 = 0, server = 0, ip;
    if (!d || !nd->dhcp || len < 244 || p[0] != 2 || memcmp(p + 4, &d->xid, 4) || memcmp(p + 28, nd->mac, 6)) return;
    memcpy(&ip, p + 16, 4);
    for (const u8 *o = p + 240; o < p + len && *o != 255;) {
        if (!*o) {
            o++;
            continue;
        }
        if (o + 2 > p + len || o + 2 + o[1] > p + len) break;
        int l = o[1];
        const u8 *v = o + 2;
        if (o[0] == 53 && l) type = v[0];
        if (l >= 4) switch (o[0]) {
            case 1: memcpy(&mask, v, 4); break;
            case 3: memcpy(&gw, v, 4); break;
            case 6: memcpy(&dns, v, 4); break;
            case 54: memcpy(&server, v, 4); break;
            case 51: lease = v[0] << 24 | v[1] << 16 | v[2] << 8 | v[3]; break;
            case 58: t1 = v[0] << 24 | v[1] << 16 | v[2] << 8 | v[3]; break;
            }
        o += 2 + l;
    }
    u64 now = now_ns();
    if (type == 2 && d->state == D_DISCOVER) {
        d->offer = ip;
        d->server = server;
        d->state = D_REQUEST;
        d->tries = 0;
        dhcp_send(nd, 3);
        d->next = now + 2 * NSEC_PER_SEC;
    } else if (type == 5 && (d->state == D_REQUEST || d->state == D_RENEW)) {
        bool fresh = nd->ip != ip || nd->gateway != gw || nd->dns != dns;
        nd->ip = ip;
        nd->mask = mask ? mask : htonl(0xffffff00);
        nd->gateway = gw;
        nd->dns = dns;
        lease = MAX(MIN(lease, 7u * 86400), 60u);
        if (!t1 || t1 > lease) t1 = lease / 2;
        d->state = D_BOUND;
        d->tries = 0;
        d->next = d->renew = now + t1 * NSEC_PER_SEC;
        d->expire = now + lease * NSEC_PER_SEC;
        if (fresh) {
            u8 *b = (u8 *)&ip, *g = (u8 *)&gw;
            kprintf("net: %s: address %d.%d.%d.%d, gateway %d.%d.%d.%d\n", nd->name, b[0], b[1], b[2], b[3], g[0], g[1],
                g[2], g[3]);
            arp_tx(nd, 1, NULL, ip, ip);
            cfg_changed();
        }
    } else if (type == 6 && d->state >= D_REQUEST) {
        if (d->state != D_REQUEST) {
            nd->ip = 0;
            cfg_changed();
        }
        d->state = D_DISCOVER;
        d->next = now;
        d->tries = 0;
    }
}

static u64 dhcp_timers(struct netdev *nd, u64 now) {
    struct dhcp *d = nd->np;
    if (!d || nd == &lo) return ~0UL;
    bool on = nd->up && nd->link;
    if (on != d->link) {  // cable plugged in or out
        d->link = on;
        cfg_changed();
        if (nd->dhcp) {
            d->state = on ? D_DISCOVER : D_OFF;
            d->next = now;
            d->tries = 0;
            if (!on) nd->ip = nd->gateway = 0;
        }
    }
    if (!on || !nd->dhcp || d->state == D_OFF) return ~0UL;
    if (now < d->next) return d->next;
    switch (d->state) {
    case D_DISCOVER:
        random_bytes(&d->xid, 4);
        dhcp_send(nd, 1);
        d->tries++;
        d->next = now + (d->tries < 3 ? 1 : d->tries < 8 ? 4 : 30) * NSEC_PER_SEC;
        break;
    case D_REQUEST:
        if (++d->tries > 3) {
            d->state = D_DISCOVER;
            d->next = now + NSEC_PER_SEC;
            d->tries = 0;
        } else {
            dhcp_send(nd, 3);
            d->next = now + 2 * NSEC_PER_SEC;
        }
        break;
    case D_BOUND:
        d->state = D_RENEW;
        d->tries = 0;
        random_bytes(&d->xid, 4);
        FALLTHROUGH;
    case D_RENEW:
        if (now > d->expire) {
            nd->ip = 0;
            cfg_changed();
            d->state = D_DISCOVER;
            d->next = now;
            d->tries = 0;
        } else {
            dhcp_send(nd, 3);
            d->next = now + 30 * NSEC_PER_SEC;
        }
        break;
    }
    return d->next;
}

// ---- the network thread -------------------------------------------------------------------------
static void net_thread(void *arg) {
    (void)arg;
    for (;;) {
        net_work = false;
        for (struct netdev *n = netdevs, *nx; n; n = nx) {
            if (n->poll) {
                polling = n;
                n->poll(n);
                polling = NULL;
            }
            nx = n->next;
        }
        for (int i = 0; i < 256 && !list_empty(&loq); i++) {
            struct skb *b = list_first(&loq, struct skb, link);
            list_del(&b->link);
            lobytes -= b->len;
            net_receive(&lo, b->data, b->len);
            skb_free(b);
        }
        u64 now = now_ns(), next = MIN(tcp_timers(now), arp_timers(now));
        for (struct netdev *n = netdevs; n; n = n->next) next = MIN(next, dhcp_timers(n, now));
        net_next = next;
        if (net_work || !list_empty(&loq)) {
            if (this_cpu()->need_resched) yield();
            continue;
        }
        now = now_ns();
        if (next > now) wait_event_timeout(net_wq, net_work || !list_empty(&loq), MIN(next - now, 60 * NSEC_PER_SEC));
        net_next = 0;
    }
}

void net_init(void) {
    for (int i = 0; i < 256; i++) list_init(&ihash[i]);
    char v[16];
    if (cmdline_get("netloss", v, sizeof(v))) loss = strtou64(v, NULL, 10);
    lo.ip = htonl(0x7f000001);
    lo.mask = htonl(0xff000000);
    netdev_register(&lo);
    kthread_create(net_thread, NULL, "net");
}

// ---- socket operations --------------------------------------------------------------------------
static bool port_free(struct sock *me, u16 port, u32 addr) {
    struct sock *s;
    list_for_each(s, &ihash[port & 255], ilink) {
        if (s == me || s->lport != port || s->type != me->type || (s->laddr && addr && s->laddr != addr)) continue;
        // leftovers of a server that restarted
        if (me->type == SOCK_STREAM && me->reuse && s->reuse && !s->listening) continue;
        return false;
    }
    return true;
}

static int take_port(struct sock *s, u16 port, u32 addr) {
    if (!port) {
        u16 r;
        random_bytes(&r, 2);
        for (int i = 0; i < 28000 && !port; i++) {
            u16 p = 32768 + (r + i) % 28000;
            if (port_free(s, p, addr)) port = p;
        }
        if (!port) return -EADDRINUSE;
    } else if (!port_free(s, port, addr)) return -EADDRINUSE;
    s->lport = port;
    list_del(&s->ilink);
    list_add(&ihash[port & 255], &s->ilink);
    return 0;
}

int inet_bind(struct sock *s, const struct sockaddr_in *a) {
    u16 port = ntohs(a->sin_port);
    struct netdev *n;
    bool ok = !a->sin_addr || (a->sin_addr & 0xff) == 127 || a->sin_addr == 0xffffffff || (a->sin_addr & 0xf0) == 0xe0;
    if (s->lport) return -EINVAL;
    for (n = netdevs; n; n = n->next) ok |= n->ip == a->sin_addr;
    if (!ok) return -EADDRNOTAVAIL;
    if (port && port < 1024 && !is_root()) return -EACCES;
    int e = take_port(s, port, a->sin_addr);
    if (!e) {
        s->laddr = a->sin_addr;
        if (port && s->type == SOCK_DGRAM) s->reuse = true;
    }
    return e;
}

int inet_connect(struct sock *s, const struct sockaddr_in *a, struct msg *m) {
    u32 src, hop;
    if (s->type == SOCK_STREAM) return tcp_connect(s, a, m);
    if (a->sin_family == 0) {
        s->raddr = 0;
        s->rport = 0;
        s->connected = false;
        return 0;
    }
    struct netdev *n = route(a->sin_addr, &src, &hop);
    if (!n) return -ENETUNREACH;
    if (!s->lport) {
        int e = take_port(s, 0, 0);
        if (e) return e;
    }
    if (!s->laddr) s->laddr = src;
    s->raddr = a->sin_addr;
    s->rport = ntohs(a->sin_port);
    s->connected = true;
    return 0;
}

int inet_autobind(struct sock *s) { return s->lport ? 0 : take_port(s, 0, 0); }

int inet_listen(struct sock *s) {
    int e = inet_autobind(s);
    return e ? e : tcp_listen(s);
}

static bool d_readable(struct sock *s) { return !list_empty(&s->rx) || s->err || s->rd_shut; }

long inet_sendmsg(struct sock *s, struct msg *m) {
    if (s->type == SOCK_STREAM) return tcp_sendmsg(s, m);
    struct sockaddr_in a = { .sin_addr = s->raddr, .sin_port = htons(s->rport) };
    u32 src, hop;
    int e;
    if (s->err) {
        e = s->err;
        s->err = 0;
        return e;
    }
    if (m->name) {
        if (m->namelen < 8) return -EINVAL;
        if (copy_from_user(&a, m->name, MIN(m->namelen, (u32)sizeof(a)))) return -EFAULT;
        if (a.sin_family != AF_INET) return -EAFNOSUPPORT;
    } else if (!s->connected) return -EDESTADDRREQ;
    if (m->len > 65507) return -EMSGSIZE;
    struct netdev *n = route(a.sin_addr, &src, &hop);
    if (!n) return -ENETUNREACH;
    if (a.sin_addr == 0xffffffff && !s->broadcast) return -EACCES;
    if (m->len + 28 > (size_t)n->mtu) return -EMSGSIZE;
    if ((e = inet_autobind(s))) return e;
    u8 *tmp = kmalloc(m->len + 1);  // the copy may sleep, so not into the shared frame
    if (!tmp) return -ENOBUFS;
    if ((e = iov_in(tmp, m, 0, m->len))) {
        kfree(tmp);
        return e;
    }
    u8 *u = ip_payload();
    int len = m->len + 8;
    u16 dp = ntohs(a.sin_port), c;
    if (s->laddr) src = s->laddr;
    u[0] = s->lport >> 8;
    u[1] = s->lport;
    u[2] = dp >> 8;
    u[3] = dp;
    u[4] = len >> 8;
    u[5] = len;
    u[6] = u[7] = 0;
    memcpy(u + 8, tmp, m->len);
    kfree(tmp);
    c = l4_csum(src, a.sin_addr, 17, u, len);
    if (!c) c = 0xffff;
    memcpy(u + 6, &c, 2);
    e = ip_send(n, src, a.sin_addr, hop, 17, len);
    return e ? e : (long)m->len;
}

long inet_recvmsg(struct sock *s, struct msg *m) {
    if (s->type == SOCK_STREAM) return tcp_recvmsg(s, m);
    long e = recv_wait(s, d_readable, m);
    if (e) return e;
    if (s->err) {
        e = s->err;
        s->err = 0;
        return e;
    }
    if (list_empty(&s->rx)) return 0;
    struct skb *b = list_first(&s->rx, struct skb, link);
    size_t n = MIN((size_t)b->len, m->len);
    if (iov_out(m, 0, b->data, n)) e = -EFAULT;
    if (!e && m->name) {
        if (copy_to_user(m->name, &b->from, MIN(m->namelen, (u32)sizeof(b->from)))) e = -EFAULT;
        m->namelen = sizeof(b->from);
    }
    if (!e) e = m->flags & MSG_TRUNC ? (long)b->len : (long)n;
    bool peek = m->flags & MSG_PEEK;
    m->flags = b->len > n ? MSG_TRUNC : 0;
    m->controllen = 0;
    if (!peek) {
        list_del(&b->link);
        s->rx_bytes -= b->len;
        skb_free(b);
    }
    return e;
}

u32 inet_poll(struct sock *s) {
    if (s->type == SOCK_STREAM) return tcp_poll(s);
    return POLLOUT | POLLWRNORM | (!list_empty(&s->rx) || s->rd_shut ? POLLIN | POLLRDNORM : 0) |
        (s->err ? POLLERR : 0);
}

int inet_shutdown(struct sock *s, int how) { return s->type == SOCK_STREAM ? tcp_shutdown(s, how) : 0; }

void inet_release(struct sock *s) {
    if (s->type == SOCK_STREAM) tcp_release(s);
    else list_del(&s->ilink);
}

void inet_name(struct sock *s, struct sockaddr_in *a, bool peer) {
    memset(a, 0, sizeof(*a));
    a->sin_family = AF_INET;
    a->sin_addr = peer ? s->raddr : s->laddr;
    a->sin_port = htons(peer ? s->rport : s->lport);
}

long inet_ioctl(struct sock *s, u32 cmd, u64 arg) {  // the classic interface queries, IPv4 only
    struct {
        char name[16];
        union {
            struct sockaddr_in a;
            s32 i;
            u8 raw[24];
        } u;
    } r;
    struct netdev *n;
    int i = 1;
    (void)s;
    if (cmd == 0x8912) {
        struct {
            s32 len, pad;
            u64 buf;
        } c;
        if (copy_from_user(&c, (void *)arg, sizeof(c))) return -EFAULT;
        int used = 0;
        for (n = netdevs; n; n = n->next)
            if (n->ip && (!c.buf || used + 40 <= c.len)) {
                memset(&r, 0, sizeof(r));
                strlcpy(r.name, n->name, 16);
                r.u.a.sin_family = AF_INET;
                r.u.a.sin_addr = n->ip;
                if (c.buf && copy_to_user((u8 *)c.buf + used, &r, 40)) return -EFAULT;
                used += 40;
            }
        c.len = used;
        return copy_to_user((void *)arg, &c, sizeof(c));
    }
    if (cmd < 0x8910 || cmd > 0x8940 || copy_from_user(&r, (void *)arg, 40)) return -ENOTTY;
    r.name[15] = 0;
    for (n = netdevs; n && strcmp(n->name, r.name); n = n->next) i++;
    if (!n) return -ENODEV;
    memset(&r.u, 0, sizeof(r.u));
    switch (cmd) {
    case 0x8913: r.u.i = (n->up ? 1 : 0) | (n->link ? 0x40 : 0) | (n == &lo ? 8 : 0x1002); break;
    case 0x8915:
        if (!n->ip) return -EADDRNOTAVAIL;
        r.u.a.sin_family = AF_INET;
        r.u.a.sin_addr = n->ip;
        break;
    case 0x8919:
        r.u.a.sin_family = AF_INET;
        r.u.a.sin_addr = n->ip | ~n->mask;
        break;
    case 0x891b:
        r.u.a.sin_family = AF_INET;
        r.u.a.sin_addr = n->mask;
        break;
    case 0x8921: r.u.i = n->mtu; break;
    case 0x8927:
        r.u.raw[0] = n == &lo ? 0x304 & 255 : 1;
        memcpy(r.u.raw + 2, n->mac, 6);
        break;
    case 0x8933: r.u.i = i; break;
    default: return -ENOTTY;
    }
    return copy_to_user((void *)arg, &r, 40);
}

// Network configuration for the system daemon and the desktop. a0: 0 list, 1 configure, 2 get firewall, 3 set firewall,
// 4 ping, 5 wait until the configuration changes, 6 list connections.
SYS(sys_vx_netcfg_) {
    struct netdev *n;
    int c = 0;
    // sandboxed programs learn no addresses and see no connections of others
    if (!pledged(a0 == 4 ? PL_INET : PL_ADMIN)) return -EPERM;
    switch (a0) {
    case 0:
        for (n = netdevs; n; n = n->next, c++)
            if ((u64)c < a2) {
                struct vx_netif i = { .link = n->link,
                    .up = n->up,
                    .dhcp = n->dhcp,
                    .loopback = n == &lo,
                    .mtu = n->mtu,
                    .ip = n->ip,
                    .mask = n->mask,
                    .gateway = n->gateway,
                    .dns = n->dns,
                    .rx = n->rx_bytes,
                    .tx = n->tx_bytes };
                strlcpy(i.name, n->name, 16);
                strlcpy(i.driver, n->driver, 16);
                memcpy(i.mac, n->mac, 6);
                if (copy_to_user((struct vx_netif *)a1 + c, &i, sizeof(i))) return -EFAULT;
            }
        return c;
    case 1: {
        struct vx_netset q;
        if (!is_root()) return -EPERM;
        if (copy_from_user(&q, (void *)a1, sizeof(q))) return -EFAULT;
        q.name[15] = 0;
        for (n = netdevs; n && strcmp(n->name, q.name); n = n->next);
        if (!n || n == &lo) return -ENODEV;
        struct dhcp *d = n->np;
        n->up = q.up;
        n->dhcp = q.dhcp;
        if (!q.dhcp) {
            n->ip = q.ip;
            n->mask = q.mask;
            n->gateway = q.gateway;
            n->dns = q.dns;
            if (n->up && n->link && n->ip) arp_tx(n, 1, NULL, n->ip, n->ip);
        } else {  // looks like a fresh cable: starts over
            d->link = false;
            n->ip = 0;
        }
        cfg_changed();
        netdev_kick();
        return 0;
    }
    case 2: return copy_to_user((void *)a1, &fw, sizeof(fw));
    case 3: {
        struct vx_firewall q;
        if (!is_root()) return -EPERM;
        if (copy_from_user(&q, (void *)a1, sizeof(q)) || q.nports > 32) return -EINVAL;
        q.dropped = fw.dropped;
        fw = q;
        return 0;
    }
    case 4: {
        u32 dst = a1, src, hop;
        u8 *p;
        u64 start;
        static struct mutex lock = MUTEX_INIT(lock);
        if (!(n = route(dst, &src, &hop))) return -ENETUNREACH;
        mutex_lock(&lock);
        random_bytes(&ping.id, 2);
        ping.seq++;
        ping.done = false;
        p = ip_payload();
        memset(p, 0, 64);
        p[0] = 8;
        memcpy(p + 4, &ping.id, 2);
        memcpy(p + 6, &ping.seq, 2);
        for (int i = 8; i < 64; i++) p[i] = i;
        *(u16 *)(p + 2) = csum_fold(csum_add(p, 64, 0));
        start = now_ns();
        ip_send(n, src, dst, hop, 1, 64);
        long e = wait_event_intr_deadline(ping_wq, ping.done, start + MAX(a2, 1UL) * NSEC_PER_MSEC);
        if (!e) e = (ping.at - start) / 1000;
        mutex_unlock(&lock);
        return e;
    }
    case 5: {
        long e = wait_event_intr(cfg_wq, cfg_gen != (u32)a1);
        return e ? e : (long)(cfg_gen & 0x7fffffff);
    }
    case 6: {
        struct sock *s;
        for (int h = 0; h < 256; h++) list_for_each(s, &ihash[h], ilink) if ((u64)c < a2) {
                struct vx_conn v = { s->laddr, s->raddr, s->lport, s->rport, s->type == SOCK_STREAM ? 6 : 17,
                    s->type == SOCK_STREAM ? tcp_state(s) : 0, 0 };
                if (copy_to_user((struct vx_conn *)a1 + c, &v, sizeof(v))) return -EFAULT;
                c++;
            }
        return c;
    }
    }
    return -EINVAL;
}
