// SPDX-License-Identifier: GPL-3.0-or-later
// Input: merges every keyboard, pointer and touchpad into /dev/input/events.
#include "fs.h"
#include "hid.h"

#define RING 1024

struct reader {
    struct vx_input q[RING];
    u32 head, tail;
    struct waitq wq;
    struct list link;
    bool grab;
};

static struct list readers = LIST_INIT(readers);

// ---- the event device ---------------------------------------------------------------------------
static ssize_t in_read(struct file *f, void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct reader *r = f->priv;
    size_t done = 0;
    if (n < sizeof(struct vx_input)) return -EINVAL;
    if (r->head == r->tail) {
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        long e = wait_event_intr(r->wq, r->head != r->tail);
        if (e) return e;
    }
    while (r->head != r->tail && done + sizeof(struct vx_input) <= n) {
        struct vx_input ev = r->q[r->tail % RING];
        r->tail++;
        if (copy_to_user((u8 *)buf + done, &ev, sizeof(ev))) return -EFAULT;
        done += sizeof(ev);
    }
    return done;
}

static u32 in_poll(struct file *f, struct poll_table *pt) {
    struct reader *r = f->priv;
    poll_wait(&r->wq, pt);
    return r->head != r->tail ? POLLIN | POLLRDNORM : 0;
}

static void in_release(struct file *f) {
    struct reader *r = f->priv;
    u64 fl = irq_save();
    list_del(&r->link);
    irq_restore(fl);
    vfree(r);
}

// lights: { .type = VX_LED, .value = mask }; from root also keys, like the power button that the firmware tells of
static ssize_t in_write(struct file *f, const void *buf, size_t n, s64 *pos) {
    (void)f;
    (void)pos;
    struct vx_input ev;
    if (n < sizeof(ev)) return -EINVAL;
    if (copy_from_user(&ev, buf, sizeof(ev))) return -EFAULT;
    if (ev.type == VX_LED) {
        hid_leds(ev.value & 7);
        ps2_leds(ev.value & 7);
        i2c_hid_leds(ev.value & 7);
    } else if (ev.type == VX_KEY && !current->proc->cred.euid && ev.code < 768 && (u32)ev.value < 3) {
        input_event(VX_KEY, ev.code, ev.value);
    }
    return sizeof(ev);
}

static const struct file_ops in_file_ops = {
    .read = in_read, .write = in_write, .poll = in_poll, .release = in_release
};

static int in_open(struct file *f) {
    struct reader *r = vmalloc(sizeof(*r));
    if (!r) return -ENOMEM;
    waitq_init(&r->wq);
    u64 fl = irq_save();
    list_add(&readers, &r->link);
    irq_restore(fl);
    f->ops = &in_file_ops;
    f->priv = r;
    return 0;
}

static const struct file_ops input_dev = { .open = in_open };

// Minimal US layout for the text console, used only while no desktop is running.
static const char keymap[2][58] = { { 0, 27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', 127, '\t', 'q',
                                        'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\r', 0, 'a', 's', 'd',
                                        'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0, '\\', 'z', 'x', 'c', 'v', 'b',
                                        'n', 'm', ',', '.', '/', 0, '*', 0, ' ' },
    { 0, 27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', 127, '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U',
        'I', 'O', 'P', '{', '}', '\r', 0, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0, '|', 'Z', 'X',
        'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0, '*', 0, ' ' } };

static void console_key(int code, int v) {
    static bool shift, ctrl;
    if (code == 42 || code == 54) shift = v;
    else if (code == 29 || code == 97) ctrl = v;
    if (!v || code >= 58) {
        if (v && code >= 103 && code <= 108) {
            const char *s = code == 103 ? "\033[A"
                : code == 108           ? "\033[B"
                : code == 106           ? "\033[C"
                : code == 105           ? "\033[D"
                                        : "";
            while (*s) console_input(*s++);
        }
        return;
    }
    int c = keymap[shift][code];
    if (c) console_input(ctrl && c >= '@' ? c & 31 : c);
}

void input_event(int type, int code, int value) {  // interrupt or thread context, BKL held
    struct vx_input ev = { now_ns(), type, code, value };
    struct reader *r;
    random_add_entropy(((u64)type << 48) ^ ((u64)code << 32) ^ value);
    u64 f = irq_save();
    list_for_each(r, &readers, link) {
        if (r->head - r->tail >= RING) r->tail++;  // a stalled reader loses the oldest events
        r->q[r->head++ % RING] = ev;
        wake_all(&r->wq);
    }
    irq_restore(f);
    if (type == VX_KEY && list_empty(&readers)) console_key(code, value);
}

void input_init(void) { devfs_add("input/events", S_IFCHR | 0660, make_dev(13, 0), &input_dev, NULL); }
