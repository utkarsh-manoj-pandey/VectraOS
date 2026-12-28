// SPDX-License-Identifier: GPL-3.0-or-later
// Parts of the panel with a page of their own, and widgets that belong to them: what was copied, sound and players, the
// battery and the brightness, the speed of the network, other cities.
#include "server.h"
#include "../apps/zones.h"

// ---- what was copied ----------------------------------------------------------------------------
enum { CLIP_MAX = 64 << 10 };

static struct clip_item {
    char *s;
    int n;
    time_t at;
    bool pin;
} item[40];

static int nitem, pick = -1;
static char query[80];
static struct scroll sc;

static void clip_drop(int i) {
    free(item[i].s);
    memmove(item + i, item + i + 1, (--nitem - i) * sizeof(*item));
}

static void pins_save(void) {  // what is pinned is there again next time; everything else is forgotten
    FILE *f = fopen(config_path("clips"), "we");
    if (!f) return;
    fchmod(fileno(f), 0600);
    for (int i = nitem - 1; i >= 0; i--) {
        if (!item[i].pin) continue;
        for (const char *p = item[i].s; *p; p++)
            if (*p == '\n') fputs("\\n", f);
            else if (*p == '\\') fputs("\\\\", f);
            else if (*p != '\r') fputc(*p, f);
        fputc('\n', f);
    }
    fclose(f);
}

void clip_note(const char *s, int n) {
    int blank = 0;
    while (blank < n && isspace((u8)s[blank])) blank++;
    if (blank == n || n > CLIP_MAX || memchr(s, 0, n)) return;
    struct clip_item k = { .n = n, .at = time(NULL) };
    for (int i = 0; i < nitem; i++)
        if (item[i].n == n && !memcmp(item[i].s, s, n)) {
            k.pin = item[i].pin;
            clip_drop(i);
            break;
        }
    if (nitem == LEN(item)) {
        int i = nitem - 1;
        while (i > 0 && item[i].pin) i--;
        clip_drop(i);
    }
    if (!(k.s = malloc(n + 1))) return;
    memcpy(k.s, s, n);
    k.s[n] = 0;
    memmove(item + 1, item, nitem++ * sizeof(*item));
    item[0] = k;
    parts_touch();
}

void clips_load(void) {
    while (nitem) clip_drop(0);
    char *b = read_file(config_path("clips"), NULL), *sv;
    for (char *l = b ? strtok_r(b, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv)) {
        char *o = l;
        for (char *p = l; *p; p++)
            if (*p == '\\' && p[1]) *o++ = *++p == 'n' ? '\n' : *p;
            else *o++ = *p;
        *o = 0;
        clip_note(l, o - l);
        if (nitem) item[0].pin = true;
    }
    free(b);
}

static const char *clip_title(const struct clip_item *k, const char **ic) {  // two lines that say what it is
    static char t[260];
    *ic = "text";
    if (!strncmp(k->s, CLIP_FILES, strlen(CLIP_FILES))) {
        const char *p = strchr(k->s, '\n');
        int n = 0;
        for (const char *q = p; q && q[1]; q = strchr(q + 1, '\n')) n++;
        const char *e = p ? strchr(p + 1, '\n') : NULL, *b = p ? p + 1 : "";
        int l = e ? e - b : (int)strlen(b);
        for (const char *q = b; q < b + l; q++)
            if (*q == '/') l -= q + 1 - b, b = q + 1;
        *ic = "file";
        snprintf(t, sizeof(t), n > 1 ? "%.*s and %d more" : "%.*s", MIN(l, 100), b, n - 1);
        return t;
    }
    if (strstr(k->s, "://") && !strpbrk(k->s, " \n")) *ic = "link";
    int o = 0;
    bool gap = true;
    for (const char *p = k->s; *p && o < 220; p++)
        if (isspace((u8)*p)) {
            if (!gap) t[o++] = ' ';
            gap = true;
        } else t[o++] = *p, gap = false;
    while (o > 0 && (t[o] & 0xC0) == 0x80) o--;  // not in the middle of a letter
    t[o] = 0;
    return t;
}

static void clip_use(int i, bool paste) {
    struct clip_item k = item[i];
    char *s = strndup(k.s, k.n);
    clipboard_set(s, k.n);
    clip_note(s, k.n);
    free(s);
    pop_close();
    if (paste) desk_paste();
}

void parts_opened(int kind) {
    if (kind != POP_CLIP) return;
    *query = 0;
    pick = -1;
    sc = (struct scroll){ 0 };
}

static void clip_page(struct ui *u, struct rect r) {
    struct rect in = inset(r, 16), t = cut_top(&in, 30);
    text_in(u->c, t, A_LEFT, F_BOLD, 14.5f, "Clipboard", T.text);
    int loose = 0;
    for (int i = 0; i < nitem; i++) loose += !item[i].pin;
    if (loose && button(u, cut_right(&t, 70), "Clear", B_SMALL | B_GHOST)) {
        for (int i = nitem - 1; i >= 0; i--)
            if (!item[i].pin) clip_drop(i);
        if (!nitem) clipboard_set("", 0);
    }
    cut_top(&in, 8);
    if (!nitem) {
        empty_state(
            u, in, "paste", "Nothing copied yet", "Everything that you copy is listed here, until you log out.");
        return;
    }
    textbox(u, cut_top(&in, 34), query, sizeof(query), "Search", E_FOCUS);
    cut_top(&in, 10);
    int show[LEN(item)], n = 0;
    for (int i = 0; i < nitem; i++)
        if (!*query || strcasestr(item[i].s, query)) show[n++] = i;
    if (!u->key_used && (u->key == KEY_DOWN || u->key == KEY_UP)) {
        pick = CLAMP(pick + (u->key == KEY_DOWN ? 1 : -1), 0, n - 1);
        u->key_used = true;
    }
    if (u->key == KEY_ENTER && n) {
        clip_use(show[CLAMP(pick, 0, n - 1)], true);
        return;
    }
    struct rect c = scroll_begin(u, in, &sc);
    for (int j = 0; j < n; j++) {
        struct clip_item *k = &item[show[j]];
        struct rect w = R(c.x, c.y + j * 60, c.w - 8, 54), a = w;
        const char *ic, *tx = clip_title(k, &ic);
        NOTE("row\t%s%s", k->pin ? "pinned: " : "", tx);
        int h = ui_hit(u, 6000 + show[j], w);
        round_fill(u->c, w, 10, j == pick ? T.sel : h & H_HOVER ? T.press : T.hover);
        icon(u->c, k->pin ? "pin" : ic, R(w.x + 12, w.y + 18, 18, 18), k->pin ? T.accent : T.dim);
        a = inset2(R(w.x + 42, w.y, w.w - 46 - 60, w.h), 0, 8);
        float lines = text_w(F_REG, 12.5f, tx) > a.w ? 2 : 1;
        struct box o = clip_to(u->c, a);
        if (lines > 1) text_wrap(u->c, R(a.x, a.y + 1, a.w, a.h), 0, F_REG, 12.5f, tx, T.text);
        else text_in(u->c, a, A_LEFT, F_REG, 12.5f, tx, T.text);
        u->c->clip = o;
        struct rect q = R(w.x + w.w - 60, w.y + 13, 28, 28);
        if (icon_button(u, q, "pin", k->pin ? "Unpin" : "Keep it", k->pin ? B_ON : 0)) {
            k->pin = !k->pin;
            pins_save();
            break;
        }
        q.x += 28;
        if (icon_button(u, q, "trash", "Remove", 0)) {
            bool was = k->pin;
            clip_drop(show[j]);
            if (was) pins_save();
            break;
        }
        if (h & H_CLICK) {
            clip_use(show[j], true);
            break;
        }
    }
    if (!n) empty_state(u, in, "search", "Not found", "None of the copied texts has these words.");
    scroll_end(u, in, &sc, n * 60);
}

// ---- sound --------------------------------------------------------------------------------------
static void vol_row(struct ui *u, struct rect r) {
    if (icon_button(u, R(r.x, r.y + (r.h - 32) / 2, 32, 32), vol_icon(), vol.muted ? "Unmute" : "Mute", 0)) {
        vol.muted = !vol.muted;
        audio_ctl(VXAU_MASTER_SET);
        parts_touch();
    }
    float f = vol.muted ? 0 : vol.volume / 100.0f;
    text_in(u->c, cut_right(&r, 40), A_RIGHT, F_MED, 12, sfmt("%d%%", (int)(f * 100 + 0.5f)), T.dim);
    static bool moved;
    if (slider(u, R(r.x + 38, r.y, r.w - 42, r.h), &f, 0, 1)) {
        vol.volume = (u32)(f * 100 + .5f);
        vol.muted = 0;
        audio_ctl(VXAU_MASTER_SET);
        parts_touch();
        moved = true;
    }
    if (u->released && moved) {
        sound_play("volume");
        moved = false;
    }
}

struct client *player_now(void) {  // the one that plays, or else the one that played last
    struct client *b = NULL;
    for (struct client *c = D.clients; c; c = c->next)
        if (c->med && !c->dead && (!b || c->med < b->med || (c->med == b->med && c->med_t > b->med_t))) b = c;
    return b;
}

static void player_show(struct client *c) {  // its window, or a new one when it plays without
    pop_close();
    for (int i = 0; i < D.nwin; i++)
        if (D.win[i]->cl == c && !D.win[i]->closing) {
            win_focus(D.win[i]);
            return;
        }
    launch_cmd(c->app);
}

static void player_row(struct ui *u, struct rect r, struct client *c) {
    app_icon(u->c, c->app, R(r.x, r.y + 2, 38, 38));
    struct rect b = cut_right(&r, c->med_tracks ? 96 : 36), t = R(r.x + 48, r.y, r.w - 54, 42);
    const struct app *a = app_find(c->app);
    NOTE("button\tShow %s", a ? a->name : c->app);
    int h = ui_hit(u, ptr_id(u, c), R(r.x, r.y, r.w, 42));
    tooltip(u, R(r.x, r.y, r.w, 42), sfmt("Show %s", a ? a->name : c->app));
    text_in(u->c, R(t.x, t.y + 3, t.w, 19), A_LEFT, F_MED, 13, c->med_title, h & H_HOVER ? T.accent : T.text);
    text_in(u->c, R(t.x, t.y + 21, t.w, 18), A_LEFT, F_REG, 12, c->med_text, T.dim);
    b.y += 5;
    b.h = 32;
    if (c->med_tracks && icon_button(u, cut_left(&b, 32), "prev", "Previous", 0)) media_send(c, 3, 0);
    if (icon_button(u, cut_left(&b, 32), c->med == 1 ? "pause" : "play", c->med == 1 ? "Pause" : "Play", 0))
        media_send(c, 1, 0);
    if (c->med_tracks && icon_button(u, cut_left(&b, 32), "next", "Next", 0)) media_send(c, 2, 0);
    if (h & H_CLICK) player_show(c);
}

static void sound_page(struct ui *u, struct rect r) {
    struct rect in = inset(r, 16), t = cut_top(&in, 30);
    text_in(u->c, t, A_LEFT, F_BOLD, 14.5f, "Sound", T.text);
    if (icon_button(u, cut_right(&t, 32), "gear", "Sound settings", 0)) {
        launch_cmd("settings sound");
        pop_close();
    }
    cut_top(&in, 6);
    if (!have_audio) {
        empty_state(u, in, "volume-mute", "No sound device", "This computer's sound chip was not found.");
        return;
    }
    audio_ctl(VXAU_MASTER_GET);
    caption(
        u, cut_top(&in, 20), sfmt("%s%s", *vol.name ? vol.name : "Speakers", vol.headphones ? " · headphones" : ""), 0);
    vol_row(u, cut_top(&in, 40));
    caption(u, cut_top(&in, 20), "Microphone", 0);
    struct rect m = cut_top(&in, 40);
    icon(u->c, vol.mic_gain ? "mic" : "mic-off", R(m.x + 7, m.y + 11, 18, 18), T.text);
    float g = vol.mic_gain / 100.0f;
    text_in(u->c, cut_right(&m, 40), A_RIGHT, F_MED, 12, sfmt("%u%%", vol.mic_gain), T.dim);
    if (slider(u, R(m.x + 38, m.y, m.w - 42, m.h), &g, 0, 1)) {
        vol.mic_gain = (u32)(g * 100 + .5f);
        audio_ctl(VXAU_MASTER_SET);
    }
    cut_top(&in, 6);
    int n = 0;
    for (struct client *c = D.clients; c && n < 3; c = c->next) {
        if (!c->med || c->dead) continue;
        n++;
        bool v = c->med_vol >= 0;
        struct rect k = cut_top(&in, v ? 92 : 62);
        card(u, k);
        k = inset(k, 10);
        player_row(u, cut_top(&k, 42), c);
        if (v) {
            float f = c->med_vol / 100.0f;
            icon(u->c, "volume-low", R(k.x + 11, k.y + 9, 14, 14), T.dim);
            if (slider(u, R(k.x + 38, k.y, k.w - 42, 32), &f, 0, 1)) {
                c->med_vol = (int)(f * 100 + 0.5f);
                media_send(c, 4, c->med_vol);
            }
        }
        cut_top(&in, 8);
    }
    ui_wake(u, 1);
}

// ---- battery and brightness ---------------------------------------------------------------------
struct power power = { .percent = -1, .ac = true, .lid = true };

void power_read(void) {
    struct power n = { .percent = -1, .ac = true, .lid = true }, old = power;
    const char *f = getenv("AURA_POWER");  // tests
    char *b = read_file(f ? f : "/run/power", NULL), *sv;
    for (char *l = b ? strtok_r(b, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv)) {
        int v;
        if (sscanf(l, "ac %d", &v) == 1) n.ac = v;
        else if (sscanf(l, "lid %d", &v) == 1) n.lid = v;
        else if (!strncmp(l, "model ", 6)) snprintf(n.model, sizeof(n.model), "%s", l + 6);
        else if (sscanf(l, "health %d %d", &n.health, &n.cycles) == 2) {
        } else sscanf(l, "battery %d %15s %d", &n.percent, n.state, &n.minutes);
    }
    free(b);
    if (!memcmp(&n, &old, sizeof(n))) return;
    power = n;
    parts_touch();
    if ((old.percent < 0) != (n.percent < 0)) shell_layout();
    if (!strcmp(n.state, "discharging")) {
        static const int AT[] = { 20, 10, 5, 3 };
        for (int i = LEN(AT) - 1; i >= 0; i--)
            if (n.percent <= AT[i] && (old.percent > AT[i] || (old.percent >= 0 && strcmp(old.state, "discharging")))) {
                shell_notify(i ? "The battery is almost empty" : "The battery is running low",
                    sfmt("%d%% are left. Connect the charger%s", n.percent, i ? ", and save your work." : "."),
                    "battery", "");
                sound_play("error");
                break;
            }
    }
    if (old.lid && !n.lid && P.lid != 1) {
        if (P.lid == 2) shell_ask_session(4);
        else {
            if (!D.live) lock_screen();
            D.blank = true;
            damage_all();
        }
    } else if (!old.lid && n.lid && D.blank) {
        D.blank = false;
        D.last_input = D.t;
        damage_all();
    }
}

int brightness_change(int d) {
    int v = CLAMP(P.bright + d, 20, 100);
    if (v != P.bright) {
        P.bright = v;
        light_update();
        light_save();
    }
    osd_show("sun", NULL, v / 100.0f);
    parts_touch();
    return v;
}

static void light_row(struct ui *u, struct rect r) {
    static bool moved;
    icon(u->c, "sun", R(r.x + 7, r.y + (r.h - 18) / 2, 18, 18), T.text);
    text_in(u->c, cut_right(&r, 40), A_RIGHT, F_MED, 12, sfmt("%d%%", P.bright), T.dim);
    float f = P.bright;
    if (slider(u, R(r.x + 38, r.y, r.w - 42, r.h), &f, 20, 100)) {
        P.bright = (int)(f + 0.5f);
        light_update();
        moved = true;
    }
    if (moved && !u->down) {  // the file is written once, at the end
        moved = false;
        light_save();
    }
}

// a battery as wide as r is, filled as far as it is
void battery_draw(struct canvas *c, struct rect r, color col) {
    float h = r.w * 0.55f, k = r.w / 22;
    struct rect b = R(r.x, r.y + (r.h - h) / 2, r.w - 2.4f * k, h), in = inset(b, 2.4f * k);
    round_line(c, b, 3.4f * k, MAX(1.3f * k, 1), col);
    round_fill(c, R(b.x + b.w + 0.7f * k, b.y + h * 0.3f, 1.7f * k, h * 0.4f), 0.8f * k, col);
    bool plug = power.ac && strcmp(power.state, "discharging");
    in.w *= CLAMP(power.percent, 4, 100) / 100.0f;
    round_fill(c, in, 1.4f * k, plug ? T.good : power.percent <= 20 ? T.bad : col);
    if (plug) icon(c, "zap", center(R(b.x, b.y, b.w, b.h), h * 1.25f, h * 1.25f), col);
}

const char *power_text(void) {
    int m = power.minutes;
    const char *t = m >= 60 ? sfmt("%d h %d min", m / 60, m % 60) : sfmt("%d min", m);
    if (!strcmp(power.state, "charging")) return m ? sfmt("Charging, full in about %s", t) : "Charging";
    if (!strcmp(power.state, "discharging")) return m ? sfmt("About %s left", t) : "In use";
    return power.percent >= 95 ? "Full" : power.ac ? "Connected, not charging" : "In use";
}

static void power_page(struct ui *u, struct rect r) {
    struct rect in = inset(r, 16), t = cut_top(&in, 30);
    text_in(u->c, t, A_LEFT, F_BOLD, 14.5f, power.percent < 0 ? "Brightness" : "Battery", T.text);
    if (icon_button(u, cut_right(&t, 32), "gear", "Display settings", 0)) {
        launch_cmd("settings display");
        pop_close();
    }
    cut_top(&in, 6);
    if (power.percent >= 0) {
        struct rect b = cut_top(&in, 64);
        battery_draw(u->c, R(b.x + 2, b.y, 62, 58), T.text);
        text_in(u->c, R(b.x + 80, b.y + 4, b.w - 80, 32), A_LEFT, F_BOLD, 25, sfmt("%d%%", power.percent), T.text);
        text_in(u->c, R(b.x + 80, b.y + 36, b.w - 80, 20), A_LEFT, F_REG, 12.5f, power_text(), T.dim);
        cut_top(&in, 4);
        if (power.health) {
            struct rect k = cut_top(&in, 22);
            caption(u, k, "Condition", 0);
            caption(u, k,
                power.cycles ? sfmt("%d%% of new, %d charges", power.health, power.cycles)
                             : sfmt("%d%% of new", power.health),
                A_RIGHT);
        }
        if (*power.model) {
            struct rect k = cut_top(&in, 22);
            caption(u, k, "Model", 0);
            caption(u, k, power.model, A_RIGHT);
        }
        cut_top(&in, 8);
        caption(u, cut_top(&in, 20), "Brightness", 0);
    }
    light_row(u, cut_top(&in, 38));
}

// ---- pages above the panel ----------------------------------------------------------------------
void parts_size(int kind, float *w, float *h) {
    *w = kind == POP_CLIP ? 380 : 344;
    if (kind == POP_CLIP) *h = MIN(468, D.h / D.s - 110);
    else if (kind == POP_SOUND) {
        *h = have_audio ? 32 + 36 + 60 * 2 + 6 : 230;
        int n = 0;
        for (struct client *c = D.clients; c && n < 3; c = c->next)
            if (c->med && !c->dead) *h += c->med_vol >= 0 ? 100 : 70, n++;
    } else *h = 32 + 36 + 38 + (power.percent < 0 ? 0 : 68 + 28 + (power.health ? 22 : 0) + (*power.model ? 22 : 0));
}

void parts_page(struct ui *u, struct rect r, int kind) {
    if (kind == POP_CLIP) clip_page(u, r);
    else if (kind == POP_SOUND) sound_page(u, r);
    else power_page(u, r);
}

float quick_rows(struct ui *u, struct rect r) {  // of the quick settings: volume and brightness
    float h = have_audio ? 88 : 40;
    if (!u) return h;
    if (have_audio) {
        struct rect v = cut_top(&r, 40);
        card(u, v);
        vol_row(u, R(v.x + 5, v.y, v.w - 17, v.h));
        cut_top(&r, 8);
    }
    r.h = 40;
    card(u, r);
    light_row(u, R(r.x + 5, r.y, r.w - 17, r.h));
    return h;
}

// ---- widgets ------------------------------------------------------------------------------------
static float down[60], up[60];
static int nspeed;

void speed_note(double rx, double tx) {
    down[nspeed % 60] = rx;
    up[nspeed++ % 60] = tx;
}

static void speed_widget(struct ui *u, struct rect in) {
    float top = 10 << 10;
    for (int i = 0; i < 60; i++) top = MAX(top, MAX(down[i], up[i]));
    int at = nspeed ? (nspeed - 1) % 60 : 0, st = nspeed > 60 ? nspeed % 60 : 0;
    struct rect a = cut_left(&in, in.w / 2 - 8), b;
    cut_left(&in, 16);
    b = in;
    caption(u, cut_top(&a, 18), "Received", 0);
    text_in(u->c, cut_top(&a, 26), A_LEFT, F_BOLD, 16, sfmt("%s/s", size_str(down[at])), T.text);
    graph(u, R(a.x, a.y + 6, a.w, a.h - 6), down, MIN(nspeed, 60), st, top, T.accent);
    caption(u, cut_top(&b, 18), "Sent", 0);
    text_in(u->c, cut_top(&b, 26), A_LEFT, F_BOLD, 16, sfmt("%s/s", size_str(up[at])), T.text);
    graph(u, R(b.x, b.y + 6, b.w, b.h - 6), up, MIN(nspeed, 60), st, top, T.good);
}

static void player_widget(struct ui *u, struct rect in) {
    struct client *c = player_now();
    if (!c) {
        app_icon(u->c, "music", R(in.x, in.y + 2, 38, 38));
        text_in(u->c, R(in.x + 48, in.y + 3, in.w - 100, 19), A_LEFT, F_MED, 13, "Nothing is playing", T.text);
        text_in(u->c, R(in.x + 48, in.y + 21, in.w - 100, 18), A_LEFT, F_REG, 12, "Open Music", T.dim);
        if (icon_button(u, R(in.x + in.w - 34, in.y + 5, 32, 32), "play", "Open Music", 0)) launch_cmd("music");
    } else player_row(u, R(in.x, in.y, in.w, 42), c);
    if (have_audio) vol_row(u, R(in.x, in.y + 44, in.w, 30));
}

static void clips_widget(struct ui *u, struct rect in) {
    struct rect t = cut_top(&in, 24);
    icon(u->c, "paste", R(t.x, t.y + 2, 16, 16), T.accent);
    text_in(u->c, R(t.x + 24, t.y, t.w - 24, 20), A_LEFT, F_BOLD, 13, "Copied", T.text);
    if (!nitem)
        text_wrap(
            u->c, in, 0, F_REG, 12.5f, "What you copy shows up here. A click puts it on the clipboard again.", T.dim);
    for (int i = 0; i < MIN(nitem, 4); i++) {
        struct rect w = R(in.x - 6, in.y + i * 32, in.w + 12, 29);
        const char *ic, *tx = clip_title(&item[i], &ic);
        NOTE("row\t%s", tx);
        int h = ui_hit(u, 6100 + i, w);
        if (h & H_HOVER) round_fill(u->c, w, 8, T.hover);
        text_in(u->c, inset2(w, 6, 0), A_LEFT, F_REG, 12.5f, tx, i ? T.dim : T.text);
        if (!widget_drag(u, W_CLIPS, h) && h & H_CLICK) {
            osd_show("copy", "Copied", -1);
            clip_use(i, false);
            break;
        }
    }
}

static void battery_widget(struct ui *u, struct rect in) {
    if (power.percent < 0) {
        icon(u->c, "zap", R(in.x + 6, in.y + 14, 30, 30), T.dim);
        text_in(u->c, R(in.x + 52, in.y + 10, in.w - 52, 20), A_LEFT, F_MED, 13, "No battery", T.text);
        text_in(u->c, R(in.x + 52, in.y + 30, in.w - 52, 18), A_LEFT, F_REG, 12, "This computer runs on mains", T.dim);
        return;
    }
    battery_draw(u->c, R(in.x + 2, in.y + 2, 60, 56), T.text);
    text_in(u->c, R(in.x + 78, in.y + 4, in.w - 78, 30), A_LEFT, F_BOLD, 23, sfmt("%d%%", power.percent), T.text);
    text_in(u->c, R(in.x + 78, in.y + 35, in.w - 78, 18), A_LEFT, F_REG, 12, power_text(), T.dim);
}

static const struct {
    const char *city, *country, *tz;
} zones[] = { ZONES };

static void world_widget(struct ui *u, struct rect in) {  // the cities of the Clock app
    static struct {
        char city[40];
        const char *tz;
    } c[4];
    static int n;
    static struct timespec at = { -1, 0 };
    struct stat s;
    struct timespec m = stat(config_path("clocks"), &s) ? (struct timespec){ 0 } : s.st_mtim;
    if (m.tv_sec != at.tv_sec || m.tv_nsec != at.tv_nsec) {
        at = m;
        n = 0;
        char *b = read_file(config_path("clocks"), NULL), *sv;
        if (!b) b = strdup("London\nNew York\nTokyo\n");
        for (char *l = strtok_r(b, "\n", &sv); l && n < LEN(c); l = strtok_r(NULL, "\n", &sv))
            for (int i = 0; i < LEN(zones); i++)
                if (!strcmp(zones[i].city, l)) {
                    snprintf(c[n].city, sizeof(c[n].city), "%s", l);
                    c[n++].tz = zones[i].tz;
                    break;
                }
        free(b);
    }
    time_t now = time(NULL);
    struct tm here = *localtime(&now);
    char *was = getenv("TZ") ? strdup(getenv("TZ")) : NULL;
    for (int i = 0; i < n; i++) {
        setenv("TZ", c[i].tz, 1);
        tzset();
        struct tm t = *localtime(&now);
        struct rect w = R(in.x, in.y + i * 30, in.w, 28);
        int d = t.tm_yday - here.tm_yday;
        text_in(u->c, w, A_LEFT, F_MED, 13, c[i].city, T.text);
        text_in(u->c, w, A_RIGHT, F_BOLD, 15,
            P.clock24 ? sfmt("%02d:%02d", t.tm_hour, t.tm_min)
                      : sfmt("%d:%02d %s", (t.tm_hour + 11) % 12 + 1, t.tm_min, t.tm_hour < 12 ? "AM" : "PM"),
            T.text);
        if (d)
            text_in(u->c, R(w.x, w.y, w.w - 72, w.h), A_RIGHT, F_REG, 11, d == 1 || d < -1 ? "tomorrow" : "yesterday",
                T.dim);
    }
    if (was) setenv("TZ", was, 1);
    else unsetenv("TZ");
    tzset();
    free(was);
    if (!n) text_wrap(u->c, in, 0, F_REG, 12.5f, "Add cities in the Clock app.", T.dim);
}

static void launch_quiet(const char *cmd) {  // for helpers without a window: the pointer does not wait for one
    typeof(D.busy) busy = D.busy;
    typeof(D.starting) starting = D.starting;
    launch_cmd(cmd);
    D.busy = busy;
    D.starting = starting;
}

// The diary of the Wellbeing app: a glass of water and the tasks of today
static struct {
    int have, goal, n;
    struct {
        int id, late;
        bool hot;
        char title[100];
    } t[24];
} diary;

static void diary_read(void) {
    static struct timespec at = { -1, 0 };
    static int day_;
    struct stat s;
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s", config_path("wellbeing"));
    struct timespec m = stat(p, &s) ? (struct timespec){ 0 } : s.st_mtim;
    time_t now = time(NULL);
    struct tm l = *localtime(&now), z = { .tm_year = l.tm_year, .tm_mon = l.tm_mon, .tm_mday = l.tm_mday };
    int day = (int)(timegm(&z) / 86400);
    if (m.tv_sec == at.tv_sec && m.tv_nsec == at.tv_nsec && day == day_) return;
    at = m;
    day_ = day;
    diary.have = diary.n = 0;
    diary.goal = 2000;
    char *b = read_file(p, NULL), *sv;
    for (char *w = b ? strtok_r(b, "\n", &sv) : NULL; w; w = strtok_r(NULL, "\n", &sv)) {
        int v[5], n = 0;
        if (sscanf(w, "water %d", v) == 1) diary.goal = MAX(v[0], 100);
        else if (sscanf(w, "day %d %d", v, v + 1) == 2 && v[0] == day) diary.have = v[1];
        else if (diary.n < LEN(diary.t) &&
            sscanf(w, "task %d %d %d %d %d %n", v, v + 1, v + 2, v + 3, v + 4, &n) == 5 && n && !v[4] && v[2] &&
            v[2] <= day) {
            diary.t[diary.n].id = v[0];
            diary.t[diary.n].hot = v[1] & 1;
            diary.t[diary.n].late = day - v[2];
            snprintf(diary.t[diary.n++].title, sizeof(diary.t[0].title), "%s", w + n);
        }
    }
    free(b);
}

static void water_widget(struct ui *u, struct rect in) {
    diary_read();
    float f = clampf((float)diary.have / diary.goal, 0, 1);
    struct rect g = R(in.x + 2, in.y + 2, 44, 74);  // a glass
    struct canvas *c = u->c;
    float x0 = g.x, x1 = g.x + g.w, y0 = g.y, y1 = g.y + g.h, in_ = 7;
    if (f > 0) {
        float y = y1 - 4 - (g.h - 12) * f, k = in_ * (y - y0) / g.h;
        p_begin(c);
        p_move(x0 + k + 3, y);
        p_quad(x0 + g.w * 0.32f, y - 3, x0 + g.w / 2, y);
        p_quad(x0 + g.w * 0.70f, y + 3, x1 - k - 3, y);
        p_line(x1 - in_ - 2, y1 - 4);
        p_line(x0 + in_ + 2, y1 - 4);
        p_close();
        p_fill(RGB(0x38A8F0));
    }
    p_begin(c);
    p_move(x0, y0);
    p_line(x0 + in_, y1);
    p_line(x1 - in_, y1);
    p_line(x1, y0);
    p_stroke(2.2f, T.dim);
    in = R(in.x + 62, in.y, in.w - 62, in.h);
    text_in(c, R(in.x, in.y, in.w, 24), A_LEFT, F_BOLD, 17, sfmt("%.2f l", diary.have / 1000.0), T.text);
    text_in(c, R(in.x, in.y + 23, in.w, 18), A_LEFT, F_REG, 12,
        diary.have >= diary.goal ? "Enough for today" : sfmt("of %.2g litres today", diary.goal / 1000.0), T.dim);
    if (button(u, R(in.x, in.y + 48, in.w / 2 - 4, 28), "plus|Glass", B_SMALL)) launch_quiet("wellbeing --drink 250");
    if (button(u, R(in.x + in.w / 2 + 4, in.y + 48, in.w / 2 - 4, 28), "plus|Bottle", B_SMALL))
        launch_quiet("wellbeing --drink 500");
}

static void tasks_widget(struct ui *u, struct rect in) {
    diary_read();
    struct rect t = cut_top(&in, 26);
    icon(u->c, "check-circle", R(t.x, t.y + 2, 16, 16), T.accent);
    text_in(u->c, R(t.x + 24, t.y, t.w - 60, 20), A_LEFT, F_BOLD, 13, diary.n ? sfmt("Today: %d", diary.n) : "Today",
        T.text);
    if (icon_button(u, R(t.x + t.w - 22, t.y - 3, 26, 26), "plus", "Add a task", 0)) launch_cmd("wellbeing tasks");
    if (!diary.n)
        text_wrap(u->c, in, 0, F_REG, 12.5f,
            "Nothing left to do. Tasks from Vectra Wellbeing show up here on their day.", T.dim);
    for (int i = 0; i < MIN(diary.n, 4); i++) {
        struct rect w = R(in.x - 6, in.y + i * 32, in.w + 12, 29), b = R(w.x + 6, w.y + 6, 17, 17);
        NOTE("row\t%s", diary.t[i].title);
        int h = ui_hit(u, 6200 + i, w);
        if (h & H_HOVER) round_fill(u->c, w, 8, T.hover);
        round_line(u->c, b, 5, 1.5f, h & H_HOVER ? T.accent : T.dim);
        if (h & H_HOVER) icon(u->c, "check", inset(b, 2), T.accent);
        text_in(u->c, R(b.x + 26, w.y, w.w - 40 - (diary.t[i].late ? 34 : 0), w.h), A_LEFT,
            diary.t[i].hot ? F_MED : F_REG, 12.5f, diary.t[i].title, T.text);
        if (diary.t[i].late) text_in(u->c, R(w.x, w.y, w.w - 6, w.h), A_RIGHT, F_REG, 11, "late", T.bad);
        if (!widget_drag(u, W_TASKS, h) && h & H_CLICK) {
            launch_quiet(sfmt("wellbeing --done %d", diary.t[i].id));
            osd_show("check-circle", "Done", -1);
            break;
        }
    }
}

// What another program writes once a day (or for every picture) into a small file.
static const char *cache_path(const char *name) { return sfmt("%s/.cache/aura/%s", home_dir(), name); }

static void quote_widget(struct ui *u, struct rect in) {
    static char q[600];
    static int day = -1, asked = -1;
    int now = tm_now().tm_yday;
    if (day != now) {
        char p[PATH_MAX];
        struct stat s;
        snprintf(p, sizeof(p), "%s", cache_path("quote"));
        bool fresh = !stat(p, &s) && s.st_size > 4 && localtime(&s.st_mtime)->tm_yday == now;
        char *b = fresh ? read_file(p, NULL) : NULL;
        if (b) snprintf(q, sizeof(q), "%s", b), day = now;
        else if (asked != now) launch_quiet("wellbeing --quote-file"), asked = now;
        free(b);
        if (day != now) ui_wake(u, 0.5);
    }
    char *by = strchr(q, '\n');
    icon(u->c, "quote", R(in.x, in.y + 1, 18, 18), T.accent);
    if (!by) return;
    struct rect t = R(in.x + 28, in.y - 1, in.w - 28, in.h - 18);
    float s = 14.5f;
    char line[500];
    snprintf(line, sizeof(line), "%.*s", (int)(by - q), q);
    while (s > 11 && text_wrap(NULL, t, 0, F_SERIF, s, line, T.text) > t.h) s -= 0.5f;
    text_wrap(u->c, t, 0, F_SERIF, s, line, T.text);
    by += strspn(by, " \n");
    text_in(
        u->c, R(t.x, in.y + in.h - 16, t.w, 18), A_RIGHT, F_REG, 12, sfmt("%.*s", (int)strcspn(by, "\n"), by), T.dim);
}

static void photo_widget(struct ui *u, struct rect r) {  // R is the whole widget
    static struct image *m;
    static struct timespec at = { -1, 0 };
    static double asked = -1000;
    char p[PATH_MAX];
    struct stat s;
    snprintf(p, sizeof(p), "%s", cache_path("frame.png"));
    bool there = !stat(p, &s);
    if (there && (s.st_mtim.tv_sec != at.tv_sec || s.st_mtim.tv_nsec != at.tv_nsec)) {
        struct image *n = image_load(p);
        if (n) image_free(m), m = n;
        at = s.st_mtim;
    }
    double t = now_s();
    int h = ui_hit(u, 6300, r);
    bool click = !widget_drag(u, W_PHOTO, h) && h & H_CLICK;
    if (click && !m) launch_cmd("images");
    else if (click || (t - asked > 300 && (!there || time(NULL) - s.st_mtime > 300))) {
        launch_quiet(sfmt("images --frame %dx%d", (int)(r.w * D.s + 0.5f), (int)(r.h * D.s + 0.5f)));
        asked = t;
    }
    if (t - asked < 4) ui_wake(u, 0.25);
    if (m) {
        draw_image(u->c, m, r, 18, 1);
        round_line(u->c, r, 18, 1, 0x30FFFFFF);
    } else {
        icon(u->c, "image", R(r.x + r.w / 2 - 16, r.y + r.h / 2 - 34, 32, 32), T.dim);
        text_in(u->c, R(r.x + 10, r.y + r.h / 2 + 6, r.w - 20, 20), A_CENTER, F_MED, 13, "Picture frame", T.text);
        text_in(u->c, R(r.x + 10, r.y + r.h / 2 + 26, r.w - 20, 18), A_CENTER, F_REG, 12, "shows what is in Pictures",
            T.dim);
    }
}

static void moon_widget(struct ui *u, struct rect in) {
    const double LONG = 29.530588853;
    double age = fmod(((double)time(NULL) - 947182440) / 86400, LONG);  // since the new moon of 6 January 2000
    if (age < 0) age += LONG;
    double f = age / LONG;
    static const char *const N[] = { "New moon", "Waxing crescent", "First quarter", "Waxing moon", "Full moon",
        "Waning moon", "Last quarter", "Waning crescent" };
    int k = age < 1 || age > LONG - 1  ? 0
        : fabs(age - LONG / 2) < 1     ? 4
        : fabs(age - LONG / 4) < 1     ? 2
        : fabs(age - LONG * 3 / 4) < 1 ? 6
        : f < 0.25                     ? 1
        : f < 0.5                      ? 3
        : f < 0.75                     ? 5
                                       : 7;
    float R0 = 30, cx = in.x + R0 + 2, cy = in.y + in.h / 2, e = R0 * (float)cos(f * 2 * M_PI);
    struct canvas *c = u->c;
    disc(c, cx, cy, R0, T.dark ? 0xFF2A3042 : 0xFF56607A);
    bool right = f < 0.5;  // the side with the light
    p_begin(c);
    for (int i = 0; i <= 32; i++) {
        float a = (float)M_PI * i / 32, x = sinf(a) * R0, y = -cosf(a) * R0;
        if (i) p_line(cx + (right ? x : -x), cy + y);
        else p_move(cx, cy - R0);
    }
    for (int i = 32; i >= 0; i--) {
        float a = (float)M_PI * i / 32, x = sinf(a) * e, y = -cosf(a) * R0;
        p_line(cx + (right ? x : -x), cy + y);
    }
    p_close();
    p_fill(RGB(0xF4EFD9));
    static const float SPOT[][3] = { { -.30f, -.35f, .20f }, { .18f, -.10f, .26f }, { -.22f, .30f, .15f },
        { .38f, .38f, .12f }, { .05f, -.62f, .11f } };
    for (int i = 0; i < LEN(SPOT); i++)
        disc(c, cx + SPOT[i][0] * R0, cy + SPOT[i][1] * R0, SPOT[i][2] * R0, 0x14303040);
    double full = LONG / 2 - age;
    if (full < 0) full += LONG;
    int days = (int)(full + 0.5);
    struct rect t = R(in.x + 78, cy - 21, in.w - 78, 20);
    text_in(c, t, A_LEFT, F_BOLD, 14, N[k], T.text);
    text_in(c, R(t.x, t.y + 21, t.w, 18), A_LEFT, F_REG, 12,
        k == 4          ? "Look outside tonight"
            : days == 1 ? "Full tomorrow"
                        : sfmt("Full in %d days", days),
        T.dim);
}

static void passed_widget(struct ui *u, struct rect in) {
    struct tm m = tm_now();
    int leap = (m.tm_year % 4 == 0 && m.tm_year % 100) || (m.tm_year + 1900) % 400 == 0;
    static const u8 L[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    float d = (m.tm_hour * 60 + m.tm_min) / 1440.0f,
          mo = (m.tm_mday - 1 + d) / (L[m.tm_mon] + (m.tm_mon == 1 ? leap : 0)), y = (m.tm_yday + d) / (365 + leap);
    const char *const N[] = { "This day", "This month", "This year" };
    float v[] = { d, mo, y };
    for (int i = 0; i < 3; i++) {
        struct rect w = R(in.x, in.y + i * 33 - 1, in.w, 30);
        text_in(u->c, R(w.x, w.y, w.w, 18), A_LEFT, F_MED, 12.5f, N[i], T.text);
        text_in(u->c, R(w.x, w.y, w.w, 18), A_RIGHT, F_BOLD, 12.5f, sfmt("%d%%", (int)(v[i] * 100)), T.text);
        progress(u, R(w.x, w.y + 20, w.w, 6), v[i]);
    }
}

void parts_widget(struct ui *u, struct rect in, int k) {
    if (k == W_PLAYER) player_widget(u, in);
    else if (k == W_BATTERY) battery_widget(u, in);
    else if (k == W_CLIPS) clips_widget(u, in);
    else if (k == W_SPEED) speed_widget(u, in);
    else if (k == W_WORLD) world_widget(u, in);
    else if (k == W_QUOTE) quote_widget(u, in);
    else if (k == W_WATER) water_widget(u, in);
    else if (k == W_TASKS) tasks_widget(u, in);
    else if (k == W_PHOTO) photo_widget(u, R(0, 0, u->w, u->h));
    else if (k == W_MOON) moon_widget(u, in);
    else if (k == W_PASSED) passed_widget(u, in);
}
