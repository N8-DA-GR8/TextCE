/* BTHCI: terminal UI adapted from JamesFisher24/ti84-bt-terminal */
#include "bt.h"

#include <graphx.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ti/getcsc.h>
#include <usbdrvce.h>

/* Screen layout: 320x240, 8x8 monospace font => 40 cols x 30 rows */
#define TERM_COLS        40
#define LOG_ROWS         25
#define LOG_TOP_ROW      1
#define HINT_ROW         26
#define INPUT_TOP_ROW    27
#define INPUT_ROWS       3
#define FONT_W           8
#define FONT_H           8

#define MAX_MSG_LEN      38   /* TERM_COLS - 2 for "< " prefix */
#define INPUT_MAX_LEN    74   /* Fits cleanly across 2+ lines after "> " */

/* Palette indices */
enum {
    COL_BG = 0,
    COL_TOP_BG,
    COL_HINT_BG,
    COL_INPUT_BG,
    COL_WHITE,
    COL_RX,
    COL_TX,
    COL_SYS,
    COL_ERR,
    COL_DIM,
    COL_TRANSP,
    COL_CURSOR
};

typedef enum {
    INPUT_LOWER = 0,
    INPUT_UPPER,
    INPUT_NUM
} input_mode_t;

typedef enum {
    EOL_CRLF = 0,
    EOL_LF,
    EOL_RAW
} eol_mode_t;

typedef struct {
    char text[TERM_COLS + 1];
    uint8_t color;
} log_line_t;

static const uint16_t term_palette[] = {
    gfx_RGBTo1555(16, 20, 28),    /* COL_BG */
    gfx_RGBTo1555(22, 42, 78),    /* COL_TOP_BG */
    gfx_RGBTo1555(36, 42, 54),    /* COL_HINT_BG */
    gfx_RGBTo1555(28, 34, 46),    /* COL_INPUT_BG */
    gfx_RGBTo1555(235, 240, 245), /* COL_WHITE */
    gfx_RGBTo1555(110, 235, 130), /* COL_RX */
    gfx_RGBTo1555(110, 210, 255), /* COL_TX */
    gfx_RGBTo1555(245, 215, 95),  /* COL_SYS */
    gfx_RGBTo1555(255, 105, 95),  /* COL_ERR */
    gfx_RGBTo1555(150, 160, 175), /* COL_DIM */
    gfx_RGBTo1555(255, 0, 255),   /* COL_TRANSP */
    gfx_RGBTo1555(110, 235, 130), /* COL_CURSOR */
};

static usb_device_t pending = NULL, active = NULL;
static eol_mode_t eol_mode = EOL_CRLF;
static input_mode_t input_mode = INPUT_LOWER;

/* Terminal log ring buffer */
static log_line_t log_lines[LOG_ROWS];
static uint8_t log_head = 0;   /* Next write index */
static uint8_t log_count = 0;  /* Number of valid lines (0..LOG_ROWS) */
static int rx_active_slot = -1;
static uint8_t rx_cur_len = 0;

/* Input line state */
static char input_buf[INPUT_MAX_LEN + 1];
static uint8_t input_len = 0;

static bool dirty = true;

/* -------------------------------------------------------------------------- */
/* Log helpers                                                                */
/* -------------------------------------------------------------------------- */

static void log_clear(void) {
    log_head = 0;
    log_count = 0;
    rx_active_slot = -1;
    rx_cur_len = 0;
    dirty = true;
}

static int log_push_raw(const char *str, uint8_t color) {
    uint8_t slot = log_head;
    size_t i = 0;

    while (i < TERM_COLS && str[i] != '\0') {
        log_lines[slot].text[i] = str[i];
        i++;
    }
    log_lines[slot].text[i] = '\0';
    log_lines[slot].color = color;

    log_head = (uint8_t)((slot + 1) % LOG_ROWS);
    if (log_count < LOG_ROWS) {
        log_count++;
    }
    dirty = true;
    return (int)slot;
}

static void log_line(const char *str, uint8_t color) {
    rx_active_slot = -1;
    rx_cur_len = 0;
    log_push_raw(str, color);
}

static void log_prefixed_wrapped(const char *prefix, const char *msg, uint8_t color) {
    size_t p_len = strlen(prefix);
    size_t max_chunk = TERM_COLS - p_len;
    size_t pos = 0;
    size_t len = strlen(msg);
    char line[TERM_COLS + 1];

    rx_active_slot = -1;
    rx_cur_len = 0;

    if (len == 0) {
        snprintf(line, sizeof(line), "%s", prefix);
        log_push_raw(line, color);
        return;
    }

    while (pos < len) {
        size_t chunk = len - pos;
        if (chunk > max_chunk) {
            chunk = max_chunk;
        }
        memcpy(line, prefix, p_len);
        memcpy(line + p_len, msg + pos, chunk);
        line[p_len + chunk] = '\0';
        log_push_raw(line, color);
        pos += chunk;
    }
}

static void rx_append_bytes(const char *buf, size_t n) {
    for (size_t i = 0; i < n; i++) {
        uint8_t b = (uint8_t)buf[i];
        if (b == '\r') {
            continue;
        }
        if (b == '\n') {
            if (rx_active_slot < 0) {
                log_push_raw("< ", COL_RX);
            }
            rx_active_slot = -1;
            rx_cur_len = 0;
            dirty = true;
            continue;
        }

        char ch;
        if (b == '\t') {
            ch = ' ';
        } else if (b >= 0x20 && b <= 0x7E) {
            ch = (char)b;
        } else {
            ch = '.';
        }

        if (rx_active_slot < 0 || rx_cur_len >= MAX_MSG_LEN) {
            rx_active_slot = log_push_raw("< ", COL_RX);
            rx_cur_len = 0;
        }

        log_line_t *ln = &log_lines[rx_active_slot];
        ln->text[2 + rx_cur_len] = ch;
        rx_cur_len++;
        ln->text[2 + rx_cur_len] = '\0';
        dirty = true;
    }
}

/* -------------------------------------------------------------------------- */
/* Helpers for labels                                                         */
/* -------------------------------------------------------------------------- */

static const char *eol_name(eol_mode_t mode) {
    switch (mode) {
        case EOL_CRLF: return "CRLF";
        case EOL_LF:   return "LF";
        default:       return "RAW";
    }
}

static const char *input_mode_name(input_mode_t mode) {
    switch (mode) {
        case INPUT_LOWER: return "abc";
        case INPUT_UPPER: return "ABC";
        default:          return "123";
    }
}

static void draw_ui(void);
void bt_log(const char *m) { log_line(m, COL_SYS); draw_ui(); }
void bt_rx(const char *d, size_t n) { rx_append_bytes(d, n); }

static usb_error_t usb_event(usb_event_t event, void *data, usb_callback_data_t *cb) {
    (void)cb;
    if (event == USB_DEVICE_CONNECTED_EVENT && !(usb_GetRole() & USB_ROLE_DEVICE))
        usb_ResetDevice(data);
    else if (event == USB_DEVICE_ENABLED_EVENT && !(usb_GetDeviceFlags(data) & USB_IS_HUB))
        pending = data;
    else if (event == USB_DEVICE_DISCONNECTED_EVENT && data == active) {
        bt_Detach();
        active = NULL;
    }
    return USB_SUCCESS;
}

static void send_message(const char *msg) {
    static const char *end[] = { "\r\n", "\n", "" };
    if (!bt_Connected()) { log_line("[ERR] Not connected", COL_ERR); return; }
    if (bt_Write(msg, strlen(msg)) < 0 || bt_Write(end[eol_mode], strlen(end[eol_mode])) < 0)
        log_line("[ERR] Send failed", COL_ERR);
    else
        log_prefixed_wrapped("> ", msg, COL_TX);
}

/* -------------------------------------------------------------------------- */
/* Keypad mapping (TI-84 Plus CE physical ALPHA legends)                      */
/* -------------------------------------------------------------------------- */

static char key_to_char(uint8_t key, input_mode_t mode) {
    if (mode == INPUT_NUM) {
        switch (key) {
            case sk_0:        return '0';
            case sk_1:        return '1';
            case sk_2:        return '2';
            case sk_3:        return '3';
            case sk_4:        return '4';
            case sk_5:        return '5';
            case sk_6:        return '6';
            case sk_7:        return '7';
            case sk_8:        return '8';
            case sk_9:        return '9';
            case sk_DecPnt:   return '.';
            case sk_Add:      return '+';
            case sk_Sub:      return '-';
            case sk_Mul:      return '*';
            case sk_Div:      return '/';
            case sk_LParen:   return '(';
            case sk_RParen:   return ')';
            case sk_Comma:    return ',';
            case sk_Power:    return '^';
            case sk_Store:    return '=';
            case sk_Chs:      return ' ';
            case sk_Math:     return '_';
            case sk_Apps:     return '?';
            case sk_Prgm:     return '!';
            case sk_GraphVar: return ':';
            default:          return 0;
        }
    }

    char c = 0;
    switch (key) {
        case sk_Math:   c = 'a'; break;
        case sk_Apps:   c = 'b'; break;
        case sk_Prgm:   c = 'c'; break;
        case sk_Recip:  c = 'd'; break;
        case sk_Sin:    c = 'e'; break;
        case sk_Cos:    c = 'f'; break;
        case sk_Tan:    c = 'g'; break;
        case sk_Power:  c = 'h'; break;
        case sk_Square: c = 'i'; break;
        case sk_Comma:  c = 'j'; break;
        case sk_LParen: c = 'k'; break;
        case sk_RParen: c = 'l'; break;
        case sk_Div:    c = 'm'; break;
        case sk_Log:    c = 'n'; break;
        case sk_7:      c = 'o'; break;
        case sk_8:      c = 'p'; break;
        case sk_9:      c = 'q'; break;
        case sk_Mul:    c = 'r'; break;
        case sk_Ln:     c = 's'; break;
        case sk_4:      c = 't'; break;
        case sk_5:      c = 'u'; break;
        case sk_6:      c = 'v'; break;
        case sk_Sub:    c = 'w'; break;
        case sk_Store:  c = 'x'; break;
        case sk_1:      c = 'y'; break;
        case sk_2:      c = 'z'; break;
        case sk_0:      return ' ';
        case sk_DecPnt: return ':';
        case sk_Chs:    return '?';
        case sk_3:      return '!';
        case sk_Add:    return '"';
        default:        return 0;
    }

    if (mode == INPUT_UPPER) {
        c = (char)(c - ('a' - 'A'));
    }
    return c;
}

/* -------------------------------------------------------------------------- */
/* Rendering                                                                  */
/* -------------------------------------------------------------------------- */

static void draw_ui(void) {
    char top[TERM_COLS + 1];

    /* Background */
    gfx_FillScreen(COL_BG);

    /* Top status bar */
    gfx_SetColor(COL_TOP_BG);
    gfx_FillRectangle_NoClip(0, 0, GFX_LCD_WIDTH, FONT_H);

    const char *status = bt_Connected() ? "CONNECTED" : active ? "WAITING" : "NO USB";
    gfx_SetTextFGColor(bt_Connected() ? COL_RX : COL_SYS);
    gfx_PrintStringXY(status, 0, 0);
    snprintf(top, sizeof(top), " TI84-BT %s [%s]", eol_name(eol_mode), input_mode_name(input_mode));
    gfx_SetTextFGColor(COL_WHITE);
    gfx_PrintStringXY(top, (int)(strlen(status) * FONT_W), 0);

    /* Scrollable log area (rows 1..25) */
    uint8_t start = (uint8_t)((log_head + LOG_ROWS - log_count) % LOG_ROWS);
    for (uint8_t i = 0; i < log_count; i++) {
        uint8_t idx = (uint8_t)((start + i) % LOG_ROWS);
        gfx_SetTextFGColor(log_lines[idx].color);
        gfx_PrintStringXY(log_lines[idx].text, 0, (LOG_TOP_ROW + i) * FONT_H);
    }

    /* Hint bar (row 26) */
    gfx_SetColor(COL_HINT_BG);
    gfx_FillRectangle_NoClip(0, HINT_ROW * FONT_H, GFX_LCD_WIDTH, FONT_H);
    gfx_SetTextFGColor(COL_DIM);
    gfx_PrintStringXY("Y=:Ping ZOOM:Clr GRAPH:EOL MODE:Quit",
                      0, HINT_ROW * FONT_H);

    /* Input prompt box (rows 27..29) */
    gfx_SetColor(COL_INPUT_BG);
    gfx_FillRectangle_NoClip(0, INPUT_TOP_ROW * FONT_H,
                             GFX_LCD_WIDTH, INPUT_ROWS * FONT_H);

    /* Draw "> " + input_buf wrapped across TERM_COLS */
    gfx_SetTextFGColor(COL_TX);
    gfx_PrintStringXY("> ", 0, INPUT_TOP_ROW * FONT_H);

    gfx_SetTextFGColor(COL_WHITE);
    uint8_t col = 2;
    uint8_t row = INPUT_TOP_ROW;
    for (uint8_t i = 0; i < input_len; i++) {
        gfx_SetTextXY(col * FONT_W, row * FONT_H);
        gfx_PrintChar(input_buf[i]);
        col++;
        if (col >= TERM_COLS) {
            col = 0;
            row++;
        }
    }

    /* Cursor underscore */
    if (row < INPUT_TOP_ROW + INPUT_ROWS) {
        gfx_SetColor(COL_CURSOR);
        gfx_FillRectangle_NoClip(col * FONT_W, row * FONT_H + FONT_H - 2, FONT_W, 2);
    }

    gfx_SwapDraw();
    dirty = false;
}

/* -------------------------------------------------------------------------- */
/* Main                                                                       */
/* -------------------------------------------------------------------------- */

int main(void) {
    gfx_Begin();
    gfx_SetPalette(term_palette, sizeof(term_palette), 0);
    gfx_SetDrawBuffer();
    gfx_SetMonospaceFont(FONT_W);
    gfx_SetTextTransparentColor(COL_TRANSP);
    gfx_SetTextBGColor(COL_TRANSP);
    gfx_SetTextConfig(gfx_text_clip);

    log_line("TI-84 Plus CE Bluetooth Terminal", COL_WHITE);
    log_line("Plug in the OTG + Bluetooth adapter", COL_SYS);
    draw_ui();

    if (usb_Init(usb_event, NULL, NULL, USB_DEFAULT_INIT_FLAGS) != USB_SUCCESS) {
        usb_Cleanup();
        gfx_End();
        return 1;
    }

    bool running = true, was_connected = false;
    while (running) {
        usb_HandleEvents();
        if (pending && !active) {
            usb_device_t dev = pending;
            pending = NULL;
            active = dev;
            int rc = bt_Open(dev);
            if (rc) {
                char m[TERM_COLS + 1];
                snprintf(m, sizeof(m), "[ERR] Adapter init failed: %d", rc);
                log_line(m, COL_ERR);
            } else {
                bt_log("Pair with TI84-BT (PIN 1234)");
            }
        }
        if (active) bt_Poll();
        if (was_connected != bt_Connected()) { was_connected = !was_connected; dirty = true; }

        /* Keyboard handling */
        uint8_t key = os_GetCSC();
        if (key != 0) {
            switch (key) {
                case sk_Mode:
                    running = false;
                    break;

                case sk_Clear:
                    if (input_len > 0) {
                        input_len = 0;
                        input_buf[0] = '\0';
                        dirty = true;
                    } else {
                        running = false;
                    }
                    break;

                case sk_Del:
                    if (input_len > 0) {
                        input_len--;
                        input_buf[input_len] = '\0';
                        dirty = true;
                    }
                    break;

                case sk_Alpha:
                    input_mode = (input_mode_t)((input_mode + 1) % 3);
                    dirty = true;
                    break;

                case sk_Enter:
                    if (input_len > 0) {
                        send_message(input_buf);
                        input_len = 0;
                        input_buf[0] = '\0';
                        dirty = true;
                    } else if (!bt_Connected()) {
                        log_line("[ERR] Not connected", COL_ERR);
                    }
                    break;

                case sk_Yequ:
                    send_message("Hello from TI-84!");
                    break;

                case sk_Zoom:
                    log_clear();
                    break;

                case sk_Graph:
                    eol_mode = (eol_mode_t)((eol_mode + 1) % 3);
                    dirty = true;
                    break;

                default: {
                    char ch = key_to_char(key, input_mode);
                    if (ch != 0 && input_len < INPUT_MAX_LEN) {
                        input_buf[input_len++] = ch;
                        input_buf[input_len] = '\0';
                        dirty = true;
                    }
                    break;
                }
            }
        }

        if (dirty) {
            draw_ui();
        }
    }

    if (active) bt_Close();
    usb_Cleanup();
    gfx_End();
    return 0;
}
