#include "screen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCREEN_MAX_W 1280

int screen_capture(unsigned char **out, size_t *outlen)
{
    int w, h, tw, th;
    HDC screen = NULL, mem = NULL;
    HBITMAP bmp = NULL;
    HGDIOBJ old = NULL;
    BITMAPINFO bmi;
    unsigned char *padded = NULL, *img = NULL, *payload = NULL;
    size_t stride, rawsz, tight, total;
    int hdr;
    char header[64];
    int row;
    int ok = 0;

    if (!out || !outlen)
        return -1;
    *out = NULL;
    *outlen = 0;

    w = GetSystemMetrics(SM_CXSCREEN);
    h = GetSystemMetrics(SM_CYSCREEN);
    if (w <= 0 || h <= 0)
        return -1;

    tw = w;
    if (tw > SCREEN_MAX_W)
        tw = SCREEN_MAX_W;
    th = (int)(((long long)h * tw) / w);
    if (th < 1)
        th = 1;

    screen = GetDC(NULL);
    if (!screen)
        return -1;

    mem = CreateCompatibleDC(screen);
    bmp = CreateCompatibleBitmap(screen, tw, th);
    if (!mem || !bmp)
        goto done;

    old = SelectObject(mem, bmp);
    if (!old || old == HGDI_ERROR) {
        old = NULL;
        goto done;
    }

    if (tw != w || th != h) {
        SetStretchBltMode(mem, HALFTONE);
        SetBrushOrgEx(mem, 0, 0, NULL);
        if (!StretchBlt(mem, 0, 0, tw, th, screen, 0, 0, w, h, SRCCOPY))
            goto done;
    } else {
        if (!BitBlt(mem, 0, 0, w, h, screen, 0, 0, SRCCOPY))
            goto done;
    }

    SelectObject(mem, old);
    old = NULL;

    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = tw;
    bmi.bmiHeader.biHeight = -th;     
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 24;
    bmi.bmiHeader.biCompression = BI_RGB;

    stride = (((size_t)tw * 3) + 3) & ~(size_t)3;
    rawsz = stride * (size_t)th;
    tight = (size_t)tw * 3 * (size_t)th;

    padded = (unsigned char *)malloc(rawsz ? rawsz : 1);
    img = (unsigned char *)malloc(tight ? tight : 1);
    if (!padded || !img)
        goto done;

    if (!GetDIBits(screen, bmp, 0, (UINT)th, padded, &bmi, DIB_RGB_COLORS))
        goto done;

    for (row = 0; row < th; row++)
        memcpy(img + (size_t)row * (size_t)tw * 3,
               padded + (size_t)row * stride,
               (size_t)tw * 3);

    hdr = _snprintf(header, sizeof(header), "%dx%d\n", tw, th);
    if (hdr <= 0 || (size_t)hdr >= sizeof(header))
        goto done;

    total = (size_t)hdr + tight;
    payload = (unsigned char *)malloc(total ? total : 1);
    if (!payload)
        goto done;
    memcpy(payload, header, (size_t)hdr);
    memcpy(payload + hdr, img, tight);

    *out = payload;
    *outlen = total;
    payload = NULL;
    ok = 1;

done:
    if (old)
        SelectObject(mem, old);
    if (bmp)
        DeleteObject(bmp);
    if (mem)
        DeleteDC(mem);
    if (screen)
        ReleaseDC(NULL, screen);
    free(padded);
    free(img);
    free(payload);
    return ok ? 0 : -1;
}
