#pragma once
/* kinds: 1 bitmap 2 brush 3 other 4 font 5 pen 6 region 8 icon 9 device 10 cursor 11 image list */
typedef struct gobj { int kind, w, h, bpp, stride, own; uint8_t *bits; uint32_t pal[256], color; void *ct; float em, asc, desc, lead; int weight, italic, height; uint16_t face[32];
    int stock, style, nr, hotx, hoty; struct gobj *pat; int32_t *rr; uint32_t *px; int under; } gobj;
typedef struct gdc { int kind; void *win; gobj *bmp, *br; uint32_t text, bk; int bkmode, align; gobj *font; int x, y;
    gobj *pen, *vis, *clip, *eff; int ox, oy, wx, wy, vx, vy, rop; uint32_t dcb, dcp; int smode, dirty; struct gdc *saved; int screen; } gdc;   /* screen: GetDC(NULL), read as a picture of the display */
int w64_surface(void *win, uint32_t **px, int *W, int *H); void w64_surface_show(void *win); void w64_surface_dirty(void *win); void w64_surface_flush(void);
gobj *w64_rg(int n, const int32_t *r); gobj *w64_rg_op(const gobj *a, const gobj *b, int mode); void w64_rg_free(gobj *);
gdc *w64_dc(void *win, gobj *vis, int ox, int oy); void w64_dc_free(gdc *);
int w64_rop_fill(gdc *d, int x, int y, int w, int h, gobj *br, uint32_t rop); void w64_argb(gdc *d, int x, int y, int w, int h, const uint32_t *px, int sw, int sh, int grey);
gobj *w64_icon(const uint8_t *p, uint32_t n); int w64_draw_text(gdc *d, const uint16_t *s, int n, int32_t *r, uint32_t f); int w64_text_size(gdc *d, const uint16_t *s, int n, int32_t *o);
gobj *w64_brush(uint32_t c); gobj *w64_stock(int i); void w64_line(gdc *d, int x0, int y0, int x1, int y1, uint32_t c); gobj *w64_uifont(void);
/* windows, as the drawing code needs them */
void *w64_top(void *win); void w64_caret_box(void *top, int32_t *r);
uint32_t w64_pixel(const gobj *b, int x, int y); gobj *w64_new_bitmap(int w, int h); gobj *w64_bitmap_dib(const uint8_t *bi, uint32_t n, uint32_t u);
