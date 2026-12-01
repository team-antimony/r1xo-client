/* See skin.h. */
#include "skin.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma comment(lib, "msimg32.lib")
#pragma comment(lib, "gdi32.lib")

static unsigned le32(const unsigned char *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24;
}

static int make_dib(struct sprite *s, int w, int h)
{
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    memset(s, 0, sizeof *s);
    s->bmp = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &s->bits, NULL, 0);
    if (!s->bmp || !s->bits) {
        if (s->bmp)
            DeleteObject(s->bmp);
        memset(s, 0, sizeof *s);
        return 0;
    }
    s->w = w;
    s->h = h;
    return 1;
}

int sprite_load_mem(struct sprite *s, const unsigned char *buf, size_t n)
{
    const unsigned char *px;
    unsigned off, hdr, comp;
    int w, h, bottom_up, x, y;
    memset(s, 0, sizeof *s);
    if (!buf || n < 54 || n > 16 * 1024 * 1024)
        return 0;
    if (buf[0] != 'B' || buf[1] != 'M')
        return 0;
    off = le32(buf + 10);
    hdr = le32(buf + 14);
    if (hdr < 40 || 14 + hdr > n)
        return 0;
    w = (int)le32(buf + 18);
    h = (int)le32(buf + 22);
    comp = le32(buf + 30);
    bottom_up = h > 0;
    if (h < 0)
        h = -h;
    if (w <= 0 || w > 4096 || h <= 0 || h > 4096 || buf[28] != 32 || buf[29] != 0 || (comp != 0 && comp != 3))
        return 0;
    if (comp == 3 && hdr >= 52 && (le32(buf + 54) != 0x00ff0000 || le32(buf + 58) != 0x0000ff00 || le32(buf + 62) != 0xff))
        return 0; /* only the usual BGRA layout */
    if ((size_t)off + (size_t)w * (size_t)h * 4 > n || !make_dib(s, w, h))
        return 0;
    px = buf + off;
    for (y = 0; y < h; y++) {
        const unsigned char *in = px + (size_t)(bottom_up ? h - 1 - y : y) * w * 4;
        unsigned char *out = (unsigned char *)s->bits + (size_t)y * w * 4;
        for (x = 0; x < w; x++, in += 4, out += 4) {
            unsigned a = in[3];
            out[0] = (unsigned char)(in[0] * a / 255); /* premultiplied for AlphaBlend */
            out[1] = (unsigned char)(in[1] * a / 255);
            out[2] = (unsigned char)(in[2] * a / 255);
            out[3] = (unsigned char)a;
        }
    }
    return 1;
}

int sprite_load_res(struct sprite *s, const char *res_name)
{
    HRSRC hr;
    HGLOBAL hg;
    DWORD sz;
    const unsigned char *ptr;
    memset(s, 0, sizeof *s);
    if (!res_name)
        return 0;
    hr = FindResourceA(NULL, res_name, RT_RCDATA);
    if (!hr)
        return 0;
    sz = SizeofResource(NULL, hr);
    hg = LoadResource(NULL, hr);
    ptr = hg ? (const unsigned char *)LockResource(hg) : NULL;
    return ptr && sz ? sprite_load_mem(s, ptr, (size_t)sz) : 0;
}

int sprite_load(struct sprite *s, const char *path)
{
    FILE *f = fopen(path, "rb");
    unsigned char *buf = NULL;
    long n;
    int ok = 0;
    memset(s, 0, sizeof *s);
    if (!f)
        return 0;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n >= 54 && n <= 16 * 1024 * 1024 && (buf = (unsigned char *)malloc((size_t)n)) &&
        fread(buf, 1, (size_t)n, f) == (size_t)n)
        ok = sprite_load_mem(s, buf, (size_t)n);
    fclose(f);
    free(buf);
    return ok;
}

int sprite_scaled(struct sprite *dst, const struct sprite *src, int w, int h)
{
    int x, y;
    if (!src->bits || w <= 0 || h <= 0 || !make_dib(dst, w, h))
        return 0;
    for (y = 0; y < h; y++) {
        int y0 = y * src->h / h, y1 = (y + 1) * src->h / h;
        if (y1 <= y0)
            y1 = y0 + 1;
        for (x = 0; x < w; x++) {
            int x0 = x * src->w / w, x1 = (x + 1) * src->w / w, sx, sy;
            unsigned long sum[4] = {0, 0, 0, 0}, cnt;
            if (x1 <= x0)
                x1 = x0 + 1;
            for (sy = y0; sy < y1 && sy < src->h; sy++)
                for (sx = x0; sx < x1 && sx < src->w; sx++) {
                    const unsigned char *p = (const unsigned char *)src->bits + ((size_t)sy * src->w + sx) * 4;
                    sum[0] += p[0], sum[1] += p[1], sum[2] += p[2], sum[3] += p[3];
                }
            cnt = (unsigned long)(y1 - y0) * (x1 - x0);
            {
                unsigned char *o = (unsigned char *)dst->bits + ((size_t)y * w + x) * 4;
                o[0] = (unsigned char)(sum[0] / cnt), o[1] = (unsigned char)(sum[1] / cnt);
                o[2] = (unsigned char)(sum[2] / cnt), o[3] = (unsigned char)(sum[3] / cnt);
            }
        }
    }
    return 1;
}

void sprite_free(struct sprite *s)
{
    if (s->bmp)
        DeleteObject(s->bmp);
    memset(s, 0, sizeof *s);
}

void sprite_draw(HDC dc, const struct sprite *s, int x, int y, int alpha)
{
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, (BYTE)alpha, AC_SRC_ALPHA};
    HDC mem;
    HGDIOBJ old;
    if (!s->bmp)
        return;
    mem = CreateCompatibleDC(dc);
    old = SelectObject(mem, s->bmp);
    AlphaBlend(dc, x, y, s->w, s->h, mem, 0, 0, s->w, s->h, bf);
    SelectObject(mem, old);
    DeleteDC(mem);
}

void blend_rect(HDC dc, const RECT *r, COLORREF c, int alpha)
{
    struct sprite one;
    unsigned char *p;
    int w = r->right - r->left, h = r->bottom - r->top;
    if (w <= 0 || h <= 0 || !make_dib(&one, 1, 1))
        return;
    p = (unsigned char *)one.bits;
    p[0] = GetBValue(c), p[1] = GetGValue(c), p[2] = GetRValue(c), p[3] = 255;
    {
        BLENDFUNCTION bf = {AC_SRC_OVER, 0, (BYTE)alpha, 0}; /* constant alpha only, the source has none */
        HDC mem = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(mem, one.bmp);
        AlphaBlend(dc, r->left, r->top, w, h, mem, 0, 0, 1, 1, bf);
        SelectObject(mem, old);
        DeleteDC(mem);
    }
    sprite_free(&one);
}
