/* Pure-logic tests (build\LightMonitor-tests.exe, tests only): DEV identity
 * and fail-closed resolution, the DEV fake dxva2 backend wall, DEV gates
 * (startup Run untouched, no Magnification/service, in-memory startup) and
 * capabilities parsing. Windowless, no window/OS input, no registry writes,
 * no DDC/CI: the real dxva2 module is never loaded (asserted below). */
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

#define WinMain lightmonitor_tests_unused_winmain
#include "../lightmonitor.c"
#undef WinMain

#define EXPECT(cond)                                                          \
    do {                                                                      \
        if (!(cond)) {                                                        \
            printf("  FAIL %s:%d: %s\n", __func__, __LINE__, #cond);          \
            ok = 0;                                                           \
        }                                                                     \
    } while (0)

static int test_dev_detection(void)
{
    int ok = 1;
    EXPECT(dev_path_is_dev("C:\\apps\\LightMonitor-DEV.exe"));
    EXPECT(dev_path_is_dev("c:\\apps\\lightmonitor-dev.exe"));
    EXPECT(!dev_path_is_dev("C:\\apps\\LightMonitor.exe"));
    EXPECT(!dev_path_is_dev("C:\\apps\\LightMonitor-cli.exe"));
    EXPECT(!dev_path_is_dev(""));
    EXPECT(!dev_path_is_dev(NULL));
    EXPECT(dev_cmdline_has_flag("--dev", "--dev"));
    EXPECT(dev_cmdline_has_flag("--service --dev", "--dev"));
    EXPECT(dev_cmdline_has_flag("--window --minimized --dev", "--dev"));
    EXPECT(dev_cmdline_has_flag("\"--dev\"", "--dev") == 0); /* quoted literal not a token */
    EXPECT(!dev_cmdline_has_flag("--developer", "--dev"));
    EXPECT(!dev_cmdline_has_flag("--window --minimized", "--dev"));
    EXPECT(!dev_cmdline_has_flag("", "--dev"));
    EXPECT(!dev_cmdline_has_flag(NULL, "--dev"));
    return ok;
}

static int test_identity_prod(void)
{
    int ok = 1;
    char title[160];
    EXPECT(dev_apply_identity(0) == 1);
    EXPECT(!g_dev);
    EXPECT(strcmp(kAppKey, "Software\\LightMonitor") == 0);
    EXPECT(strcmp(dev_ui_mutex(), "Local\\LightMonitor.UI") == 0);
    EXPECT(strcmp(dev_color_service_mutex(), "Local\\LightMonitor.ColorService") == 0);
    EXPECT(strcmp(dev_main_class(), "LightMonitorWindow") == 0);
    EXPECT(strcmp(dev_tray_flyout_class(), "LightMonitorTrayFlyout") == 0);
    EXPECT(strcmp(dev_app_name(), "LightMonitor") == 0);
    EXPECT(dev_aumid() == NULL);
    EXPECT(dev_identity_valid());
    lstrcpynA(g_monitor_name, "FakeMon 27 4K UHD", sizeof(g_monitor_name));
    make_main_title(title, sizeof(title));
    EXPECT(strcmp(title, "LightMonitor - FakeMon 27 4K UHD") == 0);
    g_monitor_name[0] = '\0';
    make_main_title(title, sizeof(title));
    EXPECT(strcmp(title, "LightMonitor - Monitor") == 0);
    return ok;
}

static int test_identity_dev(void)
{
    int ok = 1;
    char title[160];
    EXPECT(dev_apply_identity(1) == 1);
    EXPECT(g_dev);
    EXPECT(strcmp(kAppKey, "Software\\LightMonitor-DEV") == 0);
    EXPECT(strcmp(dev_ui_mutex(), "Local\\LightMonitor-DEV.UI") == 0);
    EXPECT(strcmp(dev_color_service_mutex(), "Local\\LightMonitor-DEV.ColorService") == 0);
    EXPECT(strcmp(dev_main_class(), "LightMonitorWindow-DEV") == 0);
    EXPECT(strcmp(dev_tray_flyout_class(), "LightMonitorTrayFlyout-DEV") == 0);
    EXPECT(strcmp(dev_app_name(), "LightMonitor v" LIGHTMONITOR_VERSION_ANSI " (DEV)") == 0);
    EXPECT(dev_aumid() != NULL);
    EXPECT(lstrcmpW(dev_aumid(), L"LightSuite.LightMonitor-DEV") == 0);
    EXPECT(dev_identity_valid());
    lstrcpynA(g_monitor_name, "FakeMon 24 FHD", sizeof(g_monitor_name));
    make_main_title(title, sizeof(title));
    EXPECT(strcmp(title, "LightMonitor - FakeMon 24 FHD (DEV)") == 0);
    g_monitor_name[0] = '\0';
    make_main_title(title, sizeof(title));
    EXPECT(strcmp(title, "LightMonitor - Monitor (DEV)") == 0);
    return ok;
}

static int test_fail_closed(void)
{
    int ok = 1;
    const char *saved;
    EXPECT(dev_apply_identity(1) == 1);
    EXPECT(dev_identity_valid());
    /* A dev identity that loses its isolated key must be rejected. */
    saved = kAppKey;
    kAppKey = "Software\\LightMonitor";
    EXPECT(!dev_identity_valid());
    kAppKey = saved;
    EXPECT(dev_identity_valid());
    /* Truthy non-1 flags still resolve to the isolated identity. */
    EXPECT(dev_apply_identity(7) == 1);
    EXPECT(g_dev == 1);
    EXPECT(strcmp(kAppKey, "Software\\LightMonitor-DEV") == 0);
    EXPECT(dev_apply_identity(0) == 1);
    EXPECT(!g_dev);
    return ok;
}

static int test_fake_backend(void)
{
    int ok = 1;
    DWORD cur = 0, max = 0;
    PFN_GetVcp saved_get;
    PFN_SetVcp saved_set;

    EXPECT(dev_apply_identity(1) == 1);
    EXPECT(GetModuleHandleA("dxva2.dll") == NULL);
    dev_fake_reset();
    EXPECT(load_api() == 1);
    EXPECT(GetModuleHandleA("dxva2.dll") == NULL); /* DEV never loads dxva2 */
    EXPECT(pEnumMonitors == fake_enum_monitors);
    EXPECT(pGetCount == fake_get_count);
    EXPECT(pGetPhys == fake_get_phys);
    EXPECT(pDestroy == fake_destroy_phys);
    EXPECT(pGetVcp == fake_get_vcp);
    EXPECT(pSetVcp == fake_set_vcp);
    EXPECT(pCapsLen == fake_caps_len);
    EXPECT(pCapsReply == fake_caps_reply);

    EXPECT(enumerate_monitors() == FAKE_MON_COUNT);
    EXPECT(strcmp(g_mon_infos[0].name, "FakeMon 27 4K UHD") == 0);
    EXPECT(strcmp(g_mon_infos[1].name, "FakeMon 24 FHD") == 0);
    EXPECT(!g_mon_ok);
    EXPECT(open_monitor(0) == 1);
    EXPECT(g_mon_ok && g_monitor == (HANDLE)(INT_PTR)1);
    EXPECT(strcmp(g_monitor_name, "FakeMon 27 4K UHD") == 0);
    EXPECT(g_caps_known && g_preset_supported && g_input_supported);
    for (int i = 0; i < SLIDER_COUNT; i++)
        EXPECT(g_slider_supported[i]);

    EXPECT(vcp_get(0x10, &cur, &max) == 1);
    EXPECT(cur == 80 && max == 100);
    EXPECT(vcp_set(0x10, 42) == 1);
    EXPECT(g_fake_vcp[0x10] == 42 && g_fake_vcp_set_calls == 1);
    EXPECT(vcp_get(0x10, &cur, NULL) == 1 && cur == 42);
    EXPECT(g_real_vcp_get_calls == 0 && g_real_vcp_set_calls == 0);

    g_fake_vcp_fail[0x12] = 1;
    EXPECT(vcp_get(0x12, &cur, NULL) == 0 && cur == 0);
    EXPECT(vcp_set(0x12, 10) == 0 && g_fake_vcp[0x12] == 60);
    g_fake_vcp_fail[0x12] = 0;

    /* DEV refuses a non-fake API pointer instead of calling it. */
    saved_get = pGetVcp;
    pGetVcp = (PFN_GetVcp)(void (*)(void))fake_caps_len;
    EXPECT(vcp_get(0x10, &cur, NULL) == 0);
    pGetVcp = saved_get;
    saved_set = pSetVcp;
    pSetVcp = (PFN_SetVcp)(void (*)(void))fake_caps_len;
    EXPECT(vcp_set(0x10, 5) == 0 && g_fake_vcp[0x10] == 42);
    pSetVcp = saved_set;

    g_fake_ddc_fail = 1;
    EXPECT(vcp_get(0x10, &cur, NULL) == 0);
    EXPECT(vcp_set(0x10, 7) == 0 && g_fake_vcp[0x10] == 42);
    g_fake_ddc_fail = 0;

    EXPECT(open_monitor(1) == 1);
    EXPECT(g_monitor == (HANDLE)(INT_PTR)2);
    EXPECT(strcmp(g_monitor_name, "FakeMon 24 FHD") == 0);

    g_fake_open_fail = 1;
    EXPECT(open_monitor(0) == 0 && !g_mon_ok);
    g_fake_open_fail = 0;

    g_fake_caps = "(capabilities) vcp(10 12 60) mccs_ver(2.2)";
    EXPECT(open_monitor(0) == 1 && g_caps_known);
    EXPECT(g_slider_supported[0] && g_slider_supported[1]);
    EXPECT(!g_slider_supported[2] && !g_slider_supported[3] && !g_slider_supported[4]);
    EXPECT(!g_preset_supported && g_input_supported);
    release_monitor_handle();
    EXPECT(!g_mon_ok && g_monitor == NULL && !g_caps_known);
    EXPECT(g_real_vcp_get_calls == 0 && g_real_vcp_set_calls == 0);
    return ok;
}

static int test_dev_gates(void)
{
    int ok = 1;
    char before[1024] = "", after[1024] = "";
    DWORD sz_before = sizeof(before), sz_after = sizeof(after), type = 0;
    LONG r_before, r_after;

    r_before = RegGetValueA(HKEY_CURRENT_USER,
                            "Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                            "LightMonitor", RRF_RT_REG_SZ, &type, before, &sz_before);
    EXPECT(dev_apply_identity(1) == 1);
    dev_fake_reset();

    /* Startup checkbox is in-memory only in DEV; the prod Run entry is untouched. */
    EXPECT(startup_is_enabled() == 0);
    EXPECT(startup_set_enabled(1) == 1 && startup_is_enabled() == 1);
    EXPECT(startup_set_enabled(0) == 1 && startup_is_enabled() == 0);
    startup_refresh_existing();
    startup_set_tray_flag(1);
    r_after = RegGetValueA(HKEY_CURRENT_USER,
                           "Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                           "LightMonitor", RRF_RT_REG_SZ, &type, after, &sz_after);
    EXPECT(r_before == r_after);
    if (r_before == ERROR_SUCCESS) {
        EXPECT(sz_before == sz_after && strcmp(before, after) == 0);
    }

    /* Fake driver: sliders available, no Magnification module, no helper service. */
    EXPECT(GetModuleHandleA("magnification.dll") == NULL);
    EXPECT(init_software_color() == 1 && g_mag_ok == 1);
    EXPECT(GetModuleHandleA("magnification.dll") == NULL);
    EXPECT(apply_software_color(-1) == 1);
    EXPECT(service_ensure_running() == 0);
    EXPECT(run_color_service() == 0);
    EXPECT(service_is_running() == 0);
    EXPECT(GetModuleHandleA("dxva2.dll") == NULL);
    return ok;
}

static int test_caps_parse(void)
{
    int ok = 1;

    caps_reset();
    caps_parse("(capabilities) vcp(10 12 16 60) mccs_ver(2.2)");
    EXPECT(g_caps_known);
    EXPECT(g_slider_supported[0] && g_slider_supported[1] && g_slider_supported[2]);
    EXPECT(!g_slider_supported[3] && !g_slider_supported[4]);
    EXPECT(!g_preset_supported && g_input_supported);

    caps_reset();
    caps_parse("(capabilities) vcp(10 12 14 16 18 1A 60) mccs_ver(2.2)");
    EXPECT(g_caps_known && g_preset_supported && g_input_supported);
    for (int i = 0; i < SLIDER_COUNT; i++)
        EXPECT(g_slider_supported[i]);

    caps_reset();
    caps_parse("VCP(10 12)");
    EXPECT(g_caps_known && g_slider_supported[0] && g_slider_supported[1]);
    EXPECT(!g_slider_supported[2] && !g_preset_supported && !g_input_supported);

    caps_reset();
    caps_parse("(capabilities) vcp(10 (12 14) 60) mccs_ver(2.2)");
    EXPECT(g_caps_known && g_slider_supported[0] && !g_slider_supported[1]);
    EXPECT(!g_preset_supported && g_input_supported);

    caps_reset();
    caps_parse("(capabilities) vcp(110 12) mccs_ver(2.2)");
    EXPECT(g_caps_known && !g_slider_supported[0] && g_slider_supported[1]);
    EXPECT(!g_preset_supported && !g_input_supported);

    caps_reset();
    caps_parse("(capabilities) mccs_ver(2.2)");
    EXPECT(!g_caps_known && g_preset_supported && g_input_supported);
    for (int i = 0; i < SLIDER_COUNT; i++)
        EXPECT(g_slider_supported[i]);

    caps_reset();
    caps_parse("vcp()");
    EXPECT(!g_caps_known && g_preset_supported && g_input_supported);
    for (int i = 0; i < SLIDER_COUNT; i++)
        EXPECT(g_slider_supported[i]);

    caps_reset();
    caps_parse("vcp(zz)");
    EXPECT(!g_caps_known && g_preset_supported && g_input_supported);
    for (int i = 0; i < SLIDER_COUNT; i++)
        EXPECT(g_slider_supported[i]);

    caps_reset();
    caps_parse(NULL);
    EXPECT(!g_caps_known && g_preset_supported && g_input_supported);
    for (int i = 0; i < SLIDER_COUNT; i++)
        EXPECT(g_slider_supported[i]);
    return ok;
}

typedef struct {
    const char *name;
    int (*fn)(void);
} PURE_TEST;

int main(void)
{
    static const PURE_TEST tests[] = {
        { "dev_detection",  test_dev_detection },
        { "identity_prod",  test_identity_prod },
        { "identity_dev",   test_identity_dev },
        { "fail_closed",    test_fail_closed },
        { "fake_backend",   test_fake_backend },
        { "dev_gates",      test_dev_gates },
        { "caps_parse",     test_caps_parse },
    };
    int failed = 0;
    const int n = (int)(sizeof(tests) / sizeof(tests[0]));
    for (int i = 0; i < n; i++) {
        int ok = tests[i].fn();
        printf("TEST_%s %s\n", ok ? "PASS" : "FAIL", tests[i].name);
        if (!ok)
            failed++;
    }
    dev_apply_identity(0);
    if (failed) {
        printf("TESTS_FAIL failed=%d total=%d\n", failed, n);
        return 1;
    }
    printf("TESTS_OK passed=%d\n", n);
    return 0;
}
