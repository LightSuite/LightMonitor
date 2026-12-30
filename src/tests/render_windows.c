/* Tests executable only (build\test_render.exe):
 *  --render <out_dir> [main|tray]
 *      Windowless PNG renders of the real paint seams with fake state at
 *      light/dark x 96/144 DPI, one child process per variant. No window is
 *      created, load_api/enumeration/refresh are never called.
 *  --flows <out_dir> [flow] [light-96|dark-96|light-144|dark-144|all]
 *      Windowless flow harness: drives the real handlers (wnd_proc, track_proc,
 *      tray_flyout_dispatch, refresh_all, apply_slider, ...) in DEV mode with a
 *      fake control/window/registry layer and the real DEV fake dxva2 backend.
 *      No window, no OS input, no user registry, no DDC/CI, no Magnification.
 *      PASS/FAIL per assertion + one PNG per step; non-drivable native chrome
 *      and real hardware are reported NOT COVERED, never faked as PASS.
 * Each child process (self re-exec) resets theme brushes, GDI fonts and
 * globals so variants/flows never leak state into each other. Output goes
 * only to the given dir. */
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

/* Real theme/accent reader kept for load_theme_mode (read-only) while every
   registry call inside lightmonitor.c goes to the in-memory fake below. */
typedef LONG (WINAPI *PFN_RealRegGetValueA)(HKEY, LPCSTR, LPCSTR, DWORD, LPDWORD, LPVOID, LPDWORD);
static PFN_RealRegGetValueA p_real_RegGetValueA;
static LONG WINAPI fx_reg_get_value(HKEY, LPCSTR, LPCSTR, DWORD, LPDWORD, LPVOID, LPDWORD);
static LONG WINAPI fx_reg_create_key(HKEY, LPCSTR, DWORD, LPSTR, DWORD, REGSAM,
                                     LPSECURITY_ATTRIBUTES, PHKEY, LPDWORD);
static LONG WINAPI fx_reg_set_value(HKEY, LPCSTR, DWORD, DWORD, const BYTE *, DWORD);
static LONG WINAPI fx_reg_open_key(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
static LONG WINAPI fx_reg_query_value(HKEY, LPCSTR, LPDWORD, LPDWORD, BYTE *, LPDWORD);
static LONG WINAPI fx_reg_close_key(HKEY);
static LONG WINAPI fx_reg_delete_value(HKEY, LPCSTR);

/* SDK-level interception: lightmonitor.c's real functions stay verbatim and
   call the harness fake window/control/registry layer instead of Win32. */
#define RegGetValueA    fx_reg_get_value
#define RegCreateKeyExA fx_reg_create_key
#define RegSetValueExA  fx_reg_set_value
#define RegOpenKeyExA   fx_reg_open_key
#define RegQueryValueExA fx_reg_query_value
#define RegCloseKey     fx_reg_close_key
#define RegDeleteValueA fx_reg_delete_value
#define SendMessageA    fx_send_message
#define GetDlgItem      fx_get_dlg_item
#define SetWindowTextA  fx_set_window_text
#define GetWindowTextA  fx_get_window_text
#define IsWindowEnabled fx_is_window_enabled
#define EnableWindow    fx_enable_window
#define InvalidateRect  fx_invalidate_rect
#define SetTimer        fx_set_timer
#define KillTimer       fx_kill_timer
#define GetPropA        fx_get_prop
#define SetPropA        fx_set_prop
#define RemovePropA     fx_remove_prop
#define GetParent       fx_get_parent
#define GetClientRect   fx_get_client_rect
#define PostMessageA    fx_post_message
#define ScreenToClient  fx_screen_to_client
#define SetCapture      fx_set_capture
#define ReleaseCapture  fx_release_capture
#define GetCapture      fx_get_capture
#define GetForegroundWindow fx_get_foreground_window
#define DestroyWindow   fx_destroy_window
#define SetCursor       fx_set_cursor
#define LoadCursorA     fx_load_cursor
#define Sleep           fx_sleep

static HWND fx_get_dlg_item(HWND, int);
static LRESULT fx_send_message(HWND, UINT, WPARAM, LPARAM);
static BOOL fx_set_window_text(HWND, LPCSTR);
static int fx_get_window_text(HWND, LPSTR, int);
static BOOL fx_is_window_enabled(HWND);
static BOOL fx_enable_window(HWND, BOOL);
static BOOL fx_invalidate_rect(HWND, const RECT *, BOOL);
static UINT_PTR fx_set_timer(HWND, UINT_PTR, UINT, TIMERPROC);
static BOOL fx_kill_timer(HWND, UINT_PTR);
static HANDLE fx_get_prop(HWND, LPCSTR);
static BOOL fx_set_prop(HWND, LPCSTR, HANDLE);
static HANDLE fx_remove_prop(HWND, LPCSTR);
static HWND fx_get_parent(HWND);
static BOOL fx_get_client_rect(HWND, RECT *);
static BOOL fx_post_message(HWND, UINT, WPARAM, LPARAM);
static BOOL fx_screen_to_client(HWND, POINT *);
static HWND fx_set_capture(HWND);
static BOOL fx_release_capture(void);
static HWND fx_get_capture(void);
static HWND fx_get_foreground_window(void);
static BOOL fx_destroy_window(HWND);
static void *fx_set_cursor(void *);
static void *fx_load_cursor(HINSTANCE, LPCSTR);
static void fx_sleep(DWORD);

#define WinMain lightmonitor_render_unused_winmain
#include "../lightmonitor.c"
#undef WinMain

#undef RegGetValueA
#undef RegCreateKeyExA
#undef RegSetValueExA
#undef RegOpenKeyExA
#undef RegQueryValueExA
#undef RegCloseKey
#undef RegDeleteValueA
#undef SendMessageA
#undef GetDlgItem
#undef SetWindowTextA
#undef GetWindowTextA
#undef IsWindowEnabled
#undef EnableWindow
#undef InvalidateRect
#undef SetTimer
#undef KillTimer
#undef GetPropA
#undef SetPropA
#undef RemovePropA
#undef GetParent
#undef GetClientRect
#undef PostMessageA
#undef ScreenToClient
#undef SetCapture
#undef ReleaseCapture
#undef GetCapture
#undef GetForegroundWindow
#undef DestroyWindow
#undef SetCursor
#undef LoadCursorA
#undef Sleep

/* ---------------- tests-only windowless fake layer ----------------------- */

#define FX_REG_MAX 64
typedef struct {
    int used;
    char key[128];
    char name[64];
    DWORD type;
    DWORD dword;
    char sz[512];
} FX_REGVAL;
static FX_REGVAL g_fx_reg[FX_REG_MAX];
#define FX_REG_HKEY_BASE 0x5100
#define FX_REG_HKEY_COUNT 8
typedef struct { int used; char key[128]; } FX_REG_HANDLE;
static FX_REG_HANDLE g_fx_reg_keys[FX_REG_HKEY_COUNT];

static void fx_reg_reset(void)
{
    memset(g_fx_reg, 0, sizeof(g_fx_reg));
    memset(g_fx_reg_keys, 0, sizeof(g_fx_reg_keys));
}

static int fx_reg_is_theme_key(const char *subkey)
{
    return subkey && (strstr(subkey, "CurrentVersion\\Themes") != NULL ||
                      strstr(subkey, "CurrentVersion\\Explorer\\Accent") != NULL);
}

static FX_REGVAL *fx_reg_find(const char *key, const char *name)
{
    for (int i = 0; i < FX_REG_MAX; i++)
        if (g_fx_reg[i].used && strcmp(g_fx_reg[i].key, key) == 0 &&
            strcmp(g_fx_reg[i].name, name) == 0)
            return &g_fx_reg[i];
    return NULL;
}

static const char *fx_reg_sz(const char *key, const char *name)
{
    FX_REGVAL *e = fx_reg_find(key, name);
    return (e && e->type == REG_SZ) ? e->sz : NULL;
}

static int fx_reg_sz_is(const char *key, const char *name, const char *want)
{
    const char *s = fx_reg_sz(key, name);
    return s && strcmp(s, want) == 0;
}

static int fx_reg_handle_index(HKEY h)
{
    INT_PTR v = (INT_PTR)h;
    if (v >= FX_REG_HKEY_BASE && v < FX_REG_HKEY_BASE + FX_REG_HKEY_COUNT)
        return (int)(v - FX_REG_HKEY_BASE);
    return -1;
}

static LONG WINAPI fx_reg_get_value(HKEY hkey, LPCSTR subkey, LPCSTR name, DWORD flags,
                                    LPDWORD type, LPVOID data, LPDWORD size)
{
    FX_REGVAL *e;
    DWORD need;
    (void)hkey;
    if (fx_reg_is_theme_key(subkey) && p_real_RegGetValueA)
        return p_real_RegGetValueA(HKEY_CURRENT_USER, subkey, name, flags, type, data, size);
    e = fx_reg_find(subkey ? subkey : "", name ? name : "");
    if (!e)
        return ERROR_FILE_NOT_FOUND;
    need = e->type == REG_DWORD ? (DWORD)sizeof(DWORD) : (DWORD)strlen(e->sz) + 1;
    if (size) {
        if (*size < need) {
            *size = need;
            return ERROR_MORE_DATA;
        }
        *size = need;
    }
    if (data) {
        if (e->type == REG_DWORD)
            memcpy(data, &e->dword, sizeof(DWORD));
        else
            memcpy(data, e->sz, need);
    }
    return ERROR_SUCCESS;
}

static LONG WINAPI fx_reg_create_key(HKEY hkey, LPCSTR subkey, DWORD reserved, LPSTR cls,
                                     DWORD opts, REGSAM sam, LPSECURITY_ATTRIBUTES sa,
                                     PHKEY result, LPDWORD disp)
{
    (void)hkey; (void)reserved; (void)cls; (void)opts; (void)sam; (void)sa; (void)disp;
    if (!result || !subkey)
        return ERROR_INVALID_PARAMETER;
    for (int i = 0; i < FX_REG_HKEY_COUNT; i++) {
        if (!g_fx_reg_keys[i].used) {
            g_fx_reg_keys[i].used = 1;
            lstrcpynA(g_fx_reg_keys[i].key, subkey, sizeof(g_fx_reg_keys[i].key));
            *result = (HKEY)(INT_PTR)(FX_REG_HKEY_BASE + i);
            return ERROR_SUCCESS;
        }
    }
    return ERROR_NOT_ENOUGH_MEMORY;
}

static LONG WINAPI fx_reg_open_key(HKEY hkey, LPCSTR subkey, DWORD opts, REGSAM sam, PHKEY result)
{
    return fx_reg_create_key(hkey, subkey, opts, NULL, 0, sam, NULL, result, NULL);
}

static LONG WINAPI fx_reg_set_value(HKEY hkey, LPCSTR name, DWORD reserved, DWORD type,
                                    const BYTE *data, DWORD cb)
{
    int idx = fx_reg_handle_index(hkey);
    FX_REGVAL *e;
    (void)reserved;
    if (idx < 0 || !g_fx_reg_keys[idx].used || !name)
        return ERROR_INVALID_HANDLE;
    e = fx_reg_find(g_fx_reg_keys[idx].key, name);
    if (!e) {
        for (int i = 0; i < FX_REG_MAX; i++) {
            if (!g_fx_reg[i].used) {
                e = &g_fx_reg[i];
                e->used = 1;
                lstrcpynA(e->key, g_fx_reg_keys[idx].key, sizeof(e->key));
                lstrcpynA(e->name, name, sizeof(e->name));
                break;
            }
        }
    }
    if (!e)
        return ERROR_NOT_ENOUGH_MEMORY;
    e->type = type;
    if (type == REG_DWORD && cb >= sizeof(DWORD) && data) {
        memcpy(&e->dword, data, sizeof(DWORD));
        e->sz[0] = '\0';
    } else if (data && cb > 0) {
        DWORD n = cb < sizeof(e->sz) ? cb : (DWORD)sizeof(e->sz) - 1;
        memcpy(e->sz, data, n);
        e->sz[n] = '\0';
    } else {
        e->sz[0] = '\0';
    }
    return ERROR_SUCCESS;
}

static LONG WINAPI fx_reg_query_value(HKEY hkey, LPCSTR name, LPDWORD reserved, LPDWORD type,
                                      BYTE *data, LPDWORD cb)
{
    int idx = fx_reg_handle_index(hkey);
    FX_REGVAL *e;
    DWORD need;
    (void)reserved;
    if (idx < 0 || !g_fx_reg_keys[idx].used || !name)
        return ERROR_INVALID_HANDLE;
    e = fx_reg_find(g_fx_reg_keys[idx].key, name);
    if (!e)
        return ERROR_FILE_NOT_FOUND;
    need = e->type == REG_DWORD ? (DWORD)sizeof(DWORD) : (DWORD)strlen(e->sz) + 1;
    if (type)
        *type = e->type;
    if (cb) {
        if (*cb < need) {
            *cb = need;
            return ERROR_MORE_DATA;
        }
        *cb = need;
    }
    if (data) {
        if (e->type == REG_DWORD)
            memcpy(data, &e->dword, sizeof(DWORD));
        else
            memcpy(data, e->sz, need);
    }
    return ERROR_SUCCESS;
}

static LONG WINAPI fx_reg_close_key(HKEY hkey)
{
    int idx = fx_reg_handle_index(hkey);
    if (idx >= 0)
        g_fx_reg_keys[idx].used = 0;
    return ERROR_SUCCESS;
}

static LONG WINAPI fx_reg_delete_value(HKEY hkey, LPCSTR name)
{
    int idx = fx_reg_handle_index(hkey);
    FX_REGVAL *e;
    if (idx < 0 || !g_fx_reg_keys[idx].used || !name)
        return ERROR_INVALID_HANDLE;
    e = fx_reg_find(g_fx_reg_keys[idx].key, name);
    if (!e)
        return ERROR_FILE_NOT_FOUND;
    e->used = 0;
    return ERROR_SUCCESS;
}

#define FX_MAX_CTL 48
#define FX_MAX_PROPS 24
enum { FX_CTL_NONE = 0, FX_CTL_MAIN, FX_CTL_TRACK, FX_CTL_COMBO, FX_CTL_BUTTON, FX_CTL_STATIC };

typedef struct {
    HWND h;
    int kind, id, track_idx, enabled, pos, rmin, rmax, line, page, sel, count;
    const char *const *items;
    char text[512];
} FX_CTL;

typedef struct { HWND h; char name[24]; INT_PTR v; } FX_PROP;

static FX_CTL  g_fx_ctls[FX_MAX_CTL];
static FX_PROP g_fx_props[FX_MAX_PROPS];
static HWND    g_fx_main_hwnd;
static HWND    g_fx_tray_hwnd;
static HWND    g_fx_settings_hwnd;
static HWND    g_fx_capture;
static HWND    g_fx_foreground;
static int     g_fx_timers[16];
static int     g_fx_posted, g_fx_destroyed;
static TRAY_FLYOUT g_fake_flyout;  /* painted snapshot (render + flow steps) */
static TRAY_FLYOUT g_flow_flyout;  /* live fake flyout state for tray dispatch */

static void fake_track_rects(int w, int h, int permille, RECT *th, RECT *ch);

static FX_CTL *fx_find(HWND h)
{
    for (int i = 0; i < FX_MAX_CTL; i++)
        if (g_fx_ctls[i].kind != FX_CTL_NONE && g_fx_ctls[i].h == h)
            return &g_fx_ctls[i];
    return NULL;
}

static FX_CTL *fx_add(int kind, int id)
{
    for (int i = 0; i < FX_MAX_CTL; i++) {
        if (g_fx_ctls[i].kind == FX_CTL_NONE) {
            FX_CTL *c = &g_fx_ctls[i];
            memset(c, 0, sizeof(*c));
            c->kind = kind;
            c->id = id;
            c->enabled = 1;
            c->h = (HWND)(INT_PTR)(0x1000 + i);
            return c;
        }
    }
    return NULL;
}

static HWND fx_get_dlg_item(HWND hwnd, int id)
{
    (void)hwnd; /* only the main window's children exist in the harness */
    for (int i = 0; i < FX_MAX_CTL; i++)
        if (g_fx_ctls[i].kind != FX_CTL_NONE && id != 0 && g_fx_ctls[i].id == id)
            return g_fx_ctls[i].h;
    return NULL;
}

static LRESULT fx_send_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    FX_CTL *c = fx_find(hwnd);
    if (!c)
        return 0;
    if (c->kind == FX_CTL_MAIN) {
        if (msg == WM_HSCROLL)
            return wnd_proc(hwnd, msg, wp, lp);
        return 0;
    }
    if (c->kind == FX_CTL_TRACK) {
        switch (msg) {
        case TBM_GETPOS: return c->pos;
        case TBM_SETPOS: if (wp) c->pos = (int)lp; return TRUE;
        case TBM_GETRANGEMIN: return c->rmin;
        case TBM_GETRANGEMAX: return c->rmax;
        case TBM_GETLINESIZE: return c->line;
        case TBM_GETPAGESIZE: return c->page;
        case TBM_GETTHUMBRECT:
        case TBM_GETCHANNELRECT: {
            RECT th, ch;
            int range = c->rmax - c->rmin;
            int permille = range > 0 ? (c->pos - c->rmin) * 1000 / range : 0;
            fake_track_rects(S(372), S(22), permille, &th, &ch);
            if (lp)
                *(RECT *)lp = (msg == TBM_GETTHUMBRECT) ? th : ch;
            return 0;
        }
        }
    } else if (c->kind == FX_CTL_COMBO) {
        switch (msg) {
        case CB_GETCURSEL: return c->sel;
        case CB_SETCURSEL:
            if ((int)wp < -1 || (int)wp >= c->count)
                return CB_ERR;
            c->sel = (int)wp;
            return wp;
        case CB_GETLBTEXT: {
            const char *s = "";
            if (c->items && (int)wp >= 0 && (int)wp < c->count)
                s = c->items[wp];
            if (lp)
                lstrcpynA((char *)lp, s, 64);
            return (LRESULT)lstrlenA(s);
        }
        case CB_GETCOUNT: return c->count;
        }
    }
    return 0;
}

static BOOL fx_set_window_text(HWND hwnd, LPCSTR text)
{
    FX_CTL *c = fx_find(hwnd);
    if (!c)
        return FALSE;
    lstrcpynA(c->text, text ? text : "", sizeof(c->text));
    return TRUE;
}

static int fx_get_window_text(HWND hwnd, LPSTR buf, int n)
{
    FX_CTL *c = fx_find(hwnd);
    if (!buf || n <= 0)
        return 0;
    buf[0] = '\0';
    if (!c)
        return 0;
    lstrcpynA(buf, c->text, n);
    return lstrlenA(buf);
}

static BOOL fx_is_window_enabled(HWND hwnd)
{
    FX_CTL *c = fx_find(hwnd);
    return c ? c->enabled : TRUE;
}

static BOOL fx_enable_window(HWND hwnd, BOOL en)
{
    FX_CTL *c = fx_find(hwnd);
    BOOL prev;
    if (!c)
        return FALSE;
    prev = c->enabled;
    c->enabled = en ? 1 : 0;
    return prev;
}

static BOOL fx_invalidate_rect(HWND hwnd, const RECT *rc, BOOL erase)
{
    (void)hwnd; (void)rc; (void)erase;
    return TRUE;
}

static UINT_PTR fx_set_timer(HWND hwnd, UINT_PTR id, UINT elapse, TIMERPROC proc)
{
    (void)hwnd; (void)elapse; (void)proc;
    if (id < sizeof(g_fx_timers) / sizeof(g_fx_timers[0]))
        g_fx_timers[id] = 1;
    return id;
}

static BOOL fx_kill_timer(HWND hwnd, UINT_PTR id)
{
    (void)hwnd;
    if (id < sizeof(g_fx_timers) / sizeof(g_fx_timers[0]))
        g_fx_timers[id] = 0;
    return TRUE;
}

static int fx_timer_active(int id)
{
    return id >= 0 && id < (int)(sizeof(g_fx_timers) / sizeof(g_fx_timers[0])) &&
           g_fx_timers[id];
}

static HANDLE fx_get_prop(HWND hwnd, LPCSTR name)
{
    for (int i = 0; i < FX_MAX_PROPS; i++)
        if (g_fx_props[i].h && g_fx_props[i].h == hwnd && strcmp(g_fx_props[i].name, name) == 0)
            return (HANDLE)g_fx_props[i].v;
    return NULL;
}

static BOOL fx_set_prop(HWND hwnd, LPCSTR name, HANDLE data)
{
    for (int i = 0; i < FX_MAX_PROPS; i++) {
        if (g_fx_props[i].h == hwnd && strcmp(g_fx_props[i].name, name) == 0) {
            g_fx_props[i].v = (INT_PTR)data;
            return TRUE;
        }
    }
    for (int i = 0; i < FX_MAX_PROPS; i++) {
        if (!g_fx_props[i].h) {
            g_fx_props[i].h = hwnd;
            lstrcpynA(g_fx_props[i].name, name, sizeof(g_fx_props[i].name));
            g_fx_props[i].v = (INT_PTR)data;
            return TRUE;
        }
    }
    return FALSE;
}

static HANDLE fx_remove_prop(HWND hwnd, LPCSTR name)
{
    for (int i = 0; i < FX_MAX_PROPS; i++) {
        if (g_fx_props[i].h && g_fx_props[i].h == hwnd && strcmp(g_fx_props[i].name, name) == 0) {
            HANDLE v = (HANDLE)g_fx_props[i].v;
            g_fx_props[i].h = NULL;
            return v;
        }
    }
    return NULL;
}

static HWND fx_get_parent(HWND hwnd)
{
    (void)hwnd;
    return g_fx_main_hwnd;
}

static BOOL fx_get_client_rect(HWND hwnd, RECT *rc)
{
    if (!rc)
        return FALSE;
    if (hwnd == g_fx_tray_hwnd) {
        rc->left = 0; rc->top = 0;
        rc->right = g_flow_flyout.width;
        rc->bottom = g_flow_flyout.height;
        return TRUE;
    }
    if (hwnd == g_fx_main_hwnd) {
        rc->left = 0; rc->top = 0; rc->right = S(UI_MAIN_W); rc->bottom = S(UI_MAIN_H);
        return TRUE;
    }
    if (hwnd == g_fx_settings_hwnd) {
        rc->left = 0; rc->top = 0; rc->right = S(UI_SETTINGS_W); rc->bottom = S(UI_SETTINGS_H);
        return TRUE;
    }
    rc->left = rc->top = rc->right = rc->bottom = 0;
    return TRUE;
}

static BOOL fx_post_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    g_fx_posted++;
    if (hwnd == g_fx_tray_hwnd && msg == WM_CLOSE)
        tray_flyout_dispatch(&g_flow_flyout, hwnd, msg, wp, lp);
    return TRUE;
}

static BOOL fx_screen_to_client(HWND hwnd, POINT *pt)
{
    (void)hwnd; (void)pt; /* flow steps pass client coordinates */
    return TRUE;
}

static HWND fx_set_capture(HWND hwnd)
{
    HWND prev = g_fx_capture;
    g_fx_capture = hwnd;
    return prev;
}

static BOOL fx_release_capture(void)
{
    g_fx_capture = NULL;
    return TRUE;
}

static HWND fx_get_capture(void)
{
    return g_fx_capture;
}

static HWND fx_get_foreground_window(void)
{
    return g_fx_foreground;
}

static BOOL fx_destroy_window(HWND hwnd)
{
    (void)hwnd;
    g_fx_destroyed++;
    return TRUE;
}

static void *fx_set_cursor(void *c)
{
    (void)c;
    return NULL;
}

static void *fx_load_cursor(HINSTANCE inst, LPCSTR name)
{
    (void)inst; (void)name;
    return NULL;
}

static void fx_sleep(DWORD ms)
{
    (void)ms;
}

static void fx_flow_reset_layer(void)
{
    memset(g_fx_ctls, 0, sizeof(g_fx_ctls));
    memset(g_fx_props, 0, sizeof(g_fx_props));
    memset(g_fx_timers, 0, sizeof(g_fx_timers));
    memset(&g_flow_flyout, 0, sizeof(g_flow_flyout));
    g_fx_main_hwnd = NULL;
    g_fx_tray_hwnd = NULL;
    g_fx_capture = NULL;
    g_fx_foreground = NULL;
    g_fx_posted = 0;
    g_fx_destroyed = 0;
}

#include <stdint.h>

typedef struct {
    char monitor_text[DESC_LEN];
    char preset_text[48];
    char input_text[48];
    int  monitor_enabled, preset_enabled, input_enabled;
    int  hw_val[SLIDER_COUNT];
    int  hw_enabled[SLIDER_COUNT];
    char hw_text[SLIDER_COUNT][16];
    int  sw_val[SW_COUNT];
    int  sw_enabled;
    int  startup_checked;
    char status[192];
} FAKE_MAIN;

static FAKE_MAIN   g_fake_main;
static SETTINGS_UI g_fake_settings;

typedef struct {
    const char *screen;
    const char *name;
} SCREEN_CASE;

static void copy_str(char *dst, size_t dstsz, const char *src)
{
    lstrcpynA(dst, src, (int)dstsz);
}

static void fake_main_defaults(FAKE_MAIN *fm)
{
    memset(fm, 0, sizeof(*fm));
    copy_str(fm->monitor_text, sizeof(fm->monitor_text), "FakeMon 27 4K UHD");
    copy_str(fm->preset_text, sizeof(fm->preset_text), "User 1");
    copy_str(fm->input_text, sizeof(fm->input_text), "HDMI-1");
    fm->monitor_enabled = fm->preset_enabled = fm->input_enabled = 1;
    const int vals[SLIDER_COUNT] = { 80, 60, 55, 50, 48 };
    for (int i = 0; i < SLIDER_COUNT; i++) {
        fm->hw_val[i] = vals[i];
        fm->hw_enabled[i] = 1;
        wsprintfA(fm->hw_text[i], "%d", vals[i]);
    }
    for (int i = 0; i < SW_COUNT; i++)
        fm->sw_val[i] = sw_sliders[i].def;
    fm->sw_enabled = 1;
    fm->startup_checked = 1;
    copy_str(fm->status, sizeof(fm->status), "Ready");
    /* Coherent fake globals (paint seams take their state as parameters;
       these mirror what refresh_all would have produced live). */
    g_mon_ok = 1;
    g_ddc_ok = 1;
    g_mag_ok = 1;
    caps_reset();
    for (int i = 0; i < SW_COUNT; i++)
        g_sw_vals[i] = fm->sw_val[i];
    copy_str(g_monitor_name, sizeof(g_monitor_name), fm->monitor_text);
}

static void fake_main_hw_off(FAKE_MAIN *fm)
{
    for (int i = 0; i < SLIDER_COUNT; i++) {
        fm->hw_val[i] = 0;
        fm->hw_enabled[i] = 0;
        copy_str(fm->hw_text[i], sizeof(fm->hw_text[i]), "--");
    }
}

static int apply_main_case(const char *name)
{
    FAKE_MAIN *fm = &g_fake_main;
    fake_main_defaults(fm);
    if (strcmp(name, "normal") == 0)
        return 1;
    if (strcmp(name, "open-fail") == 0) { /* monitor listed, handle could not be opened */
        fm->preset_text[0] = '\0';
        fm->input_text[0] = '\0';
        fm->preset_enabled = fm->input_enabled = 0;
        fake_main_hw_off(fm);
        g_mon_ok = 0;
        g_ddc_ok = 0;
        copy_str(fm->status, sizeof(fm->status),
                 "Monitor could not be opened - select another monitor");
        return 1;
    }
    if (strcmp(name, "disabled") == 0) { /* monitor present, DDC/CI dead */
        fm->preset_text[0] = '\0';
        fm->input_text[0] = '\0';
        fm->preset_enabled = fm->input_enabled = 0;
        fake_main_hw_off(fm);
        g_ddc_ok = 0;
        copy_str(fm->status, sizeof(fm->status),
                 "No DDC/CI response from this monitor - check DDC/CI in the OSD");
        return 1;
    }
    if (strcmp(name, "long-names") == 0) {
        copy_str(fm->monitor_text, sizeof(fm->monitor_text),
                 "A Very Long Fake Monitor Name That Far Exceeds The Combo Width 2026");
        copy_str(g_monitor_name, sizeof(g_monitor_name), fm->monitor_text);
        copy_str(fm->status, sizeof(fm->status),
                 "Ready - some values did not answer - check DDC/CI in the monitor OSD settings");
        return 1;
    }
    if (strcmp(name, "extreme") == 0) {
        copy_str(fm->preset_text, sizeof(fm->preset_text), "6500 K");
        const int vals[SLIDER_COUNT] = { 100, 0, 100, 0, 100 };
        for (int i = 0; i < SLIDER_COUNT; i++) {
            fm->hw_val[i] = vals[i];
            wsprintfA(fm->hw_text[i], "%d", vals[i]);
            /* RGB gains are inactive outside the User preset (update_gain_state). */
            fm->hw_enabled[i] = i < 2;
        }
        fm->sw_val[SW_TEMP] = 4000;
        fm->sw_val[SW_BRIGHT] = -100;
        fm->sw_val[SW_HUE] = 30;
        fm->sw_val[SW_CONTRAST] = 200;
        fm->sw_val[SW_SAT] = 0;
        for (int i = 0; i < SW_COUNT; i++)
            g_sw_vals[i] = fm->sw_val[i];
        fm->startup_checked = 0;
        copy_str(fm->status, sizeof(fm->status), "Brightness = 100");
        return 1;
    }
    if (strcmp(name, "sw-disabled") == 0) { /* Magnification driver unavailable */
        fm->sw_enabled = 0;
        g_mag_ok = 0;
        copy_str(fm->status, sizeof(fm->status), "Ready - driver color unavailable");
        return 1;
    }
    return 0;
}

static int apply_tray_case(const char *name)
{
    TRAY_FLYOUT *f = &g_fake_flyout;
    int scrolled = 0;
    memset(f, 0, sizeof(*f));
    f->hover = -1;
    f->dragging = 0;
    f->row_id[0] = TRAY_ROW_REFRESH;
    f->row_label[0] = "Refresh";
    f->row_glyph[0] = L"\uE72C";
    f->row_id[1] = TRAY_ROW_OPEN;
    f->row_label[1] = "Open LightMonitor";
    f->row_glyph[1] = L"\uE8A7";
    f->row_count = 2;
    copy_str(g_monitor_name, sizeof(g_monitor_name), "FakeMon 27 4K UHD");
    f->hw_supported[0] = f->hw_supported[1] = 1;
    f->hw_enabled[0] = f->hw_enabled[1] = 1;
    f->hw_val[0] = 80;
    f->hw_val[1] = 60;
    f->reset_on = 1;
    copy_str(f->status, sizeof(f->status), "Ready");

    if (strcmp(name, "normal") == 0) {
    } else if (strcmp(name, "no-response") == 0) {
        f->hw_supported[0] = f->hw_supported[1] = 0;
        f->hw_enabled[0] = f->hw_enabled[1] = 0;
        f->hw_val[0] = f->hw_val[1] = 0;
        f->reset_on = 0;
        f->confirm_reset = 0;
        g_monitor_name[0] = '\0';
        copy_str(f->status, sizeof(f->status), "No response");
    } else if (strcmp(name, "confirm-reset") == 0) {
        f->confirm_reset = 1;
        f->hover = TRAY_HIT_CONFIRM_YES;
    } else if (strcmp(name, "long-name") == 0) {
        copy_str(g_monitor_name, sizeof(g_monitor_name),
                 "A Very Long Fake Monitor Name That Far Exceeds The Flyout Width 2026");
    } else if (strcmp(name, "extreme") == 0) {
        f->hw_val[0] = 100;
        f->hw_val[1] = 0;
        copy_str(f->status, sizeof(f->status), "Brightness = 100%");
    } else if (strcmp(name, "scrolled") == 0) {
        scrolled = 1;
    } else {
        return 0;
    }
    tray_flyout_layout(f);
    if (scrolled) {
        f->height = S(300);
        f->scroll_max = f->content_h - f->height;
        if (f->scroll_max < 0)
            f->scroll_max = 0;
        f->scroll_y = f->scroll_max;
    }
    return 1;
}

static void fake_settings_ready(SETTINGS_UI *s)
{
    memset(s, 0, sizeof(*s));
    s->progress = -1;
    lstrcpynA(s->current_version, LIGHTMONITOR_VERSION_ANSI, sizeof(s->current_version));
    lstrcpynA(s->device_value[0], "2 detected - FakeMon 27 4K UHD", sizeof(s->device_value[0]));
    lstrcpynA(s->device_value[1], "Responding - VCP 0x10 reads 80/100", sizeof(s->device_value[1]));
    lstrcpynA(s->device_value[2], "Available - magnification layer ready", sizeof(s->device_value[2]));
    lstrcpynA(s->device_value[3], "Standard user - no administrator required",
              sizeof(s->device_value[3]));
    for (int i = 0; i < 4; ++i)
        s->device_severity[i] = 2;
    lstrcpynA(s->device_summary, "Ready - device check passed", sizeof(s->device_summary));
    lstrcpynA(s->device_hint, "Hardware controls and software color are available.",
              sizeof(s->device_hint));
    s->device_bad = 0;
}

static int apply_settings_case(const char *name)
{
    SETTINGS_UI *s = &g_fake_settings;
    fake_settings_ready(s);
    if (strcmp(name, "ready") == 0) {
        s->state = SET_UPD_AVAILABLE;
        s->update_available = 1;
        lstrcpynA(s->status, "Update available: v1.5.0", sizeof(s->status));
        lstrcpynA(s->detail, "Setup installer found; SHA-256 is verified before running.",
                  sizeof(s->detail));
        s->release.has_setup = 1;
        lstrcpynA(s->release.latest_version, "1.5.0", sizeof(s->release.latest_version));
        lstrcpynA(s->release.setup_url, "https://example/setup.exe", sizeof(s->release.setup_url));
        lstrcpynA(s->release.setup_sha_url, "https://example/setup.exe.sha256",
                  sizeof(s->release.setup_sha_url));
        return 1;
    }
    if (strcmp(name, "no-monitor") == 0) {
        s->state = SET_UPD_ERROR;
        lstrcpynA(s->status, "Update check failed", sizeof(s->status));
        lstrcpynA(s->detail, "Updates are disabled in the DEV build.", sizeof(s->detail));
        lstrcpynA(s->device_value[0], "None detected", sizeof(s->device_value[0]));
        lstrcpynA(s->device_value[1], "No response - DDC/CI disabled or blocked",
                  sizeof(s->device_value[1]));
        lstrcpynA(s->device_value[2], "Unavailable - software color disabled",
                  sizeof(s->device_value[2]));
        s->device_severity[0] = 0;
        s->device_severity[1] = 0;
        s->device_severity[2] = 1;
        lstrcpynA(s->device_summary, "Needs attention - check device access",
                  sizeof(s->device_summary));
        lstrcpynA(s->device_hint,
                  "Enable DDC/CI in the monitor OSD, check the cable, then Refresh check.",
                  sizeof(s->device_hint));
        s->device_bad = 1;
        return 1;
    }
    if (strcmp(name, "downloading") == 0) {
        s->state = SET_UPD_DOWNLOADING;
        s->progress = 42;
        s->busy = 1;
        s->update_available = 1;
        lstrcpynA(s->status, "Downloading update... 42%", sizeof(s->status));
        lstrcpynA(s->detail, "Downloading and verifying the release package.",
                  sizeof(s->detail));
        return 1;
    }
    if (strcmp(name, "up-to-date") == 0) {
        s->state = SET_UPD_UP_TO_DATE;
        lstrcpynA(s->status, "Up to date - v" LIGHTMONITOR_VERSION_ANSI " is the latest version",
                  sizeof(s->status));
        lstrcpynA(s->detail, "Update checks run only when you click Check for updates.",
                  sizeof(s->detail));
        return 1;
    }
    return 0;
}

static int apply_case(const char *screen, const char *name)
{
    if (strcmp(screen, "main") == 0)
        return apply_main_case(name);
    if (strcmp(screen, "tray") == 0)
        return apply_tray_case(name);
    if (strcmp(screen, "settings") == 0)
        return apply_settings_case(name);
    return 0;
}

static int screen_w(const char *screen)
{
    if (strcmp(screen, "main") == 0)
        return S(UI_MAIN_W);
    if (strcmp(screen, "tray") == 0)
        return g_fake_flyout.width;
    if (strcmp(screen, "settings") == 0)
        return S(UI_SETTINGS_W);
    return 0;
}

static int screen_h(const char *screen)
{
    if (strcmp(screen, "main") == 0)
        return S(UI_MAIN_H);
    if (strcmp(screen, "tray") == 0)
        return g_fake_flyout.height;
    if (strcmp(screen, "settings") == 0)
        return S(UI_SETTINGS_H);
    return 0;
}

/* Static text at the create_controls coordinates. In production the system
 * draws these via WM_CTLCOLORSTATIC colors (text, or text2 for headers/
 * status/disabled); here DrawTextA with TRANSPARENT bk on the card surface
 * reproduces the same glyphs/colors. */
static void draw_static(HDC dc, HFONT font, const char *text, int x, int y, int w, int h,
                        UINT fmt, COLORREF color)
{
    RECT rc = { x, y, x + w, y + h };
    HGDIOBJ old = SelectObject(dc, font ? font : g_font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextA(dc, text, -1, &rc, fmt | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SelectObject(dc, old);
}

/* Fake commctrl trackbar geometry: production reads TBM_GETTHUMBRECT /
 * TBM_GETCHANNELRECT from a live HWND; the harness synthesizes the same
 * channel (thumb-length margins) and thumb center for a 0..1000 fraction. */
static void fake_track_rects(int w, int h, int permille, RECT *th, RECT *ch)
{
    const int thumb = S(20);
    const int cl = thumb / 2, cr = w - thumb / 2;
    const int cx = cl + (cr - cl) * permille / 1000;
    const int cy = h / 2;
    ch->left = cl;
    ch->right = cr;
    ch->top = cy - S(2);
    ch->bottom = cy + S(2);
    th->left = cx - thumb / 2;
    th->right = cx + thumb / 2;
    th->top = cy - thumb / 2;
    th->bottom = cy + thumb / 2;
}

static void paint_main(HDC dc)
{
    FAKE_MAIN *fm = &g_fake_main;
    const int w = S(UI_MAIN_W);
    MAIN_LAYOUT L;
    main_compute_layout(w, &L);
    paint_main_cards(dc, w, S(UI_MAIN_H));

    draw_static(dc, g_font_small, "Monitor (hardware)", L.head_hw.left, L.head_hw.top,
                L.head_hw.right - L.head_hw.left, L.head_hw.bottom - L.head_hw.top,
                DT_LEFT, T.text2);
    draw_static(dc, g_font_small, "Driver (software)", L.head_sw.left, L.head_sw.top,
                L.head_sw.right - L.head_sw.left, L.head_sw.bottom - L.head_sw.top,
                DT_LEFT, T.text2);
    draw_static(dc, g_font, "Monitor", L.lbl_mon.left, L.lbl_mon.top,
                L.lbl_mon.right - L.lbl_mon.left, L.lbl_mon.bottom - L.lbl_mon.top,
                DT_LEFT, T.text);

    for (int i = 0; i < SLIDER_COUNT; i++) {
        const COLORREF c = fm->hw_enabled[i] ? T.text : T.text2;
        RECT th, ch;
        int tw = L.hw_track[i].right - L.hw_track[i].left;
        int thgt = L.hw_track[i].bottom - L.hw_track[i].top;
        draw_static(dc, g_font, sliders[i].label, L.hw_label[i].left, L.hw_label[i].top,
                    L.hw_label[i].right - L.hw_label[i].left,
                    L.hw_label[i].bottom - L.hw_label[i].top, DT_LEFT, c);
        draw_static(dc, g_font, fm->hw_text[i], L.hw_value[i].left, L.hw_value[i].top,
                    L.hw_value[i].right - L.hw_value[i].left,
                    L.hw_value[i].bottom - L.hw_value[i].top, DT_RIGHT, c);
        fake_track_rects(tw, thgt, fm->hw_val[i] * 10, &th, &ch);
        paint_trackbar(dc, L.hw_track[i].left, L.hw_track[i].top, tw, thgt, th, ch,
                       fm->hw_enabled[i], 0, 0, 0);
    }

    draw_static(dc, g_font, "Color preset", L.lbl_preset.left, L.lbl_preset.top,
                L.lbl_preset.right - L.lbl_preset.left, L.lbl_preset.bottom - L.lbl_preset.top,
                DT_LEFT, fm->preset_enabled ? T.text : T.text2);
    draw_static(dc, g_font, "Input", L.lbl_input.left, L.lbl_input.top,
                L.lbl_input.right - L.lbl_input.left, L.lbl_input.bottom - L.lbl_input.top,
                DT_LEFT, fm->input_enabled ? T.text : T.text2);
    paint_combo_box(dc, L.combo_mon.left, L.combo_mon.top,
                    L.combo_mon.right - L.combo_mon.left, L.combo_mon.bottom - L.combo_mon.top,
                    fm->monitor_text, fm->monitor_enabled, 0, 0);
    paint_combo_box(dc, L.combo_preset.left, L.combo_preset.top,
                    L.combo_preset.right - L.combo_preset.left,
                    L.combo_preset.bottom - L.combo_preset.top,
                    fm->preset_text, fm->preset_enabled, 0, 0);
    paint_combo_box(dc, L.combo_input.left, L.combo_input.top,
                    L.combo_input.right - L.combo_input.left,
                    L.combo_input.bottom - L.combo_input.top,
                    fm->input_text, fm->input_enabled, 0, 0);

    for (int i = 0; i < SW_COUNT; i++) {
        const COLORREF c = fm->sw_enabled ? T.text : T.text2;
        char buf[16];
        RECT th, ch;
        int tw = L.sw_track[i].right - L.sw_track[i].left;
        int thgt = L.sw_track[i].bottom - L.sw_track[i].top;
        draw_static(dc, g_font, sw_sliders[i].label, L.sw_label[i].left, L.sw_label[i].top,
                    L.sw_label[i].right - L.sw_label[i].left,
                    L.sw_label[i].bottom - L.sw_label[i].top, DT_LEFT, c);
        if (i == SW_TEMP)
            wsprintfA(buf, "%d K", fm->sw_val[i]);
        else
            wsprintfA(buf, "%d", fm->sw_val[i]);
        draw_static(dc, g_font, buf, L.sw_value[i].left, L.sw_value[i].top,
                    L.sw_value[i].right - L.sw_value[i].left,
                    L.sw_value[i].bottom - L.sw_value[i].top, DT_RIGHT, c);
        const int range = sw_sliders[i].max - sw_sliders[i].min;
        const int permille = range > 0 ? (fm->sw_val[i] - sw_sliders[i].min) * 1000 / range : 0;
        fake_track_rects(tw, thgt, permille, &th, &ch);
        paint_trackbar(dc, L.sw_track[i].left, L.sw_track[i].top, tw, thgt, th, ch,
                       fm->sw_enabled, 0, 0, 0);
    }

    paint_draw_ui_button(dc, L.btn_settings.left, L.btn_settings.top,
                         L.btn_settings.right - L.btn_settings.left,
                         L.btn_settings.bottom - L.btn_settings.top,
                         "Settings", 1, 0, 0, 0);
    paint_draw_ui_button(dc, L.btn_sw_reset.left, L.btn_sw_reset.top,
                         L.btn_sw_reset.right - L.btn_sw_reset.left,
                         L.btn_sw_reset.bottom - L.btn_sw_reset.top,
                         "Reset", fm->sw_enabled, 0, 0, 0);
    paint_draw_startup(dc, L.btn_startup.left, L.btn_startup.top,
                       L.btn_startup.right - L.btn_startup.left,
                       L.btn_startup.bottom - L.btn_startup.top,
                       "Start with Windows", fm->startup_checked, 0, 0);
    paint_draw_ui_button(dc, L.btn_refresh.left, L.btn_refresh.top,
                         L.btn_refresh.right - L.btn_refresh.left,
                         L.btn_refresh.bottom - L.btn_refresh.top,
                         "Refresh", 1, 0, 0, 0);
    draw_static(dc, g_font_small, fm->status, L.status.left, L.status.top,
                L.status.right - L.status.left, L.status.bottom - L.status.top,
                DT_LEFT | DT_END_ELLIPSIS, T.text2);
}

void paint_screen(HDC dc, const char *screen)
{
    if (strcmp(screen, "main") == 0) {
        paint_main(dc);
        return;
    }
    if (strcmp(screen, "tray") == 0) {
        tray_flyout_paint(&g_fake_flyout, dc, g_fake_flyout.width, g_fake_flyout.height);
        return;
    }
    if (strcmp(screen, "settings") == 0) {
        settings_paint(dc, S(UI_SETTINGS_W), S(UI_SETTINGS_H), &g_fake_settings);
        return;
    }
}

/* ---------------- lossless PNG writer (GDI+ PNG encoder) ---------------- */
/* Real DEFLATE compression in a valid PNG; same RGB pixels as the old
 * stored-block writer (alpha forced opaque 255). Input BGRA, top-down. */
#include <gdiplus.h>

static int write_png_bgra(const char *path, int w, int h, const uint8_t *bgra, int stride)
{
    static int gdi_ok = -1;
    uint8_t *argb = NULL;
    GpBitmap *bmp = NULL;
    wchar_t wpath[1024];
    int wi, ok = 0;
    static const CLSID png_clsid = { 0x557cf406, 0x1a04, 0x11d3,
                                     { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };
    if (w <= 0 || h <= 0 || !bgra || stride < w * 4 || !path)
        return 0;
    if (gdi_ok < 0) {
        GdiplusStartupInput in;
        ULONG_PTR tok = 0;
        memset(&in, 0, sizeof(in));
        in.GdiplusVersion = 1;
        gdi_ok = (GdiplusStartup(&tok, &in, NULL) == Ok) ? 1 : 0;
    }
    if (!gdi_ok)
        return 0;
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, (int)(sizeof(wpath) / sizeof(wpath[0]))) <= 0) {
        wi = MultiByteToWideChar(CP_ACP, 0, path, -1, wpath, (int)(sizeof(wpath) / sizeof(wpath[0])));
        if (wi <= 0)
            return 0;
    }
    argb = (uint8_t *)malloc((size_t)w * h * 4);
    if (!argb)
        return 0;
    for (int y = 0; y < h; ++y) {
        const uint8_t *src = bgra + (size_t)y * stride;
        uint8_t *dst = argb + (size_t)y * w * 4;
        for (int x = 0; x < w; ++x) {
            dst[x * 4 + 0] = src[x * 4 + 0];
            dst[x * 4 + 1] = src[x * 4 + 1];
            dst[x * 4 + 2] = src[x * 4 + 2];
            dst[x * 4 + 3] = 255; /* opaque: the old PNG was 24-bit RGB */
        }
    }
    if (GdipCreateBitmapFromScan0(w, h, w * 4, PixelFormat32bppARGB, argb, &bmp) == Ok && bmp) {
        ok = (GdipSaveImageToFile((GpImage *)bmp, wpath, &png_clsid, NULL) == Ok);
        GdipDisposeImage((GpImage *)bmp);
    }
    free(argb);
    return ok;
}

typedef struct {
    HDC      mem;
    HBITMAP  dib;
    HGDIOBJ  old;
    uint8_t *bits;
    int      w, h;
} DIB_DC;

static int dib_create(DIB_DC *d, int w, int h, COLORREF fill)
{
    BITMAPINFO bi;
    HBRUSH bg;
    RECT rc;
    memset(d, 0, sizeof(*d));
    d->w = w;
    d->h = h;
    d->mem = CreateCompatibleDC(NULL);
    if (!d->mem)
        return 0;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    d->dib = CreateDIBSection(d->mem, &bi, DIB_RGB_COLORS, (void **)&d->bits, NULL, 0);
    if (!d->dib || !d->bits) {
        if (d->dib)
            DeleteObject(d->dib);
        DeleteDC(d->mem);
        d->dib = NULL;
        d->mem = NULL;
        return 0;
    }
    d->old = SelectObject(d->mem, d->dib);
    bg = CreateSolidBrush(fill);
    rc.left = rc.top = 0;
    rc.right = w;
    rc.bottom = h;
    FillRect(d->mem, &rc, bg);
    DeleteObject(bg);
    return 1;
}

static void dib_destroy(DIB_DC *d)
{
    if (d->mem) {
        if (d->old)
            SelectObject(d->mem, d->old);
        if (d->dib)
            DeleteObject(d->dib);
        DeleteDC(d->mem);
    }
    memset(d, 0, sizeof(*d));
}

static uint32_t dib_at(const DIB_DC *d, int x, int y)
{
    const uint32_t *row = (const uint32_t *)d->bits + (size_t)y * (size_t)d->w;
    return row[x];
}

/* Loud-fail guard (LightMusic lesson): if the fonts do not rasterize, the
 * shapes still paint but every label would be missing -- fail the render
 * instead of writing silently text-free PNGs. */
static int probe_text_renders(void)
{
    DIB_DC d;
    CANVAS c;
    RECT rc;
    uint32_t bg;
    size_t changed = 0;
    if (!dib_create(&d, S(360), S(48), T.bg))
        return 0;
    if (!canvas_begin(&c, d.mem, S(360), S(48), T.bg)) {
        dib_destroy(&d);
        return 0;
    }
    rc.left = S(4); rc.top = S(4); rc.right = S(344); rc.bottom = S(36);
    canvas_text(&c, "LightMonitor render probe", rc, DT_LEFT, T.text);
    canvas_end(&c, 0, 0);
    bg = dib_at(&d, 0, 0);
    for (int y = 0; y < d.h; ++y)
        for (int x = 0; x < d.w; ++x)
            if (dib_at(&d, x, y) != bg)
                ++changed;
    dib_destroy(&d);
    return changed >= 40;
}

static int near_rgb(uint32_t a, uint32_t b)
{
    for (int shift = 0; shift <= 16; shift += 8) {
        int x = (int)((a >> shift) & 255), y = (int)((b >> shift) & 255);
        if (x > y ? x - y > 48 : y - x > 48)
            return 0;
    }
    return 1;
}

static RECT scaled_rect(int x, int y, int w, int h)
{
    return (RECT){ S(x), S(y), S(x + w), S(y + h) };
}

/* Per-image text guard: every PNG must contain rasterized glyphs in known
 * label rectangles; the global probe above cannot catch a single screen
 * whose text failed to draw. */
static int check_text_regions(const DIB_DC *d, const char *screen)
{
    RECT r[12];
    int n = 0, checks = 0;
    const uint32_t c1 = ((uint32_t)GetRValue(T.text) << 16) |
                        ((uint32_t)GetGValue(T.text) << 8) | GetBValue(T.text);
    const uint32_t c2 = ((uint32_t)GetRValue(T.text2) << 16) |
                        ((uint32_t)GetGValue(T.text2) << 8) | GetBValue(T.text2);
    if (strcmp(screen, "main") == 0) {
        r[n++] = scaled_rect(28, 24, 268, 32);   /* Monitor (hardware) */
        r[n++] = scaled_rect(28, 64, 130, 26);   /* Monitor */
        r[n++] = scaled_rect(183, 64, 179, 26);  /* monitor combo text */
        r[n++] = scaled_rect(28, 98, 200, 20);   /* Brightness */
        r[n++] = scaled_rect(28, 342, 130, 26);  /* Color preset */
        r[n++] = scaled_rect(28, 478, 200, 20);  /* Color temperature */
        r[n++] = scaled_rect(58, 750, 212, 32);  /* startup label */
        r[n++] = scaled_rect(28, 786, 364, 18);  /* status */
        r[n++] = scaled_rect(304, 24, 88, 32);   /* Settings button */
    } else if (strcmp(screen, "settings") == 0) {
        SETTINGS_UI tmp;
        const int left = S(UI_CARD_X + UI_CARD_INSET);
        const int right = d->w - S(UI_CARD_X + UI_CARD_INSET);
        const int pad_y = S(UI_SETTINGS_CARD_PAD_Y);
        const int title_h = S(UI_TITLE_ROW_H);
        int summary_top, detail_top;
        settings_layout(&tmp, d->w, d->h);
        r[n++] = (RECT){ left, tmp.rc_header_card.top + pad_y, right,
                         tmp.rc_header_card.top + pad_y + S(UI_HEADER_TITLE_H) };
        r[n++] = (RECT){ left, tmp.rc_device_card.top + pad_y,
                         tmp.rc_refresh.left - S(UI_TITLE_BUTTON_GAP),
                         tmp.rc_device_card.top + pad_y + title_h };
        summary_top = tmp.rc_device_card.top + pad_y + title_h + S(UI_TITLE_GAP) +
                      S(UI_BODY_LINE_H) + S(UI_LINE_GAP);
        r[n++] = (RECT){ left + S(150), summary_top, right, summary_top + S(UI_ROW_H) };
        r[n++] = (RECT){ left, tmp.rc_general_card.top + pad_y,
                         tmp.rc_general_card.right - S(UI_CARD_INSET),
                         tmp.rc_general_card.top + pad_y + title_h };
        r[n++] = (RECT){ tmp.rc_toggle[0].left, tmp.rc_toggle[0].top,
                         tmp.rc_toggle[0].right, tmp.rc_toggle[0].bottom };
        r[n++] = (RECT){ left, tmp.rc_update_card.top + pad_y,
                         tmp.rc_update.left - S(UI_TITLE_BUTTON_GAP),
                         tmp.rc_update_card.top + pad_y + title_h };
        detail_top = tmp.rc_update_card.top + pad_y + title_h + S(UI_TITLE_GAP) +
                     S(UI_BODY_LINE_H) + S(UI_LINE_GAP);
        r[n++] = (RECT){ left, detail_top, right, detail_top + S(UI_SMALL_LINE_H) };
        r[n++] = tmp.rc_update; /* adaptive update button, title row */
        r[n++] = (RECT){ left, tmp.rc_about_card.top + pad_y,
                         tmp.rc_about_card.right - S(UI_CARD_INSET),
                         tmp.rc_about_card.top + pad_y + title_h };
        r[n++] = tmp.rc_repo; /* product GitHub button */
    } else {
        r[n++] = tray_shift_rect(&g_fake_flyout, scaled_rect(56, 15, 244, 20)); /* header */
        r[n++] = tray_shift_rect(&g_fake_flyout, scaled_rect(14, 33, 286, 15)); /* version */
        for (int i = 0; i < g_fake_flyout.row_count && n < (int)(sizeof(r) / sizeof(r[0])); ++i) {
            RECT rr = tray_shift_rect(&g_fake_flyout, g_fake_flyout.rc_rows[i]);
            rr.left += S(40);
            rr.right -= S(10);
            r[n++] = rr;                          /* Refresh / Open labels */
        }
    }
    for (int i = 0; i < n; ++i) {
        int l = r[i].left < 0 ? 0 : r[i].left;
        int t = r[i].top < 0 ? 0 : r[i].top;
        int rr = r[i].right > d->w ? d->w : r[i].right;
        int b = r[i].bottom > d->h ? d->h : r[i].bottom;
        int hits = 0;
        if (l >= rr || t >= b)
            continue; /* legitimately scrolled out of view */
        for (int y = t; y < b; ++y)
            for (int x = l; x < rr; ++x) {
                uint32_t col = dib_at(d, x, y) & 0xFFFFFFu;
                if (near_rgb(col, c1) || near_rgb(col, c2))
                    ++hits;
            }
        if (hits < 8) {
            printf("RENDER_FAIL text missing in %s region %d hits=%d\n", screen, i, hits);
            return 0;
        }
        ++checks;
    }
    return checks >= 2;
}

/* Pure-logic check shipped in the tests exe: capabilities parsing drives
 * which controls paint enabled/disabled, so pin its contract here. */
static int test_caps_parse(void)
{
    caps_reset();
    caps_parse("(capabilities) vcp(10 12 16 60) mccs_ver(2.2)");
    return g_caps_known && g_slider_supported[0] && g_slider_supported[1] &&
           g_slider_supported[2] && !g_slider_supported[3] && !g_slider_supported[4] &&
           !g_preset_supported && g_input_supported;
}

static int init_fake_state(int dark, int dpi)
{
    g_dpi = dpi;
    load_theme_mode(dark);
    create_app_fonts();
    if (!g_font || !g_font_strong || !g_font_small || !g_font_icon || !g_font_icon_small ||
        !g_font_header || !g_font_small_ui || !g_font_small_strong) {
        printf("RENDER_FAIL fonts\n");
        return 0;
    }
    return 1;
}

static int main_layout_geometry_ok(int w)
{
    MAIN_LAYOUT L;
    const int pad = S(UI_CARD_PAD_Y);
    const int gap = S(UI_CARD_GAP);
    const int btn_inset = S(UI_BUTTON_CARD_INSET);
    const int title_h = S(UI_TITLE_ROW_H);
    const int card_l = S(UI_MAIN_CARD_X), card_r = w - card_l;
    const int content_l = card_l + S(UI_MAIN_CARD_INSET_X);
    const int content_r = card_r - S(UI_MAIN_CARD_INSET_X);
    main_compute_layout(w, &L);
    if (L.card_hw.left != card_l || L.card_hw.right != card_r ||
        L.card_sw.left != card_l || L.card_sw.right != card_r ||
        L.card_footer.left != card_l || L.card_footer.right != card_r)
        return 0;
    if (L.card_hw.top != gap ||
        L.card_sw.top - L.card_hw.bottom != gap ||
        L.card_footer.top - L.card_sw.bottom != gap ||
        L.card_footer.bottom != S(UI_MAIN_H) - gap)
        return 0;
    if (L.card_hw.bottom - L.card_hw.top != S(UI_MAIN_HW_CARD_H) ||
        L.card_sw.bottom - L.card_sw.top != S(UI_MAIN_SW_CARD_H) ||
        L.card_footer.bottom - L.card_footer.top != S(UI_MAIN_FOOTER_CARD_H))
        return 0;
    if (L.head_hw.top - L.card_hw.top != pad ||
        L.btn_settings.top - L.card_hw.top != pad ||
        L.head_sw.top - L.card_sw.top != pad ||
        L.btn_sw_reset.top - L.card_sw.top != pad ||
        L.btn_startup.top - L.card_footer.top != pad ||
        L.card_hw.bottom - L.combo_input.bottom != pad ||
        L.card_sw.bottom - L.sw_track[SW_COUNT - 1].bottom != pad ||
        L.card_footer.bottom - L.status.bottom != pad)
        return 0;
    if (L.head_hw.bottom - L.head_hw.top != title_h ||
        L.head_sw.bottom - L.head_sw.top != title_h ||
        L.btn_settings.bottom - L.btn_settings.top != S(UI_BUTTON_H) ||
        L.btn_sw_reset.bottom - L.btn_sw_reset.top != S(UI_BUTTON_H) ||
        L.btn_settings.right != L.card_hw.right - btn_inset ||
        L.btn_sw_reset.right != L.card_sw.right - btn_inset ||
        L.btn_settings.right != L.btn_sw_reset.right ||
        L.btn_settings.bottom - L.btn_settings.top !=
            L.btn_sw_reset.bottom - L.btn_sw_reset.top)
        return 0;
    if (L.btn_settings.left < content_l ||
        L.btn_settings.right - L.btn_settings.left <
            ui_text_width(g_font, "Settings") + S(2 * UI_BUTTON_PAD_X) ||
        L.btn_sw_reset.right - L.btn_sw_reset.left <
            ui_text_width(g_font, "Reset") + S(2 * UI_BUTTON_PAD_X))
        return 0;
    if (L.lbl_mon.top - L.head_hw.bottom != S(UI_TITLE_GAP) ||
        L.sw_label[0].top - L.head_sw.bottom != S(UI_TITLE_GAP) ||
        L.hw_label[0].top - L.lbl_mon.bottom != S(UI_MAIN_GROUP_GAP) ||
        L.lbl_preset.top - L.hw_track[SLIDER_COUNT - 1].bottom != S(UI_MAIN_GROUP_GAP) ||
        L.lbl_input.top - L.lbl_preset.bottom != S(UI_MAIN_GROUP_GAP) ||
        L.status.top - L.btn_startup.bottom != S(UI_LINE_GAP) ||
        L.btn_refresh.right != content_r || L.status.right != content_r)
        return 0;
    for (int i = 0; i < SLIDER_COUNT; ++i) {
        if (L.hw_track[i].top - L.hw_label[i].bottom != S(UI_MAIN_LABEL_CONTROL_GAP))
            return 0;
        if (i > 0 && L.hw_label[i].top - L.hw_label[i - 1].top !=
                     S(UI_MAIN_SLIDER_ROW_H + UI_MAIN_SLIDER_GAP))
            return 0;
    }
    for (int i = 0; i < SW_COUNT; ++i) {
        if (L.sw_track[i].top - L.sw_label[i].bottom != S(UI_MAIN_LABEL_CONTROL_GAP))
            return 0;
        if (i > 0 && L.sw_label[i].top - L.sw_label[i - 1].top !=
                     S(UI_MAIN_SLIDER_ROW_H + UI_MAIN_SLIDER_GAP))
            return 0;
    }
    return 1;
}

static int settings_update_geometry_ok(int w)
{
    static const struct { int state, available, cancel, installable; } cases[] = {
        { SET_UPD_IDLE, 0, 0, 0 },        /* Check for updates */
        { SET_UPD_CHECKING, 0, 0, 0 },    /* Checking... */
        { SET_UPD_UP_TO_DATE, 0, 0, 0 },
        { SET_UPD_AVAILABLE, 1, 0, 1 },   /* Download & install */
        { SET_UPD_DOWNLOADING, 1, 1, 1 }, /* Canceling... */
        { SET_UPD_DOWNLOADING, 1, 0, 1 }, /* Cancel download */
        { SET_UPD_VERIFYING, 1, 0, 1 },
        { SET_UPD_INSTALLING, 1, 0, 1 },  /* Installing... */
        { SET_UPD_DONE, 1, 0, 1 },        /* Update installed */
        { SET_UPD_ERROR, 0, 0, 0 }       /* Retry check */
    };
    const int expected_right = w - S(UI_BUTTON_RIGHT_INSET);
    const int pad_y = S(UI_SETTINGS_CARD_PAD_Y);
    const int gap = S(UI_CARD_GAP);
    const int content_left = S(UI_CARD_X + UI_CARD_INSET);
    const int content_right = w - S(UI_CARD_X + UI_CARD_INSET);
    const int button_w = settings_button_width();
    const int title_h = S(UI_TITLE_ROW_H);
    const int button_h = S(UI_BUTTON_H);
    const int repo_text_w = ui_text_width(g_font, SETTINGS_REPO_LABEL);
    const int repo_w = repo_text_w + S(24) > S(96) ? repo_text_w + S(24) : S(96);
    RECT first = { 0, 0, 0, 0 };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        SETTINGS_UI s;
        const int progress = cases[i].state == SET_UPD_DOWNLOADING ||
                             cases[i].state == SET_UPD_VERIFYING ||
                             cases[i].state == SET_UPD_INSTALLING;
        const int update_h = S(UI_UPDATE_CARD_PROGRESS_H);
        memset(&s, 0, sizeof(s));
        s.state = cases[i].state;
        s.update_available = cases[i].available;
        s.cancel_requested = cases[i].cancel;
        s.release.has_setup = cases[i].installable;
        settings_layout(&s, w, S(UI_SETTINGS_H));
        /* Same button width/height/right edge; Refresh/Update share one grid. */
        if (expected_right != content_right ||
            s.rc_update.right != expected_right || s.rc_refresh.right != expected_right ||
            s.rc_update.right - s.rc_update.left != button_w ||
            s.rc_refresh.right - s.rc_refresh.left != button_w ||
            s.rc_update.bottom - s.rc_update.top != button_h ||
            s.rc_refresh.bottom - s.rc_refresh.top != button_h ||
            s.rc_repo.right != expected_right ||
            s.rc_repo.right - s.rc_repo.left != repo_w)
            return 0;
        /* Section buttons centered on their title row. */
        if (s.rc_refresh.top != s.rc_device_card.top + pad_y ||
            s.rc_update.top != s.rc_update_card.top + pad_y ||
            s.rc_refresh.top + s.rc_refresh.bottom !=
                2 * (s.rc_device_card.top + pad_y) + title_h ||
            s.rc_update.top + s.rc_update.bottom !=
                2 * (s.rc_update_card.top + pad_y) + title_h)
            return 0;
        /* Card margins 16 all around, 12 gap between cards, card heights from content. */
        if (s.rc_header_card.left != S(UI_CARD_X) || s.rc_header_card.right != w - S(UI_CARD_X) ||
            s.rc_device_card.left != s.rc_header_card.left ||
            s.rc_device_card.right != s.rc_header_card.right ||
            s.rc_general_card.left != s.rc_header_card.left ||
            s.rc_general_card.right != s.rc_header_card.right ||
            s.rc_update_card.left != s.rc_header_card.left ||
            s.rc_update_card.right != s.rc_header_card.right ||
            s.rc_about_card.left != s.rc_header_card.left ||
            s.rc_about_card.right != s.rc_header_card.right ||
            s.rc_header_card.top != S(UI_SETTINGS_PAD) ||
            s.rc_header_card.bottom - s.rc_header_card.top != S(UI_HEADER_CARD_H) ||
            s.rc_device_card.top - s.rc_header_card.bottom != gap ||
            s.rc_general_card.top - s.rc_device_card.bottom != gap ||
            s.rc_update_card.top - s.rc_general_card.bottom != gap ||
            s.rc_about_card.top - s.rc_update_card.bottom != gap ||
            s.rc_device_card.bottom - s.rc_device_card.top != S(UI_DEVICE_CARD_H) ||
            s.rc_general_card.bottom - s.rc_general_card.top != S(UI_GENERAL_CARD_H) ||
            s.rc_update_card.bottom - s.rc_update_card.top != update_h ||
            s.rc_about_card.bottom - s.rc_about_card.top != S(UI_ABOUT_CARD_H))
            return 0;
        /* Shared inner padding 16: all titles/body start at the same content x. */
        if (content_left != s.rc_header_card.left + S(UI_CARD_INSET) ||
            content_right != s.rc_header_card.right - S(UI_CARD_INSET) ||
            content_left != s.rc_device_card.left + S(UI_CARD_INSET) ||
            content_left != s.rc_general_card.left + S(UI_CARD_INSET) ||
            content_left != s.rc_update_card.left + S(UI_CARD_INSET) ||
            content_left != s.rc_about_card.left + S(UI_CARD_INSET))
            return 0;
        /* Toggle rows: 32 high, 40x20 switch right-aligned inside each row. */
        for (int t = 0; t < 3; ++t) {
            if (s.rc_toggle[t].left != content_left ||
                s.rc_toggle[t].right != content_right ||
                s.rc_toggle[t].bottom - s.rc_toggle[t].top != S(UI_SETTING_ROW_H) ||
                s.rc_toggle[t].right - s.rc_toggle[t].left < S(UI_TOGGLE_W))
                return 0;
            if (t > 0 && s.rc_toggle[t].top - s.rc_toggle[t - 1].top != S(UI_SETTING_ROW_H))
                return 0;
        }
        if (s.rc_toggle[2].bottom + pad_y != s.rc_general_card.bottom)
            return 0;
        /* About card: product repo button bottom-right, 32 high, bottom inset equals card padding. */
        if (s.rc_repo.bottom + pad_y != s.rc_about_card.bottom ||
            s.rc_repo.bottom - s.rc_repo.top != button_h)
            return 0;
        /* Readiness rows: same height, same x insets, icon/label/value on one axis. */
        if (s.rc_rows[0].top != s.rc_device_card.top + pad_y + title_h + S(UI_TITLE_GAP) +
                                 S(UI_BODY_LINE_H) + S(UI_LINE_GAP))
            return 0;
        for (int r = 0; r < 4; ++r) {
            if (s.rc_rows[r].left != content_left || s.rc_rows[r].right != content_right ||
                s.rc_rows[r].bottom - s.rc_rows[r].top != S(UI_ROW_H))
                return 0;
            if (r > 0 && s.rc_rows[r].top - s.rc_rows[r - 1].top != S(UI_ROW_H))
                return 0;
        }
        if (s.rc_rows[3].bottom + S(UI_LINE_GAP) + S(UI_SMALL_LINE_H) + pad_y !=
            s.rc_device_card.bottom)
            return 0;
        /* Updates card compacts to content; progress bar shares card content insets. */
        if (progress) {
            if (s.rc_progress.left != content_left || s.rc_progress.right != content_right ||
                s.rc_progress.bottom - s.rc_progress.top != S(UI_PROGRESS_H) ||
                s.rc_update_card.bottom - s.rc_progress.bottom != pad_y)
                return 0;
        } else if (s.rc_progress.left != s.rc_progress.right ||
                   s.rc_progress.top != s.rc_progress.bottom) {
            return 0;
        }
        if (s.rc_about_card.bottom + S(UI_SETTINGS_PAD) != S(UI_SETTINGS_H))
            return 0;
        /* All adaptive labels/states keep the exact same anchored button rect. */
        if (i == 0)
            first = s.rc_update;
        else if (s.rc_update.left != first.left || s.rc_update.top != first.top ||
                 s.rc_update.right != first.right || s.rc_update.bottom != first.bottom)
            return 0;
    }
    /* Shared width fits every label with UI_BUTTON_PAD_X on both sides. */
    {
        static const char *const labels[] = {
            "Check for updates", "Download & install", "Refresh check",
            "Retry check", "Checking...", "Cancel download", "Canceling...",
            "Installing...", "Update installed"
        };
        for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); ++i) {
            if (button_w < ui_text_width(g_font, labels[i]) + S(2 * UI_BUTTON_PAD_X))
                return 0;
        }
    }
    return 1;
}

static int run_one(const char *out_dir, const char *screen, const char *name, int dark, int dpi)
{
    DIB_DC d;
    int w, h, ok;
    char path[1024];
    uint32_t bg, colors[4096];
    size_t color_count = 0, changed = 0;
    const size_t total_sz = (size_t)screen_w(screen) * (size_t)screen_h(screen);

    if (!init_fake_state(dark, dpi)) {
        printf("RENDER_FAIL init\n");
        return 1;
    }
    if (!test_caps_parse()) {
        printf("RENDER_FAIL caps_parse pure test\n");
        return 1;
    }
    if (!probe_text_renders()) {
        printf("RENDER_FAIL text probe: no glyphs drawn (font init)\n");
        return 1;
    }
    if (!apply_case(screen, name)) {
        printf("RENDER_FAIL unknown case %s/%s\n", screen, name);
        return 1;
    }
    w = screen_w(screen);
    h = screen_h(screen);
    if (w <= 0 || h <= 0) {
        printf("RENDER_FAIL bad size %s\n", screen);
        return 1;
    }
    if (strcmp(screen, "main") == 0 && !main_layout_geometry_ok(w)) {
        printf("RENDER_FAIL main window card/button geometry mismatch\n");
        return 1;
    }
    if (strcmp(screen, "settings") == 0 && !settings_update_geometry_ok(w)) {
        printf("RENDER_FAIL settings update button not right-anchored with shared inset\n");
        return 1;
    }
    if (!dib_create(&d, w, h, T.bg)) {
        printf("RENDER_FAIL dib\n");
        return 1;
    }
    paint_screen(d.mem, screen);
    if (!check_text_regions(&d, screen)) {
        dib_destroy(&d);
        return 1;
    }

    bg = dib_at(&d, 0, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint32_t col = dib_at(&d, x, y);
            size_t i;
            if (col != bg)
                ++changed;
            for (i = 0; i < color_count; ++i)
                if (colors[i] == col)
                    break;
            if (i == color_count && color_count < sizeof(colors) / sizeof(colors[0]))
                colors[color_count++] = col;
        }
    }
    if (color_count < 16 || changed * 50 < total_sz) {
        printf("RENDER_FAIL blank/poor image colors=%zu changed=%zu/%zu\n",
               color_count, changed, total_sz);
        dib_destroy(&d);
        return 1;
    }
    wsprintfA(path, "%s\\%s_%s_%s-%d.png", out_dir, screen, name,
              dark ? "dark" : "light", dpi);
    ok = write_png_bgra(path, w, h, d.bits, w * 4);
    dib_destroy(&d);
    printf(ok ? "RENDER_OK %s\n" : "RENDER_FAIL write %s\n", path);
    return ok ? 0 : 1;
}

static int spawn_one(const char *screen, const char *name, int dark, int dpi,
                     const char *out_dir)
{
    char exe[MAX_PATH], cmd[4096];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    if (!GetModuleFileNameA(NULL, exe, sizeof(exe)))
        return 1;
    wsprintfA(cmd, "\"%s\" --render-one \"%s\" %s %s %d %d", exe, out_dir, screen, name,
              dark, dpi);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        printf("RENDER_FAIL spawn %s/%s err=%lu\n", screen, name, GetLastError());
        return 1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0 ? 0 : 1;
}

/* CreateDirectoryA per path segment (out_dir may be build\qa\renders). */
static void make_dirs(const char *path)
{
    char buf[1024];
    size_t len = strlen(path);
    size_t i;
    if (len >= sizeof(buf))
        return;
    memcpy(buf, path, len + 1);
    for (i = 1; buf[i]; ++i) {
        if (buf[i] == '\\' || buf[i] == '/') {
            buf[i] = '\0';
            CreateDirectoryA(buf, NULL);
            buf[i] = '\\';
        }
    }
    CreateDirectoryA(buf, NULL);
}

static const SCREEN_CASE kCases[] = {
    { "main", "normal" },     { "main", "open-fail" },    { "main", "disabled" },
    { "main", "long-names" }, { "main", "extreme" },      { "main", "sw-disabled" },
    { "tray", "normal" },     { "tray", "no-response" },  { "tray", "confirm-reset" },
    { "tray", "long-name" },  { "tray", "extreme" },      { "tray", "scrolled" },
    { "settings", "ready" },  { "settings", "no-monitor" }, { "settings", "downloading" },
    { "settings", "up-to-date" },
};

static int run_all(const char *out_dir, const char *only_screen, int full)
{
    int failures = 0, written = 0;
    /* Default = one light-96 pass (fast gate); "all" = full matrix. */
    const int dpis[2] = { 96, 144 };
    const int darks = full ? 2 : 1;
    const int n_dpi = full ? 2 : 1;
    make_dirs(out_dir);
    for (size_t c = 0; c < sizeof(kCases) / sizeof(kCases[0]); ++c) {
        if (only_screen && strcmp(kCases[c].screen, only_screen) != 0)
            continue;
        for (int dark = 0; dark < darks; ++dark)
            for (int d = 0; d < n_dpi; ++d)
                if (spawn_one(kCases[c].screen, kCases[c].name, dark, dpis[d], out_dir) == 0)
                    ++written;
                else
                    ++failures;
    }
    printf("RENDER_DONE written=%d failures=%d\n", written, failures);
    return failures == 0 ? 0 : 1;
}

/* ---------------- windowless flow harness (tests only) ------------------- */

static const char *g_fx_mon_items[4];
static const char *g_fx_preset_items[4];
static const char *g_fx_input_items[2];
static char g_flow_variant[32];
static char g_flow_log_path[1024];
static int  g_flow_step_count, g_flow_failed_step;
static char g_flow_fail_why[32];

static FX_CTL *fx_id(int id)
{
    return fx_find(fx_get_dlg_item(g_fx_main_hwnd, id));
}

static int fx_text_is(HWND h, const char *want)
{
    FX_CTL *c = fx_find(h);
    return c && strcmp(c->text, want) == 0;
}

static int fx_enabled(HWND h)
{
    FX_CTL *c = fx_find(h);
    return c && c->enabled;
}

static int fx_pos(HWND h)
{
    FX_CTL *c = fx_find(h);
    return c ? c->pos : -1;
}

static int fx_reg_dword_is(const char *key, const char *name, DWORD want)
{
    FX_REGVAL *e = fx_reg_find(key, name);
    return e && e->type == REG_DWORD && e->dword == want;
}

static int check_image_content(const DIB_DC *d)
{
    uint32_t bg = dib_at(d, 0, 0);
    uint32_t colors[4096];
    size_t color_count = 0, changed = 0;
    for (int y = 0; y < d->h; ++y) {
        for (int x = 0; x < d->w; ++x) {
            uint32_t col = dib_at(d, x, y);
            size_t i;
            if (col != bg)
                ++changed;
            for (i = 0; i < color_count; ++i)
                if (colors[i] == col)
                    break;
            if (i == color_count && color_count < sizeof(colors) / sizeof(colors[0]))
                colors[color_count++] = col;
        }
    }
    return color_count >= 16 && changed * 50 >= (size_t)d->w * (size_t)d->h;
}

static void flow_reset_controls(void)
{
    fx_flow_reset_layer();
    FX_CTL *m = fx_add(FX_CTL_MAIN, 0);
    g_fx_main_hwnd = m ? m->h : NULL;
    g_fx_tray_hwnd = (HWND)(INT_PTR)0x1F00;
    g_fx_settings_hwnd = (HWND)(INT_PTR)0x1F10;
    for (int i = 0; i < SLIDER_COUNT; i++) {
        FX_CTL *t = fx_add(FX_CTL_TRACK, sliders[i].id);
        FX_CTL *v = fx_add(FX_CTL_STATIC, 0);
        t->track_idx = i;
        t->rmin = 0; t->rmax = 100; t->line = 2; t->page = 10;
        g_trackbars[i] = t->h;
        g_values[i] = v->h;
        lstrcpynA(v->text, "0", sizeof(v->text));
    }
    for (int i = 0; i < SW_COUNT; i++) {
        FX_CTL *t = fx_add(FX_CTL_TRACK, sw_sliders[i].id);
        FX_CTL *v = fx_add(FX_CTL_STATIC, 0);
        int range = sw_sliders[i].max - sw_sliders[i].min;
        t->track_idx = 5 + i;
        t->rmin = 0; t->rmax = range; t->line = sw_sliders[i].step;
        t->page = range / 10 > 0 ? range / 10 : 1;
        g_sw_trackbars[i] = t->h;
        g_sw_values[i] = v->h;
        lstrcpynA(v->text, "0", sizeof(v->text));
    }
    FX_CTL *st = fx_add(FX_CTL_STATIC, ID_STATUS);
    g_status = st->h;
    lstrcpynA(st->text, "Starting...", sizeof(st->text));
    FX_CTL *mon = fx_add(FX_CTL_COMBO, ID_MONITOR);
    mon->items = g_fx_mon_items;
    mon->sel = -1;
    for (int i = 0; i < (int)(sizeof(presets) / sizeof(presets[0])); i++)
        g_fx_preset_items[i] = presets[i].name;
    FX_CTL *pre = fx_add(FX_CTL_COMBO, ID_PRESET);
    pre->items = g_fx_preset_items;
    pre->count = (int)(sizeof(presets) / sizeof(presets[0]));
    pre->sel = -1;
    for (int i = 0; i < (int)(sizeof(inputs) / sizeof(inputs[0])); i++)
        g_fx_input_items[i] = inputs[i].name;
    FX_CTL *inp = fx_add(FX_CTL_COMBO, ID_INPUT);
    inp->items = g_fx_input_items;
    inp->count = (int)(sizeof(inputs) / sizeof(inputs[0]));
    inp->sel = -1;
    lstrcpynA(fx_add(FX_CTL_BUTTON, ID_SW_RESET)->text, "Reset", 64);
    lstrcpynA(fx_add(FX_CTL_BUTTON, ID_STARTUP)->text, "Start with Windows", 64);
    lstrcpynA(fx_add(FX_CTL_BUTTON, ID_REFRESH)->text, "Refresh", 64);
    lstrcpynA(fx_add(FX_CTL_BUTTON, ID_SETTINGS)->text, "Settings", 64);
}

static int flow_setup(int dark, int dpi)
{
    if (!init_fake_state(dark, dpi))
        return 0;
    fx_reg_reset();
    flow_reset_controls();
    dev_apply_identity(1);
    dev_fake_reset();
    if (!load_api()) /* DEV: installs the fake dxva2 backend, never loads dxva2 */
        return 0;
    if (GetModuleHandleA("dxva2.dll") != NULL)
        return 0;
    if (enumerate_monitors() != FAKE_MON_COUNT)
        return 0;
    for (int i = 0; i < g_mon_info_count && i < 4; i++)
        g_fx_mon_items[i] = g_mon_infos[i].name;
    FX_CTL *mc = fx_id(ID_MONITOR);
    mc->count = g_mon_info_count;
    mc->sel = 0;
    g_selected_mon = 0;
    load_saved_monitor(&g_selected_mon); /* fake HKCU: empty -> 0 */
    open_monitor(g_selected_mon);
    load_sw_values();
    init_software_color(); /* DEV fake driver: g_mag_ok = 1, no Magnification */
    for (int i = 0; i < SW_COUNT; i++) {
        FX_CTL *t = fx_find(g_sw_trackbars[i]);
        t->pos = g_sw_vals[i] - sw_sliders[i].min;
        update_sw_value_label(i, g_sw_vals[i]);
        fx_enable_window(g_sw_trackbars[i], g_mag_ok);
        fx_enable_window(g_sw_values[i], g_mag_ok);
        g_sw_dirty[i] = 0;
    }
    fx_enable_window(fx_get_dlg_item(g_fx_main_hwnd, ID_SW_RESET), g_mag_ok);
    for (int i = 0; i < SLIDER_COUNT; i++)
        g_dirty[i] = 0;
    refresh_all(g_fx_main_hwnd);
    apply_software_color(-1);
    char title[160];
    make_main_title(title, sizeof(title));
    fx_set_window_text(g_fx_main_hwnd, title);
    return 1;
}

/* --- main window gesture helpers (real handlers, fake controls) --- */
static void flow_drag_hw(int i, int pos)
{
    /* A disabled trackbar never moves its thumb; the WM_HSCROLL is still
       sent so the handler's own IsWindowEnabled guard is exercised. */
    if (fx_enabled(g_trackbars[i]))
        fx_send_message(g_trackbars[i], TBM_SETPOS, TRUE, pos);
    wnd_proc(g_fx_main_hwnd, WM_HSCROLL, 0, (LPARAM)g_trackbars[i]);
}
static void flow_wheel_hw(int i, int delta)
{
    track_proc(g_trackbars[i], WM_MOUSEWHEEL, MAKEWPARAM(0, delta), 0);
}
static void flow_drag_sw(int i, int pos)
{
    if (fx_enabled(g_sw_trackbars[i]))
        fx_send_message(g_sw_trackbars[i], TBM_SETPOS, TRUE, pos);
    wnd_proc(g_fx_main_hwnd, WM_HSCROLL, 0, (LPARAM)g_sw_trackbars[i]);
}
static void flow_wheel_sw(int i, int delta)
{
    track_proc(g_sw_trackbars[i], WM_MOUSEWHEEL, MAKEWPARAM(0, delta), 0);
}
static void flow_commit(void)
{
    wnd_proc(g_fx_main_hwnd, WM_TIMER, TIMER_APPLY, 0);
}
static void flow_combo(int id, int sel)
{
    HWND c = fx_get_dlg_item(g_fx_main_hwnd, id);
    fx_send_message(c, CB_SETCURSEL, (WPARAM)sel, 0);
    wnd_proc(g_fx_main_hwnd, WM_COMMAND, MAKEWPARAM(id, CBN_SELCHANGE), (LPARAM)c);
}
static void flow_cmd(int id, int code)
{
    wnd_proc(g_fx_main_hwnd, WM_COMMAND, MAKEWPARAM(id, code),
             (LPARAM)fx_get_dlg_item(g_fx_main_hwnd, id));
}

/* --- tray flyout helpers (real dispatch, fake client area) --- */
static void flow_tray_init(void)
{
    TRAY_FLYOUT *f = &g_flow_flyout;
    memset(f, 0, sizeof(*f));
    f->hwnd = g_fx_tray_hwnd;
    f->hover = -1;
    f->dragging = 0;
    f->row_id[0] = TRAY_ROW_REFRESH;
    f->row_label[0] = "Refresh";
    f->row_glyph[0] = L"\uE72C";
    f->row_id[1] = TRAY_ROW_OPEN;
    f->row_label[1] = "Open LightMonitor";
    f->row_glyph[1] = L"\uE8A7";
    f->row_count = 2;
    tray_flyout_layout(f);
    tray_flyout_sync_from_main(f);
    f->armed = 1;
    g_fx_capture = NULL;
    g_fx_foreground = NULL;
}
static void flow_tray_msg(UINT msg, WPARAM wp, LPARAM lp)
{
    tray_flyout_dispatch(&g_flow_flyout, g_fx_tray_hwnd, msg, wp, lp);
}
static int flow_tray_x(int i, int value)
{
    return tray_slider_x(&g_flow_flyout.rc_hw_track[i], value);
}
static int flow_tray_y(int i)
{
    return (g_flow_flyout.rc_hw_track[i].top + g_flow_flyout.rc_hw_track[i].bottom) / 2;
}
static POINT flow_rect_center(const RECT *r)
{
    POINT p = { (r->left + r->right) / 2, (r->top + r->bottom) / 2 };
    return p;
}
static void flow_tray_click(POINT p)
{
    flow_tray_msg(WM_LBUTTONDOWN, 0, MAKELPARAM(p.x, p.y));
    flow_tray_msg(WM_LBUTTONUP, 0, MAKELPARAM(p.x, p.y));
}
static void flow_tray_short(int height)
{
    TRAY_FLYOUT *f = &g_flow_flyout;
    f->height = height;
    f->scroll_max = f->content_h - height;
    if (f->scroll_max < 0)
        f->scroll_max = 0;
    f->scroll_y = 0;
}

static void flow_sync_main_paint(void)
{
    FAKE_MAIN *fm = &g_fake_main;
    FX_CTL *pre = fx_id(ID_PRESET);
    FX_CTL *inp = fx_id(ID_INPUT);
    FX_CTL *st = fx_find(g_status);
    memset(fm, 0, sizeof(*fm));
    copy_str(fm->monitor_text, sizeof(fm->monitor_text),
             g_monitor_name[0] ? g_monitor_name : "Monitor");
    fm->monitor_enabled = 1;
    if (pre && pre->items && pre->sel >= 0 && pre->sel < pre->count)
        copy_str(fm->preset_text, sizeof(fm->preset_text), pre->items[pre->sel]);
    if (inp && inp->items && inp->sel >= 0 && inp->sel < inp->count)
        copy_str(fm->input_text, sizeof(fm->input_text), inp->items[inp->sel]);
    fm->preset_enabled = pre && pre->enabled;
    fm->input_enabled = inp && inp->enabled;
    for (int i = 0; i < SLIDER_COUNT; i++) {
        FX_CTL *t = fx_find(g_trackbars[i]);
        FX_CTL *v = fx_find(g_values[i]);
        fm->hw_val[i] = t ? t->pos : 0;
        copy_str(fm->hw_text[i], sizeof(fm->hw_text[i]), v ? v->text : "--");
        fm->hw_enabled[i] = t && t->enabled;
    }
    for (int i = 0; i < SW_COUNT; i++)
        fm->sw_val[i] = g_sw_vals[i];
    fm->sw_enabled = fx_enabled(g_sw_trackbars[0]);
    fm->startup_checked = startup_is_enabled();
    copy_str(fm->status, sizeof(fm->status), st ? st->text : "");
}

static int flow_write_step(const char *outdir, const char *flow, int n,
                           const char *desc, int cond, const char *screen)
{
    DIB_DC d;
    int w, h, png_ok = 1, pass;
    char path[1024], line[768];
    FILE *fd;
    if (strcmp(screen, "main") == 0)
        flow_sync_main_paint();
    else if (strcmp(screen, "settings") == 0)
        g_fake_settings = g_settings;
    else
        g_fake_flyout = g_flow_flyout;
    w = screen_w(screen);
    h = screen_h(screen);
    if (w <= 0 || h <= 0 || !dib_create(&d, w, h, T.bg)) {
        png_ok = 0;
    } else {
        paint_screen(d.mem, screen);
        if (!check_text_regions(&d, screen) || !check_image_content(&d))
            png_ok = 0;
        wsprintfA(path, "%s\\%s-step%02d-%s.png", outdir, flow, n, screen);
        if (png_ok && !write_png_bgra(path, w, h, d.bits, w * 4))
            png_ok = 0;
        dib_destroy(&d);
    }
    pass = cond && png_ok;
    if (pass)
        g_flow_step_count++;
    else if (!g_flow_failed_step) {
        g_flow_failed_step = n;
        lstrcpynA(g_flow_fail_why, !cond ? "assert" : "png", sizeof(g_flow_fail_why));
    }
    wsprintfA(line, "STEP %02d %s%s%s %s\n", n, pass ? "PASS" : "FAIL",
              cond ? "" : " [assert]", png_ok ? "" : " [png]", desc);
    fd = fopen(g_flow_log_path, "a");
    if (fd) {
        fputs(line, fd);
        fclose(fd);
    }
    printf("FLOW_STEP %s %s %s step%02d %s\n", pass ? "PASS" : "FAIL",
           g_flow_variant, flow, n, desc);
    return pass;
}

#define FSTEP(scr, n, desc, cond)                                             \
    do {                                                                      \
        if (!flow_write_step(outdir, flow, (n), (desc), (cond), (scr)))        \
            goto fail;                                                        \
    } while (0)

/* ---- flow 1: main hardware sliders (drag, wheel, commit, extremes 0/100) ---- */
static int flow_main_hw(const char *outdir, const char *flow)
{
    FSTEP("main", 1, "fake backend baseline: FakeMon 27 4K UHD, controls on, No dxva2",
          g_dev && g_mon_ok && g_ddc_ok && pSetVcp == fake_set_vcp && pGetVcp == fake_get_vcp &&
          GetModuleHandleA("dxva2.dll") == NULL && g_real_vcp_get_calls == 0 &&
          g_real_vcp_set_calls == 0 && fx_pos(g_trackbars[0]) == 80 &&
          fx_text_is(g_values[0], "80") && fx_text_is(g_status, "Ready") &&
          fx_enabled(g_trackbars[0]) && fx_enabled(g_values[0]) &&
          fx_enabled(fx_get_dlg_item(g_fx_main_hwnd, ID_PRESET)) &&
          fx_enabled(fx_get_dlg_item(g_fx_main_hwnd, ID_INPUT)) &&
          fx_text_is(g_fx_main_hwnd, "LightMonitor - FakeMon 27 4K UHD (DEV)") &&
          main_layout_geometry_ok(S(UI_MAIN_W)));
    flow_drag_hw(0, 95);
    FSTEP("main", 2, "brightness drag preview 95: label + pending timer, fake VCP 80",
          fx_pos(g_trackbars[0]) == 95 && fx_text_is(g_values[0], "95") && g_dirty[0] == 1 &&
          g_fake_vcp[0x10] == 80 && fx_timer_active(TIMER_APPLY));
    flow_commit();
    FSTEP("main", 3, "TIMER_APPLY commits brightness 95 to fake VCP",
          !g_dirty[0] && g_fake_vcp[0x10] == 95 && fx_text_is(g_status, "Brightness = 95") &&
          !fx_timer_active(TIMER_APPLY) && g_fake_vcp_set_calls == 1 &&
          g_real_vcp_set_calls == 0);
    flow_wheel_hw(0, 120);
    FSTEP("main", 4, "wheel up +2 preview 97 pending",
          fx_pos(g_trackbars[0]) == 97 && fx_text_is(g_values[0], "97") &&
          g_fake_vcp[0x10] == 95 && g_dirty[0] == 1);
    flow_commit();
    FSTEP("main", 5, "wheel up commit 97",
          g_fake_vcp[0x10] == 97 && fx_text_is(g_status, "Brightness = 97"));
    flow_wheel_hw(0, -120);
    flow_commit();
    FSTEP("main", 6, "wheel down -2 commit 95",
          fx_pos(g_trackbars[0]) == 95 && g_fake_vcp[0x10] == 95 &&
          fx_text_is(g_values[0], "95"));
    flow_drag_hw(1, 40);
    flow_commit();
    FSTEP("main", 7, "contrast drag commit 40",
          g_fake_vcp[0x12] == 40 && fx_text_is(g_values[1], "40") &&
          fx_text_is(g_status, "Contrast = 40"));
    flow_drag_hw(2, 100);
    flow_commit();
    flow_drag_hw(3, 0);
    flow_commit();
    flow_drag_hw(4, 73);
    flow_commit();
    FSTEP("main", 8, "red=100 green=0 blue=73 commit to fake VCP",
          g_fake_vcp[0x16] == 100 && g_fake_vcp[0x18] == 0 && g_fake_vcp[0x1A] == 73 &&
          fx_text_is(g_values[2], "100") && fx_text_is(g_values[3], "0") &&
          fx_text_is(g_values[4], "73") && fx_text_is(g_status, "Blue gain = 73"));
    for (int k = 0; k < 5; k++)
        flow_wheel_hw(0, 120);
    flow_commit();
    FSTEP("main", 9, "brightness upper extreme clamps at 100",
          fx_pos(g_trackbars[0]) == 100 && g_fake_vcp[0x10] == 100 &&
          fx_text_is(g_values[0], "100") && fx_text_is(g_status, "Brightness = 100"));
    for (int k = 0; k < 30; k++)
        flow_wheel_hw(1, -120);
    flow_commit();
    FSTEP("main", 10, "contrast lower extreme clamps at 0",
          fx_pos(g_trackbars[1]) == 0 && g_fake_vcp[0x12] == 0 &&
          fx_text_is(g_values[1], "0") && fx_text_is(g_status, "Contrast = 0"));
    return 0;
fail:
    return 1;
}

/* ---- flow 2: color preset + input combos, gain gating, per-code failures ---- */
static int flow_main_preset_input(const char *outdir, const char *flow)
{
    FSTEP("main", 1, "User 1 baseline enables RGB gain sliders",
          fx_id(ID_PRESET)->sel == 3 && fx_id(ID_INPUT)->sel == 0 &&
          g_fake_vcp[0x14] == 11 && fx_enabled(g_trackbars[2]) &&
          fx_enabled(g_trackbars[4]) && fx_text_is(g_status, "Ready"));
    flow_combo(ID_PRESET, 0);
    FSTEP("main", 2, "preset 6500 K applied, RGB gains disabled, status hint",
          g_fake_vcp[0x14] == 5 && fx_id(ID_PRESET)->sel == 0 &&
          !fx_enabled(g_trackbars[2]) && !fx_enabled(g_trackbars[4]) &&
          !fx_enabled(g_values[2]) && fx_enabled(g_trackbars[0]) &&
          fx_text_is(g_status, "Color preset = 6500 K - RGB gains only apply in User 1"));
    int sets = g_fake_vcp_set_calls;
    flow_wheel_hw(2, 120);
    flow_drag_hw(2, 90);
    FSTEP("main", 3, "disabled RGB gain blocks wheel and drag",
          fx_pos(g_trackbars[2]) == 55 && g_fake_vcp_set_calls == sets &&
          !g_dirty[2] && g_fake_vcp[0x16] == 55);
    flow_combo(ID_PRESET, 3);
    FSTEP("main", 4, "User 1 reapplies and re-enables RGB gains",
          g_fake_vcp[0x14] == 11 && fx_id(ID_PRESET)->sel == 3 &&
          fx_enabled(g_trackbars[2]) &&
          fx_text_is(g_status, "Color preset = User 1 (RGB gains active)"));
    flow_combo(ID_INPUT, 1);
    FSTEP("main", 5, "input VGA applied",
          g_fake_vcp[0x60] == 1 && fx_id(ID_INPUT)->sel == 1 &&
          fx_text_is(g_status, "Input = VGA"));
    flow_combo(ID_INPUT, 0);
    FSTEP("main", 6, "input HDMI-1 applied",
          g_fake_vcp[0x60] == 17 && fx_text_is(g_status, "Input = HDMI-1"));
    g_fake_vcp_fail[0x14] = 1;
    flow_combo(ID_PRESET, 0);
    FSTEP("main", 7, "preset write failure keeps fake value and reports error",
          g_fake_vcp[0x14] == 11 &&
          fx_text_is(g_status, "Color preset change failed - check DDC/CI"));
    g_fake_vcp_fail[0x14] = 0;
    flow_cmd(ID_REFRESH, BN_CLICKED);
    sets = g_fake_vcp_set_calls;
    g_fake_ddc_fail = 1;
    flow_combo(ID_INPUT, 1);
    FSTEP("main", 8, "no-response input write attempt fails, fake VCP unchanged",
          g_fake_vcp[0x60] == 17 && g_fake_vcp_set_calls == sets + 1 &&
          fx_text_is(g_status, "Input change failed - check DDC/CI"));
    g_fake_ddc_fail = 0;
    flow_cmd(ID_REFRESH, BN_CLICKED);
    return 0;
fail:
    return 1;
}

/* ---- flow 3: driver sliders (temp snap, all five extremes, Reset) ---- */
static int flow_main_software(const char *outdir, const char *flow)
{
    const char *devkey = "Software\\LightMonitor-DEV";
    FSTEP("main", 1, "driver sliders start at initial values, fake driver active",
          g_mag_ok && fx_enabled(g_sw_trackbars[SW_TEMP]) &&
          fx_enabled(g_sw_values[SW_SAT]) &&
          fx_enabled(fx_get_dlg_item(g_fx_main_hwnd, ID_SW_RESET)) &&
          g_sw_vals[SW_TEMP] == 6500 && g_sw_vals[SW_BRIGHT] == -20 &&
          g_sw_vals[SW_HUE] == 0 && g_sw_vals[SW_CONTRAST] == 80 &&
          g_sw_vals[SW_SAT] == 70 && fx_text_is(g_sw_values[SW_TEMP], "6500 K") &&
          fx_text_is(g_sw_values[SW_BRIGHT], "-20") &&
          GetModuleHandleA("magnification.dll") == NULL);
    flow_drag_sw(SW_TEMP, 3200);
    FSTEP("main", 2, "temperature drag preview 7200 K pending",
          g_sw_vals[SW_TEMP] == 7200 && fx_text_is(g_sw_values[SW_TEMP], "7200 K") &&
          g_sw_dirty[SW_TEMP] == 1 && fx_timer_active(TIMER_APPLY));
    flow_commit();
    FSTEP("main", 3, "temperature commit applies + persists in LightMonitor-DEV",
          g_sw_vals[SW_TEMP] == 7200 && !g_sw_dirty[SW_TEMP] &&
          fx_text_is(g_status, "Color temperature (software) = 7200 K") &&
          fx_reg_dword_is(devkey, "ColorTemp", 7200));
    flow_wheel_sw(SW_TEMP, 120);
    for (int k = 0; k < 100; k++)
        flow_wheel_sw(SW_TEMP, 120);
    flow_commit();
    FSTEP("main", 4, "temperature upper extreme clamps at 10000 K",
          g_sw_vals[SW_TEMP] == 10000 && fx_pos(g_sw_trackbars[SW_TEMP]) == 6000 &&
          fx_text_is(g_sw_values[SW_TEMP], "10000 K") &&
          fx_text_is(g_status, "Color temperature (software) = 10000 K"));
    flow_drag_sw(SW_TEMP, 0);
    flow_commit();
    FSTEP("main", 5, "temperature lower extreme 4000 K",
          g_sw_vals[SW_TEMP] == 4000 && fx_text_is(g_sw_values[SW_TEMP], "4000 K") &&
          fx_text_is(g_status, "Color temperature (software) = 4000 K"));
    flow_drag_sw(SW_BRIGHT, 0);
    int lo = g_sw_vals[SW_BRIGHT];
    flow_drag_sw(SW_BRIGHT, 200);
    flow_commit();
    FSTEP("main", 6, "brightness extremes -100 and +100",
          lo == -100 && g_sw_vals[SW_BRIGHT] == 100 &&
          fx_text_is(g_sw_values[SW_BRIGHT], "100") &&
          fx_text_is(g_status, "Brightness (software) = 100"));
    flow_drag_sw(SW_HUE, 0);
    flow_drag_sw(SW_HUE, 60);
    flow_commit();
    FSTEP("main", 7, "hue extremes -30 and +30",
          g_sw_vals[SW_HUE] == 30 && fx_text_is(g_sw_values[SW_HUE], "30") &&
          fx_text_is(g_status, "Hue (software) = 30"));
    flow_drag_sw(SW_CONTRAST, 0);
    int c0 = g_sw_vals[SW_CONTRAST];
    flow_drag_sw(SW_CONTRAST, 200);
    flow_commit();
    FSTEP("main", 8, "contrast extremes 0 and 200",
          c0 == 0 && g_sw_vals[SW_CONTRAST] == 200 &&
          fx_text_is(g_sw_values[SW_CONTRAST], "200") &&
          fx_text_is(g_status, "Contrast (software) = 200"));
    flow_drag_sw(SW_SAT, 0);
    int s0 = g_sw_vals[SW_SAT];
    flow_drag_sw(SW_SAT, 200);
    flow_commit();
    FSTEP("main", 9, "saturation extremes 0 and 200",
          s0 == 0 && g_sw_vals[SW_SAT] == 200 &&
          fx_text_is(g_sw_values[SW_SAT], "200") &&
          fx_text_is(g_status, "Saturation (software) = 200"));
    flow_cmd(ID_SW_RESET, BN_CLICKED);
    FSTEP("main", 10, "Reset restores all driver defaults and persists them",
          g_sw_vals[SW_TEMP] == 6500 && g_sw_vals[SW_BRIGHT] == 0 &&
          g_sw_vals[SW_HUE] == 0 && g_sw_vals[SW_CONTRAST] == 100 &&
          g_sw_vals[SW_SAT] == 100 && fx_text_is(g_sw_values[SW_TEMP], "6500 K") &&
          fx_text_is(g_sw_values[SW_SAT], "100") &&
          fx_pos(g_sw_trackbars[SW_TEMP]) == 2500 &&
          fx_pos(g_sw_trackbars[SW_BRIGHT]) == 100 &&
          fx_text_is(g_status, "Software color reset") &&
          fx_reg_dword_is(devkey, "ColorTemp", 6500) &&
          fx_reg_dword_is(devkey, "Brightness", 0) &&
          fx_reg_dword_is(devkey, "Saturation", 100));
    return 0;
fail:
    return 1;
}

/* ---- flow 4: monitor combo switch, startup checkbox (in-memory), Refresh ---- */
static int flow_main_monitor_startup(const char *outdir, const char *flow)
{
    const char *devkey = "Software\\LightMonitor-DEV";
    const char *prodkey = "Software\\LightMonitor";
    const char *runkey = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    FX_CTL *mc = fx_id(ID_MONITOR);
    FSTEP("main", 1, "monitor combo lists two fake monitors, first selected",
          mc && mc->count == 2 && mc->sel == 0 &&
          strcmp(mc->items[1], "FakeMon 24 FHD") == 0 &&
          strcmp(g_monitor_name, "FakeMon 27 4K UHD") == 0 &&
          g_monitor == (HANDLE)(INT_PTR)1 && !startup_is_enabled() &&
          fx_text_is(g_fx_main_hwnd, "LightMonitor - FakeMon 27 4K UHD (DEV)"));
    flow_combo(ID_MONITOR, 1);
    FSTEP("main", 2, "select monitor 2: reopen, title, DEV-key-only persistence",
          g_selected_mon == 1 && strcmp(g_monitor_name, "FakeMon 24 FHD") == 0 &&
          g_monitor == (HANDLE)(INT_PTR)2 && g_mon_ok &&
          fx_text_is(g_fx_main_hwnd, "LightMonitor - FakeMon 24 FHD (DEV)") &&
          fx_reg_sz_is(devkey, "Monitor", "FakeMon 24 FHD") &&
          fx_reg_find(prodkey, "Monitor") == NULL &&
          fx_pos(g_trackbars[0]) == 80 && fx_pos(g_trackbars[1]) == 60 &&
          fx_text_is(g_status, "Ready"));
    flow_combo(ID_MONITOR, 0);
    FSTEP("main", 3, "select monitor 1 back",
          g_selected_mon == 0 && strcmp(g_monitor_name, "FakeMon 27 4K UHD") == 0 &&
          g_monitor == (HANDLE)(INT_PTR)1 &&
          fx_text_is(g_fx_main_hwnd, "LightMonitor - FakeMon 27 4K UHD (DEV)") &&
          fx_reg_sz_is(devkey, "Monitor", "FakeMon 27 4K UHD"));
    flow_cmd(ID_STARTUP, BN_CLICKED);
    FSTEP("main", 4, "startup toggle ON in memory, Run key never written",
          startup_is_enabled() && fx_text_is(g_status, "Start with Windows enabled") &&
          fx_reg_find(runkey, "LightMonitor") == NULL);
    flow_cmd(ID_STARTUP, BN_CLICKED);
    FSTEP("main", 5, "startup toggle OFF in memory, Run key still absent",
          !startup_is_enabled() && fx_text_is(g_status, "Start with Windows disabled") &&
          fx_reg_find(runkey, "LightMonitor") == NULL);
    g_fake_vcp[0x10] = 33;
    flow_cmd(ID_REFRESH, BN_CLICKED);
    FSTEP("main", 6, "Refresh reads changed fake VCP value 33",
          fx_pos(g_trackbars[0]) == 33 && fx_text_is(g_values[0], "33") &&
          fx_text_is(g_status, "Ready"));
    return 0;
fail:
    return 1;
}

/* ---- flow 5: unsupported caps, no-response, partial, open-fail, no driver ---- */
static int flow_main_states(const char *outdir, const char *flow)
{
    g_fake_caps = "(capabilities) vcp(10 12 60) mccs_ver(2.2)";
    open_monitor(0);
    refresh_all(g_fx_main_hwnd);
    FSTEP("main", 1, "partial caps disable RGB gains + preset, keep input + B/C",
          g_caps_known && g_slider_supported[0] && g_slider_supported[1] &&
          !g_slider_supported[2] && !g_preset_supported && g_input_supported &&
          fx_enabled(g_trackbars[0]) && fx_enabled(g_trackbars[1]) &&
          !fx_enabled(g_trackbars[2]) && !fx_enabled(g_values[2]) &&
          !fx_enabled(fx_get_dlg_item(g_fx_main_hwnd, ID_PRESET)) &&
          fx_enabled(fx_get_dlg_item(g_fx_main_hwnd, ID_INPUT)) &&
          fx_text_is(g_values[2], "--") && fx_pos(g_trackbars[2]) == 0 &&
          fx_text_is(g_status, "Ready - unsupported controls are disabled"));
    g_fake_caps = FAKE_CAPS_DEFAULT;
    open_monitor(0);
    refresh_all(g_fx_main_hwnd);
    FSTEP("main", 2, "full caps restores every control",
          fx_enabled(g_trackbars[4]) && fx_id(ID_PRESET)->sel == 3 &&
          fx_enabled(fx_get_dlg_item(g_fx_main_hwnd, ID_PRESET)) &&
          fx_text_is(g_status, "Ready"));
    g_fake_ddc_fail = 1;
    refresh_all(g_fx_main_hwnd);
    FSTEP("main", 3, "no DDC/CI response disables every hardware control",
          !g_ddc_ok && fx_text_is(g_values[0], "--") && fx_text_is(g_values[1], "--") &&
          !fx_enabled(g_trackbars[0]) && !fx_enabled(g_values[0]) &&
          !fx_enabled(fx_get_dlg_item(g_fx_main_hwnd, ID_PRESET)) &&
          !fx_enabled(fx_get_dlg_item(g_fx_main_hwnd, ID_INPUT)) &&
          fx_text_is(g_status,
                     "No DDC/CI response from this monitor - check DDC/CI in the OSD"));
    int sets = g_fake_vcp_set_calls;
    flow_wheel_hw(0, 120);
    flow_drag_hw(0, 90);
    flow_combo(ID_PRESET, 0);
    FSTEP("main", 4, "no-response blocks wheel, drag and preset write",
          g_fake_vcp_set_calls == sets && fx_pos(g_trackbars[0]) == 80 &&
          !g_dirty[0] && !g_dirty[1] &&
          fx_text_is(g_status, "Color preset is not supported by this monitor"));
    g_fake_ddc_fail = 0;
    g_fake_vcp_fail[0x12] = 1;
    refresh_all(g_fx_main_hwnd);
    FSTEP("main", 5, "partial DDC failure shows '--' and some-value status",
          g_ddc_ok && fx_text_is(g_values[0], "80") &&
          fx_text_is(g_values[1], "--") && fx_text_is(g_values[2], "55") &&
          fx_text_is(g_status,
                     "Some values did not answer - check DDC/CI in the monitor OSD"));
    g_fake_vcp_fail[0x12] = 0;
    g_fake_open_fail = 1;
    open_monitor(0);
    refresh_all(g_fx_main_hwnd);
    FSTEP("main", 6, "open-fail clears labels/combos, disables controls, reports",
          !g_mon_ok && !g_ddc_ok && fx_text_is(g_values[0], "--") &&
          !fx_enabled(g_trackbars[0]) &&
          !fx_enabled(fx_get_dlg_item(g_fx_main_hwnd, ID_PRESET)) &&
          !fx_enabled(fx_get_dlg_item(g_fx_main_hwnd, ID_INPUT)) &&
          fx_id(ID_PRESET)->sel == -1 && fx_id(ID_INPUT)->sel == -1 &&
          fx_text_is(g_status, "Monitor could not be opened - select another monitor"));
    sets = g_fake_vcp_set_calls;
    flow_wheel_hw(0, 120);
    flow_drag_hw(0, 20);
    flow_combo(ID_INPUT, 1);
    FSTEP("main", 7, "open-fail blocks wheel, drag and input write",
          g_fake_vcp_set_calls == sets && fx_pos(g_trackbars[0]) == 0 &&
          fx_text_is(g_status, "Input source is not supported by this monitor"));
    g_fake_open_fail = 0;
    open_monitor(0);
    refresh_all(g_fx_main_hwnd);
    g_mag_ok = 0;
    software_color_controls_available(g_fx_main_hwnd, 0);
    FSTEP("main", 8, "driver color unavailable disables software controls + status",
          g_mon_ok && g_ddc_ok && !fx_enabled(g_sw_trackbars[0]) &&
          !fx_enabled(g_sw_values[0]) &&
          !fx_enabled(fx_get_dlg_item(g_fx_main_hwnd, ID_SW_RESET)) &&
          fx_text_is(g_status, "Ready - driver color unavailable"));
    int before = g_sw_vals[SW_TEMP];
    flow_wheel_sw(SW_TEMP, 120);
    flow_cmd(ID_SW_RESET, BN_CLICKED);
    FSTEP("main", 9, "disabled driver color blocks wheel and Reset",
          g_sw_vals[SW_TEMP] == before && !g_sw_dirty[SW_TEMP] &&
          fx_pos(g_sw_trackbars[SW_TEMP]) == before - sw_sliders[SW_TEMP].min &&
          fx_text_is(g_status, "Ready - driver color unavailable"));
    g_mag_ok = 1;
    software_color_controls_available(g_fx_main_hwnd, 1);
    return 0;
fail:
    return 1;
}

/* ---- flow 6: tray flyout sliders, wheel clamps, Esc cancel, outside, watch ---- */
static int flow_tray_gestures(const char *outdir, const char *flow)
{
    flow_tray_init();
    TRAY_FLYOUT *f = &g_flow_flyout;
    POINT p80 = { flow_tray_x(0, 80), flow_tray_y(0) };
    POINT p60 = { flow_tray_x(1, 60), flow_tray_y(1) };
    FSTEP("tray", 1, "flyout syncs 80/60, reset on, hit geometry matches paint",
          f->hw_val[0] == 80 && f->hw_val[1] == 60 && f->reset_on &&
          f->hw_enabled[0] && f->hw_enabled[1] &&
          strcmp(f->status, "Ready") == 0 &&
          tray_flyout_hit(f, p80) == TRAY_HIT_HW_BASE &&
          tray_flyout_hit(f, p60) == TRAY_HIT_HW_BASE + 1);
    int x95 = flow_tray_x(0, 95), y0 = flow_tray_y(0);
    flow_tray_msg(WM_LBUTTONDOWN, 0, MAKELPARAM(x95, y0));
    FSTEP("tray", 2, "brightness drag preview 95: main label updates, fake VCP 80",
          f->dragging == TRAY_HIT_HW_BASE && f->hw_val[0] == 95 && f->hw_dirty[0] == 1 &&
          fx_text_is(g_values[0], "95") && g_fake_vcp[0x10] == 80 &&
          fx_timer_active(TIMER_FLYOUT_APPLY));
    flow_tray_msg(WM_TIMER, TIMER_FLYOUT_APPLY, 0);
    FSTEP("tray", 3, "debounce timer flushes 95 to fake VCP, status returns Ready",
          g_fake_vcp[0x10] == 95 && !f->hw_dirty[0] && fx_text_is(g_values[0], "95") &&
          strcmp(f->status, "Ready") == 0 && !fx_timer_active(TIMER_FLYOUT_APPLY));
    flow_tray_msg(WM_LBUTTONUP, 0, MAKELPARAM(x95, y0));
    FSTEP("tray", 4, "release finishes drag, value stays 95",
          f->dragging == 0 && f->hw_val[0] == 95 && g_fake_vcp[0x10] == 95 &&
          strcmp(f->status, "Ready") == 0);
    flow_tray_msg(WM_MOUSEWHEEL, MAKEWPARAM(0, 120), MAKELPARAM(x95, y0));
    FSTEP("tray", 5, "wheel up +2 commits 97 immediately",
          f->hw_val[0] == 97 && g_fake_vcp[0x10] == 97 && fx_text_is(g_values[0], "97") &&
          !f->hw_dirty[0] && strcmp(f->status, "Ready") == 0);
    int x100 = flow_tray_x(0, 100);
    flow_tray_msg(WM_LBUTTONDOWN, 0, MAKELPARAM(x100, y0));
    flow_tray_msg(WM_LBUTTONUP, 0, MAKELPARAM(x100, y0));
    flow_tray_msg(WM_MOUSEWHEEL, MAKEWPARAM(0, 120), MAKELPARAM(x100, y0));
    flow_tray_msg(WM_MOUSEWHEEL, MAKEWPARAM(0, 120), MAKELPARAM(x100, y0));
    FSTEP("tray", 6, "brightness upper extreme clamps at 100",
          f->hw_val[0] == 100 && g_fake_vcp[0x10] == 100 &&
          fx_text_is(g_values[0], "100"));
    int x0 = flow_tray_x(0, 0);
    flow_tray_msg(WM_LBUTTONDOWN, 0, MAKELPARAM(x0, y0));
    flow_tray_msg(WM_LBUTTONUP, 0, MAKELPARAM(x0, y0));
    flow_tray_msg(WM_MOUSEWHEEL, MAKEWPARAM(0, -120), MAKELPARAM(x0, y0));
    FSTEP("tray", 7, "brightness lower extreme clamps at 0",
          f->hw_val[0] == 0 && g_fake_vcp[0x10] == 0 && fx_text_is(g_values[0], "0"));
    int x40 = flow_tray_x(1, 40), y1 = flow_tray_y(1);
    flow_tray_msg(WM_LBUTTONDOWN, 0, MAKELPARAM(x40, y1));
    flow_tray_msg(WM_LBUTTONUP, 0, MAKELPARAM(x40, y1));
    FSTEP("tray", 8, "contrast drag to 40 commits",
          f->hw_val[1] == 40 && g_fake_vcp[0x12] == 40 &&
          fx_text_is(g_values[1], "40") && strcmp(f->status, "Ready") == 0);
    int x70 = flow_tray_x(0, 70);
    flow_tray_msg(WM_LBUTTONDOWN, 0, MAKELPARAM(x70, y0));
    int preview = f->hw_val[0] == 70 && f->hw_dirty[0] == 1 && g_fake_vcp[0x10] == 0;
    flow_tray_msg(WM_KEYDOWN, VK_ESCAPE, 0);
    FSTEP("tray", 9, "Esc cancels in-flight drag: no commit, no stuck drag/hover",
          preview && f->done && f->dragging == 0 && !f->hw_dirty[0] &&
          f->hover == -1 && g_fake_vcp[0x10] == 0 &&
          !fx_timer_active(TIMER_FLYOUT_APPLY) && g_fx_destroyed >= 1);
    flow_tray_init();
    int destroyed = g_fx_destroyed;
    flow_tray_msg(WM_LBUTTONDOWN, 0, MAKELPARAM(-20, -20));
    flow_tray_msg(WM_LBUTTONUP, 0, MAKELPARAM(-20, -20));
    FSTEP("tray", 10, "outside button-up closes flyout without choosing a row",
          g_flow_flyout.done && g_flow_flyout.chosen == 0 &&
          g_fx_destroyed == destroyed + 1);
    flow_tray_init();
    flow_tray_msg(WM_TIMER, TIMER_FLYOUT_WATCH, 0);
    int closed_unfocused = g_flow_flyout.done == 1;
    flow_tray_init();
    g_fx_foreground = g_fx_tray_hwnd;
    flow_tray_msg(WM_TIMER, TIMER_FLYOUT_WATCH, 0);
    FSTEP("tray", 11, "watch timer closes unfocused armed flyout, keeps focused one",
          closed_unfocused && !g_flow_flyout.done);
    return 0;
fail:
    return 1;
}

/* ---- flow 7: tray reset confirm (Yes/No/Esc), Refresh row, Open row ---- */
static int flow_tray_reset_rows(const char *outdir, const char *flow)
{
    flow_tray_init();
    TRAY_FLYOUT *f = &g_flow_flyout;
    POINT rp = flow_rect_center(&f->rc_reset);
    FSTEP("tray", 1, "reset button hit, 80/60 baseline",
          f->reset_on && !f->confirm_reset && f->hw_val[0] == 80 &&
          f->hw_val[1] == 60 && tray_flyout_hit(f, rp) == TRAY_HIT_RESET &&
          strcmp(f->status, "Ready") == 0);
    flow_tray_click(rp);
    FSTEP("tray", 2, "Reset asks inline confirmation, nothing written",
          f->confirm_reset && !f->done && g_fake_vcp[0x10] == 80 &&
          g_fake_vcp[0x12] == 60);
    flow_tray_msg(WM_KEYDOWN, VK_ESCAPE, 0);
    FSTEP("tray", 3, "Esc cancels confirmation without closing",
          !f->confirm_reset && !f->done && g_fake_vcp[0x10] == 80);
    flow_tray_click(rp);
    POINT no = flow_rect_center(&f->rc_confirm_no);
    flow_tray_click(no);
    FSTEP("tray", 4, "No cancels confirmation",
          !f->confirm_reset && !f->done && g_fake_vcp[0x10] == 80 &&
          g_fake_vcp[0x12] == 60);
    flow_tray_click(rp);
    POINT yes = flow_rect_center(&f->rc_confirm_yes);
    flow_tray_click(yes);
    FSTEP("tray", 5, "Yes sets brightness and contrast to 50 in fake VCP",
          g_fake_vcp[0x10] == 50 && g_fake_vcp[0x12] == 50 &&
          f->hw_val[0] == 50 && f->hw_val[1] == 50 && !f->confirm_reset &&
          !f->done && f->reset_on && fx_text_is(g_values[0], "50") &&
          strcmp(f->status, "Ready") == 0);
    g_fake_vcp[0x10] = 33;
    POINT rf = flow_rect_center(&f->rc_rows[0]);
    flow_tray_click(rf);
    FSTEP("tray", 6, "Refresh row refreshes main+tray, stays open (no choice)",
          g_fake_vcp[0x10] == 33 && fx_pos(g_trackbars[0]) == 33 &&
          fx_text_is(g_values[0], "33") && f->hw_val[0] == 33 &&
          f->hw_val[1] == 50 && f->chosen == 0 && !f->done &&
          strcmp(f->status, "Ready") == 0);
    POINT ro = flow_rect_center(&f->rc_rows[1]);
    flow_tray_msg(WM_MOUSEMOVE, 0, MAKELPARAM(ro.x, ro.y));
    int hovered = f->hover == TRAY_ROW_OPEN;
    flow_tray_click(ro);
    FSTEP("tray", 7, "Open LightMonitor row hovers, is chosen, closes flyout",
          hovered && f->chosen == TRAY_ROW_OPEN && f->done &&
          g_fake_vcp[0x10] == 33 && g_fake_vcp[0x12] == 50);
    return 0;
fail:
    return 1;
}

/* ---- flow 8: tray short-screen scroll (keys, wheel, scrollbar) + states ---- */
static int flow_tray_scroll_states(const char *outdir, const char *flow)
{
    flow_tray_init();
    TRAY_FLYOUT *f = &g_flow_flyout;
    flow_tray_short(S(300));
    FSTEP("tray", 1, "short-screen flyout is scrollable, thumb at top",
          f->scroll_max > 0 && f->scroll_y == 0 &&
          tray_scroll_thumb(f).top == S(8) &&
          tray_scroll_thumb(f).bottom <= f->height - S(8));
    flow_tray_msg(WM_KEYDOWN, VK_DOWN, 0);
    FSTEP("tray", 2, "VK_DOWN scrolls S(48), thumb moves down",
          f->scroll_y == S(48) && tray_scroll_thumb(f).top > S(8));
    flow_tray_msg(WM_KEYDOWN, VK_END, 0);
    FSTEP("tray", 3, "VK_END reaches bottom, thumb at bottom margin",
          f->scroll_y == f->scroll_max &&
          tray_scroll_thumb(f).bottom == f->height - S(8));
    flow_tray_msg(WM_KEYDOWN, VK_HOME, 0);
    FSTEP("tray", 4, "VK_HOME back to top", f->scroll_y == 0);
    flow_tray_msg(WM_KEYDOWN, VK_NEXT, 0);
    int page = f->scroll_y;
    flow_tray_msg(WM_KEYDOWN, VK_PRIOR, 0);
    FSTEP("tray", 5, "VK_NEXT pages down, VK_PRIOR returns to top",
          page == (f->scroll_max < S(200) ? f->scroll_max : S(200)) &&
          f->scroll_y == 0);
    int safe_x = S(160), safe_y = S(230);
    flow_tray_msg(WM_MOUSEWHEEL, MAKEWPARAM(0, -120), MAKELPARAM(safe_x, safe_y));
    int wheel_down = f->scroll_y == S(48);
    flow_tray_msg(WM_MOUSEWHEEL, MAKEWPARAM(0, 120), MAKELPARAM(safe_x, safe_y));
    FSTEP("tray", 6, "wheel down/up over card scrolls S(48) and back",
          wheel_down && f->scroll_y == 0);
    int sbx = f->width - S(10), sby = f->height - S(20);
    flow_tray_msg(WM_LBUTTONDOWN, 0, MAKELPARAM(sbx, sby));
    int sb_drag = f->dragging == TRAY_HIT_SCROLLBAR && f->scroll_y == f->scroll_max;
    flow_tray_msg(WM_MOUSEMOVE, 0, MAKELPARAM(sbx, S(6)));
    int sb_top = f->scroll_y == 0;
    flow_tray_msg(WM_LBUTTONUP, 0, MAKELPARAM(sbx, S(6)));
    FSTEP("tray", 7, "scrollbar track click jumps to end, drag up returns to top",
          sb_drag && sb_top && f->dragging == 0 && f->scroll_y == 0);
    flow_tray_init();
    flow_tray_msg(WM_CAPTURECHANGED, 0, (LPARAM)g_fx_main_hwnd);
    FSTEP("tray", 8, "capture loss closes armed flyout", g_flow_flyout.done == 1);
    g_fake_ddc_fail = 1;
    refresh_all(g_fx_main_hwnd);
    flow_tray_init();
    int sets = g_fake_vcp_set_calls;
    POINT rp = flow_rect_center(&f->rc_reset);
    flow_tray_click(flow_rect_center(&f->rc_hw_track[0]));
    flow_tray_click(rp);
    flow_tray_msg(WM_MOUSEWHEEL, MAKEWPARAM(0, 120), MAKELPARAM(flow_tray_x(0, 50), flow_tray_y(0)));
    FSTEP("tray", 9, "no-response flyout: sliders/reset disabled, mutating input blocked",
          !f->hw_supported[0] && !f->hw_supported[1] && !f->hw_enabled[0] &&
          !f->hw_enabled[1] && !f->reset_on && !f->confirm_reset &&
          f->dragging == 0 && g_fake_vcp_set_calls == sets &&
          strstr(f->status, "No DDC") != NULL);
    g_fake_ddc_fail = 0;
    g_fake_open_fail = 1;
    open_monitor(0);
    refresh_all(g_fx_main_hwnd);
    flow_tray_init();
    FSTEP("tray", 10, "open-fail flyout shows error, controls disabled",
          !f->hw_supported[0] && !f->hw_enabled[0] && !f->reset_on &&
          strstr(f->status, "could not") != NULL);
    g_fake_open_fail = 0;
    open_monitor(0);
    refresh_all(g_fx_main_hwnd);
    flow_tray_init();
    FSTEP("tray", 11, "recovered flyout: sliders enabled, reset on, Ready",
          f->hw_supported[0] && f->hw_supported[1] && f->hw_enabled[0] &&
          f->hw_enabled[1] && f->reset_on && strcmp(f->status, "Ready") == 0);
    return 0;
fail:
    return 1;
}

/* ---- flow 9: Settings device check + update state machine (fake transport) ---- */
typedef struct {
    const char *json;
    const char *content;
    const char *sidecar_override;
    int setup_calls;
    int portable_calls;
    int downloads;
} FX_UPD;

static char g_fx_upd_sha[65];

static int fx_upd_get_text(void *ctx, const char *url, char **out, size_t *out_len,
                           char *err, size_t errsz)
{
    FX_UPD *f = (FX_UPD *)ctx;
    size_t n;
    char *copy;
    (void)url;
    if (!f || !f->json) {
        if (err && errsz) lstrcpynA(err, "fake http disabled", (int)errsz);
        return 0;
    }
    n = strlen(f->json);
    copy = (char *)malloc(n + 1);
    if (!copy)
        return 0;
    memcpy(copy, f->json, n + 1);
    *out = copy;
    if (out_len)
        *out_len = n;
    return 1;
}

static int fx_upd_download(void *ctx, const char *url, const char *dest,
                           void (*progress)(void *pc, int percent), void *pc,
                           volatile LONG *cancel, char *err, size_t errsz)
{
    FX_UPD *f = (FX_UPD *)ctx;
    const char *data;
    HANDLE h;
    DWORD wrote = 0;
    (void)cancel;
    if (!f) {
        if (err && errsz) lstrcpynA(err, "fake download disabled", (int)errsz);
        return 0;
    }
    f->downloads++;
    if (progress) {
        progress(pc, 0);
        progress(pc, 50);
        progress(pc, 100);
    }
    if (strstr(url, ".sha256") != NULL)
        data = f->sidecar_override ? f->sidecar_override : g_fx_upd_sha;
    else
        data = f->content ? f->content : "flow-package";
    h = CreateFileA(dest, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        if (err && errsz) lstrcpynA(err, "fake download cannot write", (int)errsz);
        return 0;
    }
    WriteFile(h, data, (DWORD)strlen(data), &wrote, NULL);
    CloseHandle(h);
    return 1;
}

static int fx_upd_setup(void *ctx, const char *setup_path, char *err, size_t errsz)
{
    FX_UPD *f = (FX_UPD *)ctx;
    (void)setup_path;
    (void)err;
    (void)errsz;
    if (f)
        f->setup_calls++;
    return 1;
}

static int fx_upd_portable(void *ctx, const char *zip_path, char *err, size_t errsz)
{
    FX_UPD *f = (FX_UPD *)ctx;
    (void)zip_path;
    (void)err;
    (void)errsz;
    if (f)
        f->portable_calls++;
    return 1;
}

static void flow_upd_backend(UPDATER_BACKEND *b, FX_UPD *f)
{
    memset(b, 0, sizeof(*b));
    b->ctx = f;
    b->http_get_text = fx_upd_get_text;
    b->http_download = fx_upd_download;
    b->sha256_file = NULL;
    b->run_setup = fx_upd_setup;
    b->install_portable = fx_upd_portable;
}

static int fx_upd_sha_file(const char *path, char out[65])
{
    char err[UPDATER_ERROR_MAX];
    return updater_real_backend()->sha256_file(NULL, path, out, err, sizeof(err));
}

static int fx_upd_hash_text(const char *text, char out[65])
{
    char temp[MAX_PATH], path[MAX_PATH * 2];
    HANDLE h;
    DWORD wrote = 0;
    DWORD n = GetTempPathA(sizeof(temp), temp);
    int ok = 0;
    if (n == 0 || n >= sizeof(temp))
        return 0;
    wsprintfA(path, "%sLightMonitor-flow-sha-%lu.bin", temp,
              (unsigned long)GetCurrentProcessId());
    h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        WriteFile(h, text, (DWORD)strlen(text), &wrote, NULL);
        CloseHandle(h);
        ok = fx_upd_sha_file(path, out);
    }
    DeleteFileA(path);
    return ok;
}

static int fx_upd_real_sha(void *ctx, const char *path, char out[65], char *err, size_t errsz)
{
    (void)ctx;
    return updater_real_backend()->sha256_file(NULL, path, out, err, errsz);
}

static void flow_settings_reset(void)
{
    memset(&g_settings, 0, sizeof(g_settings));
    g_settings.progress = -1;
    settings_set_version();
    lstrcpynA(g_settings.status, "Not checked yet", sizeof(g_settings.status));
    lstrcpynA(g_settings.detail, "Click Check for updates to query GitHub releases.",
              sizeof(g_settings.detail));
    settings_refresh_device_check();
}

static RECT *flow_settings_rect(int action)
{
    if (action == SET_ACT_REFRESH) return &g_settings.rc_refresh;
    if (action == SET_ACT_UPDATE) return &g_settings.rc_update;
    if (action == SET_ACT_STARTUP) return &g_settings.rc_toggle[0];
    if (action == SET_ACT_DESKTOP) return &g_settings.rc_toggle[1];
    if (action == SET_ACT_STARTMENU) return &g_settings.rc_toggle[2];
    if (action == SET_ACT_REPO) return &g_settings.rc_repo;
    return &g_settings.rc_refresh;
}

static int flow_settings_hover(int action)
{
    RECT *r = flow_settings_rect(action);
    POINT p;
    settings_layout(&g_settings, S(UI_SETTINGS_W), S(UI_SETTINGS_H));
    p.x = (r->left + r->right) / 2;
    p.y = (r->top + r->bottom) / 2;
    g_settings.hover_action = SET_ACT_NONE;
    settings_wnd_proc(g_fx_settings_hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(p.x, p.y));
    return g_settings.hover_action;
}

static int flow_settings_click(int action)
{
    RECT *r = flow_settings_rect(action);
    POINT p;
    int hovered = flow_settings_hover(action);
    settings_layout(&g_settings, S(UI_SETTINGS_W), S(UI_SETTINGS_H));
    p.x = (r->left + r->right) / 2;
    p.y = (r->top + r->bottom) / 2;
    settings_wnd_proc(g_fx_settings_hwnd, WM_LBUTTONDOWN, 1, MAKELPARAM(p.x, p.y));
    settings_wnd_proc(g_fx_settings_hwnd, WM_LBUTTONUP, 0, MAKELPARAM(p.x, p.y));
    return hovered;
}

static int flow_settings_updater(const char *outdir, const char *flow)
{
    static const char *kSetupJson =
        "{\"tag_name\":\"v9.9.9\",\"assets\":["
        "{\"name\":\"LightMonitor-v9.9.9-win64-setup.exe\",\"browser_download_url\":\"https://example/LightMonitor-setup.exe\",\"size\":100},"
        "{\"name\":\"LightMonitor-v9.9.9-win64-setup.exe.sha256\",\"browser_download_url\":\"https://example/LightMonitor-setup.exe.sha256\",\"size\":64}"
        "]}";
    static const char *kPortableJson =
        "{\"tag_name\":\"v9.9.9\",\"assets\":["
        "{\"name\":\"LightMonitor-v9.9.9-win64.zip\",\"browser_download_url\":\"https://example/LightMonitor.zip\",\"size\":100},"
        "{\"name\":\"LightMonitor-v9.9.9-win64.zip.sha256\",\"browser_download_url\":\"https://example/LightMonitor.zip.sha256\",\"size\":64}"
        "]}";
    FX_UPD f;
    UPDATER_BACKEND b;
    char updir[MAX_PATH * 2];
    int hovered;

    memset(&f, 0, sizeof(f));
    memset(&b, 0, sizeof(b));
    flow_settings_reset();
    FSTEP("settings", 1, "device check ready: 2 fake monitors, DDC VCP probe OK, standard user",
          g_settings.device_bad == 0 &&
          strstr(g_settings.device_summary, "Ready") != NULL &&
          strstr(g_settings.device_value[0], "2 detected") != NULL &&
          strstr(g_settings.device_value[1], "Responding") != NULL &&
          g_settings.device_severity[1] == 2 &&
          strstr(g_settings.device_value[3], "no administrator") != NULL);
    g_fake_ddc_fail = 1;
    hovered = flow_settings_click(SET_ACT_REFRESH);
    FSTEP("settings", 2, "Refresh check reruns DDC probe: no response + repair hint",
          hovered == SET_ACT_REFRESH && g_settings.device_bad == 1 &&
          g_settings.device_severity[1] == 0 &&
          strstr(g_settings.device_summary, "Needs attention") != NULL &&
          strstr(g_settings.device_hint, "DDC/CI") != NULL);
    g_fake_ddc_fail = 0;
    flow_settings_click(SET_ACT_REFRESH);
    if (g_settings.device_bad != 0 || !fx_upd_hash_text("flow-update-binary", g_fx_upd_sha))
        goto fail;
    f.json = kSetupJson;
    f.content = "flow-update-binary";
    flow_upd_backend(&b, &f);
    b.sha256_file = fx_upd_real_sha;
    update_test_set_backend(&b);
    flow_settings_reset();
    hovered = flow_settings_click(SET_ACT_UPDATE);
    FSTEP("settings", 3, "Check for updates -> v9.9.9 available with SHA-256 sidecar",
          hovered == SET_ACT_UPDATE && g_settings.state == SET_UPD_AVAILABLE &&
          g_settings.update_available == 1 &&
          strstr(g_settings.status, "Update available: v9.9.9") != NULL &&
          strstr(g_settings.detail, "SHA-256") != NULL &&
          settings_action_enabled(&g_settings, SET_ACT_UPDATE) == 1 &&
          strcmp(settings_update_label(&g_settings), "Download & install") == 0);
    hovered = flow_settings_click(SET_ACT_UPDATE);
    FSTEP("settings", 4, "Download & install: download -> SHA-256 verify -> run setup",
          hovered == SET_ACT_UPDATE && g_settings.state == SET_UPD_DONE &&
          strcmp(g_settings.status, "Update installed.") == 0 &&
          f.setup_calls == 1 && f.portable_calls == 0 && f.downloads == 2);

    flow_settings_reset();
    f.setup_calls = f.portable_calls = f.downloads = 0;
    f.sidecar_override =
        "0000000000000000000000000000000000000000000000000000000000000000  setup.exe";
    flow_settings_click(SET_ACT_UPDATE);
    flow_settings_click(SET_ACT_UPDATE);
    FSTEP("settings", 5, "SHA-256 mismatch blocks setup and reports verification error",
          g_settings.state == SET_UPD_ERROR &&
          strstr(g_settings.detail, "SHA-256") != NULL &&
          f.setup_calls == 0 && f.portable_calls == 0);
    f.sidecar_override = NULL;

    flow_settings_reset();
    f.json = kPortableJson;
    f.setup_calls = f.portable_calls = f.downloads = 0;
    flow_settings_click(SET_ACT_UPDATE);
    int portable_available = g_settings.state == SET_UPD_AVAILABLE &&
                             g_settings.release.has_setup == 0;
    flow_settings_click(SET_ACT_UPDATE);
    FSTEP("settings", 6, "Portable-only release falls back to portable installer",
          portable_available && g_settings.state == SET_UPD_DONE &&
          f.portable_calls == 1 && f.setup_calls == 0);

    flow_settings_reset();
    g_settings.state = SET_UPD_DOWNLOADING;
    g_settings.progress = 40;
    g_settings.busy = 1;
    g_settings.update_available = 1;
    g_settings.release.has_setup = 1;
    lstrcpynA(g_settings.release.setup_url, "https://example/setup.exe",
              sizeof(g_settings.release.setup_url));
    lstrcpynA(g_settings.release.setup_sha_url, "https://example/setup.exe.sha256",
              sizeof(g_settings.release.setup_sha_url));
    InterlockedExchange(&g_update_cancel, 0);
    hovered = flow_settings_click(SET_ACT_UPDATE);
    FSTEP("settings", 7, "Single update button becomes Cancel and requests cancellation",
          hovered == SET_ACT_UPDATE && g_settings.cancel_requested == 1 &&
          InterlockedCompareExchange(&g_update_cancel, 0, 0) == 1 &&
          strcmp(g_settings.status, "Canceling download...") == 0);
    g_settings.busy = 0;
    InterlockedExchange(&g_update_cancel, 0);

    update_test_set_backend(NULL);
    flow_settings_reset();
    flow_settings_click(SET_ACT_UPDATE);
    FSTEP("settings", 8, "DEV real backend blocks update check without network access",
          updater_dev_mode() == 1 && g_settings.state == SET_UPD_ERROR &&
          (strstr(g_settings.detail, "DEV") != NULL ||
           strstr(g_settings.detail, "disabled") != NULL));
    FSTEP("settings", 9, "Update button right edge matches Refresh inset and stays anchored across states",
          settings_update_geometry_ok(S(UI_SETTINGS_W)));
    {
        int h1 = flow_settings_click(SET_ACT_STARTUP);
        int h2 = flow_settings_click(SET_ACT_DESKTOP);
        int h3 = flow_settings_click(SET_ACT_STARTMENU);
        FSTEP("settings", 10, "General toggles switch in memory (DEV wall, Run/shortcuts untouched)",
              h1 == SET_ACT_STARTUP && startup_is_enabled() &&
              h2 == SET_ACT_DESKTOP && !shortcut_is_enabled(SHORTCUT_DESKTOP) &&
              h3 == SET_ACT_STARTMENU && !shortcut_is_enabled(SHORTCUT_STARTMENU) &&
              g_dev_shortcut[0] == 0 && g_dev_shortcut[1] == 0);
        int l1 = flow_settings_click(SET_ACT_REPO);
        FSTEP("settings", 11, "About product GitHub button is clickable but blocked in DEV",
              l1 == SET_ACT_REPO);
    }
    if (settings_update_dir(updir, sizeof(updir))) {
        settings_clean_updates_dir(updir);
        RemoveDirectoryA(updir);
    }
    return 0;
fail:
    update_test_set_backend(NULL);
    InterlockedExchange(&g_update_cancel, 0);
    return 1;
}

typedef struct {
    const char *name;
    int (*fn)(const char *, const char *);
} FLOW_DEF;
static const FLOW_DEF kFlows[] = {
    { "main-hw",              flow_main_hw },
    { "main-preset-input",    flow_main_preset_input },
    { "main-software",        flow_main_software },
    { "main-monitor-startup", flow_main_monitor_startup },
    { "main-states",          flow_main_states },
    { "tray-gestures",        flow_tray_gestures },
    { "tray-reset-rows",      flow_tray_reset_rows },
    { "tray-scroll-states",   flow_tray_scroll_states },
    { "settings-updater",     flow_settings_updater },
};

static int run_flow_one(const char *root, const char *flow, const char *variant,
                        int dark, int dpi)
{
    char outdir[1024], line[768];
    FILE *fd;
    size_t i;
    int fail = 1;

    wsprintfA(outdir, "%s\\%s", root, variant);
    make_dirs(outdir);
    lstrcpynA(g_flow_variant, variant, sizeof(g_flow_variant));
    wsprintfA(g_flow_log_path, "%s\\%s.log", outdir, flow);
    remove(g_flow_log_path);
    g_flow_step_count = 0;
    g_flow_failed_step = 0;
    g_flow_fail_why[0] = '\0';

    if (!flow_setup(dark, dpi)) {
        printf("FLOW_FAIL %s %s setup\n", variant, flow);
        return 1;
    }
    for (i = 0; i < sizeof(kFlows) / sizeof(kFlows[0]); ++i) {
        if (strcmp(kFlows[i].name, flow) == 0) {
            fail = kFlows[i].fn(outdir, flow);
            break;
        }
    }
    if (i == sizeof(kFlows) / sizeof(kFlows[0])) {
        printf("FLOW_FAIL %s unknown flow %s\n", variant, flow);
        return 1;
    }
    if (fail)
        wsprintfA(line, "FLOW %s %s FAIL steps=%d at=%02d why=%s\n", flow, variant,
                  g_flow_step_count, g_flow_failed_step,
                  g_flow_fail_why[0] ? g_flow_fail_why : "flow");
    else
        wsprintfA(line, "FLOW %s %s PASS steps=%d\n", flow, variant,
                  g_flow_step_count);
    fd = fopen(g_flow_log_path, "a");
    if (fd) {
        fputs(line, fd);
        fclose(fd);
    }
    printf("%s", line);
    return fail;
}

static int spawn_flow_one(const char *root, const char *flow, const char *variant,
                          int dark, int dpi)
{
    char exe[MAX_PATH], cmd[4096];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    if (!GetModuleFileNameA(NULL, exe, sizeof(exe)))
        return 1;
    wsprintfA(cmd, "\"%s\" --flow-one \"%s\" %s %s %d %d", exe, root, flow, variant,
              dark, dpi);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        printf("FLOW_FAIL spawn %s/%s err=%lu\n", variant, flow, GetLastError());
        return 1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0 ? 0 : 1;
}

static int flows_run_all(const char *root, const char *only, const char *variant_arg)
{
    static const struct { const char *name; int dark, dpi; } variants[] = {
        { "light-96", 0, 96 }, { "dark-96", 1, 96 },
        { "light-144", 0, 144 }, { "dark-144", 1, 144 },
    };
    int runs = 0, failures = 0, matched_flow = 0;
    const int all = variant_arg && strcmp(variant_arg, "all") == 0;
    const char *def_variant = variant_arg ? variant_arg : "light-96";
    int variant_known = 0;

    for (size_t v = 0; v < sizeof(variants) / sizeof(variants[0]); ++v)
        if (strcmp(variants[v].name, def_variant) == 0)
            variant_known = 1;
    if (!all && !variant_known) {
        printf("FLOW_FAIL unknown variant %s\n", def_variant);
        return 1;
    }
    make_dirs(root);
    for (size_t fi = 0; fi < sizeof(kFlows) / sizeof(kFlows[0]); ++fi) {
        if (only && strcmp(kFlows[fi].name, only) != 0)
            continue;
        matched_flow = 1;
        for (size_t v = 0; v < sizeof(variants) / sizeof(variants[0]); ++v) {
            if (!all && strcmp(variants[v].name, def_variant) != 0)
                continue;
            ++runs;
            if (spawn_flow_one(root, kFlows[fi].name, variants[v].name,
                               variants[v].dark, variants[v].dpi) != 0)
                ++failures;
        }
    }
    if (!matched_flow) {
        printf("FLOW_FAIL unknown flow %s\n", only ? only : "");
        return 1;
    }
    printf("FLOWS_DONE runs=%d failures=%d variant=%s\n", runs, failures,
           all ? "all" : def_variant);
    printf("FLOWS_NOT_COVERED native combo dropdown lists, MessageBox dialogs, "
           "real tray icon/context menu, window chrome/placement/OS input, "
           "show_tray_flyout positioning, LightLink bus, real DDC/CI hardware, "
           "real Magnification desktop color effect, real WinHTTP/GitHub download, "
           "real UAC/setup/portable installer execution\n");
    return failures == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    p_real_RegGetValueA = (PFN_RealRegGetValueA)(void (*)(void))RegGetValueA;
    if (argc >= 3 && strcmp(argv[1], "--render-one") == 0) {
        if (argc < 7)
            return 1;
        return run_one(argv[2], argv[3], argv[4], atoi(argv[5]), atoi(argv[6]));
    }
    if (argc >= 3 && strcmp(argv[1], "--render") == 0) {
        const char *only = argc >= 4 ? argv[3] : NULL;
        int full = 0;
        if (only && strcmp(only, "all") == 0) { only = NULL; full = 1; }
        return run_all(argv[2], only, full);
    }
    if (argc >= 6 && strcmp(argv[1], "--flow-one") == 0)
        return run_flow_one(argv[2], argv[3], argv[4], atoi(argv[5]), atoi(argv[6]));
    if (argc >= 3 && strcmp(argv[1], "--flows") == 0)
        return flows_run_all(argv[2], argc >= 4 && *argv[3] ? argv[3] : NULL,
                             argc >= 5 ? argv[4] : NULL);
    printf("usage: test_render.exe --render <out_dir> [main|tray]\n"
           "       test_render.exe --flows <out_dir> [flow] [light-96|dark-96|light-144|dark-144|all]\n"
           "       test_render.exe --flow-one <out_dir> <flow> <variant> <dark> <dpi>\n");
    return 1;
}

