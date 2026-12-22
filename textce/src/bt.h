#ifndef BT_H
#define BT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <usbdrvce.h>
int  bt_Open(usb_device_t dev);            /* 0 on success */
void bt_Poll(void);                        /* call often, outside USB callbacks */
bool bt_Connected(void);                   /* serial channel is open */
int  bt_Write(const void *data, size_t n); /* bytes sent, or -1 */
void bt_Close(void);
void bt_Detach(void);                      /* adapter was unplugged */
/* provided by main.c */
void bt_idle(void);
void bt_log(const char *s);
void bt_rx(const char *s, size_t n);
#endif
