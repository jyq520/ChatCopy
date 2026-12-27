#define WIN32_LEAN_AND_MEAN
#include "overlay.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <wchar.h>
#include <math.h>

#include "lines.h"

#ifndef CCH_DEBUG_LOG_DEFAULT
#define CCH_DEBUG_LOG_DEFAULT 0
#endif

#define ICON_MAX 40
#define ICON_W 15
#define ICON_H 17
#define CCH_REG_PTR_RVA 0x2bc6ec8ULL
#define CCH_REG_CNT_RVA 0x2bc6ed4ULL

typedef struct VisIcon {
    uint64_t seq;
    uint64_t obj_ptr;
    int x;
    int y;
} VisIcon;

static volatile LONG g_stop = 0;
static volatile LONG g_enabled = 1;
static HANDLE g_thread = NULL;
static HANDLE g_ready = NULL;
static DWORD g_thread_id = 0;
static HWND g_icons[ICON_MAX];
static volatile LONG g_icon_seq[ICON_MAX];
static int g_icon_x[ICON_MAX];
static int g_icon_y[ICON_MAX];
static int g_icon_visible[ICON_MAX];
static wchar_t g_icon_class[80];
static CchLineMeta* g_poll_metas = NULL;

static int poll_and_update_icons(CchLineMeta* metas);

#if CCH_DEBUG_LOG_DEFAULT
static wchar_t g_dbg_path[MAX_PATH * 2];
#endif

static void odbg(const wchar_t* fmt, ...)
{
#if CCH_DEBUG_LOG_DEFAULT
    wchar_t wbuf[1024];
    char ubuf[4096];
    int wn, un;
    HANDLE h;
    va_list ap;
    if (!g_dbg_path[0])
        return;
    va_start(ap, fmt);
    _vsnwprintf(wbuf, sizeof(wbuf) / sizeof(wbuf[0]) - 2, fmt, ap);
    va_end(ap);
    wbuf[sizeof(wbuf) / sizeof(wbuf[0]) - 2] = 0;
    wn = (int)wcslen(wbuf);
    wbuf[wn++] = L'\n';
    wbuf[wn] = 0;
    un = WideCharToMultiByte(CP_UTF8, 0, wbuf, wn, ubuf, sizeof(ubuf), NULL, NULL);
    if (un <= 0)
        return;
    h = CreateFileW(g_dbg_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD w = 0;
        WriteFile(h, ubuf, (DWORD)un, &w, NULL);
        CloseHandle(h);
    }
#else
    (void)fmt;
#endif
}

static int game_is_foreground(void)
{
    HWND fg = GetForegroundWindow();
    HWND game = FindWindowW(L"ArenaNet_Gr_Window_Class", NULL);
    if (!fg || !game)
        return 0;
    if (fg == game)
        return 1;
    return GetAncestor(fg, GA_ROOT) == game;
}

static int get_client_screen_rect(HWND gw, RECT* out)
{
    RECT cr;
    POINT tl = {0, 0}, br;
    if (!gw || !out || !GetClientRect(gw, &cr))
        return 0;
    br.x = cr.right;
    br.y = cr.bottom;
    if (!ClientToScreen(gw, &tl) || !ClientToScreen(gw, &br))
        return 0;
    out->left = tl.x;
    out->top = tl.y;
    out->right = br.x;
    out->bottom = br.y;
    return 1;
}

static int read_mem(uint64_t addr, void* out, size_t size)
{
    SIZE_T got = 0;
    if (addr < 0x10000ULL || !out || size == 0)
        return 0;
    return ReadProcessMemory(GetCurrentProcess(), (const void*)(uintptr_t)addr, out, size, &got) &&
           got == size;
}

static float read_f32(const unsigned char* p)
{
    float f;
    memcpy(&f, p, sizeof(f));
    return f;
}

/* --------------------------- clipboard / paste --------------------------- */

static int set_clipboard_payload(const wchar_t* text, HWND owner)
{
    size_t n = text ? wcslen(text) : 0;
    wchar_t* buf = (wchar_t*)malloc((n + 2) * sizeof(wchar_t));
    size_t out = 0;
    int opened = 0;
    if (!buf)
        return 0;
    for (size_t i = 0; i < n; ++i) {
        wchar_t c = text[i];
        if (c == L'\r' || c == L'\n' || c == L'\t')
            c = L' ';
        if (c == L' ' && out > 0 && buf[out - 1] == L' ')
            continue;
        buf[out++] = c;
    }
    while (out > 0 && buf[out - 1] == L' ')
        --out;
    buf[out] = 0;
    if (out == 0) {
        free(buf);
        return 0;
    }
    for (int t = 0; t < 30; ++t) {
        if (OpenClipboard(owner)) { opened = 1; break; }
        Sleep(10);
    }
    if (opened) {
        EmptyClipboard();
        HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (out + 1) * sizeof(wchar_t));
        if (h) {
            void* p = GlobalLock(h);
            if (p) {
                memcpy(p, buf, (out + 1) * sizeof(wchar_t));
                GlobalUnlock(h);
                if (!SetClipboardData(CF_UNICODETEXT, h))
                    GlobalFree(h);
            } else {
                GlobalFree(h);
            }
        }
        CloseClipboard();
    }
    free(buf);
    return opened;
}

static int capture_region_bgra(int x0, int y0, int w, int h, unsigned char* out)
{
    HDC hdc = GetDC(0), mdc;
    HBITMAP bmp;
    BITMAPINFO bi;
    int ok = 0;
    if (!hdc)
        return 0;
    mdc = CreateCompatibleDC(hdc);
    bmp = CreateCompatibleBitmap(hdc, w, h);
    if (!mdc || !bmp) {
        if (bmp) DeleteObject(bmp);
        if (mdc) DeleteDC(mdc);
        ReleaseDC(0, hdc);
        return 0;
    }
    SelectObject(mdc, bmp);
    BitBlt(mdc, 0, 0, w, h, hdc, x0, y0, SRCCOPY);
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    ok = GetDIBits(mdc, bmp, 0, h, out, &bi, DIB_RGB_COLORS) != 0;
    DeleteObject(bmp);
    DeleteDC(mdc);
    ReleaseDC(0, hdc);
    return ok;
}

static int chat_input_bar_open(void)
{
    /*
     * Only inspect the chat text-entry field itself.
     *
     * When the field is focused, the game paints a medium-gray focus
     * background across the text area (median max-channel ~55..120 even with
     * text on top). When chat is not active ("按回车开始聊天" hint or closed),
     * that area is dark (~20..35). The old heuristic scanned a taller band that
     * included colored chat lines above, so on first login it could report
     * "open", skip Enter, and Ctrl+V would do nothing.
     */
    enum { FX0 = 150, FX1 = 520, FH = 20 };
    int sh = GetSystemMetrics(1);
    int y0 = sh - 60;
    int w = FX1 - FX0;
    int hist[256] = {0};
    int total = w * FH, half, acc = 0, median = 0;
    unsigned char* buf;
    if (y0 < 0)
        return -1;
    buf = (unsigned char*)malloc((size_t)w * FH * 4);
    if (!buf)
        return -1;
    if (!capture_region_bgra(FX0, y0, w, FH, buf)) {
        free(buf);
        return -1;
    }
    for (int i = 0; i < w * FH; ++i) {
        const unsigned char* p = buf + (size_t)i * 4;
        int mx = p[2] > p[1] ? p[2] : p[1];
        if (p[0] > mx) mx = p[0];
        hist[mx & 255]++;
    }
    free(buf);
    half = total / 2;
    for (int v = 0; v < 256; ++v) {
        acc += hist[v];
        if (acc >= half) { median = v; break; }
    }
    return median >= 40 ? 1 : 0;
}

static int send_vk(WORD vk, int up)
{
    INPUT inp;
    memset(&inp, 0, sizeof(inp));
    inp.type = INPUT_KEYBOARD;
    inp.ki.wVk = 0;
    inp.ki.wScan = (WORD)MapVirtualKeyW(vk, 0);
    inp.ki.dwFlags = KEYEVENTF_SCANCODE | (up ? KEYEVENTF_KEYUP : 0);
    return (int)SendInput(1, &inp, sizeof(inp));
}

static void tap_vk(WORD vk)
{
    send_vk(vk, 0);
    Sleep(80);
    send_vk(vk, 1);
    Sleep(40);
}

static void paste_ctrl_v(void)
{
    send_vk(VK_CONTROL, 0);
    Sleep(55);
    send_vk('V', 0);
    Sleep(80);
    send_vk('V', 1);
    Sleep(35);
    send_vk(VK_CONTROL, 1);
    Sleep(40);
}

static void paste_into_current_chat(void)
{
    HWND gw = FindWindowW(L"ArenaNet_Gr_Window_Class", NULL);
    int open;
    if (!gw)
        return;
    if (GetForegroundWindow() != gw) {
        SetForegroundWindow(gw);
        Sleep(90);
    }
    if (GetForegroundWindow() != gw) {
        odbg(L"paste aborted: game not foreground");
        return;
    }
    open = chat_input_bar_open();
    odbg(L"input bar detection=%d", open);
    if (open == 1) {
        paste_ctrl_v();
    } else if (open == 0) {
        tap_vk(VK_RETURN);
        Sleep(300);
        paste_ctrl_v();
    } else {
        /* Never risk Enter when detection failed: it could send an existing draft. */
        paste_ctrl_v();
    }
    Sleep(120);
}

/* ------------------------------- icons ------------------------------- */

static void hide_all_icons(void)
{
    for (int i = 0; i < ICON_MAX; ++i) {
        if (g_icons[i] && g_icon_visible[i]) {
            ShowWindow(g_icons[i], SW_HIDE);
            g_icon_visible[i] = 0;
        }
        InterlockedExchange(&g_icon_seq[i], 0);
    }
}

static void on_icon_click(int idx)
{
    LONG seq;
    CchLine* ln;
    const wchar_t* payload;
    if (idx < 0 || idx >= ICON_MAX)
        return;
    /* Chat rows can scroll between the 25ms polls. Refresh the row/icon
       mapping before reading the slot so a click never copies the row that
       previously occupied this icon position. */
    if (g_poll_metas)
        poll_and_update_icons(g_poll_metas);
    seq = InterlockedCompareExchange(&g_icon_seq[idx], 0, 0);
    if (seq <= 0)
        return;
    ln = (CchLine*)malloc(sizeof(CchLine));
    if (!ln)
        return;
    if (cch_lines_get((uint64_t)seq, ln)) {
        payload = (ln->content_len > 0 && ln->content[0]) ? ln->content : ln->text;
        if (set_clipboard_payload(payload, g_icons[idx])) {
            odbg(L"click seq=%ld payload=%ls", seq, payload);
            Sleep(40);
            paste_into_current_chat();
        }
    }
    free(ln);
}

static LRESULT CALLBACK icon_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    int idx = (int)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_HAND));
        return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        HBRUSH b = CreateSolidBrush(RGB(28, 28, 34));
        RECT rc = {0, 0, ICON_W, ICON_H};
        HPEN pen;
        HGDIOBJ oldp, oldb;
        FillRect(dc, &rc, b);
        DeleteObject(b);
        pen = CreatePen(PS_SOLID, 1, RGB(255, 214, 80));
        oldp = SelectObject(dc, pen);
        oldb = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, 1, 2, 8, 11);
        Rectangle(dc, 5, 5, 13, 16);
        SelectObject(dc, oldp);
        SelectObject(dc, oldb);
        DeleteObject(pen);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        on_icon_click(idx);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static int create_icon_windows(HINSTANCE hi)
{
    WNDCLASSEXW wc;
    _snwprintf(g_icon_class, sizeof(g_icon_class) / sizeof(g_icon_class[0]) - 1,
               L"CchHookPasteIcon_%llx", (unsigned long long)(uintptr_t)hi);
    g_icon_class[sizeof(g_icon_class) / sizeof(g_icon_class[0]) - 1] = 0;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = icon_wndproc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_HAND);
    wc.lpszClassName = g_icon_class;
    RegisterClassExW(&wc);
    for (int i = 0; i < ICON_MAX; ++i) {
        g_icons[i] = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                     g_icon_class, L"", WS_POPUP, -100, -100, ICON_W, ICON_H,
                                     NULL, NULL, hi, NULL);
        if (g_icons[i]) {
            SetWindowLongPtrW(g_icons[i], GWLP_USERDATA, (LPARAM)i);
            InterlockedExchange(&g_icon_seq[i], 0);
            g_icon_visible[i] = 0;
            ShowWindow(g_icons[i], SW_HIDE);
        }
    }
    return 1;
}

static void destroy_icon_windows(HINSTANCE hi)
{
    for (int i = 0; i < ICON_MAX; ++i) {
        if (g_icons[i]) {
            DestroyWindow(g_icons[i]);
            g_icons[i] = NULL;
        }
    }
    if (g_icon_class[0])
        UnregisterClassW(g_icon_class, hi);
}

/* ---------------------- game UI object rect polling ---------------------- */

static int cmp_vis_icon(const void* a, const void* b)
{
    const VisIcon* va = (const VisIcon*)a;
    const VisIcon* vb = (const VisIcon*)b;
    if (va->y != vb->y)
        return (va->y > vb->y) - (va->y < vb->y);
    if (va->x != vb->x)
        return (va->x > vb->x) - (va->x < vb->x);
    return 0;
}

static int poll_and_update_icons(CchLineMeta* metas)
{
    HWND gw = FindWindowW(L"ArenaNet_Gr_Window_Class", NULL);
    RECT client;
    HMODULE main_mod;
    uint8_t* base;
    uint64_t reg_ptr = 0;
    uint32_t reg_count = 0;
    uint32_t nmeta;
    VisIcon vis[ICON_MAX];
    uint64_t seen_objs[ICON_MAX];
    int nvis = 0, nseen = 0;

    if (!gw || !game_is_foreground() || !g_enabled) {
        hide_all_icons();
        return 0;
    }
    if (!get_client_screen_rect(gw, &client)) {
        hide_all_icons();
        return 0;
    }
    main_mod = GetModuleHandleW(L"Gw2-64.exe");
    if (!main_mod) {
        hide_all_icons();
        return 0;
    }
    base = (uint8_t*)main_mod;
    if (!read_mem((uintptr_t)base + CCH_REG_PTR_RVA, &reg_ptr, 8) ||
        !read_mem((uintptr_t)base + CCH_REG_CNT_RVA, &reg_count, 4) ||
        !reg_ptr || reg_count == 0) {
        hide_all_icons();
        return 0;
    }
    nmeta = cch_lines_meta_tail(metas, CCH_META_MAX);

    /* Newest first: if an object slot/pointer was recycled, the newest binding wins. */
    for (int64_t k = (int64_t)nmeta - 1; k >= 0 && nvis < ICON_MAX; --k) {
        const CchLineMeta* m = &metas[k];
        unsigned char ob[0x40];
        uint64_t obj = m->obj_ptr;
        float left, bottom, right, top, c_left, c_bottom, c_right, c_top;
        int seen = 0, x, y;
        if (m->obj_ptr == 0 || m->obj_id == 0xFFFFFFFFu || m->obj_id >= reg_count)
            continue;
        {
            uint64_t live_obj = 0;
            /* Read only this slot: the global object count keeps growing with
               play time (well past the old 8192 cap). */
            if (!read_mem((uintptr_t)reg_ptr + (uint64_t)m->obj_id * 8, &live_obj, 8) ||
                live_obj != obj)
                continue; /* object freed or id rebound */
        }
        for (int s = 0; s < nseen; ++s) {
            if (seen_objs[s] == obj) { seen = 1; break; }
        }
        if (seen)
            continue;
        if (!read_mem(obj, ob, sizeof(ob)))
            continue;
        left = read_f32(ob + 0x30);
        bottom = read_f32(ob + 0x34);
        right = read_f32(ob + 0x38);
        top = read_f32(ob + 0x3c);
        c_left = read_f32(ob + 0x20);
        c_bottom = read_f32(ob + 0x24);
        c_right = read_f32(ob + 0x28);
        c_top = read_f32(ob + 0x2c);
        /* Unlaid-out rows are all zero; ignore non-finite or nonsensical rects. */
        if (!(left == left && right == right && top == top && bottom == bottom &&
              c_left == c_left && c_right == c_right && c_top == c_top && c_bottom == c_bottom))
            continue;
        {
            float cw = c_right - c_left;
            float ch = c_top - c_bottom;
            float rw = right - left;
            float rh = top - bottom;
            int nlines;
            /*
             * UI objects are pooled/recycled. A stale binding can later point
             * at a nameplate or other text label; only accept objects whose
             * layout still has the exact chat-row shape:
             *  - a wide chat viewport anchored near the left edge,
             *  - full-width row rect (left/right match the content viewport),
             *  - height is a multiple of the game's 18px chat line height.
             */
            if (!(c_left > -4.0f && c_left < 60.0f && cw >= 250.0f && cw < 1600.0f &&
                  ch >= 100.0f && ch < 1200.0f))
                continue;
            if (!(rw >= 250.0f && rh >= 16.0f && rh <= ch + 2.0f))
                continue;
            if (fabsf(left - c_left) > 3.0f || fabsf(right - c_right) > 3.0f)
                continue;
            if (bottom < c_bottom - 3.0f || top > c_top + 3.0f)
                continue;
            nlines = (int)lroundf(rh / 18.0f);
            if (nlines < 1 || nlines > 40 || fabsf(rh - (float)nlines * 18.0f) > 2.5f)
                continue;
            /* The icon anchors the first line: only show when the row top is
               inside the visible content viewport. */
            if (top > c_top + 1.0f)
                continue;
            if (top < c_bottom + 17.0f)
                continue; /* first line entirely below the viewport (e.g. input area) */
        }
        x = (int)lroundf((float)client.left + left) - 18;
        /* v0.3.3: align the icon's lower outline with the timestamp bracket bottom. */
        y = (int)lroundf((float)client.bottom - top) - 2;
        if (x < client.left - 2 || x > client.left + 20 ||
            y < client.top - 4 || y + ICON_H > client.bottom + 4)
            continue;
        /* The game decodes each visible line into more than one UI object (e.g.
           chat log + mirror/shadow copy) that share the same rectangle. Keep
           only the newest binding at a given visual row. */
        {
            int same_row = 0;
            for (int v = 0; v < nvis; ++v) {
                int dx = vis[v].x - x;
                int dy = vis[v].y - y;
                if (dx < 0) dx = -dx;
                if (dy < 0) dy = -dy;
                if (dx <= 4 && dy <= 12) { same_row = 1; break; }
            }
            if (same_row)
                continue;
        }
        seen_objs[nseen++] = obj;
        vis[nvis].seq = m->seq;
        vis[nvis].obj_ptr = obj;
        vis[nvis].x = x;
        vis[nvis].y = y;
        /* Keep currently visible rows copyable even if the global line ring
           wraps during a long, busy session. */
        cch_lines_pin(m->seq);
        ++nvis;
    }

    qsort(vis, (size_t)nvis, sizeof(VisIcon), cmp_vis_icon);

    for (int s = 0; s < ICON_MAX; ++s) {
        if (!g_icons[s])
            continue;
        if (s < nvis) {
            int seq_changed = (g_icon_seq[s] != (LONG)vis[s].seq);
            int pos_changed = (!g_icon_visible[s] || g_icon_x[s] != vis[s].x || g_icon_y[s] != vis[s].y);
            if (seq_changed) {
                InterlockedExchange(&g_icon_seq[s], (LONG)vis[s].seq);
                odbg(L"icon slot=%d seq=%llu obj=%llx x=%d y=%d",
                     s, (unsigned long long)vis[s].seq,
                     (unsigned long long)vis[s].obj_ptr, vis[s].x, vis[s].y);
            }
            if (pos_changed || seq_changed) {
                g_icon_x[s] = vis[s].x;
                g_icon_y[s] = vis[s].y;
                SetWindowPos(g_icons[s], HWND_TOPMOST, vis[s].x, vis[s].y, ICON_W, ICON_H,
                             SWP_NOACTIVATE | SWP_SHOWWINDOW | (pos_changed ? 0 : SWP_NOMOVE));
                g_icon_visible[s] = 1;
            }
            if (seq_changed)
                InvalidateRect(g_icons[s], NULL, TRUE);
        } else {
            InterlockedExchange(&g_icon_seq[s], 0);
            if (g_icon_visible[s]) {
                ShowWindow(g_icons[s], SW_HIDE);
                g_icon_visible[s] = 0;
            }
        }
    }
    return nvis;
}

static DWORD WINAPI overlay_thread_proc(LPVOID unused)
{
    HINSTANCE hi = NULL;
    CchLineMeta* metas = NULL;
    DWORD last_poll = 0;
    (void)unused;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)(uintptr_t)&overlay_thread_proc, &hi);
    metas = (CchLineMeta*)malloc(sizeof(CchLineMeta) * CCH_META_MAX);
    g_poll_metas = metas;
#if CCH_DEBUG_LOG_DEFAULT
    {
        wchar_t tmp[MAX_PATH];
        DWORD tn = GetTempPathW((DWORD)(sizeof(tmp) / sizeof(tmp[0])), tmp);
        if (tn > 0 && tn < sizeof(tmp) / sizeof(tmp[0])) {
            _snwprintf(g_dbg_path, sizeof(g_dbg_path) / sizeof(g_dbg_path[0]) - 1,
                       L"%lsChatCopy_rect.log", tmp);
            g_dbg_path[sizeof(g_dbg_path) / sizeof(g_dbg_path[0]) - 1] = 0;
        }
    }
#endif
    create_icon_windows(hi);
    if (g_ready)
        SetEvent(g_ready);

    while (!g_stop) {
        MSG msg;
        DWORD now = GetTickCount();
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT)
                goto done;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if ((DWORD)(now - last_poll) >= 25) {
            last_poll = now;
            if (metas)
                poll_and_update_icons(metas);
        }
        MsgWaitForMultipleObjects(0, NULL, FALSE, 8, QS_ALLINPUT);
    }
done:
    hide_all_icons();
    destroy_icon_windows(hi);
    g_poll_metas = NULL;
    if (metas) free(metas);
    return 0;
}

int cch_overlay_start(void)
{
    if (g_thread)
        return 1;
    g_stop = 0;
    g_ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_thread = CreateThread(NULL, 0, overlay_thread_proc, NULL, 0, &g_thread_id);
    if (!g_thread)
        return 0;
    WaitForSingleObject(g_ready, 5000);
    CloseHandle(g_ready);
    g_ready = NULL;
    return g_thread != NULL;
}

void cch_overlay_stop(void)
{
    HANDLE th = g_thread;
    if (!th)
        return;
    g_stop = 1;
    if (g_thread_id)
        PostThreadMessageW(g_thread_id, WM_QUIT, 0, 0);
    WaitForSingleObject(th, 3000);
    CloseHandle(th);
    g_thread = NULL;
    g_thread_id = 0;
}

void cch_overlay_toggle(void)
{
    LONG v = g_enabled;
    InterlockedExchange(&g_enabled, v ? 0 : 1);
}

int cch_overlay_copy_latest(int fill)
{
    CchLine* ln = (CchLine*)malloc(sizeof(CchLine));
    uint64_t seq;
    const wchar_t* payload;
    int ok = 0;
    if (!ln)
        return 0;
    seq = cch_lines_newest_seq();
    if (seq && cch_lines_get(seq, ln)) {
        payload = (ln->content_len > 0 && ln->content[0]) ? ln->content : ln->text;
        ok = set_clipboard_payload(payload, NULL);
        if (ok && fill) {
            Sleep(40);
            paste_into_current_chat();
        }
    }
    free(ln);
    return ok;
}
