#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wincrypt.h>
#include <shlobj.h>

static const char kB64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t util_b64_encode(const unsigned char *in, size_t inlen, char *out, size_t outcap)
{
    size_t need = ((inlen + 2) / 3) * 4;
    size_t i, o = 0;

    if (!out || outcap < need + 1)
        return 0;
    if (inlen && !in)
        return 0;

    for (i = 0; i + 2 < inlen; i += 3) {
        unsigned v = (in[i] << 16) | (in[i + 1] << 8) | in[i + 2];
        out[o++] = kB64[(v >> 18) & 63];
        out[o++] = kB64[(v >> 12) & 63];
        out[o++] = kB64[(v >> 6) & 63];
        out[o++] = kB64[v & 63];
    }
    if (i < inlen) {
        unsigned v = in[i] << 16;
        if (i + 1 < inlen)
            v |= in[i + 1] << 8;
        out[o++] = kB64[(v >> 18) & 63];
        out[o++] = kB64[(v >> 12) & 63];
        out[o++] = (i + 1 < inlen) ? kB64[(v >> 6) & 63] : '=';
        out[o++] = '=';
    }
    out[o] = '\0';
    return o;
}

char *util_b64_encode_alloc(const unsigned char *in, size_t inlen)
{
    size_t need = ((inlen + 2) / 3) * 4;
    char *out = (char *)malloc(need + 1);
    if (!out)
        return NULL;
    if (util_b64_encode(in, inlen, out, need + 1) == 0 && inlen > 0) {
        free(out);
        return NULL;
    }
    return out;
}

static int b64_val(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

unsigned char *util_b64_decode(const char *in, size_t inlen, size_t *outlen)
{
    size_t i, o = 0;
    unsigned char *out;
    size_t cap;

    if (outlen)
        *outlen = 0;
    if (!in) {
        if (outlen)
            *outlen = 0;
        out = (unsigned char *)malloc(1);
        return out;
    }

    cap = (inlen / 4) * 3 + 4;
    out = (unsigned char *)malloc(cap ? cap : 1);
    if (!out)
        return NULL;

    i = 0;
    while (i < inlen) {
        int q[4], n = 0;
        while (i < inlen && n < 4) {
            char c = in[i];
            if (c == '=' || c == '\r' || c == '\n' || c == '\t' || c == ' ') {
                if (c == '=') {
                    while (i < inlen && in[i] != '\r' && in[i] != '\n')
                        i++;
                    break;
                }
                i++;
                continue;
            }
            q[n] = b64_val((unsigned char)c);
            if (q[n] < 0) {        
                free(out);
                return NULL;
            }
            n++;
            i++;
        }
        if (n == -1)
            break;
        if (n == 0)
            break;
        if (n == 1) {
            free(out);
            return NULL;
        }
        if (o + 3 >= cap) {
            unsigned char *nb;
            cap = cap * 2 + 8;
            nb = (unsigned char *)realloc(out, cap);
            if (!nb) {
                free(out);
                return NULL;
            }
            out = nb;
        }
        out[o] = (unsigned char)((q[0] << 2) | (q[1] >> 4));
        o++;
        if (n > 2) {
            out[o++] = (unsigned char)(((q[1] & 15) << 4) | (q[2] >> 2));
            if (n > 3)
                out[o++] = (unsigned char)(((q[2] & 3) << 6) | q[3]);
        }
        if (n < 4)
            break;
    }

    if (outlen)
        *outlen = o;
    return out;
}

wchar_t *util_utf8_to_wide_n(const char *s, size_t n, int *outchars)
{
    int need;
    wchar_t *w;

    if (outchars)
        *outchars = 0;
    if (!s)
        return NULL;
    need = MultiByteToWideChar(CP_UTF8, 0, s, (int)n, NULL, 0);
    if (need <= 0)
        return NULL;
    w = (wchar_t *)malloc(((size_t)need + 1) * sizeof(wchar_t));
    if (!w)
        return NULL;
    if (MultiByteToWideChar(CP_UTF8, 0, s, (int)n, w, need) <= 0) {
        free(w);
        return NULL;
    }
    w[need] = L'\0';
    if (outchars)
        *outchars = need;
    return w;
}

wchar_t *util_utf8_to_wide(const char *s)
{
    if (!s)
        return NULL;
    return util_utf8_to_wide_n(s, strlen(s), NULL);
}

char *util_wide_to_utf8(const wchar_t *s)
{
    int need;
    char *u;

    if (!s)
        return NULL;
    need = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    if (need <= 0)
        return NULL;
    u = (char *)malloc((size_t)need);
    if (!u)
        return NULL;
    if (WideCharToMultiByte(CP_UTF8, 0, s, -1, u, need, NULL, NULL) <= 0) {
        free(u);
        return NULL;
    }
    return u;
}

int util_file_read(const wchar_t *path, unsigned char **data, size_t *len)
{
    HANDLE h;
    LARGE_INTEGER sz;
    unsigned char *buf;
    size_t off = 0;

    if (!path || !data || !len)
        return -1;
    *data = NULL;
    *len = 0;

    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return -1;

    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 ||
        (unsigned long long)sz.QuadPart > (unsigned long long)ABRI_MAX_READ) {
        CloseHandle(h);
        return -1;
    }

    buf = (unsigned char *)malloc(sz.QuadPart ? (size_t)sz.QuadPart : 1);
    if (!buf) {
        CloseHandle(h);
        return -1;
    }

    while (off < (size_t)sz.QuadPart) {
        DWORD chunk = (DWORD)((size_t)sz.QuadPart - off);
        DWORD got = 0;
        if (chunk > 1u << 20)
            chunk = 1u << 20;
        if (!ReadFile(h, buf + off, chunk, &got, NULL) || got == 0)
            break;
        off += got;
    }
    CloseHandle(h);

    if (off != (size_t)sz.QuadPart) {
        free(buf);
        return -1;
    }
    *data = buf;
    *len = off;
    return 0;
}

int util_file_write(const wchar_t *path, const void *data, size_t len)
{
    HANDLE h;
    size_t off = 0;

    if (!path)
        return -1;
    h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return -1;

    while (off < len) {
        DWORD chunk = (DWORD)(len - off);
        DWORD put = 0;
        if (chunk > 1u << 20)
            chunk = 1u << 20;
        if (!WriteFile(h, (const char *)data + off, chunk, &put, NULL) || put == 0) {
            CloseHandle(h);
            DeleteFileW(path);
            return -1;
        }
        off += put;
    }
    CloseHandle(h);
    return 0;
}

int util_file_exists(const wchar_t *path)
{
    DWORD a;
    if (!path)
        return 0;
    a = GetFileAttributesW(path);
    return (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY));
}

int util_file_delete(const wchar_t *path)
{
    if (!path)
        return -1;
    return DeleteFileW(path) ? 0 : -1;
}

const wchar_t *util_appname_w(void)
{
    static wchar_t g_name[128];
    static volatile LONG g_done = 0;

    if (!g_done) {
        if (g_name[0] == L'\0') {
            int n = MultiByteToWideChar(CP_UTF8, 0, CFG_APPNAME, -1, g_name, 128);
            if (n <= 0)
                g_name[0] = L'?';
        }
        InterlockedExchange((volatile LONG *)&g_done, 1);
    }
    return g_name;
}

int util_localappdata(wchar_t *out, size_t cap)
{
    DWORD n;
    if (!out || cap == 0)
        return -1;
    n = GetEnvironmentVariableW(L"LOCALAPPDATA", out, (DWORD)cap);
    if (n > 0 && n < cap)
        return 0;
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, out)))
        return -1;
    return 0;
}

int util_app_path(wchar_t *out, size_t cap)
{
    DWORD n;
    if (!out || cap == 0)
        return -1;
    n = GetModuleFileNameW(NULL, out, (DWORD)cap);
    if (n == 0 || n >= cap) {
        size_t big = cap * 4;
        wchar_t *tmp = (wchar_t *)malloc(big * sizeof(wchar_t));
        if (!tmp)
            return -1;
        n = GetModuleFileNameW(NULL, tmp, (DWORD)big);
        if (n == 0 || n >= big) {
            free(tmp);
            return -1;
        }
        if (n + 1 > cap) {
            free(tmp);
            return -1;
        }
        memcpy(out, tmp, (n + 1) * sizeof(wchar_t));
        free(tmp);
    }
    return 0;
}

int util_app_path_named(wchar_t *out, size_t cap, const wchar_t *suffix)
{
    wchar_t dir[MAX_PATH];
    const wchar_t *app = util_appname_w();

    if (util_localappdata(dir, MAX_PATH) != 0)
        return -1;
    if (_snwprintf(out, cap, L"%s\\%s%s", dir, app, suffix ? suffix : L"") < 0)
        return -1;
    out[cap - 1] = L'\0';
    return 0;
}


static char g_id[17];

static void id_random(unsigned char *buf, size_t n)
{
    HCRYPTPROV prov = 0;
    int ok = 0;

    if (CryptAcquireContextW(&prov, NULL, NULL, PROV_RSA_FULL,
                             CRYPT_VERIFYCONTEXT | CRYPT_SILENT)) {
        ok = CryptGenRandom(prov, (DWORD)n, buf) ? 1 : 0;
        CryptReleaseContext(prov, 0);
    }
    if (!ok) {
        size_t i;
        DWORD t = GetTickCount();
        for (i = 0; i < n; i++) {
            t = t * 1103515245u + 12345u + (DWORD)(size_t)&t + i;
            buf[i] = (unsigned char)(t >> 16);
        }
        CryptAcquireContextW(&prov, NULL, NULL, PROV_RSA_FULL,
                             CRYPT_VERIFYCONTEXT | CRYPT_SILENT);
        if (prov) {
            CryptGenRandom(prov, (DWORD)n, buf);
            CryptReleaseContext(prov, 0);
        }
    }
}

int util_id_init(void)
{
    wchar_t path[MAX_PATH];
    unsigned char *data = NULL;
    size_t len = 0, i;
    int valid = 0;

    if (util_app_path_named(path, MAX_PATH, L".dat") != 0)
        return -1;

    if (util_file_read(path, &data, &len) == 0 && data) {
        if (len >= 16) {
            valid = 1;
            for (i = 0; i < 16; i++) {
                char c = (char)data[i];
                int hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                          (c >= 'A' && c <= 'F');
                if (!hex) {
                    valid = 0;
                    break;
                }
                g_id[i] = (char)((c >= 'A' && c <= 'F') ? (c + 32) : c);
            }
        }
        free(data);
        if (valid) {
            g_id[16] = '\0';
            return 0;
        }
    }

    {
        unsigned char rnd[8];
        id_random(rnd, sizeof(rnd));
        for (i = 0; i < 8; i++)
            _snprintf(g_id + i * 2, 3, "%02x", rnd[i]);
        g_id[16] = '\0';
    }
    util_file_write(path, g_id, 16);
    return 0;
}

const char *util_id(void)
{
    if (g_id[0] == '\0')
        util_id_init();
    return g_id;
}

void util_sanitize(char *s)
{
    if (!s)
        return;
    for (; *s; s++) {
        if (*s == '\t' || *s == '\n' || *s == '\r')
            *s = ' ';
    }
}

typedef LONG (WINAPI *RtlGetVersionFn)(void *);

int util_os_string(char *out, size_t cap)
{
    wchar_t product[128];
    unsigned long long ver = 0;
    int have = 0;

    if (!out || cap == 0)
        return -1;
    out[0] = '\0';

    {
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (ntdll) {
            RtlGetVersionFn fn =
                (RtlGetVersionFn)GetProcAddress(ntdll, "RtlGetVersion");
            if (fn) {
                struct {
                    ULONG dwOSVersionInfoSize;
                    ULONG dwMajorVersion;
                    ULONG dwMinorVersion;
                    ULONG dwBuildNumber;
                    ULONG dwPlatformId;
                    WCHAR szCSDVersion[128];
                } vi;
                memset(&vi, 0, sizeof(vi));
                vi.dwOSVersionInfoSize = sizeof(vi);
                if (fn(&vi) == 0) {
                    ver = ((unsigned long long)vi.dwMajorVersion << 32) |
                          ((unsigned long long)vi.dwMinorVersion << 16) |
                          vi.dwBuildNumber;
                    have = 1;
                }
            }
        }
    }

    product[0] = L'\0';
    {
        HKEY k = NULL;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                          L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                          0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            DWORD type = 0, cb = sizeof(product) - sizeof(wchar_t);
            if (RegQueryValueExW(k, L"ProductName", NULL, &type,
                                 (LPBYTE)product, &cb) != ERROR_SUCCESS ||
                type != REG_SZ)
                product[0] = L'\0';
            RegCloseKey(k);
        }
    }

    if (!have) {
        OSVERSIONINFOW ovi;
        memset(&ovi, 0, sizeof(ovi));
        ovi.dwOSVersionInfoSize = sizeof(ovi);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
        if (GetVersionExW(&ovi))
#pragma GCC diagnostic pop
            ver = ((unsigned long long)ovi.dwMajorVersion << 32) |
                  ((unsigned long long)ovi.dwMinorVersion << 16) |
                  ovi.dwBuildNumber;
    }

    if (product[0]) {
        char *u = util_wide_to_utf8(product);
        if (u) {
            _snprintf(out, cap, "%s (%u.%u.%u)", u,
                      (unsigned)((ver >> 32) & 0xffff),
                      (unsigned)((ver >> 16) & 0xffff),
                      (unsigned)(ver & 0xffff));
            out[cap - 1] = '\0';
            free(u);
            return 0;
        }
    }

    _snprintf(out, cap, "Windows (%u.%u.%u)",
              (unsigned)((ver >> 32) & 0xffff),
              (unsigned)((ver >> 16) & 0xffff),
              (unsigned)(ver & 0xffff));
    out[cap - 1] = '\0';
    return 0;
}

int util_is_elevated(void)
{
    HANDLE tok = NULL;
    TOKEN_ELEVATION elev;
    DWORD sz = 0;
    int r = 0;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
        return 0;
    if (GetTokenInformation(tok, TokenElevation, &elev, sizeof(elev), &sz))
        r = elev.TokenIsElevated ? 1 : 0;
    CloseHandle(tok);
    return r;
}

void util_sleep(DWORD ms)
{
    Sleep(ms);
}

unsigned long util_now_ms(void)
{
    return (unsigned long)GetTickCount();
}
