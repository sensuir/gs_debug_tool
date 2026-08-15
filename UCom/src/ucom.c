#include "serial.h"
#include <commctrl.h>

#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "comctl32.lib")
#endif

#define IDT_AUTO 1

static WNDPROC g_old_edit;

typedef struct App {
    HINSTANCE inst;
    HWND hwnd;
    HWND hRx;
    HWND hSend;
    HFONT font;
    HFONT fontMono;
    Serial ser;
    unsigned long long rx;
    unsigned long long tx;
    int auto_i;
    BOOL auto_on;
    wchar_t ini[MAX_PATH];
} App;

static App G;

static const wchar_t *kBauds[] = {
    L"1200", L"2400", L"4800", L"9600", L"14400", L"19200", L"38400",
    L"57600", L"115200", L"230400", L"460800", L"921600", L"1000000",
    L"1500000", L"2000000"
};
static const wchar_t *kData[] = { L"5", L"6", L"7", L"8" };
static const wchar_t *kStop[] = { L"1", L"1.5", L"2" };
static const wchar_t *kParity[] = { L"无", L"奇", L"偶", L"标记", L"空格" };
static const wchar_t *kFlow[] = { L"无", L"RTS/CTS", L"XON/XOFF", L"DTR/DSR" };

static HWND mk(HWND p, const wchar_t *cls, const wchar_t *txt, DWORD st, DWORD ex, int id,
               int x, int y, int w, int h)
{
    HWND hw = CreateWindowExW(ex, cls, txt, WS_CHILD | WS_VISIBLE | st,
                              x, y, w, h, p, (HMENU)(INT_PTR)id, G.inst, NULL);
    SendMessageW(hw, WM_SETFONT, (WPARAM)G.font, TRUE);
    return hw;
}

static HWND combo(HWND p, int id, int x, int y, int w, int h, BOOL edit)
{
    DWORD st = WS_TABSTOP | WS_VSCROLL | (edit ? CBS_DROPDOWN : CBS_DROPDOWNLIST);
    return mk(p, L"COMBOBOX", L"", st, 0, id, x, y, w, h);
}

static void fill_combo(HWND h, const wchar_t **items, int n, int sel)
{
    SendMessageW(h, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < n; i++)
        SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)items[i]);
    SendMessageW(h, CB_SETCURSEL, sel, 0);
}

static void combo_text(HWND h, wchar_t *buf, int cap)
{
    GetWindowTextW(h, buf, cap);
}

static int parse_hex(const wchar_t *s, BYTE *out, int max)
{
    int n = 0, half = -1;
    for (; *s; s++) {
        int v = -1;
        wchar_t c = *s;
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' ||
            c == L',' || c == L'-' || c == L':')
            continue;
        if (c == L'0' && (s[1] == L'x' || s[1] == L'X')) {
            s++;
            continue;
        }
        if (c >= L'0' && c <= L'9')
            v = c - L'0';
        else if (c >= L'a' && c <= L'f')
            v = c - L'a' + 10;
        else if (c >= L'A' && c <= L'F')
            v = c - L'A' + 10;
        else
            return -1;
        if (half < 0) {
            half = v;
        } else {
            if (n >= max)
                return -1;
            out[n++] = (BYTE)((half << 4) | v);
            half = -1;
        }
    }
    if (half >= 0)
        return -1;
    return n;
}

static void append_edit(HWND h, const wchar_t *s)
{
    int len = GetWindowTextLengthW(h);
    if (len > RX_EDIT_LIMIT) {
        SendMessageW(h, EM_SETSEL, 0, len / 4);
        SendMessageW(h, EM_REPLACESEL, FALSE, (LPARAM)L"");
        len = GetWindowTextLengthW(h);
    }
    SendMessageW(h, EM_SETSEL, len, len);
    SendMessageW(h, EM_REPLACESEL, FALSE, (LPARAM)s);
    if (IsDlgButtonChecked(G.hwnd, IDC_SCROLL) == BST_CHECKED) {
        SendMessageW(h, EM_SCROLLCARET, 0, 0);
        SendMessageW(h, WM_VSCROLL, SB_BOTTOM, 0);
    }
}

static void log_bytes(const BYTE *d, DWORD n, BOOL tx)
{
    size_t cap;
    wchar_t *out;
    size_t pos = 0;
    BOOL hex, asc;
    UINT cp;

    if (!d || !n)
        return;
    cap = 80 + (size_t)n * 5 + 16;
    out = (wchar_t *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cap * sizeof(wchar_t));
    if (!out)
        return;

#define APP(fmt, ...) do { \
        if (pos + 32 < cap) { \
            int _r = _snwprintf(out + pos, cap - pos, fmt, ##__VA_ARGS__); \
            if (_r > 0) pos += (size_t)_r; \
        } \
    } while (0)

    if (IsDlgButtonChecked(G.hwnd, IDC_TIME) == BST_CHECKED) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        APP(L"[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    }
    APP(tx ? L"→ " : L"← ");
    hex = IsDlgButtonChecked(G.hwnd, IDC_HEX) == BST_CHECKED;
    asc = IsDlgButtonChecked(G.hwnd, IDC_ASCII) == BST_CHECKED;
    if (!hex && !asc)
        asc = TRUE;

    if (hex) {
        for (DWORD i = 0; i < n; i++) {
            APP(L"%02X ", d[i]);
            if ((i + 1) % 32 == 0 && i + 1 < n)
                APP(L"\r\n          ");
        }
    }
    if (hex && asc)
        APP(L"| ");
    if (asc) {
        wchar_t *tmp;
        int wneed;
        cp = (IsDlgButtonChecked(G.hwnd, IDC_UTF8) == BST_CHECKED) ? CP_UTF8 : CP_ACP;
        wneed = MultiByteToWideChar(cp, 0, (const char *)d, (int)n, NULL, 0);
        if (wneed > 0) {
            tmp = (wchar_t *)HeapAlloc(GetProcessHeap(), 0, (size_t)(wneed + 1) * sizeof(wchar_t));
            if (tmp) {
                MultiByteToWideChar(cp, 0, (const char *)d, (int)n, tmp, wneed);
                tmp[wneed] = 0;
                for (int i = 0; i < wneed; i++) {
                    wchar_t c = tmp[i];
                    if (c == 0 || (c < 32 && c != L'\r' && c != L'\n' && c != L'\t'))
                        tmp[i] = L'.';
                }
                if (pos + (size_t)wneed + 4 < cap) {
                    memcpy(out + pos, tmp, (size_t)wneed * sizeof(wchar_t));
                    pos += (size_t)wneed;
                    out[pos] = 0;
                }
                HeapFree(GetProcessHeap(), 0, tmp);
            }
        } else {
            for (DWORD i = 0; i < n; i++) {
                BYTE b = d[i];
                APP(L"%c", (b >= 32 && b < 127) ? (wchar_t)b : L'.');
            }
        }
    }
    APP(L"\r\n");
    append_edit(G.hRx, out);
    HeapFree(GetProcessHeap(), 0, out);
#undef APP
}

static void set_status(const wchar_t *extra)
{
    wchar_t buf[256];
    wchar_t port[32] = L"-";
    wchar_t baud[32] = L"";
    if (G.hwnd) {
        combo_text(GetDlgItem(G.hwnd, IDC_PORT), port, 32);
        combo_text(GetDlgItem(G.hwnd, IDC_BAUD), baud, 32);
    }
    _snwprintf(buf, 256, L" RX %llu    TX %llu    %s %s    %s",
               G.rx, G.tx, port, baud,
               extra ? extra : (serial_is_open(&G.ser) ? L"已打开" : L"未打开"));
    buf[255] = 0;
    if (G.hwnd)
        SetWindowTextW(GetDlgItem(G.hwnd, IDC_STATUS), buf);
}

static void refresh_ports(void)
{
    wchar_t names[64][16];
    wchar_t cur[32] = {0};
    HWND h = GetDlgItem(G.hwnd, IDC_PORT);
    int n, sel = 0;
    combo_text(h, cur, 32);
    n = serial_enum_ports(names, 64);
    SendMessageW(h, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < n; i++) {
        SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)names[i]);
        if (cur[0] && wcscmp(names[i], cur) == 0)
            sel = i;
    }
    if (n > 0)
        SendMessageW(h, CB_SETCURSEL, sel, 0);
}

static void enable_settings(BOOL en)
{
    int ids[] = { IDC_PORT, IDC_REFRESH, IDC_BAUD, IDC_DATA, IDC_STOP, IDC_PARITY, IDC_FLOW };
    for (int i = 0; i < (int)(sizeof(ids) / sizeof(ids[0])); i++)
        EnableWindow(GetDlgItem(G.hwnd, ids[i]), en);
}

static BOOL read_cfg(SerialCfg *cfg)
{
    wchar_t buf[32];
    int sel;
    combo_text(GetDlgItem(G.hwnd, IDC_BAUD), buf, 32);
    cfg->baud = (DWORD)_wtoi(buf);
    if (cfg->baud == 0)
        return FALSE;
    sel = (int)SendMessageW(GetDlgItem(G.hwnd, IDC_DATA), CB_GETCURSEL, 0, 0);
    cfg->bytesize = (BYTE)(sel >= 0 ? 5 + sel : 8);
    sel = (int)SendMessageW(GetDlgItem(G.hwnd, IDC_STOP), CB_GETCURSEL, 0, 0);
    if (sel == 1)
        cfg->stopbits = ONE5STOPBITS;
    else if (sel == 2)
        cfg->stopbits = TWOSTOPBITS;
    else
        cfg->stopbits = ONESTOPBIT;
    sel = (int)SendMessageW(GetDlgItem(G.hwnd, IDC_PARITY), CB_GETCURSEL, 0, 0);
    switch (sel) {
    case 1: cfg->parity = ODDPARITY; break;
    case 2: cfg->parity = EVENPARITY; break;
    case 3: cfg->parity = MARKPARITY; break;
    case 4: cfg->parity = SPACEPARITY; break;
    default: cfg->parity = NOPARITY; break;
    }
    sel = (int)SendMessageW(GetDlgItem(G.hwnd, IDC_FLOW), CB_GETCURSEL, 0, 0);
    cfg->flow = (BYTE)(sel < 0 ? 0 : sel);
    return TRUE;
}

static BOOL do_send_from(HWND hEdit, BOOL hex, BOOL add_cr, BOOL add_lf)
{
    wchar_t wbuf[SEND_MAX];
    BYTE raw[SEND_MAX + 4];
    int wl, n = 0;

    if (!serial_is_open(&G.ser)) {
        MessageBoxW(G.hwnd, L"请先打开串口。", UCOM_TITLE, MB_ICONWARNING);
        return FALSE;
    }
    wl = GetWindowTextW(hEdit, wbuf, SEND_MAX);
    if (wl <= 0)
        return FALSE;
    if (hex) {
        n = parse_hex(wbuf, raw, SEND_MAX);
        if (n < 0) {
            MessageBoxW(G.hwnd, L"HEX 格式错误。请使用空格分隔的十六进制，例如：01 0A FF",
                        UCOM_TITLE, MB_ICONWARNING);
            return FALSE;
        }
    } else {
        UINT cp = (IsDlgButtonChecked(G.hwnd, IDC_UTF8) == BST_CHECKED) ? CP_UTF8 : CP_ACP;
        n = WideCharToMultiByte(cp, 0, wbuf, wl, (char *)raw, SEND_MAX, NULL, NULL);
        if (n <= 0)
            return FALSE;
        if (add_cr && n < SEND_MAX)
            raw[n++] = '\r';
        if (add_lf && n < SEND_MAX)
            raw[n++] = '\n';
    }
    if (n <= 0)
        return FALSE;
    if (!serial_write(&G.ser, raw, (DWORD)n)) {
        MessageBoxW(G.hwnd, L"发送失败。", UCOM_TITLE, MB_ICONERROR);
        return FALSE;
    }
    G.tx += (unsigned long long)n;
    set_status(NULL);
    if (IsDlgButtonChecked(G.hwnd, IDC_SHOWTX) == BST_CHECKED)
        log_bytes(raw, (DWORD)n, TRUE);
    return TRUE;
}

static void send_manual(void)
{
    do_send_from(G.hSend,
                 IsDlgButtonChecked(G.hwnd, IDC_SENDHEX) == BST_CHECKED,
                 IsDlgButtonChecked(G.hwnd, IDC_CR) == BST_CHECKED,
                 IsDlgButtonChecked(G.hwnd, IDC_LF) == BST_CHECKED);
}

static void auto_send_next(void)
{
    int i, k;
    for (k = 0; k < AUTO_N; k++) {
        i = (G.auto_i + k) % AUTO_N;
        if (IsDlgButtonChecked(G.hwnd, IDC_AUTO_CHK + i) != BST_CHECKED)
            continue;
        if (GetWindowTextLengthW(GetDlgItem(G.hwnd, IDC_AUTO_EDIT + i)) <= 0)
            continue;
        G.auto_i = (i + 1) % AUTO_N;
        do_send_from(GetDlgItem(G.hwnd, IDC_AUTO_EDIT + i),
                     IsDlgButtonChecked(G.hwnd, IDC_AUTO_HEX + i) == BST_CHECKED,
                     FALSE, FALSE);
        return;
    }
}

static void stop_auto(void)
{
    G.auto_on = FALSE;
    KillTimer(G.hwnd, IDT_AUTO);
    SetWindowTextW(GetDlgItem(G.hwnd, IDC_AUTO_BTN), L"开始轮询发送");
}

static void start_auto(void)
{
    wchar_t buf[32];
    int ms;
    int enabled = 0;
    if (!serial_is_open(&G.ser)) {
        MessageBoxW(G.hwnd, L"请先打开串口。", UCOM_TITLE, MB_ICONWARNING);
        return;
    }
    for (int i = 0; i < AUTO_N; i++) {
        if (IsDlgButtonChecked(G.hwnd, IDC_AUTO_CHK + i) == BST_CHECKED &&
            GetWindowTextLengthW(GetDlgItem(G.hwnd, IDC_AUTO_EDIT + i)) > 0)
            enabled++;
    }
    if (!enabled) {
        MessageBoxW(G.hwnd, L"请至少勾选一条非空的自动发送内容。", UCOM_TITLE, MB_ICONWARNING);
        return;
    }
    GetWindowTextW(GetDlgItem(G.hwnd, IDC_INTERVAL), buf, 32);
    ms = _wtoi(buf);
    if (ms < 10)
        ms = 10;
    if (ms > 86400000)
        ms = 86400000;
    _snwprintf(buf, 32, L"%d", ms);
    SetWindowTextW(GetDlgItem(G.hwnd, IDC_INTERVAL), buf);
    G.auto_i = 0;
    G.auto_on = TRUE;
    SetWindowTextW(GetDlgItem(G.hwnd, IDC_AUTO_BTN), L"停止轮询发送");
    auto_send_next();
    SetTimer(G.hwnd, IDT_AUTO, (UINT)ms, NULL);
}

static void close_port(void)
{
    stop_auto();
    serial_close(&G.ser);
    SetWindowTextW(GetDlgItem(G.hwnd, IDC_OPEN), L"打开");
    enable_settings(TRUE);
    set_status(L"未打开");
}

static void open_port(void)
{
    wchar_t port[32];
    SerialCfg cfg;
    combo_text(GetDlgItem(G.hwnd, IDC_PORT), port, 32);
    if (!port[0]) {
        MessageBoxW(G.hwnd, L"没有可用串口。", UCOM_TITLE, MB_ICONWARNING);
        return;
    }
    if (!read_cfg(&cfg)) {
        MessageBoxW(G.hwnd, L"波特率无效。", UCOM_TITLE, MB_ICONWARNING);
        return;
    }
    if (!serial_open(&G.ser, port, &cfg, G.hwnd, WM_APP_RX, WM_APP_ERR)) {
        wchar_t msg[160];
        _snwprintf(msg, 160, L"无法打开 %s（错误 %lu）。\n请确认端口未被占用。",
                   port, GetLastError());
        MessageBoxW(G.hwnd, msg, UCOM_TITLE, MB_ICONERROR);
        return;
    }
    serial_set_lines(&G.ser,
                     IsDlgButtonChecked(G.hwnd, IDC_DTR) == BST_CHECKED,
                     IsDlgButtonChecked(G.hwnd, IDC_RTS) == BST_CHECKED);
    SetWindowTextW(GetDlgItem(G.hwnd, IDC_OPEN), L"关闭");
    enable_settings(FALSE);
    set_status(L"已打开");
}

static void save_log(void)
{
    OPENFILENAMEW ofn;
    wchar_t path[MAX_PATH] = L"ucom_log.txt";
    int wlen;
    wchar_t *wbuf;
    char *utf8;
    int ulen;
    HANDLE hf;
    DWORD wr;
    static const BYTE bom[3] = { 0xEF, 0xBB, 0xBF };

    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = G.hwnd;
    ofn.lpstrFilter = L"文本文件 (*.txt)\0*.txt\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"txt";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn))
        return;
    wlen = GetWindowTextLengthW(G.hRx);
    wbuf = (wchar_t *)HeapAlloc(GetProcessHeap(), 0, (size_t)(wlen + 1) * sizeof(wchar_t));
    if (!wbuf)
        return;
    GetWindowTextW(G.hRx, wbuf, wlen + 1);
    ulen = WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, NULL, 0, NULL, NULL);
    utf8 = (char *)HeapAlloc(GetProcessHeap(), 0, (size_t)ulen);
    if (!utf8) {
        HeapFree(GetProcessHeap(), 0, wbuf);
        return;
    }
    WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, utf8, ulen, NULL, NULL);
    hf = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf != INVALID_HANDLE_VALUE) {
        WriteFile(hf, bom, 3, &wr, NULL);
        if (ulen > 1)
            WriteFile(hf, utf8, (DWORD)(ulen - 1), &wr, NULL);
        CloseHandle(hf);
        set_status(L"日志已保存");
    } else {
        MessageBoxW(G.hwnd, L"无法写入文件。", UCOM_TITLE, MB_ICONERROR);
    }
    HeapFree(GetProcessHeap(), 0, utf8);
    HeapFree(GetProcessHeap(), 0, wbuf);
}

static void ini_path(void)
{
    wchar_t *dot;
    GetModuleFileNameW(NULL, G.ini, MAX_PATH);
    dot = wcsrchr(G.ini, L'.');
    if (dot)
        wcscpy(dot, L".ini");
    else
        wcscat(G.ini, L".ini");
}

static void save_ini(void)
{
    wchar_t buf[SEND_MAX + 32];
    wchar_t tmp[32];
    int ids_chk[] = { IDC_HEX, IDC_ASCII, IDC_TIME, IDC_SCROLL, IDC_SHOWTX,
                      IDC_UTF8, IDC_SENDHEX, IDC_CR, IDC_LF, IDC_DTR, IDC_RTS };
    static const wchar_t *keys[] = {
        L"hex", L"ascii", L"time", L"scroll", L"showtx",
        L"utf8", L"sendhex", L"cr", L"lf", L"dtr", L"rts"
    };

    combo_text(GetDlgItem(G.hwnd, IDC_PORT), buf, 32);
    WritePrivateProfileStringW(L"comm", L"port", buf, G.ini);
    combo_text(GetDlgItem(G.hwnd, IDC_BAUD), buf, 32);
    WritePrivateProfileStringW(L"comm", L"baud", buf, G.ini);
    _snwprintf(tmp, 32, L"%d", (int)SendMessageW(GetDlgItem(G.hwnd, IDC_DATA), CB_GETCURSEL, 0, 0));
    WritePrivateProfileStringW(L"comm", L"data", tmp, G.ini);
    _snwprintf(tmp, 32, L"%d", (int)SendMessageW(GetDlgItem(G.hwnd, IDC_STOP), CB_GETCURSEL, 0, 0));
    WritePrivateProfileStringW(L"comm", L"stop", tmp, G.ini);
    _snwprintf(tmp, 32, L"%d", (int)SendMessageW(GetDlgItem(G.hwnd, IDC_PARITY), CB_GETCURSEL, 0, 0));
    WritePrivateProfileStringW(L"comm", L"parity", tmp, G.ini);
    _snwprintf(tmp, 32, L"%d", (int)SendMessageW(GetDlgItem(G.hwnd, IDC_FLOW), CB_GETCURSEL, 0, 0));
    WritePrivateProfileStringW(L"comm", L"flow", tmp, G.ini);

    for (int i = 0; i < (int)(sizeof(ids_chk) / sizeof(ids_chk[0])); i++) {
        WritePrivateProfileStringW(L"ui", keys[i],
                                   IsDlgButtonChecked(G.hwnd, ids_chk[i]) == BST_CHECKED ? L"1" : L"0",
                                   G.ini);
    }
    GetWindowTextW(GetDlgItem(G.hwnd, IDC_INTERVAL), buf, 32);
    WritePrivateProfileStringW(L"auto", L"interval", buf, G.ini);
    GetWindowTextW(G.hSend, buf, SEND_MAX);
    WritePrivateProfileStringW(L"send", L"text", buf, G.ini);

    for (int i = 0; i < AUTO_N; i++) {
        wchar_t key[16], line[SEND_MAX + 16], text[SEND_MAX];
        int en, hx;
        _snwprintf(key, 16, L"item%d", i);
        GetWindowTextW(GetDlgItem(G.hwnd, IDC_AUTO_EDIT + i), text, SEND_MAX);
        en = IsDlgButtonChecked(G.hwnd, IDC_AUTO_CHK + i) == BST_CHECKED;
        hx = IsDlgButtonChecked(G.hwnd, IDC_AUTO_HEX + i) == BST_CHECKED;
        _snwprintf(line, SEND_MAX + 16, L"%d|%d|%s", en, hx, text);
        WritePrivateProfileStringW(L"auto", key, line, G.ini);
    }
}

static void load_ini(void)
{
    wchar_t buf[SEND_MAX + 16];
    int v;
    if (GetPrivateProfileStringW(L"comm", L"port", L"", buf, 32, G.ini) > 0) {
        int n = (int)SendMessageW(GetDlgItem(G.hwnd, IDC_PORT), CB_GETCOUNT, 0, 0);
        int found = 0;
        for (int i = 0; i < n; i++) {
            wchar_t t[32];
            SendMessageW(GetDlgItem(G.hwnd, IDC_PORT), CB_GETLBTEXT, i, (LPARAM)t);
            if (wcscmp(t, buf) == 0) {
                SendMessageW(GetDlgItem(G.hwnd, IDC_PORT), CB_SETCURSEL, i, 0);
                found = 1;
                break;
            }
        }
        if (!found)
            SetWindowTextW(GetDlgItem(G.hwnd, IDC_PORT), buf);
    }
    if (GetPrivateProfileStringW(L"comm", L"baud", L"", buf, 32, G.ini) > 0)
        SetWindowTextW(GetDlgItem(G.hwnd, IDC_BAUD), buf);
    v = GetPrivateProfileIntW(L"comm", L"data", 3, G.ini);
    SendMessageW(GetDlgItem(G.hwnd, IDC_DATA), CB_SETCURSEL, v, 0);
    v = GetPrivateProfileIntW(L"comm", L"stop", 0, G.ini);
    SendMessageW(GetDlgItem(G.hwnd, IDC_STOP), CB_SETCURSEL, v, 0);
    v = GetPrivateProfileIntW(L"comm", L"parity", 0, G.ini);
    SendMessageW(GetDlgItem(G.hwnd, IDC_PARITY), CB_SETCURSEL, v, 0);
    v = GetPrivateProfileIntW(L"comm", L"flow", 0, G.ini);
    SendMessageW(GetDlgItem(G.hwnd, IDC_FLOW), CB_SETCURSEL, v, 0);

    CheckDlgButton(G.hwnd, IDC_HEX, GetPrivateProfileIntW(L"ui", L"hex", 0, G.ini) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(G.hwnd, IDC_ASCII, GetPrivateProfileIntW(L"ui", L"ascii", 1, G.ini) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(G.hwnd, IDC_TIME, GetPrivateProfileIntW(L"ui", L"time", 1, G.ini) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(G.hwnd, IDC_SCROLL, GetPrivateProfileIntW(L"ui", L"scroll", 1, G.ini) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(G.hwnd, IDC_SHOWTX, GetPrivateProfileIntW(L"ui", L"showtx", 1, G.ini) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(G.hwnd, IDC_UTF8, GetPrivateProfileIntW(L"ui", L"utf8", 0, G.ini) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(G.hwnd, IDC_SENDHEX, GetPrivateProfileIntW(L"ui", L"sendhex", 0, G.ini) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(G.hwnd, IDC_CR, GetPrivateProfileIntW(L"ui", L"cr", 0, G.ini) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(G.hwnd, IDC_LF, GetPrivateProfileIntW(L"ui", L"lf", 0, G.ini) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(G.hwnd, IDC_DTR, GetPrivateProfileIntW(L"ui", L"dtr", 1, G.ini) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(G.hwnd, IDC_RTS, GetPrivateProfileIntW(L"ui", L"rts", 1, G.ini) ? BST_CHECKED : BST_UNCHECKED);

    GetPrivateProfileStringW(L"auto", L"interval", L"1000", buf, 32, G.ini);
    SetWindowTextW(GetDlgItem(G.hwnd, IDC_INTERVAL), buf);
    GetPrivateProfileStringW(L"send", L"text", L"", buf, SEND_MAX, G.ini);
    SetWindowTextW(G.hSend, buf);

    for (int i = 0; i < AUTO_N; i++) {
        wchar_t key[16], line[SEND_MAX + 16];
        wchar_t *p1, *p2;
        _snwprintf(key, 16, L"item%d", i);
        GetPrivateProfileStringW(L"auto", key, L"", line, SEND_MAX + 16, G.ini);
        if (!line[0])
            continue;
        p1 = wcschr(line, L'|');
        p2 = p1 ? wcschr(p1 + 1, L'|') : NULL;
        if (!p1 || !p2)
            continue;
        *p1 = 0;
        *p2 = 0;
        CheckDlgButton(G.hwnd, IDC_AUTO_CHK + i, line[0] == L'1' ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(G.hwnd, IDC_AUTO_HEX + i, p1[1] == L'1' ? BST_CHECKED : BST_UNCHECKED);
        SetWindowTextW(GetDlgItem(G.hwnd, IDC_AUTO_EDIT + i), p2 + 1);
    }
}

static int place(HWND parent, int id, int x, int y, int w, int ht)
{
    HWND c = GetDlgItem(parent, id);
    if (c)
        MoveWindow(c, x, y, w, ht, TRUE);
    return x + w;
}

static void layout_top(int cw)
{
    const int g = 10;
    const int y1 = 8, y2 = 42, h = 24, hc = 22;
    int x, right;

    x = 10;
    x = place(G.hwnd, IDC_LBL_PORT, x, y1 + 2, 32, hc) + g;
    x = place(G.hwnd, IDC_PORT, x, y1, 86, 200) + g;
    x = place(G.hwnd, IDC_REFRESH, x, y1, 50, h) + (g + 4);
    x = place(G.hwnd, IDC_LBL_BAUD, x, y1 + 2, 44, hc) + g;
    x = place(G.hwnd, IDC_BAUD, x, y1, 90, 220) + g;
    x = place(G.hwnd, IDC_LBL_DATA, x, y1 + 2, 28, hc) + g;
    x = place(G.hwnd, IDC_DATA, x, y1, 50, 120) + g;
    x = place(G.hwnd, IDC_LBL_STOP, x, y1 + 2, 28, hc) + g;
    x = place(G.hwnd, IDC_STOP, x, y1, 52, 120) + (g + 4);
    x = place(G.hwnd, IDC_LBL_PARITY, x, y1 + 2, 28, hc) + g;
    x = place(G.hwnd, IDC_PARITY, x, y1, 70, 140) + g;
    x = place(G.hwnd, IDC_LBL_FLOW, x, y1 + 2, 28, hc) + g;
    x = place(G.hwnd, IDC_FLOW, x, y1, 88, 140) + g;
    place(G.hwnd, IDC_OPEN, cw - 10 - 76, y1, 76, h);

    x = 10;
    x = place(G.hwnd, IDC_DTR, x, y2, 48, hc) + g;
    x = place(G.hwnd, IDC_RTS, x, y2, 48, hc) + (g + 4);
    x = place(G.hwnd, IDC_HEX, x, y2, 76, hc) + g;
    x = place(G.hwnd, IDC_ASCII, x, y2, 80, hc) + g;
    x = place(G.hwnd, IDC_TIME, x, y2, 68, hc) + g;
    x = place(G.hwnd, IDC_SCROLL, x, y2, 80, hc) + g;
    x = place(G.hwnd, IDC_SHOWTX, x, y2, 80, hc) + g;
    x = place(G.hwnd, IDC_UTF8, x, y2, 58, hc);

    right = cw - 10;
    right -= 80;
    place(G.hwnd, IDC_RSTCNT, right, y2 - 1, 80, h);
    right -= (g + 80);
    place(G.hwnd, IDC_SAVE, right, y2 - 1, 80, h);
    right -= (g + 56);
    place(G.hwnd, IDC_CLEAR, right, y2 - 1, 56, h);
}

static void layout(int cw, int ch)
{
    const int top = 74;
    const int sendH = 32;
    const int autoH = 28 + AUTO_N * 22;
    const int stH = 22;
    int rxH = ch - top - sendH - autoH - stH - 10;
    int y, i, ew;
    if (rxH < 80)
        rxH = 80;
    layout_top(cw);
    MoveWindow(G.hRx, 8, top, cw - 16, rxH, TRUE);
    y = top + rxH + 6;
    ew = cw - 8 - 70 - 44 - 40 - 78 - 12;
    if (ew < 120)
        ew = 120;
    MoveWindow(G.hSend, 8, y, ew, 24, TRUE);
    MoveWindow(GetDlgItem(G.hwnd, IDC_SENDHEX), 8 + ew + 10, y + 2, 52, 20, TRUE);
    MoveWindow(GetDlgItem(G.hwnd, IDC_CR), 8 + ew + 66, y + 2, 40, 20, TRUE);
    MoveWindow(GetDlgItem(G.hwnd, IDC_LF), 8 + ew + 108, y + 2, 40, 20, TRUE);
    MoveWindow(GetDlgItem(G.hwnd, IDC_SEND_BTN), cw - 78, y, 70, 24, TRUE);
    y += sendH;
    MoveWindow(GetDlgItem(G.hwnd, IDC_LBL_INT), 8, y, 80, 22, TRUE);
    MoveWindow(GetDlgItem(G.hwnd, IDC_INTERVAL), 92, y, 64, 22, TRUE);
    MoveWindow(GetDlgItem(G.hwnd, IDC_AUTO_BTN), 168, y, 110, 24, TRUE);
    MoveWindow(GetDlgItem(G.hwnd, IDC_LBL_HELP), 290, y, cw - 298, 22, TRUE);
    y += 28;
    for (i = 0; i < AUTO_N; i++) {
        int ry = y + i * 22;
        MoveWindow(GetDlgItem(G.hwnd, IDC_AUTO_CHK + i), 8, ry, 28, 20, TRUE);
        MoveWindow(GetDlgItem(G.hwnd, IDC_AUTO_EDIT + i), 38, ry, cw - 38 - 58, 20, TRUE);
        MoveWindow(GetDlgItem(G.hwnd, IDC_AUTO_HEX + i), cw - 54, ry, 48, 20, TRUE);
    }
    MoveWindow(GetDlgItem(G.hwnd, IDC_STATUS), 0, ch - stH, cw, stH, TRUE);
}

static LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_KEYDOWN && w == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
        SendMessageW(h, EM_SETSEL, 0, -1);
        return 0;
    }
    if (m == WM_KEYDOWN && w == VK_RETURN) {
        int id = GetDlgCtrlID(h);
        if (id == IDC_SEND) {
            send_manual();
            return 0;
        }
        if (id >= IDC_AUTO_EDIT && id < IDC_AUTO_EDIT + AUTO_N) {
            int i = id - IDC_AUTO_EDIT;
            if (serial_is_open(&G.ser))
                do_send_from(h, IsDlgButtonChecked(G.hwnd, IDC_AUTO_HEX + i) == BST_CHECKED, FALSE, FALSE);
            else
                MessageBoxW(G.hwnd, L"请先打开串口。", UCOM_TITLE, MB_ICONWARNING);
            return 0;
        }
    }
    return CallWindowProcW(g_old_edit, h, m, w, l);
}

static void create_ui(HWND h)
{
    mk(h, L"STATIC", L"端口", SS_CENTERIMAGE, 0, IDC_LBL_PORT, 0, 0, 32, 20);
    combo(h, IDC_PORT, 0, 0, 86, 200, TRUE);
    mk(h, L"BUTTON", L"刷新", WS_TABSTOP | BS_PUSHBUTTON, 0, IDC_REFRESH, 0, 0, 50, 24);
    mk(h, L"STATIC", L"波特率", SS_CENTERIMAGE, 0, IDC_LBL_BAUD, 0, 0, 44, 20);
    combo(h, IDC_BAUD, 0, 0, 90, 220, TRUE);
    mk(h, L"STATIC", L"数据", SS_CENTERIMAGE, 0, IDC_LBL_DATA, 0, 0, 28, 20);
    combo(h, IDC_DATA, 0, 0, 50, 120, FALSE);
    mk(h, L"STATIC", L"停止", SS_CENTERIMAGE, 0, IDC_LBL_STOP, 0, 0, 28, 20);
    combo(h, IDC_STOP, 0, 0, 52, 120, FALSE);
    mk(h, L"STATIC", L"校验", SS_CENTERIMAGE, 0, IDC_LBL_PARITY, 0, 0, 28, 20);
    combo(h, IDC_PARITY, 0, 0, 70, 140, FALSE);
    mk(h, L"STATIC", L"流控", SS_CENTERIMAGE, 0, IDC_LBL_FLOW, 0, 0, 28, 20);
    combo(h, IDC_FLOW, 0, 0, 88, 140, FALSE);
    mk(h, L"BUTTON", L"打开", WS_TABSTOP, 0, IDC_OPEN, 0, 0, 76, 24);

    mk(h, L"BUTTON", L"DTR", WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_DTR, 0, 0, 48, 20);
    mk(h, L"BUTTON", L"RTS", WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_RTS, 0, 0, 48, 20);
    mk(h, L"BUTTON", L"HEX显示", WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_HEX, 0, 0, 76, 20);
    mk(h, L"BUTTON", L"字符显示", WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_ASCII, 0, 0, 80, 20);
    mk(h, L"BUTTON", L"时间戳", WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_TIME, 0, 0, 68, 20);
    mk(h, L"BUTTON", L"自动滚屏", WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_SCROLL, 0, 0, 80, 20);
    mk(h, L"BUTTON", L"显示发送", WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_SHOWTX, 0, 0, 80, 20);
    mk(h, L"BUTTON", L"UTF-8", WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_UTF8, 0, 0, 58, 20);
    mk(h, L"BUTTON", L"清空", WS_TABSTOP, 0, IDC_CLEAR, 0, 0, 56, 24);
    mk(h, L"BUTTON", L"保存日志", WS_TABSTOP, 0, IDC_SAVE, 0, 0, 80, 24);
    mk(h, L"BUTTON", L"计数清零", WS_TABSTOP, 0, IDC_RSTCNT, 0, 0, 80, 24);

    G.hRx = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP |
                            ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_READONLY,
                            8, 58, 700, 240, h, (HMENU)(INT_PTR)IDC_RX, G.inst, NULL);
    SendMessageW(G.hRx, WM_SETFONT, (WPARAM)G.fontMono, TRUE);
    SendMessageW(G.hRx, EM_SETLIMITTEXT, 500000, 0);

    G.hSend = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                              8, 310, 400, 24, h, (HMENU)(INT_PTR)IDC_SEND, G.inst, NULL);
    SendMessageW(G.hSend, WM_SETFONT, (WPARAM)G.font, TRUE);
    SendMessageW(G.hSend, EM_SETLIMITTEXT, SEND_MAX - 1, 0);
    g_old_edit = (WNDPROC)SetWindowLongPtrW(G.hSend, GWLP_WNDPROC, (LONG_PTR)EditProc);
    SetWindowLongPtrW(G.hRx, GWLP_WNDPROC, (LONG_PTR)EditProc);
    mk(h, L"BUTTON", L"HEX", WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_SENDHEX, 420, 312, 52, 20);
    mk(h, L"BUTTON", L"CR", WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_CR, 476, 312, 40, 20);
    mk(h, L"BUTTON", L"LF", WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_LF, 520, 312, 40, 20);
    mk(h, L"BUTTON", L"发送", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, IDC_SEND_BTN, 570, 310, 70, 24);

    mk(h, L"STATIC", L"发送间隔(ms)", SS_CENTERIMAGE, 0, IDC_LBL_INT, 8, 344, 80, 20);
    mk(h, L"EDIT", L"1000", WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE,
       IDC_INTERVAL, 88, 342, 64, 22);
    mk(h, L"BUTTON", L"开始轮询发送", WS_TABSTOP, 0, IDC_AUTO_BTN, 210, 342, 110, 24);
    mk(h, L"STATIC", L"勾选条目将按间隔轮流发送（HEX 模式请填写十六进制）",
       SS_CENTERIMAGE, 0, IDC_LBL_HELP, 330, 344, 400, 20);

    for (int i = 0; i < AUTO_N; i++) {
        wchar_t lab[8];
        HWND he;
        _snwprintf(lab, 8, L"%d", i + 1);
        mk(h, L"BUTTON", lab, WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_AUTO_CHK + i, 8, 370 + i * 22, 28, 20);
        he = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                        38, 370 + i * 22, 600, 20, h, (HMENU)(INT_PTR)(IDC_AUTO_EDIT + i), G.inst, NULL);
        SendMessageW(he, WM_SETFONT, (WPARAM)G.font, TRUE);
        SendMessageW(he, EM_SETLIMITTEXT, SEND_MAX - 1, 0);
        SetWindowLongPtrW(he, GWLP_WNDPROC, (LONG_PTR)EditProc);
        mk(h, L"BUTTON", L"HEX", WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_AUTO_HEX + i, 650, 370 + i * 22, 48, 20);
    }

    mk(h, L"STATIC", L"", SS_LEFT | SS_CENTERIMAGE | SS_SUNKEN, 0, IDC_STATUS, 0, 560, 800, 22);

    fill_combo(GetDlgItem(h, IDC_BAUD), kBauds, (int)(sizeof(kBauds) / sizeof(kBauds[0])), 8);
    fill_combo(GetDlgItem(h, IDC_DATA), kData, 4, 3);
    fill_combo(GetDlgItem(h, IDC_STOP), kStop, 3, 0);
    fill_combo(GetDlgItem(h, IDC_PARITY), kParity, 5, 0);
    fill_combo(GetDlgItem(h, IDC_FLOW), kFlow, 4, 0);
    CheckDlgButton(h, IDC_ASCII, BST_CHECKED);
    CheckDlgButton(h, IDC_TIME, BST_CHECKED);
    CheckDlgButton(h, IDC_SCROLL, BST_CHECKED);
    CheckDlgButton(h, IDC_SHOWTX, BST_CHECKED);
    CheckDlgButton(h, IDC_DTR, BST_CHECKED);
    CheckDlgButton(h, IDC_RTS, BST_CHECKED);
    refresh_ports();
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CREATE:
        G.hwnd = h;
        create_ui(h);
        load_ini();
        set_status(L"未打开");
        return 0;
    case WM_SIZE:
        if (w != SIZE_MINIMIZED)
            layout(LOWORD(l), HIWORD(l));
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)l;
        mm->ptMinTrackSize.x = 980;
        mm->ptMinTrackSize.y = 580;
        return 0;
    }
    case WM_TIMER:
        if (w == IDT_AUTO && G.auto_on)
            auto_send_next();
        return 0;
    case WM_APP_RX: {
        DWORD n = (DWORD)w;
        BYTE *p = (BYTE *)l;
        if (p) {
            G.rx += n;
            log_bytes(p, n, FALSE);
            HeapFree(GetProcessHeap(), 0, p);
            set_status(NULL);
        }
        return 0;
    }
    case WM_APP_ERR: {
        wchar_t msg[128];
        _snwprintf(msg, 128, L"串口读写错误 %lu，已断开。", (unsigned long)w);
        close_port();
        MessageBoxW(h, msg, UCOM_TITLE, MB_ICONWARNING);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(w);
        int code = HIWORD(w);
        if (id == IDC_OPEN && code == BN_CLICKED) {
            if (serial_is_open(&G.ser))
                close_port();
            else
                open_port();
        } else if (id == IDC_REFRESH && code == BN_CLICKED) {
            refresh_ports();
        } else if (id == IDC_SEND_BTN && code == BN_CLICKED) {
            send_manual();
        } else if (id == IDC_CLEAR && code == BN_CLICKED) {
            SetWindowTextW(G.hRx, L"");
        } else if (id == IDC_SAVE && code == BN_CLICKED) {
            save_log();
        } else if (id == IDC_RSTCNT && code == BN_CLICKED) {
            G.rx = G.tx = 0;
            set_status(NULL);
        } else if (id == IDC_AUTO_BTN && code == BN_CLICKED) {
            if (G.auto_on)
                stop_auto();
            else
                start_auto();
        } else if ((id == IDC_DTR || id == IDC_RTS) && code == BN_CLICKED) {
            if (serial_is_open(&G.ser))
                serial_set_lines(&G.ser,
                                 IsDlgButtonChecked(h, IDC_DTR) == BST_CHECKED,
                                 IsDlgButtonChecked(h, IDC_RTS) == BST_CHECKED);
        } else if (id == IDC_PORT && code == CBN_DROPDOWN) {
            refresh_ports();
        }
        return 0;
    }
    case WM_CLOSE:
        save_ini();
        close_port();
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        if (G.font)
            DeleteObject(G.font);
        if (G.fontMono)
            DeleteObject(G.fontMono);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show)
{
    WNDCLASSEXW wc;
    HWND hwnd;
    MSG msg;
    INITCOMMONCONTROLSEX icc;
    NONCLIENTMETRICSW ncm;
    LOGFONTW lf;
    RECT rc = { 0, 0, 1040, 700 };

    (void)prev;
    (void)cmd;
    ZeroMemory(&G, sizeof(G));
    G.inst = inst;
    ini_path();

    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    ZeroMemory(&ncm, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    G.font = CreateFontIndirectW(&ncm.lfMessageFont);
    lf = ncm.lfMessageFont;
    lf.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
    lf.lfHeight = -13;
    wcscpy(lf.lfFaceName, L"Consolas");
    G.fontMono = CreateFontIndirectW(&lf);

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"UComMain";
    wc.hIconSm = wc.hIcon;
    if (!RegisterClassExW(&wc))
        return 1;

    AdjustWindowRectEx(&rc, WS_OVERLAPPEDWINDOW, FALSE, WS_EX_CONTROLPARENT);
    hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, L"UComMain", UCOM_TITLE L"  v" UCOM_VER,
                           WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                           CW_USEDEFAULT, CW_USEDEFAULT,
                           rc.right - rc.left, rc.bottom - rc.top,
                           NULL, NULL, inst, NULL);
    if (!hwnd)
        return 1;
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return (int)msg.wParam;
}
