// SPDX-License-Identifier: GPL-3.0-or-later
// Sending and receiving messages with file descriptors, and shared memory.
#include "proto.h"

int msg_send(int s, const struct msg *m, const void *data, int len, int fd) {
    struct msg h = *m;
    h.len = len;
    struct iovec v[2] = { { &h, sizeof(h) }, { (void *)data, len } };
    char cb[CMSG_SPACE(sizeof(int))] = { 0 };
    struct msghdr mh = { .msg_iov = v, .msg_iovlen = len > 0 ? 2 : 1 };
    if (fd >= 0) {
        mh.msg_control = cb;
        mh.msg_controllen = sizeof(cb);
        struct cmsghdr *c = CMSG_FIRSTHDR(&mh);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &fd, sizeof(int));
    }
    ssize_t r;
    do r = sendmsg(s, &mh, MSG_NOSIGNAL);
    while (r < 0 && errno == EINTR);
    return r < 0 ? -1 : 0;
}

int msg_recv(int s, struct msg *m, int *fd) {
    struct iovec v = { m, MSG_MAX };
    char cb[CMSG_SPACE(sizeof(int) * 4)];
    struct msghdr mh = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof(cb) };
    *fd = -1;
    ssize_t r;
    do r = recvmsg(s, &mh, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    while (r < 0 && errno == EINTR);
    if (r < 0) return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -1;
    for (struct cmsghdr *c = r > 0 ? CMSG_FIRSTHDR(&mh) : NULL; c; c = CMSG_NXTHDR(&mh, c))
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
            int n = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int), f;
            for (int i = 0; i < n; i++) {
                memcpy(&f, CMSG_DATA(c) + i * sizeof(int), sizeof(int));
                if (*fd < 0) *fd = f;
                else close(f);
            }
        }
    if (r < (ssize_t)sizeof(struct msg) || m->len > MSG_MAX - sizeof(struct msg) - 1 ||
        (size_t)r < sizeof(struct msg) + m->len) {
        if (*fd >= 0) {
            close(*fd);
            *fd = -1;
        }
        return -1;
    }
    m->data[m->len] = 0;
    return 1;
}

static void *share(size_t n, int *fd, int seals) {
    *fd = memfd_create("aura", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (*fd < 0) return NULL;
    if (ftruncate(*fd, n)) {
        close(*fd);
        return NULL;
    }
    fcntl(*fd, F_ADD_SEALS, seals | F_SEAL_SHRINK | F_SEAL_SEAL);
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, *fd, 0);
    if (p == MAP_FAILED) {
        close(*fd);
        return NULL;
    }
    return p;
}

u32 *share_new(size_t n, int *fd) { return share(n, fd, F_SEAL_GROW); }
u8 *share_open(size_t n, int *fd) { return share(n, fd, 0); }
