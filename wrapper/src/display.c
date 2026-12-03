/* The game draws its window with GDI at a fixed size. We hand it a memory DC on a virtual client of the size it
   expects (GetDC, BeginPaint and GetClientRect on its main window), then show that picture scaled in a
   resizable window or full screen, and map the mouse back. The play field shows as many 20 px tiles as the
   client has room for (the game works that out in WM_PAINT), so a bigger virtual client shows more of the
   32 x 32 tile map: View=full shows all of it. */
#include "common.h"
#include "gpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

enum { FILTER_SHARP, FILTER_NEAREST, FILTER_SMOOTH };
enum { FIT_ASPECT, FIT_INTEGER, FIT_STRETCH };

static struct {
    BOOL fullscreen;
    int scale;          /* window size in multiples of the game picture; 0 = biggest that fits */
    int filter;
    int fit;
    int cols, rows;     /* play field size in tiles */
    BOOL gpu;           /* Direct3D 11, else GDI */
    BOOL scale_cursors; /* the game's own cursors grow with the picture */
} cfg;

static HWND g_main;
static WNDPROC g_game_proc;
static int g_vw, g_vh;                  /* virtual client */
static HDC g_memdc;                     /* the game's window DC: our picture */
static HBITMAP g_dib;
static DWORD *g_bits;
static int g_refs;                      /* GetDC / BeginPaint not yet released */
static DWORD g_last_present;
static RECT g_dst;                      /* picture inside the real client */
static HDC g_middc;                     /* sharp filter: picture at an integer scale before the last step */
static HBITMAP g_mid;
static int g_mid_k;
static BOOL g_placing;

static HWND (WINAPI *real_CreateWindowExA)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
static HDC (WINAPI *real_GetDC)(HWND);
static int (WINAPI *real_ReleaseDC)(HWND, HDC);
static HDC (WINAPI *real_BeginPaint)(HWND, PAINTSTRUCT *);
static BOOL (WINAPI *real_EndPaint)(HWND, const PAINTSTRUCT *);
static BOOL (WINAPI *real_GetClientRect)(HWND, RECT *);
static BOOL (WINAPI *real_InvalidateRect)(HWND, const RECT *, BOOL);
static BOOL (WINAPI *real_PeekMessageA)(MSG *, HWND, UINT, UINT, UINT);
static INT_PTR (WINAPI *real_DialogBoxParamA)(HINSTANCE, LPCSTR, HWND, DLGPROC, LPARAM);
static HCURSOR (WINAPI *real_LoadCursorA)(HINSTANCE, LPCSTR);
static HCURSOR (WINAPI *real_SetCursor)(HCURSOR);

/* The main window is per-monitor DPI aware (we scale it ourselves, sharp); the game's dialogs stay DPI
   unaware, so Windows scales them with the system DPI like any old program. */
static DPI_AWARENESS_CONTEXT dpi_enter(void)
{
    return SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}
static void dpi_leave(DPI_AWARENESS_CONTEXT old)
{
    if (old) SetThreadDpiAwarenessContext(old);
}

void display_config(void)
{
    char buf[32];
    GetPrivateProfileStringA("Display", "Mode", "window", buf, sizeof buf, g_ini);
    cfg.fullscreen = !lstrcmpiA(buf, "fullscreen");
    cfg.scale = GetPrivateProfileIntA("Display", "Scale", 0, g_ini);
    GetPrivateProfileStringA("Display", "Filter", "sharp", buf, sizeof buf, g_ini);
    cfg.filter = !lstrcmpiA(buf, "nearest") ? FILTER_NEAREST : !lstrcmpiA(buf, "smooth") ? FILTER_SMOOTH : FILTER_SHARP;
    GetPrivateProfileStringA("Display", "Fit", "aspect", buf, sizeof buf, g_ini);
    cfg.fit = !lstrcmpiA(buf, "integer") ? FIT_INTEGER : !lstrcmpiA(buf, "stretch") ? FIT_STRETCH : FIT_ASPECT;
    GetPrivateProfileStringA("Display", "Renderer", "d3d11", buf, sizeof buf, g_ini);
    cfg.gpu = lstrcmpiA(buf, "gdi") != 0;
    GetPrivateProfileStringA("Display", "Cursor", "scaled", buf, sizeof buf, g_ini);
    cfg.scale_cursors = lstrcmpiA(buf, "original") != 0;
    GetPrivateProfileStringA("Display", "View", "full", buf, sizeof buf, g_ini);
    if (!lstrcmpiA(buf, "classic")) {
        cfg.cols = 23;                  /* what the game shows in its 640 x 480 window */
        cfg.rows = 19;
    } else if (!lstrcmpiA(buf, "full") || sscanf(buf, "%dx%d", &cfg.cols, &cfg.rows) != 2) {
        cfg.cols = cfg.rows = 32;
    }
    cfg.cols = max(8, min(32, cfg.cols));
    cfg.rows = max(8, min(32, cfg.rows));
    /* the game shows (w - 159) / 20 columns in a field w - 178 wide, (h - 27) / 20 rows in h - 46 */
    g_vw = 178 + 20 * cfg.cols;
    g_vh = 46 + 20 * cfg.rows;
    log_line("display: %s, %s, scale %d, filter %d, fit %d, view %dx%d tiles = client %dx%d",
             cfg.fullscreen ? "fullscreen" : "window", cfg.gpu ? "d3d11" : "gdi", cfg.scale, cfg.filter, cfg.fit,
             cfg.cols, cfg.rows, g_vw, g_vh);
}

/* ---- picture ---- */

static void fit_picture(void)
{
    RECT rc;
    real_GetClientRect(g_main, &rc);
    int aw = rc.right, ah = rc.bottom, w = aw, h = ah;
    int k = min(aw / g_vw, ah / g_vh);
    if (cfg.fit == FIT_INTEGER && k >= 1) {
        w = g_vw * k;
        h = g_vh * k;
    } else if (cfg.fit != FIT_STRETCH) {
        if (aw * g_vh > ah * g_vw) w = MulDiv(ah, g_vw, g_vh);
        else h = MulDiv(aw, g_vh, g_vw);
    }
    SetRect(&g_dst, (aw - w) / 2, (ah - h) / 2, (aw - w) / 2 + w, (ah - h) / 2 + h);
}

static HDC make_dib_dc(int w, int h, HBITMAP *bmp, DWORD **bits)
{
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB } };
    void *p;
    HDC dc = CreateCompatibleDC(NULL);
    *bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &p, NULL, 0);
    SelectObject(dc, *bmp);
    if (bits) *bits = p;
    return dc;
}

static void save_shot(void)
{
    static DWORD every, next;
    if (!every) {
        char v[16];
        every = GetEnvironmentVariableA("RATS_SHOTS", v, sizeof v) ? max(1, atoi(v)) * 1000 : MAXDWORD;
        next = GetTickCount() + every;
    }
    if (every == MAXDWORD || GetTickCount() < next) return;
    next += every;
    char path[MAX_PATH];
    game_path(path, "shots");
    CreateDirectoryA(path, NULL);
    wsprintfA(path + lstrlenA(path), "\\%08lu.bmp", GetTickCount());
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD size = g_vw * g_vh * 4, n;
    BITMAPFILEHEADER fh = { 0x4D42, sizeof fh + sizeof(BITMAPINFOHEADER) + size, 0, 0, sizeof fh + sizeof(BITMAPINFOHEADER) };
    BITMAPINFOHEADER ih = { sizeof ih, g_vw, -g_vh, 1, 32, BI_RGB };
    WriteFile(f, &fh, sizeof fh, &n, NULL);
    WriteFile(f, &ih, sizeof ih, &n, NULL);
    WriteFile(f, g_bits, size, &n, NULL);
    CloseHandle(f);
}

/* GDI fallback when Direct3D 11 is not available */
static void present_gdi(const RECT *rc, int dw, int dh)
{
    HDC dc = real_GetDC(g_main);
    HBRUSH black = GetStockObject(BLACK_BRUSH);
    RECT bars[4] = {
        { 0, 0, rc->right, g_dst.top }, { 0, g_dst.bottom, rc->right, rc->bottom },
        { 0, g_dst.top, g_dst.left, g_dst.bottom }, { g_dst.right, g_dst.top, rc->right, g_dst.bottom },
    };
    for (int i = 0; i < 4; i++) if (!IsRectEmpty(&bars[i])) FillRect(dc, &bars[i], black);

    BOOL exact = dw % g_vw == 0 && dh % g_vh == 0 && dw / g_vw == dh / g_vh;
    if (cfg.filter == FILTER_NEAREST || exact) {
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchBlt(dc, g_dst.left, g_dst.top, dw, dh, g_memdc, 0, 0, g_vw, g_vh, SRCCOPY);
    } else if (cfg.filter == FILTER_SMOOTH || dw < g_vw || dh < g_vh) {
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, NULL);
        StretchBlt(dc, g_dst.left, g_dst.top, dw, dh, g_memdc, 0, 0, g_vw, g_vh, SRCCOPY);
    } else {
        /* sharp: blow the pixels up to the next whole multiple, then average down to the window size */
        int k = max((dw + g_vw - 1) / g_vw, (dh + g_vh - 1) / g_vh);
        if (k != g_mid_k) {
            if (g_middc) {
                DeleteDC(g_middc);
                DeleteObject(g_mid);
            }
            g_middc = make_dib_dc(g_vw * k, g_vh * k, &g_mid, NULL);
            g_mid_k = k;
        }
        StretchBlt(g_middc, 0, 0, g_vw * k, g_vh * k, g_memdc, 0, 0, g_vw, g_vh, SRCCOPY);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, NULL);
        StretchBlt(dc, g_dst.left, g_dst.top, dw, dh, g_middc, 0, 0, g_vw * k, g_vh * k, SRCCOPY);
    }
    real_ReleaseDC(g_main, dc);
}

static void present(void)
{
    if (!g_main || IsIconic(g_main)) return;
    static LARGE_INTEGER freq, spent, since;
    static int frames;
    LARGE_INTEGER t0, t1;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    if (!since.QuadPart) since = t0;
    DPI_AWARENESS_CONTEXT old = dpi_enter();
    GdiFlush();
    RECT rc;
    real_GetClientRect(g_main, &rc);
    fit_picture();
    int dw = g_dst.right - g_dst.left, dh = g_dst.bottom - g_dst.top;
    static const int gpu_filter[] = { [FILTER_NEAREST] = 0, [FILTER_SHARP] = 1, [FILTER_SMOOTH] = 2 };
    if (!cfg.gpu || !gpu_present(g_main, g_bits, g_vw, g_vh, &g_dst, gpu_filter[cfg.filter])) present_gdi(&rc, dw, dh);
    dpi_leave(old);
    g_last_present = GetTickCount();
    save_shot();
    QueryPerformanceCounter(&t1);
    spent.QuadPart += t1.QuadPart - t0.QuadPart;
    frames++;
    if (t1.QuadPart - since.QuadPart >= freq.QuadPart * 5) {
        log_debug("present: %d frames in 5 s, %.2f ms each, picture %dx%d", frames,
                  spent.QuadPart * 1000.0 / freq.QuadPart / max(1, frames), dw, dh);
        frames = 0;
        spent.QuadPart = 0;
        since = t1;
    }
}

void display_poll(void)
{
    if (g_refs > 0 && GetTickCount() - g_last_present >= 15) present();
}

/* ---- the game's window DC ---- */

static void reset_dc(HDC dc)
{
    SelectObject(dc, GetStockObject(BLACK_PEN));
    SelectObject(dc, GetStockObject(WHITE_BRUSH));
    SelectObject(dc, GetStockObject(SYSTEM_FONT));
    SelectPalette(dc, GetStockObject(DEFAULT_PALETTE), FALSE);
    SetMapMode(dc, MM_TEXT);
    SetTextAlign(dc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
    SetTextColor(dc, RGB(0, 0, 0));
    SetBkColor(dc, RGB(255, 255, 255));
    SetBkMode(dc, OPAQUE);
    SetROP2(dc, R2_COPYPEN);
    SetStretchBltMode(dc, BLACKONWHITE);
    SetBrushOrgEx(dc, 0, 0, NULL);
    SelectClipRgn(dc, NULL);
    MoveToEx(dc, 0, 0, NULL);
}

/* Every GetDC of a window gives a fresh DC with default attributes. We have one DC: the first user gets the
   saved default state, a nested user gets defaults on top of a saved copy of the outer user's state. */
static HDC acquire_dc(void)
{
    if (g_refs++ == 0) {
        RestoreDC(g_memdc, -1);
        SaveDC(g_memdc);
    } else {
        SaveDC(g_memdc);
        reset_dc(g_memdc);
    }
    return g_memdc;
}

static void release_dc(void)
{
    if (g_refs <= 0) return;
    if (--g_refs > 0) RestoreDC(g_memdc, -1);
    else present();
}

static HDC WINAPI my_GetDC(HWND h)
{
    return g_main && h == g_main ? acquire_dc() : real_GetDC(h);
}

static int WINAPI my_ReleaseDC(HWND h, HDC dc)
{
    if (g_memdc && dc == g_memdc) {
        release_dc();
        return 1;
    }
    return real_ReleaseDC(h, dc);
}

static HDC WINAPI my_BeginPaint(HWND h, PAINTSTRUCT *ps)
{
    if (!g_main || h != g_main) return real_BeginPaint(h, ps);
    PAINTSTRUCT real;
    DPI_AWARENESS_CONTEXT old = dpi_enter();
    real_BeginPaint(h, &real);      /* validates the window; erasing goes to our picture (WM_ERASEBKGND) */
    real_EndPaint(h, &real);
    dpi_leave(old);
    memset(ps, 0, sizeof *ps);
    ps->hdc = acquire_dc();
    SetRect(&ps->rcPaint, 0, 0, g_vw, g_vh);
    return ps->hdc;
}

static BOOL WINAPI my_EndPaint(HWND h, const PAINTSTRUCT *ps)
{
    if (g_memdc && ps->hdc == g_memdc) {
        release_dc();
        return TRUE;
    }
    return real_EndPaint(h, ps);
}

static BOOL WINAPI my_GetClientRect(HWND h, RECT *r)
{
    if (g_main && h == g_main) {
        SetRect(r, 0, 0, g_vw, g_vh);
        return TRUE;
    }
    return real_GetClientRect(h, r);
}

static BOOL WINAPI my_InvalidateRect(HWND h, const RECT *r, BOOL erase)
{
    /* the game redraws its whole window on WM_PAINT anyway */
    return real_InvalidateRect(h, g_main && h == g_main ? NULL : r, erase);
}

/* The game polls PeekMessage in a loop between frames: wait for input instead of spinning a core. */
static BOOL WINAPI my_PeekMessageA(MSG *m, HWND h, UINT mn, UINT mx, UINT rm)
{
    BOOL r = real_PeekMessageA(m, h, mn, mx, rm);
    if (!r) MsgWaitForMultipleObjects(0, NULL, FALSE, 1, QS_ALLINPUT);
    return r;
}

static INT_PTR WINAPI my_DialogBoxParamA(HINSTANCE inst, LPCSTR tmpl, HWND parent, DLGPROC proc, LPARAM lp)
{
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE_GDISCALED);
    INT_PTR r = real_DialogBoxParamA(inst, tmpl, parent, proc, lp);
    dpi_leave(old);
    return r;
}

/* ---- cursors ---- */

/* The cursors the game loads from its own resources (the hand and the objects it carries) are 32 x 32: show
   them at the picture's scale, rounded to a whole number, with crisp pixels. */
static struct { HCURSOR orig, big; int k; } g_cursors[16];
static int g_ncursors;

static HBITMAP scale_bitmap(HBITMAP src, int k, BOOL mono)
{
    BITMAP bm;
    if (!src || !GetObjectA(src, sizeof bm, &bm)) return NULL;
    HDC screen = GetDC(NULL), a = CreateCompatibleDC(screen), b = CreateCompatibleDC(screen);
    HBITMAP dst = mono ? CreateBitmap(bm.bmWidth * k, bm.bmHeight * k, 1, 1, NULL)
                       : CreateCompatibleBitmap(screen, bm.bmWidth * k, bm.bmHeight * k);
    HGDIOBJ oa = SelectObject(a, src), ob = SelectObject(b, dst);
    SetStretchBltMode(b, COLORONCOLOR);
    StretchBlt(b, 0, 0, bm.bmWidth * k, bm.bmHeight * k, a, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
    SelectObject(a, oa);
    SelectObject(b, ob);
    DeleteDC(a);
    DeleteDC(b);
    ReleaseDC(NULL, screen);
    return dst;
}

static HCURSOR scaled_cursor(HCURSOR h)
{
    int dw = g_dst.right - g_dst.left;
    int k = g_vw ? (dw * 2 + g_vw) / (2 * g_vw) : 1;    /* picture scale, rounded */
    if (!cfg.scale_cursors || k < 2) return h;
    for (int i = 0; i < g_ncursors; i++) {
        if (g_cursors[i].orig != h) continue;
        if (g_cursors[i].k == k) return g_cursors[i].big;
        ICONINFO ii;
        if (!GetIconInfo(h, &ii)) return h;
        ICONINFO big = { FALSE, ii.xHotspot * k + k / 2, ii.yHotspot * k + k / 2,
                         scale_bitmap(ii.hbmMask, k, TRUE), scale_bitmap(ii.hbmColor, k, FALSE) };
        HCURSOR c = CreateIconIndirect(&big);
        DeleteObject(ii.hbmMask);
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
        DeleteObject(big.hbmMask);
        if (big.hbmColor) DeleteObject(big.hbmColor);
        if (!c) return h;
        if (g_cursors[i].big) DestroyCursor(g_cursors[i].big);
        g_cursors[i].big = c;
        g_cursors[i].k = k;
        log_debug("cursor %p scaled %dx, hotspot %lu,%lu, color %d", h, k, big.xHotspot, big.yHotspot, ii.hbmColor != NULL);
        return c;
    }
    return h;
}

static HCURSOR WINAPI my_LoadCursorA(HINSTANCE inst, LPCSTR name)
{
    HCURSOR h = real_LoadCursorA(inst, name);
    if (h && inst && g_ncursors < ARRAYSIZE(g_cursors)) g_cursors[g_ncursors++].orig = h;
    return h;
}

static HCURSOR WINAPI my_SetCursor(HCURSOR h)
{
    return real_SetCursor(h ? scaled_cursor(h) : h);
}

/* ---- the real window ---- */

static void place_window(void)
{
    DPI_AWARENESS_CONTEXT old = dpi_enter();
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoA(MonitorFromWindow(g_main, MONITOR_DEFAULTTOPRIMARY), &mi);
    BOOL visible = IsWindowVisible(g_main);
    g_placing = TRUE;
    if (cfg.fullscreen) {
        RECT m = mi.rcMonitor;
        SetWindowLongA(g_main, GWL_STYLE, WS_POPUP | WS_CLIPCHILDREN | (visible ? WS_VISIBLE : 0));
        SetWindowPos(g_main, HWND_TOP, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_FRAMECHANGED);
    } else {
        DWORD style = WS_OVERLAPPEDWINDOW | (visible ? WS_VISIBLE : 0);
        UINT dpi = GetDpiForWindow(g_main);
        RECT work = mi.rcWork, frame = { 0, 0, 0, 0 };
        AdjustWindowRectExForDpi(&frame, style, TRUE, 0, dpi);
        int fw = frame.right - frame.left, fh = frame.bottom - frame.top;
        /* auto: the biggest whole multiple that fits, unless it wastes much of the screen; then a fraction
           (the sharp filter keeps it crisp) */
        double k = cfg.scale;
        if (k <= 0) {
            double fit = min((double)(work.right - work.left - fw) / g_vw, (double)(work.bottom - work.top - fh) / g_vh);
            k = floor(fit) >= 1 && floor(fit) / fit >= 0.85 ? floor(fit) : max(1.0, fit * 0.95);
        }
        int w = (int)(g_vw * k + 0.5) + fw, h = (int)(g_vh * k + 0.5) + fh;
        SetWindowLongA(g_main, GWL_STYLE, style);
        SetWindowPos(g_main, HWND_NOTOPMOST, work.left + max(0, (work.right - work.left - w) / 2),
                     work.top + max(0, (work.bottom - work.top - h) / 2), w, h, SWP_FRAMECHANGED);
        log_line("window: scale %.2f, %dx%d at %u dpi", k, w, h, dpi);
    }
    g_placing = FALSE;
    dpi_leave(old);
    if (visible) present();
}

static void toggle_fullscreen(void)
{
    cfg.fullscreen = !cfg.fullscreen;
    WritePrivateProfileStringA("Display", "Mode", cfg.fullscreen ? "fullscreen" : "window", g_ini);
    place_window();
    real_InvalidateRect(g_main, NULL, FALSE);
}

static POINT to_virtual(int x, int y)
{
    int dw = g_dst.right - g_dst.left, dh = g_dst.bottom - g_dst.top;
    POINT v = { 0, 0 };
    if (dw > 0 && dh > 0) {
        v.x = MulDiv(x - g_dst.left, g_vw, dw);
        v.y = MulDiv(y - g_dst.top, g_vh, dh);
    }
    v.x = max(0, min(g_vw - 1, v.x));
    v.y = max(0, min(g_vh - 1, v.y));
    return v;
}

static LRESULT CALLBACK main_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND: {
        /* the game's background brush goes on its picture, not on the real window */
        RECT r = { 0, 0, g_vw, g_vh };
        FillRect(g_memdc, &r, (HBRUSH)GetClassLongPtrA(h, GCLP_HBRBACKGROUND));
        return 1;
    }
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED && !g_placing) present();
        break;
    case WM_SYSKEYDOWN:
        if (wp == VK_RETURN && (lp & (1 << 29))) {
            toggle_fullscreen();
            return 0;
        }
        break;
    case WM_SYSCHAR:
        if (wp == VK_RETURN) return 0;  /* no beep for Alt+Enter */
        break;
    case WM_KEYDOWN:
        if (wp == VK_F11) {
            toggle_fullscreen();
            return 0;
        }
        break;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        RECT r = { 0, 0, g_vw / 2, g_vh / 2 };
        AdjustWindowRectExForDpi(&r, GetWindowLongA(h, GWL_STYLE), TRUE, 0, GetDpiForWindow(h));
        mm->ptMinTrackSize.x = r.right - r.left;
        mm->ptMinTrackSize.y = r.bottom - r.top;
        return 0;
    }
    case WM_DPICHANGED: {
        const RECT *r = (const RECT *)lp;
        if (!cfg.fullscreen)
            SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    default:
        if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST && msg != WM_MOUSEWHEEL && msg != WM_MOUSEHWHEEL) {
            POINT v = to_virtual((short)LOWORD(lp), (short)HIWORD(lp));
            if (msg != WM_MOUSEMOVE) log_debug("mouse 0x%x at %d,%d -> %ld,%ld", msg, (short)LOWORD(lp), (short)HIWORD(lp), v.x, v.y);
            lp = MAKELPARAM(v.x, v.y);
        }
        break;
    }
    return CallWindowProcA(g_game_proc, h, msg, wp, lp);
}

static HWND WINAPI my_CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR title, DWORD style, int x, int y, int w, int h,
                                      HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
{
    if (g_main || parent || (style & WS_CHILD)) return real_CreateWindowExA(ex, cls, title, style, x, y, w, h, parent, menu, inst, param);
    DPI_AWARENESS_CONTEXT old = dpi_enter();
    HWND hwnd = real_CreateWindowExA(ex, cls, title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, g_vw, g_vh,
                                     parent, menu, inst, param);
    dpi_leave(old);
    if (!hwnd) return NULL;
    g_main = hwnd;
    g_memdc = make_dib_dc(g_vw, g_vh, &g_dib, &g_bits);
    RECT r = { 0, 0, g_vw, g_vh };
    FillRect(g_memdc, &r, GetStockObject(GRAY_BRUSH));
    SaveDC(g_memdc);                    /* the default state every GetDC starts from */
    g_game_proc = (WNDPROC)SetWindowLongPtrA(hwnd, GWLP_WNDPROC, (LONG_PTR)main_proc);
    place_window();
    log_line("main window %p: game style 0x%lx %dx%d -> virtual client %dx%d", hwnd, style, w, h, g_vw, g_vh);
    return hwnd;
}

/* The rat drawing function (0x4031fe) skips rats farther than 460 x 440 px from the view's corner: the original
   window's play field, written in the code. With a bigger view they live (and show on the map) but stay
   invisible. Draw them anywhere on the 640 x 640 maze bitmap: the game cleans the visible part every frame. */
static void patch_rat_bounds(void)
{
    static const BYTE x_old[] = { 0x05, 0xcc, 0x01, 0x00, 0x00 }, x_new[] = { 0x05, 0x80, 0x02, 0x00, 0x00 };
    static const BYTE y_old[] = { 0x81, 0xc2, 0xb8, 0x01, 0x00, 0x00 }, y_new[] = { 0x81, 0xc2, 0x80, 0x02, 0x00, 0x00 };
    if (cfg.cols * 20 <= 460 && cfg.rows * 20 <= 440) return;
    if (patch_bytes(0x40328f, x_old, x_new, sizeof x_old) && patch_bytes(0x4032af, y_old, y_new, sizeof y_old))
        log_line("rats drawn on the whole maze (view %dx%d tiles)", cfg.cols, cfg.rows);
}

void display_install_hooks(HMODULE exe)
{
    patch_rat_bounds();
    hook_iat(exe, "user32.dll", "CreateWindowExA", my_CreateWindowExA, (void **)&real_CreateWindowExA);
    hook_iat(exe, "user32.dll", "GetDC", my_GetDC, (void **)&real_GetDC);
    hook_iat(exe, "user32.dll", "ReleaseDC", my_ReleaseDC, (void **)&real_ReleaseDC);
    hook_iat(exe, "user32.dll", "BeginPaint", my_BeginPaint, (void **)&real_BeginPaint);
    hook_iat(exe, "user32.dll", "EndPaint", my_EndPaint, (void **)&real_EndPaint);
    hook_iat(exe, "user32.dll", "GetClientRect", my_GetClientRect, (void **)&real_GetClientRect);
    hook_iat(exe, "user32.dll", "InvalidateRect", my_InvalidateRect, (void **)&real_InvalidateRect);
    hook_iat(exe, "user32.dll", "PeekMessageA", my_PeekMessageA, (void **)&real_PeekMessageA);
    hook_iat(exe, "user32.dll", "DialogBoxParamA", my_DialogBoxParamA, (void **)&real_DialogBoxParamA);
    hook_iat(exe, "user32.dll", "LoadCursorA", my_LoadCursorA, (void **)&real_LoadCursorA);
    hook_iat(exe, "user32.dll", "SetCursor", my_SetCursor, (void **)&real_SetCursor);
}
