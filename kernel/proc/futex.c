// SPDX-License-Identifier: GPL-3.0-or-later
// Fast user-space mutex support. The kernel lock makes "check value, then sleep" atomic against wakers.
#include "fs.h"

#define NBUCKET 256
static struct list buckets[NBUCKET];
int cmpxchg_user_raw(u32 *uaddr, u32 *expected, u32 newval);

static void init_buckets(void) {
    if (!buckets[0].next)
        for (int i = 0; i < NBUCKET; i++) list_init(&buckets[i]);
}

// Shared mappings are keyed by physical address so different processes meet; private ones by (mm, address).
static int futex_key(u64 uaddr, u64 key[2]) {
    struct mm *mm = current->proc->mm;
    if (uaddr & 3) return -EINVAL;
    struct vma *v = vma_find(mm, uaddr);
    if (!v) return -EFAULT;
    if (v->flags & VM_SHARED) {
        u32 tmp;
        if (get_user(tmp, (u32 *)uaddr)) return -EFAULT;
        key[0] = 1;
        if (!mm_user_phys(mm, uaddr, &key[1])) return -EFAULT;
    } else {
        key[0] = (u64)mm;
        key[1] = uaddr;
    }
    return 0;
}

static struct list *bucket(const u64 k[2]) { return &buckets[((k[0] >> 6) ^ (k[1] >> 2) ^ (k[1] >> 14)) % NBUCKET]; }

static long futex_wait(u64 uaddr, u32 val, u64 deadline, u32 bitset) {
    u64 key[2];
    u32 cur;
    init_buckets();
    int e = futex_key(uaddr, key);
    if (e) return e;
    if (get_user(cur, (u32 *)uaddr)) return -EFAULT;
    if (cur != val) return -EAGAIN;
    struct thread *t = current;
    t->futex_key[0] = key[0];
    t->futex_key[1] = key[1];
    t->futex_bitset = bitset;
    t->futex_woken = false;
    list_add_tail(bucket(key), &t->futex_link);
    long r = 0;
    for (;;) {
        t->state = T_SLEEP_INTR;
        if (t->futex_woken) break;
        if (signal_pending(t)) {
            r = deadline ? -EINTR : -ERESTARTSYS;
            break;
        }
        if (deadline && now_ns() >= deadline) {
            r = -ETIMEDOUT;
            break;
        }
        schedule_until(deadline);
    }
    t->state = T_RUNNING;
    list_del(&t->futex_link);
    return t->futex_woken ? 0 : r;
}

static int wake_key(const u64 key[2], int n, u32 bitset) {
    struct thread *t, *tmp;
    int woken = 0;
    if (n <= 0) return 0;
    list_for_each_safe(t, tmp, bucket(key), futex_link) {
        if (t->futex_key[0] != key[0] || t->futex_key[1] != key[1] || !(t->futex_bitset & bitset)) continue;
        list_del(&t->futex_link);
        t->futex_woken = true;
        thread_wake(t);
        if (++woken >= n) break;
    }
    return woken;
}

static long futex_wake(u64 uaddr, int n, u32 bitset) {
    u64 key[2];
    init_buckets();
    int e = futex_key(uaddr, key);
    return e ? e : wake_key(key, n, bitset);
}

long futex_wake_addr(u64 uaddr, int n) { return futex_wake(uaddr, n, ~0u); }

static long futex_requeue(u64 a1, int nwake, int nreq, u64 a2, bool cmp, u32 val) {
    u64 k1[2], k2[2];
    u32 cur;
    init_buckets();
    int e = futex_key(a1, k1);
    if (!e) e = futex_key(a2, k2);
    if (e) return e;
    if (cmp) {
        if (get_user(cur, (u32 *)a1)) return -EFAULT;
        if (cur != val) return -EAGAIN;
    }
    int woken = wake_key(k1, nwake, ~0u), moved = 0;
    struct thread *t, *tmp;
    list_for_each_safe(t, tmp, bucket(k1), futex_link) {
        if (moved >= nreq) break;
        if (t->futex_key[0] != k1[0] || t->futex_key[1] != k1[1]) continue;
        list_del(&t->futex_link);
        t->futex_key[0] = k2[0];
        t->futex_key[1] = k2[1];
        list_add_tail(bucket(k2), &t->futex_link);
        moved++;
    }
    return woken + (cmp ? moved : 0);
}

static long futex_wake_op(u64 a1, int n1, int n2, u64 a2, u32 op) {
    int o = (op >> 28) & 7, c = (op >> 24) & 15;
    s32 oparg = (s32)(op << 8) >> 20, cmparg = (s32)(op << 20) >> 20;
    if (op >> 31) oparg = 1 << (oparg & 31);
    u32 old, nv;
    if (get_user(old, (u32 *)a2)) return -EFAULT;
    for (;;) {
        u32 seen = old;
        nv = o == 0  ? (u32)oparg
            : o == 1 ? old + oparg
            : o == 2 ? (old | oparg)
            : o == 3 ? (old & ~oparg)
                     : (old ^ oparg);
        user_access_begin();
        int f = cmpxchg_user_raw((u32 *)a2, &seen, nv);
        user_access_end();
        if (f) return -EFAULT;
        if (seen == old) break;
        old = seen;
    }
    long r = futex_wake(a1, n1, ~0u);
    if (r < 0) return r;
    s32 so = old;
    bool ok = c == 0 ? so == cmparg
        : c == 1     ? so != cmparg
        : c == 2     ? so < cmparg
        : c == 3     ? so <= cmparg
        : c == 4     ? so > cmparg
                     : so >= cmparg;
    if (ok) {
        long r2 = futex_wake(a2, n2, ~0u);
        if (r2 > 0) r += r2;
    }
    return r;
}

long sys_futex(u64 uaddr, int op, u32 val, u64 timeout, u64 uaddr2, u32 val3) {
    int cmd = op & 127;
    u64 deadline = 0;
    if (timeout && (cmd == 0 || cmd == 9)) {
        struct timespec ts;
        if (get_user(ts, (struct timespec *)timeout)) return -EFAULT;
        s64 ns = ts.tv_sec * (s64)NSEC_PER_SEC + ts.tv_nsec;
        if (cmd == 9 && (op & 256)) ns -= realtime_ns() - (s64)now_ns();  // absolute wall-clock deadline
        deadline = cmd == 0 ? now_ns() + ns : (u64)(ns > 0 ? ns : 1);
        if (!deadline) deadline = 1;
    }
    switch (cmd) {
    case 0: return futex_wait(uaddr, val, deadline, ~0u);
    case 9: return val3 ? futex_wait(uaddr, val, deadline, val3) : -EINVAL;
    case 1: return futex_wake(uaddr, val, ~0u);
    case 10: return val3 ? futex_wake(uaddr, val, val3) : -EINVAL;
    case 3: return futex_requeue(uaddr, val, timeout, uaddr2, false, 0);
    case 4: return futex_requeue(uaddr, val, timeout, uaddr2, true, val3);
    case 5: return futex_wake_op(uaddr, val, timeout, uaddr2, val3);
    default: return -ENOSYS;
    }
}
