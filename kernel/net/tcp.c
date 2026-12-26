// SPDX-License-Identifier: GPL-3.0-or-later
// TCP: window scaling, SACK blocks for the receiver side, NewReno congestion control, delayed ACKs, zero-window probes.
#include "inet.h"

enum { CLOSED, LISTEN, SYN_SENT, SYN_RCVD, ESTAB, FIN1, FIN2, CLOSE_WAIT, CLOSING, LAST_ACK, TIME_WAIT };
enum { F_FIN = 1, F_SYN = 2, F_RST = 4, F_PSH = 8, F_ACK = 16 };

struct tcp {
    struct sock *s, *listener;
    struct list link;
    int st;
    bool orphan;
    u32 iss, una, nxt, max, wnd, wl1, wl2;  // send side
    u32 irs, rnxt, radv;                    // receive side; radv: right edge of the window we advertised
    u8 sws, rws;
    bool ws_ok, sack_ok;
    u32 mss, our_mss;
    // ring of unacknowledged and unsent bytes, first byte = una
    u8 *buf;
    u32 cap, head, len;
    bool fin_q, fin_sent, fin_rcvd, fin_pend;
    u32 fin_seq;
    u32 cwnd, ssthresh, dup, recover;
    bool recovery;
    u64 srtt, rttvar, rto, rtt_at;
    u32 rtt_seq;
    u64 rexmit_at, ack_at, die_at;
    int tries, unacked;
    struct list ooo;
    u32 ooo_bytes;
};

static struct list conns = LIST_INIT(conns);
#define LT(a, b) ((s32)((a) - (b)) < 0)
#define LE(a, b) ((s32)((a) - (b)) <= 0)
#define SEC      NSEC_PER_SEC
#define MS       NSEC_PER_MSEC
int tcp_state(struct sock *s) { return s->listening ? LISTEN : s->tcp ? s->tcp->st : CLOSED; }

static struct tcp *tcp_alloc(struct sock *s, struct netdev *nd) {
    struct tcp *t = kzalloc(sizeof(*t));
    if (!t) return NULL;
    t->cap = total_pages > 512 * 1024 ? 256 * KB : 64 * KB;
    if (!(t->buf = kmalloc(t->cap))) {
        kfree(t);
        return NULL;
    }
    t->s = s;
    t->our_mss = nd->mtu - 40;
    t->mss = 536;
    t->rws = 5;
    t->rto = SEC;
    t->ssthresh = ~0u >> 1;
    t->wnd = 1;
    list_init(&t->ooo);
    random_bytes(&t->iss, 4);
    t->una = t->nxt = t->max = t->iss;
    s->rx_max = MAX(s->rx_max, (u32)(total_pages > 256 * 1024 ? 1 * MB : 384 * KB));
    s->tcp = t;
    s->refs++;
    list_add_tail(&conns, &t->link);
    return t;
}

static void tcp_free(struct sock *s) {
    struct tcp *t = s->tcp;
    if (t) {
        kfree(t->buf);
        kfree(t);
        s->tcp = NULL;
    }
}

static void done(struct sock *s, int err) {
    struct tcp *t = s->tcp;
    struct skb *b, *n;
    if (t->st == CLOSED) return;
    t->st = CLOSED;
    if (err) s->err = err;
    s->connecting = false;
    list_for_each_safe(b, n, &t->ooo, link) {
        list_del(&b->link);
        skb_free(b);
    }
    list_del(&t->link);
    list_del(&s->ilink);
    if (t->listener) {
        sock_put(t->listener);
        t->listener = NULL;
    }
    if (t->orphan || s->refs == 1) tcp_free(s);
    wake_all(&s->wq);
    sock_put(s);
}

// ---- output -------------------------------------------------------------------------------------
static u32 space(struct sock *s) {
    u32 u = s->rx_bytes + s->tcp->ooo_bytes;
    return u >= s->rx_max ? 0 : s->rx_max - u;
}

static void segment(struct netdev *nd, u32 src, u32 dst, u32 hop, u8 *h, u16 sp, u16 dp, u32 seq, u32 ack, int hl,
    int flags, u16 wnd, int len) {
    h[0] = sp >> 8;
    h[1] = sp;
    h[2] = dp >> 8;
    h[3] = dp;
    *(u32 *)(h + 4) = htonl(seq);
    *(u32 *)(h + 8) = htonl(ack);
    h[12] = hl << 2;
    h[13] = flags;
    *(u16 *)(h + 14) = htons(wnd);
    *(u32 *)(h + 16) = 0;
    *(u16 *)(h + 16) = l4_csum(src, dst, 6, h, hl + len);
    ip_send(nd, src, dst, hop, 6, hl + len);
}

static void xmit(struct sock *s, u32 seq, u32 len, int flags) {
    struct tcp *t = s->tcp;
    u8 *h = ip_payload();
    int hl = 20;
    u32 src, hop;
    struct netdev *nd = route(s->raddr, &src, &hop);
    if (!nd) return;  // no route right now; the timers try again
    if (flags & F_SYN) {
        h[hl++] = 2;
        h[hl++] = 4;
        h[hl++] = t->our_mss >> 8;
        h[hl++] = t->our_mss;
        if (t->ws_ok) {
            h[hl++] = 1;
            h[hl++] = 3;
            h[hl++] = 3;
            h[hl++] = t->rws;
        }
        if (t->sack_ok) {
            h[hl++] = 1;
            h[hl++] = 1;
            h[hl++] = 4;
            h[hl++] = 2;
        }
    } else if (t->sack_ok && !list_empty(&t->ooo)) {
        struct skb *b;
        int n = 0, at = hl + 4;
        u32 l = 0, r = 0;
        list_for_each(b, &t->ooo, link) {
            if (n && b->seq == r) {
                r += b->len;
                *(u32 *)(h + at + n * 8 - 4) = htonl(r);
                continue;
            }
            if (n == 3) break;
            l = b->seq;
            r = l + b->len;
            *(u32 *)(h + at + n * 8) = htonl(l);
            *(u32 *)(h + at + n * 8 + 4) = htonl(r);
            n++;
        }
        h[hl] = h[hl + 1] = 1;
        h[hl + 2] = 5;
        h[hl + 3] = 2 + n * 8;
        hl += 4 + n * 8;
        len = MIN(len, t->mss - (hl - 20));
    }
    if (len) {
        u32 at = (t->head + (seq - t->una)) % t->cap, a = MIN(len, t->cap - at);
        memcpy(h + hl, t->buf + at, a);
        memcpy(h + hl + a, t->buf, len - a);
    }
    u32 w = space(s);
    u8 sh = flags & F_SYN ? 0 : t->rws;
    if (w < t->our_mss) w = 0;
    if (LT(t->rnxt + w, t->radv)) w = t->radv - t->rnxt;  // never take back what was offered
    w = MIN(w >> sh, 65535u);
    if (flags & F_ACK) {
        t->radv = t->rnxt + (w << sh);
        t->ack_at = 0;
        t->unacked = 0;
    }
    segment(nd, s->laddr, s->raddr, hop, h, s->lport, s->rport, seq, flags & F_ACK ? t->rnxt : 0, hl, flags, w, len);
}

static void ack_now(struct sock *s) { xmit(s, s->tcp->nxt, 0, F_ACK); }

static void arm(struct tcp *t, u64 at) {
    t->rexmit_at = at;
    net_arm(at);
}

static void push(struct sock *s) {
    struct tcp *t = s->tcp;
    if (t->st != ESTAB && t->st != CLOSE_WAIT && t->st != FIN1 && t->st != LAST_ACK && t->st != CLOSING) return;
    while (!t->fin_sent) {
        u32 fly = t->nxt - t->una, w = MIN(t->wnd, t->cwnd), unsent = t->len - fly, can = w > fly ? w - fly : 0,
            n = MIN(MIN(unsent, can), t->mss);
        if (n < t->mss && fly && ((n < unsent) || (!s->nodelay && !t->fin_q))) break;  // avoid silly windows; Nagle
        if (n) {
            xmit(s, t->nxt, n, F_ACK | (n == unsent ? F_PSH : 0));
            if (!t->rtt_at) {
                t->rtt_at = now_ns();
                t->rtt_seq = t->nxt + n;
            }
            t->nxt += n;
        } else if (t->fin_q && !unsent) {
            xmit(s, t->nxt, 0, F_ACK | F_FIN);
            t->nxt++;
            t->fin_sent = true;
        } else break;
        if (LT(t->max, t->nxt)) t->max = t->nxt;
        if (!t->rexmit_at) arm(t, now_ns() + t->rto);
    }
    if (!t->rexmit_at && t->len && t->nxt == t->una) arm(t, now_ns() + t->rto);  // closed window: probe it
}

static void reset_reply(const u8 *ip, const u8 *p, int len) {  // answers a segment nobody wants
    u32 src, dst, hop, me;
    memcpy(&src, ip + 12, 4);
    memcpy(&dst, ip + 16, 4);
    struct netdev *nd = route(src, &me, &hop);
    if (!nd || (p[13] & F_RST)) return;
    u32 seq = ntohl(*(u32 *)(p + 4)), ack = ntohl(*(u32 *)(p + 8));
    int fl = p[13];
    u32 l = len + !!(fl & F_SYN) + !!(fl & F_FIN);
    segment(nd, dst, src, hop, ip_payload(), p[2] << 8 | p[3], p[0] << 8 | p[1], fl & F_ACK ? ack : 0,
        fl & F_ACK ? 0 : seq + l, 20, fl & F_ACK ? F_RST : F_RST | F_ACK, 0, 0);
}

static void abort_conn(struct sock *s, int err) {
    struct tcp *t = s->tcp;
    if (t->st >= SYN_RCVD && t->st != TIME_WAIT) xmit(s, t->nxt, 0, F_RST | F_ACK);
    done(s, err);
}

// ---- input --------------------------------------------------------------------------------------
static void options(struct tcp *t, const u8 *p, int hl) {
    bool ws = false, sack = false;
    u32 mss = 536;
    for (int i = 20; i < hl && p[i];) {
        if (p[i] == 1) {
            i++;
            continue;
        }
        if (i + 1 >= hl || p[i + 1] < 2 || i + p[i + 1] > hl) break;
        if (p[i] == 2 && p[i + 1] == 4) mss = p[i + 2] << 8 | p[i + 3];
        if (p[i] == 3 && p[i + 1] == 3) {
            ws = true;
            t->sws = MIN(p[i + 2], (u8)14);
        }
        if (p[i] == 4) sack = true;
        i += p[i + 1];
    }
    t->ws_ok = ws;
    t->sack_ok = sack;
    if (!ws) t->sws = t->rws = 0;
    t->mss = MAX(MIN(mss, t->our_mss), 64u);
    t->cwnd = 10 * t->mss;
}

static void time_wait(struct sock *s) {
    struct tcp *t = s->tcp;
    t->st = TIME_WAIT;
    t->rexmit_at = 0;
    t->die_at = now_ns() + 10 * SEC;
    net_arm(t->die_at);
    wake_all(&s->wq);
}

static void established(struct sock *s) {
    struct tcp *t = s->tcp;
    t->st = ESTAB;
    t->rexmit_at = 0;
    t->tries = 0;
    t->rto = SEC;
    s->connected = true;
    s->connecting = false;
    if (t->listener) {
        struct sock *l = t->listener;
        t->listener = NULL;
        if (!l->listening || l->closed) {
            sock_put(l);
            abort_conn(s, 0);
            return;
        }
        s->refs++;
        list_add_tail(&l->acceptq, &s->accept_link);
        l->naccept++;
        wake_all(&l->wq);
        sock_put(l);
    }
    wake_all(&s->wq);
}

static void rtt_sample(struct tcp *t, u64 r) {
    if (!t->srtt) {
        t->srtt = r;
        t->rttvar = r / 2;
    } else {
        u64 d = r > t->srtt ? r - t->srtt : t->srtt - r;
        t->rttvar += (s64)(d - t->rttvar) / 4;
        t->srtt += (s64)(r - t->srtt) / 8;
    }
    t->rto = MAX(MIN(t->srtt + 4 * t->rttvar, 60 * SEC), 200 * MS);
}

static bool process_ack(struct sock *s, u32 seq, u32 ack, u32 wnd, int len) {  // false: the socket is gone
    struct tcp *t = s->tcp;
    if (LT(t->max, ack)) {
        ack_now(s);
        return true;
    }
    u32 oldwnd = t->wnd;
    if (LT(t->wl1, seq) || (t->wl1 == seq && LE(t->wl2, ack))) {
        t->wnd = wnd;
        t->wl1 = seq;
        t->wl2 = ack;
    }
    if (LT(t->una, ack)) {
        u32 n = ack - t->una, d = MIN(n, t->len);
        bool fin = t->fin_q && n > t->len;
        t->head = (t->head + d) % t->cap;
        t->len -= d;
        t->una = ack;
        if (LT(t->nxt, ack)) t->nxt = ack;
        if (fin) t->fin_sent = true;
        if (t->rtt_at && LE(t->rtt_seq, ack)) {
            rtt_sample(t, now_ns() - t->rtt_at);
            t->rtt_at = 0;
        } else if (t->srtt && t->tries) t->rto = MAX(MIN(t->srtt + 4 * t->rttvar, 60 * SEC), 200 * MS);
        t->tries = 0;
        t->dup = 0;
        if (t->recovery) {
            if (LE(t->recover, ack)) {
                t->recovery = false;
                t->cwnd = t->ssthresh;
            } else {  // next hole
                xmit(s, t->una, MIN(t->len, t->mss), F_ACK);
                t->cwnd = t->cwnd > n ? t->cwnd - n + t->mss : t->mss;
            }
        } else if (t->cwnd < t->ssthresh) t->cwnd += MIN(n, 2 * t->mss);
        else t->cwnd += MAX(t->mss * t->mss / t->cwnd, 1u);
        t->cwnd = MIN(t->cwnd, 4u << 20);
        t->rexmit_at = 0;
        if (t->nxt != t->una) arm(t, now_ns() + t->rto);
        wake_all(&s->wq);
        if (fin) {
            if (t->st == FIN1) {
                t->st = FIN2;
                if (t->orphan) {
                    t->die_at = now_ns() + 30 * SEC;
                    net_arm(t->die_at);
                }
            } else if (t->st == CLOSING) time_wait(s);
            else if (t->st == LAST_ACK) {
                done(s, 0);
                return false;
            }
        }
    } else if (ack == t->una && !len && t->wnd == oldwnd && t->nxt != t->una) {
        if (++t->dup == 3 && !t->recovery) {  // fast retransmit
            t->ssthresh = MAX((t->nxt - t->una) / 2, 2 * t->mss);
            t->recovery = true;
            t->recover = t->max;
            t->rtt_at = 0;
            if (t->len) xmit(s, t->una, MIN(t->len, t->mss), F_ACK);
            t->cwnd = t->ssthresh + 3 * t->mss;
        } else if (t->dup > 3) t->cwnd += t->mss;
    } else if (t->wnd && !oldwnd) {
        t->rexmit_at = 0;
        t->tries = 0;
    }
    push(s);
    return true;
}

static void take(struct sock *s, struct skb *b) {
    list_add_tail(&s->rx, &b->link);
    s->rx_bytes += b->len;
    s->tcp->rnxt += b->len;
}

static void receive(struct sock *s, u32 seq, const u8 *p, u32 len) {
    struct tcp *t = s->tcp;
    struct skb *b, *n;
    if (LT(seq, t->rnxt)) {
        u32 c = t->rnxt - seq;
        if (c >= len) {
            t->unacked = 2;
            return;
        }
        p += c;
        len -= c;
        seq = t->rnxt;
    }
    u32 edge = t->radv - seq;
    if ((s32)edge <= 0) return;
    len = MIN(len, edge);
    if (!(b = skb_new(len))) return;
    memcpy(b->data, p, len);
    b->seq = seq;
    if (seq == t->rnxt) {
        t->unacked++;
        take(s, b);
        while (!list_empty(&t->ooo)) {  // did that fill a hole?
            n = list_first(&t->ooo, struct skb, link);
            if (LT(t->rnxt, n->seq)) break;
            list_del(&n->link);
            t->ooo_bytes -= n->len;
            t->unacked = 2;
            u32 c = t->rnxt - n->seq;
            if (c >= n->len) {
                skb_free(n);
                continue;
            }
            n->data += c;
            n->len -= c;
            n->seq += c;
            take(s, n);
        }
        wake_all(&s->wq);
        return;
    }
    t->unacked = 2;  // tell the sender about the gap at once
    struct list *at = &t->ooo;
    list_for_each(n, &t->ooo, link) {
        if (n->seq == seq && n->len >= len) {
            skb_free(b);
            return;
        }
        if (LT(seq, n->seq)) {
            at = &n->link;
            break;
        }
    }
    list_insert(&b->link, at->prev, at);
    t->ooo_bytes += len;
}

static struct sock *find(u32 la, u16 lp, u32 ra, u16 rp) {
    struct sock *s, *l = NULL;
    list_for_each(s, &ihash[lp & 255], ilink) {
        if (s->type != SOCK_STREAM || s->lport != lp) continue;
        if (s->tcp && s->rport == rp && s->raddr == ra && s->laddr == la) return s;
        if (s->listening && (!s->laddr || s->laddr == la)) l = s;
    }
    return l;
}

static void incoming(struct sock *l, struct netdev *nd, u32 la, u32 ra, const u8 *p, int hl) {
    struct tcp *t;
    int half = 0;
    if (!fw_allows(nd, l->lport)) return;
    list_for_each(t, &conns, link) half += t->listener == l;
    if (l->naccept > l->backlog || half > 128) return;
    struct sock *s = sock_new(AF_INET, SOCK_STREAM, 6);
    if (!s) return;
    s->laddr = la;
    s->raddr = ra;
    s->lport = l->lport;
    s->rport = p[0] << 8 | p[1];
    s->cred = l->cred;
    s->nodelay = l->nodelay;
    if (!(t = tcp_alloc(s, nd))) {
        sock_put(s);
        return;
    }
    s->refs = 1;  // only the connection list for now
    t->listener = l;
    l->refs++;
    list_add(&ihash[s->lport & 255], &s->ilink);
    t->irs = ntohl(*(u32 *)(p + 4));
    t->rnxt = t->radv = t->irs + 1;
    t->wl1 = t->irs;
    t->wnd = p[14] << 8 | p[15];
    options(t, p, hl);
    t->st = SYN_RCVD;
    xmit(s, t->iss, 0, F_SYN | F_ACK);
    t->nxt = t->max = t->iss + 1;
    arm(t, now_ns() + SEC);
}

void tcp_input(struct netdev *nd, const u8 *ip, const u8 *p, int len) {
    u32 ra, la;
    memcpy(&ra, ip + 12, 4);
    memcpy(&la, ip + 16, 4);
    int hl = len >= 20 ? (p[12] >> 4) * 4 : 0, fl;
    if (hl < 20 || hl > len || l4_csum(ra, la, 6, p, len)) return;
    struct sock *s = find(la, p[2] << 8 | p[3], ra, p[0] << 8 | p[1]);
    u32 seq = ntohl(*(u32 *)(p + 4)), ack = ntohl(*(u32 *)(p + 8)), dl = len - hl;
    fl = p[13];
    if (!s) {
        if (fw_allows(nd, 0)) reset_reply(ip, p, dl);
        return;
    }
    if (s->listening) {
        if (fl & F_RST) return;
        if (fl & F_ACK) reset_reply(ip, p, dl);
        else if (fl & F_SYN) incoming(s, nd, la, ra, p, hl);
        return;
    }
    struct tcp *t = s->tcp;
    s->refs++;  // keep it while we work
    if (t->st == SYN_SENT) {
        if ((fl & F_ACK) && (LE(ack, t->iss) || LT(t->max, ack))) {
            reset_reply(ip, p, dl);
            goto out;
        }
        if (fl & F_RST) {
            if (fl & F_ACK) done(s, -ECONNREFUSED);
            goto out;
        }
        if (!(fl & F_SYN)) goto out;
        t->irs = seq;
        t->rnxt = t->radv = seq + 1;
        t->wl1 = seq;
        t->wl2 = ack;
        t->wnd = p[14] << 8 | p[15];
        options(t, p, hl);
        if (fl & F_ACK) {
            if (t->rtt_at) {
                rtt_sample(t, now_ns() - t->rtt_at);
                t->rtt_at = 0;
            }
            t->una = t->nxt = ack;
            u64 r = t->rto;
            established(s);
            if (t->srtt) t->rto = r;
            ack_now(s);
            push(s);
        } else {
            t->st = SYN_RCVD;
            xmit(s, t->iss, 0, F_SYN | F_ACK);
        }
        goto out;
    }
    u32 total = dl + !!(fl & F_SYN) + !!(fl & F_FIN), win = t->radv - t->rnxt;
    // outside the window
    if (total ? !(LT(seq, t->rnxt + MAX(win, 1u)) && LT(t->rnxt, seq + total))
              : !(LE(t->rnxt, seq) && LE(seq, t->rnxt + win))) {
        if (t->st == SYN_RCVD && (fl & F_SYN)) xmit(s, t->iss, 0, F_SYN | F_ACK);
        else if (!(fl & F_RST)) ack_now(s);
        goto out;
    }
    if (fl & F_RST) {
        if (seq == t->rnxt)
            done(s, t->st == SYN_RCVD ? -ECONNREFUSED : t->st == TIME_WAIT || t->st == LAST_ACK ? 0 : -ECONNRESET);
        else ack_now(s);
        goto out;
    }
    if (fl & F_SYN) {
        ack_now(s);
        goto out;
    }
    if (!(fl & F_ACK)) goto out;
    u32 wnd = (u32)(p[14] << 8 | p[15]) << t->sws;
    if (t->st == SYN_RCVD) {
        if (LE(ack, t->iss) || LT(t->max, ack)) {
            reset_reply(ip, p, dl);
            goto out;
        }
        t->una = ack;
        t->wnd = wnd;
        t->wl1 = seq;
        t->wl2 = ack;
        established(s);
        if (!s->tcp || t->st != ESTAB) goto out;
    }
    if (!process_ack(s, seq, ack, wnd, dl)) goto out;
    if (dl && (t->st == ESTAB || t->st == FIN1 || t->st == FIN2)) {
        // nobody is left to read this
        if (t->orphan) {
            abort_conn(s, 0);
            goto out;
        }
        if (s->rd_shut) {
            if (LT(t->rnxt, seq + dl)) t->rnxt = seq + dl;
            t->unacked = 2;
        } else receive(s, seq, p + hl, dl);
    }
    if (fl & F_FIN) {
        t->fin_pend = true;
        t->fin_seq = seq + dl;
        t->unacked = 2;
    }
    if (t->fin_pend && !t->fin_rcvd && t->rnxt == t->fin_seq) {
        t->rnxt++;
        t->fin_rcvd = true;
        ack_now(s);
        if (t->st == ESTAB) t->st = CLOSE_WAIT;
        else if (t->st == FIN1) t->st = CLOSING;
        else if (t->st == FIN2) time_wait(s);
        wake_all(&s->wq);
    } else if (t->unacked >= 2) ack_now(s);
    else if (t->unacked && !t->ack_at) {
        t->ack_at = now_ns() + 30 * MS;
        net_arm(t->ack_at);
    }

out:
    sock_put(s);
}

void tcp_icmp(struct sock *s, int code, int mtu) {
    struct tcp *t = s->tcp;
    if (code == 4 && mtu >= 576 && (u32)mtu - 40 < t->mss) {
        t->mss = mtu - 40;
        t->nxt = t->una;
        t->fin_sent = false;
        push(s);
    } else if (t->st == SYN_SENT && code != 4) done(s, code == 3 ? -ECONNREFUSED : -EHOSTUNREACH);
}

static void timeout(struct sock *s, u64 now) {
    struct tcp *t = s->tcp;
    t->tries++;
    t->rtt_at = 0;
    if (t->st == SYN_SENT || t->st == SYN_RCVD) {
        if (t->tries > 5) {
            done(s, -ETIMEDOUT);
            return;
        }
        xmit(s, t->iss, 0, t->st == SYN_SENT ? F_SYN : F_SYN | F_ACK);
        t->rto = SEC << t->tries;
        t->rexmit_at = now + t->rto;
        return;
    }
    bool probe = !t->wnd && t->len;
    if (t->tries > (t->orphan ? 6 : probe ? 1000 : 12)) {
        done(s, -ETIMEDOUT);
        return;
    }
    t->rto = MIN(t->rto * 2, (probe ? 10 : 60) * SEC);
    t->rexmit_at = now + t->rto;
    if (probe) {
        xmit(s, t->una, 1, F_ACK);
        if (LT(t->max, t->una + 1)) t->max = t->una + 1;
        return;
    }
    t->ssthresh = MAX((t->nxt - t->una) / 2, 2 * t->mss);
    t->cwnd = t->mss;
    t->recovery = false;
    t->dup = 0;
    // go back to the first unacknowledged byte
    t->nxt = t->una;
    t->fin_sent = false;
    push(s);
}

u64 tcp_timers(u64 now) {
    struct tcp *t, *n;
    u64 next = ~0UL;
    list_for_each_safe(t, n, &conns, link) {
        struct sock *s = t->s;
        if (t->die_at && now >= t->die_at) {
            if (t->st == TIME_WAIT || t->st == FIN2) done(s, 0);
            else abort_conn(s, 0);
            continue;
        }
        if (t->ack_at && now >= t->ack_at) ack_now(s);
        if (t->rexmit_at && now >= t->rexmit_at) {
            s->refs++;
            timeout(s, now);
            bool gone = !s->tcp || t->st == CLOSED;
            sock_put(s);
            if (gone) continue;
        }
        if (t->die_at) next = MIN(next, t->die_at);
        if (t->ack_at) next = MIN(next, t->ack_at);
        if (t->rexmit_at) next = MIN(next, t->rexmit_at);
    }
    return next;
}

// ---- socket operations --------------------------------------------------------------------------
int tcp_listen(struct sock *s) { return s->tcp ? -EINVAL : 0; }
int tcp_connect(struct sock *s, const struct sockaddr_in *a, struct msg *m) {
    u32 src, hop, dst = a->sin_addr ? a->sin_addr : htonl(0x7f000001);
    int e;
    if (a->sin_family != AF_INET) return -EAFNOSUPPORT;
    if (s->listening) return -EINVAL;
    if (s->connected) return -EISCONN;
    if (s->connecting) {
        if (m->nonblock) return -EALREADY;
        goto wait;
    }
    if (s->tcp) {
        if (s->tcp->st != CLOSED) return -EINVAL;
        tcp_free(s);
        list_add(&ihash[s->lport & 255], &s->ilink);
    }
    struct netdev *nd = route(dst, &src, &hop);
    if (!nd) return -ENETUNREACH;
    if ((e = inet_autobind(s))) return e;
    if (!s->laddr) s->laddr = src;
    s->raddr = dst;
    s->rport = ntohs(a->sin_port);
    s->err = 0;
    struct tcp *t = tcp_alloc(s, nd);
    if (!t) return -ENOBUFS;
    t->st = SYN_SENT;
    t->ws_ok = t->sack_ok = true;
    s->connecting = true;
    t->nxt = t->max = t->iss + 1;
    t->rtt_at = now_ns();
    xmit(s, t->iss, 0, F_SYN);
    arm(t, now_ns() + SEC);
    if (m->nonblock) return -EINPROGRESS;

wait:
    e = wait_event_intr_deadline(s->wq, !s->connecting, m->deadline);
    if (e) return e == -ETIMEDOUT ? -EINPROGRESS : e;
    if (s->err) {
        e = s->err;
        s->err = 0;
        return e;
    }
    return s->connected ? 0 : -ECONNREFUSED;
}

static bool can_write(struct sock *s) {
    struct tcp *t = s->tcp;
    return s->err || !t || s->wr_shut || t->st == CLOSED ||
        ((t->st == ESTAB || t->st == CLOSE_WAIT) && t->len < t->cap);
}

long tcp_sendmsg(struct sock *s, struct msg *m) {
    size_t at = 0;
    long e = 0;
    u8 *tmp;
    if (!s->tcp && !s->connected) return -ENOTCONN;
    if (!(tmp = kmalloc(MIN(m->len, 16 * KB) + 1))) return -ENOBUFS;
    s->refs++;
    while (at < m->len) {
        if ((e = sock_wait(s, can_write, m))) break;
        struct tcp *t = s->tcp;
        if (s->err) {
            e = s->err;
            if (!at) s->err = 0;
            break;
        }
        if (s->wr_shut || !t || t->st == CLOSED) {
            e = -EPIPE;
            break;
        }
        u32 n = MIN(MIN((size_t)(t->cap - t->len), m->len - at), 16 * KB);
        if ((e = iov_in(tmp, m, at, n))) break;
        if (s->tcp != t || (t->st != ESTAB && t->st != CLOSE_WAIT)) continue;  // things changed during the copy
        n = MIN(n, t->cap - t->len);
        u32 w = (t->head + t->len) % t->cap, a = MIN(n, t->cap - w);
        memcpy(t->buf + w, tmp, a);
        memcpy(t->buf, tmp + a, n - a);
        t->len += n;
        at += n;
        push(s);
    }
    kfree(tmp);
    sock_put(s);
    if (e == -EPIPE && !at && !(m->flags & MSG_NOSIGNAL)) send_signal_thread(current, SIGPIPE, NULL);
    return at ? (long)at : e;
}

static bool can_read(struct sock *s) {
    struct tcp *t = s->tcp;
    return !list_empty(&s->rx) || s->err || s->rd_shut || !t || t->fin_rcvd || t->st == CLOSED;
}

long tcp_recvmsg(struct sock *s, struct msg *m) {
    size_t at = 0;
    long e = 0;
    if (!s->tcp && !s->connected) return -ENOTCONN;
    s->refs++;
    while (at < m->len) {
        if (list_empty(&s->rx)) {
            if (at && !(m->flags & MSG_WAITALL)) break;
            if ((e = recv_wait(s, can_read, m))) break;
            if (list_empty(&s->rx)) {
                if (s->err && !at) {
                    e = s->err;
                    s->err = 0;
                }
                break;
            }
        }
        if (m->flags & MSG_PEEK) {
            struct skb *b;
            list_for_each(b, &s->rx, link) {
                u32 n = MIN((size_t)b->len, m->len - at);
                if (!n) break;
                if (iov_out(m, at, b->data, n)) {
                    e = -EFAULT;
                    break;
                }
                at += n;
            }
            break;
        }
        struct skb *b = list_first(&s->rx, struct skb, link);
        u32 n = MIN((size_t)b->len, m->len - at);
        list_del(&b->link);  // the copy may sleep: take it off the queue first
        e = iov_out(m, at, b->data, n);
        if (e) {
            list_add(&s->rx, &b->link);
            break;
        }
        s->rx_bytes -= n;
        at += n;
        b->data += n;
        b->len -= n;
        if (b->len) list_add(&s->rx, &b->link);
        else skb_free(b);
    }
    struct tcp *t = s->tcp;
    if (at && t && (t->st == ESTAB || t->st == FIN1 || t->st == FIN2)) {
        u32 sp = space(s), adv = t->radv - t->rnxt;
        if (sp > adv && (sp - adv >= s->rx_max / 4 || (adv < t->our_mss && sp >= t->our_mss))) ack_now(s);
    }
    sock_put(s);
    m->namelen = 0;
    m->controllen = 0;
    m->flags = 0;
    return at ? (long)at : e;
}

u32 tcp_poll(struct sock *s) {
    struct tcp *t = s->tcp;
    u32 r = s->err ? POLLERR : 0;
    if (s->listening) return list_empty(&s->acceptq) ? 0 : POLLIN | POLLRDNORM;
    if (!t) return POLLOUT | POLLHUP;
    if (t->st == SYN_SENT || t->st == SYN_RCVD) return r;
    if (!list_empty(&s->rx) || t->fin_rcvd || s->rd_shut || t->st == CLOSED) r |= POLLIN | POLLRDNORM;
    if (t->fin_rcvd || t->st == CLOSED) r |= POLLRDHUP;
    if (t->st == CLOSED || (t->fin_rcvd && s->wr_shut)) r |= POLLHUP;
    if (t->st == CLOSED || s->wr_shut || ((t->st == ESTAB || t->st == CLOSE_WAIT) && t->cap - t->len >= t->cap / 4))
        r |= POLLOUT | POLLWRNORM;
    return r;
}

int tcp_shutdown(struct sock *s, int how) {
    struct tcp *t = s->tcp;
    if (!t || t->st == CLOSED) return -ENOTCONN;
    if (how == 0 || t->fin_q) return 0;
    if (t->st == ESTAB) t->st = FIN1;
    else if (t->st == CLOSE_WAIT) t->st = LAST_ACK;
    else return 0;
    t->fin_q = true;
    push(s);
    return 0;
}

void tcp_release(struct sock *s) {
    struct tcp *t = s->tcp;
    struct sock *c, *n;
    struct tcp *h, *hn;
    if (s->listening) {
        list_del(&s->ilink);
        s->listening = false;
        list_for_each_safe(h, hn, &conns, link) if (h->listener == s) abort_conn(h->s, 0);
        list_for_each_safe(c, n, &s->acceptq, accept_link) {
            list_del(&c->accept_link);
            s->naccept--;
            if (c->tcp) {
                c->tcp->orphan = true;
                if (c->tcp->st != CLOSED) abort_conn(c, 0);
                else tcp_free(c);
            }
            sock_put(c);
        }
        return;
    }
    if (!t) {
        list_del(&s->ilink);
        return;
    }
    t->orphan = true;
    if (t->st == CLOSED) {
        tcp_free(s);
        return;
    }
    if (t->st == SYN_SENT) {
        done(s, 0);
        return;
    }
    // unread data: the peer should know
    if (!list_empty(&s->rx) && t->st != TIME_WAIT) {
        abort_conn(s, 0);
        return;
    }
    if (!t->die_at) {
        t->die_at = now_ns() + 60 * SEC;
        net_arm(t->die_at);
    }
    tcp_shutdown(s, 1);
}
