#include "bt.h"
#include <graphx.h>
#include <string.h>
#include <fileioc.h>
#include <stdio.h>
#include <time.h>
#include <ti/getcsc.h>
#include "keys.h"
#include "logo.h"

enum { BG, INK, MUTED, ACCENT, IN_B, SEL, WHITE, CLEARC };
static uint16_t pal[232] = {
    gfx_RGBTo1555(18,19,22), gfx_RGBTo1555(232,232,236), gfx_RGBTo1555(148,150,158),
    gfx_RGBTo1555(0,130,118), gfx_RGBTo1555(42,45,52), gfx_RGBTo1555(30,60,58),
    gfx_RGBTo1555(255,255,255) };
static struct { char id[12]; bool ready; uint8_t data[786]; } av[12];
static char title[21];
static bool searching, found;
static struct { char id[12], name[21], snip[33]; bool unread; } conv[12];
static struct { bool out; char text[161], pic[12]; } msg[15];
static uint8_t image[24010], iw, ih, frames, frame, vmsg, nsaved;
static uint16_t rows;
static char want[12], saved[24][9];
static bool viewing, topsel, waiting;
static uint8_t spin;
static uint16_t off;
static uint8_t nconv, nmsg, sel, len;
static char cur[12], input[151], line[220], status[41] = "Plug in adapter";
static int scroll;
static bool chat, loading, dirty = true, busy;
static input_mode_t mode = INPUT_LOWER;

static void copy(char *d, const char *s, size_t n) { strncpy(d, s, n - 1); d[n - 1] = 0; }
static char *field(char **p) {
    char *s = *p, *t = strchr(s, '\t');
    if (t) { *t = 0; *p = t + 1; } else *p = s + strlen(s);
    return s;
}
static void avatar_row(char *p);
static void var_name(char *n, const char *id) { snprintf(n, 9, "TC%s", id); }
/* Cached picture: width, frame count, then one sprite per frame. */
static const uint8_t *cached(const char *id) {
    char n[9];
    var_name(n, id);
    uint8_t h = ti_Open(n, "r");
    if (!h) return NULL;
    const uint8_t *p = ti_GetDataPtr(h);
    ti_Close(h);
    return p;
}
static void save(void) {
    char n[9];
    var_name(n, want);
    uint8_t h = ti_Open(n, "w"), head[2] = { iw, frames };
    if (!h) return;
    bool ok = ti_Write(head, 2, 1, h) == 1 && ti_Write(image, frames * (2 + iw * ih), 1, h) == 1;
    ti_Close(h);
    if (!ok) ti_Delete(n);
    else if (nsaved < 24) strcpy(saved[nsaved++], n);
}
static void handle_line(char *p) {
    char *k = field(&p);
    if (!strcmp(k, "IS")) {
        uint8_t w = 0;
        char *id = field(&p), *s = field(&p);
        while (*s) w = w * 10 + *s++ - '0';
        frames = *p - '0'; rows = frame = 0; iw = w; ih = w / 4 * 3;
        if (frames < 1 || frames > (w == 80 ? 5 : 1) || (w != 80 && w != 160)) frames = 0;
        if (strcmp(id, want)) frames = 0;
        return;
    }
    if (!strcmp(k, "P")) {
        if (!frames || rows >= frames * ih || strlen(p) != iw) return;
        uint8_t *f = image + (rows / ih) * (2 + iw * ih), *d = f + 2 + (rows % ih) * iw;
        f[0] = iw; f[1] = ih;
        for (uint8_t x = 0; x < iw; x++) d[x] = (uint8_t)p[x] - 16;
        if (++rows == frames * ih) { save(); dirty = true; }
        else if (viewing && rows % 16 == 0) dirty = true;
        return;
    }
    if (!strcmp(k, "A")) { avatar_row(p); return; }
    if (!strcmp(k, "LS")) nconv = 0;
    else if (!strcmp(k, "C") && nconv < 12) {
        copy(conv[nconv].id, field(&p), 12);
        copy(conv[nconv].name, field(&p), 21);
        conv[nconv].unread = *field(&p) == '1';
        copy(conv[nconv++].snip, p, 33);
    } else if (!strcmp(k, "TS")) {
        loading = !strcmp(p, cur);
        if (loading) nmsg = 0;
    } else if (!strcmp(k, "M") && loading && nmsg < 15) {
        msg[nmsg].out = *field(&p) == '1';
        msg[nmsg].pic[0] = 0;
        if (*p == 1) { copy(msg[nmsg].pic, p + 1, 12); p = "[Picture]  Y= to view"; }
        copy(msg[nmsg++].text, p, 161);
    } else if (!strcmp(k, "TE")) loading = false;
    else if (!strcmp(k, "E")) copy(status, p, sizeof(status));
    if (!strcmp(k, "LS") || !strcmp(k, "TS")) busy = true;
    if (!strcmp(k, "LE") || !strcmp(k, "TE")) busy = false;
    if (!strcmp(k, "LE") || !strcmp(k, "E")) waiting = false;
    if (!busy) { if (sel >= nconv) sel = 0; dirty = true; }
}
void bt_log(const char *s) { copy(status, s, sizeof(status)); dirty = true; }
void bt_rx(const char *s, size_t n) {
    static uint8_t at;
    while (n--) {
        char c = *s++;
        if (c == '\n') { line[at] = 0; at = 0; handle_line(line); }
        else if (at < sizeof(line) - 1) line[at++] = c;
    }
}
static void send(const char *a, const char *b, const char *c) {
    const char *part[] = { a, "\t", b, c ? "\t" : "", c ? c : "", "\n" };
    static char out[200];
    out[0] = 0;
    for (uint8_t i = 0; i < 6; i++) strcat(out, part[i]);
    if (bt_Write(out, strlen(out)) < 0) bt_log("Send failed");
}

static void pill(int x, int y, int w, int h, uint8_t color) {
    int r = 8;
    gfx_SetColor(color);
    gfx_FillCircle(x + r, y + r, r); gfx_FillCircle(x + w - r - 1, y + r, r);
    gfx_FillCircle(x + r, y + h - r - 1, r); gfx_FillCircle(x + w - r - 1, y + h - r - 1, r);
    gfx_FillRectangle(x + r, y, w - 2 * r, h);
    gfx_FillRectangle(x, y + r, w, h - 2 * r);
}
static void text(const char *s, int x, int y, uint8_t color) {
    gfx_SetTextFGColor(color);
    gfx_PrintStringXY(s, x, y);
}
/* Length of the next wrapped line (max 28 chars, breaking at a space). */
static uint8_t wrap(const char *s) {
    size_t n = strlen(s);
    if (n <= 28) return n;
    for (uint8_t i = 27; i > 10; i--) if (s[i] == ' ') return i + 1;
    return 28;
}
static void bar(const char *hint) {
    gfx_SetColor(BG);
    gfx_FillRectangle(0, 214, 320, 26);
    pill(4, 216, 312, 20, IN_B);
    if (len) text(input + (len > 33 ? len - 33 : 0), 14, 222, INK);
    else text(hint, 14, 222, MUTED);
    text(mode == INPUT_LOWER ? "abc" : mode == INPUT_UPPER ? "ABC" : "123", 286, 222, ACCENT);
}
static int8_t slot(const char *id) {
    for (uint8_t i = 0; i < 12; i++) if (!strcmp(av[i].id, id)) return i;
    return -1;
}
static void avatar_row(char *p) {
    char *id = field(&p), *r = field(&p);
    uint8_t row = 0;
    while (*r) row = row * 10 + *r++ - '0';
    int8_t a = slot(id);
    if (a < 0) /* reuse a slot that is not in the current list */
        for (uint8_t i = 0; i < 12 && a < 0; i++) {
            uint8_t j = 0;
            while (j < nconv && strcmp(av[i].id, conv[j].id)) j++;
            if (!av[i].id[0] || j == nconv) { a = i; copy(av[i].id, id, 12); }
        }
    if (a < 0 || row > 27 || strlen(p) != 28) return;
    av[a].data[0] = av[a].data[1] = 28;
    for (uint8_t x = 0; x < 28; x++) {
        uint8_t v = p[x];
        av[a].data[2 + row * 28 + x] = v == 255 ? CLEARC : v - 16;
    }
    av[a].ready = row == 27;
    if (row == 27) dirty = true;
}
static void draw_chat(void) {
    int y = 212 + scroll;
    for (int i = nmsg - 1; i >= 0; i--) {
        uint8_t lines = 0, w = 1, n;
        for (const char *s = msg[i].text; *s; s += n, lines++) { n = wrap(s); if (n > w) w = n; }
        if (!lines) lines = 1;
        int h = lines * 10 + 8, bw = w * 8 + 16;
        const uint8_t *pic = msg[i].pic[0] ? cached(msg[i].pic) : NULL;
        if (pic) { h = pic[0] / 4 * 3 + 8; bw = pic[0] + 8; }
        y -= h + 4;
        if (y > 212 || y + h < 24) continue;
        int x = msg[i].out ? 312 - bw : 8;
        pill(x, y, bw, h, msg[i].out ? ACCENT : IN_B);
        if (pic) { gfx_Sprite((gfx_sprite_t *)(pic + 2), x + 4, y + 4); continue; }
        const char *s = msg[i].text;
        for (uint8_t l = 0; *s; l++, s += n) {
            char part[29];
            n = wrap(s);
            copy(part, s, n + 1);
            int ly = y + 5 + l * 10;
            if (ly >= 22 && ly < 206) text(part, x + 8, ly, msg[i].out ? WHITE : INK);
        }
    }
    bar("Text message");
}
static void center(const char *s, int y) { text(s, 160 - 4 * (int)strlen(s), y, MUTED); }
static void draw_list(void) {
    uint8_t fit = searching ? 4 : 5, top = sel >= fit ? sel - fit + 1 : 0;
    for (uint8_t i = top; i < nconv && i < top + fit; i++) {
        int y = 26 + (i - top) * 42;
        if (i == sel && !topsel) pill(4, y, 312, 40, SEL);
        int8_t a = slot(conv[i].id);
        if (a >= 0 && av[a].ready) gfx_TransparentSprite((gfx_sprite_t *)av[a].data, 10, y + 6);
        else {
            gfx_SetColor(ACCENT);
            gfx_FillCircle(24, y + 20, 14);
            gfx_SetTextXY(20, y + 16);
            gfx_SetTextFGColor(WHITE);
            gfx_PrintChar(conv[i].name[0]);
        }
        text(conv[i].name, 46, y + 9, INK);
        text(conv[i].snip, 46, y + 24, conv[i].unread ? INK : MUTED);
        if (conv[i].unread) { gfx_SetColor(ACCENT); gfx_FillCircle(304, y + 12, 4); }
    }
    if (!nconv) center(waiting ? "Loading..." : searching ? "No results" : "No conversations", 110);
}
static void query(void) {
    char n[8];
    snprintf(n, sizeof(n), "%u", off);
    nconv = 0;
    waiting = true;
    send("Q", n, input);
}
/* Open the next picture message, searching from index i in direction step. */
static void show(int i, int step) {
    for (; i >= 0 && i < nmsg; i += step)
        if (msg[i].pic[0]) {
            const uint8_t *c = cached(msg[i].pic);
            viewing = true; vmsg = i; frame = 0;
            if (c) {
                iw = c[0]; ih = iw / 4 * 3; frames = c[1]; rows = frames * ih;
                memcpy(image, c + 2, frames * (2 + iw * ih));
                want[0] = 0;
            } else if (strcmp(want, msg[i].pic) || !frames) { /* not already on its way */
                copy(want, msg[i].pic, 12);
                frames = rows = 0;
                send("I", want, NULL);
            }
            return;
        }
}
static void header(void) {
    const char *st = bt_Connected() ? "connected" : "disconnected";
    gfx_SetColor(chat ? ACCENT : BG);
    gfx_FillRectangle(0, 0, 320, 24);
    if (chat) text(title, 8, 8, WHITE);
    else if (searching) text("Search", 8, 8, INK);
    else {
        gfx_TransparentSprite((const gfx_sprite_t *)logo_data, 3, 4);
        text("TextCE", 22, 8, INK);
        pill(76, 3, 136, 18, topsel ? ACCENT : IN_B);
        text("Search", 120, 8, topsel ? WHITE : MUTED);
    }
    text(st, 316 - 8 * (int)strlen(st), 8, chat ? WHITE : MUTED);
}
static void draw(void) {
    if (viewing) {
        gfx_FillScreen(16);
        if (frames && rows == frames * ih)
            gfx_ScaledSprite_NoClip((gfx_sprite_t *)(image + frame * (2 + iw * ih)), 0, 0, 320 / iw, 320 / iw);
        else {
            char s[32];
            snprintf(s, sizeof(s), "Loading %u%%  CLEAR = back", frames ? rows * 100 / (frames * ih) : 0);
            text(s, 56, 116, WHITE);
        }
        gfx_SwapDraw();
        dirty = false;
        return;
    }
    gfx_FillScreen(BG);
    if (!bt_Connected()) {
        static const int8_t dot[8][2] = {{0,-20},{14,-14},{20,0},{14,14},{0,20},{-14,14},{-20,0},{-14,-14}};
        for (uint8_t i = 0; i < 8; i++) {
            gfx_SetColor(i == spin ? ACCENT : i == (spin + 7) % 8 ? SEL : IN_B);
            gfx_FillCircle(160 + dot[i][0], 112 + dot[i][1], 4);
        }
        center(status, 150);
    } else if (chat) draw_chat();
    else {
        draw_list();
        if (searching) bar("Name or number, then ENTER");
    }
    header();
    gfx_SwapDraw();
    dirty = false;
}
void bt_idle(void) {
    uint8_t s = (clock() / (CLOCKS_PER_SEC / 8)) % 8;
    if (!bt_Connected() && (s != spin || dirty)) { spin = s; draw(); }
}

static usb_device_t pending, active;
static usb_error_t usb_event(usb_event_t e, void *data, usb_callback_data_t *cb) {
    (void)cb;
    if (usb_GetRole() & USB_ROLE_DEVICE) {
        if (e == USB_DEVICE_DISCONNECTED_EVENT && data == active) { bt_Detach(); active = NULL; }
        pending = NULL;
        if (e != USB_DEFAULT_SETUP_EVENT) return USB_SUCCESS;
        bt_log("Computer found: plug in the adapter");
        return USB_IGNORE; /* leave the computer's requests unanswered */
    }
    if (e == USB_DEVICE_CONNECTED_EVENT && !(usb_GetRole() & USB_ROLE_DEVICE)) usb_ResetDevice(data);
    else if (e == USB_DEVICE_ENABLED_EVENT && !(usb_GetDeviceFlags(data) & USB_IS_HUB)) pending = data;
    else if (e == USB_DEVICE_DISCONNECTED_EVENT && data == active) { bt_Detach(); active = NULL; bt_log("Plug in adapter"); }
    return USB_SUCCESS;
}

int main(void) {
    gfx_Begin();
    for (uint16_t i = 0; i < 216; i++)
        pal[16 + i] = gfx_RGBTo1555((i / 36) * 51, (i / 6 % 6) * 51, (i % 6) * 51);
    pal[8] = gfx_RGBTo1555(34, 136, 255);
    gfx_SetPalette(pal, sizeof(pal), 0);
    gfx_SetTransparentColor(CLEARC);
    gfx_SetDrawBuffer();
    gfx_SetMonospaceFont(8);
    gfx_SetTextTransparentColor(CLEARC);
    gfx_SetTextBGColor(CLEARC);
    gfx_SetTextConfig(gfx_text_clip);
    draw();
    bool run = usb_Init(usb_event, NULL, NULL, USB_DEFAULT_INIT_FLAGS) == USB_SUCCESS, was = false;
    while (run) {
        usb_HandleEvents();
        if (pending && !active) {
            active = pending; pending = NULL;
            int rc = bt_Open(active);
            if (rc && rc != -6) bt_log("Adapter init failed"); /* -6 already says why */
            else if (!rc) bt_log("Open TextCE on your phone");
        }
        if (active) bt_Poll();
        if (was != bt_Connected()) {
            was = !was; dirty = true;
            if (was) waiting = true;
            else {
                chat = searching = viewing = topsel = busy = false;
                len = sel = nconv = 0; input[0] = cur[0] = 0;
            }
        }
        bt_idle();

        uint8_t k = os_GetCSC();
        if (k) dirty = true;
        if (k == sk_Mode) run = false;
        else if (viewing) {
            if (k == sk_Clear) viewing = false;
            else if (k == sk_Left) show(vmsg - 1, -1);
            else if (k == sk_Right) show(vmsg + 1, 1);
        } else if (!chat) {
            if (k == sk_Clear && !searching) run = false;
            else if (k == sk_Clear) { searching = false; waiting = true; len = sel = nconv = 0; input[0] = 0; send("L", "", NULL); }
            else if (topsel && k == sk_Enter) {
                topsel = false; searching = found = true; len = sel = 0; input[0] = 0; off = 0; query();
            }
            else if (topsel) { if (k == sk_Down) topsel = false; }
            else if (k == sk_Up && !sel && !searching && bt_Connected()) topsel = true;
            else if (searching && k == sk_Enter && !found) { found = true; sel = 0; off = 0; query(); }
            else if (searching && k == sk_Alpha) mode = (input_mode_t)((mode + 1) % 3);
            else if (searching && k == sk_Del) { if (len) input[--len] = 0; found = false; }
            else if (searching && k && k != sk_Up && k != sk_Down && k != sk_Enter) {
                char ch = key_to_char(k, mode);
                if (ch && len < 30) { input[len++] = ch; input[len] = 0; found = false; }
            }
            else if (k == sk_Up) {
                if (sel) sel--;
                else if (searching && off) { off -= 12; query(); sel = 11; }
            } else if (k == sk_Down) {
                if (sel + 1 < nconv) sel++;
                else if (searching && nconv == 12) { off += 12; sel = 0; query(); }
            }
            else if (k == sk_Enter && nconv) {
                chat = true; searching = false; copy(title, conv[sel].name, 21); nmsg = len = scroll = 0; input[0] = 0;
                copy(cur, conv[sel].id, 12);
                conv[sel].unread = false;
                send("O", cur, NULL);
            }
        } else if (k == sk_Clear) {
            chat = false; cur[0] = 0;
            send("L", "", NULL);
        } else if (k == sk_Yequ) show(nmsg - 1, -1);
        else if (k == sk_Up) scroll += 40;
        else if (k == sk_Down) scroll = scroll > 40 ? scroll - 40 : 0;
        else if (k == sk_Alpha) mode = (input_mode_t)((mode + 1) % 3);
        else if (k == sk_Del) { if (len) input[--len] = 0; }
        else if (k == sk_Enter) {
            if (len && bt_Connected()) { send("S", cur, input); len = scroll = 0; input[0] = 0; }
        } else {
            char c = key_to_char(k, mode);
            if (c && len < 150) { input[len++] = c; input[len] = 0; }
        }
        /* The list can reorder while a chat is open: keep the same thread selected. */
        if (chat) for (uint8_t i = 0; i < nconv; i++) if (!strcmp(conv[i].id, cur)) sel = i;
        if (!bt_Connected()) busy = false;
        if (viewing && frames > 1 && rows == frames * ih) {
            uint8_t f = (clock() / (CLOCKS_PER_SEC / 5)) % frames;
            if (f != frame) { frame = f; dirty = true; }
        }
        if (dirty && !busy) draw();
    }
    if (active) bt_Close();
    usb_Cleanup();
    gfx_End();
    for (uint8_t i = 0; i < nsaved; i++) {
        uint8_t h = ti_Open(saved[i], "r");
        if (h) { ti_SetArchiveStatus(true, h); ti_Close(h); }
    }
    return 0;
}
