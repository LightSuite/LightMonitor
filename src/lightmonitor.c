/*
 * lightmonitor.c - minimal Win32 GUI for DDC/CI (VESA MCCS) monitor control.
 *
 * Same DDC layer as lightmonitor-cli.c, wrapped in sliders. Build:
 *
 *     scripts\build.bat
 *
 * The monitor must have "DDC/CI" enabled in its own OSD menu.
 */

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

#include "app_version.h"
#include "updater.h"
#include "lightlink.h"

#define MAX_PHYS_MONITORS 16
#define MAX_DISPLAY_MONITORS 16
#define DESC_LEN 128
#define APP_ICON_ID 1

/* Both windows use the native compact fixed-frame caption (no WS_THICKFRAME) so
 * title-bar height and caption button metrics match at every DPI. */
#define LM_WINDOW_STYLE_COMMON (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU)
#define LM_MAIN_WINDOW_STYLE (LM_WINDOW_STYLE_COMMON | WS_MINIMIZEBOX | WS_CLIPCHILDREN)
#define LM_SETTINGS_WINDOW_STYLE LM_WINDOW_STYLE_COMMON

/* Segoe Fluent Icons glyphs (identical code points in Segoe MDL2 Assets). */
#define GLYPH_MONITOR      L"\uE7F4"
#define GLYPH_REFRESH      L"\uE72C"
#define GLYPH_OPEN         L"\uE8A7"
#define GLYPH_CHEVRON_DOWN L"\uE70D"
#define GLYPH_CHEVRON_RIGHT L"\uE76C"
#define GLYPH_CHECK_MARK   L"\uE73E"
#define GLYPH_WARNING      L"\uE7BA"

typedef struct {
    HANDLE handle;
    WCHAR  desc[DESC_LEN];
} PHYS_MON;

typedef struct {
    HMONITOR hmon;
    int      index;
    char     name[DESC_LEN];
} MON_INFO;

typedef BOOL (WINAPI *PFN_EnumMonitors)(HDC, LPCRECT, MONITORENUMPROC, LPARAM);
typedef BOOL (WINAPI *PFN_GetCount)(HMONITOR, LPDWORD);
typedef BOOL (WINAPI *PFN_GetPhys)(HMONITOR, DWORD, PHYS_MON *);
typedef BOOL (WINAPI *PFN_Destroy)(DWORD, PHYS_MON *);
typedef BOOL (WINAPI *PFN_GetVcp)(HANDLE, BYTE, LPVOID, LPDWORD, LPDWORD);
typedef BOOL (WINAPI *PFN_SetVcp)(HANDLE, BYTE, DWORD);
typedef BOOL (WINAPI *PFN_CapsLen)(HANDLE, LPDWORD);
typedef BOOL (WINAPI *PFN_CapsReply)(HANDLE, LPSTR, DWORD);

static PFN_EnumMonitors pEnumMonitors;
static PFN_GetCount     pGetCount;
static PFN_GetPhys      pGetPhys;
static PFN_Destroy      pDestroy;
static PFN_GetVcp       pGetVcp;
static PFN_SetVcp       pSetVcp;
static PFN_CapsLen      pCapsLen;
static PFN_CapsReply    pCapsReply;

enum {
    ID_BRIGHT = 101,
    ID_CONTRAST,
    ID_RED,
    ID_GREEN,
    ID_BLUE,
    ID_PRESET,
    ID_INPUT,
    ID_REFRESH,
    ID_QUIT,
    ID_STARTUP = 111,
    ID_MONITOR = 112,
    ID_SW_TEMP = 120,
    ID_SW_BRIGHT,
    ID_SW_HUE,
    ID_SW_CONTRAST,
    ID_SW_SAT,
    ID_SW_RESET = 130,
    ID_HEAD_MON = 140,
    ID_HEAD_DRV,
    ID_TRAY_SHOW_MINI = 150,
    ID_TRAY_STARTUP = 152,
    ID_TRAY_SETTINGS = 151,
    ID_SETTINGS = 160,
    ID_LBL_MON = 170,
    ID_LBL_PRESET,
    ID_LBL_INPUT,
    ID_LBL_HW_BASE = 180,
    ID_LBL_SW_BASE = 190,
    ID_STATUS = 201,
    ID_VALUE_BASE = 301,
    TIMER_APPLY = 1,
    TIMER_TRAY_CLICK = 3,
    TIMER_LINK = 6,
    WM_TRAYICON = WM_APP + 1,
    WM_APP_QUIT = WM_APP + 2,
    WM_APP_SHOW = WM_APP + 3
};

typedef struct {
    int         id;
    BYTE        code;
    const char *label;
} SLIDER;

static const SLIDER sliders[] = {
    { ID_BRIGHT,   0x10, "Brightness" },
    { ID_CONTRAST, 0x12, "Contrast"   },
    { ID_RED,      0x16, "Red gain"   },
    { ID_GREEN,    0x18, "Green gain" },
    { ID_BLUE,     0x1A, "Blue gain"  },
};
#define SLIDER_COUNT ((int)(sizeof(sliders) / sizeof(sliders[0])))

enum { SW_TEMP, SW_BRIGHT, SW_HUE, SW_CONTRAST, SW_SAT, SW_COUNT };

static const struct { const char *name; DWORD value; } presets[] = {
    { "6500 K", 5 }, { "7500 K", 6 }, { "9300 K", 8 }, { "User 1", 11 },
};
static const struct { const char *name; DWORD value; } inputs[] = {
    { "HDMI-1", 17 }, { "VGA", 1 },
};

static char           g_monitor_name[DESC_LEN];

/* DEV sandbox identity (same binary, isolated names): resolved first in
   WinMain from the exe name (-DEV.) or --dev, before any mutex, class,
   registry or --service handling. kAppKey is a variable for this seam. */
static int            g_dev;
static const char    *kProdAppKey = "Software\\LightMonitor";
static const char    *kDevAppKey  = "Software\\LightMonitor-DEV";
static const char    *kAppKey = "Software\\LightMonitor";

/* A path whose file name carries the -DEV. marker (LightMonitor-DEV.exe). */
static int dev_path_is_dev(const char *path)
{
    char up[1024];
    DWORD i;
    if (!path)
        return 0;
    lstrcpynA(up, path, sizeof(up));
    for (i = 0; up[i]; i++)
        up[i] = (char)toupper((unsigned char)up[i]);
    return strstr(up, "-DEV.") != NULL;
}

/* Whole-token match so --developer never enables DEV. */
static int dev_cmdline_has_flag(const char *cmdline, const char *flag)
{
    const char *p;
    size_t n;
    if (!cmdline || !flag || !*flag)
        return 0;
    n = strlen(flag);
    for (p = cmdline; (p = strstr(p, flag)) != NULL; p += n) {
        const int start_ok = p == cmdline || p[-1] == ' ' || p[-1] == '\t';
        const int end_ok = p[n] == '\0' || p[n] == ' ' || p[n] == '\t';
        if (start_ok && end_ok)
            return 1;
    }
    return 0;
}

/* A renamed copy (LightMonitor-DEV.exe) runs in dev mode even without --dev. */
static int dev_exe_name_is_dev(void)
{
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, path, sizeof(path));
    if (n == 0 || n >= sizeof(path))
        return 0;
    return dev_path_is_dev(path);
}

static const char *dev_ui_mutex(void)
{
    return g_dev ? "Local\\LightMonitor-DEV.UI" : "Local\\LightMonitor.UI";
}

static const char *dev_color_service_mutex(void)
{
    return g_dev ? "Local\\LightMonitor-DEV.ColorService"
                 : "Local\\LightMonitor.ColorService";
}

static const char *dev_main_class(void)
{
    return g_dev ? "LightMonitorWindow-DEV" : "LightMonitorWindow";
}

static const char *dev_tray_flyout_class(void)
{
    return g_dev ? "LightMonitorTrayFlyout-DEV" : "LightMonitorTrayFlyout";
}

static const char *dev_tray_menu_class(void)
{
    return g_dev ? "LightMonitorTrayMenu-DEV" : "LightMonitorTrayMenu";
}

static const char *dev_settings_class(void)
{
    return g_dev ? "LightMonitorSettings-DEV" : "LightMonitorSettings";
}

static const char *dev_settings_title(void)
{
    return g_dev ? "LightMonitor Settings (DEV)" : "LightMonitor Settings";
}

static const char *dev_app_name(void)
{
    return g_dev ? "LightMonitor v" LIGHTMONITOR_VERSION_ANSI " (DEV)" : "LightMonitor";
}

/* Prod sets no explicit AppUserModelID (unchanged behavior); DEV gets its own. */
static const wchar_t *dev_aumid(void)
{
    return g_dev ? L"LightSuite.LightMonitor-DEV" : NULL;
}

static void make_main_title(char *buf, int size)
{
    (void)size;
    wsprintfA(buf, g_dev ? "LightMonitor - %s (DEV)" : "LightMonitor - %s",
              g_monitor_name[0] ? g_monitor_name : "Monitor");
}

/* Fail-closed check run before any AUMID/mutex/class/registry use: the
   resolved DEV identity must be fully distinct from the installed app, and
   the prod identity must carry no DEV marker. */
static int dev_identity_valid(void)
{
    char title[160], saved[DESC_LEN];
    lstrcpynA(saved, g_monitor_name, sizeof(saved));
    g_monitor_name[0] = '\0';
    make_main_title(title, sizeof(title));
    lstrcpynA(g_monitor_name, saved, sizeof(saved));
    if (g_dev) {
        return kAppKey && strcmp(kAppKey, kDevAppKey) == 0 &&
               strstr(dev_ui_mutex(), "-DEV") && strstr(dev_color_service_mutex(), "-DEV") &&
               strstr(dev_main_class(), "-DEV") && strstr(dev_tray_flyout_class(), "-DEV") &&
               strstr(dev_tray_menu_class(), "-DEV") &&
               dev_aumid() && wcsstr(dev_aumid(), L"-DEV") &&
               strstr(dev_app_name(), "(DEV)") && strstr(title, "(DEV)");
    }
    return strcmp(kAppKey, kProdAppKey) == 0 &&
           strcmp(dev_ui_mutex(), "Local\\LightMonitor.UI") == 0 &&
           strcmp(dev_color_service_mutex(), "Local\\LightMonitor.ColorService") == 0 &&
           strcmp(dev_main_class(), "LightMonitorWindow") == 0 &&
           strcmp(dev_tray_flyout_class(), "LightMonitorTrayFlyout") == 0 &&
           strcmp(dev_tray_menu_class(), "LightMonitorTrayMenu") == 0 &&
           dev_aumid() == NULL && strcmp(dev_app_name(), "LightMonitor") == 0 &&
           strncmp(title, "LightMonitor - ", 15) == 0 && strstr(title, "(DEV)") == NULL;
}

static int dev_apply_identity(int dev)
{
    g_dev = dev ? 1 : 0;
    kAppKey = g_dev ? kDevAppKey : kProdAppKey;
    updater_set_dev_mode(g_dev);
    return dev_identity_valid();
}
static MON_INFO       g_mon_infos[MAX_DISPLAY_MONITORS];
static int            g_mon_info_count;
static int            g_selected_mon;
static HANDLE         g_monitor;
static int            g_mon_ok;
static PHYS_MON      *g_mon_array;
static DWORD          g_mon_array_count;
static int            g_ddc_ok;
static int            g_caps_known;
static BYTE           g_vcp_supported[256];
static int            g_slider_supported[SLIDER_COUNT];
static int            g_preset_supported;
static int            g_input_supported;
static HWND           g_trackbars[SLIDER_COUNT];
static HWND           g_values[SLIDER_COUNT];
static HWND           g_status;
static int            g_dirty[SLIDER_COUNT];
static HWND           g_main;
static NOTIFYICONDATAA g_nid;
static int            g_tray_added;
static int            g_silent; /* --silent startup: no window, no tray until show_window */
static UINT           g_msg_taskbar_created;
static DWORD          g_last_tray_dblclick_tick;
static POINT          g_tray_click_pt;
static HICON          g_icon_big;
static HICON          g_icon_small;

/* ---------------- Windows 11 look (visual only) ------------------------ */

typedef struct {
    COLORREF bg, card, border, text, text2, accent, on_accent;
    COLORREF control, hover, pressed, track, thumb;
    /* LightAPO-aligned semantic tokens shared by Settings/update/diagnostics. */
    COLORREF card_border, control_border, control_hover, control_pressed;
    COLORREF good, warn, bad;
    /* Paint-derived tokens (no raw RGB() in paint code). */
    COLORREF thumb_edge, accent_hover;
    /* Win11 custom popup menu surface tokens. */
    COLORREF menu_text, menu_bg, menu_border, menu_hover, menu_sep;
    COLORREF menu_disabled, menu_shortcut, menu_check;
} THEME;

/* Shared layout metrics (logical 96-DPI px), aligned with LightAPO pages. */
enum {
    /* Settings window polish: 16 px window margins/card padding, 12 px card gap. */
    UI_SETTINGS_PAD = 16,
    UI_CARD_X = UI_SETTINGS_PAD,
    UI_CARD_RADIUS = 8,
    UI_CONTROL_RADIUS = 4,
    UI_BUTTON_H = 32,
    UI_CARD_INSET = UI_SETTINGS_PAD,
    /* Card rhythm: main uses UI_CARD_PAD_Y=12, Settings uses UI_SETTINGS_CARD_PAD_Y=16. */
    UI_CARD_PAD_Y = 12,
    UI_SETTINGS_CARD_PAD_Y = UI_SETTINGS_PAD,
    UI_CARD_GAP = 12,
    UI_TITLE_ROW_H = 32,
    UI_TITLE_GAP = 8,
    UI_LINE_GAP = 4,
    UI_HEADER_Y = UI_SETTINGS_PAD,
    UI_HEADER_TITLE_H = 28,
    UI_HEADER_SUB_H = 16,
    UI_HEADER_TEXT_GAP = 2,
    UI_BODY_LINE_H = 22,
    UI_SMALL_LINE_H = 16,
    UI_ROW_H = 24,
    UI_PROGRESS_GAP = 8,
    UI_PROGRESS_H = 6,
    UI_BUTTON_CARD_INSET = 16,
    UI_BUTTON_RIGHT_INSET = UI_CARD_X + UI_BUTTON_CARD_INSET,
    UI_BUTTON_PAD_X = 16,
    UI_TITLE_BUTTON_GAP = 8,
    UI_SETTINGS_BUTTON_MIN_W = 120,
    UI_HEADER_CONTENT_H = UI_HEADER_TITLE_H + UI_HEADER_TEXT_GAP + UI_HEADER_SUB_H,
    UI_HEADER_CARD_H = UI_SETTINGS_CARD_PAD_Y * 2 + UI_HEADER_CONTENT_H,
    UI_TOGGLE_W = 40,
    UI_TOGGLE_H = 20,
    UI_SETTING_ROW_H = 32,
    UI_DEVICE_CARD_H = UI_SETTINGS_CARD_PAD_Y * 2 + UI_TITLE_ROW_H + UI_TITLE_GAP +
                       UI_BODY_LINE_H + UI_LINE_GAP + 4 * UI_ROW_H + UI_LINE_GAP +
                       UI_SMALL_LINE_H,
    UI_GENERAL_CARD_H = UI_SETTINGS_CARD_PAD_Y * 2 + UI_TITLE_ROW_H + UI_TITLE_GAP +
                        3 * UI_SETTING_ROW_H,
    UI_ABOUT_CARD_H = UI_SETTINGS_CARD_PAD_Y * 2 + UI_TITLE_ROW_H + UI_TITLE_GAP +
                      UI_BODY_LINE_H + UI_LINE_GAP + UI_SMALL_LINE_H + UI_LINE_GAP +
                      UI_BUTTON_H,
    UI_UPDATE_CARD_H = UI_SETTINGS_CARD_PAD_Y * 2 + UI_TITLE_ROW_H + UI_TITLE_GAP +
                       UI_BODY_LINE_H + UI_LINE_GAP + UI_SMALL_LINE_H,
    UI_UPDATE_CARD_PROGRESS_H = UI_UPDATE_CARD_H + UI_PROGRESS_GAP + UI_PROGRESS_H,
    UI_SETTINGS_W = 560,
    UI_SETTINGS_H = UI_HEADER_Y + UI_HEADER_CARD_H + UI_CARD_GAP + UI_DEVICE_CARD_H +
                    UI_CARD_GAP + UI_GENERAL_CARD_H + UI_CARD_GAP +
                    UI_UPDATE_CARD_PROGRESS_H + UI_CARD_GAP + UI_ABOUT_CARD_H +
                    UI_SETTINGS_PAD,
    /* Main-window rhythm shares card padding/gap/title-row tokens with Settings. */
    UI_MAIN_CARD_X = 12,
    UI_MAIN_CARD_INSET_X = 16,
    UI_MAIN_W = 420,
    UI_MAIN_FIELD_H = 26,
    UI_MAIN_LABEL_W = 130,
    UI_MAIN_CONTROL_OFFSET_X = 144,
    UI_MAIN_VALUE_W = 50,
    UI_MAIN_TRACK_INSET_X = 12,
    UI_MAIN_LABEL_H = 20,
    UI_MAIN_LABEL_CONTROL_GAP = 2,
    UI_MAIN_TRACK_H = 22,
    UI_MAIN_SLIDER_GAP = 4,
    UI_MAIN_SLIDER_ROW_H = UI_MAIN_LABEL_H + UI_MAIN_LABEL_CONTROL_GAP + UI_MAIN_TRACK_H,
    UI_MAIN_SLIDERS_H = SLIDER_COUNT * UI_MAIN_SLIDER_ROW_H +
                        (SLIDER_COUNT - 1) * UI_MAIN_SLIDER_GAP,
    UI_MAIN_SW_SLIDERS_H = SW_COUNT * UI_MAIN_SLIDER_ROW_H +
                           (SW_COUNT - 1) * UI_MAIN_SLIDER_GAP,
    UI_MAIN_GROUP_GAP = 8,
    UI_MAIN_STATUS_H = 18,
    UI_MAIN_HW_CARD_H = UI_CARD_PAD_Y * 2 + UI_TITLE_ROW_H + UI_TITLE_GAP + UI_MAIN_FIELD_H +
                        UI_MAIN_GROUP_GAP + UI_MAIN_SLIDERS_H + UI_MAIN_GROUP_GAP +
                        UI_MAIN_FIELD_H + UI_MAIN_GROUP_GAP + UI_MAIN_FIELD_H,
    UI_MAIN_SW_CARD_H = UI_CARD_PAD_Y * 2 + UI_TITLE_ROW_H + UI_TITLE_GAP +
                        UI_MAIN_SW_SLIDERS_H,
    UI_MAIN_FOOTER_CARD_H = UI_CARD_PAD_Y * 2 + UI_BUTTON_H + UI_LINE_GAP + UI_MAIN_STATUS_H,
    UI_MAIN_H = UI_CARD_GAP + UI_MAIN_HW_CARD_H + UI_CARD_GAP + UI_MAIN_SW_CARD_H +
                UI_CARD_GAP + UI_MAIN_FOOTER_CARD_H + UI_CARD_GAP,
    UI_MAIN_COMBO_DROPDOWN_H = 220,
    UI_MAIN_COMBO_ITEM_H = 32,
    UI_MAIN_THUMB_LEN = 20,
    UI_MAIN_SETTINGS_BUTTON_W = 88,
    UI_MAIN_RESET_BUTTON_W = 66,
    UI_MAIN_REFRESH_BUTTON_W = 120,
    UI_MAIN_STARTUP_W = 244,
    /* Tray flyout metrics shared by tray_flyout_layout and tray_flyout_paint. */
    TRAY_W = 324,
    TRAY_PAD = 14,
    TRAY_CPAD = 12,
    TRAY_TILE = 32,
    TRAY_ROW_H = 38
};

static THEME   T;
static int     g_dark;
static int     g_dpi = 96;
static int     g_monitor_dpi = 96;
static HFONT   g_font, g_font_strong, g_font_small, g_font_icon, g_font_icon_small;
static HFONT   g_font_header, g_font_small_ui, g_font_small_strong;
static HBRUSH  g_bg_brush, g_card_brush;
static WNDPROC g_track_proc, g_combo_proc, g_button_proc;

static int startup_is_enabled(void);
static int shortcut_set_enabled(int which, int enable);
static int shortcut_is_enabled(int which);
static void settings_open(HWND owner);
static void sync_ui_scale(HWND anchor, int monitor_dpi, const RECT *suggested, int recenter);
static COLORREF mix_color(COLORREF a, COLORREF b, double t);
static int ui_button_width(HFONT font, const char *label, int min_logical_w);

static int S(int v) { return MulDiv(v, g_dpi, 96); }

/* Main-window geometry computed once from shared card rhythm tokens; paint,
 * native-control placement and harness assertions all read this layout. */
typedef struct {
    RECT card_hw, card_sw, card_footer;
    RECT head_hw, btn_settings;
    RECT lbl_mon, combo_mon;
    RECT hw_label[SLIDER_COUNT], hw_value[SLIDER_COUNT], hw_track[SLIDER_COUNT];
    RECT lbl_preset, combo_preset;
    RECT lbl_input, combo_input;
    RECT head_sw, btn_sw_reset;
    RECT sw_label[SW_COUNT], sw_value[SW_COUNT], sw_track[SW_COUNT];
    RECT btn_startup, btn_refresh, status;
} MAIN_LAYOUT;

/* Resolution-aware UI scale: 1080p work area (1040 px) is the 96 DPI design
 * baseline; grow with screen resolution above Windows scaling, then clamp so
 * the caption plus logical content height fits 96% of the work area. */
static int resolve_ui_dpi(int monitor_dpi, int work_w, int work_h, int logical_w, int logical_h)
{
    if (monitor_dpi <= 0)
        monitor_dpi = 96;
    if (work_w <= 0 || work_h <= 0 || logical_w <= 0 || logical_h <= 0)
        return monitor_dpi;
    double mdpi = (double)monitor_dpi;
    double res_dpi = 96.0 * (double)work_h / 1040.0;
    double dpi = res_dpi > mdpi ? res_dpi : mdpi;
    double caption = 48.0 * mdpi / 96.0;
    double max_content = (double)work_h * 0.96 - caption;
    double fit = 96.0 * max_content / (double)logical_h;
    if (fit > 0.0 && fit < dpi)
        dpi = fit;
    if (dpi < 48.0) dpi = 48.0;
    if (dpi > 240.0) dpi = 240.0;
    {
        int out = (int)floor(dpi + 0.5);
        return out > 1 ? out : 1;
    }
}

static void dpi_enable(void)
{
    typedef BOOL (WINAPI *PFN_SetCtx)(HANDLE);
    typedef BOOL (WINAPI *PFN_SetAware)(void);
    HMODULE user = GetModuleHandleA("user32.dll");
    if (user) {
        PFN_SetCtx fn = (PFN_SetCtx)(void (*)(void))GetProcAddress(user, "SetProcessDpiAwarenessContext");
        if (fn && fn((HANDLE)(INT_PTR)-4)) /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */
            return;
        {
            PFN_SetAware aware = (PFN_SetAware)(void (*)(void))GetProcAddress(user, "SetProcessDPIAware");
            if (aware) {
                aware();
                return;
            }
        }
    }
    SetProcessDPIAware();
}

static void load_theme_mode(int force_dark)
{
    DWORD light = 1, size = sizeof(light);
    RegGetValueA(HKEY_CURRENT_USER,
                 "Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 "AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &size);
    g_dark = force_dark >= 0 ? force_dark : (light == 0);

    if (g_dark) {
        THEME d = { RGB(32,32,32), RGB(43,43,43), RGB(58,58,58), RGB(255,255,255),
                    RGB(196,196,196), RGB(96,205,255), RGB(0,0,0), RGB(55,55,55),
                    RGB(62,62,62), RGB(50,50,50), RGB(110,110,110), RGB(69,69,69),
                    RGB(29,29,29), RGB(72,72,72), RGB(61,61,61), RGB(50,50,50),
                    RGB(108,203,95), RGB(252,225,0), RGB(255,153,164), 0, 0,
                    0, 0, 0, 0, 0, 0, 0, 0 };
        T = d;
    } else {
        THEME l = { RGB(243,243,243), RGB(251,251,251), RGB(229,229,229), RGB(26,26,26),
                    RGB(96,96,96), RGB(0,95,184), RGB(255,255,255), RGB(255,255,255),
                    RGB(246,246,246), RGB(240,240,240), RGB(150,150,150), RGB(255,255,255),
                    RGB(229,229,229), RGB(210,210,210), RGB(246,246,246), RGB(240,240,240),
                    RGB(15,123,15), RGB(157,93,0), RGB(196,43,28), 0, 0,
                    0, 0, 0, 0, 0, 0, 0, 0 };
        T = l;
    }

    BYTE pal[32];
    DWORD bytes = sizeof(pal);
    if (RegGetValueA(HKEY_CURRENT_USER,
                     "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
                     "AccentPalette", RRF_RT_REG_BINARY, NULL, pal, &bytes) == ERROR_SUCCESS &&
        bytes == sizeof(pal)) {
        const BYTE *c = pal + (g_dark ? 1 : 4) * 4;
        T.accent = RGB(c[0], c[1], c[2]);
    }

    /* Semantic colors keep their meaning while picking up the Windows accent. */
    T.good = mix_color(T.good, T.accent, 0.20);
    T.warn = mix_color(T.warn, T.accent, 0.20);
    T.bad = mix_color(T.bad, T.accent, 0.20);
    T.thumb_edge = g_dark ? T.border : RGB(204, 204, 204);
    T.accent_hover = mix_color(T.accent, RGB(255, 255, 255), 0.14);

    if (g_dark) {
        /* Win11 dark popup: flat ~#2C2C2C surface, subtle 1 px border, accent checks. */
        T.menu_text = RGB(242, 242, 242);
        T.menu_bg = mix_color(RGB(44, 44, 44), T.accent, 0.015);
        T.menu_border = mix_color(mix_color(T.menu_bg, T.menu_text, 0.07), T.accent, 0.01);
        T.menu_hover = mix_color(RGB(62, 64, 67), T.accent, 0.12);
        T.menu_sep = mix_color(T.menu_bg, T.menu_text, 0.085);
        T.menu_disabled = RGB(124, 124, 124);
        T.menu_shortcut = RGB(160, 160, 160);
        T.menu_check = T.accent;
    } else {
        /* Win11 light popup: near-white flat surface, hairline border, accent-tinted hover. */
        T.menu_text = RGB(26, 26, 26);
        T.menu_bg = mix_color(RGB(250, 250, 250), T.accent, 0.01);
        T.menu_border = mix_color(mix_color(T.menu_bg, T.menu_text, 0.085), T.accent, 0.01);
        T.menu_hover = mix_color(RGB(240, 240, 240), T.accent, 0.10);
        T.menu_sep = mix_color(T.menu_bg, T.menu_text, 0.085);
        T.menu_disabled = RGB(160, 160, 160);
        T.menu_shortcut = RGB(96, 96, 96);
        T.menu_check = T.accent;
    }

    if (g_bg_brush) DeleteObject(g_bg_brush);
    if (g_card_brush) DeleteObject(g_card_brush);
    g_bg_brush = CreateSolidBrush(T.bg);
    g_card_brush = CreateSolidBrush(T.card);
}

static void load_theme(void) { load_theme_mode(-1); }

/* Returns 1 if Windows accepted the attribute. */
static int dwm_set(HWND hwnd, DWORD attr, DWORD value)
{
    typedef HRESULT (WINAPI *PFN)(HWND, DWORD, LPCVOID, DWORD);
    static PFN fn;
    if (!fn) {
        HMODULE m = LoadLibraryA("dwmapi.dll");
        if (m)
            fn = (PFN)(void (*)(void))GetProcAddress(m, "DwmSetWindowAttribute");
    }
    return fn && fn(hwnd, attr, &value, sizeof(value)) == 0;
}

static void dark_control(HWND hwnd)
{
    typedef HRESULT (WINAPI *PFN)(HWND, LPCWSTR, LPCWSTR);
    HMODULE m = LoadLibraryA("uxtheme.dll");
    PFN fn = m ? (PFN)(void (*)(void))GetProcAddress(m, "SetWindowTheme") : NULL;
    if (fn)
        fn(hwnd, g_dark ? L"DarkMode_CFD" : L"CFD", NULL);
}

static HFONT make_font_weight(int px, int weight, const char *face)
{
    HFONT f = CreateFontA(-S(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                          DEFAULT_PITCH, face);
    HDC dc = GetDC(NULL);
    HGDIOBJ old = SelectObject(dc, f);
    char actual[LF_FACESIZE] = "";
    GetTextFaceA(dc, LF_FACESIZE, actual);
    SelectObject(dc, old);
    ReleaseDC(NULL, dc);
    if (lstrcmpiA(actual, face) != 0) { /* Windows 10 */
        DeleteObject(f);
        f = CreateFontA(-S(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                        DEFAULT_PITCH, "Segoe UI");
    }
    return f;
}

static HFONT make_font(int px, const char *face)
{
    return make_font_weight(px, FW_NORMAL, face);
}

/* Icon face resolution: Windows 11 Segoe Fluent Icons, Windows 10 Segoe MDL2
 * Assets, then the setup UI's symbol fallbacks. Pure seam (probe injected). */
static const char *resolve_icon_face(int (*available)(const char *face))
{
    static const char *const kIconFaces[] = {
        "Segoe Fluent Icons", "Segoe MDL2 Assets", "Segoe UI Symbol"
    };
    size_t i;
    for (i = 0; i < sizeof(kIconFaces) / sizeof(kIconFaces[0]); i++)
        if (available && available(kIconFaces[i]))
            return kIconFaces[i];
    return "Segoe UI";
}

static int font_face_available(const char *face)
{
    HFONT f = CreateFontA(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                          DEFAULT_PITCH, face);
    char actual[LF_FACESIZE] = "";
    HDC dc;
    HGDIOBJ old;
    if (!f)
        return 0;
    dc = GetDC(NULL);
    old = SelectObject(dc, f);
    GetTextFaceA(dc, LF_FACESIZE, actual);
    SelectObject(dc, old);
    ReleaseDC(NULL, dc);
    DeleteObject(f);
    return lstrcmpiA(actual, face) == 0;
}

/* Centralized typography roles: 20 display header, 14 body/title/button,
 * 12 small and 11 small/small-strong plus 16/12 icon roles. */
static void destroy_app_fonts(void)
{
    HFONT *all[] = { &g_font, &g_font_strong, &g_font_small, &g_font_icon, &g_font_icon_small,
                     &g_font_header, &g_font_small_ui, &g_font_small_strong };
    size_t i;
    for (i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        if (*all[i]) {
            DeleteObject(*all[i]);
            *all[i] = NULL;
        }
    }
}

static void create_app_fonts(void)
{
    const char *icon_face = resolve_icon_face(font_face_available);
    destroy_app_fonts();
    g_font = make_font(14, "Segoe UI Variable Text");
    g_font_strong = make_font_weight(14, FW_SEMIBOLD, "Segoe UI Variable Text");
    g_font_small = make_font(12, "Segoe UI Variable Small");
    g_font_icon = make_font_weight(16, FW_NORMAL, icon_face);
    g_font_icon_small = make_font_weight(12, FW_NORMAL, icon_face);
    g_font_header = make_font_weight(20, FW_SEMIBOLD, "Segoe UI Variable Display");
    g_font_small_ui = make_font_weight(11, FW_NORMAL, "Segoe UI Variable Small");
    g_font_small_strong = make_font_weight(11, FW_SEMIBOLD, "Segoe UI Variable Small");
}

/* Off-screen surface with direct pixel access, for flicker-free smooth shapes.
   Note: canvas_begin creates a fresh DC+DIB per paint on purpose. Caching
   one CANVAS per window would need an HWND-keyed slot map plus destroy
   cleanup across the subclassed trackbar/combo paints, the WM_DRAWITEM
   owner-draw paints and the tray flyout; that plumbing is invasive
   relative to the paint cost, so round_fill got the cheap win instead
   (pure-interior spans below) and the per-paint allocation stays. */
typedef struct {
    HDC     target, dc;
    HBITMAP bmp;
    HGDIOBJ old;
    DWORD  *px;
    int     w, h;
} CANVAS;

static int canvas_begin(CANVAS *c, HDC target, int w, int h, COLORREF bg)
{
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    if (w <= 0 || h <= 0)
        return 0;
    c->target = target;
    c->w = w;
    c->h = h;
    c->dc = CreateCompatibleDC(target);
    c->bmp = CreateDIBSection(target, &bi, DIB_RGB_COLORS, (void **)&c->px, NULL, 0);
    if (!c->bmp) {
        DeleteDC(c->dc);
        return 0;
    }
    c->old = SelectObject(c->dc, c->bmp);
    DWORD v = (GetRValue(bg) << 16) | (GetGValue(bg) << 8) | GetBValue(bg);
    for (int i = 0; i < w * h; i++)
        c->px[i] = v;
    return 1;
}

static void canvas_end(CANVAS *c, int x, int y)
{
    BitBlt(c->target, x, y, c->w, c->h, c->dc, 0, 0, SRCCOPY);
    SelectObject(c->dc, c->old);
    DeleteObject(c->bmp);
    DeleteDC(c->dc);
}

/* Anti-aliased rounded rectangle (4x4 samples on the corner pixels).
   Pixels outside the four corner squares have cover 16 and blend to
   exactly `col`, so interior spans are stored directly; only corner
   pixels pay for coverage sampling and blending (byte-identical). */
static void round_fill(CANVAS *c, int l, int t, int r, int b, int rad, COLORREF col)
{
    if (r <= l || b <= t)
        return;
    if (rad > (r - l) / 2) rad = (r - l) / 2;
    if (rad > (b - t) / 2) rad = (b - t) / 2;
    if (rad < 0) rad = 0;
    GdiFlush();
    const DWORD colv = ((DWORD)GetRValue(col) << 16) | ((DWORD)GetGValue(col) << 8) |
                       (DWORD)GetBValue(col);
    const int x0 = l < 0 ? 0 : l, x1 = r < c->w ? r : c->w;
    const int y0 = t < 0 ? 0 : t, y1 = b < c->h ? b : c->h;
    const int red = GetRValue(col), green = GetGValue(col), blue = GetBValue(col);
    for (int y = y0; y < y1; y++) {
        DWORD *row = c->px + y * c->w;
        const int corner_row = rad > 0 && (y < t + rad || y >= b - rad);
        if (!corner_row) {
            for (int x = x0; x < x1; x++)
                row[x] = colv;
            continue;
        }
        const int cy = y < t + rad ? t + rad : b - rad;
        /* Left segment = left corner square; right segment starts after
           it, so clamped radii can never blend a pixel twice. */
        int left_end = l + rad;
        if (left_end < x0) left_end = x0;
        if (left_end > x1) left_end = x1;
        int right_start = r - rad;
        if (right_start < left_end) right_start = left_end;
        if (right_start > x1) right_start = x1;
        for (int x = x0; x < left_end; x++) {
            int cover = 0;
            for (int i = 0; i < 4; i++)
                for (int j = 0; j < 4; j++) {
                    double dx = x + (i + 0.5) / 4 - (l + rad), dy = y + (j + 0.5) / 4 - cy;
                    cover += dx * dx + dy * dy <= (double)rad * rad;
                }
            DWORD o = row[x];
            int R = (red * cover + (int)((o >> 16) & 255) * (16 - cover)) / 16;
            int G = (green * cover + (int)((o >> 8) & 255) * (16 - cover)) / 16;
            int B = (blue * cover + (int)(o & 255) * (16 - cover)) / 16;
            row[x] = ((DWORD)R << 16) | ((DWORD)G << 8) | (DWORD)B;
        }
        for (int x = left_end; x < right_start; x++)
            row[x] = colv;
        for (int x = right_start; x < x1; x++) {
            int cover = 0;
            for (int i = 0; i < 4; i++)
                for (int j = 0; j < 4; j++) {
                    double dx = x + (i + 0.5) / 4 - (r - rad), dy = y + (j + 0.5) / 4 - cy;
                    cover += dx * dx + dy * dy <= (double)rad * rad;
                }
            DWORD o = row[x];
            int R = (red * cover + (int)((o >> 16) & 255) * (16 - cover)) / 16;
            int G = (green * cover + (int)((o >> 8) & 255) * (16 - cover)) / 16;
            int B = (blue * cover + (int)(o & 255) * (16 - cover)) / 16;
            row[x] = ((DWORD)R << 16) | ((DWORD)G << 8) | (DWORD)B;
        }
    }
}

static void boxed(CANVAS *c, int l, int t, int r, int b, int rad, COLORREF fill, COLORREF edge)
{
    round_fill(c, l, t, r, b, rad, edge);
    round_fill(c, l + 1, t + 1, r - 1, b - 1, rad - 1, fill);
}

static void canvas_text_font(CANVAS *c, HFONT font, const char *s, RECT rc, UINT fmt,
                             COLORREF color)
{
    HGDIOBJ old = SelectObject(c->dc, font ? font : g_font);
    SetBkMode(c->dc, TRANSPARENT);
    SetTextColor(c->dc, color);
    DrawTextA(c->dc, s, -1, &rc, fmt | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SelectObject(c->dc, old);
}

/* Shared plain-button and card primitives used by Settings and the main
 * Settings button: LightAPO radii, control colors and the canonical app
 * button font (g_font, same as every main-window button). */
static void ui_draw_button(CANVAS *c, RECT r, const char *label, int enabled, int pressed, int hot,
                           int focused)
{
    COLORREF fill = !enabled ? T.control
                             : (pressed && hot ? T.control_pressed
                                               : hot ? T.control_hover : T.control);
    COLORREF edge = focused ? T.accent : T.control_border;
    boxed(c, r.left, r.top, r.right, r.bottom, S(UI_CONTROL_RADIUS), fill, edge);
    canvas_text_font(c, g_font, label, r, DT_CENTER, enabled ? T.text : T.text2);
}

static void ui_draw_card(CANVAS *c, int l, int t, int r, int b)
{
    boxed(c, l, t, r, b, S(UI_CARD_RADIUS), T.card, T.card_border);
}

static void canvas_text(CANVAS *c, const char *s, RECT rc, UINT fmt, COLORREF color)
{
    canvas_text_font(c, g_font, s, rc, fmt, color);
}

static void canvas_text_w(CANVAS *c, HFONT font, const wchar_t *s, RECT rc, UINT fmt,
                           COLORREF color)
{
    HGDIOBJ old = SelectObject(c->dc, font ? font : g_font);
    SetBkMode(c->dc, TRANSPARENT);
    SetTextColor(c->dc, color);
    DrawTextW(c->dc, s, -1, &rc, fmt | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SelectObject(c->dc, old);
}

static COLORREF mix_color(COLORREF a, COLORREF b, double t)
{
    int r = (int)(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t + 0.5);
    int g = (int)(GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t + 0.5);
    int bl = (int)(GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t + 0.5);
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (bl < 0) bl = 0; else if (bl > 255) bl = 255;
    return RGB(r, g, bl);
}

static int focus_visible(HWND hwnd)
{
    return GetFocus() == hwnd && !(SendMessageA(hwnd, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
}

static void track_hover(HWND hwnd, UINT msg)
{
    if (msg == WM_MOUSEMOVE && !GetPropA(hwnd, "hot")) {
        TRACKMOUSEEVENT e = { sizeof(e), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&e);
        SetPropA(hwnd, "hot", (HANDLE)1);
        InvalidateRect(hwnd, NULL, FALSE);
    } else if (msg == WM_MOUSELEAVE) {
        RemovePropA(hwnd, "hot");
        InvalidateRect(hwnd, NULL, FALSE);
    } else if (msg == WM_NCDESTROY) {
        RemovePropA(hwnd, "hot");
        RemovePropA(hwnd, "wheel_accum");
    }
}

/* Trackbar painting, split out so the tests render harness can drive the
   real paint code with fake geometry (no HWND, no hardware). The window
   procedure below only gathers thumb/channel/state from the live control. */
static void paint_trackbar(HDC target, int ox, int oy, int w, int h, RECT th, RECT ch,
                           int enabled, int hot, int pressed, int focused)
{
    CANVAS c;
    if (canvas_begin(&c, target, w, h, T.card)) {
        int on = enabled;
        int x = (th.left + th.right) / 2, y = (th.top + th.bottom) / 2;
        COLORREF accent = on ? T.accent : T.track;
        round_fill(&c, ch.left, y - S(2), ch.right, y + S(2), S(2), on ? T.track : T.border);
        round_fill(&c, ch.left, y - S(2), x, y + S(2), S(2), accent);
        int o = S(10);
        int in = pressed ? S(4) : (hot ? S(7) : S(6));
        COLORREF edge = focused ? T.text : T.thumb_edge;
        boxed(&c, x - o, y - o, x + o, y + o, o, T.thumb, edge);
        round_fill(&c, x - in, y - in, x + in, y + in, in, accent);
        canvas_end(&c, ox, oy);
    }
}

static LRESULT CALLBACK track_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_MOUSEWHEEL) {
        if (!IsWindowEnabled(hwnd))
            return 0;
        int wheel = GET_WHEEL_DELTA_WPARAM(wp);
        if (wheel == 0)
            return 0;
        /* Per-control accumulator: partial wheel notches from one trackbar
           must never leak into the next control's step. */
        INT_PTR accum = (INT_PTR)GetPropA(hwnd, "wheel_accum");
        if (accum != 0 && ((accum > 0) != (wheel > 0)))
            accum = 0;
        accum += wheel;
        int steps = (int)(accum / WHEEL_DELTA);
        accum -= steps * WHEEL_DELTA;
        if (accum)
            SetPropA(hwnd, "wheel_accum", (HANDLE)accum);
        else
            RemovePropA(hwnd, "wheel_accum");
        if (steps == 0)
            return 0;
        int line = (int)SendMessageA(hwnd, TBM_GETLINESIZE, 0, 0);
        if (line <= 0)
            line = 1;
        int lo = (int)SendMessageA(hwnd, TBM_GETRANGEMIN, 0, 0);
        int hi = (int)SendMessageA(hwnd, TBM_GETRANGEMAX, 0, 0);
        int pos = (int)SendMessageA(hwnd, TBM_GETPOS, 0, 0);
        int target = pos + steps * line;
        if (target < lo) target = lo;
        if (target > hi) target = hi;
        if (target != pos) {
            SendMessageA(hwnd, TBM_SETPOS, TRUE, (LPARAM)target);
            HWND parent = GetParent(hwnd);
            if (parent)
                SendMessageA(parent, WM_HSCROLL, 0, (LPARAM)hwnd);
        }
        return 0;
    }
    track_hover(hwnd, msg);
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        RECT rc, th, ch;
        InvalidateRect(hwnd, NULL, FALSE); /* always repaint the whole control */
        HDC dc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        SendMessageA(hwnd, TBM_GETTHUMBRECT, 0, (LPARAM)&th);
        SendMessageA(hwnd, TBM_GETCHANNELRECT, 0, (LPARAM)&ch);
        paint_trackbar(dc, 0, 0, rc.right, rc.bottom, th, ch, IsWindowEnabled(hwnd),
                       GetPropA(hwnd, "hot") != NULL, GetCapture() == hwnd,
                       focus_visible(hwnd));
        EndPaint(hwnd, &ps);
        return 0;
    }
    LRESULT r = CallWindowProcA(g_track_proc, hwnd, msg, wp, lp);
    if (msg == TBM_SETPOS || msg == WM_ENABLE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
        msg == WM_KEYDOWN || msg == WM_SETFOCUS || msg == WM_KILLFOCUS)
        InvalidateRect(hwnd, NULL, FALSE);
    return r;
}

/* Combo-box face painting (see paint_trackbar for why this is split out). */
static void paint_combo_box(HDC target, int ox, int oy, int w, int h, const char *text,
                            int enabled, int hot, int focused)
{
    CANVAS c;
    if (canvas_begin(&c, target, w, h, T.card)) {
        COLORREF fill = enabled ? (hot ? T.hover : T.control) : T.border;
        COLORREF edge = enabled ? (focused ? T.accent : T.border) : T.track;
        boxed(&c, 0, 0, w, h, S(5), fill, edge);
        RECT tr = { S(11), 0, w - S(30), h };
        canvas_text(&c, text, tr, DT_LEFT | DT_END_ELLIPSIS,
                    enabled ? T.text : T.text2);
        canvas_text_w(&c, g_font_icon_small, GLYPH_CHEVRON_DOWN,
                      (RECT){ w - S(28), 0, w - S(4), h }, DT_CENTER, T.text2);
        canvas_end(&c, ox, oy);
    }
}

static LRESULT CALLBACK combo_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    track_hover(hwnd, msg);
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        RECT rc;
        char text[64] = "";
        HDC dc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        {
            int sel = (int)SendMessageA(hwnd, CB_GETCURSEL, 0, 0);
            if (sel >= 0)
                SendMessageA(hwnd, CB_GETLBTEXT, sel, (LPARAM)text);
        }
        paint_combo_box(dc, 0, 0, rc.right, rc.bottom, text, IsWindowEnabled(hwnd),
                        GetPropA(hwnd, "hot") != NULL, focus_visible(hwnd));
        EndPaint(hwnd, &ps);
        return 0;
    }
    LRESULT r = CallWindowProcA(g_combo_proc, hwnd, msg, wp, lp);
    if (msg == CB_SETCURSEL || msg == WM_KEYDOWN || msg == WM_MOUSEWHEEL ||
        msg == WM_COMMAND || msg == WM_SETFOCUS || msg == WM_KILLFOCUS ||
        msg == WM_ENABLE)
        InvalidateRect(hwnd, NULL, FALSE);
    return r;
}

static LRESULT CALLBACK button_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    track_hover(hwnd, msg);
    if (msg == WM_ERASEBKGND)
        return 1;
    LRESULT r = CallWindowProcA(g_button_proc, hwnd, msg, wp, lp);
    if (msg == WM_ENABLE)
        InvalidateRect(hwnd, NULL, FALSE);
    return r;
}

static WNDPROC subclass(HWND hwnd, WNDPROC proc)
{
    return (WNDPROC)SetWindowLongPtrA(hwnd, GWLP_WNDPROC, (LONG_PTR)proc);
}

static void apply_window_theme(HWND hwnd)
{
    dwm_set(hwnd, 20, (DWORD)g_dark); /* dark title bar */
    dwm_set(hwnd, 35, T.bg);          /* caption color  */
    dwm_set(hwnd, 36, T.text);        /* caption text   */
}

static void main_compute_layout(int w, MAIN_LAYOUT *L)
{
    const int card_l = S(UI_MAIN_CARD_X);
    const int card_r = w - card_l;
    const int content_l = card_l + S(UI_MAIN_CARD_INSET_X);
    const int content_r = card_r - S(UI_MAIN_CARD_INSET_X);
    const int btn_r = card_r - S(UI_BUTTON_CARD_INSET);
    const int pad_y = S(UI_CARD_PAD_Y);
    const int title_h = S(UI_TITLE_ROW_H);
    const int field_h = S(UI_MAIN_FIELD_H);
    const int label_h = S(UI_MAIN_LABEL_H);
    const int track_top_off = S(UI_MAIN_LABEL_H + UI_MAIN_LABEL_CONTROL_GAP);
    const int track_w = card_r - card_l - 2 * S(UI_MAIN_TRACK_INSET_X);
    const int slider_stride = S(UI_MAIN_SLIDER_ROW_H + UI_MAIN_SLIDER_GAP);
    const int group_gap = S(UI_MAIN_GROUP_GAP);
    const int settings_w = ui_button_width(g_font, "Settings", UI_MAIN_SETTINGS_BUTTON_W);
    const int reset_w = ui_button_width(g_font, "Reset", UI_MAIN_RESET_BUTTON_W);
    const int top = S(UI_CARD_GAP);
    int y, i;

    L->card_hw = (RECT){ card_l, top, card_r, top + S(UI_MAIN_HW_CARD_H) };
    L->card_sw = (RECT){ card_l, L->card_hw.bottom + S(UI_CARD_GAP), card_r,
                         L->card_hw.bottom + S(UI_CARD_GAP) + S(UI_MAIN_SW_CARD_H) };
    L->card_footer = (RECT){ card_l, L->card_sw.bottom + S(UI_CARD_GAP), card_r,
                             L->card_sw.bottom + S(UI_CARD_GAP) + S(UI_MAIN_FOOTER_CARD_H) };

    y = L->card_hw.top + pad_y;
    L->head_hw = (RECT){ content_l, y, btn_r - settings_w - S(UI_TITLE_BUTTON_GAP),
                         y + title_h };
    L->btn_settings = (RECT){ btn_r - settings_w, y, btn_r, y + title_h };
    y += title_h + S(UI_TITLE_GAP);
    L->lbl_mon = (RECT){ content_l, y, content_l + S(UI_MAIN_LABEL_W), y + field_h };
    L->combo_mon = (RECT){ content_l + S(UI_MAIN_CONTROL_OFFSET_X), y, content_r, y + field_h };
    y += field_h + group_gap;
    for (i = 0; i < SLIDER_COUNT; i++) {
        int row = y + i * slider_stride;
        L->hw_label[i] = (RECT){ content_l, row, content_l + S(200), row + label_h };
        L->hw_value[i] = (RECT){ content_r - S(UI_MAIN_VALUE_W), row, content_r, row + label_h };
        L->hw_track[i] = (RECT){ card_l + S(UI_MAIN_TRACK_INSET_X), row + track_top_off,
                                 card_l + S(UI_MAIN_TRACK_INSET_X) + track_w,
                                 row + track_top_off + S(UI_MAIN_TRACK_H) };
    }
    y += S(UI_MAIN_SLIDERS_H) + group_gap;
    L->lbl_preset = (RECT){ content_l, y, content_l + S(UI_MAIN_LABEL_W), y + field_h };
    L->combo_preset = (RECT){ content_l + S(UI_MAIN_CONTROL_OFFSET_X), y, content_r,
                              y + field_h };
    y += field_h + group_gap;
    L->lbl_input = (RECT){ content_l, y, content_l + S(UI_MAIN_LABEL_W), y + field_h };
    L->combo_input = (RECT){ content_l + S(UI_MAIN_CONTROL_OFFSET_X), y, content_r,
                             y + field_h };

    y = L->card_sw.top + pad_y;
    L->head_sw = (RECT){ content_l, y, btn_r - reset_w - S(UI_TITLE_BUTTON_GAP), y + title_h };
    L->btn_sw_reset = (RECT){ btn_r - reset_w, y, btn_r, y + title_h };
    y += title_h + S(UI_TITLE_GAP);
    for (i = 0; i < SW_COUNT; i++) {
        int row = y + i * slider_stride;
        L->sw_label[i] = (RECT){ content_l, row, content_l + S(200), row + label_h };
        L->sw_value[i] = (RECT){ content_r - S(UI_MAIN_VALUE_W), row, content_r, row + label_h };
        L->sw_track[i] = (RECT){ card_l + S(UI_MAIN_TRACK_INSET_X), row + track_top_off,
                                 card_l + S(UI_MAIN_TRACK_INSET_X) + track_w,
                                 row + track_top_off + S(UI_MAIN_TRACK_H) };
    }

    y = L->card_footer.top + pad_y;
    L->btn_startup = (RECT){ content_l, y, content_l + S(UI_MAIN_STARTUP_W), y + S(UI_BUTTON_H) };
    L->btn_refresh = (RECT){ content_r - S(UI_MAIN_REFRESH_BUTTON_W), y, content_r,
                             y + S(UI_BUTTON_H) };
    y += S(UI_BUTTON_H) + S(UI_LINE_GAP);
    L->status = (RECT){ content_l, y, content_r, y + S(UI_MAIN_STATUS_H) };
}

/* Main-window card painting (see paint_trackbar for why this is split out). */
static void paint_main_cards(HDC target, int w, int h)
{
    CANVAS c;
    if (canvas_begin(&c, target, w, h, T.bg)) {
        MAIN_LAYOUT L;
        main_compute_layout(w, &L);
        boxed(&c, L.card_hw.left, L.card_hw.top, L.card_hw.right, L.card_hw.bottom,
              S(UI_CARD_RADIUS), T.card, T.border);
        boxed(&c, L.card_sw.left, L.card_sw.top, L.card_sw.right, L.card_sw.bottom,
              S(UI_CARD_RADIUS), T.card, T.border);
        boxed(&c, L.card_footer.left, L.card_footer.top, L.card_footer.right,
              L.card_footer.bottom, S(UI_CARD_RADIUS), T.card, T.border);
        canvas_end(&c, 0, 0);
    }
}

/* Owner-drawn button painting for WM_DRAWITEM (see paint_trackbar); all
 * main-window buttons share ui_draw_button with Settings. */
static void paint_draw_ui_button(HDC target, int ox, int oy, int w, int h,
                                 const char *text, int enabled, int down, int hot,
                                 int focused)
{
    CANVAS c;
    if (canvas_begin(&c, target, w, h, T.card)) {
        ui_draw_button(&c, (RECT){ 0, 0, w, h }, text, enabled, down, hot, focused);
        canvas_end(&c, ox, oy);
    }
}

static void paint_draw_startup(HDC target, int ox, int oy, int w, int h, const char *text,
                               int checked, int hot, int focused)
{
    CANVAS c;
    int tw = S(UI_TOGGLE_W), th = S(UI_TOGGLE_H);
    int tx = w - tw - S(2), ty = (h - th) / 2;
    if (canvas_begin(&c, target, w, h, T.card)) {
        RECT tr = { 0, 0, tx - S(8), h };
        canvas_text(&c, text, tr, DT_LEFT | DT_VCENTER, T.text);
        round_fill(&c, tx, ty, tx + tw, ty + th, th / 2,
                   checked ? T.accent : (hot ? T.hover : T.control));
        if (focused)
            boxed(&c, tx - S(1), ty - S(1), tx + tw + S(1), ty + th + S(1), th / 2, T.card,
                  T.accent);
        {
            int k = th - S(4);
            int kx = checked ? tx + tw - S(2) - k : tx + S(2);
            round_fill(&c, kx, ty + S(2), kx + k, ty + S(2) + k, k / 2, T.on_accent);
        }
        canvas_end(&c, ox, oy);
    }
}

/* Shared standard on/off switch (40x20 logical, knob right when on). */
static void ui_draw_toggle(CANVAS *c, int x, int y, int on, int hot, int focused)
{
    int tw = S(UI_TOGGLE_W), th = S(UI_TOGGLE_H);
    round_fill(c, x, y, x + tw, y + th, th / 2, on ? T.accent : (hot ? T.hover : T.control));
    boxed(c, x, y, x + tw, y + th, th / 2, on ? T.accent : (focused ? T.accent : T.border),
          on ? T.accent : (focused ? T.accent : T.border));
    {
        int k = th - S(4);
        int kx = on ? x + tw - S(2) - k : x + S(2);
        round_fill(c, kx, y + S(2), kx + k, y + S(2) + k, k / 2,
                   on ? T.on_accent : T.text2);
    }
}

static void paint_draw_combo_item(HDC target, int ox, int oy, int w, int h, const char *text,
                                  int selected)
{
    CANVAS c;
    if (canvas_begin(&c, target, w, h, T.card)) {
        RECT r = { 0, 0, w, h };
        if (selected) {
            round_fill(&c, S(3), S(1), w - S(3), h - S(1), S(4), T.pressed);
            round_fill(&c, S(3), h / 4, S(6), h - h / 4, S(1), T.accent);
        }
        r.left = S(12);
        canvas_text(&c, text, r, DT_LEFT, T.text);
        canvas_end(&c, ox, oy);
    }
}

/* Messages shared by the main window. */
static int ui_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT *result)
{
    *result = 1;
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT rc;
        HDC dc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        paint_main_cards(dc, rc.right, rc.bottom);
        EndPaint(hwnd, &ps);
        *result = 0;
        return 1;
    }

    case WM_CTLCOLORSTATIC: {
        HWND ctl = (HWND)lp;
        int status = GetDlgCtrlID(ctl) == ID_STATUS ||
                     GetDlgCtrlID(ctl) == ID_HEAD_MON ||
                     GetDlgCtrlID(ctl) == ID_HEAD_DRV;
        SetTextColor((HDC)wp, (status || !IsWindowEnabled(ctl)) ? T.text2 : T.text);
        SetBkColor((HDC)wp, T.card);
        *result = (LRESULT)g_card_brush;
        return 1;
    }

    case WM_CTLCOLORLISTBOX:
        SetBkColor((HDC)wp, T.card);
        SetTextColor((HDC)wp, T.text);
        *result = (LRESULT)g_card_brush;
        return 1;

    case WM_DRAWITEM: {
        const DRAWITEMSTRUCT *d = (const DRAWITEMSTRUCT *)lp;
        int w = d->rcItem.right - d->rcItem.left, h = d->rcItem.bottom - d->rcItem.top;
        char text[64] = "";
        if (d->CtlType == ODT_BUTTON && d->CtlID == ID_STARTUP) {
            GetWindowTextA(d->hwndItem, text, sizeof(text));
            paint_draw_startup(d->hDC, d->rcItem.left, d->rcItem.top, w, h, text,
                               startup_is_enabled(),
                               GetPropA(d->hwndItem, "hot") != NULL,
                               focus_visible(d->hwndItem));
        } else if (d->CtlType == ODT_BUTTON) {
            GetWindowTextA(d->hwndItem, text, sizeof(text));
            paint_draw_ui_button(d->hDC, d->rcItem.left, d->rcItem.top, w, h, text,
                                 IsWindowEnabled(d->hwndItem),
                                 (d->itemState & ODS_SELECTED) != 0,
                                 GetPropA(d->hwndItem, "hot") != NULL,
                                 focus_visible(d->hwndItem));
        } else if (d->CtlType == ODT_COMBOBOX) {
            if (d->itemState & ODS_COMBOBOXEDIT) {
                InvalidateRect(d->hwndItem, NULL, FALSE);
                return 1;
            }
            if ((int)d->itemID >= 0)
                SendMessageA(d->hwndItem, CB_GETLBTEXT, d->itemID, (LPARAM)text);
            paint_draw_combo_item(d->hDC, d->rcItem.left, d->rcItem.top, w, h, text,
                                  (d->itemState & ODS_SELECTED) != 0);
        }
        return 1;
    }

    case WM_SETTINGCHANGE:
        load_theme();
        apply_window_theme(g_main);
        dark_control(GetDlgItem(g_main, ID_MONITOR));
        dark_control(GetDlgItem(g_main, ID_PRESET));
        dark_control(GetDlgItem(g_main, ID_INPUT));
        RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        *result = 0;
        return 1;
    }
    return 0;
}

static void caps_reset(void)
{
    g_caps_known = 0;
    memset(g_vcp_supported, 0, sizeof(g_vcp_supported));
    for (int i = 0; i < SLIDER_COUNT; i++)
        g_slider_supported[i] = 1;
    g_preset_supported = 1;
    g_input_supported = 1;
}

/* Parses the vcp(...) list from an MCCS capabilities string. Malformed or
   missing lists leave capabilities unknown, in which case all controls stay
   enabled and DDC/CI failures are reported per control. */
static void caps_parse(const char *s)
{
    if (!s)
        return;
    for (const char *p = s; *p; p++) {
        if ((p[0] == 'v' || p[0] == 'V') &&
            (p[1] == 'c' || p[1] == 'C') &&
            (p[2] == 'p' || p[2] == 'P') && p[3] == '(') {
            const char *q = p + 4;
            int depth = 1, any = 0;
            while (*q && depth > 0) {
                while (*q == ' ' || *q == '\t' || *q == ',' || *q == '\r' || *q == '\n')
                    q++;
                if (*q == '(') {
                    depth++;
                    q++;
                    continue;
                }
                if (*q == ')') {
                    depth--;
                    q++;
                    continue;
                }
                if (!*q)
                    break;
                if (depth == 1 && isxdigit((unsigned char)*q)) {
                    char *end = NULL;
                    unsigned long v = strtoul(q, &end, 16);
                    if (end > q) {
                        if (v <= 255) {
                            g_vcp_supported[v] = 1;
                            any = 1;
                        }
                        q = end;
                        continue;
                    }
                }
                while (*q && *q != ' ' && *q != '\t' && *q != ',' && *q != '(' &&
                       *q != ')' && *q != '\r' && *q != '\n')
                    q++;
            }
            if (depth == 0 && any) {
                g_caps_known = 1;
                for (int i = 0; i < SLIDER_COUNT; i++)
                    g_slider_supported[i] = g_vcp_supported[sliders[i].code] ? 1 : 0;
                g_preset_supported = g_vcp_supported[0x14] ? 1 : 0;
                g_input_supported = g_vcp_supported[0x60] ? 1 : 0;
            }
            return;
        }
    }
}

/* ---------------- DEV hardware wall (fake dxva2 backend) ----------------
   In DEV the p* table is filled with these fakes INSTEAD of the real dxva2
   pointers (installed by load_api before any LoadLibrary): vcp_set/vcp_get,
   enumeration and opening can then only ever reach this in-memory store,
   never a physical monitor - not even a read. Every p* consumer also checks
   g_dev against the fake pointer before calling, so a stale/real pointer is
   never dereferenced in DEV. Real-call counters stay 0 in DEV. */
static DWORD g_fake_vcp[256];
static DWORD g_fake_vcp_max[256];
static int   g_fake_vcp_set_calls;
static int   g_fake_vcp_get_calls;
static int   g_real_vcp_set_calls;
static int   g_real_vcp_get_calls;
static int   g_fake_ddc_fail;       /* all VCP reads/writes fail */
static int   g_fake_vcp_fail[256];  /* per-code VCP failure */
static int   g_fake_open_fail;      /* opening a physical monitor fails */
static int   g_dev_startup;         /* DEV in-memory startup toggle */
static int   g_dev_shortcut[2] = { 1, 1 }; /* DEV in-memory Desktop/Start Menu toggles */
#define FAKE_CAPS_DEFAULT "(capabilities) vcp(10 12 16 18 1A 14 60) mccs_ver(2.2)"
static const char *g_fake_caps = FAKE_CAPS_DEFAULT;
#define FAKE_MON_COUNT 2

static void dev_fake_reset(void)
{
    memset(g_fake_vcp, 0, sizeof(g_fake_vcp));
    for (int i = 0; i < 256; i++)
        g_fake_vcp_max[i] = 100;
    g_fake_vcp[0x10] = 80; /* brightness */
    g_fake_vcp[0x12] = 60; /* contrast */
    g_fake_vcp[0x16] = 55; /* red gain */
    g_fake_vcp[0x18] = 50; /* green gain */
    g_fake_vcp[0x1A] = 48; /* blue gain */
    g_fake_vcp[0x14] = 11; /* preset: User 1 */
    g_fake_vcp[0x60] = 17; /* input: HDMI-1 */
    g_fake_vcp_set_calls = 0;
    g_fake_vcp_get_calls = 0;
    g_real_vcp_set_calls = 0;
    g_real_vcp_get_calls = 0;
    g_fake_ddc_fail = 0;
    memset(g_fake_vcp_fail, 0, sizeof(g_fake_vcp_fail));
    g_fake_open_fail = 0;
    g_dev_startup = 0;
    g_dev_shortcut[0] = 1;
    g_dev_shortcut[1] = 1;
    g_fake_caps = FAKE_CAPS_DEFAULT;
}

static BOOL WINAPI fake_enum_monitors(HDC hdc, LPCRECT rc, MONITORENUMPROC proc, LPARAM data)
{
    (void)hdc; (void)rc;
    if (!proc)
        return FALSE;
    return proc((HMONITOR)(INT_PTR)1, NULL, NULL, data);
}

static BOOL WINAPI fake_get_count(HMONITOR h, LPDWORD count)
{
    (void)h;
    if (!count)
        return FALSE;
    *count = FAKE_MON_COUNT;
    return TRUE;
}

static BOOL WINAPI fake_get_phys(HMONITOR h, DWORD count, PHYS_MON *arr)
{
    (void)h;
    if (!arr || count == 0 || g_fake_open_fail)
        return FALSE;
    memset(arr, 0, sizeof(*arr) * count);
    arr[0].handle = (HANDLE)(INT_PTR)1;
    lstrcpyW(arr[0].desc, L"FakeMon 27 4K UHD");
    if (count > 1) {
        arr[1].handle = (HANDLE)(INT_PTR)2;
        lstrcpyW(arr[1].desc, L"FakeMon 24 FHD");
    }
    return TRUE;
}

static BOOL WINAPI fake_destroy_phys(DWORD count, PHYS_MON *arr)
{
    (void)count; (void)arr; /* caller frees the array, as with dxva2 */
    return TRUE;
}

static BOOL WINAPI fake_get_vcp(HANDLE h, BYTE code, LPVOID type, LPDWORD cur, LPDWORD max)
{
    (void)h; (void)type;
    g_fake_vcp_get_calls++;
    if (g_fake_ddc_fail || g_fake_vcp_fail[code])
        return FALSE;
    if (cur)
        *cur = g_fake_vcp[code];
    if (max)
        *max = g_fake_vcp_max[code];
    return TRUE;
}

static BOOL WINAPI fake_set_vcp(HANDLE h, BYTE code, DWORD value)
{
    (void)h;
    g_fake_vcp_set_calls++;
    if (g_fake_ddc_fail || g_fake_vcp_fail[code])
        return FALSE;
    g_fake_vcp[code] = value;
    return TRUE;
}

static BOOL WINAPI fake_caps_len(HANDLE h, LPDWORD len)
{
    (void)h;
    if (!len)
        return FALSE;
    *len = (DWORD)strlen(g_fake_caps) + 1;
    return TRUE;
}

static BOOL WINAPI fake_caps_reply(HANDLE h, LPSTR buf, DWORD len)
{
    (void)h;
    if (!buf || len == 0)
        return FALSE;
    lstrcpynA(buf, g_fake_caps, (int)len);
    return TRUE;
}

static void dev_install_fake_api(void)
{
    dev_fake_reset();
    pEnumMonitors = fake_enum_monitors;
    pGetCount     = fake_get_count;
    pGetPhys      = fake_get_phys;
    pDestroy      = fake_destroy_phys;
    pGetVcp       = fake_get_vcp;
    pSetVcp       = fake_set_vcp;
    pCapsLen      = fake_caps_len;
    pCapsReply    = fake_caps_reply;
}

static void query_capabilities(void)
{
    caps_reset();
    if (g_dev && (pCapsLen != fake_caps_len || pCapsReply != fake_caps_reply))
        return; /* DEV wall: only the fake backend may answer */
    if (!g_mon_ok || !pCapsLen || !pCapsReply)
        return;
    DWORD len = 0;
    if (!pCapsLen(g_monitor, &len) || len == 0 || len > 8192)
        return;
    char *buf = (char *)calloc(len + 1, 1);
    if (!buf)
        return;
    if (pCapsReply(g_monitor, buf, len)) {
        buf[len] = '\0';
        caps_parse(buf);
    }
    free(buf);
}

static void release_monitor_handle(void)
{
    if (g_mon_array) {
        if (pDestroy && g_mon_array_count > 0 &&
            (!g_dev || pDestroy == fake_destroy_phys))
            pDestroy(g_mon_array_count, g_mon_array);
        free(g_mon_array);
    }
    g_mon_array = NULL;
    g_mon_array_count = 0;
    g_monitor = NULL;
    g_mon_ok = 0;
    g_ddc_ok = 0;
    caps_reset();
}

static int open_monitor(int idx)
{
    release_monitor_handle();
    if (idx < 0 || idx >= g_mon_info_count)
        return 0;
    if (g_dev && (pGetCount != fake_get_count || pGetPhys != fake_get_phys))
        return 0; /* DEV wall: never open a real physical monitor */
    lstrcpynA(g_monitor_name, g_mon_infos[idx].name, sizeof(g_monitor_name));

    HMONITOR h = g_mon_infos[idx].hmon;
    DWORD count = 0;
    if (!pGetCount || !pGetCount(h, &count) || count == 0)
        return 0;
    if (count > MAX_PHYS_MONITORS)
        count = MAX_PHYS_MONITORS;
    PHYS_MON *arr = (PHYS_MON *)calloc(count, sizeof(PHYS_MON));
    if (!arr)
        return 0;
    if (!pGetPhys(h, count, arr)) {
        free(arr);
        return 0;
    }

    int local = g_mon_infos[idx].index;
    if (local < 0 || local >= (int)count)
        local = 0;
    g_mon_array = arr;
    g_mon_array_count = count;
    g_monitor = arr[local].handle; /* may be 0 on some drivers and still work */
    g_mon_ok = 1;
    query_capabilities();
    return 1;
}

static BOOL CALLBACK collect_monitor(HMONITOR h, HDC hdc, LPRECT rc, LPARAM data)
{
    (void)hdc; (void)rc; (void)data;
    if (g_mon_info_count >= MAX_DISPLAY_MONITORS)
        return FALSE;
    if (!pGetCount || !pGetPhys)
        return TRUE;
    if (g_dev && (pGetCount != fake_get_count || pGetPhys != fake_get_phys))
        return FALSE; /* DEV wall: never enumerate real physical monitors */

    DWORD count = 0;
    if (!pGetCount(h, &count) || count == 0)
        return TRUE;
    if (count > MAX_PHYS_MONITORS)
        count = MAX_PHYS_MONITORS;

    PHYS_MON *arr = (PHYS_MON *)calloc(count, sizeof(PHYS_MON));
    if (!arr)
        return TRUE;
    if (pGetPhys(h, count, arr)) {
        for (DWORD i = 0; i < count && g_mon_info_count < MAX_DISPLAY_MONITORS; i++) {
            MON_INFO *info = &g_mon_infos[g_mon_info_count];
            info->hmon = h;
            info->index = (int)i;
            if (!WideCharToMultiByte(CP_UTF8, 0, arr[i].desc, -1,
                                     info->name, sizeof(info->name), NULL, NULL) ||
                !info->name[0])
                wsprintfA(info->name, "Monitor %d", g_mon_info_count + 1);
            g_mon_info_count++;
        }
    }
    if (pDestroy && (!g_dev || pDestroy == fake_destroy_phys))
        pDestroy(count, arr);
    free(arr);
    return TRUE;
}

static int enumerate_monitors(void)
{
    g_mon_info_count = 0;
    if (g_dev && pEnumMonitors != fake_enum_monitors)
        return 0; /* DEV wall: never enumerate real monitors */
    if (pEnumMonitors)
        pEnumMonitors(NULL, NULL, collect_monitor, 0);
    return g_mon_info_count;
}

static int load_api(void)
{
    if (g_dev) {
        dev_install_fake_api();
        return 1;
    }
    HMODULE dxva = LoadLibraryA("dxva2.dll");
    HMODULE user = LoadLibraryA("user32.dll");
    if (!dxva || !user)
        return 0;

    pEnumMonitors = (PFN_EnumMonitors)(void (*)(void))GetProcAddress(user, "EnumDisplayMonitors");
    pGetCount     = (PFN_GetCount)(void (*)(void))GetProcAddress(dxva, "GetNumberOfPhysicalMonitorsFromHMONITOR");
    pGetPhys      = (PFN_GetPhys)(void (*)(void))GetProcAddress(dxva, "GetPhysicalMonitorsFromHMONITOR");
    pDestroy      = (PFN_Destroy)(void (*)(void))GetProcAddress(dxva, "DestroyPhysicalMonitors");
    pGetVcp       = (PFN_GetVcp)(void (*)(void))GetProcAddress(dxva, "GetVCPFeatureAndVCPFeatureReply");
    pSetVcp       = (PFN_SetVcp)(void (*)(void))GetProcAddress(dxva, "SetVCPFeature");
    pCapsLen      = (PFN_CapsLen)(void (*)(void))GetProcAddress(dxva, "GetCapabilitiesStringLength");
    pCapsReply    = (PFN_CapsReply)(void (*)(void))GetProcAddress(dxva, "CapabilitiesRequestAndCapabilitiesReply");

    return pEnumMonitors && pGetCount && pGetPhys && pGetVcp && pSetVcp;
}

static void load_saved_monitor(int *index)
{
    *index = 0;
    char buf[DESC_LEN];
    DWORD size = sizeof(buf);
    if (RegGetValueA(HKEY_CURRENT_USER, kAppKey, "Monitor",
                     RRF_RT_REG_SZ, NULL, buf, &size) != ERROR_SUCCESS)
        return;
    buf[sizeof(buf) - 1] = '\0';
    for (int i = 0; i < g_mon_info_count; i++) {
        if (lstrcmpiA(g_mon_infos[i].name, buf) == 0) {
            *index = i;
            return;
        }
    }
}

static void save_selected_monitor(void)
{
    if (g_selected_mon < 0 || g_selected_mon >= g_mon_info_count)
        return;
    HKEY key = NULL;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, kAppKey, 0, NULL, 0, KEY_SET_VALUE, NULL,
                        &key, NULL) != ERROR_SUCCESS)
        return;
    const char *name = g_mon_infos[g_selected_mon].name;
    RegSetValueExA(key, "Monitor", 0, REG_SZ, (const BYTE *)name,
                   (DWORD)(lstrlenA(name) + 1));
    RegCloseKey(key);
}

static int vcp_get(BYTE code, DWORD *cur, DWORD *max)
{
    if (!g_mon_ok) {
        if (cur) *cur = 0;
        if (max) *max = 0;
        return 0;
    }

    if (g_dev && pGetVcp != fake_get_vcp)
        return 0; /* DEV wall: only the fake backend may answer */
    if (!g_dev)
        g_real_vcp_get_calls++;

    DWORD value = 0, limit = 0;
    int ok = 0;

    for (int attempt = 0; attempt < 5 && !ok; attempt++) {
        if (attempt > 0)
            Sleep(80);
        ok = pGetVcp(g_monitor, code, NULL, &value, &limit);
    }

    if (cur) *cur = ok ? value : 0;
    if (max) *max = ok ? limit : 0;
    return ok;
}

static int vcp_set(BYTE code, DWORD value)
{
    if (!g_mon_ok)
        return 0;
    if (g_dev && pSetVcp != fake_set_vcp)
        return 0; /* DEV wall: writes go to the fake store only */
    if (!g_dev)
        g_real_vcp_set_calls++;
    return pSetVcp(g_monitor, code, value) ? 1 : 0;
}

static void set_status(const char *text)
{
    if (g_status)
        SetWindowTextA(g_status, text);
}

/* ---------------- Software color (driver-like, no DDC) ---------------- */

typedef struct {
    int         id;
    const char *label;
    int         min, max, def, initial, step;
} SW_SLIDER;

static const SW_SLIDER sw_sliders[SW_COUNT] = {
    { ID_SW_TEMP,     "Color temperature", 4000, 10000, 6500, 6500, 50 },
    { ID_SW_BRIGHT,   "Brightness",         -100,   100,    0,  -20,  1 },
    { ID_SW_HUE,      "Hue",                 -30,    30,    0,    0,  1 },
    { ID_SW_CONTRAST, "Contrast",              0,   200,  100,   80,  1 },
    { ID_SW_SAT,      "Saturation",            0,   200,  100,   70,  1 },
};

static const char *kSwValueNames[SW_COUNT] = {
    "ColorTemp", "Brightness", "Hue", "Contrast", "Saturation",
};

typedef struct { float transform[5][5]; } MAG_EFFECT;
typedef BOOL (WINAPI *PFN_MagInit)(void);
typedef BOOL (WINAPI *PFN_MagUninit)(void);
typedef BOOL (WINAPI *PFN_MagSetFull)(const void *);
typedef BOOL (WINAPI *PFN_MagGetFull)(void *);

static PFN_MagInit   pMagInit;
static PFN_MagUninit pMagUninit;
static PFN_MagSetFull pMagSetFull;
static PFN_MagGetFull pMagGetFull;
static MAG_EFFECT    g_mag_base;
static int           g_mag_ok;
static int           g_sw_vals[SW_COUNT];
static HWND          g_sw_trackbars[SW_COUNT];
static HWND          g_sw_values[SW_COUNT];
static int           g_sw_dirty[SW_COUNT];

static void mat_identity(MAG_EFFECT *m)
{
    memset(m, 0, sizeof(*m));
    for (int i = 0; i < 5; i++)
        m->transform[i][i] = 1.0f;
}

static void mat_mul(const MAG_EFFECT *a, const MAG_EFFECT *b, MAG_EFFECT *out)
{
    MAG_EFFECT r;
    for (int i = 0; i < 5; i++)
        for (int j = 0; j < 5; j++) {
            float sum = 0.0f;
            for (int k = 0; k < 5; k++)
                sum += a->transform[i][k] * b->transform[k][j];
            r.transform[i][j] = sum;
        }
    *out = r;
}

static void kelvin_rgb(double k, double *r, double *g, double *b)
{
    double t = k / 100.0;
    if (t <= 66.0) {
        *r = 255.0;
        *g = 99.4708025861 * log(t) - 161.1195681661;
        *b = t <= 19.0 ? 0.0
                       : 138.5177312231 * log(t - 10.0) - 305.0447927307;
    } else {
        *r = 329.698727446 * pow(t - 60.0, -0.1332047592);
        *g = 288.1221695283 * pow(t - 60.0, -0.0755148492);
        *b = 255.0;
    }
    if (*r < 0.0) *r = 0.0;
    if (*g < 0.0) *g = 0.0;
    if (*b < 0.0) *b = 0.0;
    if (*r > 255.0) *r = 255.0;
    if (*g > 255.0) *g = 255.0;
    if (*b > 255.0) *b = 255.0;
}

static void build_temperature(int kelvin, MAG_EFFECT *m)
{
    double tr, tg, tb, nr, ng, nb, max;
    mat_identity(m);
    kelvin_rgb((double)kelvin, &tr, &tg, &tb);
    kelvin_rgb(6500.0, &nr, &ng, &nb);
    tr /= nr;
    tg /= ng;
    tb /= nb;
    max = tr > tg ? tr : tg;
    if (tb > max)
        max = tb;
    if (max > 0.0) {
        tr /= max;
        tg /= max;
        tb /= max;
    }
    m->transform[0][0] = (float)tr;
    m->transform[1][1] = (float)tg;
    m->transform[2][2] = (float)tb;
}

static void build_saturation(double s, MAG_EFFECT *m)
{
    const double lr = 0.2126, lg = 0.7152, lb = 0.0722;
    mat_identity(m);
    m->transform[0][0] = (float)(lr + s * (1.0 - lr));
    m->transform[1][0] = (float)(lg - s * lg);
    m->transform[2][0] = (float)(lb - s * lb);
    m->transform[0][1] = (float)(lr - s * lr);
    m->transform[1][1] = (float)(lg + s * (1.0 - lg));
    m->transform[2][1] = (float)(lb - s * lb);
    m->transform[0][2] = (float)(lr - s * lr);
    m->transform[1][2] = (float)(lg - s * lg);
    m->transform[2][2] = (float)(lb + s * (1.0 - lb));
}

static void build_hue(double degrees, MAG_EFFECT *m)
{
    double a = degrees * 3.14159265358979323846 / 180.0;
    double c = cos(a), s = sin(a);
    mat_identity(m);
    m->transform[0][0] = (float)(0.213 + 0.787 * c - 0.213 * s);
    m->transform[1][0] = (float)(0.213 - 0.213 * c + 0.143 * s);
    m->transform[2][0] = (float)(0.213 - 0.213 * c - 0.787 * s);
    m->transform[0][1] = (float)(0.715 - 0.715 * c - 0.715 * s);
    m->transform[1][1] = (float)(0.715 + 0.285 * c + 0.140 * s);
    m->transform[2][1] = (float)(0.715 - 0.715 * c + 0.715 * s);
    m->transform[0][2] = (float)(0.072 - 0.072 * c + 0.928 * s);
    m->transform[1][2] = (float)(0.072 - 0.072 * c - 0.283 * s);
    m->transform[2][2] = (float)(0.072 + 0.928 * c + 0.072 * s);
}

static void build_software_matrix(MAG_EFFECT *out)
{
    MAG_EFFECT step, total;
    double contrast = g_sw_vals[SW_CONTRAST] / 100.0;
    double bright = g_sw_vals[SW_BRIGHT] / 100.0 * 0.25;
    double sat = g_sw_vals[SW_SAT] / 100.0;

    mat_identity(&total);
    build_temperature(g_sw_vals[SW_TEMP], &step);
    mat_mul(&total, &step, &total);

    mat_identity(&step);
    step.transform[0][0] = step.transform[1][1] = step.transform[2][2] = (float)contrast;
    step.transform[4][0] = step.transform[4][1] = step.transform[4][2] =
        (float)(0.5 * (1.0 - contrast) + bright);
    mat_mul(&total, &step, &total);

    build_hue((double)g_sw_vals[SW_HUE], &step);
    mat_mul(&total, &step, &total);

    build_saturation(sat, &step);
    mat_mul(&total, &step, &total);
    *out = total;
}

static int clamp_int(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Reads the saved software values from an already-open key (the resident
   helper keeps one handle and reloads only on a registry change); a NULL
   key falls back to the one-shot RegGetValueA path used at startup. */
static void load_sw_values_from_key(HKEY key)
{
    for (int i = 0; i < SW_COUNT; i++) {
        DWORD v = 0, size = sizeof(v), type = 0;
        int val = sw_sliders[i].initial;
        if (key) {
            if (RegQueryValueExA(key, kSwValueNames[i], NULL, &type,
                                 (BYTE *)&v, &size) == ERROR_SUCCESS && type == REG_DWORD)
                val = (int)v;
        } else if (RegGetValueA(HKEY_CURRENT_USER, kAppKey, kSwValueNames[i],
                                RRF_RT_REG_DWORD, NULL, &v, &size) == ERROR_SUCCESS)
            val = (int)v;
        g_sw_vals[i] = clamp_int(val, sw_sliders[i].min, sw_sliders[i].max);
    }
}

static void load_sw_values(void)
{
    load_sw_values_from_key(NULL);
}

static void save_sw_value(int index)
{
    HKEY key = NULL;
    DWORD v = (DWORD)g_sw_vals[index];
    if (RegCreateKeyExA(HKEY_CURRENT_USER, kAppKey, 0, NULL, 0, KEY_SET_VALUE, NULL,
                        &key, NULL) != ERROR_SUCCESS)
        return;
    RegSetValueExA(key, kSwValueNames[index], 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
    RegCloseKey(key);
}

static void update_sw_value_label(int index, int value)
{
    char buf[16];
    if (index == SW_TEMP)
        wsprintfA(buf, "%d K", value);
    else
        wsprintfA(buf, "%d", value);
    SetWindowTextA(g_sw_values[index], buf);
}

/* Magnification API color matrix: affects the entire desktop (not per
   monitor) and is not HDR-aware. SetDeviceGammaRamp is intentionally not used.
   A resident helper process (--service) owns the effect so closing the UI
   does not restore the color. */
static int sw_values_are_default(void)
{
    for (int i = 0; i < SW_COUNT; i++)
        if (g_sw_vals[i] != sw_sliders[i].def)
            return 0;
    return 1;
}

static int init_magnification(void)
{
    HMODULE mag = LoadLibraryA("magnification.dll");
    if (!mag)
        return 0;
    pMagInit = (PFN_MagInit)(void (*)(void))GetProcAddress(mag, "MagInitialize");
    pMagUninit = (PFN_MagUninit)(void (*)(void))GetProcAddress(mag, "MagUninitialize");
    pMagSetFull = (PFN_MagSetFull)(void (*)(void))GetProcAddress(mag, "MagSetFullscreenColorEffect");
    pMagGetFull = (PFN_MagGetFull)(void (*)(void))GetProcAddress(mag, "MagGetFullscreenColorEffect");
    if (!pMagInit || !pMagUninit || !pMagSetFull)
        return 0;
    if (!pMagInit())
        return 0;
    mat_identity(&g_mag_base);
    if (pMagGetFull) {
        MAG_EFFECT current;
        if (pMagGetFull(&current))
            g_mag_base = current;
    }
    return 1;
}

static void shutdown_magnification(void)
{
    if (pMagSetFull)
        pMagSetFull(&g_mag_base);
    if (pMagUninit)
        pMagUninit();
    pMagInit = NULL;
    pMagUninit = NULL;
    pMagSetFull = NULL;
    pMagGetFull = NULL;
}

#define COLOR_SERVICE_MUTEX "Local\\LightMonitor.ColorService"
#define UI_INSTANCE_MUTEX   "Local\\LightMonitor.UI"

static int service_is_running(void)
{
    HANDLE mutex = OpenMutexA(SYNCHRONIZE, FALSE, dev_color_service_mutex());
    if (!mutex)
        return 0;
    CloseHandle(mutex);
    return 1;
}

static int service_ensure_running(void)
{
    if (g_dev)
        return 0; /* DEV gate: never spawn the Magnification helper */
    if (service_is_running())
        return 1;
    char exe[MAX_PATH], cmd[MAX_PATH + 32];
    if (!GetModuleFileNameA(NULL, exe, sizeof(exe)))
        return 0;
    wsprintfA(cmd, "\"%s\" --service", exe);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return service_is_running();
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    for (int i = 0; i < 20 && !service_is_running(); i++)
        Sleep(10);
    return 1;
}

static int run_color_service(void)
{
    if (g_dev)
        return 0; /* DEV gate: Magnification is desktop-global */
    HANDLE mutex = CreateMutexA(NULL, TRUE, dev_color_service_mutex());
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex)
            CloseHandle(mutex);
        return 0;
    }
    if (!init_magnification()) {
        CloseHandle(mutex);
        return 0;
    }
    /* Keep the app key open once and block on RegNotifyChangeKeyValue
       instead of polling RegGetValueA every 100 ms. The notification is
       armed BEFORE reloading the values, so a change landing between the
       reload and the wait is not missed; the manual-reset event lives
       for the whole loop because the system keeps a reference to it
       while the notification is pending. If the key or the notification
       cannot be armed, fall back to the old 100 ms poll rather than
       never reloading. */
    HKEY key = NULL;
    HANDLE changed_event = NULL;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, kAppKey, 0, NULL, 0,
                        KEY_QUERY_VALUE | KEY_NOTIFY, NULL, &key, NULL) == ERROR_SUCCESS) {
        changed_event = CreateEventA(NULL, TRUE, FALSE, NULL);
        if (!changed_event) {
            RegCloseKey(key);
            key = NULL;
        }
    }
    int applied = 0, apply_failed = 0, last[SW_COUNT] = { 0 };
    for (;;) {
        int watching = 0;
        if (key && changed_event) {
            ResetEvent(changed_event);
            watching = RegNotifyChangeKeyValue(
                           key, FALSE,
                           REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET,
                           changed_event, TRUE) == ERROR_SUCCESS;
        }
        load_sw_values_from_key(key);
        int changed = !applied;
        for (int i = 0; i < SW_COUNT; i++)
            if (g_sw_vals[i] != last[i])
                changed = 1;
        if (changed) {
            if (sw_values_are_default()) {
                if (pMagSetFull)
                    pMagSetFull(&g_mag_base);
                break;
            }
            MAG_EFFECT color, total;
            build_software_matrix(&color);
            mat_mul(&g_mag_base, &color, &total);
            if (pMagSetFull(&total)) {
                for (int i = 0; i < SW_COUNT; i++)
                    last[i] = g_sw_vals[i];
                applied = 1;
                apply_failed = 0;
            } else {
                /* Retry shortly instead of blocking until the next
                   registry change, as the old polling loop did. */
                apply_failed = 1;
            }
        }
        if (watching)
            WaitForSingleObject(changed_event, apply_failed ? 100 : INFINITE);
        else
            Sleep(100); /* notify unavailable: legacy polling fallback */
    }
    if (key)
        RegCloseKey(key);
    if (changed_event)
        CloseHandle(changed_event);
    shutdown_magnification();
    CloseHandle(mutex);
    return 0;
}

static int init_software_color(void)
{
    if (g_dev) {
        /* DEV fake driver: controls work, values live only in the -DEV key;
           Magnification and the desktop-global helper are never touched. */
        g_mag_ok = 1;
        return 1;
    }
    HMODULE mag = LoadLibraryA("magnification.dll");
    if (!mag)
        return 0;
    FreeLibrary(mag);
    g_mag_ok = 1;
    if (!sw_values_are_default())
        service_ensure_running();
    return 1;
}

static int apply_software_color(int changed_index)
{
    if (g_dev) {
        /* DEV wall: no Magnification/service call, no desktop effect. */
        if (changed_index >= 0 && changed_index < SW_COUNT) {
            char value[16], msg[96];
            save_sw_value(changed_index);
            if (changed_index == SW_TEMP)
                wsprintfA(value, "%d K", g_sw_vals[changed_index]);
            else
                wsprintfA(value, "%d", g_sw_vals[changed_index]);
            wsprintfA(msg, "%s (software) = %s", sw_sliders[changed_index].label, value);
            set_status(msg);
        }
        return 1;
    }
    if (!g_mag_ok)
        return 0;
    if (changed_index >= 0 && changed_index < SW_COUNT)
        save_sw_value(changed_index);
    if (!sw_values_are_default())
        service_ensure_running();
    if (changed_index >= 0 && changed_index < SW_COUNT) {
        char value[16], msg[96];
        if (changed_index == SW_TEMP)
            wsprintfA(value, "%d K", g_sw_vals[changed_index]);
        else
            wsprintfA(value, "%d", g_sw_vals[changed_index]);
        wsprintfA(msg, "%s (software) = %s", sw_sliders[changed_index].label, value);
        set_status(msg);
    }
    return 1;
}

/* WM_CREATE and the flow harness disable/enable the driver controls with
   the same helper so both paths carry identical status text. */
static void software_color_controls_available(HWND hwnd, int available)
{
    for (int i = 0; i < SW_COUNT; i++) {
        EnableWindow(g_sw_trackbars[i], available);
        EnableWindow(g_sw_values[i], available);
    }
    EnableWindow(GetDlgItem(hwnd, ID_SW_RESET), available);
    if (!available && g_mon_ok && g_ddc_ok)
        set_status("Ready - driver color unavailable");
}

static const char *kRunKey = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const char *kRunValue = "LightMonitor";

/* Opt-in Run entry (default OFF): only present while the user enables
   "Start with Windows". The --minimized flag keeps the UI hidden in the tray
   while the color helper service still starts. */
static int startup_command(char *buf, int cch, int include_tray)
{
    char exe[MAX_PATH];
    if (!GetModuleFileNameA(NULL, exe, sizeof(exe)))
        return 0;
    wsprintfA(buf, include_tray ? "\"%s\" --service --minimized" : "\"%s\" --service", exe);
    (void)cch;
    return 1;
}

static int startup_run_value_present(char *out, int outsz)
{
    HKEY key = NULL;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &key) != ERROR_SUCCESS)
        return 0;
    char buf[1024];
    DWORD size = sizeof(buf), type = 0;
    int exists = RegQueryValueExA(key, kRunValue, NULL, &type, (BYTE *)buf, &size) == ERROR_SUCCESS &&
                 type == REG_SZ;
    RegCloseKey(key);
    if (!exists)
        return 0;
    if (size >= sizeof(buf))
        buf[sizeof(buf) - 1] = '\0';
    else
        buf[size] = '\0';
    if (out && outsz > 0)
        lstrcpynA(out, buf, outsz);
    return 1;
}

static int startup_is_enabled(void)
{
    if (g_dev)
        return g_dev_startup; /* DEV: in-memory toggle, Run key never read */
    char buf[1024];
    if (!startup_run_value_present(buf, sizeof(buf)))
        return 0;
    return strstr(buf, "--minimized") != NULL;
}

static void startup_set_tray_flag(int enable)
{
    if (g_dev)
        return; /* DEV gate */
    HKEY key = NULL;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, kAppKey, 0, NULL, 0, KEY_SET_VALUE, NULL,
                        &key, NULL) != ERROR_SUCCESS)
        return;
    DWORD value = enable ? 1 : 0;
    RegSetValueExA(key, "StartupTray", 0, REG_DWORD, (const BYTE *)&value, sizeof(value));
    RegCloseKey(key);
}

static int startup_set_enabled(int enable)
{
    if (g_dev) {
        g_dev_startup = enable ? 1 : 0; /* DEV wall: Run key never written */
        return 1;
    }
    if (!enable) {
        HKEY key = NULL;
        LONG rc = ERROR_SUCCESS;
        if (RegOpenKeyExA(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) ==
            ERROR_SUCCESS) {
            LONG r = RegDeleteValueA(key, kRunValue);
            if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND)
                rc = r;
            RegDeleteValueA(key, "MonitorControl");
            RegCloseKey(key);
        }
        startup_set_tray_flag(0);
        return rc == ERROR_SUCCESS;
    }
    HKEY key = NULL;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, kRunKey, 0, NULL, 0, KEY_SET_VALUE, NULL,
                        &key, NULL) != ERROR_SUCCESS)
        return 0;
    char cmd[MAX_PATH + 48];
    if (!startup_command(cmd, sizeof(cmd), 1)) {
        RegCloseKey(key);
        return 0;
    }
    LONG rc = RegSetValueExA(key, kRunValue, 0, REG_SZ, (const BYTE *)cmd,
                             (DWORD)(lstrlenA(cmd) + 1));
    if (rc == ERROR_SUCCESS) {
        RegDeleteValueA(key, "MonitorControl");
        startup_set_tray_flag(1);
    }
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

/* Refreshes an existing opt-in Run entry to the current exe path. Never
   creates one: absent stays absent (default OFF). Legacy always-on entries
   without --minimized are removed so the value only exists when enabled. */
static void startup_refresh_existing(void)
{
    if (g_dev)
        return; /* DEV gate: no Run-key refresh */
    char buf[1024];
    if (!startup_run_value_present(buf, sizeof(buf))) {
        /* Clean legacy alias even when the opt-in value is absent. */
        HKEY key = NULL;
        if (RegOpenKeyExA(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) ==
            ERROR_SUCCESS) {
            RegDeleteValueA(key, "MonitorControl");
            RegCloseKey(key);
        }
        return;
    }
    if (strstr(buf, "--minimized") == NULL) {
        startup_set_enabled(0);
        return;
    }
    char expected[MAX_PATH + 48];
    if (startup_command(expected, sizeof(expected), 1) && lstrcmpiA(buf, expected) != 0)
        startup_set_enabled(1);
}

/* ---------------- Shortcuts: Desktop / Start Menu toggles ---------------- */

enum { SHORTCUT_DESKTOP = 0, SHORTCUT_STARTMENU = 1 };

static const char *shortcut_setting_name(int which)
{
    return which == SHORTCUT_DESKTOP ? "ShortcutDesktop" : "ShortcutStartMenu";
}

static int shortcut_setting_get(int which)
{
    DWORD value = 1, size = sizeof(value);
    if (RegGetValueA(HKEY_CURRENT_USER, kAppKey, shortcut_setting_name(which),
                     RRF_RT_REG_DWORD, NULL, &value, &size) == ERROR_SUCCESS)
        return value != 0;
    return 1;
}

static void shortcut_setting_set(int which, int enabled)
{
    if (g_dev)
        return; /* DEV gate */
    HKEY key = NULL;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, kAppKey, 0, NULL, 0, KEY_SET_VALUE, NULL,
                        &key, NULL) != ERROR_SUCCESS)
        return;
    DWORD value = enabled ? 1 : 0;
    RegSetValueExA(key, shortcut_setting_name(which), 0, REG_DWORD,
                   (const BYTE *)&value, sizeof(value));
    RegCloseKey(key);
}

static int shortcut_exists_in(int csidl, const WCHAR *name);

static int shortcut_is_enabled(int which)
{
    if (g_dev)
        return g_dev_shortcut[which] ? 1 : 0;
    return shortcut_setting_get(which);
}

/* Pulls every slider and combo from the monitor. */
static void update_gain_state(HWND hwnd);

static int any_unsupported(void)
{
    if (!g_caps_known)
        return 0;
    for (int i = 0; i < SLIDER_COUNT; i++)
        if (!g_slider_supported[i])
            return 1;
    return !g_preset_supported || !g_input_supported;
}

static void refresh_all(HWND hwnd)
{
    int tested = 0, failures = 0;
    HWND preset_combo = GetDlgItem(hwnd, ID_PRESET);
    HWND input_combo = GetDlgItem(hwnd, ID_INPUT);

    if (!g_mon_ok) {
        for (int i = 0; i < SLIDER_COUNT; i++) {
            SendMessageA(g_trackbars[i], TBM_SETPOS, TRUE, 0);
            SetWindowTextA(g_values[i], "--");
        }
        SendMessageA(preset_combo, CB_SETCURSEL, (WPARAM)-1, 0);
        SendMessageA(input_combo, CB_SETCURSEL, (WPARAM)-1, 0);
        g_ddc_ok = 0;
        update_gain_state(hwnd);
        set_status("Monitor could not be opened - select another monitor");
        return;
    }

    for (int i = 0; i < SLIDER_COUNT; i++) {
        if (!g_slider_supported[i]) {
            SendMessageA(g_trackbars[i], TBM_SETPOS, TRUE, 0);
            SetWindowTextA(g_values[i], "--");
            continue;
        }
        tested++;
        DWORD cur = 0;
        if (vcp_get(sliders[i].code, &cur, NULL)) {
            SendMessageA(g_trackbars[i], TBM_SETPOS, TRUE, (LPARAM)cur);
            char buf[16];
            wsprintfA(buf, "%lu", (unsigned long)cur);
            SetWindowTextA(g_values[i], buf);
        } else {
            failures++;
            SetWindowTextA(g_values[i], "--");
        }
    }

    if (!g_preset_supported) {
        SendMessageA(preset_combo, CB_SETCURSEL, (WPARAM)-1, 0);
    } else {
        tested++;
        DWORD preset = 0;
        if (vcp_get(0x14, &preset, NULL)) {
            for (int i = 0; i < (int)(sizeof(presets) / sizeof(presets[0])); i++)
                if (presets[i].value == preset)
                    SendMessageA(preset_combo, CB_SETCURSEL, i, 0);
        } else {
            failures++;
            SendMessageA(preset_combo, CB_SETCURSEL, (WPARAM)-1, 0);
        }
    }

    if (!g_input_supported) {
        SendMessageA(input_combo, CB_SETCURSEL, (WPARAM)-1, 0);
    } else {
        tested++;
        DWORD input = 0;
        if (vcp_get(0x60, &input, NULL)) {
            for (int i = 0; i < (int)(sizeof(inputs) / sizeof(inputs[0])); i++)
                if (inputs[i].value == input)
                    SendMessageA(input_combo, CB_SETCURSEL, i, 0);
        } else {
            failures++;
            SendMessageA(input_combo, CB_SETCURSEL, (WPARAM)-1, 0);
        }
    }

    g_ddc_ok = !(tested > 0 && failures == tested);
    if (!g_ddc_ok)
        set_status("No DDC/CI response from this monitor - check DDC/CI in the OSD");
    else if (failures > 0)
        set_status("Some values did not answer - check DDC/CI in the monitor OSD");
    else if (any_unsupported())
        set_status("Ready - unsupported controls are disabled");
    else
        set_status("Ready");

    update_gain_state(hwnd);
}

static void update_value_label(int index, int value)
{
    char buf[16];
    wsprintfA(buf, "%d", value);
    SetWindowTextA(g_values[index], buf);
}

/* RGB gains are the User-preset registers: the fixed presets use their own
   firmware white point and ignore them, so grey them out when not in User.
   Controls not advertised in the capabilities string are disabled too. */
static void update_gain_state(HWND hwnd)
{
    int sel = (int)SendMessageA(GetDlgItem(hwnd, ID_PRESET), CB_GETCURSEL, 0, 0);
    int user_mode = (sel >= 0 && presets[sel].value == 0x0B);
    int base = g_mon_ok && g_ddc_ok;

    for (int i = 0; i < SLIDER_COUNT; i++) {
        int on = base && g_slider_supported[i];
        if (i >= 2)
            on = on && user_mode;
        EnableWindow(g_trackbars[i], on);
        EnableWindow(g_values[i], on);
    }
    HWND preset = GetDlgItem(hwnd, ID_PRESET);
    HWND input = GetDlgItem(hwnd, ID_INPUT);
    if (preset)
        EnableWindow(preset, base && g_preset_supported);
    if (input)
        EnableWindow(input, base && g_input_supported);
}

static void apply_slider(int index)
{
    if (!g_mon_ok || !g_ddc_ok || !g_slider_supported[index]) {
        set_status("Control not supported by this monitor");
        return;
    }
    int value = (int)SendMessageA(g_trackbars[index], TBM_GETPOS, 0, 0);
    char buf[96];

    if (vcp_set(sliders[index].code, (DWORD)value))
        wsprintfA(buf, "%s = %d", sliders[index].label, value);
    else
        wsprintfA(buf, "%s failed - check DDC/CI", sliders[index].label);
    set_status(buf);
}

static int get_taskbar_work_area(RECT *work)
{
    HWND taskbar = FindWindowA("Shell_TrayWnd", NULL);
    POINT origin = { 0, 0 };
    HMONITOR mon = taskbar ? MonitorFromWindow(taskbar, MONITOR_DEFAULTTOPRIMARY)
                           : MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoA(mon, &mi)) {
        *work = mi.rcWork;
        return 1;
    }
    return 0;
}

static void monitor_work_area(HMONITOR mon, RECT *work)
{
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoA(mon, &mi)) {
        *work = mi.rcWork;
        return;
    }
    if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, work, 0)) {
        work->left = 0;
        work->top = 0;
        work->right = GetSystemMetrics(SM_CXSCREEN);
        work->bottom = GetSystemMetrics(SM_CYSCREEN);
    }
}

static void adjust_window_rect_for_dpi(RECT *rc, DWORD style, int dpi)
{
    typedef BOOL (WINAPI *PFN)(LPRECT, DWORD, BOOL, DWORD, UINT);
    static PFN fn;
    static int tried;
    if (!tried) {
        tried = 1;
        HMODULE user = GetModuleHandleA("user32.dll");
        if (user)
            fn = (PFN)(void (*)(void))GetProcAddress(user, "AdjustWindowRectExForDpi");
    }
    if (fn) {
        fn(rc, style, FALSE, 0, (UINT)dpi);
        return;
    }
    AdjustWindowRect(rc, style, FALSE);
}

/* Outer window rect for a logical client size: client scaling and frame
 * metrics must use the same effective UI DPI (g_dpi), never the real monitor
 * DPI, or frames/captions mismatch when resolution scaling or clamping is active. */
static RECT window_rect_for_client_logical(int logical_w, int logical_h, int dpi, DWORD style)
{
    RECT rc;
    rc.left = 0;
    rc.top = 0;
    rc.right = MulDiv(logical_w, dpi, 96);
    rc.bottom = MulDiv(logical_h, dpi, 96);
    adjust_window_rect_for_dpi(&rc, style, dpi);
    return rc;
}

static int window_monitor_dpi(HWND hwnd)
{
    typedef UINT (WINAPI *PFN)(HWND);
    static PFN fn;
    static int tried;
    int d = 0;
    if (!tried) {
        tried = 1;
        HMODULE user = GetModuleHandleA("user32.dll");
        if (user)
            fn = (PFN)(void (*)(void))GetProcAddress(user, "GetDpiForWindow");
    }
    if (fn && hwnd)
        d = (int)fn(hwnd);
    if (d <= 0) {
        HDC dc = GetDC(NULL);
        d = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
        if (dc)
            ReleaseDC(NULL, dc);
    }
    return d > 0 ? d : 96;
}

static void center_window(HWND hwnd)
{
    RECT rc, work;
    if (!GetWindowRect(hwnd, &rc))
        return;
    if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0))
        return;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int x = work.left + (work.right - work.left - w) / 2;
    int y = work.top + (work.bottom - work.top - h) / 2;
    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;
    if (x + w > work.right) x = work.right - w;
    if (y + h > work.bottom) y = work.bottom - h;
    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;
    SetWindowPos(hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* Window placement persistence (rect + maximized), clamped to work area. */
static RECT placement_clamp_rect(RECT rc)
{
    RECT work;
    int mon_work_valid = 0;
    HMONITOR mon = MonitorFromRect(&rc, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoA(mon, &mi)) {
        work = mi.rcWork;
        mon_work_valid = 1;
    }
    if (!mon_work_valid && !SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0)) {
        work.left = 0;
        work.top = 0;
        work.right = GetSystemMetrics(SM_CXSCREEN);
        work.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    int ww = work.right - work.left, wh = work.bottom - work.top;
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w > ww) w = ww;
    if (h > wh) h = wh;
    int x = rc.left, y = rc.top;
    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;
    if (x + w > work.right) x = work.right - w;
    if (y + h > work.bottom) y = work.bottom - h;
    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;
    rc.left = x;
    rc.top = y;
    rc.right = x + w;
    rc.bottom = y + h;
    return rc;
}

static int load_window_placement(RECT *out, int *maximized)
{
    DWORD left, top, right, bottom, maxed = 0, size;
    if (g_dev || !out)
        return 0;
    size = sizeof(left);
    if (RegGetValueA(HKEY_CURRENT_USER, kAppKey, "WinLeft", RRF_RT_REG_DWORD, NULL,
                     &left, &size) != ERROR_SUCCESS)
        return 0;
    size = sizeof(top);
    if (RegGetValueA(HKEY_CURRENT_USER, kAppKey, "WinTop", RRF_RT_REG_DWORD, NULL,
                     &top, &size) != ERROR_SUCCESS)
        return 0;
    size = sizeof(right);
    if (RegGetValueA(HKEY_CURRENT_USER, kAppKey, "WinRight", RRF_RT_REG_DWORD, NULL,
                     &right, &size) != ERROR_SUCCESS)
        return 0;
    size = sizeof(bottom);
    if (RegGetValueA(HKEY_CURRENT_USER, kAppKey, "WinBottom", RRF_RT_REG_DWORD, NULL,
                     &bottom, &size) != ERROR_SUCCESS)
        return 0;
    RECT rc = { (LONG)(int)left, (LONG)(int)top, (LONG)(int)right, (LONG)(int)bottom };
    if (rc.right - rc.left < S(200) || rc.bottom - rc.top < S(200))
        return 0;
    RECT work;
    if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0))
        return 0;
    RECT inter;
    if (!IntersectRect(&inter, &rc, &work))
        return 0;
    *out = placement_clamp_rect(rc);
    size = sizeof(maxed);
    RegGetValueA(HKEY_CURRENT_USER, kAppKey, "WinMaximized", RRF_RT_REG_DWORD, NULL,
                 &maxed, &size);
    if (maximized)
        *maximized = maxed != 0;
    return 1;
}

static void save_window_placement(HWND hwnd)
{
    RECT rc;
    HKEY key = NULL;
    WINDOWPLACEMENT wp;
    int maximized = 0;
    if (g_dev || !hwnd || !IsWindow(hwnd))
        return; /* DEV wall: no placement writes */
    wp.length = sizeof(wp);
    if (GetWindowPlacement(hwnd, &wp))
        maximized = wp.showCmd == SW_SHOWMAXIMIZED || wp.flags & WPF_RESTORETOMAXIMIZED;
    if (maximized) {
        rc = wp.rcNormalPosition;
    } else if (!GetWindowRect(hwnd, &rc)) {
        return;
    }
    if (IsIconic(hwnd))
        rc = wp.rcNormalPosition;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, kAppKey, 0, NULL, 0, KEY_SET_VALUE, NULL,
                        &key, NULL) != ERROR_SUCCESS)
        return;
    DWORD vals[5] = { (DWORD)(int)rc.left, (DWORD)(int)rc.top, (DWORD)(int)rc.right,
                      (DWORD)(int)rc.bottom, maximized ? 1u : 0u };
    static const char *const names[5] = { "WinLeft", "WinTop", "WinRight", "WinBottom",
                                          "WinMaximized" };
    for (int i = 0; i < 5; ++i)
        RegSetValueExA(key, names[i], 0, REG_DWORD, (const BYTE *)&vals[i], sizeof(DWORD));
    RegCloseKey(key);
}

static void unsilence(HWND hwnd);

static void force_foreground(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd))
        return;
    if (GetForegroundWindow() == hwnd)
        return;
    if (SetForegroundWindow(hwnd))
        return;
    DWORD fg_tid = GetWindowThreadProcessId(GetForegroundWindow(), NULL);
    DWORD my_tid = GetCurrentThreadId();
    if (fg_tid && fg_tid != my_tid)
        AttachThreadInput(my_tid, fg_tid, TRUE);
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    if (fg_tid && fg_tid != my_tid)
        AttachThreadInput(my_tid, fg_tid, FALSE);
}

static void show_main_window(HWND hwnd)
{
    if (hwnd == g_main)
        unsilence(hwnd);
    if (IsIconic(hwnd))
        ShowWindow(hwnd, SW_RESTORE);
    else
        ShowWindow(hwnd, SW_SHOW);
    force_foreground(hwnd);
}

/* ---------------- Settings: device readiness + updates ------------------ */

enum {
    SET_ACT_NONE = 0,
    SET_ACT_REFRESH,
    SET_ACT_UPDATE,
    SET_ACT_CLOSE,
    SET_ACT_STARTUP,
    SET_ACT_DESKTOP,
    SET_ACT_STARTMENU,
    SET_ACT_REPO
};

#define SETTINGS_REPO_LABEL "LightMonitor on GitHub"
#define SETTINGS_REPO_URL "https://github.com/LightSuite/LightMonitor"

enum {
    SET_UPD_IDLE = 0,
    SET_UPD_CHECKING,
    SET_UPD_UP_TO_DATE,
    SET_UPD_AVAILABLE,
    SET_UPD_DOWNLOADING,
    SET_UPD_VERIFYING,
    SET_UPD_INSTALLING,
    SET_UPD_ERROR,
    SET_UPD_DONE
};

enum {
    WM_APP_UPDATE_PROGRESS = WM_APP + 10,
    WM_APP_UPDATE_DONE = WM_APP + 11
};

enum {
    UPDATE_DONE_CHECK_OK = 1,
    UPDATE_DONE_CHECK_FAIL,
    UPDATE_DONE_INSTALL_OK,
    UPDATE_DONE_INSTALL_FAIL,
    UPDATE_DONE_CANCELED
};

typedef struct {
    int state;
    int progress; /* -1 hidden, 0..100 download, -2 indeterminate */
    int update_available;
    int busy;
    int cancel_requested;
    int focus_action;
    int hover_action;
    int pressed_action;
    char status[256];
    char detail[256];
    char current_version[UPDATER_VERSION_MAX];
    char latest_version[UPDATER_VERSION_MAX];
    UPDATER_RELEASE release;
    char downloaded_path[MAX_PATH * 2];
    char device_summary[128];
    char device_value[4][192];
    int device_severity[4];
    char device_hint[192];
    int device_bad;
    RECT rc_refresh, rc_update;
    RECT rc_header_card, rc_device_card, rc_general_card, rc_update_card, rc_about_card;
    RECT rc_progress;
    RECT rc_rows[4];
    RECT rc_toggle[3];
    RECT rc_repo;
} SETTINGS_UI;

static SETTINGS_UI g_settings;
static HWND g_settings_hwnd;
static UPDATER_BACKEND g_test_update_backend;
static int g_test_update_backend_set;
static volatile LONG g_update_cancel;
static volatile LONG g_update_worker;
static char g_bg_error[UPDATER_ERROR_MAX];
static UPDATER_RELEASE g_bg_release;

/* Tests/harness inject a fake backend (no sockets/processes); the shipped app
   only uses updater_real_backend(), which refuses network in DEV mode. */
static void __attribute__((unused)) update_test_set_backend(const UPDATER_BACKEND *b)
{
    if (b) {
        g_test_update_backend = *b;
        g_test_update_backend_set = 1;
    } else {
        memset(&g_test_update_backend, 0, sizeof(g_test_update_backend));
        g_test_update_backend_set = 0;
    }
}

static const UPDATER_BACKEND *settings_backend(void)
{
    return g_test_update_backend_set ? &g_test_update_backend : updater_real_backend();
}

static void settings_copy(char *dst, size_t dstsz, const char *src)
{
    size_t n;
    if (!dst || dstsz == 0)
        return;
    if (!src)
        src = "";
    n = strlen(src);
    if (n >= dstsz)
        n = dstsz - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static int settings_has_installable(const SETTINGS_UI *s)
{
    return s->release.has_setup && s->release.setup_url[0] && s->release.setup_sha_url[0];
}

static int settings_has_portable(const SETTINGS_UI *s)
{
    return s->release.has_portable && s->release.portable_url[0] &&
           s->release.portable_sha_url[0];
}

static int settings_update_dir(char *out, size_t outsz)
{
    char base[MAX_PATH * 2];
    DWORD n;
    if (g_dev) {
        char tmp[MAX_PATH];
        DWORD tn = GetTempPathA(sizeof(tmp), tmp);
        if (tn == 0 || tn >= sizeof(tmp))
            return 0;
        snprintf(base, sizeof(base), "%sLightMonitorDEV-update-%lu", tmp,
                 (unsigned long)GetCurrentProcessId());
    } else {
        n = GetEnvironmentVariableA("LOCALAPPDATA", base, sizeof(base));
        if (n == 0 || n >= sizeof(base))
            return 0;
        strncat(base, "\\LightMonitor\\updates", sizeof(base) - strlen(base) - 1);
    }
    if (strlen(base) >= outsz)
        return 0;
    strcpy(out, base);
    SHCreateDirectoryExA(NULL, out, NULL);
    {
        DWORD attr = GetFileAttributesA(out);
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY))
            return 0;
    }
    return 1;
}

static void settings_clean_updates_dir(const char *dir)
{
    char pattern[MAX_PATH * 4];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        if (_stricmp(fd.cFileName, "LightMonitor-update-helper.exe") == 0)
            continue;
        {
            char path[MAX_PATH * 3];
            snprintf(path, sizeof(path), "%s\\%s", dir, fd.cFileName);
            SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
            DeleteFileA(path);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static void updates_cleanup_on_start(void)
{
    char base[MAX_PATH * 2];
    DWORD n;
    if (g_dev)
        return;
    n = GetEnvironmentVariableA("LOCALAPPDATA", base, sizeof(base));
    if (n == 0 || n >= sizeof(base))
        return;
    strncat(base, "\\LightMonitor\\updates", sizeof(base) - strlen(base) - 1);
    settings_clean_updates_dir(base);
}

static void settings_refresh_device_check(void)
{
    SETTINGS_UI *s = &g_settings;
    DWORD cur = 0, max = 0;
    int bad = 0;
    if (g_mon_info_count > 0) {
        const char *name = (g_selected_mon >= 0 && g_selected_mon < g_mon_info_count)
                               ? g_mon_infos[g_selected_mon].name
                               : g_monitor_name;
        snprintf(s->device_value[0], sizeof(s->device_value[0]), "%d detected - %s",
                 g_mon_info_count, name && name[0] ? name : "monitor");
        s->device_severity[0] = 2;
    } else {
        settings_copy(s->device_value[0], sizeof(s->device_value[0]), "None detected");
        s->device_severity[0] = 0;
        bad = 1;
    }
    if (!g_mon_ok) {
        settings_copy(s->device_value[1], sizeof(s->device_value[1]),
                      "Monitor handle unavailable");
        s->device_severity[1] = 0;
        bad = 1;
    } else if (vcp_get(0x10, &cur, &max)) {
        snprintf(s->device_value[1], sizeof(s->device_value[1]),
                 "Responding - VCP 0x10 reads %lu/%lu", (unsigned long)cur,
                 (unsigned long)max);
        s->device_severity[1] = 2;
    } else {
        settings_copy(s->device_value[1], sizeof(s->device_value[1]),
                      "No response - DDC/CI disabled or blocked");
        s->device_severity[1] = 0;
        bad = 1;
    }
    if (g_mag_ok) {
        settings_copy(s->device_value[2], sizeof(s->device_value[2]),
                      "Available - magnification layer ready");
        s->device_severity[2] = 2;
    } else {
        settings_copy(s->device_value[2], sizeof(s->device_value[2]),
                      "Unavailable - software color disabled");
        s->device_severity[2] = 1;
    }
    settings_copy(s->device_value[3], sizeof(s->device_value[3]),
                  "Standard user - no administrator required");
    s->device_severity[3] = 2;
    s->device_bad = bad;
    if (bad) {
        settings_copy(s->device_summary, sizeof(s->device_summary),
                      "Needs attention - check device access");
        settings_copy(s->device_hint, sizeof(s->device_hint),
                      "Enable DDC/CI in the monitor OSD, check the cable, then Refresh check.");
    } else {
        settings_copy(s->device_summary, sizeof(s->device_summary),
                      "Ready - device check passed");
        settings_copy(s->device_hint, sizeof(s->device_hint),
                      "Hardware controls and software color are available.");
    }
}

static void settings_set_version(void)
{
    snprintf(g_settings.current_version, sizeof(g_settings.current_version), "%s",
             LIGHTMONITOR_VERSION_ANSI);
}

static void settings_apply_check(int ok, const UPDATER_RELEASE *rel, const char *err)
{
    SETTINGS_UI *s = &g_settings;
    s->busy = 0;
    s->progress = -1;
    s->cancel_requested = 0;
    if (!ok || !rel) {
        s->state = SET_UPD_ERROR;
        settings_copy(s->status, sizeof(s->status), "Update check failed");
        settings_copy(s->detail, sizeof(s->detail),
                      err && err[0] ? err : "Could not check GitHub releases.");
        s->update_available = 0;
        return;
    }
    s->release = *rel;
    s->update_available = rel->update_available;
    settings_copy(s->latest_version, sizeof(s->latest_version), rel->latest_version);
    if (rel->update_available) {
        s->state = SET_UPD_AVAILABLE;
        snprintf(s->status, sizeof(s->status), "Update available: v%s",
                 rel->latest_version);
        if (settings_has_installable(s))
            settings_copy(s->detail, sizeof(s->detail),
                          "Setup installer found; SHA-256 is verified before running.");
        else if (settings_has_portable(s))
            settings_copy(s->detail, sizeof(s->detail),
                          "Portable package found; SHA-256 is verified before extraction.");
        else
            settings_copy(s->detail, sizeof(s->detail),
                          "Release has no package with a SHA-256 sidecar.");
    } else {
        s->state = SET_UPD_UP_TO_DATE;
        snprintf(s->status, sizeof(s->status), "Up to date - v%s is the latest version",
                 LIGHTMONITOR_VERSION_ANSI);
        settings_copy(s->detail, sizeof(s->detail),
                      "Update checks run only when you click Check for updates.");
    }
}

static void settings_apply_install(int ok, int canceled, const char *err)
{
    SETTINGS_UI *s = &g_settings;
    s->busy = 0;
    s->progress = -1;
    s->cancel_requested = 0;
    s->downloaded_path[0] = '\0';
    if (ok) {
        s->state = SET_UPD_DONE;
        s->update_available = 0;
        settings_copy(s->status, sizeof(s->status), "Update installed.");
        settings_copy(s->detail, sizeof(s->detail),
                      "LightMonitor will restart in the new version.");
        return;
    }
    if (canceled) {
        s->state = SET_UPD_AVAILABLE;
        settings_copy(s->status, sizeof(s->status), "Download canceled.");
        settings_copy(s->detail, sizeof(s->detail), "");
        return;
    }
    s->state = SET_UPD_ERROR;
    settings_copy(s->status, sizeof(s->status), "Update failed");
    settings_copy(s->detail, sizeof(s->detail),
                  err && err[0] ? err : "The update could not be installed.");
}

static void settings_download_progress(void *pc, int percent)
{
    SETTINGS_UI *s = &g_settings;
    (void)pc;
    if (InterlockedCompareExchange(&g_update_worker, 0, 0)) {
        HWND hwnd = g_settings_hwnd;
        int code = percent;
        if (percent < 0)
            code = percent == -1 ? 101 : 102;
        if (hwnd && IsWindow(hwnd))
            PostMessageA(hwnd, WM_APP_UPDATE_PROGRESS, (WPARAM)code, 0);
        return;
    }
    if (percent == -1) {
        s->state = SET_UPD_VERIFYING;
        s->progress = -1;
        settings_copy(s->status, sizeof(s->status), "Verifying SHA-256...");
    } else if (percent == -2) {
        s->state = SET_UPD_DOWNLOADING;
        s->progress = -2;
        settings_copy(s->status, sizeof(s->status), "Downloading update...");
    } else {
        s->state = SET_UPD_DOWNLOADING;
        s->progress = percent;
        snprintf(s->status, sizeof(s->status), "Downloading update... %d%%", percent);
    }
    if (g_settings_hwnd)
        InvalidateRect(g_settings_hwnd, NULL, FALSE);
}

static int settings_install_fetch(const UPDATER_RELEASE *rel, int in_worker,
                                  int *was_canceled, char *err, size_t errsz)
{
    const UPDATER_BACKEND *b = settings_backend();
    const char *name = NULL, *url = NULL, *sha_url = NULL;
    char dir[MAX_PATH * 2], dest[MAX_PATH * 3], base[UPDATER_NAME_MAX];
    const char *p;
    int use_setup = 0;
    int ok;
    if (err && errsz)
        err[0] = '\0';
    if (was_canceled)
        *was_canceled = 0;
    if (rel->has_setup && rel->setup_url[0] && rel->setup_sha_url[0]) {
        use_setup = 1;
        name = rel->setup_name;
        url = rel->setup_url;
        sha_url = rel->setup_sha_url;
    } else if (rel->has_portable && rel->portable_url[0] && rel->portable_sha_url[0]) {
        use_setup = 0;
        name = rel->portable_name;
        url = rel->portable_url;
        sha_url = rel->portable_sha_url;
    } else {
        settings_copy(err, errsz,
                      "Release has no installable asset with a SHA-256 sidecar.");
        return 0;
    }
    if (!settings_update_dir(dir, sizeof(dir))) {
        settings_copy(err, errsz, "Could not create the update download folder.");
        return 0;
    }
    settings_clean_updates_dir(dir);
    p = name;
    for (const char *q = name; q && *q; ++q)
        if (*q == '\\' || *q == '/')
            p = q + 1;
    if (!p || !*p || strstr(p, "..") || strlen(p) >= sizeof(base)) {
        settings_copy(err, errsz, "Release asset name is invalid.");
        return 0;
    }
    strcpy(base, p);
    if (strlen(dir) + strlen(base) + 2 >= sizeof(dest)) {
        settings_copy(err, errsz, "Update download path is too long.");
        return 0;
    }
    snprintf(dest, sizeof(dest), "%s\\%s", dir, base);
    if (in_worker)
        PostMessageA(g_settings_hwnd, WM_APP_UPDATE_PROGRESS, 102, 0);
    ok = updater_download_and_verify(b, url, sha_url, dest,
                                     settings_download_progress, NULL, &g_update_cancel,
                                     err, errsz);
    if (!ok) {
        int canceled = InterlockedCompareExchange(&g_update_cancel, 0, 0) != 0;
        DeleteFileA(dest);
        if (was_canceled)
            *was_canceled = canceled;
        return 0;
    }
    if (in_worker) {
        PostMessageA(g_settings_hwnd, WM_APP_UPDATE_PROGRESS, 103, 0);
    } else {
        g_settings.state = SET_UPD_INSTALLING;
        g_settings.progress = -1;
        settings_copy(g_settings.status, sizeof(g_settings.status), "Installing update...");
        if (g_settings_hwnd)
            InvalidateRect(g_settings_hwnd, NULL, FALSE);
    }
    ok = use_setup ? b->run_setup(b->ctx, dest, err, errsz)
                   : b->install_portable(b->ctx, dest, err, errsz);
    if (!ok) {
        DeleteFileA(dest);
        return 0;
    }
    if (use_setup) {
        SetFileAttributesA(dest, FILE_ATTRIBUTE_NORMAL);
        DeleteFileA(dest);
    }
    if (was_canceled)
        *was_canceled = 0;
    return 1;
}

static DWORD WINAPI settings_check_thread(LPVOID unused)
{
    UPDATER_RELEASE rel;
    char err[UPDATER_ERROR_MAX] = "";
    int ok;
    (void)unused;
    memset(&rel, 0, sizeof(rel));
    ok = updater_check(settings_backend(), LIGHTMONITOR_VERSION_ANSI, &rel, err,
                       sizeof(err));
    if (ok)
        g_bg_release = rel;
    else
        settings_copy(g_bg_error, sizeof(g_bg_error), err);
    InterlockedExchange(&g_update_worker, 0);
    if (g_settings_hwnd && IsWindow(g_settings_hwnd))
        PostMessageA(g_settings_hwnd, WM_APP_UPDATE_DONE,
                     ok ? UPDATE_DONE_CHECK_OK : UPDATE_DONE_CHECK_FAIL, 0);
    return 0;
}

static DWORD WINAPI settings_install_thread(LPVOID unused)
{
    UPDATER_RELEASE rel = g_bg_release;
    char err[UPDATER_ERROR_MAX] = "";
    int canceled = 0;
    int ok;
    (void)unused;
    ok = settings_install_fetch(&rel, 1, &canceled, err, sizeof(err));
    settings_copy(g_bg_error, sizeof(g_bg_error), err);
    InterlockedExchange(&g_update_worker, 0);
    if (g_settings_hwnd && IsWindow(g_settings_hwnd))
        PostMessageA(g_settings_hwnd, WM_APP_UPDATE_DONE,
                     ok ? UPDATE_DONE_INSTALL_OK
                        : (canceled ? UPDATE_DONE_CANCELED : UPDATE_DONE_INSTALL_FAIL),
                     0);
    return 0;
}

static void settings_start_check(HWND hwnd)
{
    SETTINGS_UI *s = &g_settings;
    if (s->busy || s->state == SET_UPD_CHECKING || s->state == SET_UPD_DOWNLOADING ||
        s->state == SET_UPD_VERIFYING || s->state == SET_UPD_INSTALLING)
        return;
    s->state = SET_UPD_CHECKING;
    s->progress = -1;
    s->busy = 1;
    s->update_available = 0;
    s->downloaded_path[0] = '\0';
    settings_copy(s->status, sizeof(s->status), "Checking for updates...");
    settings_copy(s->detail, sizeof(s->detail),
                  "Querying GitHub releases for LightSuite/LightMonitor.");
    if (hwnd)
        InvalidateRect(hwnd, NULL, FALSE);
    if (g_dev) {
        /* DEV production uses the real backend, which refuses network; test
           harnesses inject a local fake backend and drive this synchronously. */
        UPDATER_RELEASE rel;
        char err[UPDATER_ERROR_MAX] = "";
        int ok;
        memset(&rel, 0, sizeof(rel));
        ok = updater_check(settings_backend(), LIGHTMONITOR_VERSION_ANSI, &rel, err,
                           sizeof(err));
        settings_apply_check(ok, &rel, err);
        if (hwnd)
            InvalidateRect(hwnd, NULL, FALSE);
        return;
    }
    InterlockedExchange(&g_update_cancel, 0);
    InterlockedExchange(&g_update_worker, 1);
    {
        HANDLE th = CreateThread(NULL, 0, settings_check_thread, NULL, 0, NULL);
        if (th) {
            CloseHandle(th);
        } else {
            InterlockedExchange(&g_update_worker, 0);
            s->busy = 0;
            s->state = SET_UPD_ERROR;
            settings_copy(s->status, sizeof(s->status), "Update check failed");
            settings_copy(s->detail, sizeof(s->detail),
                          "Could not start the update check worker.");
        }
    }
}

static void settings_start_install(HWND hwnd)
{
    SETTINGS_UI *s = &g_settings;
    if (s->busy || !s->update_available || s->state == SET_UPD_DONE)
        return;
    if (!settings_has_installable(s) && !settings_has_portable(s)) {
        s->state = SET_UPD_ERROR;
        settings_copy(s->status, sizeof(s->status), "Update failed");
        settings_copy(s->detail, sizeof(s->detail),
                      "Release has no installable asset with a SHA-256 sidecar.");
        if (hwnd)
            InvalidateRect(hwnd, NULL, FALSE);
        return;
    }
    s->state = SET_UPD_DOWNLOADING;
    s->progress = 0;
    s->busy = 1;
    s->cancel_requested = 0;
    settings_copy(s->status, sizeof(s->status), "Preparing update...");
    settings_copy(s->detail, sizeof(s->detail),
                  "Downloading and verifying the release package.");
    InterlockedExchange(&g_update_cancel, 0);
    g_bg_release = s->release;
    if (hwnd)
        InvalidateRect(hwnd, NULL, FALSE);
    if (g_dev) {
        char err[UPDATER_ERROR_MAX] = "";
        int canceled = 0;
        int ok;
        InterlockedExchange(&g_update_worker, 0);
        ok = settings_install_fetch(&s->release, 0, &canceled, err, sizeof(err));
        settings_apply_install(ok, canceled, err);
        if (hwnd)
            InvalidateRect(hwnd, NULL, FALSE);
        return;
    }
    InterlockedExchange(&g_update_worker, 1);
    {
        HANDLE th = CreateThread(NULL, 0, settings_install_thread, NULL, 0, NULL);
        if (th) {
            CloseHandle(th);
        } else {
            InterlockedExchange(&g_update_worker, 0);
            settings_apply_install(0, 0, "Could not start the update worker.");
        }
    }
}

static void settings_cancel_download(HWND hwnd)
{
    SETTINGS_UI *s = &g_settings;
    if (!s->busy || (s->state != SET_UPD_DOWNLOADING && s->state != SET_UPD_VERIFYING))
        return;
    InterlockedExchange(&g_update_cancel, 1);
    s->cancel_requested = 1;
    settings_copy(s->status, sizeof(s->status), "Canceling download...");
    if (hwnd)
        InvalidateRect(hwnd, NULL, FALSE);
}

static INT_PTR settings_handle_update_message(UINT msg, WPARAM wp)
{
    SETTINGS_UI *s = &g_settings;
    if (msg == WM_APP_UPDATE_PROGRESS) {
        int code = (int)wp;
        if (code >= 0 && code <= 100) {
            s->state = SET_UPD_DOWNLOADING;
            s->progress = code;
            snprintf(s->status, sizeof(s->status), "Downloading update... %d%%", code);
        } else if (code == 101) {
            s->state = SET_UPD_VERIFYING;
            s->progress = -1;
            settings_copy(s->status, sizeof(s->status), "Verifying SHA-256...");
        } else if (code == 102) {
            s->state = SET_UPD_DOWNLOADING;
            s->progress = -2;
            settings_copy(s->status, sizeof(s->status), "Downloading update...");
        } else if (code == 103) {
            s->state = SET_UPD_INSTALLING;
            s->progress = -1;
            settings_copy(s->status, sizeof(s->status), "Installing update...");
        }
        if (g_settings_hwnd)
            InvalidateRect(g_settings_hwnd, NULL, FALSE);
        return 1;
    }
    if (msg == WM_APP_UPDATE_DONE) {
        switch (wp) {
        case UPDATE_DONE_CHECK_OK:
            settings_apply_check(1, &g_bg_release, "");
            break;
        case UPDATE_DONE_CHECK_FAIL:
            settings_apply_check(0, NULL, g_bg_error);
            break;
        case UPDATE_DONE_INSTALL_OK:
            settings_apply_install(1, 0, "");
            if (g_settings_hwnd)
                InvalidateRect(g_settings_hwnd, NULL, FALSE);
            if (g_main && IsWindow(g_main))
                PostMessageA(g_main, WM_APP_QUIT, 0, 0);
            return 1;
        case UPDATE_DONE_CANCELED:
            settings_apply_install(0, 1, "");
            break;
        default:
            settings_apply_install(0, 0, g_bg_error);
            break;
        }
        if (g_settings_hwnd)
            InvalidateRect(g_settings_hwnd, NULL, FALSE);
        return 1;
    }
    return 0;
}

static int settings_has_install_asset(const SETTINGS_UI *s)
{
    return s->update_available && s->state != SET_UPD_DONE &&
           (settings_has_installable(s) || settings_has_portable(s));
}

static int settings_action_enabled(const SETTINGS_UI *s, int act)
{
    int busy = s->busy || s->state == SET_UPD_CHECKING || s->state == SET_UPD_DOWNLOADING ||
               s->state == SET_UPD_VERIFYING || s->state == SET_UPD_INSTALLING;
    switch (act) {
    case SET_ACT_REFRESH:
        return !busy;
    case SET_ACT_UPDATE:
        if (s->state == SET_UPD_DOWNLOADING || s->state == SET_UPD_VERIFYING)
            return 1;
        return !busy && s->state != SET_UPD_DONE;
    case SET_ACT_CLOSE:
        return !busy;
    case SET_ACT_STARTUP:
    case SET_ACT_DESKTOP:
    case SET_ACT_STARTMENU:
    case SET_ACT_REPO:
        return 1;
    default:
        return 0;
    }
}

static const char *settings_update_label(const SETTINGS_UI *s)
{
    switch (s->state) {
    case SET_UPD_CHECKING:
        return "Checking...";
    case SET_UPD_DOWNLOADING:
    case SET_UPD_VERIFYING:
        return s->cancel_requested ? "Canceling..." : "Cancel download";
    case SET_UPD_INSTALLING:
        return "Installing...";
    case SET_UPD_DONE:
        return "Update installed";
    case SET_UPD_ERROR:
        if (settings_has_install_asset(s))
            return "Download & install";
        return "Retry check";
    default:
        return settings_has_install_asset(s) ? "Download & install" : "Check for updates";
    }
}

static int ui_text_width(HFONT font, const char *text)
{
    SIZE sz = { 0, 0 };
    HDC dc;
    HGDIOBJ old;
    if (!font || !text || !*text)
        return 0;
    dc = GetDC(NULL);
    if (!dc)
        return 0;
    old = SelectObject(dc, font);
    GetTextExtentPoint32A(dc, text, lstrlenA(text), &sz);
    SelectObject(dc, old);
    ReleaseDC(NULL, dc);
    return sz.cx;
}

/* Right-anchored action buttons share UI_BUTTON_RIGHT_INSET; width is the
 * measured label plus UI_BUTTON_PAD_X on both sides, never below min_logical_w. */
static int ui_button_width(HFONT font, const char *label, int min_logical_w)
{
    int min_w = S(min_logical_w);
    int fit_w = ui_text_width(font, label) + S(2 * UI_BUTTON_PAD_X);
    return fit_w > min_w ? fit_w : min_w;
}

static int settings_update_has_progress(const SETTINGS_UI *s)
{
    return s->state == SET_UPD_DOWNLOADING || s->state == SET_UPD_VERIFYING ||
           s->state == SET_UPD_INSTALLING;
}

/* All Settings action buttons share one width (the longest adaptive label plus
 * button padding, with a sane minimum) and stay right-anchored and 32px tall. */
static int settings_button_width(void)
{
    static const char *const labels[] = {
        "Check for updates", "Retry check", "Checking...", "Download & install",
        "Cancel download", "Canceling...", "Installing...", "Update installed",
        "Refresh check"
    };
    int width = S(UI_SETTINGS_BUTTON_MIN_W);
    for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); ++i) {
        int fit = ui_button_width(g_font, labels[i], 0);
        if (fit > width)
            width = fit;
    }
    return width;
}

static void settings_layout(SETTINGS_UI *s, int w, int h)
{
    const int cx = S(UI_CARD_X);
    const int content_l = cx + S(UI_CARD_INSET);
    const int content_r = w - cx - S(UI_CARD_INSET);
    const int btn_right = w - S(UI_BUTTON_RIGHT_INSET);
    const int pad_y = S(UI_SETTINGS_CARD_PAD_Y);
    const int title_h = S(UI_TITLE_ROW_H);
    const int header_top = S(UI_HEADER_Y);
    const int header_h = S(UI_HEADER_CARD_H);
    const int device_top = header_top + header_h + S(UI_CARD_GAP);
    const int device_h = S(UI_DEVICE_CARD_H);
    const int general_top = device_top + device_h + S(UI_CARD_GAP);
    const int general_h = S(UI_GENERAL_CARD_H);
    const int update_top = general_top + general_h + S(UI_CARD_GAP);
    const int update_h = S(UI_UPDATE_CARD_PROGRESS_H);
    const int about_top = update_top + update_h + S(UI_CARD_GAP);
    const int about_h = S(UI_ABOUT_CARD_H);
    const int button_w = settings_button_width();
    const int repo_text_w = ui_text_width(g_font, SETTINGS_REPO_LABEL);
    const int repo_w = repo_text_w + S(24) > S(96) ? repo_text_w + S(24) : S(96);
    int rows_top, i;
    (void)h;
    s->rc_header_card = (RECT){ cx, header_top, w - cx, header_top + header_h };
    s->rc_device_card = (RECT){ cx, device_top, w - cx, device_top + device_h };
    s->rc_general_card = (RECT){ cx, general_top, w - cx, general_top + general_h };
    s->rc_update_card = (RECT){ cx, update_top, w - cx, update_top + update_h };
    s->rc_about_card = (RECT){ cx, about_top, w - cx, about_top + about_h };
    s->rc_refresh = (RECT){ btn_right - button_w, device_top + pad_y, btn_right,
                            device_top + pad_y + title_h };
    s->rc_update = (RECT){ btn_right - button_w, update_top + pad_y, btn_right,
                           update_top + pad_y + title_h };
    {
        int y = general_top + pad_y + title_h + S(UI_TITLE_GAP);
        for (i = 0; i < 3; ++i) {
            s->rc_toggle[i] = (RECT){ content_l, y + i * S(UI_SETTING_ROW_H), content_r,
                                      y + (i + 1) * S(UI_SETTING_ROW_H) };
        }
    }
    {
        int y = about_top + about_h - pad_y - S(UI_BUTTON_H);
        s->rc_repo = (RECT){ btn_right - repo_w, y, btn_right, y + S(UI_BUTTON_H) };
    }
    rows_top = device_top + pad_y + title_h + S(UI_TITLE_GAP) + S(UI_BODY_LINE_H) +
               S(UI_LINE_GAP);
    for (i = 0; i < 4; ++i) {
        int y = rows_top + i * S(UI_ROW_H);
        s->rc_rows[i] = (RECT){ content_l, y, content_r, y + S(UI_ROW_H) };
    }
    s->rc_progress = (RECT){ 0, 0, 0, 0 };
    if (settings_update_has_progress(s)) {
        int status_top = update_top + pad_y + title_h + S(UI_TITLE_GAP);
        int detail_bottom = status_top + S(UI_BODY_LINE_H) + S(UI_LINE_GAP) + S(UI_SMALL_LINE_H);
        int progress_top = detail_bottom + S(UI_PROGRESS_GAP);
        s->rc_progress = (RECT){ content_l, progress_top, content_r,
                                 progress_top + S(UI_PROGRESS_H) };
    }
}

static int settings_rect_has(const RECT *r, POINT p)
{
    return p.x >= r->left - S(3) && p.x < r->right + S(3) &&
           p.y >= r->top - S(3) && p.y < r->bottom + S(3);
}

static int settings_hit(const SETTINGS_UI *s, POINT p)
{
    if (settings_rect_has(&s->rc_refresh, p))
        return SET_ACT_REFRESH;
    if (settings_rect_has(&s->rc_update, p))
        return SET_ACT_UPDATE;
    if (settings_rect_has(&s->rc_repo, p))
        return SET_ACT_REPO;
    for (int i = 0; i < 3; ++i) {
        const RECT *r = &s->rc_toggle[i];
        if (p.x >= r->left && p.x < r->right && p.y >= r->top && p.y < r->bottom)
            return SET_ACT_STARTUP + i;
    }
    return SET_ACT_NONE;
}

static COLORREF settings_severity_color(int sev)
{
    if (sev == 2)
        return T.good;
    if (sev == 1)
        return T.warn;
    return T.bad;
}

static COLORREF settings_status_color(const SETTINGS_UI *s)
{
    if (s->state == SET_UPD_ERROR)
        return T.bad;
    if (s->state == SET_UPD_DONE)
        return T.good;
    if (s->state == SET_UPD_AVAILABLE || s->state == SET_UPD_DOWNLOADING ||
        s->state == SET_UPD_VERIFYING || s->state == SET_UPD_INSTALLING)
        return T.accent;
    return T.text2;
}

static void settings_paint(HDC target, int w, int h, const SETTINGS_UI *s)
{
    SETTINGS_UI tmp = *s;
    CANVAS c;
    const int left = S(UI_CARD_X + UI_CARD_INSET);
    const int right = w - S(UI_CARD_X + UI_CARD_INSET);
    const int pad_y = S(UI_SETTINGS_CARD_PAD_Y);
    const int title_h = S(UI_TITLE_ROW_H);
    const int focus_now = g_settings_hwnd && focus_visible(g_settings_hwnd);
    char subtitle[96];
    if (!canvas_begin(&c, target, w, h, T.bg))
        return;
    settings_layout(&tmp, w, h);

    /* Header card: title 20 display + small subtitle (caption X dismisses). */
    ui_draw_card(&c, tmp.rc_header_card.left, tmp.rc_header_card.top, tmp.rc_header_card.right,
                 tmp.rc_header_card.bottom);
    {
        int text_left = tmp.rc_header_card.left + S(UI_CARD_INSET);
        int text_right = right;
        int title_top = tmp.rc_header_card.top + pad_y;
        int sub_top = title_top + S(UI_HEADER_TITLE_H) + S(UI_HEADER_TEXT_GAP);
        canvas_text_font(&c, g_font_header, "Settings",
                         (RECT){ text_left, title_top, text_right,
                                 title_top + S(UI_HEADER_TITLE_H) }, DT_LEFT, T.text);
        snprintf(subtitle, sizeof(subtitle), "Device readiness, integration and updates - LightMonitor v%s%s",
                 LIGHTMONITOR_VERSION_ANSI, g_dev ? " (DEV)" : "");
        canvas_text_font(&c, g_font_small_ui, subtitle,
                         (RECT){ text_left, sub_top, text_right, sub_top + S(UI_HEADER_SUB_H) },
                         DT_LEFT | DT_END_ELLIPSIS, T.text2);
    }

    /* Device readiness card: title row action + summary + status rows + hint. */
    ui_draw_card(&c, tmp.rc_device_card.left, tmp.rc_device_card.top, tmp.rc_device_card.right,
                 tmp.rc_device_card.bottom);
    {
        int title_top = tmp.rc_device_card.top + pad_y;
        int content_top = title_top + title_h + S(UI_TITLE_GAP);
        int hint_top = tmp.rc_rows[3].bottom + S(UI_LINE_GAP);
        canvas_text_font(&c, g_font_small_strong, "Device readiness",
                         (RECT){ left, title_top,
                                 tmp.rc_refresh.left - S(UI_TITLE_BUTTON_GAP),
                                 title_top + title_h },
                         DT_LEFT | DT_END_ELLIPSIS, T.text2);
        ui_draw_button(&c, tmp.rc_refresh, "Refresh check",
                       settings_action_enabled(s, SET_ACT_REFRESH),
                       s->pressed_action == SET_ACT_REFRESH,
                       s->hover_action == SET_ACT_REFRESH,
                       focus_now && s->focus_action == SET_ACT_REFRESH);
        canvas_text_font(&c, g_font, s->device_summary,
                         (RECT){ left, content_top, right, content_top + S(UI_BODY_LINE_H) },
                         DT_LEFT | DT_END_ELLIPSIS, s->device_bad ? T.bad : T.good);
        {
            static const char *labels[4] = { "Monitors", "DDC/CI probe", "Software color",
                                             "Permissions" };
            for (int i = 0; i < 4; ++i) {
                int row_top = tmp.rc_rows[i].top, row_bottom = tmp.rc_rows[i].bottom;
                canvas_text_w(&c, g_font_icon_small,
                              s->device_severity[i] == 2 ? GLYPH_CHECK_MARK : GLYPH_WARNING,
                              (RECT){ left, row_top, left + S(16), row_bottom }, DT_CENTER,
                              settings_severity_color(s->device_severity[i]));
                canvas_text_font(&c, g_font_small_ui, labels[i],
                                 (RECT){ left + S(22), row_top, left + S(146), row_bottom },
                                 DT_LEFT, T.text2);
                canvas_text_font(&c, g_font, s->device_value[i],
                                 (RECT){ left + S(150), row_top, right, row_bottom },
                                 DT_LEFT | DT_END_ELLIPSIS, T.text);
            }
        }
        canvas_text_font(&c, g_font_small_ui, s->device_hint,
                         (RECT){ left, hint_top, right, hint_top + S(UI_SMALL_LINE_H) },
                         DT_LEFT | DT_END_ELLIPSIS,
                         s->device_bad ? T.bad : T.text2);
    }

    /* General/Integration card: three standard 40x20 toggle rows. */
    ui_draw_card(&c, tmp.rc_general_card.left, tmp.rc_general_card.top, tmp.rc_general_card.right,
                 tmp.rc_general_card.bottom);
    {
        static const char *const labels[3] = { "Start with Windows", "Desktop shortcut",
                                               "Start Menu shortcut" };
        const int state[3] = { startup_is_enabled(), shortcut_is_enabled(SHORTCUT_DESKTOP),
                               shortcut_is_enabled(SHORTCUT_STARTMENU) };
        int title_top = tmp.rc_general_card.top + pad_y;
        canvas_text_font(&c, g_font_small_strong, "General",
                         (RECT){ left, title_top, right, title_top + title_h },
                         DT_LEFT | DT_END_ELLIPSIS, T.text2);
        for (int i = 0; i < 3; ++i) {
            const RECT *row = &tmp.rc_toggle[i];
            int act = SET_ACT_STARTUP + i;
            int tw = S(UI_TOGGLE_W), th = S(UI_TOGGLE_H);
            int tx = row->right - tw;
            int ty = row->top + (row->bottom - row->top - th) / 2;
            int hot = s->hover_action == act;
            canvas_text_font(&c, g_font, labels[i],
                             (RECT){ row->left, row->top, tx - S(12), row->bottom },
                             DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS, T.text);
            ui_draw_toggle(&c, tx, ty, state[i], hot,
                           focus_now && s->focus_action == act);
        }
    }

    /* Updates card: adaptive button in title row, status/detail below, progress in body. */
    ui_draw_card(&c, tmp.rc_update_card.left, tmp.rc_update_card.top, tmp.rc_update_card.right,
                 tmp.rc_update_card.bottom);
    {
        int title_top = tmp.rc_update_card.top + pad_y;
        int status_top = title_top + title_h + S(UI_TITLE_GAP);
        int detail_top = status_top + S(UI_BODY_LINE_H) + S(UI_LINE_GAP);
        canvas_text_font(&c, g_font_small_strong, "Updates",
                         (RECT){ left, title_top,
                                 tmp.rc_update.left - S(UI_TITLE_BUTTON_GAP),
                                 title_top + title_h },
                         DT_LEFT | DT_END_ELLIPSIS, T.text2);
        canvas_text_font(&c, g_font, s->status,
                         (RECT){ left, status_top, right, status_top + S(UI_BODY_LINE_H) },
                         DT_LEFT | DT_END_ELLIPSIS, settings_status_color(s));
        canvas_text_font(&c, g_font_small_ui, s->detail,
                         (RECT){ left, detail_top, right, detail_top + S(UI_SMALL_LINE_H) },
                         DT_LEFT | DT_END_ELLIPSIS, T.text2);
        ui_draw_button(&c, tmp.rc_update, settings_update_label(s),
                       settings_action_enabled(s, SET_ACT_UPDATE),
                       s->pressed_action == SET_ACT_UPDATE,
                       s->hover_action == SET_ACT_UPDATE,
                       focus_now && s->focus_action == SET_ACT_UPDATE);
        if (settings_update_has_progress(s)) {
            int px0 = tmp.rc_progress.left, px1 = tmp.rc_progress.right;
            int py0 = tmp.rc_progress.top, py1 = tmp.rc_progress.bottom;
            int fill_pct = s->state == SET_UPD_DOWNLOADING && s->progress >= 0 ? s->progress
                           : s->state == SET_UPD_DOWNLOADING ? 10
                           : 100;
            if (fill_pct < 0)
                fill_pct = 0;
            if (fill_pct > 100)
                fill_pct = 100;
            round_fill(&c, px0, py0, px1, py1, S(UI_PROGRESS_H / 2), T.track);
            if (fill_pct > 0) {
                int fx = px0 + (int)((long long)(px1 - px0) * fill_pct / 100);
                if (fx > px0)
                    round_fill(&c, px0, py0, fx, py1, S(UI_PROGRESS_H / 2), T.accent);
            }
        }
    }

    /* About & credits card: product/version, author, license, family/repo links. */
    ui_draw_card(&c, tmp.rc_about_card.left, tmp.rc_about_card.top, tmp.rc_about_card.right,
                 tmp.rc_about_card.bottom);
    {
        int title_top = tmp.rc_about_card.top + pad_y;
        int line1_top = title_top + title_h + S(UI_TITLE_GAP);
        int line2_top = line1_top + S(UI_BODY_LINE_H) + S(UI_LINE_GAP);
        char ver[96];
        canvas_text_font(&c, g_font_small_strong, "About & credits",
                         (RECT){ left, title_top, right, title_top + title_h },
                         DT_LEFT | DT_END_ELLIPSIS, T.text2);
        snprintf(ver, sizeof(ver), "LightMonitor %s", LIGHTMONITOR_VERSION_ANSI);
        canvas_text_font(&c, g_font, ver,
                         (RECT){ left, line1_top, right, line1_top + S(UI_BODY_LINE_H) },
                         DT_LEFT | DT_END_ELLIPSIS, T.text);
        canvas_text_font(&c, g_font_small_ui, "Created by Daniel Khadour  |  MIT License",
                         (RECT){ left, line2_top, right, line2_top + S(UI_SMALL_LINE_H) },
                         DT_LEFT | DT_END_ELLIPSIS, T.text2);
        ui_draw_button(&c, tmp.rc_repo, SETTINGS_REPO_LABEL,
                       settings_action_enabled(s, SET_ACT_REPO),
                       s->pressed_action == SET_ACT_REPO,
                       s->hover_action == SET_ACT_REPO,
                       focus_now && s->focus_action == SET_ACT_REPO);
    }
    canvas_end(&c, 0, 0);
}

static void settings_open_link(const char *url)
{
    if (g_dev || !url)
        return; /* DEV wall: explicit links blocked */
    ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
}

static void settings_do_action(HWND hwnd, SETTINGS_UI *s, int action)
{
    if (action == SET_ACT_NONE)
        return;
    if (!settings_action_enabled(s, action)) {
        if (action == SET_ACT_CLOSE && s->busy)
            return;
        return;
    }
    switch (action) {
    case SET_ACT_REFRESH:
        settings_refresh_device_check();
        if (hwnd)
            InvalidateRect(hwnd, NULL, FALSE);
        break;
    case SET_ACT_UPDATE:
        if (s->state == SET_UPD_DOWNLOADING || s->state == SET_UPD_VERIFYING) {
            settings_cancel_download(hwnd);
        } else if (settings_has_install_asset(s)) {
            settings_start_install(hwnd);
        } else {
            settings_refresh_device_check();
            settings_start_check(hwnd);
        }
        break;
    case SET_ACT_CLOSE:
        if (!s->busy) {
            if (hwnd && IsWindow(hwnd))
                DestroyWindow(hwnd);
            else
                g_settings_hwnd = NULL;
        }
        break;
    case SET_ACT_STARTUP:
        if (hwnd)
            InvalidateRect(hwnd, NULL, FALSE);
        startup_set_enabled(!startup_is_enabled());
        if (hwnd) {
            InvalidateRect(hwnd, NULL, FALSE);
            if (g_main && IsWindow(g_main)) {
                HWND ctl = GetDlgItem(g_main, ID_STARTUP);
                if (ctl)
                    InvalidateRect(ctl, NULL, FALSE);
            }
        }
        break;
    case SET_ACT_DESKTOP:
    case SET_ACT_STARTMENU: {
        int which = action == SET_ACT_DESKTOP ? SHORTCUT_DESKTOP : SHORTCUT_STARTMENU;
        shortcut_set_enabled(which, !shortcut_is_enabled(which));
        if (hwnd)
            InvalidateRect(hwnd, NULL, FALSE);
        break;
    }
    case SET_ACT_REPO:
        settings_open_link(SETTINGS_REPO_URL);
        break;
    }
}

static int settings_cycle_focus(SETTINGS_UI *s, int direction)
{
    static const int order[7] = { SET_ACT_REFRESH, SET_ACT_STARTUP, SET_ACT_DESKTOP,
                                  SET_ACT_STARTMENU, SET_ACT_UPDATE, SET_ACT_REPO,
                                  SET_ACT_CLOSE };
    int idx = 0;
    for (int i = 0; i < 7; ++i)
        if (order[i] == s->focus_action)
            idx = i;
    for (int step = 0; step < 8; ++step) {
        idx = (idx + direction + 8) % 8;
        if (settings_action_enabled(s, order[idx])) {
            s->focus_action = order[idx];
            return 1;
        }
    }
    return 0;
}

static LRESULT CALLBACK settings_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        g_settings_hwnd = hwnd;
        if (!g_settings.busy) {
            if (g_settings.state == SET_UPD_CHECKING ||
                g_settings.state == SET_UPD_DOWNLOADING ||
                g_settings.state == SET_UPD_VERIFYING ||
                g_settings.state == SET_UPD_INSTALLING) {
                g_settings.state = g_settings.update_available ? SET_UPD_AVAILABLE
                                                               : SET_UPD_IDLE;
                g_settings.progress = -1;
            }
            if (!g_settings.status[0]) {
                settings_copy(g_settings.status, sizeof(g_settings.status),
                              "Not checked yet");
                settings_copy(g_settings.detail, sizeof(g_settings.detail),
                              "Click Check for updates to query GitHub releases.");
            }
        }
        settings_set_version();
        settings_refresh_device_check();
        return 0;
    case WM_DPICHANGED:
        sync_ui_scale(hwnd, (int)HIWORD(wp), NULL, 0);
        return 0;
    case WM_DISPLAYCHANGE:
        sync_ui_scale(hwnd, 0, NULL, 0);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT rc;
        HDC dc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        settings_paint(dc, rc.right, rc.bottom, &g_settings);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE: {
        POINT pt;
        RECT rc;
        int hit;
        GetClientRect(hwnd, &rc);
        settings_layout(&g_settings, rc.right, rc.bottom);
        pt.x = GET_X_LPARAM(lp);
        pt.y = GET_Y_LPARAM(lp);
        hit = settings_hit(&g_settings, pt);
        if (hit != g_settings.hover_action) {
            g_settings.hover_action = hit;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_settings.hover_action != SET_ACT_NONE ||
            g_settings.pressed_action != SET_ACT_NONE) {
            g_settings.hover_action = SET_ACT_NONE;
            g_settings.pressed_action = SET_ACT_NONE;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt;
        RECT rc;
        int hit;
        GetClientRect(hwnd, &rc);
        settings_layout(&g_settings, rc.right, rc.bottom);
        pt.x = GET_X_LPARAM(lp);
        pt.y = GET_Y_LPARAM(lp);
        hit = settings_hit(&g_settings, pt);
        if (hit != SET_ACT_NONE && settings_action_enabled(&g_settings, hit)) {
            g_settings.focus_action = hit;
            g_settings.pressed_action = hit;
            g_settings.hover_action = hit;
            SetCapture(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT pt;
        RECT rc;
        int hit, action;
        GetClientRect(hwnd, &rc);
        settings_layout(&g_settings, rc.right, rc.bottom);
        pt.x = GET_X_LPARAM(lp);
        pt.y = GET_Y_LPARAM(lp);
        hit = settings_hit(&g_settings, pt);
        action = g_settings.pressed_action;
        g_settings.pressed_action = SET_ACT_NONE;
        if (GetCapture() == hwnd)
            ReleaseCapture();
        if (action != SET_ACT_NONE && hit == action)
            settings_do_action(hwnd, &g_settings, action);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (g_settings.pressed_action != SET_ACT_NONE) {
            g_settings.pressed_action = SET_ACT_NONE;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            settings_do_action(hwnd, &g_settings, SET_ACT_CLOSE);
            return 0;
        }
        if (wp == VK_TAB) {
            if (settings_cycle_focus(&g_settings, (GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1))
                InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (wp == VK_RETURN || wp == VK_SPACE) {
            settings_do_action(hwnd, &g_settings, g_settings.focus_action);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        return 0;
    case WM_SETTINGCHANGE:
        if (wp == SPI_SETWORKAREA ||
            (lp && lstrcmpiA((const char *)lp, "WorkArea") == 0))
            sync_ui_scale(hwnd, 0, NULL, 0);
        load_theme();
        apply_window_theme(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_CLOSE:
        if (g_settings.busy)
            return 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (g_settings_hwnd == hwnd)
            g_settings_hwnd = NULL;
        return 0;
    default:
        if (msg == WM_APP_UPDATE_PROGRESS || msg == WM_APP_UPDATE_DONE)
            return settings_handle_update_message(msg, wp);
        break;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void settings_open(HWND owner)
{
    HINSTANCE inst = GetModuleHandleA(NULL);
    WNDCLASSA wc;
    RECT rc;
    DWORD style;
    HWND hwnd;
    if (g_settings_hwnd && IsWindow(g_settings_hwnd)) {
        ShowWindow(g_settings_hwnd, SW_SHOW);
        force_foreground(g_settings_hwnd);
        return;
    }
    if (!InterlockedCompareExchange(&g_update_worker, 0, 0) && g_settings.busy) {
        g_settings.busy = 0;
        if (g_settings.state == SET_UPD_CHECKING ||
            g_settings.state == SET_UPD_DOWNLOADING ||
            g_settings.state == SET_UPD_VERIFYING ||
            g_settings.state == SET_UPD_INSTALLING) {
            g_settings.state = g_settings.update_available ? SET_UPD_AVAILABLE
                                                           : SET_UPD_IDLE;
            g_settings.progress = -1;
        }
    }
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = settings_wnd_proc;
    wc.hInstance = inst;
    wc.hIcon = g_icon_big;
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = dev_settings_class();
    if (!RegisterClassA(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return;
    if (owner && IsWindow(owner))
        sync_ui_scale(owner, 0, NULL, 0);
    style = LM_SETTINGS_WINDOW_STYLE;
    rc = window_rect_for_client_logical(UI_SETTINGS_W, UI_SETTINGS_H, g_dpi, style);
    {
        RECT work;
        HMONITOR mon = owner && IsWindow(owner)
                           ? MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST) : NULL;
        int ow = rc.right - rc.left, oh = rc.bottom - rc.top;
        int wx, wy, ww, wh;
        monitor_work_area(mon, &work);
        ww = work.right - work.left;
        wh = work.bottom - work.top;
        if (ow > ww) ow = ww;
        if (oh > wh) oh = wh;
        wx = work.left + (ww - ow) / 2;
        wy = work.top + (wh - oh) / 2;
        if (wx < work.left) wx = work.left;
        if (wy < work.top) wy = work.top;
        if (wx + ow > work.right) wx = work.right - ow;
        if (wy + oh > work.bottom) wy = work.bottom - oh;
        if (wx < work.left) wx = work.left;
        if (wy < work.top) wy = work.top;
        hwnd = CreateWindowExA(0, wc.lpszClassName, dev_settings_title(), style,
                               wx, wy, ow, oh, owner, NULL, inst, NULL);
    }
    if (!hwnd)
        return;
    g_settings_hwnd = hwnd;
    apply_window_theme(hwnd);
    ShowWindow(hwnd, SW_SHOWNORMAL);
    UpdateWindow(hwnd);
    force_foreground(hwnd);
}

/* ---------------- LightLink bus (LightSuite hub integration) -------------- */

#define LIGHTLINK_APP_KEY "monitor"

static void link_publish_state(void)
{
    LightLinkState st;
    if (g_dev)
        return; /* DEV wall: no LightLink traffic */
    char monitor[DESC_LEN];
    const char *preset = "";
    const char *input = "";
    int brightness = -1, contrast = -1;

    monitor[0] = '\0';
    if (g_mon_ok && g_monitor_name[0])
        lstrcpynA(monitor, g_monitor_name, sizeof(monitor));

    if (g_mon_ok && g_ddc_ok && g_slider_supported[0])
        brightness = (int)SendMessageA(g_trackbars[0], TBM_GETPOS, 0, 0);
    if (g_mon_ok && g_ddc_ok && g_slider_supported[1])
        contrast = (int)SendMessageA(g_trackbars[1], TBM_GETPOS, 0, 0);

    if (g_mon_ok && g_ddc_ok && g_preset_supported) {
        int sel = (int)SendMessageA(GetDlgItem(g_main, ID_PRESET), CB_GETCURSEL, 0, 0);
        if (sel >= 0 && sel < (int)(sizeof(presets) / sizeof(presets[0])))
            preset = presets[sel].name;
    }
    if (g_mon_ok && g_ddc_ok && g_input_supported) {
        int sel = (int)SendMessageA(GetDlgItem(g_main, ID_INPUT), CB_GETCURSEL, 0, 0);
        if (sel >= 0 && sel < (int)(sizeof(inputs) / sizeof(inputs[0])))
            input = inputs[sel].name;
    }

    lightlink_state_clear(&st);
    lightlink_state_set(&st, "monitor", monitor);
    lightlink_state_set_int(&st, "brightness", brightness);
    lightlink_state_set_int(&st, "contrast", contrast);
    lightlink_state_set(&st, "preset", preset);
    lightlink_state_set(&st, "input", input);
    lightlink_state_set(&st, "software", (g_mag_ok && !sw_values_are_default()) ? "1" : "0");
    lightlink_state_set_int(&st, "count", g_mon_info_count);
    lightlink_state_set(&st, "visible", g_silent ? "0" : "1");
    lightlink_publish(LIGHTLINK_APP_KEY, &st);
}

static void link_set_slider(int index, const char *arg)
{
    char *end = NULL;
    long value;
    if (!g_mon_ok || !g_ddc_ok || !g_slider_supported[index] || !arg)
        return;
    while (*arg == ' ' || *arg == '\t')
        arg++;
    if (!*arg)
        return;
    value = strtol(arg, &end, 10);
    if (end == arg)
        return;
    if (value < 0) value = 0;
    if (value > 100) value = 100;
    SendMessageA(g_trackbars[index], TBM_SETPOS, TRUE, (LPARAM)value);
    update_value_label(index, (int)value);
    g_dirty[index] = 0;
    apply_slider(index);
}

static void link_cycle_combo(HWND hwnd, int id, int count)
{
    HWND combo = GetDlgItem(hwnd, id);
    if (!combo)
        return;
    int sel = (int)SendMessageA(combo, CB_GETCURSEL, 0, 0);
    int next = (sel >= 0 && sel < count - 1) ? sel + 1 : 0;
    SendMessageA(combo, CB_SETCURSEL, (WPARAM)next, 0);
    InvalidateRect(combo, NULL, TRUE);
    SendMessageA(hwnd, WM_COMMAND, MAKEWPARAM(id, CBN_SELCHANGE), (LPARAM)combo);
}

static void link_command_handler(const char *cmd, const char *arg, void *user)
{
    HWND hwnd = (HWND)user;
    if (g_dev || !cmd || !hwnd || !IsWindow(hwnd))
        return;
    if (strcmp(cmd, "brightness_set") == 0) {
        link_set_slider(0, arg);
    } else if (strcmp(cmd, "contrast_set") == 0) {
        link_set_slider(1, arg);
    } else if (strcmp(cmd, "preset_next") == 0) {
        if (g_mon_ok && g_ddc_ok && g_preset_supported)
            link_cycle_combo(hwnd, ID_PRESET,
                             (int)(sizeof(presets) / sizeof(presets[0])));
    } else if (strcmp(cmd, "input_next") == 0) {
        if (g_mon_ok && g_ddc_ok && g_input_supported)
            link_cycle_combo(hwnd, ID_INPUT,
                             (int)(sizeof(inputs) / sizeof(inputs[0])));
    } else if (strcmp(cmd, "refresh") == 0) {
        refresh_all(hwnd);
    } else if (strcmp(cmd, "show_window") == 0) {
        show_main_window(hwnd);
    }
}

static void link_tick(HWND hwnd)
{
    if (g_dev)
        return; /* DEV wall: never poll or publish on the LightLink bus */
    lightlink_poll_commands(LIGHTLINK_APP_KEY, link_command_handler, (void *)hwnd);
    link_publish_state();
}

/* ---------------- custom tray flyout (original compact layout) ------------ */

enum {
    TRAY_ROW_OPEN = 1,
    TRAY_ROW_REFRESH,
    TRAY_HIT_RESET = 20,
    TRAY_HIT_CONFIRM_YES,
    TRAY_HIT_CONFIRM_NO,
    TRAY_HIT_HW_BASE = 30,
    TRAY_HIT_SCROLLBAR = 90
};
#define QUICK_SLIDER_COUNT 2
#define TRAY_ROW_MAX 2
#define TIMER_FLYOUT_APPLY 4
#define TIMER_FLYOUT_WATCH 5

typedef struct {
    HWND        hwnd;
    int         width, height;
    int         content_h, scroll_y, scroll_max;
    int         hover;
    int         chosen;
    int         done;
    int         armed;
    int         dragging;
    int         scroll_drag_off;
    int         hw_val[QUICK_SLIDER_COUNT];
    int         hw_supported[QUICK_SLIDER_COUNT];
    int         hw_enabled[QUICK_SLIDER_COUNT];
    int         hw_dirty[QUICK_SLIDER_COUNT];
    int         reset_on;
    int         confirm_reset;
    int         row_id[TRAY_ROW_MAX];
    const char *row_label[TRAY_ROW_MAX];
    const wchar_t *row_glyph[TRAY_ROW_MAX];
    RECT        rc_rows[TRAY_ROW_MAX];
    int         row_count;
    char        status[256];
    RECT        rc_card;
    RECT        rc_hw_label[QUICK_SLIDER_COUNT];
    RECT        rc_hw_track[QUICK_SLIDER_COUNT];
    RECT        rc_hw_hit[QUICK_SLIDER_COUNT];
    RECT        rc_reset;
    RECT        rc_confirm_yes, rc_confirm_no;
} TRAY_FLYOUT;

static int pt_in_rect(const RECT *r, POINT p)
{
    return p.x >= r->left && p.x < r->right && p.y >= r->top && p.y < r->bottom;
}

static RECT tray_shift_rect(const TRAY_FLYOUT *f, RECT r)
{
    r.top -= f->scroll_y;
    r.bottom -= f->scroll_y;
    return r;
}

static void tray_flyout_sync_status(TRAY_FLYOUT *f)
{
    char full[256] = "";
    if (g_status)
        GetWindowTextA(g_status, full, sizeof(full));
    const int transient = strstr(full, " = ") != NULL;
    const int error = !g_mon_ok || !g_ddc_ok || strstr(full, "fail") ||
                      strstr(full, "could not") || strstr(full, "No DDC") ||
                      strstr(full, "not supported") || strstr(full, "did not answer");
    if (error && !transient)
        lstrcpynA(f->status, full[0] ? full : "No response", sizeof(f->status));
    else if (g_mon_ok && g_ddc_ok)
        lstrcpynA(f->status, any_unsupported() ? "Ready - unsupported controls are disabled" : "Ready",
                  sizeof(f->status));
    else
        lstrcpynA(f->status, "No response", sizeof(f->status));
}

static void tray_flyout_sync_from_main(TRAY_FLYOUT *f)
{
    for (int i = 0; i < QUICK_SLIDER_COUNT; i++) {
        char vb[16] = "";
        if (g_values[i])
            GetWindowTextA(g_values[i], vb, sizeof(vb));
        const int ok = !(vb[0] == '-' && vb[1] == '-');
        f->hw_supported[i] = ok;
        f->hw_val[i] = ok ? atoi(vb) : 0;
        if (ok && g_trackbars[i]) {
            int pos = (int)SendMessageA(g_trackbars[i], TBM_GETPOS, 0, 0);
            if (pos >= 0 && pos <= 100)
                f->hw_val[i] = pos;
        }
        f->hw_enabled[i] = ok && g_trackbars[i] && IsWindowEnabled(g_trackbars[i]);
        f->hw_dirty[i] = 0;
    }
    f->reset_on = f->hw_enabled[0] || f->hw_enabled[1];
    if (!f->reset_on) {
        f->confirm_reset = 0;
        f->dragging = 0;
        f->hw_dirty[0] = f->hw_dirty[1] = 0;
        f->hover = -1;
    }
    tray_flyout_sync_status(f);
}

static void tray_flyout_layout(TRAY_FLYOUT *f)
{
    const int pad = S(TRAY_PAD);
    const int cpad = S(TRAY_CPAD);
    f->width = S(TRAY_W);
    const int cx0 = pad + cpad, cx1 = f->width - pad - cpad;
    const int top = pad + S(40) + S(12);
    int cy = top + S(12) + S(18) + S(16) + S(8);
    for (int i = 0; i < QUICK_SLIDER_COUNT; i++) {
        f->rc_hw_label[i] = (RECT){ cx0, cy, cx1, cy + S(18) };
        f->rc_hw_track[i] = (RECT){ cx0, cy + S(24), cx1, cy + S(30) };
        f->rc_hw_hit[i] = (RECT){ cx0 - S(4), cy + S(10), cx1 + S(4), cy + S(44) };
        cy += S(44);
    }
    f->rc_reset = (RECT){ cx0, cy + S(6), cx1, cy + S(40) };
    f->rc_confirm_yes = (RECT){ f->rc_reset.right - S(130), f->rc_reset.top + S(4),
                                f->rc_reset.right - S(70), f->rc_reset.bottom - S(4) };
    f->rc_confirm_no = (RECT){ f->rc_reset.right - S(64), f->rc_reset.top + S(4),
                               f->rc_reset.right - S(4), f->rc_reset.bottom - S(4) };
    cy += S(40) + cpad;
    f->rc_card = (RECT){ pad, top, f->width - pad, cy };
    int y = f->rc_card.bottom + S(10);
    for (int i = 0; i < f->row_count; i++) {
        f->rc_rows[i] = (RECT){ pad - S(4), y, f->width - S(20), y + S(TRAY_ROW_H) };
        y += S(TRAY_ROW_H);
    }
    f->content_h = y + S(10);
    f->height = f->content_h;
    f->scroll_max = 0;
    f->scroll_y = 0;
}

static RECT tray_scroll_thumb(const TRAY_FLYOUT *f)
{
    const int top = S(8), bottom = f->height - S(8);
    int th = (int)((long long)(bottom - top) * f->height / (f->content_h > 0 ? f->content_h : 1));
    if (th < S(28))
        th = S(28);
    if (th > bottom - top)
        th = bottom - top;
    const int travel = (bottom - top) - th;
    const int ty = top + (f->scroll_max > 0 ? (int)((long long)travel * f->scroll_y / f->scroll_max) : 0);
    return (RECT){ f->width - S(12), ty, f->width - S(8), ty + th };
}

static int tray_flyout_hit(const TRAY_FLYOUT *f, POINT pt)
{
    if (f->scroll_max > 0 && pt.x >= f->width - S(20))
        return TRAY_HIT_SCROLLBAR;
    POINT cp = { pt.x, pt.y + f->scroll_y };
    if (f->reset_on) {
        if (f->confirm_reset) {
            if (pt_in_rect(&f->rc_confirm_yes, cp))
                return TRAY_HIT_CONFIRM_YES;
            if (pt_in_rect(&f->rc_confirm_no, cp))
                return TRAY_HIT_CONFIRM_NO;
        } else if (pt_in_rect(&f->rc_reset, cp)) {
            return TRAY_HIT_RESET;
        }
    }
    for (int i = 0; i < QUICK_SLIDER_COUNT; i++)
        if (f->hw_enabled[i] && pt_in_rect(&f->rc_hw_hit[i], cp))
            return TRAY_HIT_HW_BASE + i;
    for (int i = 0; i < f->row_count; i++) {
        if (f->row_id[i] > 0 && pt_in_rect(&f->rc_rows[i], cp))
            return f->row_id[i];
    }
    return -1;
}

static int tray_slider_x(const RECT *track, int value)
{
    const int o = S(7);
    const int l = track->left + o, r = track->right - o;
    if (r <= l)
        return l;
    if (value < 0) value = 0;
    if (value > 100) value = 100;
    return l + (int)((long long)(r - l) * value / 100.0 + 0.5);
}

static int tray_slider_value(const RECT *track, int x)
{
    const int o = S(7);
    const int l = track->left + o, r = track->right - o;
    if (r <= l)
        return 0;
    double t = (double)(x - l) / (double)(r - l);
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    return (int)(t * 100.0 + 0.5);
}

static void tray_draw_slider(CANVAS *c, const TRAY_FLYOUT *f, RECT lr, RECT tr,
                             const char *label, const char *val, int supported, int enabled,
                             int value, int hit_id)
{
    const int cy = (tr.top + tr.bottom) / 2;
    canvas_text_font(c, g_font_small, label,
                     (RECT){ lr.left, lr.top, lr.right - S(70), lr.bottom },
                     DT_LEFT, T.text2);
    canvas_text_font(c, g_font_strong, val,
                     (RECT){ lr.right - S(70), lr.top, lr.right, lr.bottom },
                     DT_RIGHT, enabled ? T.text : T.text2);
    const COLORREF base = supported ? mix_color(T.bg, T.border, 0.7) : T.border;
    round_fill(c, tr.left, cy - S(2), tr.right, cy + S(2), S(2), base);
    if (supported) {
        const int x = tray_slider_x(&tr, value);
        if (enabled)
            round_fill(c, tr.left, cy - S(2), x, cy + S(2), S(2), T.accent);
        const int o = S(7);
        const int hot = enabled && (f->dragging == hit_id || f->hover == hit_id);
        const COLORREF edge = hot ? T.accent : T.thumb_edge;
        boxed(c, x - o, cy - o, x + o, cy + o, o, enabled ? T.thumb : T.control, edge);
    } else {
        const int o = S(6);
        const int x = tr.left + o;
        boxed(c, x - o, cy - o, x + o, cy + o, o, T.control, T.border);
    }
}

static void tray_flyout_paint(TRAY_FLYOUT *f, HDC target, int w, int h)
{
    CANVAS c;
    if (!canvas_begin(&c, target, w, h, T.card))
        return;
    boxed(&c, 0, 0, w, h, S(12), T.card, T.border);
    const int saved = SaveDC(c.dc);
    IntersectClipRect(c.dc, S(1), S(1), w - S(1), h - S(1));

    const int pad = S(TRAY_PAD);
    const int tile = S(TRAY_TILE);
    RECT rTile = tray_shift_rect(f, (RECT){ pad, pad, pad + tile, pad + tile });
    round_fill(&c, rTile.left, rTile.top, rTile.right, rTile.bottom, S(8), T.accent);
    canvas_text_w(&c, g_font_icon, GLYPH_MONITOR, rTile, DT_CENTER, T.on_accent);
    const int tx = pad + tile + S(10);
    canvas_text_font(&c, g_font_strong, "LightMonitor",
                     tray_shift_rect(f, (RECT){ tx, pad + S(1), w - pad, pad + S(20) }),
                     DT_LEFT, T.text);
    canvas_text_font(&c, g_font_small,
                     g_dev ? "v" LIGHTMONITOR_VERSION_ANSI " (DEV)" : "v" LIGHTMONITOR_VERSION_ANSI,
                     tray_shift_rect(f, (RECT){ tx, pad + S(19), w - pad, pad + S(34) }),
                     DT_LEFT, T.text2);

    const int cpad = S(TRAY_CPAD);
    const int cx0 = pad + cpad, cx1 = f->width - pad - cpad;
    RECT card = tray_shift_rect(f, f->rc_card);
    boxed(&c, card.left, card.top, card.right, card.bottom, S(8), T.bg, T.border);
    const int top = f->rc_card.top;
    canvas_text_w(&c, g_font_icon_small, GLYPH_MONITOR,
                  tray_shift_rect(f, (RECT){ cx0, top + S(12), cx0 + S(18), top + S(30) }),
                  DT_CENTER, T.accent);
    canvas_text_font(&c, g_font_strong,
                     g_monitor_name[0] ? g_monitor_name : "Monitor",
                     tray_shift_rect(f, (RECT){ cx0 + S(22), top + S(12), cx1, top + S(30) }),
                     DT_LEFT | DT_END_ELLIPSIS, T.text);
    const int status_err = strstr(f->status, "fail") || strstr(f->status, "could not") ||
                           strstr(f->status, "No DDC") || strstr(f->status, "not supported");
    canvas_text_font(&c, g_font_small, f->status,
                     tray_shift_rect(f, (RECT){ cx0, top + S(30), cx1, top + S(46) }),
                     DT_LEFT | DT_END_ELLIPSIS, status_err ? T.accent : T.text2);

    for (int i = 0; i < QUICK_SLIDER_COUNT; i++) {
        char val[16] = "--";
        if (f->hw_supported[i])
            wsprintfA(val, "%d%%", f->hw_val[i]);
        tray_draw_slider(&c, f,
                         tray_shift_rect(f, f->rc_hw_label[i]),
                         tray_shift_rect(f, f->rc_hw_track[i]),
                         sliders[i].label, val, f->hw_supported[i], f->hw_enabled[i],
                         f->hw_val[i], TRAY_HIT_HW_BASE + i);
    }

    const RECT rb = tray_shift_rect(f, f->rc_reset);
    if (f->reset_on && f->confirm_reset) {
        boxed(&c, rb.left, rb.top, rb.right, rb.bottom, S(6), T.control, T.border);
        const RECT yes = tray_shift_rect(f, f->rc_confirm_yes);
        const RECT no = tray_shift_rect(f, f->rc_confirm_no);
        canvas_text_font(&c, g_font, "Are you sure?",
                         (RECT){ rb.left + S(10), rb.top, yes.left - S(4), rb.bottom },
                         DT_LEFT | DT_END_ELLIPSIS, T.text);
        const COLORREF yfill = f->hover == TRAY_HIT_CONFIRM_YES
                                   ? T.accent_hover
                                   : T.accent;
        round_fill(&c, yes.left, yes.top, yes.right, yes.bottom, S(5), yfill);
        canvas_text_font(&c, g_font_strong, "Yes", yes, DT_CENTER, T.on_accent);
        const int no_hot = f->hover == TRAY_HIT_CONFIRM_NO;
        boxed(&c, no.left, no.top, no.right, no.bottom, S(5),
              no_hot ? T.hover : T.bg, no_hot ? T.accent : T.border);
        canvas_text_font(&c, g_font_strong, "No", no, DT_CENTER, T.text);
    } else {
        if (f->reset_on) {
            const COLORREF fill = f->hover == TRAY_HIT_RESET
                                      ? T.accent_hover
                                      : T.accent;
            round_fill(&c, rb.left, rb.top, rb.right, rb.bottom, S(6), fill);
        } else {
            round_fill(&c, rb.left, rb.top, rb.right, rb.bottom, S(6), T.border);
            round_fill(&c, rb.left + 1, rb.top + 1, rb.right - 1, rb.bottom - 1, S(5), T.control);
        }
        canvas_text_font(&c, g_font, "Reset brightness & contrast", rb, DT_CENTER,
                         f->reset_on ? T.on_accent : T.text2);
    }

    for (int i = 0; i < f->row_count; i++) {
        const int id = f->row_id[i];
        const RECT r = tray_shift_rect(f, f->rc_rows[i]);
        const int hot = f->hover == id;
        if (hot) {
            round_fill(&c, r.left, r.top + S(1), r.right, r.bottom - S(1), S(6),
                       mix_color(T.card, T.text, g_dark ? 0.10 : 0.05));
        }
        if (f->row_glyph[i] && *f->row_glyph[i])
            canvas_text_w(&c, g_font_icon_small, f->row_glyph[i],
                          (RECT){ r.left + S(10), r.top, r.left + S(34), r.bottom },
                          DT_CENTER, T.text2);
        canvas_text_font(&c, g_font, f->row_label[i],
                         (RECT){ r.left + S(40), r.top, r.right - S(10), r.bottom },
                         DT_LEFT | DT_END_ELLIPSIS, T.text);
    }

    RestoreDC(c.dc, saved);
    if (f->scroll_max > 0) {
        round_fill(&c, w - S(12), S(8), w - S(8), h - S(8), S(2),
                   mix_color(T.card, T.border, 0.6));
        RECT th = tray_scroll_thumb(f);
        round_fill(&c, th.left, th.top, th.right, th.bottom, S(2),
                   mix_color(T.text2, T.card, 0.25));
    }
    canvas_end(&c, 0, 0);
}

static void tray_flyout_flush(TRAY_FLYOUT *f)
{
    for (int i = 0; i < QUICK_SLIDER_COUNT; i++) {
        if (!f->hw_dirty[i])
            continue;
        f->hw_dirty[i] = 0;
        SendMessageA(g_trackbars[i], TBM_SETPOS, TRUE, (LPARAM)f->hw_val[i]);
        update_value_label(i, f->hw_val[i]);
        apply_slider(i);
    }
    tray_flyout_sync_status(f);
}

static void tray_flyout_set_hw(TRAY_FLYOUT *f, HWND hwnd, int i, int x)
{
    if (!f->hw_enabled[i])
        return;
    const int v = tray_slider_value(&f->rc_hw_track[i], x);
    if (v != f->hw_val[i]) {
        f->hw_val[i] = v;
        SendMessageA(g_trackbars[i], TBM_SETPOS, TRUE, (LPARAM)v);
        update_value_label(i, v);
        f->hw_dirty[i] = 1;
        SetTimer(hwnd, TIMER_FLYOUT_APPLY, 120, NULL);
        InvalidateRect(hwnd, NULL, FALSE);
    }
}

static void tray_flyout_reset(TRAY_FLYOUT *f)
{
    if (!f->reset_on)
        return;
    f->confirm_reset = 0;
    int changed = 0;
    for (int i = 0; i < QUICK_SLIDER_COUNT; i++) {
        if (!f->hw_enabled[i])
            continue;
        f->hw_val[i] = 50;
        SendMessageA(g_trackbars[i], TBM_SETPOS, TRUE, (LPARAM)50);
        update_value_label(i, 50);
        apply_slider(i);
        changed = 1;
    }
    f->hw_dirty[0] = 0;
    f->hw_dirty[1] = 0;
    if (!changed)
        set_status("Control not supported by this monitor");
    tray_flyout_sync_from_main(f);
}

static void tray_flyout_scroll_set(TRAY_FLYOUT *f, int y)
{
    if (y < 0) y = 0;
    if (y > f->scroll_max) y = f->scroll_max;
    f->scroll_y = y;
}

static void tray_flyout_scroll_drag(TRAY_FLYOUT *f, int mouse_y)
{
    const int top = S(4), bottom = f->height - S(4);
    RECT th = tray_scroll_thumb(f);
    const int th_h = th.bottom - th.top;
    const int travel = (bottom - top) - th_h;
    if (travel <= 0 || f->scroll_max <= 0) {
        f->scroll_y = 0;
        return;
    }
    int ny = mouse_y - f->scroll_drag_off - top;
    if (ny < 0) ny = 0;
    if (ny > travel) ny = travel;
    f->scroll_y = (int)((long long)ny * f->scroll_max / travel);
}

/* Real flyout message logic, independent of the HWND: the window proc only
   binds TRAY_FLYOUT via GWLP_USERDATA, the windowless flow harness calls this
   directly with fake control state. */
static LRESULT tray_flyout_dispatch(TRAY_FLYOUT *f, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE: {
        RECT work;
        HMONITOR mon;
        int max_h, x, y, margin;
        if (msg == WM_SETTINGCHANGE && wp != SPI_SETWORKAREA &&
            !(lp && lstrcmpiA((const char *)lp, "WorkArea") == 0))
            return 0;
        sync_ui_scale(hwnd, msg == WM_DPICHANGED ? (int)HIWORD(wp) : 0, NULL, 0);
        tray_flyout_layout(f);
        mon = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : NULL;
        monitor_work_area(mon, &work);
        max_h = (work.bottom - work.top) - S(24);
        if (max_h < S(200))
            max_h = work.bottom - work.top;
        if (f->height > max_h) {
            f->height = max_h;
            f->scroll_max = f->content_h - f->height;
            f->scroll_y = 0;
        }
        margin = S(8);
        x = work.right - f->width - margin;
        y = work.bottom - f->height - margin;
        if (x < work.left) x = work.left;
        if (x + f->width > work.right) x = work.right - f->width;
        if (y < work.top) y = work.top;
        if (y + f->height > work.bottom) y = work.bottom - f->height;
        if (x < work.left) x = work.left;
        if (y < work.top) y = work.top;
        if (hwnd) {
            HRGN rgn = CreateRoundRectRgn(0, 0, f->width + 1, f->height + 1, S(24), S(24));
            if (rgn)
                SetWindowRgn(hwnd, rgn, TRUE);
            SetWindowPos(hwnd, NULL, x, y, f->width, f->height,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            InvalidateRect(hwnd, NULL, TRUE);
        }
        return 0;
    }
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_SETCURSOR:
        SetCursor(LoadCursorA(NULL, IDC_ARROW));
        return TRUE;
    case WM_ERASEBKGND:
        return 1;
    case WM_ACTIVATE:
        if (f->armed && LOWORD(wp) == WA_INACTIVE && !f->done) {
            f->done = 1;
            PostMessageA(hwnd, WM_CLOSE, 0, 0);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (f->armed && !f->done && (HWND)lp != hwnd) {
            f->done = 1;
            PostMessageA(hwnd, WM_CLOSE, 0, 0);
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT rc;
        HDC dc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        tray_flyout_paint(f, dc, rc.right - rc.left, rc.bottom - rc.top);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        SetCursor(LoadCursorA(NULL, IDC_ARROW));
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        if (f->dragging == TRAY_HIT_SCROLLBAR) {
            tray_flyout_scroll_drag(f, pt.y);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (f->dragging >= TRAY_HIT_HW_BASE && f->dragging < TRAY_HIT_HW_BASE + QUICK_SLIDER_COUNT) {
            tray_flyout_set_hw(f, hwnd, f->dragging - TRAY_HIT_HW_BASE, pt.x);
            return 0;
        }
        const int hit = tray_flyout_hit(f, pt);
        if (hit != f->hover) {
            f->hover = hit;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        const int hit = tray_flyout_hit(f, pt);
        if (hit == TRAY_HIT_SCROLLBAR) {
            RECT th = tray_scroll_thumb(f);
            if (pt_in_rect(&th, pt)) {
                f->scroll_drag_off = pt.y - th.top;
            } else {
                f->scroll_drag_off = (th.bottom - th.top) / 2;
                tray_flyout_scroll_drag(f, pt.y);
            }
            f->dragging = TRAY_HIT_SCROLLBAR;
            SetCapture(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (hit >= TRAY_HIT_HW_BASE && hit < TRAY_HIT_HW_BASE + QUICK_SLIDER_COUNT) {
            const int i = hit - TRAY_HIT_HW_BASE;
            if (f->hw_enabled[i]) {
                f->dragging = hit;
                tray_flyout_set_hw(f, hwnd, i, pt.x);
                SetCapture(hwnd);
            }
        }
        return 0;
    }
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
    case WM_LBUTTONUP: {
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        RECT cr;
        GetClientRect(hwnd, &cr);
        if (msg != WM_LBUTTONUP) {
            if (!pt_in_rect(&cr, pt) && !f->done) {
                f->done = 1;
                PostMessageA(hwnd, WM_CLOSE, 0, 0);
            }
            return 0;
        }
        if (f->dragging == TRAY_HIT_SCROLLBAR) {
            f->dragging = 0;
            return 0;
        }
        if (f->dragging >= TRAY_HIT_HW_BASE && f->dragging < TRAY_HIT_HW_BASE + QUICK_SLIDER_COUNT) {
            const int i = f->dragging - TRAY_HIT_HW_BASE;
            tray_flyout_set_hw(f, hwnd, i, pt.x);
            KillTimer(hwnd, TIMER_FLYOUT_APPLY);
            tray_flyout_flush(f);
            f->dragging = 0;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (!pt_in_rect(&cr, pt)) {
            f->done = 1;
            PostMessageA(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        const int hit = tray_flyout_hit(f, pt);
        if (f->confirm_reset) {
            if (hit == TRAY_HIT_CONFIRM_YES)
                tray_flyout_reset(f);
            else
                f->confirm_reset = 0;
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (hit == TRAY_HIT_RESET) {
            if (f->reset_on) {
                f->confirm_reset = 1;
                InvalidateRect(hwnd, NULL, FALSE);
            }
        } else if (hit == TRAY_ROW_REFRESH) {
            refresh_all(g_main);
            tray_flyout_sync_from_main(f);
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (hit > 0) {
            f->chosen = hit;
            f->done = 1;
            PostMessageA(hwnd, WM_CLOSE, 0, 0);
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        ScreenToClient(hwnd, &pt);
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        const int hit = tray_flyout_hit(f, pt);
        if (hit >= TRAY_HIT_HW_BASE && hit < TRAY_HIT_HW_BASE + QUICK_SLIDER_COUNT) {
            const int i = hit - TRAY_HIT_HW_BASE;
            if (f->hw_enabled[i]) {
                int v = f->hw_val[i] + (delta > 0 ? 2 : -2);
                if (v < 0) v = 0;
                if (v > 100) v = 100;
                f->hw_val[i] = v;
                SendMessageA(g_trackbars[i], TBM_SETPOS, TRUE, (LPARAM)v);
                update_value_label(i, v);
                f->hw_dirty[i] = 1;
                tray_flyout_flush(f);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
        }
        if (f->scroll_max > 0) {
            tray_flyout_scroll_set(f, f->scroll_y + (delta > 0 ? -S(48) : S(48)));
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_TIMER:
        if (wp == TIMER_FLYOUT_APPLY) {
            KillTimer(hwnd, TIMER_FLYOUT_APPLY);
            tray_flyout_flush(f);
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (wp == TIMER_FLYOUT_WATCH) {
            if (f->armed && !f->done && GetForegroundWindow() != hwnd && GetCapture() != hwnd) {
                f->done = 1;
                PostMessageA(hwnd, WM_CLOSE, 0, 0);
            }
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            if (f->confirm_reset) {
                f->confirm_reset = 0;
                InvalidateRect(hwnd, NULL, FALSE);
            } else {
                KillTimer(hwnd, TIMER_FLYOUT_APPLY);
                f->hw_dirty[0] = f->hw_dirty[1] = 0;
                f->dragging = 0;
                f->hover = -1;
                f->done = 1;
                PostMessageA(hwnd, WM_CLOSE, 0, 0);
            }
        } else if (wp == VK_UP || wp == VK_PRIOR) {
            tray_flyout_scroll_set(f, f->scroll_y - (wp == VK_PRIOR ? S(200) : S(48)));
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (wp == VK_DOWN || wp == VK_NEXT) {
            tray_flyout_scroll_set(f, f->scroll_y + (wp == VK_NEXT ? S(200) : S(48)));
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (wp == VK_HOME) {
            tray_flyout_scroll_set(f, 0);
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (wp == VK_END) {
            tray_flyout_scroll_set(f, f->scroll_max);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_CLOSE:
        f->done = 1;
        ReleaseCapture();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, TIMER_FLYOUT_APPLY);
        KillTimer(hwnd, TIMER_FLYOUT_WATCH);
        f->done = 1;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK tray_flyout_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    TRAY_FLYOUT *f = (TRAY_FLYOUT *)GetWindowLongPtrA(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        CREATESTRUCTA *cs = (CREATESTRUCTA *)lp;
        f = (TRAY_FLYOUT *)cs->lpCreateParams;
        f->hwnd = hwnd;
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, (LONG_PTR)f);
        return TRUE;
    }
    if (!f)
        return DefWindowProcA(hwnd, msg, wp, lp);
    return tray_flyout_dispatch(f, hwnd, msg, wp, lp);
}

static int show_tray_flyout(HWND owner, POINT anchor)
{
    static int registered;
    static int open;
    if (open)
        return 0;
    const char *cls = dev_tray_flyout_class();
    if (!registered) {
        WNDCLASSEXA wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = tray_flyout_proc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
        wc.lpszClassName = cls;
        if (!RegisterClassExA(&wc))
            return 0;
        registered = 1;
    }

    TRAY_FLYOUT f;
    memset(&f, 0, sizeof(f));
    f.hover = -1;
    f.dragging = 0;
    f.row_id[0] = TRAY_ROW_REFRESH;
    f.row_label[0] = "Refresh";
    f.row_glyph[0] = GLYPH_REFRESH;
    f.row_id[1] = TRAY_ROW_OPEN; // bottom row of every Light quick panel: Open
    f.row_label[1] = "Open LightMonitor";
    f.row_glyph[1] = GLYPH_OPEN;
    f.row_count = 2;
    tray_flyout_layout(&f);
    tray_flyout_sync_from_main(&f);

    RECT work;
    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoA(mon, &mi)) {
        work = mi.rcWork;
    } else if (!get_taskbar_work_area(&work)) {
        work.left = 0;
        work.top = 0;
        work.right = GetSystemMetrics(SM_CXSCREEN);
        work.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    int max_h = (work.bottom - work.top) - S(24);
    if (max_h < S(200))
        max_h = work.bottom - work.top;
    if (f.height > max_h) {
        f.height = max_h;
        f.scroll_max = f.content_h - f.height;
        f.scroll_y = 0;
    }

    (void)owner;
    HWND hwnd = CreateWindowExA(WS_EX_TOOLWINDOW, cls, dev_app_name(), WS_POPUP | WS_CLIPCHILDREN,
                                0, 0, f.width, f.height, NULL, NULL, GetModuleHandleA(NULL), &f);
    if (!hwnd)
        return 0;
    open = 1;
    HRGN rgn = CreateRoundRectRgn(0, 0, f.width + 1, f.height + 1, S(24), S(24));
    if (rgn)
        SetWindowRgn(hwnd, rgn, TRUE);

    const int margin = S(8);
    int x = work.right - f.width - margin;
    int y = work.bottom - f.height - margin;
    if (x < work.left)
        x = work.left;
    if (x + f.width > work.right)
        x = work.right - f.width;
    if (y < work.top)
        y = work.top;
    if (y + f.height > work.bottom)
        y = work.bottom - f.height;

    SetWindowPos(hwnd, HWND_TOPMOST, x, y, f.width, f.height, SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    SetCapture(hwnd);
    /* Captured windows receive no WM_SETCURSOR: pin the arrow explicitly. */
    SetCursor(LoadCursorA(NULL, IDC_ARROW));
    f.armed = 1;
    SetTimer(hwnd, TIMER_FLYOUT_WATCH, 200, NULL);
    InvalidateRect(hwnd, NULL, FALSE);
    UpdateWindow(hwnd);

    MSG msg;
    int saw_quit = 0;
    UINT quit_code = 0;
    while (!f.done) {
        const BOOL got = GetMessageA(&msg, NULL, 0, 0);
        if (got <= 0) {
            if (got == 0) {
                saw_quit = 1;
                quit_code = (UINT)msg.wParam;
            }
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    ReleaseCapture();
    if (IsWindow(hwnd))
        DestroyWindow(hwnd);
    open = 0;
    if (saw_quit)
        PostQuitMessage((int)quit_code);
    return f.chosen;
}

static int tray_mini_enabled(void)
{
    DWORD value = 1, size = sizeof(value);
    RegGetValueA(HKEY_CURRENT_USER, kAppKey, "TrayMiniLayout", RRF_RT_REG_DWORD, NULL,
                 &value, &size);
    return value != 0;
}

static void tray_mini_set(int enabled)
{
    HKEY key = NULL;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, kAppKey, 0, NULL, 0, KEY_SET_VALUE, NULL,
                        &key, NULL) != ERROR_SUCCESS)
        return;
    DWORD value = enabled ? 1 : 0;
    RegSetValueExA(key, "TrayMiniLayout", 0, REG_DWORD, (const BYTE *)&value, sizeof(value));
    RegCloseKey(key);
}

static void show_tray_flyout_choice(HWND hwnd, POINT anchor)
{
    const int was_hidden = !IsWindowVisible(hwnd);
    const int was_iconic = IsIconic(hwnd);
    int chosen = show_tray_flyout(hwnd, anchor);
    if (chosen == TRAY_ROW_OPEN) {
        show_main_window(hwnd);
        return;
    }
    if (was_hidden && IsWindowVisible(hwnd))
        ShowWindow(hwnd, SW_HIDE);
    else if (was_iconic && !IsIconic(hwnd))
        ShowWindow(hwnd, SW_MINIMIZE);
    if (chosen == TRAY_ROW_REFRESH)
        refresh_all(hwnd);
}

/* ---------------- custom Win11 tray context menu -------------------------
 * Replaces the native square TrackPopupMenuEx with a rounded WS_POPUP surface
 * painted through the shared CANVAS/theme/font primitives. Geometry, paint and
 * hit-testing all read the same per-item rects. */

#define TRAY_MENU_GLYPH_X 8
#define TRAY_MENU_GLYPH_W 16
#define TRAY_MENU_LABEL_X 32
#define TRAY_MENU_RIGHT_PAD 16
#define TRAY_MENU_ROW_H 32
#define TRAY_MENU_SEP_H 8
#define TRAY_MENU_PAD_Y 4
#define TRAY_MENU_MIN_W 120
#define TRAY_MENU_MAX_ITEMS 8
#define TIMER_TRAY_MENU_ANIM 7

typedef struct {
    const char *label;
    int id;
    int separator;
    int checked;
    int enabled;
    const char *accel;
    int has_submenu;
} TRAY_MENU_ITEM;

typedef struct {
    HWND owner, hwnd;
    const TRAY_MENU_ITEM *items;
    int count;
    RECT rc[TRAY_MENU_MAX_ITEMS];
    int width, height;
    int hover, pressed;
    int done, result;
    int armed;
    int animating;
    DWORD anim_start;
    int anim_from_y, anim_to_y;
} TRAY_MENU_POPUP;

static void tray_menu_layout(const TRAY_MENU_ITEM *items, int count, int *out_w, int *out_h,
                             RECT *rcs)
{
    int max_w = S(TRAY_MENU_MIN_W);
    int y = S(TRAY_MENU_PAD_Y);
    *out_w = 0;
    *out_h = 0;
    for (int i = 0; i < count; i++) {
        if (items[i].separator)
            continue;
        int w = S(TRAY_MENU_LABEL_X) + ui_text_width(g_font, items[i].label) +
                S(TRAY_MENU_RIGHT_PAD);
        if (items[i].accel && items[i].accel[0])
            w += S(20) + ui_text_width(g_font_small, items[i].accel);
        if (items[i].has_submenu)
            w += S(28);
        if (w > max_w)
            max_w = w;
    }
    *out_w = max_w;
    for (int i = 0; i < count; i++) {
        const int h = items[i].separator ? S(TRAY_MENU_SEP_H) : S(TRAY_MENU_ROW_H);
        if (items[i].separator)
            rcs[i] = (RECT){ S(8), y, max_w - S(8), y + h };
        else
            rcs[i] = (RECT){ S(4), y, max_w - S(4), y + h };
        y += h;
    }
    *out_h = y + S(TRAY_MENU_PAD_Y);
}

/* Monitor-bounds placement with a small safe edge guard. The menu starts at
 * the cursor; when it would overflow the right/bottom edge it opens left/up
 * anchored at the cursor (bottom = cursor.y) so the full rounded contour and
 * shadow paint in front of the taskbar (TOPMOST popup), clamped to bounds. */
static void tray_menu_place(const RECT *bounds, int w, int h, POINT anchor, int margin,
                            int *out_x, int *out_y)
{
    int x = anchor.x;
    int y = anchor.y;
    if (x + w > bounds->right - margin)
        x = anchor.x - w;
    if (y + h > bounds->bottom - margin)
        y = anchor.y - h;
    if (x < bounds->left + margin)
        x = bounds->left + margin;
    if (x + w > bounds->right - margin)
        x = bounds->right - margin - w;
    if (y < bounds->top + margin)
        y = bounds->top + margin;
    if (y + h > bounds->bottom - margin)
        y = bounds->bottom - margin - h;
    *out_x = x;
    *out_y = y;
}

static int tray_menu_item_at(const TRAY_MENU_POPUP *p, POINT pt)
{
    for (int i = 0; i < p->count && i < TRAY_MENU_MAX_ITEMS; i++) {
        if (p->items[i].separator)
            continue;
        if (pt_in_rect(&p->rc[i], pt))
            return i;
    }
    return -1;
}

static int tray_menu_step_enabled(const TRAY_MENU_POPUP *p, int from, int dir)
{
    if (p->count <= 0)
        return -1;
    int i = from < 0 ? (dir > 0 ? -1 : p->count) : from;
    for (int step = 0; step < p->count; step++) {
        i = (i + dir + p->count) % p->count;
        if (!p->items[i].separator && p->items[i].enabled)
            return i;
    }
    return -1;
}

static void tray_menu_paint(TRAY_MENU_POPUP *p, HDC target, int w, int h)
{
    CANVAS c;
    if (!canvas_begin(&c, target, w, h, T.menu_bg))
        return;
    boxed(&c, 0, 0, w, h, S(6), T.menu_bg, T.menu_border);
    for (int i = 0; i < p->count && i < TRAY_MENU_MAX_ITEMS; i++) {
        const TRAY_MENU_ITEM *it = &p->items[i];
        const RECT *row = &p->rc[i];
        if (it->separator) {
            const int mid = (row->top + row->bottom) / 2;
            const int thick = S(1) < 1 ? 1 : S(1);
            round_fill(&c, row->left, mid, row->right, mid + thick, 0, T.menu_sep);
            continue;
        }
        const int hovered = i == p->hover && it->enabled;
        const int pressed = i == p->pressed && hovered;
        if (hovered) {
            const COLORREF fill = pressed ? mix_color(T.menu_hover, T.menu_text, 0.06)
                                          : T.menu_hover;
            round_fill(&c, row->left, row->top + S(2), row->right, row->bottom - S(2),
                       S(4), fill);
        }
        const COLORREF ink = it->enabled ? T.menu_text : T.menu_disabled;
        if (it->checked) {
            RECT check_rect = { S(TRAY_MENU_GLYPH_X), row->top,
                                S(TRAY_MENU_GLYPH_X + TRAY_MENU_GLYPH_W), row->bottom };
            canvas_text_w(&c, g_font_icon_small, GLYPH_CHECK_MARK, check_rect, DT_CENTER,
                          T.menu_check);
        }
        int right_reserve = S(12);
        if (it->accel && it->accel[0])
            right_reserve = S(16) + ui_text_width(g_font_small, it->accel) + S(16);
        else if (it->has_submenu)
            right_reserve = S(34);
        RECT label_rect = { S(TRAY_MENU_LABEL_X), row->top, w - right_reserve, row->bottom };
        canvas_text_font(&c, g_font, it->label, label_rect,
                         DT_LEFT | DT_END_ELLIPSIS, ink);
        if (it->accel && it->accel[0]) {
            RECT accel_rect = { row->left, row->top, w - S(16), row->bottom };
            canvas_text_font(&c, g_font_small, it->accel, accel_rect,
                             DT_RIGHT | DT_END_ELLIPSIS,
                             it->enabled ? T.menu_shortcut : T.menu_disabled);
        }
        if (it->has_submenu) {
            RECT chev = { w - S(26), row->top, w - S(8), row->bottom };
            canvas_text_w(&c, g_font_icon_small, GLYPH_CHEVRON_RIGHT, chev, DT_CENTER,
                          T.menu_check);
        }
    }
    canvas_end(&c, 0, 0);
}

static LRESULT CALLBACK tray_menu_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    TRAY_MENU_POPUP *p = (TRAY_MENU_POPUP *)GetWindowLongPtrA(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        CREATESTRUCTA *cs = (CREATESTRUCTA *)lp;
        p = (TRAY_MENU_POPUP *)cs->lpCreateParams;
        p->hwnd = hwnd;
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, (LONG_PTR)p);
        return TRUE;
    }
    if (!p)
        return DefWindowProcA(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_SETCURSOR:
        SetCursor(LoadCursorA(NULL, IDC_ARROW));
        return TRUE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT rc;
        HDC dc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        tray_menu_paint(p, dc, rc.right - rc.left, rc.bottom - rc.top);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wp == TIMER_TRAY_MENU_ANIM && p->animating) {
            const double t_raw = (double)(GetTickCount() - p->anim_start) / 150.0;
            const double t = t_raw > 1.0 ? 1.0 : (t_raw < 0.0 ? 0.0 : t_raw);
            const double ease = 1.0 - (1.0 - t) * (1.0 - t) * (1.0 - t);
            int alpha = 1 + (int)(254.0 * ease + 0.5);
            if (alpha < 1) alpha = 1;
            if (alpha > 255) alpha = 255;
            const int y = p->anim_from_y +
                          (int)((p->anim_to_y - p->anim_from_y) * ease + 0.5);
            RECT wr;
            GetWindowRect(hwnd, &wr);
            SetWindowPos(hwnd, HWND_TOPMOST, wr.left, y, 0, 0,
                         SWP_NOSIZE | SWP_NOACTIVATE);
            SetLayeredWindowAttributes(hwnd, 0, (BYTE)alpha, LWA_ALPHA);
            if (t >= 1.0) {
                KillTimer(hwnd, TIMER_TRAY_MENU_ANIM);
                p->animating = 0;
            }
        }
        return 0;
    case WM_MOUSEMOVE: {
        /* Mouse capture suppresses WM_SETCURSOR; keep the popup arrow pinned. */
        SetCursor(LoadCursorA(NULL, IDC_ARROW));
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        const int idx = tray_menu_item_at(p, pt);
        const int hover = idx >= 0 && p->items[idx].enabled ? idx : -1;
        if (hover != p->hover) {
            p->hover = hover;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        const int idx = tray_menu_item_at(p, pt);
        if (msg == WM_RBUTTONDOWN || idx < 0 || !p->items[idx].enabled) {
            p->done = 1;
            p->result = 0;
            DestroyWindow(hwnd);
            return 0;
        }
        p->pressed = idx;
        p->hover = idx;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        const int idx = tray_menu_item_at(p, pt);
        if (p->pressed >= 0 && idx == p->pressed && idx >= 0 && p->items[idx].enabled) {
            p->result = p->items[idx].id;
            p->done = 1;
            DestroyWindow(hwnd);
            return 0;
        }
        p->pressed = -1;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE || wp == VK_LEFT) {
            p->done = 1;
            p->result = 0;
            DestroyWindow(hwnd);
        } else if (wp == VK_UP || wp == VK_DOWN) {
            p->hover = tray_menu_step_enabled(p, p->hover, wp == VK_DOWN ? 1 : -1);
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (wp == VK_RETURN || wp == VK_RIGHT) {
            if (p->hover >= 0 && p->hover < p->count && p->items[p->hover].enabled &&
                !p->items[p->hover].has_submenu) {
                p->result = p->items[p->hover].id;
                p->done = 1;
                DestroyWindow(hwnd);
            }
        }
        return 0;
    case WM_ACTIVATE:
        if (p->armed && LOWORD(wp) == WA_INACTIVE && !p->done) {
            p->done = 1;
            PostMessageA(hwnd, WM_CLOSE, 0, 0);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (p->armed && !p->done && (HWND)lp != hwnd) {
            p->done = 1;
            PostMessageA(hwnd, WM_CLOSE, 0, 0);
        }
        return 0;
    case WM_CLOSE:
        p->done = 1;
        ReleaseCapture();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, TIMER_TRAY_MENU_ANIM);
        p->done = 1;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static int show_tray_popup_menu(HWND owner, const TRAY_MENU_ITEM *items, int count)
{
    static int registered;
    if (!owner || !items || count <= 0 || count > TRAY_MENU_MAX_ITEMS)
        return 0;
    const char *cls = dev_tray_menu_class();
    if (!registered) {
        WNDCLASSEXA wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.style = CS_DROPSHADOW | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = tray_menu_proc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
        wc.lpszClassName = cls;
        if (!RegisterClassExA(&wc))
            return 0;
        registered = 1;
    }

    TRAY_MENU_POPUP p;
    memset(&p, 0, sizeof(p));
    p.owner = owner;
    p.items = items;
    p.count = count;
    p.hover = -1;
    p.pressed = -1;
    tray_menu_layout(items, count, &p.width, &p.height, p.rc);

    POINT anchor;
    GetCursorPos(&anchor);
    RECT bounds;
    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoA(mon, &mi)) {
        bounds = mi.rcMonitor;
    } else {
        bounds.left = 0;
        bounds.top = 0;
        bounds.right = GetSystemMetrics(SM_CXSCREEN);
        bounds.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    int x = 0, y = 0;
    tray_menu_place(&bounds, p.width, p.height, anchor, S(8), &x, &y);

    SetForegroundWindow(owner);
    HWND hwnd = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, cls, "", WS_POPUP,
                                x, y, p.width, p.height,
                                owner, NULL, GetModuleHandleA(NULL), &p);
    if (!hwnd)
        return 0;
    /* Native Win11 rounded corners + soft DWM shadow (same smooth contour as
     * the rest of the Light family popups; fallback is the painted canvas). */
    dwm_set(hwnd, 33, 2); /* DWMWA_WINDOW_CORNER_PREFERENCE = ROUND */
    dwm_set(hwnd, 34, (DWORD)T.menu_border); /* DWMWA_BORDER_COLOR */

    BOOL anim_enabled = TRUE;
    if (!SystemParametersInfoA(SPI_GETCLIENTAREAANIMATION, 0, &anim_enabled, 0))
        anim_enabled = TRUE;
    if (anim_enabled) {
        const LONG_PTR ex = GetWindowLongPtrA(hwnd, GWL_EXSTYLE);
        SetWindowLongPtrA(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        p.anim_to_y = y;
        p.anim_from_y = y - S(4);
        p.anim_start = GetTickCount();
        p.animating = 1;
        SetWindowPos(hwnd, HWND_TOPMOST, x, p.anim_from_y, 0, 0,
                     SWP_NOSIZE | SWP_NOACTIVATE);
        SetLayeredWindowAttributes(hwnd, 0, 1, LWA_ALPHA);
        ShowWindow(hwnd, SW_SHOWNA);
        SetTimer(hwnd, TIMER_TRAY_MENU_ANIM, 15, NULL);
    } else {
        SetWindowPos(hwnd, HWND_TOPMOST, x, y, 0, 0,
                     SWP_NOSIZE | SWP_SHOWWINDOW);
    }
    SetCapture(hwnd);
    SetFocus(hwnd);
    /* Captured windows receive no WM_SETCURSOR: pin the arrow explicitly. */
    SetCursor(LoadCursorA(NULL, IDC_ARROW));
    p.armed = 1;

    MSG msg;
    int saw_quit = 0;
    UINT quit_code = 0;
    while (!p.done && IsWindow(hwnd)) {
        const BOOL got = GetMessageA(&msg, NULL, 0, 0);
        if (got <= 0) {
            if (got == 0) {
                saw_quit = 1;
                quit_code = (UINT)msg.wParam;
            }
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    if (IsWindow(hwnd)) {
        if (p.animating)
            KillTimer(hwnd, TIMER_TRAY_MENU_ANIM);
        DestroyWindow(hwnd);
    }
    PostMessageA(owner, WM_NULL, 0, 0);
    if (saw_quit)
        PostQuitMessage((int)quit_code);
    return p.result;
}

static void show_tray_context_menu(HWND hwnd)
{
    TRAY_MENU_ITEM items[5];
    memset(items, 0, sizeof(items));
    items[0].label = "Show quick panel";
    items[0].id = ID_TRAY_SHOW_MINI;
    items[0].checked = tray_mini_enabled();
    items[0].enabled = 1;
    items[1].label = "Start with Windows";
    items[1].id = ID_TRAY_STARTUP;
    items[1].checked = startup_is_enabled();
    items[1].enabled = 1;
    items[2].separator = 1;
    items[3].label = "Settings...";
    items[3].id = ID_TRAY_SETTINGS;
    items[3].enabled = 1;
    items[4].label = "Quit";
    items[4].id = ID_QUIT;
    items[4].enabled = 1;
    const int cmd = show_tray_popup_menu(hwnd, items, 5);
    if (cmd == ID_TRAY_SHOW_MINI)
        tray_mini_set(!tray_mini_enabled());
    else if (cmd == ID_TRAY_STARTUP)
        startup_set_enabled(!startup_is_enabled());
    else if (cmd == ID_TRAY_SETTINGS)
        settings_open(hwnd);
    else if (cmd == ID_QUIT)
        PostMessageA(hwnd, WM_APP_QUIT, 0, 0);
}

static void add_tray_icon(HWND hwnd)
{
    memset(&g_nid, 0, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = g_icon_small ? g_icon_small : LoadIconA(NULL, IDI_APPLICATION);
    lstrcpynA(g_nid.szTip, dev_app_name(), sizeof(g_nid.szTip));
    if (Shell_NotifyIconA(NIM_ADD, &g_nid))
        g_tray_added = 1;
}

static void remove_tray_icon(void)
{
    if (g_tray_added) {
        Shell_NotifyIconA(NIM_DELETE, &g_nid);
        g_tray_added = 0;
    }
}

static void unsilence(HWND hwnd)
{
    if (!g_silent)
        return;
    /* Leaving --silent startup: restore the tray icon (visible=1). */
    g_silent = 0;
    if (!g_tray_added)
        add_tray_icon(hwnd);
    if (!g_dev)
        link_publish_state();
}

static void place_child(HWND parent, int id, int x, int y, int w, int h)
{
    HWND c = id ? GetDlgItem(parent, id) : NULL;
    if (c)
        MoveWindow(c, x, y, w, h, TRUE);
}

static void place_hwnd(HWND c, int x, int y, int w, int h)
{
    if (c)
        MoveWindow(c, x, y, w, h, TRUE);
}

/* Single source of truth for the main-window standard-control geometry:
 * create_controls calls this after creation and DPI/work-area changes reuse
 * it so paint, hit-testing and native controls always share the same rects. */
static void layout_main_controls(HWND hwnd)
{
    RECT cr;
    MAIN_LAYOUT L;
    int w, i;
    if (!hwnd)
        return;
    if (!GetClientRect(hwnd, &cr) || cr.right <= 0)
        cr.right = S(UI_MAIN_W);
    w = cr.right;
    main_compute_layout(w, &L);
    place_child(hwnd, ID_HEAD_MON, L.head_hw.left, L.head_hw.top,
                L.head_hw.right - L.head_hw.left, L.head_hw.bottom - L.head_hw.top);
    place_child(hwnd, ID_SETTINGS, L.btn_settings.left, L.btn_settings.top,
                L.btn_settings.right - L.btn_settings.left,
                L.btn_settings.bottom - L.btn_settings.top);
    place_child(hwnd, ID_HEAD_DRV, L.head_sw.left, L.head_sw.top,
                L.head_sw.right - L.head_sw.left, L.head_sw.bottom - L.head_sw.top);
    place_child(hwnd, ID_LBL_MON, L.lbl_mon.left, L.lbl_mon.top,
                L.lbl_mon.right - L.lbl_mon.left, L.lbl_mon.bottom - L.lbl_mon.top);
    place_hwnd(GetDlgItem(hwnd, ID_MONITOR), L.combo_mon.left, L.combo_mon.top,
               L.combo_mon.right - L.combo_mon.left, S(UI_MAIN_COMBO_DROPDOWN_H));
    for (i = 0; i < SLIDER_COUNT; i++) {
        place_child(hwnd, ID_LBL_HW_BASE + i, L.hw_label[i].left, L.hw_label[i].top,
                    L.hw_label[i].right - L.hw_label[i].left,
                    L.hw_label[i].bottom - L.hw_label[i].top);
        place_hwnd(g_values[i], L.hw_value[i].left, L.hw_value[i].top,
                   L.hw_value[i].right - L.hw_value[i].left,
                   L.hw_value[i].bottom - L.hw_value[i].top);
        place_hwnd(g_trackbars[i], L.hw_track[i].left, L.hw_track[i].top,
                   L.hw_track[i].right - L.hw_track[i].left,
                   L.hw_track[i].bottom - L.hw_track[i].top);
    }
    place_child(hwnd, ID_LBL_PRESET, L.lbl_preset.left, L.lbl_preset.top,
                L.lbl_preset.right - L.lbl_preset.left,
                L.lbl_preset.bottom - L.lbl_preset.top);
    place_hwnd(GetDlgItem(hwnd, ID_PRESET), L.combo_preset.left, L.combo_preset.top,
               L.combo_preset.right - L.combo_preset.left, S(UI_MAIN_COMBO_DROPDOWN_H));
    place_child(hwnd, ID_LBL_INPUT, L.lbl_input.left, L.lbl_input.top,
                L.lbl_input.right - L.lbl_input.left, L.lbl_input.bottom - L.lbl_input.top);
    place_hwnd(GetDlgItem(hwnd, ID_INPUT), L.combo_input.left, L.combo_input.top,
               L.combo_input.right - L.combo_input.left, S(UI_MAIN_COMBO_DROPDOWN_H));
    for (i = 0; i < SW_COUNT; i++) {
        place_child(hwnd, ID_LBL_SW_BASE + i, L.sw_label[i].left, L.sw_label[i].top,
                    L.sw_label[i].right - L.sw_label[i].left,
                    L.sw_label[i].bottom - L.sw_label[i].top);
        place_hwnd(g_sw_values[i], L.sw_value[i].left, L.sw_value[i].top,
                   L.sw_value[i].right - L.sw_value[i].left,
                   L.sw_value[i].bottom - L.sw_value[i].top);
        place_hwnd(g_sw_trackbars[i], L.sw_track[i].left, L.sw_track[i].top,
                   L.sw_track[i].right - L.sw_track[i].left,
                   L.sw_track[i].bottom - L.sw_track[i].top);
    }
    place_child(hwnd, ID_SW_RESET, L.btn_sw_reset.left, L.btn_sw_reset.top,
                L.btn_sw_reset.right - L.btn_sw_reset.left,
                L.btn_sw_reset.bottom - L.btn_sw_reset.top);
    place_child(hwnd, ID_STARTUP, L.btn_startup.left, L.btn_startup.top,
                L.btn_startup.right - L.btn_startup.left,
                L.btn_startup.bottom - L.btn_startup.top);
    place_child(hwnd, ID_REFRESH, L.btn_refresh.left, L.btn_refresh.top,
                L.btn_refresh.right - L.btn_refresh.left,
                L.btn_refresh.bottom - L.btn_refresh.top);
    place_child(hwnd, ID_STATUS, L.status.left, L.status.top,
                L.status.right - L.status.left, L.status.bottom - L.status.top);
    {
        const int combos[3] = { ID_MONITOR, ID_PRESET, ID_INPUT };
        for (i = 0; i < 3; i++) {
            HWND c = GetDlgItem(hwnd, combos[i]);
            if (!c)
                continue;
            SendMessageA(c, CB_SETITEMHEIGHT, (WPARAM)-1, S(UI_MAIN_FIELD_H));
            SendMessageA(c, CB_SETITEMHEIGHT, 0, S(UI_MAIN_COMBO_ITEM_H));
        }
    }
    for (i = 0; i < SLIDER_COUNT; i++)
        if (g_trackbars[i])
            SendMessageA(g_trackbars[i], TBM_SETTHUMBLENGTH, S(UI_MAIN_THUMB_LEN), 0);
    for (i = 0; i < SW_COUNT; i++)
        if (g_sw_trackbars[i])
            SendMessageA(g_sw_trackbars[i], TBM_SETTHUMBLENGTH, S(UI_MAIN_THUMB_LEN), 0);
}

static void apply_main_fonts(HWND hwnd)
{
    HWND child, c;
    if (!hwnd)
        return;
    for (child = GetWindow(hwnd, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
        SendMessageA(child, WM_SETFONT, (WPARAM)g_font, TRUE);
    c = GetDlgItem(hwnd, ID_STATUS);
    if (c)
        SendMessageA(c, WM_SETFONT, (WPARAM)g_font_small, TRUE);
    c = GetDlgItem(hwnd, ID_HEAD_MON);
    if (c)
        SendMessageA(c, WM_SETFONT, (WPARAM)g_font_small, TRUE);
    c = GetDlgItem(hwnd, ID_HEAD_DRV);
    if (c)
        SendMessageA(c, WM_SETFONT, (WPARAM)g_font_small, TRUE);
}

static void create_controls(HWND hwnd)
{
    HINSTANCE inst = (HINSTANCE)GetWindowLongPtrA(hwnd, GWLP_HINSTANCE);

    CreateWindowExA(0, "STATIC", "Monitor (hardware)", WS_CHILD | WS_VISIBLE,
                    0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)ID_HEAD_MON, inst, NULL);
    {
        HWND settings = CreateWindowExA(0, "BUTTON", "Settings",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                        0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)ID_SETTINGS, inst, NULL);
        g_button_proc = subclass(settings, button_proc);
    }
    CreateWindowExA(0, "STATIC", "Driver (software)", WS_CHILD | WS_VISIBLE,
                    0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)ID_HEAD_DRV, inst, NULL);

    CreateWindowExA(0, "STATIC", "Monitor", WS_CHILD | WS_VISIBLE,
                    0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)ID_LBL_MON, inst, NULL);
    HWND monitor = CreateWindowExA(0, "COMBOBOX", NULL,
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL |
                                   CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
                                   0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)ID_MONITOR, inst, NULL);
    for (int i = 0; i < g_mon_info_count; i++)
        SendMessageA(monitor, CB_ADDSTRING, 0, (LPARAM)g_mon_infos[i].name);
    if (g_selected_mon >= 0 && g_selected_mon < g_mon_info_count)
        SendMessageA(monitor, CB_SETCURSEL, g_selected_mon, 0);

    for (int i = 0; i < SLIDER_COUNT; i++) {
        CreateWindowExA(0, "STATIC", sliders[i].label, WS_CHILD | WS_VISIBLE,
                        0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)(ID_LBL_HW_BASE + i), inst, NULL);

        g_values[i] = CreateWindowExA(0, "STATIC", "0",
                                      WS_CHILD | WS_VISIBLE | SS_RIGHT,
                                      0, 0, 0, 0, hwnd, NULL, inst, NULL);

        g_trackbars[i] = CreateWindowExA(0, TRACKBAR_CLASSA, NULL,
                                         WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_AUTOTICKS |
                                         TBS_HORZ | TBS_FIXEDLENGTH,
                                         0, 0, 0, 0, hwnd,
                                         (HMENU)(INT_PTR)sliders[i].id, inst, NULL);
        SendMessageA(g_trackbars[i], TBM_SETRANGE, TRUE, MAKELONG(0, 100));
        SendMessageA(g_trackbars[i], TBM_SETTICFREQ, 10, 0);
        SendMessageA(g_trackbars[i], TBM_SETLINESIZE, 0, 2);
        SendMessageA(g_trackbars[i], TBM_SETPAGESIZE, 0, 10);
        g_track_proc = subclass(g_trackbars[i], track_proc);
    }

    CreateWindowExA(0, "STATIC", "Color preset", WS_CHILD | WS_VISIBLE,
                    0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)ID_LBL_PRESET, inst, NULL);
    HWND preset = CreateWindowExA(0, "COMBOBOX", NULL,
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL |
                                  CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
                                  0, 0, 0, 0, hwnd, (HMENU)ID_PRESET, inst, NULL);
    for (int i = 0; i < (int)(sizeof(presets) / sizeof(presets[0])); i++)
        SendMessageA(preset, CB_ADDSTRING, 0, (LPARAM)presets[i].name);

    CreateWindowExA(0, "STATIC", "Input", WS_CHILD | WS_VISIBLE,
                    0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)ID_LBL_INPUT, inst, NULL);
    HWND input = CreateWindowExA(0, "COMBOBOX", NULL,
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL |
                                 CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
                                 0, 0, 0, 0, hwnd, (HMENU)ID_INPUT, inst, NULL);
    for (int i = 0; i < (int)(sizeof(inputs) / sizeof(inputs[0])); i++)
        SendMessageA(input, CB_ADDSTRING, 0, (LPARAM)inputs[i].name);

    HWND combos[3] = { monitor, preset, input };
    for (int i = 0; i < 3; i++) {
        dark_control(combos[i]);
        g_combo_proc = subclass(combos[i], combo_proc);
    }

    for (int i = 0; i < SW_COUNT; i++) {
        CreateWindowExA(0, "STATIC", sw_sliders[i].label, WS_CHILD | WS_VISIBLE,
                        0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)(ID_LBL_SW_BASE + i), inst, NULL);
        g_sw_values[i] = CreateWindowExA(0, "STATIC", "0",
                                         WS_CHILD | WS_VISIBLE | SS_RIGHT,
                                         0, 0, 0, 0, hwnd, NULL, inst, NULL);
        g_sw_trackbars[i] = CreateWindowExA(0, TRACKBAR_CLASSA, NULL,
                                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_AUTOTICKS |
                                            TBS_HORZ | TBS_FIXEDLENGTH,
                                            0, 0, 0, 0, hwnd,
                                            (HMENU)(INT_PTR)sw_sliders[i].id, inst, NULL);
        int range = sw_sliders[i].max - sw_sliders[i].min;
        SendMessageA(g_sw_trackbars[i], TBM_SETRANGE, TRUE, MAKELONG(0, range));
        SendMessageA(g_sw_trackbars[i], TBM_SETTICFREQ, 10, 0);
        SendMessageA(g_sw_trackbars[i], TBM_SETLINESIZE, 0, sw_sliders[i].step);
        SendMessageA(g_sw_trackbars[i], TBM_SETPAGESIZE, 0, range / 10 > 0 ? range / 10 : 1);
        SendMessageA(g_sw_trackbars[i], TBM_SETPOS, TRUE, g_sw_vals[i] - sw_sliders[i].min);
        update_sw_value_label(i, g_sw_vals[i]);
        EnableWindow(g_sw_trackbars[i], g_mag_ok);
        EnableWindow(g_sw_values[i], g_mag_ok);
        g_track_proc = subclass(g_sw_trackbars[i], track_proc);
    }

    {
        HWND reset_sw = CreateWindowExA(0, "BUTTON", "Reset",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                        0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)ID_SW_RESET, inst, NULL);
        EnableWindow(reset_sw, g_mag_ok);
        g_button_proc = subclass(reset_sw, button_proc);
    }

    /* Main window startup toggle label: standard "Start with Windows". */
    {
        HWND startup = CreateWindowExA(0, "BUTTON", "Start with Windows",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                       0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)ID_STARTUP, inst, NULL);
        g_button_proc = subclass(startup, button_proc);
    }

    {
        HWND refresh = CreateWindowExA(0, "BUTTON", "Refresh",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                       0, 0, 0, 0, hwnd, (HMENU)ID_REFRESH, inst, NULL);
        g_button_proc = subclass(refresh, button_proc);
    }

    g_status = CreateWindowExA(0, "STATIC", "Starting...",
                               WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS,
                               0, 0, 0, 0, hwnd, (HMENU)ID_STATUS, inst, NULL);

    layout_main_controls(hwnd);
    apply_main_fonts(hwnd);
}

static void sync_ui_scale(HWND anchor, int monitor_dpi, const RECT *suggested, int recenter)
{
    HMONITOR mon;
    RECT work, rc, cur;
    DWORD style;
    int old_dpi = g_dpi;
    int changed;
    if (monitor_dpi <= 0)
        monitor_dpi = window_monitor_dpi(anchor);
    if (monitor_dpi <= 0)
        monitor_dpi = 96;
    mon = anchor ? MonitorFromWindow(anchor, MONITOR_DEFAULTTONEAREST) : NULL;
    monitor_work_area(mon, &work);
    g_monitor_dpi = monitor_dpi;
    g_dpi = resolve_ui_dpi(g_monitor_dpi, work.right - work.left, work.bottom - work.top,
                           UI_MAIN_W, UI_MAIN_H);
    changed = g_dpi != old_dpi;
    if (changed) {
        create_app_fonts();
        if (g_main && IsWindow(g_main)) {
            layout_main_controls(g_main);
            apply_main_fonts(g_main);
        }
    }
    if (g_main && IsWindow(g_main)) {
        style = (DWORD)GetWindowLongPtrA(g_main, GWL_STYLE) & ~WS_VISIBLE;
        rc = window_rect_for_client_logical(UI_MAIN_W, UI_MAIN_H, g_dpi, style);
        {
            int ow = rc.right - rc.left, oh = rc.bottom - rc.top;
            if (GetWindowRect(g_main, &cur)) {
                int x = cur.left, y = cur.top;
                if (suggested) {
                    x = suggested->left;
                    y = suggested->top;
                } else if (recenter || changed) {
                    x = work.left + ((work.right - work.left) - ow) / 2;
                    y = work.top + ((work.bottom - work.top) - oh) / 2;
                }
                if (x < work.left) x = work.left;
                if (y < work.top) y = work.top;
                if (x + ow > work.right) x = work.right - ow;
                if (y + oh > work.bottom) y = work.bottom - oh;
                if (x < work.left) x = work.left;
                if (y < work.top) y = work.top;
                SetWindowPos(g_main, NULL, x, y, ow, oh, SWP_NOZORDER | SWP_NOACTIVATE);
                InvalidateRect(g_main, NULL, TRUE);
            }
        }
    }
    if (g_settings_hwnd && IsWindow(g_settings_hwnd)) {
        style = (DWORD)GetWindowLongPtrA(g_settings_hwnd, GWL_STYLE) & ~WS_VISIBLE;
        rc = window_rect_for_client_logical(UI_SETTINGS_W, UI_SETTINGS_H, g_dpi, style);
        {
            int ow = rc.right - rc.left, oh = rc.bottom - rc.top;
            int ww = work.right - work.left, wh = work.bottom - work.top;
            int x, y;
            if (ow > ww) ow = ww;
            if (oh > wh) oh = wh;
            x = work.left + (ww - ow) / 2;
            y = work.top + (wh - oh) / 2;
            if (x < work.left) x = work.left;
            if (y < work.top) y = work.top;
            if (x + ow > work.right) x = work.right - ow;
            if (y + oh > work.bottom) y = work.bottom - oh;
            if (x < work.left) x = work.left;
            if (y < work.top) y = work.top;
            SetWindowPos(g_settings_hwnd, NULL, x, y, ow, oh, SWP_NOZORDER | SWP_NOACTIVATE);
            InvalidateRect(g_settings_hwnd, NULL, FALSE);
        }
    }
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (g_msg_taskbar_created && msg == g_msg_taskbar_created) {
        if (!g_silent)
            add_tray_icon(hwnd);
        return 0;
    }

    LRESULT ui;
    if (ui_message(hwnd, msg, wp, lp, &ui))
        return ui;

    switch (msg) {
    case WM_DPICHANGED:
        sync_ui_scale(hwnd, (int)HIWORD(wp), (const RECT *)lp, 0);
        return 0;

    case WM_DISPLAYCHANGE:
        sync_ui_scale(hwnd, 0, NULL, 0);
        return 0;

    case WM_SETTINGCHANGE:
        if (wp == SPI_SETWORKAREA ||
            (lp && lstrcmpiA((const char *)lp, "WorkArea") == 0))
            sync_ui_scale(hwnd, 0, NULL, 0);
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE) {
            HWND startup = GetDlgItem(hwnd, ID_STARTUP);
            if (startup)
                InvalidateRect(startup, NULL, FALSE);
        }
        return 0;

    case WM_CREATE:
        g_main = hwnd;
        create_controls(hwnd);
        if (!g_silent)
            add_tray_icon(hwnd);
        refresh_all(hwnd);
        if (!apply_software_color(-1))
            software_color_controls_available(hwnd, 0);
        if (!g_dev) {
            SetTimer(hwnd, TIMER_LINK, 150, NULL);
            link_tick(hwnd);
        }
        return 0;

    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_MINIMIZE) {
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        break;

    case WM_HSCROLL:
        if (!lp || !IsWindowEnabled((HWND)lp))
            return 0;
        for (int i = 0; i < SLIDER_COUNT; i++) {
            if ((HWND)lp == g_trackbars[i]) {
                update_value_label(i, (int)SendMessageA(g_trackbars[i], TBM_GETPOS, 0, 0));
                g_dirty[i] = 1;
                SetTimer(hwnd, TIMER_APPLY, 120, NULL);
                return 0;
            }
        }
        for (int i = 0; i < SW_COUNT; i++) {
            if ((HWND)lp == g_sw_trackbars[i]) {
                int pos = (int)SendMessageA(g_sw_trackbars[i], TBM_GETPOS, 0, 0);
                int val = pos + sw_sliders[i].min;
                int step = sw_sliders[i].step;
                if (step > 1) {
                    int snapped = ((val + step / 2) / step) * step;
                    if (snapped != val) {
                        val = snapped;
                        SendMessageA(g_sw_trackbars[i], TBM_SETPOS, TRUE,
                                     (LPARAM)(val - sw_sliders[i].min));
                    }
                }
                g_sw_vals[i] = val;
                update_sw_value_label(i, val);
                g_sw_dirty[i] = 1;
                SetTimer(hwnd, TIMER_APPLY, 120, NULL);
                return 0;
            }
        }
        return 0;

    case WM_TIMER:
        if (wp == TIMER_LINK) {
            if (g_dev)
                return 0;
            link_tick(hwnd);
            /* Poll commands every 150 ms while visible, and 250 ms while
               hidden in the tray so hub actions still feel immediate; the
               state publish itself is dirty-checked with a slow heartbeat
               in lightlink.c. */
            SetTimer(hwnd, TIMER_LINK, IsWindowVisible(hwnd) ? 150 : 250, NULL);
            return 0;
        }
        if (wp == TIMER_TRAY_CLICK) {
            KillTimer(hwnd, TIMER_TRAY_CLICK);
            if (tray_mini_enabled())
                show_tray_flyout_choice(hwnd, g_tray_click_pt);
            return 0;
        }
        if (wp == TIMER_APPLY) {
            KillTimer(hwnd, TIMER_APPLY);
            for (int i = 0; i < SLIDER_COUNT; i++) {
                if (g_dirty[i]) {
                    g_dirty[i] = 0;
                    apply_slider(i);
                }
            }
            for (int i = 0; i < SW_COUNT; i++) {
                if (g_sw_dirty[i]) {
                    g_sw_dirty[i] = 0;
                    if (!apply_software_color(i))
                        set_status("Software color change failed");
                }
            }
        }
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);

        if (id == ID_MONITOR && code == CBN_SELCHANGE) {
            int sel = (int)SendMessageA(GetDlgItem(hwnd, ID_MONITOR), CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < g_mon_info_count) {
                KillTimer(hwnd, TIMER_APPLY);
                for (int i = 0; i < SLIDER_COUNT; i++)
                    g_dirty[i] = 0;
                g_selected_mon = sel;
                save_selected_monitor();
                open_monitor(sel);
                char title[160];
                make_main_title(title, sizeof(title));
                SetWindowTextA(hwnd, title);
                refresh_all(hwnd);
            }
            return 0;
        }
        if (id == ID_REFRESH) {
            refresh_all(hwnd);
            return 0;
        }
        if (id == ID_SETTINGS && code == BN_CLICKED) {
            settings_open(hwnd);
            return 0;
        }
        if (id == ID_STARTUP && code == BN_CLICKED) {
            int enable = !startup_is_enabled();
            if (startup_set_enabled(enable)) {
                set_status(enable ? "Start with Windows enabled" : "Start with Windows disabled");
            } else {
                set_status("Could not update startup setting");
            }
            InvalidateRect(GetDlgItem(hwnd, ID_STARTUP), NULL, FALSE);
            return 0;
        }
        if (id == ID_SW_RESET) {
            if (!g_mag_ok)
                return 0;
            for (int i = 0; i < SW_COUNT; i++) {
                g_sw_vals[i] = sw_sliders[i].def;
                SendMessageA(g_sw_trackbars[i], TBM_SETPOS, TRUE,
                             (LPARAM)(g_sw_vals[i] - sw_sliders[i].min));
                update_sw_value_label(i, g_sw_vals[i]);
                save_sw_value(i);
            }
            if (apply_software_color(-1))
                set_status("Software color reset");
            else
                set_status("Software color change failed");
            return 0;
        }
        if (id == ID_PRESET && code == CBN_SELCHANGE) {
            int sel = (int)SendMessageA(GetDlgItem(hwnd, ID_PRESET), CB_GETCURSEL, 0, 0);
            if (!g_mon_ok || !g_ddc_ok || !g_preset_supported) {
                set_status("Color preset is not supported by this monitor");
                return 0;
            }
            if (sel >= 0 && sel < (int)(sizeof(presets) / sizeof(presets[0]))) {
                char buf[128];
                if (vcp_set(0x14, presets[sel].value)) {
                    Sleep(80);
                    refresh_all(hwnd);
                    if (presets[sel].value == 0x0B)
                        wsprintfA(buf, "Color preset = %s (RGB gains active)", presets[sel].name);
                    else
                        wsprintfA(buf, "Color preset = %s - RGB gains only apply in User 1", presets[sel].name);
                } else {
                    wsprintfA(buf, "Color preset change failed - check DDC/CI");
                }
                set_status(buf);
            }
            return 0;
        }
        if (id == ID_INPUT && code == CBN_SELCHANGE) {
            int sel = (int)SendMessageA(GetDlgItem(hwnd, ID_INPUT), CB_GETCURSEL, 0, 0);
            if (!g_mon_ok || !g_ddc_ok || !g_input_supported) {
                set_status("Input source is not supported by this monitor");
                return 0;
            }
            if (sel >= 0 && sel < (int)(sizeof(inputs) / sizeof(inputs[0]))) {
                char buf[96];
                if (vcp_set(0x60, inputs[sel].value))
                    wsprintfA(buf, "Input = %s", inputs[sel].name);
                else
                    wsprintfA(buf, "Input change failed - check DDC/CI");
                set_status(buf);
            }
            return 0;
        }
        return 0;
    }

    case WM_TRAYICON:
        switch (LOWORD(lp)) {
        case WM_LBUTTONUP:
            if (GetTickCount() - g_last_tray_dblclick_tick > (DWORD)GetDoubleClickTime()) {
                GetCursorPos(&g_tray_click_pt);
                SetTimer(hwnd, TIMER_TRAY_CLICK, GetDoubleClickTime(), NULL);
            }
            break;
        case WM_LBUTTONDBLCLK:
            KillTimer(hwnd, TIMER_TRAY_CLICK);
            g_last_tray_dblclick_tick = GetTickCount();
            show_main_window(hwnd);
            break;
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            KillTimer(hwnd, TIMER_TRAY_CLICK);
            show_tray_context_menu(hwnd);
            break;
        }
        return 0;

    case WM_APP_QUIT:
        DestroyWindow(hwnd);
        return 0;

    case WM_APP_SHOW:
        show_main_window(hwnd);
        return 0;

    case WM_NCHITTEST: {
        LRESULT hit = DefWindowProcA(hwnd, msg, wp, lp);
        if (hit == HTLEFT || hit == HTRIGHT || hit == HTTOP || hit == HTBOTTOM ||
            hit == HTTOPLEFT || hit == HTTOPRIGHT || hit == HTBOTTOMLEFT ||
            hit == HTBOTTOMRIGHT)
            return HTBORDER;
        return hit;
    }

    case WM_EXITSIZEMOVE:
        save_window_placement(hwnd);
        return 0;

    case WM_CLOSE:
        save_window_placement(hwnd);
        ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_DESTROY:
        save_window_placement(hwnd);
        KillTimer(hwnd, TIMER_LINK);
        release_monitor_handle();
        remove_tray_icon();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static int ensure_shortcut(int csidl)
{
    WCHAR folder[MAX_PATH];
    WCHAR exe[MAX_PATH];
    WCHAR link[MAX_PATH];
    WCHAR dir[MAX_PATH];
    WCHAR *slash;
    HRESULT hr;
    IShellLinkW *sl = NULL;
    int saved = 0;

    if (!SHGetSpecialFolderPathW(NULL, folder, csidl, FALSE))
        return 0;
    if (!GetModuleFileNameW(NULL, exe, MAX_PATH))
        return 0;
    wsprintfW(link, L"%s\\LightMonitor.lnk", folder);
    lstrcpynW(dir, exe, MAX_PATH);
    slash = wcsrchr(dir, L'\\');
    if (slash)
        *slash = L'\0';

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                   &IID_IShellLinkW, (void **)&sl))) {
        IPersistFile *pf = NULL;
        sl->lpVtbl->SetPath(sl, exe);
        sl->lpVtbl->SetArguments(sl, L"--window");
        sl->lpVtbl->SetWorkingDirectory(sl, dir);
        sl->lpVtbl->SetIconLocation(sl, exe, 0);
        sl->lpVtbl->SetDescription(sl, L"LightMonitor");
        if (SUCCEEDED(sl->lpVtbl->QueryInterface(sl, &IID_IPersistFile, (void **)&pf))) {
            saved = SUCCEEDED(pf->lpVtbl->Save(pf, link, TRUE));
            pf->lpVtbl->Release(pf);
        }
        sl->lpVtbl->Release(sl);
    }
    if (SUCCEEDED(hr))
        CoUninitialize();
    return saved;
}

static int shortcut_exists_in(int csidl, const WCHAR *name)
{
    WCHAR folder[MAX_PATH];
    WCHAR path[MAX_PATH];
    if (!SHGetSpecialFolderPathW(NULL, folder, csidl, FALSE))
        return 0;
    wsprintfW(path, L"%s\\%s", folder, name);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static int remove_shortcut_in(int csidl, const WCHAR *name)
{
    WCHAR folder[MAX_PATH];
    WCHAR path[MAX_PATH];
    if (!SHGetSpecialFolderPathW(NULL, folder, csidl, FALSE))
        return 1;
    wsprintfW(path, L"%s\\%s", folder, name);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
        return 1;
    if (DeleteFileW(path))
        return 1;
    return GetLastError() == ERROR_FILE_NOT_FOUND ||
           GetLastError() == ERROR_PATH_NOT_FOUND;
}

static int shortcut_set_enabled(int which, int enable)
{
    if (g_dev) {
        g_dev_shortcut[which] = enable ? 1 : 0; /* DEV wall: no shortcut writes */
        return 1;
    }
    int user_csidl = which == SHORTCUT_DESKTOP ? CSIDL_DESKTOPDIRECTORY : CSIDL_PROGRAMS;
    int pub_csidl = which == SHORTCUT_DESKTOP ? CSIDL_COMMON_DESKTOPDIRECTORY
                                              : CSIDL_COMMON_PROGRAMS;
    int ok = 1;
    if (enable) {
        ok = ensure_shortcut(user_csidl) ||
             shortcut_exists_in(user_csidl, L"LightMonitor.lnk");
    } else {
        ok = remove_shortcut_in(user_csidl, L"LightMonitor.lnk");
        /* Own public shortcut is removed only when the user can write there. */
        remove_shortcut_in(pub_csidl, L"LightMonitor.lnk");
    }
    shortcut_setting_set(which, enable);
    return ok;
}

static void ensure_shortcuts(void)
{
    if (g_dev)
        return; /* DEV gate: no shortcut writes */
    /* Respect the per-shortcut preferences (default ON for existing installs)
       and never recreate a shortcut the user turned off. All-users installs
       keep only the machine-wide shortcuts that setup creates. */
    if (shortcut_setting_get(SHORTCUT_DESKTOP) &&
        !shortcut_exists_in(CSIDL_COMMON_DESKTOPDIRECTORY, L"LightMonitor.lnk") &&
        !shortcut_exists_in(CSIDL_DESKTOPDIRECTORY, L"LightMonitor.lnk"))
        ensure_shortcut(CSIDL_DESKTOPDIRECTORY);
    if (shortcut_setting_get(SHORTCUT_STARTMENU) &&
        !shortcut_exists_in(CSIDL_COMMON_PROGRAMS, L"LightMonitor.lnk") &&
        !shortcut_exists_in(CSIDL_PROGRAMS, L"LightMonitor.lnk"))
        ensure_shortcut(CSIDL_PROGRAMS);
}

/* Native Windows 11 error dialog (TaskDialogIndirect from comctl32 v6 via
 * manifest), with MessageBoxW fallback if v6 common controls are unavailable. */
static void ui_show_error(HWND owner, const wchar_t *title, const wchar_t *body)
{
    typedef HRESULT (WINAPI *PFN_TaskDialogIndirect)(const TASKDIALOGCONFIG *, int *, int *, BOOL *);
    HMODULE comctl = GetModuleHandleA("comctl32.dll");
    PFN_TaskDialogIndirect task_dialog = comctl
        ? (PFN_TaskDialogIndirect)(void (*)(void))GetProcAddress(comctl, "TaskDialogIndirect")
        : NULL;
    if (task_dialog) {
        TASKDIALOGCONFIG cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.cbSize = sizeof(cfg);
        cfg.hwndParent = owner;
        cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
        cfg.pszWindowTitle = title;
        cfg.pszMainIcon = TD_ERROR_ICON;
        cfg.pszContent = body;
        cfg.dwCommonButtons = TDCBF_OK_BUTTON;
        if (SUCCEEDED(task_dialog(&cfg, NULL, NULL, NULL)))
            return;
    }
    MessageBoxW(owner, body, title, MB_ICONERROR | MB_OK);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
    (void)prev;
    /* DEV must be resolved before --service / mutex / class / registry handling. */
    int dev_mode = dev_exe_name_is_dev() ||
                   dev_cmdline_has_flag(cmdline, "--dev");
    dev_apply_identity(dev_mode);
    if (g_dev && !dev_identity_valid()) {
        /* Fail closed: never fall back to the installed app's identity. */
        ui_show_error(NULL, L"LightMonitor DEV",
                      L"LightMonitor DEV could not resolve its isolated identity. "
                      L"Aborting instead of touching the installed app's data.");
        return 1;
    }
    if (cmdline && strstr(cmdline, "--apply-portable-update") != NULL) {
        /* Internal one-shot helper spawned by the portable update fallback. */
        int wargc = 0, rc = 1;
        LPWSTR *wargv;
        if (g_dev)
            return 1;
        wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
        if (!wargv)
            return 1;
        for (int i = 1; i + 3 < wargc; ++i) {
            if (wcscmp(wargv[i], L"--apply-portable-update") == 0) {
                char stage[MAX_PATH * 4], zip[MAX_PATH * 4];
                if (WideCharToMultiByte(CP_UTF8, 0, wargv[i + 1], -1, stage, sizeof(stage),
                                        NULL, NULL) > 0 &&
                    WideCharToMultiByte(CP_UTF8, 0, wargv[i + 2], -1, zip, sizeof(zip),
                                        NULL, NULL) > 0) {
                    unsigned long pid = (unsigned long)wcstoul(wargv[i + 3], NULL, 10);
                    rc = updater_run_portable_helper(stage, zip, pid);
                }
                break;
            }
        }
        LocalFree(wargv);
        return rc;
    }
    if (dev_aumid())
        SetCurrentProcessExplicitAppUserModelID(dev_aumid());

    int want_service = cmdline && strstr(cmdline, "--service") != NULL;
    int explicit_window = cmdline && strstr(cmdline, "--window") != NULL;
    int explicit_minimized = cmdline && strstr(cmdline, "--minimized") != NULL;
    int start_silent = cmdline && strstr(cmdline, "--silent") != NULL;
    g_silent = start_silent;
    int start_hidden = !explicit_window || start_silent;
    if (want_service && !explicit_minimized && !start_silent)
        return run_color_service();

    /* Single UI instance: a second launch restores the running window
       (including one hidden at sign-in or in the tray) and exits. */
    HANDLE ui_mutex = CreateMutexA(NULL, TRUE, dev_ui_mutex());
    if (ui_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(ui_mutex);
        if (!explicit_minimized && !start_silent) {
            HWND existing = NULL;
            for (int i = 0; i < 50 && !(existing = FindWindowA(dev_main_class(), NULL)); i++)
                Sleep(10);
            if (existing) {
                /* The direct show is instant; the LightLink command makes a
                   silent running instance unsilence (tray + visible=1). */
                DWORD existing_pid = 0;
                GetWindowThreadProcessId(existing, &existing_pid);
                if (existing_pid)
                    AllowSetForegroundWindow(existing_pid);
                PostMessageA(existing, WM_APP_SHOW, 0, 0);
                show_main_window(existing);
                if (!g_dev)
                    lightlink_send_command(LIGHTLINK_APP_KEY, "show_window", NULL);
            }
        }
        return 0;
    }

    updates_cleanup_on_start();
    if (!g_dev)
        lightlink_init(LIGHTLINK_APP_KEY);

    dpi_enable(); /* PerMonitorV2 runtime fallback (manifest is primary) */
    g_monitor_dpi = 96;
    {
        HDC screen = GetDC(NULL);
        int md = screen ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
        if (screen)
            ReleaseDC(NULL, screen);
        if (md > 0)
            g_monitor_dpi = md;
    }
    {
        RECT work;
        if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0)) {
            work.left = 0;
            work.top = 0;
            work.right = GetSystemMetrics(SM_CXSCREEN);
            work.bottom = GetSystemMetrics(SM_CYSCREEN);
        }
        g_dpi = resolve_ui_dpi(g_monitor_dpi, work.right - work.left,
                               work.bottom - work.top, UI_MAIN_W, UI_MAIN_H);
    }
    load_theme();
    create_app_fonts();

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    if (!load_api()) {
        ui_show_error(NULL, L"LightMonitor",
                      L"Could not load the DDC/CI interface from dxva2.dll.\n\n"
                      L"LightMonitor requires Windows 10 or Windows 11 x64.");
        return 1;
    }
    if (enumerate_monitors() == 0) {
        ui_show_error(NULL, L"LightMonitor",
                      L"No physical monitors found.\n\n"
                      L"Check the display connection and System > DDC/CI = On "
                      L"in the monitor OSD menu.");
        return 1;
    }
    load_saved_monitor(&g_selected_mon);
    if (!open_monitor(g_selected_mon) && g_selected_mon != 0) {
        g_selected_mon = 0;
        open_monitor(0);
    }

    load_sw_values();
    init_software_color();
    if (want_service)
        service_ensure_running();

    startup_refresh_existing();
    ensure_shortcuts();

    char title[160];
    make_main_title(title, sizeof(title));

    g_msg_taskbar_created = RegisterWindowMessageA("TaskbarCreated");

    g_icon_big = (HICON)LoadImageA(inst, MAKEINTRESOURCEA(APP_ICON_ID), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
                                   LR_DEFAULTCOLOR);
    g_icon_small = (HICON)LoadImageA(inst, MAKEINTRESOURCEA(APP_ICON_ID), IMAGE_ICON,
                                     GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                     LR_DEFAULTCOLOR);

    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hIcon = g_icon_big;
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = dev_main_class();
    if (!RegisterClassA(&wc))
        return 1;

    DWORD style = LM_MAIN_WINDOW_STYLE;
    RECT rc = window_rect_for_client_logical(UI_MAIN_W, UI_MAIN_H, g_dpi, style);

    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, title, style,
                                CW_USEDEFAULT, CW_USEDEFAULT,
                                rc.right - rc.left, rc.bottom - rc.top,
                                NULL, NULL, inst, NULL);
    if (!hwnd) {
        release_monitor_handle();
        return 1;
    }

    if (g_icon_big)
        SendMessageA(hwnd, WM_SETICON, ICON_BIG, (LPARAM)g_icon_big);
    if (g_icon_small)
        SendMessageA(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)g_icon_small);

    apply_window_theme(hwnd);
    {
        RECT saved;
        int maximized = 0;
        if (load_window_placement(&saved, &maximized)) {
            SetWindowPos(hwnd, NULL, saved.left, saved.top, saved.right - saved.left,
                         saved.bottom - saved.top, SWP_NOZORDER | SWP_NOACTIVATE);
            if (maximized)
                ShowWindow(hwnd, SW_SHOWMAXIMIZED);
        } else {
            center_window(hwnd);
        }
    }
    if (start_hidden) {
        ShowWindow(hwnd, SW_HIDE);
    } else {
        ShowWindow(hwnd, IsZoomed(hwnd) ? SW_SHOWMAXIMIZED : show);
        UpdateWindow(hwnd);
        force_foreground(hwnd);
    }

    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageA(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }
    return 0;
}