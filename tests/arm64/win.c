/* A windowed Windows program for the arm64 path: a window and its messages, GDI drawing into a memory bitmap read
   back pixel by pixel, and Direct3D 9 (clear, one triangle, the render target read back). Every line it prints is a
   computed value, so the x86-64 and arm64 conversions of the same exe must print the same text. Built as a 32-bit
   and as a 64-bit program (tests/arm64/build.sh). It opens a window and uses the GPU, so it is run on a Mac with a
   display, never headless. It quits by itself after a few frames. */
typedef __SIZE_TYPE__ size_t;
typedef __UINTPTR_TYPE__ WPARAM;
typedef __INTPTR_TYPE__ LPARAM, LRESULT;
typedef unsigned int UINT, DWORD;
typedef void *HWND, *HDC, *HGDIOBJ, *HINSTANCE, *HBITMAP, *HBRUSH, *HPEN;
#define WINAPI __stdcall
typedef LRESULT (WINAPI *WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef struct { int left, top, right, bottom; } RECT;
typedef struct { UINT style; WNDPROC proc; int cls_extra, wnd_extra; HINSTANCE inst; void *icon, *cursor; HBRUSH bg; const char *menu, *name; } WNDCLASSA;
typedef struct { HWND hwnd; UINT message; WPARAM wp; LPARAM lp; DWORD time; int x, y; } MSG;
typedef struct { HDC hdc; int erase; RECT paint; int restore, incupdate; unsigned char reserved[32]; } PAINTSTRUCT;
typedef struct { DWORD size; int width, height; unsigned short planes, bits; DWORD compression, image_size; int xppm, yppm; DWORD used, important; DWORD colors[3]; } BITMAPINFO;

int printf(const char *, ...);
#define IMP __declspec(dllimport)
IMP unsigned short WINAPI RegisterClassA(const WNDCLASSA *);
IMP HWND WINAPI CreateWindowExA(DWORD, const char *, const char *, DWORD, int, int, int, int, HWND, void *, HINSTANCE, void *);
IMP int WINAPI ShowWindow(HWND, int);
IMP int WINAPI UpdateWindow(HWND);
IMP LRESULT WINAPI DefWindowProcA(HWND, UINT, WPARAM, LPARAM);
IMP int WINAPI PeekMessageA(MSG *, HWND, UINT, UINT, UINT);
IMP int WINAPI TranslateMessage(const MSG *);
IMP LRESULT WINAPI DispatchMessageA(const MSG *);
IMP int WINAPI DestroyWindow(HWND);
IMP void WINAPI PostQuitMessage(int);
IMP HDC WINAPI BeginPaint(HWND, PAINTSTRUCT *);
IMP int WINAPI EndPaint(HWND, const PAINTSTRUCT *);
IMP int WINAPI FillRect(HDC, const RECT *, HBRUSH);
IMP int WINAPI GetClientRect(HWND, RECT *);
IMP HDC WINAPI CreateCompatibleDC(HDC);
IMP HBITMAP WINAPI CreateDIBSection(HDC, const BITMAPINFO *, UINT, void **, void *, DWORD);
IMP HGDIOBJ WINAPI SelectObject(HDC, HGDIOBJ);
IMP HBRUSH WINAPI CreateSolidBrush(DWORD);
IMP HPEN WINAPI CreatePen(int, int, DWORD);
IMP int WINAPI DeleteObject(HGDIOBJ);
IMP int WINAPI DeleteDC(HDC);
IMP int WINAPI Rectangle(HDC, int, int, int, int);
IMP int WINAPI MoveToEx(HDC, int, int, void *);
IMP int WINAPI LineTo(HDC, int, int);
IMP DWORD WINAPI SetPixel(HDC, int, int, DWORD);
IMP DWORD WINAPI GetPixel(HDC, int, int);
IMP int WINAPI GdiFlush(void);
IMP int WINAPI BitBlt(HDC, int, int, int, int, HDC, int, int, DWORD);
IMP int WINAPI StretchBlt(HDC, int, int, int, int, HDC, int, int, int, int, DWORD);
IMP void *WINAPI Direct3DCreate9(UINT);
IMP void WINAPI ExitProcess(UINT);
IMP void WINAPI Sleep(DWORD);
IMP HINSTANCE WINAPI GetModuleHandleA(const char *);

static int n_create, n_size, n_paint, n_destroy, n_other;
static LRESULT WINAPI wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == 0x0001) { n_create++; return 0; }                           /* WM_CREATE */
    if (m == 0x0005) { n_size++; return 0; }                             /* WM_SIZE */
    if (m == 0x000f) { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT r; GetClientRect(h, &r);
                       HBRUSH b = CreateSolidBrush(0x00336699); FillRect(dc, &r, b); DeleteObject(b); EndPaint(h, &ps); n_paint++; return 0; }
    if (m == 0x0002) { n_destroy++; PostQuitMessage(0); return 0; }      /* WM_DESTROY */
    n_other++;
    return DefWindowProcA(h, m, wp, lp);
}

static DWORD fnv(const unsigned char *p, size_t n) { DWORD h = 2166136261u; for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u; return h; }

/* GDI into a 64 x 64 32-bit memory bitmap: solid fills, an outlined rectangle, a line, single pixels */
static void gdi_test(void) {
    BITMAPINFO bi = {40, 64, -64, 1, 32, 0, 0, 0, 0, 0, 0};
    void *bits = 0; HDC dc = CreateCompatibleDC(0); HBITMAP bm = CreateDIBSection(dc, &bi, 0, &bits, 0, 0);
    HGDIOBJ old = SelectObject(dc, bm);
    RECT all = {0, 0, 64, 64}; HBRUSH white = CreateSolidBrush(0x00ffffff); FillRect(dc, &all, white);
    RECT box = {8, 8, 24, 20}; HBRUSH red = CreateSolidBrush(0x000000ff); FillRect(dc, &box, red);
    HPEN pen = CreatePen(0, 1, 0x00ff0000); HGDIOBJ op = SelectObject(dc, pen); HGDIOBJ ob = SelectObject(dc, white);
    Rectangle(dc, 30, 30, 50, 44);
    MoveToEx(dc, 0, 60, 0); LineTo(dc, 63, 60);
    for (int i = 0; i < 8; i++) SetPixel(dc, 2 + i, 50, 0x0000ff00);
    GdiFlush();
    unsigned *px = bits; int red_n = 0, blue_n = 0, green_n = 0, white_n = 0;
    for (int i = 0; bits && i < 64 * 64; i++) { unsigned v = px[i] & 0xffffff; if (v == 0xff0000) red_n++; else if (v == 0x0000ff) blue_n++; else if (v == 0x00ff00) green_n++; else if (v == 0xffffff) white_n++; }
    printf("gdi bits %s, red %d blue %d green %d white %d\n", bits ? "yes" : "no", red_n, blue_n, green_n, white_n);
    printf("gdi getpixel %06x %06x %06x %06x\n", GetPixel(dc, 10, 10) & 0xffffff, GetPixel(dc, 30, 35) & 0xffffff, GetPixel(dc, 5, 60) & 0xffffff, GetPixel(dc, 4, 50) & 0xffffff);
    printf("gdi hash %08x\n", bits ? fnv(bits, 64 * 64 * 4) : 0);
    /* copies between bitmaps: StretchBlt has eleven arguments, the last ones narrow (a calling convention check) */
    void *b2 = 0; HDC d2 = CreateCompatibleDC(0); HBITMAP m2 = CreateDIBSection(d2, &bi, 0, &b2, 0, 0); HGDIOBJ o2 = SelectObject(d2, m2);
    RECT all2 = {0, 0, 64, 64}; HBRUSH black = CreateSolidBrush(0); FillRect(d2, &all2, black);
    BitBlt(d2, 40, 2, 16, 12, dc, 8, 8, 0x00cc0020);
    StretchBlt(d2, 4, 20, 32, 24, dc, 8, 8, 16, 12, 0x00cc0020);
    GdiFlush();
    int copied = 0; unsigned *q = b2;
    for (int i = 0; b2 && i < 64 * 64; i++) if ((q[i] & 0xffffff) == 0x0000ff) copied++;
    printf("gdi blt red %d, at %06x %06x %06x\n", copied, GetPixel(d2, 45, 6) & 0xffffff, GetPixel(d2, 20, 30) & 0xffffff, GetPixel(d2, 2, 2) & 0xffffff);
    SelectObject(d2, o2); DeleteObject(m2); DeleteObject(black); DeleteDC(d2);
    SelectObject(dc, op); SelectObject(dc, ob); SelectObject(dc, old);
    DeleteObject(pen); DeleteObject(red); DeleteObject(white); DeleteObject(bm); DeleteDC(dc);
}

/* Direct3D 9 through its vtables (no SDK headers): method k of an interface is entry k of its table */
#define VT(o) (*(void ***)(o))
typedef struct { UINT w, h, fmt, count, ms, msq, swap; HWND win; int windowed, autodepth; UINT depthfmt, flags, refresh, interval; } PP;
typedef struct { float x, y, z, rhw; DWORD c; } VTX;
typedef struct { int pitch; void *bits; } LOCKED;
static void d3d_test(HWND w) {
    void *d3d = Direct3DCreate9(32);
    if (!d3d) { printf("d3d9 none\n"); return; }
    PP pp = {128, 128, 22, 1, 0, 0, 1, w, 1, 0, 0, 0, 0, 0};
    void *dev = 0;
    long hr = ((long (WINAPI *)(void *, UINT, UINT, HWND, DWORD, PP *, void **))VT(d3d)[16])(d3d, 0, 1, w, 0x20, &pp, &dev);
    printf("d3d9 device %s %lx\n", dev ? "yes" : "no", (unsigned long)hr & 0xffffffff);
    if (!dev) return;
    ((long (WINAPI *)(void *, UINT, DWORD))VT(dev)[57])(dev, 137, 0);   /* lighting off */
    ((long (WINAPI *)(void *, UINT, DWORD))VT(dev)[57])(dev, 22, 1);    /* no culling */
    ((long (WINAPI *)(void *, DWORD, const void *, DWORD, DWORD, float, DWORD))VT(dev)[43])(dev, 0, 0, 1, 0xff204080, 1.0f, 0);
    ((long (WINAPI *)(void *))VT(dev)[41])(dev);
    VTX v[3] = {{16, 16, 0.5f, 1, 0xffff8000}, {112, 16, 0.5f, 1, 0xffff8000}, {64, 112, 0.5f, 1, 0xffff8000}};
    ((long (WINAPI *)(void *, DWORD))VT(dev)[89])(dev, 0x4 | 0x40);
    hr = ((long (WINAPI *)(void *, UINT, UINT, const void *, UINT))VT(dev)[83])(dev, 4, 1, v, sizeof v[0]);
    ((long (WINAPI *)(void *))VT(dev)[42])(dev);
    void *rt = 0, *off = 0;
    ((long (WINAPI *)(void *, DWORD, void **))VT(dev)[38])(dev, 0, &rt);
    ((long (WINAPI *)(void *, UINT, UINT, UINT, UINT, void **, void *))VT(dev)[36])(dev, 128, 128, 22, 2, &off, 0);
    long g = rt && off ? ((long (WINAPI *)(void *, void *, void *))VT(dev)[32])(dev, rt, off) : -1;
    LOCKED lk = {0, 0};
    if (off && !g) ((long (WINAPI *)(void *, LOCKED *, const RECT *, DWORD))VT(off)[13])(off, &lk, 0, 0x10);
    if (lk.bits) {
        unsigned *p = lk.bits; int stride = lk.pitch / 4, tri = 0, bg = 0;
        for (int y = 0; y < 128; y++) for (int x = 0; x < 128; x++) { unsigned c = p[y * stride + x] & 0xffffff; if (c == 0xff8000) tri++; else if (c == 0x204080) bg++; }
        printf("d3d9 draw %lx, center %06x corner %06x, triangle %d background %d\n", (unsigned long)hr & 0xffffffff,
               p[64 * stride + 64] & 0xffffff, p[2 * stride + 2] & 0xffffff, tri, bg);
        ((long (WINAPI *)(void *))VT(off)[14])(off);
    } else printf("d3d9 readback failed %lx\n", (unsigned long)g & 0xffffffff);
    ((long (WINAPI *)(void *, const RECT *, const RECT *, HWND, const void *))VT(dev)[17])(dev, 0, 0, 0, 0);
    if (off) ((long (WINAPI *)(void *))VT(off)[2])(off);
    if (rt) ((long (WINAPI *)(void *))VT(rt)[2])(rt);
    ((long (WINAPI *)(void *))VT(dev)[2])(dev);
    ((long (WINAPI *)(void *))VT(d3d)[2])(d3d);
}

int main(void) {
    HINSTANCE inst = GetModuleHandleA(0);
    WNDCLASSA wc = {3, wndproc, 0, 0, inst, 0, 0, 0, 0, "daisytest"};
    printf("class %s\n", RegisterClassA(&wc) ? "yes" : "no");
    HWND w = CreateWindowExA(0, "daisytest", "DAISY arm64 test", 0x00cf0000 | 0x10000000, 100, 100, 320, 240, 0, 0, inst, 0);
    printf("window %s, created %d\n", w ? "yes" : "no", n_create);
    ShowWindow(w, 5); UpdateWindow(w);
    gdi_test();
    d3d_test(w);
    MSG m; int msgs = 0;
    for (int frame = 0; frame < 30; frame++) { while (PeekMessageA(&m, 0, 0, 0, 1)) { TranslateMessage(&m); DispatchMessageA(&m); msgs++; } Sleep(10); }
    DestroyWindow(w);
    while (PeekMessageA(&m, 0, 0, 0, 1)) { if (m.message == 0x0012) break; DispatchMessageA(&m); }
    printf("messages: painted %s, sized %s, destroyed %d\n", n_paint ? "yes" : "no", n_size ? "yes" : "no", n_destroy);
    printf("done\n");
    return 0;
}
int _fltused = 0x9875;
void mainCRTStartup(void) { ExitProcess((unsigned)main()); }
