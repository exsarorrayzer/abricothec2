#include "persist.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"

static const wchar_t *kRunKey = RUN_KEY;

static int run_cmd(wchar_t *cmdline, DWORD waitms, DWORD *exitcode)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD w, code = (DWORD)-1;

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));

    if (!CreateProcessW(NULL, cmdline, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi)) {
        if (exitcode)
            *exitcode = (DWORD)-1;
        return -1;
    }
    CloseHandle(pi.hThread);

    w = WaitForSingleObject(pi.hProcess, waitms);
    if (w == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &code);
    else {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 2000);
        code = (DWORD)-1;
    }
    CloseHandle(pi.hProcess);

    if (exitcode)
        *exitcode = code;
    return (w == WAIT_OBJECT_0) ? 0 : -1;
}

static int reg_set(const wchar_t *path)
{
    HKEY k = NULL;
    wchar_t value[MAX_PATH + 4];
    LONG rc;

    if (_snwprintf(value, MAX_PATH + 4, L"\"%s\"", path) < 0)
        return -1;
    value[MAX_PATH + 3] = L'\0';

    rc = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, NULL, 0,
                         KEY_SET_VALUE | KEY_QUERY_VALUE, NULL, &k, NULL);
    if (rc != ERROR_SUCCESS)
        return -1;
    rc = RegSetValueExW(k, util_appname_w(), 0, REG_SZ,
                        (const BYTE *)value,
                        (DWORD)((wcslen(value) + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return (rc == ERROR_SUCCESS) ? 0 : -1;
}

static int reg_del(void)
{
    HKEY k = NULL;
    LONG rc;

    rc = RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k);
    if (rc != ERROR_SUCCESS)
        return 0; 
    rc = RegDeleteValueW(k, util_appname_w());
    RegCloseKey(k);
    return (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND) ? 0 : -1;
}

static int reg_exists(void)
{
    HKEY k = NULL;
    DWORD type = 0, cb = 0;
    LONG rc;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &k) !=
        ERROR_SUCCESS)
        return 0;
    rc = RegQueryValueExW(k, util_appname_w(), NULL, &type, NULL, &cb);
    RegCloseKey(k);
    return (rc == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ));
}


static int schtask_create(const wchar_t *path)
{
    wchar_t cmd[1024];
    const wchar_t *app = util_appname_w();

    if (_snwprintf(cmd, 1024,
                   L"schtasks /Create /TN %s /TR \"\\\"%s\\\"\" "
                   L"/SC ONLOGON /RL LIMITED /F",
                   app, path) < 0)
        return -1;
    cmd[1023] = L'\0';
    return run_cmd(cmd, 20000, NULL);
}

static int schtask_delete(void)
{
    wchar_t cmd[512];

    if (_snwprintf(cmd, 512, L"schtasks /Delete /TN %s /F",
                   util_appname_w()) < 0)
        return -1;
    cmd[511] = L'\0';
    return run_cmd(cmd, 15000, NULL);
}

static int schtask_exists(void)
{
    wchar_t cmd[512];
    DWORD code = (DWORD)-1;

    if (_snwprintf(cmd, 512, L"schtasks /Query /TN %s",
                   util_appname_w()) < 0)
        return 0;
    cmd[511] = L'\0';
    if (run_cmd(cmd, 15000, &code) != 0)
        return 0;
    return (code == 0);
}

static int target_path(wchar_t *out, size_t cap)
{
    wchar_t self[MAX_PATH];
    wchar_t dest[MAX_PATH];

    if (util_app_path(self, MAX_PATH) != 0)
        return -1;

#if CFG_REGISTRY || CFG_SCHTASK
    if (util_app_path_named(dest, MAX_PATH, L".exe") == 0) {
        if (util_file_exists(dest)) {
            if (wcslen(dest) + 1 > cap)
                return -1;
            memcpy(out, dest, (wcslen(dest) + 1) * sizeof(wchar_t));
            return 0;
        }
    }
#endif
    if (wcslen(self) + 1 > cap)
        return -1;
    memcpy(out, self, (wcslen(self) + 1) * sizeof(wchar_t));
    return 0;
}

static int wd_path(wchar_t *out, size_t cap)
{
    return util_app_path_named(out, cap, L".wd");
}

static int stop_path(wchar_t *out, size_t cap)
{
    return util_app_path_named(out, cap, L".stop");
}

static int wd_alive(void)
{
    wchar_t p[MAX_PATH];
    unsigned char *data = NULL;
    size_t len = 0;
    unsigned long pid = 0;
    HANDLE h;
    int alive = 0;
    size_t i;

    if (wd_path(p, MAX_PATH) != 0)
        return 0;
    if (util_file_read(p, &data, &len) != 0 || !data)
        return 0;
    for (i = 0; i < len && i < 16; i++) {
        char c = (char)data[i];
        if (c < '0' || c > '9')
            break;
        pid = pid * 10 + (unsigned long)(c - '0');
    }
    free(data);

    if (pid == 0)
        return 0;
    h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!h)
        return 0;
    if (WaitForSingleObject(h, 0) == WAIT_TIMEOUT)
        alive = 1;
    CloseHandle(h);
    return alive;
}

static void wd_kill(void)
{
    wchar_t p[MAX_PATH];
    unsigned char *data = NULL;
    size_t len = 0;
    unsigned long pid = 0;
    HANDLE h;
    size_t i;

    if (wd_path(p, MAX_PATH) != 0)
        return;
    if (util_file_read(p, &data, &len) == 0 && data) {
        for (i = 0; i < len && i < 16; i++) {
            char c = (char)data[i];
            if (c < '0' || c > '9')
                break;
            pid = pid * 10 + (unsigned long)(c - '0');
        }
        free(data);
    }
    if (pid != 0) {
        h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
        if (h) {
            TerminateProcess(h, 0);
            WaitForSingleObject(h, 3000);
            CloseHandle(h);
        }
    }
    util_file_delete(p);
}

static int wd_spawn(const wchar_t *self, unsigned long parent_pid)
{
    wchar_t cmd[1024];
    wchar_t pidfile[MAX_PATH];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    char pidbuf[24];
    int n;

    n = _snwprintf(cmd, 1024, L"\"%s\" --wd %lu", self, parent_pid);
    if (n < 0)
        return -1;
    cmd[1023] = L'\0';

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));

    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi))
        return -1;

    if (wd_path(pidfile, MAX_PATH) == 0) {
        n = _snprintf(pidbuf, sizeof(pidbuf), "%lu", (unsigned long)pi.dwProcessId);
        if (n > 0)
            util_file_write(pidfile, pidbuf, (size_t)n);
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}

static void wd_restart(const wchar_t *self)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));

    if (CreateProcessW(self, NULL, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                       NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

int persist_wd_run(unsigned long parent_pid)
{
    wchar_t self[MAX_PATH];
    wchar_t stop[MAX_PATH];
    HANDLE hParent = NULL;

    if (util_app_path(self, MAX_PATH) != 0)
        return -1;
    if (stop_path(stop, MAX_PATH) != 0)
        return -1;

    if (parent_pid != 0)
        hParent = OpenProcess(SYNCHRONIZE, FALSE, parent_pid);

    for (;;) {
        DWORD r;

        if (util_file_exists(stop))
            break;

        if (!hParent) {
            wd_restart(self);
            break;
        }

        r = WaitForSingleObject(hParent, 3000);
        if (r == WAIT_OBJECT_0) {
            if (!util_file_exists(stop))
                wd_restart(self);
            break;
        }
        if (r == WAIT_FAILED) {
            CloseHandle(hParent);
            hParent = NULL;
        }
    }

    if (hParent)
        CloseHandle(hParent);
    return 0;
}

void persist_clear_stopfile(void)
{
    wchar_t p[MAX_PATH];
    if (stop_path(p, MAX_PATH) == 0)
        util_file_delete(p);
}

int persist_install(void)
{
    wchar_t self[MAX_PATH];
    wchar_t dest[MAX_PATH];
    wchar_t target[MAX_PATH];
    int have_target = 0;

    if (util_app_path(self, MAX_PATH) != 0)
        return -1;

#if CFG_REGISTRY || CFG_SCHTASK
    if (util_app_path_named(dest, MAX_PATH, L".exe") == 0) {
        if (_wcsicmp(self, dest) != 0) {
            if (util_file_exists(dest) || CopyFileW(self, dest, FALSE))
                have_target = 1;
        } else if (util_file_exists(dest)) {
            have_target = 1;
        }
    }
#endif
    if (have_target && util_file_exists(dest)) {
        memcpy(target, dest, (wcslen(dest) + 1) * sizeof(wchar_t));
    } else {
        memcpy(target, self, (wcslen(self) + 1) * sizeof(wchar_t));
    }

#if CFG_REGISTRY
    reg_set(target);
#endif
#if CFG_SCHTASK
    schtask_create(target);
#endif

#if CFG_ANTIKILL
    persist_clear_stopfile();
    if (!wd_alive())
        wd_spawn(target, (unsigned long)GetCurrentProcessId());
#else
    persist_clear_stopfile();
#endif

    return 0;
}

static void appends(char *out, size_t cap, size_t *used, const char *fmt, ...)
{
    va_list ap;
    int n;

    if (*used >= cap)
        return;
    va_start(ap, fmt);
    n = _vsnprintf(out + *used, cap - *used, fmt, ap);
    va_end(ap);
    if (n < 0) {
        out[cap - 1] = '\0';
        *used = cap - 1;
        return;
    }
    if ((size_t)n >= cap - *used) {
        out[cap - 1] = '\0';
        *used = cap - 1;
        return;
    }
    *used += (size_t)n;
}

int persist_status(char *out, size_t cap)
{
    size_t used = 0;
    wchar_t target[MAX_PATH];
    const char *antikill;
    char *tpath = NULL;

    if (!out || cap == 0)
        return -1;
    out[0] = '\0';

    appends(out, cap, &used, "registry\t%s\n",
            (CFG_REGISTRY && reg_exists()) ? "on" : "off");
    appends(out, cap, &used, "schtasks\t%s\n",
            (CFG_SCHTASK && schtask_exists()) ? "on" : "off");

#if CFG_ANTIKILL
    antikill = wd_alive() ? "on" : "off";
#else
    antikill = "n/a";
#endif
    appends(out, cap, &used, "antikill\t%s\n", antikill);

    if (target_path(target, MAX_PATH) == 0) {
        tpath = util_wide_to_utf8(target);
        if (tpath) {
            util_sanitize(tpath);
            appends(out, cap, &used, "path\t%s", tpath);
            free(tpath);
        }
    }
    return 0;
}

int persist_enable(void)
{
    return persist_install();
}

int persist_disable(void)
{
#if CFG_REGISTRY
    reg_del();
#endif
#if CFG_SCHTASK
    schtask_delete();
#endif
    wd_kill();
    {
        wchar_t p[MAX_PATH];
        if (stop_path(p, MAX_PATH) == 0)
            util_file_write(p, "1", 1);
    }
    return 0;
}

void persist_remove_all(void)
{
    persist_disable();
    {
        wchar_t dest[MAX_PATH];
        if (util_app_path_named(dest, MAX_PATH, L".exe") == 0)
            util_file_delete(dest); 
    }
}

void persist_uninstall_and_exit(void)
{
    wchar_t self[MAX_PATH];
    wchar_t cmd[MAX_PATH + 160];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;

    persist_remove_all();

    {
        wchar_t p[MAX_PATH];
        if (util_app_path_named(p, MAX_PATH, L".dat") == 0)
            util_file_delete(p);
    }

    if (util_app_path(self, MAX_PATH) == 0) {
        if (_snwprintf(cmd, MAX_PATH + 160,
                       L"cmd.exe /C ping -n 2 127.0.0.1 >nul & del \"%s\"",
                       self) > 0) {
            cmd[MAX_PATH + 159] = L'\0';
            memset(&si, 0, sizeof(si));
            si.cb = sizeof(si);
            memset(&pi, 0, sizeof(pi));
            if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                               NULL, NULL, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
        }
    }

    Sleep(300);
    ExitProcess(0);
}
