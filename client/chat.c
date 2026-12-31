#include "chat.h"
#include "net.h"
#include "persist.h"

#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <time.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WM_CHAT_TEXT   (WM_APP + 1)   
#define WM_CHAT_FILE   (WM_APP + 2)   

#define CHAT_CLASS   L"AbricotheChat"
#define CHAT_TITLE   L"SOHBET"

#define CHAT_BG      RGB(10, 0, 0)      /* #0a0000 */
#define CHAT_PANEL   RGB(20, 0, 0)      /* #140000 */
#define CHAT_TEXT    RGB(255, 46, 46)   /* #ff2e2e */
#define CHAT_DIM     RGB(113, 113, 122) /* #71717a */
#define CHAT_BORDER  RGB(127, 29, 29)   /* #7f1d1d */
#define CHAT_BTN_BG  RGB(127, 29, 29)   /* #7f1d1d */
#define CHAT_BTN_HOVER RGB(193, 18, 31) /* #c1121f */

#define CHAT_MAX_FILE (20u * 1024u * 1024u)   
#define CHAT_MAX_QUEUE  1000                   

typedef struct qent {
    struct qent *next;
    int          kind;  
    long long    ts;    
    char        *name;   
    unsigned char *data; 
    size_t       len;   
} qent_t;

static CRITICAL_SECTION g_qcs;
static qent_t *g_qhead = NULL;
static qent_t *g_qtail = NULL;
static size_t g_qcount = 0;

static long long unix_now(void)
{
    FILETIME ft;
    ULARGE_INTEGER u;
    GetSystemTimePreciseAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (long long)((u.QuadPart / 10000000ULL) - 11644473600ULL);
}

static void q_push_text(const char *utf8)
{
    qent_t *e;
    size_t n = strlen(utf8);
    if (n == 0)
        return;
    EnterCriticalSection(&g_qcs);
    if (g_qcount >= CHAT_MAX_QUEUE) {
        qent_t *old = g_qhead;
        if (old) {
            g_qhead = old->next;
            if (!g_qhead) g_qtail = NULL;
            g_qcount--;
            free(old->name);
            free(old->data);
            free(old);
        }
    }
    e = (qent_t *)calloc(1, sizeof(*e));
    if (e) {
        e->kind = 0;
        e->ts = unix_now();
        e->data = (unsigned char *)malloc(n + 1);
        if (e->data) {
            memcpy(e->data, utf8, n);
            e->data[n] = '\0';
            e->len = n;
            if (g_qtail) g_qtail->next = e; else g_qhead = e;
            g_qtail = e;
            g_qcount++;
        } else {
            free(e);
        }
    }
    LeaveCriticalSection(&g_qcs);
}

static void q_push_file(const char *name, const unsigned char *data, size_t len)
{
    qent_t *e;
    EnterCriticalSection(&g_qcs);
    if (g_qcount >= CHAT_MAX_QUEUE) {
        qent_t *old = g_qhead;
        if (old) {
            g_qhead = old->next;
            if (!g_qhead) g_qtail = NULL;
            g_qcount--;
            free(old->name);
            free(old->data);
            free(old);
        }
    }
    e = (qent_t *)calloc(1, sizeof(*e));
    if (e) {
        e->kind = 1;
        e->ts = unix_now();
        e->name = _strdup(name ? name : "dosya.bin");
        e->data = (unsigned char *)malloc(len ? len : 1);
        if (e->name && e->data) {
            memcpy(e->data, data, len);
            e->len = len;
            if (g_qtail) g_qtail->next = e; else g_qhead = e;
            g_qtail = e;
            g_qcount++;
        } else {
            free(e->name);
            free(e->data);
            free(e);
        }
    }
    LeaveCriticalSection(&g_qcs);
}

void chat_queue_text(const char *utf8)
{
    q_push_text(utf8);
}

void chat_queue_file(const char *name, const unsigned char *data, size_t len)
{
    q_push_file(name, data, len);
}

static void stamp_buf(char *out, size_t cap)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    _snprintf(out, cap, "[%02u:%02u:%02u]",
              (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond);
    out[cap - 1] = '\0';
}

typedef struct {
    char *b;
    size_t len;
    size_t cap;
} hbuf_t;

static CRITICAL_SECTION g_hcs;
static hbuf_t g_hist;

static void hist_appendf(const char *fmt, ...)
{
    va_list ap;
    char tmp[1024];
    int n;
    size_t need;

    va_start(ap, fmt);
    n = _vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    tmp[sizeof(tmp) - 1] = '\0';
    n = (int)strlen(tmp);

    EnterCriticalSection(&g_hcs);
    need = g_hist.len + n + 1;
    if (need > g_hist.cap) {
        size_t ncap = g_hist.cap ? g_hist.cap * 2 : 4096;
        char *nb;
        while (ncap < need) ncap *= 2;
        nb = (char *)realloc(g_hist.b, ncap);
        if (!nb) { LeaveCriticalSection(&g_hcs); return; }
        g_hist.b = nb;
        g_hist.cap = ncap;
    }
    memcpy(g_hist.b + g_hist.len, tmp, (size_t)n);
    g_hist.len += n;
    g_hist.b[g_hist.len] = '\0';
    LeaveCriticalSection(&g_hcs);
}

static void hist_add_text(int from_operator, const char *utf8)
{
    char stamp[32];
    stamp_buf(stamp, sizeof(stamp));
    if (from_operator)
        hist_appendf("%s OPERATÖR: %s\r\n", stamp, utf8);
    else
        hist_appendf("%s SEN: %s\r\n", stamp, utf8);
}

static void hist_add_file(const char *name, const char *path)
{
    char stamp[32];
    stamp_buf(stamp, sizeof(stamp));
    hist_appendf("%s DOSYA: %s → %s\r\n", stamp, name ? name : "?", path ? path : "-");
}

static HWND   g_hwnd = NULL;
static HWND   g_edit = NULL;
static HWND   g_list = NULL;
static HWND   g_input = NULL;
static HBRUSH g_bgBrush = NULL;
static CRITICAL_SECTION g_wcs;   
static volatile LONG g_running = 0;

static void edit_add_wide(const wchar_t *wtext)
{
    int len;
    if (!g_edit || !wtext) return;
    len = (int)GetWindowTextLengthW(g_edit);
    SendMessageW(g_edit, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    SendMessageW(g_edit, EM_REPLACESEL, (WPARAM)FALSE, (LPARAM)wtext);
    SendMessageW(g_edit, EM_LINESCROLL, (WPARAM)0, (LPARAM)10000);
}

static void ui_add_text(int from_operator, const char *utf8)
{
    char stamp[32];
    wchar_t wstamp[32];
    wchar_t *wlabel, *wtext;
    wchar_t *line;
    int n;

    stamp_buf(stamp, sizeof(stamp));
    n = MultiByteToWideChar(CP_UTF8, 0, stamp, -1, NULL, 0);
    MultiByteToWideChar(CP_UTF8, 0, stamp, -1, wstamp, n);

    wlabel = from_operator ? L" OPERATÖR: " : L" SEN: ";
    wtext = util_utf8_to_wide(utf8);
    if (!wtext) return;

    line = (wchar_t *)malloc((wcslen(wstamp) + wcslen(wlabel) + wcslen(wtext) + 4) * sizeof(wchar_t));
    if (line) {
        _snwprintf(line, wcslen(wstamp) + wcslen(wlabel) + wcslen(wtext) + 4,
                   L"%s%s%s\r\n", wstamp, wlabel, wtext);
        edit_add_wide(line);
        free(line);
    }
    free(wtext);
}

static void ui_add_file(const char *name, const wchar_t *wpath)
{
    char stamp[32];
    wchar_t wstamp[32];
    wchar_t *wname;
    wchar_t *line;
    int n;

    stamp_buf(stamp, sizeof(stamp));
    n = MultiByteToWideChar(CP_UTF8, 0, stamp, -1, NULL, 0);
    MultiByteToWideChar(CP_UTF8, 0, stamp, -1, wstamp, n);

    wname = util_utf8_to_wide(name ? name : "?");

    line = (wchar_t *)malloc((wcslen(wstamp) + 10 + (wname ? wcslen(wname) : 0) +
                              (wpath ? wcslen(wpath) : 0) + 8) * sizeof(wchar_t));
    if (line) {
        _snwprintf(line, wcslen(wstamp) + 10 + (wname ? wcslen(wname) : 0) +
                        (wpath ? wcslen(wpath) : 0) + 8,
                   L"%s DOSYA: %s → %s\r\n", wstamp, wname ? wname : L"?", wpath ? wpath : L"-");
        edit_add_wide(line);
        free(line);
    }
    free(wname);
    if (g_list && name) {
        SendMessageA(g_list, LB_ADDSTRING, 0, (LPARAM)name);
    }
}

static void ui_restore_history(void)
{
    EnterCriticalSection(&g_hcs);
    if (g_hist.b && g_hist.len > 0 && g_edit) {
        wchar_t *whist = util_utf8_to_wide(g_hist.b);
        if (whist) {
            edit_add_wide(whist);
            free(whist);
        }
    }
    LeaveCriticalSection(&g_hcs);
}

static void chat_pick_file(void)
{
    OPENFILENAMEW ofn;
    wchar_t path[MAX_PATH];
    wchar_t name[MAX_PATH];
    HANDLE h;
    unsigned char *data = NULL;
    size_t len = 0, off = 0;
    DWORD got;

    memset(path, 0, sizeof(path));
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd ? g_hwnd : NULL;
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"Tüm dosyalar\0*.*\0\0";
    ofn.nFilterIndex = 1;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;

    if (!GetOpenFileNameW(&ofn))
        return;

    {
        const wchar_t *slash = wcsrchr(path, L'\\');
        const wchar_t *base = slash ? slash + 1 : path;
        size_t n = wcslen(base);
        if (n > 99) n = 99;
        wcsncpy(name, base, n);
        name[n] = L'\0';
    }

    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return;

    {
        LARGE_INTEGER sz;
        if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 ||
            (unsigned long long)sz.QuadPart > CHAT_MAX_FILE) {
            CloseHandle(h);
            return;
        }
        len = (size_t)sz.QuadPart;
        data = (unsigned char *)malloc(len ? len : 1);
        if (!data) { CloseHandle(h); return; }
        while (off < len) {
            DWORD chunk = (DWORD)(len - off);
            if (chunk > 1u << 20) chunk = 1u << 20;
            if (!ReadFile(h, data + off, chunk, &got, NULL) || got == 0) break;
            off += got;
        }
    }
    CloseHandle(h);

    if (off != len) {
        free(data);
        return;
    }

    {
        char uname[256];
        int n = WideCharToMultiByte(CP_UTF8, 0, name, -1, uname,
                                    (int)sizeof(uname), NULL, NULL);
        if (n <= 0) { free(data); return; }
        uname[n - 1] = '\0';
        chat_queue_file(uname, data, off);
        ui_add_file(uname, path);
        hist_add_file(uname, NULL);
    }
    free(data);
}

static void chat_send_input(void)
{
    char buf[4096];
    int len;
    if (!g_input) return;
    len = (int)GetWindowTextA(g_input, buf, (int)sizeof(buf) - 1);
    if (len <= 0) return;
    buf[len] = '\0';
    while (len > 0 && (buf[len-1]==' '||buf[len-1]=='\t'||buf[len-1]=='\r'||buf[len-1]=='\n'))
        buf[--len] = '\0';
    if (len == 0) return;

    SetWindowTextA(g_input, "");

    chat_queue_text(buf);
    ui_add_text(0, buf);
    hist_add_text(0, buf);
}

static int chat_save_received_file(const char *name, const unsigned char *data,
                                   size_t len, wchar_t *out, size_t outcap)
{
    wchar_t dir[MAX_PATH];
    wchar_t full[MAX_PATH];
    wchar_t wname[260];
    HANDLE h;
    size_t off = 0;
    DWORD put;

    if (util_app_path_named(dir, MAX_PATH, L"_chat") != 0)
        return -1;
    CreateDirectoryW(dir, NULL);

    {
        size_t n = mbstowcs(wname, name, 259);
        if (n == (size_t)-1 || n == 0)
            return -1;
        wname[n] = L'\0';
    }
    if (_snwprintf(full, MAX_PATH, L"%s\\%s", dir, wname) < 0)
        return -1;
    full[MAX_PATH - 1] = L'\0';

    h = CreateFileW(full, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return -1;
    while (off < len) {
        DWORD chunk = (DWORD)(len - off);
        if (chunk > 1u << 20) chunk = 1u << 20;
        if (!WriteFile(h, data + off, chunk, &put, NULL) || put == 0) {
            CloseHandle(h);
            DeleteFileW(full);
            return -1;
        }
        off += put;
    }
    CloseHandle(h);
    if (outcap) {
        wcscpy_s(out, outcap, full);
    }
    return 0;
}

static HBRUSH create_solid_brush(COLORREF cr)
{
    return CreateSolidBrush(cr);
}

static LRESULT CALLBACK ChatWndProc(HWND hwnd, UINT msg, WPARAM wParam,
                                    LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        HWND lbl, btnSend, btnFile;
        HFONT hf = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        RECT rc;
        int w, h;

        GetClientRect(hwnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;

        lbl = CreateWindowW(L"STATIC", L"SOHBET",
                            WS_CHILD | WS_VISIBLE,
                            10, 6, w - 20, 20, hwnd, NULL, NULL, NULL);
        SendMessageW(lbl, WM_SETFONT, (WPARAM)hf, 0);

        g_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | WS_VSCROLL |
                                 ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                 10, 34, (w * 6) / 10 - 15, h - 130,
                                 hwnd, NULL, NULL, NULL);
        SendMessageW(g_edit, WM_SETFONT, (WPARAM)hf, 0);

        {
            HWND lbl2 = CreateWindowW(L"STATIC", L"Alınan dosyalar",
                                      WS_CHILD | WS_VISIBLE,
                                      (w * 6) / 10 + 5, 34, w / 10 * 4 - 15, 20,
                                      hwnd, NULL, NULL, NULL);
            SendMessageW(lbl2, WM_SETFONT, (WPARAM)hf, 0);
        }
        g_list = CreateWindowW(L"LISTBOX", L"",
                               WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY,
                               (w * 6) / 10 + 5, 56, w / 10 * 4 - 15, h - 180,
                               hwnd, NULL, NULL, NULL);
        SendMessageW(g_list, WM_SETFONT, (WPARAM)hf, 0);

        g_input = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                  WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                  10, h - 76, (w * 6) / 10 - 15, 24,
                                  hwnd, NULL, NULL, NULL);
        SendMessageW(g_input, WM_SETFONT, (WPARAM)hf, 0);

        btnSend = CreateWindowW(L"BUTTON", L"Gönder",
                                WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                (w * 6) / 10 - 5, h - 76, 80, 24,
                                hwnd, (HMENU)1001, NULL, NULL);
        btnFile = CreateWindowW(L"BUTTON", L"Dosya...",
                                WS_CHILD | WS_VISIBLE,
                                (w * 6) / 10 + 80, h - 76, 70, 24,
                                hwnd, (HMENU)1002, NULL, NULL);

        ui_restore_history();
        return 0;
    }

    case WM_SIZE: {
        int w = (int)LOWORD(lParam);
        int h = (int)HIWORD(lParam);
        if (g_edit)
            MoveWindow(g_edit, 10, 34, (w * 6) / 10 - 15, h - 130, TRUE);
        if (g_list)
            MoveWindow(g_list, (w * 6) / 10 + 5, 56, w / 10 * 4 - 15, h - 180, TRUE);
        if (g_input)
            MoveWindow(g_input, 10, h - 76, (w * 6) / 10 - 15, 24, TRUE);
        if (GetDlgItem(hwnd, 1001))
            MoveWindow(GetDlgItem(hwnd, 1001), (w * 6) / 10 - 5, h - 76, 80, 24, TRUE);
        if (GetDlgItem(hwnd, 1002))
            MoveWindow(GetDlgItem(hwnd, 1002), (w * 6) / 10 + 80, h - 76, 70, 24, TRUE);
        return 0;
    }

    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC hdc = (HDC)wParam;
        SetBkColor(hdc, CHAT_BG);
        SetTextColor(hdc, CHAT_TEXT);
        return (LRESULT)(g_bgBrush ? g_bgBrush : GetStockObject(BLACK_BRUSH));
    }

    case WM_COMMAND: {
        int id = (int)LOWORD(wParam);
        int code = (int)HIWORD(wParam);
        if (id == 1001) {          
            chat_send_input();
            return 0;
        }
        if (id == 1002) {           
            chat_pick_file();
            return 0;
        }
        if (id == (int)(LONG_PTR)g_list && code == LBN_DBLCLK) {
            int sel = (int)SendMessageW(g_list, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR) {
                wchar_t name[260];
                wchar_t full[MAX_PATH];
                if (SendMessageW(g_list, LB_GETTEXT, (WPARAM)sel, (LPARAM)name) != LB_ERR) {
                    if (util_app_path_named(full, MAX_PATH, L"_chat") == 0) {
                        wchar_t path[MAX_PATH];
                        _snwprintf(path, MAX_PATH, L"%s\\%s", full, name);
                        path[MAX_PATH - 1] = L'\0';
                        ShellExecuteW(hwnd, L"open", path, NULL, NULL, SW_SHOWNORMAL);
                    }
                }
            }
            return 0;
        }
        if (g_input && (HWND)lParam == g_input && code == EN_CHANGE) {
            return 0;
        }
        break;
    }

    case WM_KEYDOWN: {
        if (wParam == VK_RETURN) {
            HWND hFocus = GetFocus();
            if (hFocus == g_input) {
                chat_send_input();
                return 0;
            }
        }
        break;
    }

    case WM_CHAT_TEXT: {
        char *text = (char *)lParam;
        if (text) {
            ui_add_text(1, text);
            hist_add_text(1, text);
            free(text);
        }
        return 0;
    }

    case WM_CHAT_FILE: {
        return 0;
    }

    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_CLOSE) {
            return 0;
        }
        break;

    case WM_CLOSE:
        return 0;
        return 0;

    case WM_DESTROY:
        EnterCriticalSection(&g_wcs);
        g_hwnd = NULL;
        g_edit = NULL;
        g_list = NULL;
        g_input = NULL;
        LeaveCriticalSection(&g_wcs);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static DWORD WINAPI chat_window_thread(LPVOID lp)
{
    WNDCLASSW wc;
    MSG msg;
    HINSTANCE hinst = GetModuleHandleW(NULL);
    HWND hwnd;
    (void)lp;

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = ChatWndProc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = CHAT_CLASS;

    g_bgBrush = create_solid_brush(CHAT_BG);

    if (!RegisterClassW(&wc)) {
        DeleteObject(g_bgBrush);
        g_bgBrush = NULL;
        InterlockedExchange(&g_running, 0);
        return 1;
    }

    hwnd = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_WINDOWEDGE | WS_EX_TOPMOST,
                           CHAT_CLASS, CHAT_TITLE,
                           (WS_OVERLAPPEDWINDOW & ~WS_SYSMENU) | WS_VISIBLE,
                           CW_USEDEFAULT, CW_USEDEFAULT, 560, 540,
                           NULL, NULL, hinst, NULL);
    if (!hwnd) {
        DeleteObject(g_bgBrush);
        g_bgBrush = NULL;
        InterlockedExchange(&g_running, 0);
        return 1;
    }

    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);

    ShowWindow(hwnd, SW_HIDE);
    UpdateWindow(hwnd);

    EnterCriticalSection(&g_wcs);
    g_hwnd = hwnd;
    LeaveCriticalSection(&g_wcs);

    while (GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    DeleteObject(g_bgBrush);
    g_bgBrush = NULL;
    EnterCriticalSection(&g_wcs);
    g_hwnd = NULL;
    LeaveCriticalSection(&g_wcs);
    InterlockedExchange(&g_running, 0);
    return 0;
}

void chat_open(void)
{
    EnterCriticalSection(&g_wcs);
    if (g_hwnd) {
        ShowWindow(g_hwnd, SW_SHOW);
        SetForegroundWindow(g_hwnd);
        SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        LeaveCriticalSection(&g_wcs);
        return;
    }
    LeaveCriticalSection(&g_wcs);

    if (InterlockedCompareExchange(&g_running, 1, 0) == 0) {
        HANDLE th = CreateThread(NULL, 0, chat_window_thread, NULL, 0, NULL);
        if (th) CloseHandle(th);
    }

    {
        int i;
        for (i = 0; i < 100; i++) {
            EnterCriticalSection(&g_wcs);
            if (g_hwnd) { LeaveCriticalSection(&g_wcs); break; }
            LeaveCriticalSection(&g_wcs);
            Sleep(50);
        }
    }
    EnterCriticalSection(&g_wcs);
    if (g_hwnd) {
        ShowWindow(g_hwnd, SW_SHOW);
        SetForegroundWindow(g_hwnd);
        SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    }
    LeaveCriticalSection(&g_wcs);
}

void chat_close(void)
{
    EnterCriticalSection(&g_wcs);
    if (g_hwnd) {
        ShowWindow(g_hwnd, SW_HIDE);
    }
    LeaveCriticalSection(&g_wcs);
}

int chat_is_open(void)
{
    int r;
    EnterCriticalSection(&g_wcs);
    r = (g_hwnd != NULL) && IsWindowVisible(g_hwnd);
    LeaveCriticalSection(&g_wcs);
    return r;
}

void chat_recv_text(const char *utf8)
{
    size_t n;
    int visible;
    if (!utf8) return;
    n = strlen(utf8);
    if (n == 0) return;

    EnterCriticalSection(&g_wcs);
    visible = (g_hwnd != NULL) && IsWindowVisible(g_hwnd);
    LeaveCriticalSection(&g_wcs);

    if (visible) {
        char *copy = (char *)malloc(n + 1);
        if (copy) {
            memcpy(copy, utf8, n + 1);
            PostMessageW(g_hwnd, WM_CHAT_TEXT, 0, (LPARAM)copy);
        }
    }
    hist_add_text(1, utf8);
}

int chat_recv_file(const char *name, const unsigned char *data, size_t len)
{
    wchar_t full[MAX_PATH];
    char upath[512];
    int r;

    if (!name || !data) return -1;
    if (len > CHAT_MAX_FILE) return -1;

    r = chat_save_received_file(name, data, len, full, MAX_PATH);
    if (r != 0) return -1;

    {
        int m = WideCharToMultiByte(CP_UTF8, 0, full, -1, upath,
                                    (int)sizeof(upath), NULL, NULL);
        if (m > 0) upath[m - 1] = '\0'; else upath[0] = '\0';
    }

    ui_add_file(name, full);
    hist_add_file(name, upath);
    return 0;
}

int chat_fetch(char **out, size_t *len)
{
    qent_t *e, *next;
    hbuf_t tmp;
    char ts[32];
    char b64line[512];
    size_t total = 0;

    if (!out || !len) return -1;
    *out = NULL;
    *len = 0;

    EnterCriticalSection(&g_qcs);
    tmp.b = NULL; tmp.len = 0; tmp.cap = 0;
    e = g_qhead;
    g_qhead = g_qtail = NULL;
    g_qcount = 0;
    LeaveCriticalSection(&g_qcs);

    while (e) {
        next = e->next;

        _snprintf(ts, sizeof(ts), "%lld", e->ts);
        ts[sizeof(ts) - 1] = '\0';

        if (e->kind == 0) {
            char *b64 = util_b64_encode_alloc(e->data, e->len);
            if (b64) {
                int n = _snprintf(b64line, sizeof(b64line), "M\t%s\t%s\r\n", ts, b64);
                if (n > 0) {
                    size_t nl = (size_t)n;
                    char *nb = (char *)realloc(tmp.b, tmp.len + nl + 1);
                    if (nb) {
                        tmp.b = nb;
                        tmp.cap = tmp.len + nl + 1;
                        memcpy(tmp.b + tmp.len, b64line, nl);
                        tmp.len += nl;
                        tmp.b[tmp.len] = '\0';
                    }
                }
                free(b64);
            }
        } else {
            char *b64 = util_b64_encode_alloc(e->data, e->len);
            if (b64) {
                char safe[260];
                size_t i, j = 0;
                for (i = 0; e->name && e->name[i] && j < sizeof(safe) - 1; i++) {
                    char c = e->name[i];
                    if (c == '\\' || c == '/' || c == ':' || c == '*' ||
                        c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
                        c = '_';
                    safe[j++] = c;
                }
                safe[j] = '\0';
                int n = _snprintf(b64line, sizeof(b64line), "F\t%s\t%s\t%s\r\n",
                                  ts, safe[0] ? safe : "dosya.bin", b64);
                if (n > 0) {
                    size_t nl = (size_t)n;
                    char *nb = (char *)realloc(tmp.b, tmp.len + nl + 1);
                    if (nb) {
                        tmp.b = nb;
                        tmp.cap = tmp.len + nl + 1;
                        memcpy(tmp.b + tmp.len, b64line, nl);
                        tmp.len += nl;
                        tmp.b[tmp.len] = '\0';
                    }
                }
                free(b64);
            }
        }

        free(e->name);
        free(e->data);
        free(e);
        e = next;
    }

    if (tmp.b) {
        *out = tmp.b;
        *len = tmp.len;
    } else {
        *out = (char *)malloc(1);
        if (*out) { **out = '\0'; *len = 0; }
    }
    return 0;
}

void chat_shutdown(void)
{
    EnterCriticalSection(&g_wcs);
    if (g_hwnd) {
        PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
        g_hwnd = NULL;
    }
    LeaveCriticalSection(&g_wcs);
}

void chat_init(void)
{
    InitializeCriticalSection(&g_qcs);
    InitializeCriticalSection(&g_hcs);
    InitializeCriticalSection(&g_wcs);
    g_hist.b = NULL; g_hist.len = 0; g_hist.cap = 0;
}

void chat_cleanup(void)
{
    EnterCriticalSection(&g_qcs);
    {
        qent_t *e = g_qhead;
        while (e) {
            qent_t *n = e->next;
            free(e->name);
            free(e->data);
            free(e);
            e = n;
        }
        g_qhead = g_qtail = NULL; g_qcount = 0;
    }
    LeaveCriticalSection(&g_qcs);

    EnterCriticalSection(&g_hcs);
    free(g_hist.b);
    g_hist.b = NULL; g_hist.len = 0; g_hist.cap = 0;
    LeaveCriticalSection(&g_hcs);

    DeleteCriticalSection(&g_qcs);
    DeleteCriticalSection(&g_hcs);
    DeleteCriticalSection(&g_wcs);
}
