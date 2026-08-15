#ifndef UCOM_H
#define UCOM_H

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define UCOM_VER        L"1.0.0"
#define UCOM_TITLE      L"UCom 串口助手"
#define AUTO_N          8
#define SEND_MAX        8192
#define RX_EDIT_LIMIT   240000

#define WM_APP_RX       (WM_APP + 1)
#define WM_APP_ERR      (WM_APP + 2)

#define IDC_PORT        100
#define IDC_REFRESH     101
#define IDC_BAUD        102
#define IDC_DATA        103
#define IDC_STOP        104
#define IDC_PARITY      105
#define IDC_FLOW        106
#define IDC_OPEN        107
#define IDC_DTR         108
#define IDC_RTS         109
#define IDC_HEX         110
#define IDC_ASCII       111
#define IDC_TIME        112
#define IDC_SCROLL      113
#define IDC_SHOWTX      114
#define IDC_UTF8        115
#define IDC_CLEAR       116
#define IDC_SAVE        117
#define IDC_RSTCNT      118
#define IDC_RX          119
#define IDC_SEND        120
#define IDC_SENDHEX     121
#define IDC_CR          122
#define IDC_LF          123
#define IDC_SEND_BTN    124
#define IDC_INTERVAL    125
#define IDC_AUTO_BTN    126
#define IDC_STATUS      127
#define IDC_LBL_INT     128
#define IDC_LBL_HELP    129
#define IDC_LBL_PORT    130
#define IDC_LBL_BAUD    131
#define IDC_LBL_DATA    132
#define IDC_LBL_STOP    133
#define IDC_LBL_PARITY  134
#define IDC_LBL_FLOW    135
#define IDC_AUTO_CHK    200
#define IDC_AUTO_EDIT   220
#define IDC_AUTO_HEX    240

#endif
