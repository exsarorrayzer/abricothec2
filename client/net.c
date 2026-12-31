#include "config.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net.h"
#include "cmds.h"

static SOCKET g_sock = INVALID_SOCKET;
static CRITICAL_SECTION g_send_cs;
static volatile LONG g_connected = 0;
static int g_cs_ready = 0;

static HANDLE g_hb_thread = NULL;
static HANDLE g_hb_stop = NULL;

#define NET_BACKOFF_MIN 5
#define NET_BACKOFF_MAX 30

int net_init(void)
{
    WSADATA wsa;

    if (!g_cs_ready) {
        InitializeCriticalSection(&g_send_cs);
        g_cs_ready = 1;
    }
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return -1;
    return 0;
}

static int net_connect(void)
{
    struct addrinfo hints, *res = NULL, *ai;
    char port[16];
    SOCKET s = INVALID_SOCKET;
    int one = 1;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    _snprintf(port, sizeof(port), "%d", (int)CFG_PORT);
    port[sizeof(port) - 1] = '\0';

    if (getaddrinfo(CFG_HOST, port, &hints, &res) != 0 || !res)
        return -1;

    for (ai = res; ai; ai = ai->ai_next) {
        s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET)
            continue;
        if (connect(s, ai->ai_addr, (int)ai->ai_addrlen) == 0)
            break;
        closesocket(s);
        s = INVALID_SOCKET;
    }
    freeaddrinfo(res);

    if (s == INVALID_SOCKET)
        return -1;

    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
    setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, (const char *)&one, sizeof(one));
#ifdef TCP_KEEPIDLE
    {
        int v = 20;
        setsockopt(s, IPPROTO_TCP, TCP_KEEPIDLE, (const char *)&v, sizeof(v));
        v = 5;
        setsockopt(s, IPPROTO_TCP, TCP_KEEPINTVL, (const char *)&v, sizeof(v));
        v = 6;
        setsockopt(s, IPPROTO_TCP, TCP_KEEPCNT, (const char *)&v, sizeof(v));
    }
#endif

    EnterCriticalSection(&g_send_cs);
    g_sock = s;
    g_connected = 1;
    LeaveCriticalSection(&g_send_cs);
    return 0;
}

static void net_close(void)
{
    EnterCriticalSection(&g_send_cs);
    g_connected = 0;
    if (g_sock != INVALID_SOCKET) {
        closesocket(g_sock);
        g_sock = INVALID_SOCKET;
    }
    LeaveCriticalSection(&g_send_cs);
}

int net_send_line(const char *line)
{
    char *tmp = NULL;
    const char *p;
    size_t len, sent = 0;
    int rc = -1;

    if (!line)
        return -1;

    len = strlen(line);
    if (len == 0 || line[len - 1] != '\n') {
        tmp = (char *)malloc(len + 2);
        if (!tmp)
            return -1;
        memcpy(tmp, line, len);
        tmp[len] = '\n';
        tmp[len + 1] = '\0';
        p = tmp;
        len = len + 1;
    } else {
        p = line;
    }

    if (len > (size_t)INT_MAX) {
        free(tmp);
        return -1;
    }

    EnterCriticalSection(&g_send_cs);
    if (g_connected && g_sock != INVALID_SOCKET) {
        while (sent < len) {
            int n = send(g_sock, p + sent, (int)(len - sent), 0);
            if (n == SOCKET_ERROR || n <= 0) {
                shutdown(g_sock, SD_BOTH);
                g_connected = 0;
                break;
            }
            sent += (size_t)n;
        }
        rc = (sent == len) ? 0 : -1;
    }
    LeaveCriticalSection(&g_send_cs);

    free(tmp);
    return rc;
}

int net_send_resp(const char *reqid, int ok, const char *payload, size_t plen)
{
    char *b64;
    char *line;
    size_t need, blen;
    const char *id = util_id();
    const char *st = ok ? "OK" : "ERR";
    int n;

    if (!reqid)
        reqid = "";

    b64 = util_b64_encode_alloc((const unsigned char *)(payload ? payload : ""),
                                payload ? plen : 0);
    if (!b64) {
        b64 = util_b64_encode_alloc((const unsigned char *)"b64 hatasi", 11);
        if (!b64)
            return -1;
        ok = 0;
        st = "ERR";
    }

    blen = strlen(b64);
    if (blen > (size_t)ABRI_MAX_RESP) {
        free(b64);
        b64 = util_b64_encode_alloc((const unsigned char *)"yanit cok buyuk", 15);
        if (!b64)
            return -1;
        blen = strlen(b64);
        st = "ERR";
    }

    need = 8 + strlen(id) + 1 + strlen(reqid) + 1 + 3 + 1 + blen + 2;
    line = (char *)malloc(need);
    if (!line) {
        free(b64);
        return -1;
    }
    n = _snprintf(line, need, "RESP\t%s\t%s\t%s\t%s\n", id, reqid, st, b64);
    free(b64);
    if (n < 0 || (size_t)n >= need) {
        free(line);
        return -1;
    }
    if (net_send_line(line) != 0) {
        free(line);
        return -1;
    }
    free(line);
    (void)ok;
    return 0;
}

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    size_t pos;
} net_reader_t;

static int reader_init(net_reader_t *r)
{
    r->cap = 8192;
    r->len = 0;
    r->pos = 0;
    r->buf = (char *)malloc(r->cap);
    if (!r->buf) {
        r->cap = 0;
        return -1;
    }
    return 0;
}

static void reader_free(net_reader_t *r)
{
    free(r->buf);
    r->buf = NULL;
    r->cap = r->len = r->pos = 0;
}

static int reader_line(net_reader_t *r, char **out)
{
    for (;;) {
        size_t i;

        for (i = r->pos; i < r->len; i++) {
            size_t linelen;
            char *line;
            if (r->buf[i] != '\n')
                continue;
            line = r->buf + r->pos;
            linelen = i - r->pos;
            r->buf[i] = '\0';
            if (linelen > 0 && line[linelen - 1] == '\r')
                line[linelen - 1] = '\0';
            r->pos = i + 1;
            if (r->pos >= r->len) {
                r->pos = 0;
                r->len = 0;
            }
            *out = line;
            return 1;
        }

        if (r->pos > 0) {
            memmove(r->buf, r->buf + r->pos, r->len - r->pos);
            r->len -= r->pos;
            r->pos = 0;
        }

        if (r->len == r->cap) {
            size_t ncap;
            char *nb;
            if (r->cap >= (size_t)ABRI_MAX_LINE)
                return -1;
            ncap = r->cap * 2;
            if (ncap > (size_t)ABRI_MAX_LINE)
                ncap = (size_t)ABRI_MAX_LINE;
            nb = (char *)realloc(r->buf, ncap);
            if (!nb)
                return -1;
            r->buf = nb;
            r->cap = ncap;
        }

        {
            int n = recv(g_sock, r->buf + r->len, (int)(r->cap - r->len), 0);
            if (n == 0)
                return 0;
            if (n == SOCKET_ERROR)
                return -1;
            r->len += (size_t)n;
        }
    }
}

static DWORD WINAPI hb_thread(LPVOID arg)
{
    (void)arg;
    for (;;) {
        DWORD w = WaitForSingleObject(g_hb_stop, 20000);
        if (w != WAIT_TIMEOUT)
            break;
        if (InterlockedCompareExchange(&g_connected, 1, 1) == 1) {
            char line[64];
            _snprintf(line, sizeof(line), "HEARTBEAT\t%s\n", util_id());
            net_send_line(line);
        }
    }
    return 0;
}

static void hb_start(void)
{
    if (g_hb_thread)
        return;
    g_hb_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_hb_stop)
        return;
    g_hb_thread = CreateThread(NULL, 0, hb_thread, NULL, 0, NULL);
    if (!g_hb_thread) {
        CloseHandle(g_hb_stop);
        g_hb_stop = NULL;
    }
}

static void hb_stop(void)
{
    if (g_hb_stop)
        SetEvent(g_hb_stop);
    if (g_hb_thread) {
        WaitForSingleObject(g_hb_thread, 5000);
        CloseHandle(g_hb_thread);
        g_hb_thread = NULL;
    }
    if (g_hb_stop) {
        CloseHandle(g_hb_stop);
        g_hb_stop = NULL;
    }
}

static char *build_hello(void)
{
    wchar_t wbuf[256];
    char host[256] = "pc";
    char user[256] = "user";
    char os[192] = "Windows";
    const char *arch = (sizeof(void *) == 8) ? "x64" : "x86";
    char *u;
    char *line;
    size_t need;
    DWORD n;
    int elev;

    n = 255;
    if (GetComputerNameW(wbuf, &n)) {
        u = util_wide_to_utf8(wbuf);
        if (u) {
            strncpy(host, u, sizeof(host) - 1);
            host[sizeof(host) - 1] = '\0';
            free(u);
        }
    }
    n = 255;
    if (GetUserNameW(wbuf, &n)) {
        u = util_wide_to_utf8(wbuf);
        if (u) {
            strncpy(user, u, sizeof(user) - 1);
            user[sizeof(user) - 1] = '\0';
            free(u);
        }
    }
    util_os_string(os, sizeof(os));

    util_sanitize(host);
    util_sanitize(user);
    util_sanitize(os);

    elev = util_is_elevated();

    need = strlen(util_id()) + strlen(host) + strlen(user) + strlen(os) +
           strlen(arch) + strlen(ABRI_VERSION) + 64;
    line = (char *)malloc(need);
    if (!line)
        return NULL;
    _snprintf(line, need, "HELLO\t%s\t%s\t%s\t%s\t%s\t%s\t%d\n", util_id(),
              host, user, os, arch, ABRI_VERSION, elev);
    line[need - 1] = '\0';
    return line;
}

static void net_session(void)
{
    net_reader_t r;
    char *line = NULL;

    {
        char *hello = build_hello();
        if (hello) {
            if (net_send_line(hello) != 0) {
                free(hello);
                return;
            }
            free(hello);
        }
    }

    if (reader_init(&r) != 0)
        return;

    hb_start();

    for (;;) {
        int rc = reader_line(&r, &line);
        if (rc != 1)
            break;
        if (strncmp(line, "CMD\t", 4) == 0)
            cmds_handle_line(line);
    }

    hb_stop();
    reader_free(&r);
}

void net_run(void)
{
    int backoff = NET_BACKOFF_MIN;

    for (;;) {
        if (net_connect() == 0) {
            backoff = NET_BACKOFF_MIN;
            net_session();
            net_close();
        }

        Sleep((DWORD)backoff * 1000);

        backoff += 5;
        if (backoff > NET_BACKOFF_MAX)
            backoff = NET_BACKOFF_MAX;
    }
}
