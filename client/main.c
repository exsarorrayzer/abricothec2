#include "config.h"

#include <windows.h>
#include <shellapi.h>

#include <stdlib.h>
#include <string.h>

#include "util.h"
#include "persist.h"
#include "net.h"
#include "chat.h"

static void run_watchdog(unsigned long parent_pid)
{
    persist_wd_run(parent_pid);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance,
                   LPSTR lpCmdLine, int nShowCmd)
{
    int argc = 0;
    wchar_t **argv;
    HANDLE hMutex;
    const wchar_t *app;

    (void)hInstance;
    (void)hPrevInstance;
    (void)lpCmdLine;
    (void)nShowCmd;

    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        if (argc >= 3 && lstrcmpiW(argv[1], L"--wd") == 0) {
            unsigned long pid = wcstoul(argv[2], NULL, 10);
            LocalFree(argv);
            if (pid != 0)
                run_watchdog(pid);
            return 0;
        }
        LocalFree(argv);
    }

    app = util_appname_w();
    hMutex = CreateMutexW(NULL, FALSE, app);
    if (!hMutex)
        return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hMutex);
        return 0;
    }

    SetProcessDPIAware();

    util_id_init();

    chat_init();

    persist_clear_stopfile();

    persist_install();

    if (net_init() != 0) {
        CloseHandle(hMutex);
        return 1;
    }

    net_run();

    chat_shutdown();
    chat_cleanup();

    CloseHandle(hMutex);
    return 0;
}
