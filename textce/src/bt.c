/* Minimal Bluetooth SPP device: HCI (USB H2) + L2CAP + SDP + RFCOMM. */
#include "bt.h"
#include <fileioc.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define RD16(p) ((uint16_t)((p)[0] | ((uint16_t)(p)[1] << 8)))
#define MTU 200
#define RING 1024

typedef struct {
    usb_endpoint_t ep;
    uint8_t dma[64], ring[RING];
    uint16_t head, tail, max;
    bool intr;
} pipe_t;

static usb_device_t dev;
static usb_endpoint_t acl_out;
static pipe_t evp, aclp;
static uint8_t cfg[512], cmd[260], ev[260], acl[260], tx[260], l2[260];
static uint16_t handle, l2_len;
static struct { uint16_t rcid; uint8_t psm; } ch[3];
static uint8_t dlci, rf_ch, tx_credits, rx_count;
static bool link_up, spp_open;
static struct { uint8_t addr[6], key[16]; } bond;

/* ---------- USB pipes ---------- */
static usb_error_t rx_cb(usb_endpoint_t ep, usb_transfer_status_t st, size_t n,
                         usb_transfer_data_t *data);
static void arm(pipe_t *p) {
    if (p->intr) usb_ScheduleInterruptTransfer(p->ep, p->dma, p->max, rx_cb, p);
    else usb_ScheduleBulkTransfer(p->ep, p->dma, p->max, rx_cb, p);
}
static usb_error_t rx_cb(usb_endpoint_t ep, usb_transfer_status_t st, size_t n,
                         usb_transfer_data_t *data) {
    pipe_t *p = data;
    (void)ep;
    if (!dev || (st & (USB_TRANSFER_NO_DEVICE | USB_TRANSFER_CANCELLED))) return USB_SUCCESS;
    if (st == USB_TRANSFER_COMPLETED)
        for (size_t i = 0; i < n; i++) {
            p->ring[p->head] = p->dma[i];
            p->head = (p->head + 1) % RING;
        }
    arm(p);
    return USB_SUCCESS;
}
/* Pull one whole packet out of a ring. hdr = header size, length at hdr-1 or hdr-2. */
static bool take(pipe_t *p, uint8_t *out, uint8_t hdr) {
    uint16_t have = (p->head + RING - p->tail) % RING, len;
    if (have < hdr) return false;
    len = p->ring[(p->tail + (hdr == 2 ? 1 : 2)) % RING];
    if (hdr == 4) len |= (uint16_t)p->ring[(p->tail + 3) % RING] << 8;
    len += hdr;
    if (len > 260) { p->tail = p->head; return false; }
    if (have < len) return false;
    for (uint16_t i = 0; i < len; i++) {
        out[i] = p->ring[p->tail];
        p->tail = (p->tail + 1) % RING;
    }
    return true;
}

/* ---------- HCI ---------- */
static void hci(uint16_t op, const void *param, uint8_t len) {
    usb_control_setup_t s = { USB_HOST_TO_DEVICE | USB_CLASS_REQUEST | USB_RECIPIENT_DEVICE,
                              0, 0, 0, (uint16_t)(len + 3) };
    cmd[0] = op & 0xFF; cmd[1] = op >> 8; cmd[2] = len;
    if (len) memcpy(cmd + 3, param, len);
    usb_DefaultControlTransfer(dev, &s, cmd, 10, NULL);
}
/* Send a command and wait for its Command Complete (left in ev). */
static bool hci_wait(uint16_t op, const void *param, uint8_t len) {
    hci(op, param, len);
    clock_t end = clock() + 2 * CLOCKS_PER_SEC;
    while (clock() < end) {
        usb_HandleEvents();
        bt_idle();
        if (take(&evp, ev, 2) && ev[0] == 0x0E && RD16(ev + 3) == op) return ev[5] == 0;
    }
    return false;
}
/* Reply carrying the peer address followed by extra bytes. */
static void hci_addr(uint16_t op, const uint8_t *addr, const void *extra, uint8_t n) {
    uint8_t b[32];
    memcpy(b, addr, 6);
    if (n) memcpy(b + 6, extra, n);
    hci(op, b, 6 + n);
}

/* ---------- Realtek patch download (TP-Link UB500) ---------- */
static bool rtl_load(void) {
    uint8_t h = ti_Open("TCFW", "r"), chunk[253];
    if (!h) { bt_log("Install the driver: send TCFW.8xv"); return false; }
    const uint8_t *fw = ti_GetDataPtr(h);
    uint16_t size = ti_GetSize(h);
    ti_Close(h);
    if (!hci_wait(0xFC6D, NULL, 0) || ev[6] != fw[0]) {
        bt_log("TCFW is for another ROM version");
        return false;
    }
    fw++; size--;
    bt_log("Loading Realtek firmware...");
    uint16_t count = (size + 251) / 252;
    for (uint16_t i = 0; i < count; i++) {
        uint8_t n = (i == count - 1) ? size - i * 252 : 252;
        chunk[0] = i > 0x7F ? (i & 0x7F) + 1 : i;
        if (i == count - 1) chunk[0] |= 0x80;
        memcpy(chunk + 1, fw + i * 252, n);
        if (!hci_wait(0xFC20, chunk, n + 1)) { bt_log("Firmware load failed"); return false; }
    }
    return true;
}

/* ---------- L2CAP ---------- */
static void l2_send(uint16_t cid, const uint8_t *d, uint16_t n) {
    size_t done;
    uint16_t h = handle | 0x2000;
    tx[0] = h & 0xFF; tx[1] = h >> 8;
    tx[2] = n + 4; tx[3] = 0;
    tx[4] = n; tx[5] = 0;
    tx[6] = cid & 0xFF; tx[7] = cid >> 8;
    memcpy(tx + 8, d, n);
    usb_BulkTransfer(acl_out, tx, n + 8, 20, &done);
}
static void sig(uint8_t code, uint8_t id, const uint8_t *d, uint8_t n) {
    uint8_t b[24] = { code, id, n, 0 };
    memcpy(b + 4, d, n);
    l2_send(1, b, n + 4);
}
static void signaling(const uint8_t *p) {
    uint8_t code = p[0], id = p[1], i;
    const uint8_t *d = p + 4;
    if (code == 0x02) {                              /* connection request */
        uint8_t psm = d[0];
        for (i = 0; i < 3 && ch[i].psm; i++) {}
        bool ok = i < 3 && d[1] == 0 && (psm == 1 || psm == 3);
        uint8_t r[8] = { ok ? 0x40 + i : 0, 0, d[2], d[3], ok ? 0 : (i < 3 ? 2 : 4), 0, 0, 0 };
        sig(0x03, id, r, 8);
        if (!ok) return;
        ch[i].psm = psm; ch[i].rcid = RD16(d + 2);
        uint8_t c[8] = { d[2], d[3], 0, 0, 1, 2, MTU, 0 };
        sig(0x04, 0x80 + i, c, 8);
    } else if (code == 0x04) {                       /* config request */
        i = d[0] - 0x40;
        if (i >= 3) return;
        uint8_t r[6] = { ch[i].rcid & 0xFF, ch[i].rcid >> 8, 0, 0, 0, 0 };
        sig(0x05, id, r, 6);
    } else if (code == 0x06) {                       /* disconnect */
        i = d[0] - 0x40;
        sig(0x07, id, d, 4);
        if (i < 3) {
            if (ch[i].psm == 3) spp_open = false;
            ch[i].psm = 0;
        }
    } else if (code == 0x08) {
        sig(0x09, id, NULL, 0);
    } else if (code == 0x0A) {                       /* information request */
        uint8_t r[12] = { d[0], 0 };
        uint8_t n = 4;
        if (d[0] == 2) n = 8;
        else if (d[0] == 3) { n = 12; r[4] = 2; }
        else r[2] = 1;
        sig(0x0B, id, r, n);
    }
}

/* ---------- SDP ---------- */
static const uint8_t record[] = { 0x35, 0x31,
    0x09,0x00,0x00, 0x0A,0x00,0x01,0x00,0x01,
    0x09,0x00,0x01, 0x35,0x03,0x19,0x11,0x01,
    0x09,0x00,0x04, 0x35,0x0C, 0x35,0x03,0x19,0x01,0x00, 0x35,0x05,0x19,0x00,0x03,0x08,0x01,
    0x09,0x00,0x05, 0x35,0x03,0x19,0x10,0x02,
    0x09,0x01,0x00, 0x25,0x03,'S','P','P' };

static bool wants_spp(const uint8_t *d, uint16_t n) {
    for (uint16_t i = 0; i + 2 < n; i++) {
        if (d[i] == 0x19 && ((d[i+1] == 0x11 && d[i+2] == 0x01) || (d[i+1] == 0x10 && d[i+2] == 0x02)
            || (d[i+1] == 0x01 && d[i+2] == 0x00) || (d[i+1] == 0 && d[i+2] == 3))) return true;
        if (d[i] == 0x1C && i + 4 < n && d[i+3] == 0x11 && d[i+4] == 0x01) return true;
    }
    return false;
}
static void sdp(uint16_t cid, const uint8_t *p, uint16_t n) {
    uint8_t r[80], len = 0, *q = r + 5;
    bool hit = wants_spp(p + 5, n - 5);
    if (p[0] == 0x02) {                              /* service search */
        const uint8_t a[] = { 0, 1, 0, 1, 0, 1, 0, 1, 0 };
        if (hit) { memcpy(q, a, 9); len = 9; }
        else { memset(q, 0, 5); len = 5; }
    } else if (p[0] == 0x04 || p[0] == 0x06) {       /* attribute / search+attribute */
        uint8_t wrap = p[0] == 0x06 ? 2 : 0;
        uint8_t body = (p[0] == 0x04 || hit) ? sizeof(record) : 0;
        uint8_t total = body + wrap;
        q[0] = 0; q[1] = total;
        if (wrap) { q[2] = 0x35; q[3] = body; }
        memcpy(q + 2 + wrap, record, body);
        q[2 + total] = 0;
        len = total + 3;
    } else return;
    r[0] = p[0] + 1; r[1] = p[1]; r[2] = p[2]; r[3] = 0; r[4] = len;
    l2_send(cid, r, len + 5);
}

/* ---------- RFCOMM ---------- */
static uint8_t fcs(const uint8_t *d, uint8_t n) {
    uint8_t c = 0xFF;
    while (n--) {
        c ^= *d++;
        for (uint8_t i = 0; i < 8; i++) c = (c & 1) ? (c >> 1) ^ 0xE0 : c >> 1;
    }
    return 0xFF - c;
}
static void rf_send(uint8_t addr, uint8_t ctl, const uint8_t *d, uint8_t n, int credit) {
    uint8_t f[140] = { addr, ctl, (uint8_t)((n << 1) | 1) };
    uint8_t at = 3;
    if (credit >= 0) f[at++] = credit;
    if (n) memcpy(f + at, d, n);
    f[at + n] = fcs(f, (ctl & 0xEF) == 0xEF ? 2 : 3);
    l2_send(ch[rf_ch].rcid, f, at + n + 1);
}
static void mux(const uint8_t *m, uint8_t n) {
    uint8_t type = m[0], vlen = m[1] >> 1, r[16];
    if (!(type & 2) || n < 2 || vlen > 12) return;   /* only answer commands */
    memcpy(r, m, vlen + 2);
    r[0] = type & ~2;
    if (type == 0x83) {                              /* parameter negotiation */
        bool cbfc = (r[3] & 0xF0) == 0xF0;
        tx_credits = cbfc ? r[9] : 255;
        r[3] = cbfc ? 0xE0 : 0;
        if (RD16(r + 6) > 127) { r[6] = 127; r[7] = 0; }
        r[9] = cbfc ? 7 : 0;
    }
    rf_send(0x01, 0xEF, r, vlen + 2, -1);
}
static void rfcomm(const uint8_t *p, uint16_t n) {
    uint8_t addr = p[0], ctl = p[1], d = addr >> 2, at = 3;
    uint16_t len = p[2] >> 1;
    if (n < 4) return;
    if (!(p[2] & 1)) { len |= (uint16_t)p[3] << 7; at = 4; }
    if (ctl == 0x3F) {                               /* SABM */
        rf_send(addr, 0x73, NULL, 0, -1);
        if (d) {
            dlci = d; spp_open = true; rx_count = 0;
            uint8_t msc[4] = { 0xE3, 0x05, (uint8_t)((d << 2) | 3), 0x8D };
            rf_send(0x01, 0xEF, msc, 4, -1);
            bt_log("Serial port open");
        }
    } else if (ctl == 0x53) {                        /* DISC */
        rf_send(addr, 0x73, NULL, 0, -1);
        if (!d || d == dlci) { spp_open = false; bt_log("Serial port closed"); }
    } else if ((ctl & 0xEF) == 0xEF) {               /* UIH */
        if (!d) { mux(p + at, len); return; }
        if (ctl & 0x10) {
            if (tx_credits != 255) tx_credits += p[at];
            at++;
        }
        if (len && at + len < n) {
            bt_rx((const char *)p + at, len);
            if (++rx_count >= 4) {                   /* give the peer more credit */
                rf_send((dlci << 2) | 1, 0xFF, NULL, 0, rx_count);
                rx_count = 0;
            }
        }
    }
}

/* ---------- event handling ---------- */
static void reset_link(void) {
    link_up = spp_open = false;
    l2_len = 0;
    memset(ch, 0, sizeof(ch));
}
static void event(void) {
    const uint8_t *p = ev + 2;
    uint8_t h;
    switch (ev[0]) {
        case 0x04: { uint8_t role = 1; hci_addr(0x0409, p, &role, 1); break; }
        case 0x03:
            if (p[0] == 0) { handle = RD16(p + 1) & 0x0FFF; link_up = true; bt_log("Link up"); }
            break;
        case 0x05: reset_link(); bt_log("Link down; waiting"); break;
        case 0x16: { uint8_t pin[17] = { 4, '1', '2', '3', '4' }; hci_addr(0x040D, p, pin, 17); break; }
        case 0x17:
            if (!memcmp(p, bond.addr, 6)) hci_addr(0x040B, p, bond.key, 16);
            else hci_addr(0x040C, p, NULL, 0);
            break;
        case 0x18:
            memcpy(&bond, p, sizeof(bond));
            if ((h = ti_Open("TCKEY", "w"))) { ti_Write(&bond, sizeof(bond), 1, h); ti_Close(h); }
            bt_log("Paired");
            break;
        case 0x31: { uint8_t io[3] = { 3, 0, 4 }; hci_addr(0x042B, p, io, 3); break; }
        case 0x33: hci_addr(0x042C, p, NULL, 0); break;
    }
}
static void data_in(void) {
    uint16_t flags = acl[1] & 0x30, n = RD16(acl + 2);
    if (flags != 0x10) l2_len = 0;                   /* start of an L2CAP frame */
    if (l2_len + n > sizeof(l2)) { l2_len = 0; return; }
    memcpy(l2 + l2_len, acl + 4, n);
    l2_len += n;
    if (l2_len < 4 || l2_len < RD16(l2) + 4) return;
    uint16_t len = RD16(l2), cid = RD16(l2 + 2);
    l2_len = 0;
    if (cid == 1) signaling(l2 + 4);
    else if (cid >= 0x40 && cid < 0x43 && ch[cid - 0x40].psm) {
        uint8_t i = cid - 0x40;
        if (ch[i].psm == 1) sdp(ch[i].rcid, l2 + 4, len);
        else { rf_ch = i; rfcomm(l2 + 4, len); }
    }
}

/* ---------- public ---------- */
int bt_Open(usb_device_t d) {
    size_t total = usb_GetConfigurationDescriptorTotalLength(d, 0), got;
    if (!total || total > sizeof(cfg)) return -1;
    if (usb_GetConfigurationDescriptor(d, 0, (usb_configuration_descriptor_t *)cfg, total, &got)
        || usb_SetConfiguration(d, (usb_configuration_descriptor_t *)cfg, got)) return -2;
    memset(&evp, 0, sizeof(evp)); memset(&aclp, 0, sizeof(aclp));
    evp.ep = usb_GetDeviceEndpoint(d, 0x81); evp.max = 16; evp.intr = true;
    aclp.ep = usb_GetDeviceEndpoint(d, 0x82); aclp.max = 64;
    acl_out = usb_GetDeviceEndpoint(d, 0x02);
    if (!evp.ep || !aclp.ep || !acl_out) return -3;
    dev = d;
    reset_link();
    arm(&evp); arm(&aclp);

    if (!hci_wait(0x0C03, NULL, 0)) return -4;       /* reset */
    if (!hci_wait(0x1001, NULL, 0)) return -5;       /* local version */
    char s[40];
    snprintf(s, sizeof(s), "Chip mfr %u sub %04X", RD16(ev + 10), RD16(ev + 12));
    bt_log(s);
    if (RD16(ev + 10) == 93 && RD16(ev + 12) == 0x8761 && !rtl_load()) return -6;

    static const uint8_t mask[8] = { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x3F };
    static const uint8_t cod[3] = { 0x00, 0x1F, 0x00 };
    static uint8_t name[248] = "TextCE";
    uint8_t on = 1, scan = 3;
    hci_wait(0x0C01, mask, 8);
    hci_wait(0x0C13, name, 248);
    hci_wait(0x0C24, cod, 3);
    hci_wait(0x0C56, &on, 1);
    if (!hci_wait(0x0C1A, &scan, 1)) return -7;      /* discoverable */
    uint8_t h = ti_Open("TCKEY", "r");
    if (h) { ti_Read(&bond, sizeof(bond), 1, h); ti_Close(h); }
    return 0;
}
void bt_Poll(void) {
    if (!dev) return;
    while (take(&evp, ev, 2)) event();
    while (take(&aclp, acl, 4)) if (link_up) data_in();
}
bool bt_Connected(void) { return dev && spp_open; }
int bt_Write(const void *data, size_t n) {
    const uint8_t *s = data;
    size_t sent = 0;
    while (sent < n) {
        clock_t end = clock() + CLOCKS_PER_SEC;
        while (spp_open && !tx_credits && clock() < end) { usb_HandleEvents(); bt_Poll(); }
        if (!spp_open || !tx_credits) return -1;
        uint8_t c = n - sent > 100 ? 100 : n - sent;
        rf_send((dlci << 2) | 1, 0xEF, s + sent, c, -1);
        if (tx_credits != 255) tx_credits--;
        sent += c;
    }
    return sent;
}
void bt_Close(void) {
    if (dev && link_up) {
        uint8_t b[3] = { handle & 0xFF, handle >> 8, 0x13 };
        hci(0x0406, b, 3);
    }
    if (dev) hci_wait(0x0C03, NULL, 0);
    dev = NULL;
    reset_link();
}
void bt_Detach(void) { dev = NULL; reset_link(); }
