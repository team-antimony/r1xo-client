/* The optional pony skin's pictures: plain 32-bit BMPs with alpha (tools/assets/build_skin.py makes them from the
 * vectors), read by hand and drawn with GDI AlphaBlend. No PNG / SVG decoder, no GDI+ and no WIC, so there is nothing
 * for Wine or Proton to do differently from Windows. */
#pragma once
#include <windows.h>

struct sprite {
    int w, h;
    HBITMAP bmp; /* top-down 32-bit DIB section, premultiplied alpha */
    void *bits;
};

/* 1 on success; *s is zeroed on failure */
int sprite_load_mem(struct sprite *s, const unsigned char *buf, size_t len);
int sprite_load_res(struct sprite *s, const char *res_name);
int sprite_load(struct sprite *s, const char *path);
/* area-averaged copy at w x h (a drawn bitmap is never stretched: AlphaBlend's scaler differs between systems) */
int sprite_scaled(struct sprite *dst, const struct sprite *src, int w, int h);
void sprite_free(struct sprite *s);
/* alpha 0..255 on top of the sprite's own alpha */
void sprite_draw(HDC dc, const struct sprite *s, int x, int y, int alpha);
/* a flat colour at alpha 0..255 over the rectangle (the translucent panel) */
void blend_rect(HDC dc, const RECT *r, COLORREF c, int alpha);
