// SPDX-License-Identifier: GPL-3.0-or-later
// What fingers on a touchpad mean: moving the pointer, tapping, dragging, scrolling, zooming and swiping between
// workspaces. The kernel tells where each finger is; everything here is in millimetres on the pad.
#include <math.h>
#include "server.h"

struct finger {
    int id;        // -1: free
    float x, y;    // now
    float x0, y0;  // where it came down
    float px, py;  // where its movement was last used
    double since;
    bool seen, ignored, far_;  // far_: it has moved so much that it is no tap
};

static struct finger f[10];
static float wide = 100, high = 60;                                // size of the pad
static enum { REST, MOVE, SCROLL, ZOOM, SWIPE, DONE, DRAG } mode;  // what the fingers on it do together
static int most, held;                                             // how many there were at most; the pressed button
static double down_t, tap_t, key_t_, moved_t, now;
static float vx, vy, gap, sx, sy, off_x, off_y, mid_x, mid_y;  // speed of scrolling, distances
static bool rolling, tapped;                                   // it goes on after the fingers have left
static double roll_t;

void touch_typing(void) { key_t_ = D.t; }

static void lift(void) {
    mode = REST;
    most = 0;
}

static float gain(float v) {  // logical pixels for each millimetre at v millimetres per second: slow is precise
    float g = v < 12 ? 4.5f : v < 90 ? 4.5f + (v - 12) / 78 * 6 : v < 420 ? 10.5f + (v - 90) / 330 * 15 : 25.5f;
    return g * P.touch_speed;
}

static void release(void) {
    if (held) pad_press(held, false, false);
    held = 0;
}

// Two or more fingers: their middle and how far they are from it.
static int middle(float *x, float *y, float *spread) {
    int n = 0;
    *x = *y = *spread = 0;
    for (int i = 0; i < LEN(f); i++)
        if (f[i].id >= 0 && !f[i].ignored) *x += f[i].x, *y += f[i].y, n++;
    if (!n) return 0;
    *x /= n, *y /= n;
    for (int i = 0; i < LEN(f); i++)
        if (f[i].id >= 0 && !f[i].ignored) *spread += hypotf(f[i].x - *x, f[i].y - *y) * 2 / n;
    return n;
}

static int click_button(int buttons) {  // which button a press of the pad stands for
    if (buttons & 2) return 1;          // pads with two real buttons below
    if (buttons & 4) return 2;
    struct finger *a = NULL, *b = NULL;
    int n = 0;
    float low = 0, at = 0;
    for (int i = 0; i < LEN(f); i++) {
        if (f[i].id < 0) continue;
        if (f[i].y > low) low = f[i].y, at = f[i].x;
        n++;
        if (!a) a = &f[i];
        else b = &f[i];
    }
    if (n >= 3) return 3;
    // two fingers side by side; a thumb that presses while another finger points is one
    if (n == 2 && fabsf(a->x - b->x) < 45 && fabsf(a->y - b->y) < 25) return 2;
    return P.touch_corner && low > high * 0.8f && at > wide * 0.55f ? 2 : 1;
}

static void tap(int n) {
    int b = n == 1 ? 1 : n == 2 ? 2 : n == 3 ? 3 : 0;
    if (!b || !P.touch_tap) return;
    pad_press(b, true, false);
    pad_press(b, false, false);
    tapped = b == 1;
    tap_t = now;
}

static void frame(int buttons) {
    float x, y, spread;
    int n = 0, on = 0;
    struct finger *one = NULL;
    for (int i = 0; i < LEN(f); i++) {
        if (f[i].id < 0) continue;
        if (!f[i].seen) {  // it has left
            f[i].id = -1;
            continue;
        }
        on++;
        if (f[i].ignored) continue;
        n++;
        one = &f[i];
    }
    // the button below the pad
    if (buttons && !held) {
        held = click_button(buttons);
        rolling = false;
        pad_press(held, true, false);
        mode = DRAG;
        for (int i = 0; i < LEN(f); i++) f[i].px = f[i].x, f[i].py = f[i].y;
    } else if (!buttons && held && mode == DRAG) {
        release();
        mode = DONE;  // the finger that let go trembles a little
        off_x = off_y = 0;
    }
    if (!n) {
        if (mode == DRAG && held && !buttons) release();
        // a tap: all fingers have come and gone in a moment, without going anywhere
        if (mode == REST && most && now - down_t < 0.22) tap(most);
        if (mode == SCROLL && hypotf(vx, vy) > 45 && now - moved_t < 0.06) {
            rolling = true;
            roll_t = D.t;
        }
        if (!on) lift();
        else mode = DONE;
        return;
    }
    if (!most) {
        down_t = now;
        rolling = false;
    }
    if (n > most) {  // one more: what it means is decided again
        most = n;
        if (mode != DRAG) mode = REST;
        middle(&mid_x, &mid_y, &gap);
        off_x = off_y = sx = sy = 0;
        vx = vy = 0;
        for (int i = 0; i < LEN(f); i++) f[i].px = f[i].x, f[i].py = f[i].y;
        // after a tap, a finger that comes down again and moves drags what is below the pointer
        if (n == 1 && tapped && now - tap_t < 0.3 && P.touch_tap) mode = REST;
        else tapped = false;
    }
    if (mode == DRAG) {  // the finger that moves most leads, another one may hold the button down
        float dx = 0, dy = 0;
        for (int i = 0; i < LEN(f); i++) {
            if (f[i].id < 0 || f[i].ignored) continue;
            float a = f[i].x - f[i].px, b = f[i].y - f[i].py;
            if (hypotf(a, b) > hypotf(dx, dy)) dx = a, dy = b;
            f[i].px = f[i].x, f[i].py = f[i].y;
        }
        off_x += dx, off_y += dy;
        if (hypotf(off_x, off_y) < 1.2f && now - down_t < 0.5) return;  // the pressure moves the finger a little
        float dt = CLAMP(now - moved_t, 0.004, 0.05), g = gain(hypotf(dx, dy) / dt);
        moved_t = now;
        pad_move(dx * g, dy * g);
        return;
    }
    if (n < most) {  // one of several has left: the others do nothing more, except that two may go on scrolling
        if (mode == SCROLL && n == 1) mode = DONE;
        if (mode == REST && now - down_t > 0.22) mode = DONE;
        if (mode != MOVE && mode != REST) return;
        if (mode == REST) return;
    }
    if (n == 1) {
        float dx = one->x - one->px, dy = one->y - one->py;
        if (mode == DONE) {
            off_x += dx, off_y += dy;
            one->px = one->x, one->py = one->y;
            if (hypotf(off_x, off_y) < 3 || most > 1) return;
            mode = MOVE;
            moved_t = now;
            return;
        }
        if (mode == REST) {
            float far_ = hypotf(one->x - one->x0, one->y - one->y0);
            if (far_ < (tapped || now - down_t < 0.16 ? 1.3f : 0.35f)) return;
            mode = MOVE;
            if (tapped && now - tap_t < 1.2) {
                held = 1;
                pad_press(1, true, true);
                mode = DRAG;
            }
            tapped = false;
            one->px = one->x, one->py = one->y;
            moved_t = now;
            return;
        }
        if (mode != MOVE) return;
        if (hypotf(dx, dy) > 25) dx = dy = 0;                            // it cannot be the same finger
        else if (hypotf(dx, dy) < 0.06f && now - moved_t < 0.1) return;  // noise
        float dt = CLAMP(now - moved_t, 0.004, 0.05), g = gain(hypotf(dx, dy) / dt);
        moved_t = now;
        one->px = one->x, one->py = one->y;
        pad_move(dx * g, dy * g);
        return;
    }
    middle(&x, &y, &spread);
    float dx = x - mid_x, dy = y - mid_y;
    if (hypotf(dx, dy) > 25) dx = dy = 0;
    mid_x = x, mid_y = y;
    sx += dx, sy += dy;
    if (mode == REST) {
        if (n == 2 && fabsf(spread - gap) > 5 && fabsf(spread - gap) > hypotf(sx, sy) * 1.6f && P.touch_zoom)
            mode = ZOOM;
        else if (n == 2 && hypotf(sx, sy) > 1.2f) mode = SCROLL, moved_t = now;
        else if (n > 2 && hypotf(sx, sy) > 4) mode = P.touch_swipe ? SWIPE : DONE;
        if (mode == SCROLL) dx = sx, dy = sy;
        if (mode == SWIPE) off_x = sx, off_y = sy, dx = dy = 0;
    }
    if (mode == SCROLL) {
        // mostly up and down: a little to the side is not meant
        if (fabsf(sy) > fabsf(sx) * 1.7f) dx = 0;
        else if (fabsf(sx) > fabsf(sy) * 1.7f) dy = 0;
        float dt = CLAMP(now - moved_t, 0.004, 0.05), k = MIN(dt / 0.03f, 1);
        moved_t = now;
        vx += (dx / dt - vx) * k;
        vy += (dy / dt - vy) * k;
        if (dx || dy) pad_wheel(dy / 6.5f, dx / 6.5f, false);
    } else if (mode == ZOOM) {
        float d = spread - gap;
        if (fabsf(d) > 7) {
            pad_wheel(d > 0 ? 1 : -1, 0, true);
            gap += d > 0 ? 7 : -7;
        }
    } else if (mode == SWIPE) {
        off_x += dx, off_y += dy;
        if (fabsf(off_x) > 16 && fabsf(off_x) > fabsf(off_y) * 1.5f) {
            ws_go(D.ws + (off_x < 0 ? 1 : -1));
            off_x = off_y = 0;
            mode = DONE;
        } else if (fabsf(off_y) > 13 && fabsf(off_y) > fabsf(off_x) * 1.5f) {
            shell_overview(off_y < 0);
            mode = DONE;
        }
    }
}

void touch_event(const struct vx_input *e) {
    now = e->time_ns / 1e9;
    if (!now) now = D.t;
    if (e->type == VX_TOUCH) {
        int id = e->code & 0xFF;
        struct finger *q = NULL;
        for (int i = 0; i < LEN(f) && !q; i++)
            if (f[i].id == id) q = &f[i];
        bool fresh = !q;
        for (int i = 0; i < LEN(f) && !q; i++)
            if (f[i].id < 0) q = &f[i];
        if (!q) return;
        q->x = (e->value & 0xFFFF) * wide / 65535;
        q->y = ((u32)e->value >> 16) * high / 65535;
        q->seen = true;
        if (fresh) {
            *q = (struct finger){ .id = id,
                .x = q->x,
                .y = q->y,
                .x0 = q->x,
                .y0 = q->y,
                .px = q->x,
                .py = q->y,
                .since = now,
                .seen = true };
            // the ball of the thumb while typing, and hands that rest at the sides
            if (P.touch_typing && D.t - key_t_ < 0.45) q->ignored = true;
            else if (wide > 85 && (q->x < 4 || q->x > wide - 4)) q->ignored = true;
        }
        if (e->code & 0x100) q->ignored = true;
        else if (q->ignored && fabsf(q->x - q->x0) > 9 && D.t - key_t_ > 0.6) {  // it comes from the side on purpose
            q->ignored = false;
            q->x0 = q->px = q->x, q->y0 = q->py = q->y;
        }
        return;
    }
    static bool known;
    if (!known) known = !setenv("AURA_TOUCHPAD", "1", 1);  // for the settings, which show it from now on
    if (e->value) {
        float w = (e->value & 0xFFFF) / 10.0f, h = ((u32)e->value >> 16) / 10.0f;
        if (w > 20 && h > 10 &&
            (w != wide || h != high)) {  // the first news of this pad: what is known is in the wrong size
            float a = w / wide, b = h / high;
            for (int i = 0; i < LEN(f); i++) {
                struct finger *q = &f[i];
                q->x *= a, q->x0 *= a, q->px *= a;
                q->y *= b, q->y0 *= b, q->py *= b;
            }
            mid_x *= a, mid_y *= b;
            wide = w, high = h;
        }
    }
    frame(e->code & 0xFF);
    for (int i = 0; i < LEN(f); i++) f[i].seen = false;
}

double touch_due(void) { return rolling ? D.t + 0.008 : 1e18; }

void touch_tick(void) {  // what was scrolled rolls on and gets slower
    if (!rolling) return;
    double dt = D.t - roll_t;
    if (dt < 0.007) return;
    roll_t = D.t;
    dt = MIN(dt, 0.05);
    float k = expf(-dt / 0.33f);
    pad_wheel(vy * dt / 6.5f, vx * dt / 6.5f, false);
    vx *= k;
    vy *= k;
    if (hypotf(vx, vy) < 6) rolling = false;
}

void touch_stop(void) { rolling = false; }

void touch_init(void) {
    for (int i = 0; i < LEN(f); i++) f[i].id = -1;
}
