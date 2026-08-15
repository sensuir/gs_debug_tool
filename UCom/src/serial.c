#include "serial.h"

static int com_num(const wchar_t *s)
{
    if (wcsncmp(s, L"COM", 3) != 0)
        return 0;
    return _wtoi(s + 3);
}

static int cmp_port(const void *a, const void *b)
{
    return com_num((const wchar_t *)a) - com_num((const wchar_t *)b);
}

int serial_enum_ports(wchar_t names[][16], int max_n)
{
    int n = 0;
    DWORD cap = 65536;
    wchar_t *buf = NULL;
    DWORD got = 0;

    for (int attempt = 0; attempt < 4; attempt++) {
        buf = (wchar_t *)HeapAlloc(GetProcessHeap(), 0, cap * sizeof(wchar_t));
        if (!buf)
            return 0;
        got = QueryDosDeviceW(NULL, buf, cap);
        if (got || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            break;
        HeapFree(GetProcessHeap(), 0, buf);
        buf = NULL;
        cap *= 2;
    }
    if (got && buf) {
        for (wchar_t *p = buf; *p; p += wcslen(p) + 1) {
            int num = com_num(p);
            if (num <= 0 || num > 256)
                continue;
            if (n >= max_n)
                break;
            int dup = 0;
            for (int i = 0; i < n; i++) {
                if (wcscmp(names[i], p) == 0) {
                    dup = 1;
                    break;
                }
            }
            if (dup)
                continue;
            wcsncpy(names[n], p, 15);
            names[n][15] = 0;
            n++;
        }
    }
    if (buf)
        HeapFree(GetProcessHeap(), 0, buf);
    if (n > 1)
        qsort(names, (size_t)n, sizeof(names[0]), cmp_port);
    return n;
}

BOOL serial_is_open(const Serial *s)
{
    return s && s->h && s->h != INVALID_HANDLE_VALUE;
}

BOOL serial_set_lines(Serial *s, BOOL dtr, BOOL rts)
{
    if (!serial_is_open(s))
        return FALSE;
    EscapeCommFunction(s->h, dtr ? SETDTR : CLRDTR);
    EscapeCommFunction(s->h, rts ? SETRTS : CLRRTS);
    return TRUE;
}

BOOL serial_write(Serial *s, const void *data, DWORD len)
{
    DWORD n = 0;
    OVERLAPPED ov;

    if (!serial_is_open(s) || !data || !len)
        return FALSE;
    ZeroMemory(&ov, sizeof(ov));
    ov.hEvent = s->ev_write;
    ResetEvent(s->ev_write);
    if (WriteFile(s->h, data, len, &n, &ov))
        return n == len;
    if (GetLastError() != ERROR_IO_PENDING)
        return FALSE;
    if (WaitForSingleObject(s->ev_write, 5000) != WAIT_OBJECT_0) {
        CancelIoEx(s->h, &ov);
        GetOverlappedResult(s->h, &ov, &n, TRUE);
        return FALSE;
    }
    if (!GetOverlappedResult(s->h, &ov, &n, FALSE))
        return FALSE;
    return n == len;
}

static DWORD WINAPI read_thread(void *arg)
{
    Serial *s = (Serial *)arg;
    BYTE chunk[4096];
    BYTE *acc = (BYTE *)HeapAlloc(GetProcessHeap(), 0, 65536);
    DWORD accn = 0;
    OVERLAPPED ov;

    if (!acc)
        return 0;
    ZeroMemory(&ov, sizeof(ov));
    ov.hEvent = s->ev_read;

    while (InterlockedCompareExchange(&s->running, 1, 1)) {
        DWORD n = 0;
        ResetEvent(s->ev_read);
        BOOL ok = ReadFile(s->h, chunk, sizeof(chunk), &n, &ov);
        if (!ok) {
            DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                HANDLE ws[2] = { s->ev_read, s->stop };
                DWORD wr = WaitForMultipleObjects(2, ws, FALSE, INFINITE);
                if (wr == WAIT_OBJECT_0 + 1) {
                    CancelIoEx(s->h, &ov);
                    GetOverlappedResult(s->h, &ov, &n, TRUE);
                    break;
                }
                if (wr != WAIT_OBJECT_0) {
                    CancelIoEx(s->h, &ov);
                    break;
                }
                if (!GetOverlappedResult(s->h, &ov, &n, FALSE)) {
                    err = GetLastError();
                    if (!InterlockedCompareExchange(&s->running, 1, 1))
                        break;
                    if (err == ERROR_OPERATION_ABORTED)
                        continue;
                    PostMessageW(s->notify, s->msg_err, err, 0);
                    break;
                }
            } else if (err == ERROR_ACCESS_DENIED || err == ERROR_INVALID_HANDLE ||
                       err == ERROR_BAD_COMMAND || err == ERROR_DEVICE_REMOVED) {
                PostMessageW(s->notify, s->msg_err, err, 0);
                break;
            } else {
                Sleep(15);
                continue;
            }
        }
        if (n > 0) {
            DWORD room = 65536 - accn;
            if (n > room)
                n = room;
            memcpy(acc + accn, chunk, n);
            accn += n;
            if (accn >= 8192) {
                BYTE *p = (BYTE *)HeapAlloc(GetProcessHeap(), 0, accn);
                if (p) {
                    memcpy(p, acc, accn);
                    if (!PostMessageW(s->notify, s->msg_rx, accn, (LPARAM)p))
                        HeapFree(GetProcessHeap(), 0, p);
                }
                accn = 0;
            }
        } else if (accn > 0) {
            BYTE *p = (BYTE *)HeapAlloc(GetProcessHeap(), 0, accn);
            if (p) {
                memcpy(p, acc, accn);
                if (!PostMessageW(s->notify, s->msg_rx, accn, (LPARAM)p))
                    HeapFree(GetProcessHeap(), 0, p);
            }
            accn = 0;
        }
    }
    if (accn > 0) {
        BYTE *p = (BYTE *)HeapAlloc(GetProcessHeap(), 0, accn);
        if (p) {
            memcpy(p, acc, accn);
            if (!PostMessageW(s->notify, s->msg_rx, accn, (LPARAM)p))
                HeapFree(GetProcessHeap(), 0, p);
        }
    }
    HeapFree(GetProcessHeap(), 0, acc);
    return 0;
}

BOOL serial_open(Serial *s, const wchar_t *port, const SerialCfg *cfg,
                 HWND notify, UINT msg_rx, UINT msg_err)
{
    wchar_t path[32];
    DCB dcb;
    COMMTIMEOUTS to;

    serial_close(s);
    ZeroMemory(s, sizeof(*s));
    _snwprintf(path, 32, L"\\\\.\\%s", port);
    path[31] = 0;

    s->h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                       OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (s->h == INVALID_HANDLE_VALUE) {
        s->h = NULL;
        return FALSE;
    }
    SetupComm(s->h, 8192, 8192);
    PurgeComm(s->h, PURGE_RXCLEAR | PURGE_TXCLEAR | PURGE_RXABORT | PURGE_TXABORT);

    ZeroMemory(&dcb, sizeof(dcb));
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(s->h, &dcb)) {
        CloseHandle(s->h);
        s->h = NULL;
        return FALSE;
    }
    dcb.BaudRate = cfg->baud;
    dcb.ByteSize = cfg->bytesize;
    dcb.StopBits = cfg->stopbits;
    dcb.Parity = cfg->parity;
    dcb.fBinary = TRUE;
    dcb.fParity = (cfg->parity != NOPARITY);
    dcb.fAbortOnError = FALSE;
    dcb.fNull = FALSE;
    dcb.fErrorChar = FALSE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fDsrSensitivity = FALSE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;
    switch (cfg->flow) {
    case 1:
        dcb.fOutxCtsFlow = TRUE;
        dcb.fRtsControl = RTS_CONTROL_HANDSHAKE;
        break;
    case 2:
        dcb.fOutX = TRUE;
        dcb.fInX = TRUE;
        dcb.XonChar = 0x11;
        dcb.XoffChar = 0x13;
        dcb.XonLim = 256;
        dcb.XoffLim = 256;
        break;
    case 3:
        dcb.fOutxDsrFlow = TRUE;
        dcb.fDtrControl = DTR_CONTROL_HANDSHAKE;
        break;
    default:
        break;
    }
    if (!SetCommState(s->h, &dcb)) {
        CloseHandle(s->h);
        s->h = NULL;
        return FALSE;
    }

    ZeroMemory(&to, sizeof(to));
    to.ReadIntervalTimeout = 20;
    to.ReadTotalTimeoutMultiplier = 0;
    to.ReadTotalTimeoutConstant = 80;
    to.WriteTotalTimeoutMultiplier = 0;
    to.WriteTotalTimeoutConstant = 3000;
    SetCommTimeouts(s->h, &to);

    s->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    s->ev_read = CreateEventW(NULL, TRUE, FALSE, NULL);
    s->ev_write = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!s->stop || !s->ev_read || !s->ev_write) {
        serial_close(s);
        return FALSE;
    }
    s->notify = notify;
    s->msg_rx = msg_rx;
    s->msg_err = msg_err;
    s->running = 1;
    s->thread = CreateThread(NULL, 0, read_thread, s, 0, NULL);
    if (!s->thread) {
        serial_close(s);
        return FALSE;
    }
    return TRUE;
}

void serial_close(Serial *s)
{
    if (!s)
        return;
    InterlockedExchange(&s->running, 0);
    if (s->stop)
        SetEvent(s->stop);
    if (s->h && s->h != INVALID_HANDLE_VALUE)
        CancelIoEx(s->h, NULL);
    if (s->thread) {
        WaitForSingleObject(s->thread, 3000);
        CloseHandle(s->thread);
    }
    if (s->h && s->h != INVALID_HANDLE_VALUE)
        CloseHandle(s->h);
    if (s->stop)
        CloseHandle(s->stop);
    if (s->ev_read)
        CloseHandle(s->ev_read);
    if (s->ev_write)
        CloseHandle(s->ev_write);
    ZeroMemory(s, sizeof(*s));
}
