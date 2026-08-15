#ifndef SERIAL_H
#define SERIAL_H

#include "ucom.h"

typedef struct Serial {
    HANDLE h;
    HANDLE stop;
    HANDLE thread;
    HANDLE ev_read;
    HANDLE ev_write;
    HWND   notify;
    UINT   msg_rx;
    UINT   msg_err;
    volatile LONG running;
} Serial;

typedef struct SerialCfg {
    DWORD baud;
    BYTE  bytesize;
    BYTE  stopbits; /* ONESTOPBIT / ONE5STOPBITS / TWOSTOPBITS */
    BYTE  parity;   /* NOPARITY / ODDPARITY / ... */
    BYTE  flow;     /* 0 none, 1 RTS/CTS, 2 XON/XOFF, 3 DTR/DSR */
} SerialCfg;

int  serial_enum_ports(wchar_t names[][16], int max_n);
BOOL serial_open(Serial *s, const wchar_t *port, const SerialCfg *cfg,
                 HWND notify, UINT msg_rx, UINT msg_err);
void serial_close(Serial *s);
BOOL serial_write(Serial *s, const void *data, DWORD len);
BOOL serial_set_lines(Serial *s, BOOL dtr, BOOL rts);
BOOL serial_is_open(const Serial *s);

#endif
