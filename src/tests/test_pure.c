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
    /* Shortcut toggles are in-memory in DEV and never touch the filesystem. */
    EXPECT(shortcut_is_enabled(SHORTCUT_DESKTOP) == 1 &&
           shortcut_is_enabled(SHORTCUT_STARTMENU) == 1);
    EXPECT(shortcut_set_enabled(SHORTCUT_DESKTOP, 0) == 1 &&
           shortcut_is_enabled(SHORTCUT_DESKTOP) == 0);
    EXPECT(shortcut_set_enabled(SHORTCUT_STARTMENU, 0) == 1 &&
           shortcut_is_enabled(SHORTCUT_STARTMENU) == 0);
    EXPECT(shortcut_set_enabled(SHORTCUT_DESKTOP, 1) == 1 &&
           shortcut_set_enabled(SHORTCUT_STARTMENU, 1) == 1);
    EXPECT(placement_clamp_rect((RECT){ -5000, -5000, -4600, -4700 }).left >= 0);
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

#include <shellapi.h>

static const char *kReleaseJson =
    "{\"tag_name\":\"v9.9.9\",\"html_url\":\"https://github.com/LightSuite/LightMonitor/releases/tag/v9.9.9\","
    "\"assets\":["
    "{\"name\":\"LightMonitor-v9.9.9-win64-setup.exe\",\"browser_download_url\":\"https://github.com/LightSuite/LightMonitor/releases/download/v9.9.9/LightMonitor-v9.9.9-win64-setup.exe\",\"size\":12345},"
    "{\"name\":\"LightMonitor-v9.9.9-win64-setup.exe.sha256\",\"browser_download_url\":\"https://github.com/LightSuite/LightMonitor/releases/download/v9.9.9/LightMonitor-v9.9.9-win64-setup.exe.sha256\",\"size\":88},"
    "{\"name\":\"LightMonitor-v9.9.9-win64.zip\",\"browser_download_url\":\"https://github.com/LightSuite/LightMonitor/releases/download/v9.9.9/LightMonitor-v9.9.9-win64.zip\",\"size\":2345},"
    "{\"name\":\"LightMonitor-v9.9.9-win64.zip.sha256\",\"browser_download_url\":\"https://github.com/LightSuite/LightMonitor/releases/download/v9.9.9/LightMonitor-v9.9.9-win64.zip.sha256\",\"size\":84}"
    "]}";

static const char *kPortableOnlyJson =
    "{\"tag_name\":\"v2.0.0\",\"assets\":["
    "{\"name\":\"LightMonitor-v2.0.0-win64.zip\",\"browser_download_url\":\"https://example/LightMonitor-v2.0.0-win64.zip\",\"size\":100},"
    "{\"name\":\"LightMonitor-v2.0.0-win64.zip.sha256\",\"browser_download_url\":\"https://example/LightMonitor-v2.0.0-win64.zip.sha256\",\"size\":64}"
    "]}";

static int test_updater_parse(void)
{
    int ok = 1;
    UPDATER_RELEASE rel;
    char err[UPDATER_ERROR_MAX] = "";
    char hex[65];

    EXPECT(updater_compare_versions("1.4.0", "1.3.2") > 0);
    EXPECT(updater_compare_versions("v1.4.0", "1.4.0") == 0);
    EXPECT(updater_compare_versions("1.9.9", "1.10.0") < 0);
    EXPECT(updater_compare_versions("2.0", "2.0.0") == 0);
    EXPECT(updater_compare_versions("1.4.0", "1.4.1") < 0);

    EXPECT(updater_parse_release_json(kReleaseJson, "1.4.0", &rel, err, sizeof(err)));
    EXPECT(rel.update_available == 1);
    EXPECT(strcmp(rel.latest_version, "9.9.9") == 0);
    EXPECT(strcmp(rel.tag_name, "v9.9.9") == 0);
    EXPECT(rel.has_setup == 1 && rel.has_portable == 1);
    EXPECT(strcmp(rel.setup_name, "LightMonitor-v9.9.9-win64-setup.exe") == 0);
    EXPECT(strcmp(rel.setup_sha_name, "LightMonitor-v9.9.9-win64-setup.exe.sha256") == 0);
    EXPECT(strstr(rel.setup_url, "/releases/download/v9.9.9/") != NULL);
    EXPECT(strstr(rel.setup_sha_url, ".sha256") != NULL);
    EXPECT(rel.setup_size == 12345);
    EXPECT(strcmp(rel.portable_name, "LightMonitor-v9.9.9-win64.zip") == 0);
    EXPECT(strcmp(rel.portable_sha_name, "LightMonitor-v9.9.9-win64.zip.sha256") == 0);

    EXPECT(updater_parse_release_json(kReleaseJson, "9.9.9", &rel, err, sizeof(err)));
    EXPECT(rel.update_available == 0);
    EXPECT(updater_parse_release_json(kPortableOnlyJson, "1.4.0", &rel, err, sizeof(err)));
    EXPECT(rel.update_available == 1 && rel.has_setup == 0 && rel.has_portable == 1);
    EXPECT(strcmp(rel.portable_name, "LightMonitor-v2.0.0-win64.zip") == 0);

    EXPECT(!updater_parse_release_json("{bad", "1.4.0", &rel, err, sizeof(err)));
    EXPECT(err[0] != '\0');
    EXPECT(!updater_parse_release_json("{\"assets\":[]}", "1.4.0", &rel, err, sizeof(err)));
    EXPECT(!updater_parse_release_json("not json", "1.4.0", &rel, err, sizeof(err)));

    EXPECT(updater_parse_sha256_text(
        "0123456789abcdef0123456789ABCDEF0123456789abcdef0123456789abcdef  file.exe",
        hex));
    EXPECT(strcmp(hex, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef") == 0);
    EXPECT(!updater_parse_sha256_text("1234  file.exe", hex));
    EXPECT(!updater_parse_sha256_text("zz23456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", hex));
    return ok;
}

typedef struct {
    const char *json;
    const char *content;
    const char *sidecar_override;
    int download_calls;
    int setup_calls;
    int portable_calls;
    int fail_download;
    char last_dest[MAX_PATH * 2];
} FAKE_UPD;

static int fake_http_get_text(void *ctx, const char *url, char **out, size_t *out_len,
                              char *err, size_t errsz)
{
    FAKE_UPD *f = (FAKE_UPD *)ctx;
    const char *json = f ? f->json : NULL;
    char *copy;
    size_t n;
    (void)url;
    if (!json) {
        if (err && errsz) lstrcpynA(err, "fake http disabled", (int)errsz);
        return 0;
    }
    n = strlen(json);
    copy = (char *)malloc(n + 1);
    if (!copy)
        return 0;
    memcpy(copy, json, n + 1);
    *out = copy;
    if (out_len)
        *out_len = n;
    return 1;
}

static char g_fake_asset_sha[65];

static int fake_http_download(void *ctx, const char *url, const char *dest,
                              void (*progress)(void *pc, int percent), void *pc,
                              volatile LONG *cancel, char *err, size_t errsz)
{
    FAKE_UPD *f = (FAKE_UPD *)ctx;
    HANDLE h;
    DWORD wrote = 0;
    const char *data;
    size_t len;
    (void)cancel;
    f->download_calls++;
    lstrcpynA(f->last_dest, dest, sizeof(f->last_dest));
    if (f->fail_download) {
        if (err && errsz) lstrcpynA(err, "fake download failure", (int)errsz);
        return 0;
    }
    if (progress) {
        progress(pc, 0);
        progress(pc, 50);
        progress(pc, 100);
    }
    if (strstr(url, ".sha256") != NULL) {
        data = f->sidecar_override ? f->sidecar_override : g_fake_asset_sha;
        len = strlen(data);
    } else {
        data = f->content ? f->content : "fake-package";
        len = strlen(data);
    }
    h = CreateFileA(dest, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        if (err && errsz) lstrcpynA(err, "fake download cannot create file", (int)errsz);
        return 0;
    }
    WriteFile(h, data, (DWORD)len, &wrote, NULL);
    CloseHandle(h);
    return 1;
}

static int fake_sha256(void *ctx, const char *path, char out_hex[65], char *err, size_t errsz)
{
    (void)ctx;
    return updater_real_backend()->sha256_file(NULL, path, out_hex, err, errsz);
}

static int fake_run_setup(void *ctx, const char *setup_path, char *err, size_t errsz)
{
    FAKE_UPD *f = (FAKE_UPD *)ctx;
    (void)setup_path; (void)err; (void)errsz;
    f->setup_calls++;
    return 1;
}

static int fake_install_portable(void *ctx, const char *zip_path, char *err, size_t errsz)
{
    FAKE_UPD *f = (FAKE_UPD *)ctx;
    (void)zip_path; (void)err; (void)errsz;
    f->portable_calls++;
    return 1;
}

static void fake_backend_fill(UPDATER_BACKEND *b, FAKE_UPD *f)
{
    memset(b, 0, sizeof(*b));
    b->ctx = f;
    b->http_get_text = fake_http_get_text;
    b->http_download = fake_http_download;
    b->sha256_file = fake_sha256;
    b->run_setup = fake_run_setup;
    b->install_portable = fake_install_portable;
}

static int test_updater_verify(void)
{
    int ok = 1;
    UPDATER_BACKEND b;
    FAKE_UPD f;
    char dir[MAX_PATH], path[MAX_PATH * 2], sha_path[MAX_PATH * 2], err[UPDATER_ERROR_MAX] = "";
    char hex[65];
    DWORD n;

    memset(&f, 0, sizeof(f));
    fake_backend_fill(&b, &f);
    n = GetTempPathA(sizeof(dir), dir);
    EXPECT(n > 0 && n < sizeof(dir));
    lstrcatA(dir, "LightMonitor-tests-update-");
    {
        char suffix[32];
        wsprintfA(suffix, "%lu", (unsigned long)GetCurrentProcessId());
        lstrcatA(dir, suffix);
    }
    CreateDirectoryA(dir, NULL);

    if (!updater_real_backend()->sha256_file(NULL, "C:\\no-such-file", hex, err, sizeof(err)))
        EXPECT(err[0] != '\0');
    f.content = "brand-new-lightmonitor-payload";
    wsprintfA(path, "%s\\asset.exe", dir);
    {
        HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        EXPECT(h != INVALID_HANDLE_VALUE);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD wrote = 0;
            WriteFile(h, f.content, (DWORD)strlen(f.content), &wrote, NULL);
            CloseHandle(h);
        }
    }
    EXPECT(updater_real_backend()->sha256_file(NULL, path, g_fake_asset_sha, err, sizeof(err)));
    EXPECT(strlen(g_fake_asset_sha) == 64);
    DeleteFileA(path);

    wsprintfA(sha_path, "%s.sha256", path);
    EXPECT(updater_download_and_verify(&b, "https://example/asset.exe", "https://example/asset.exe.sha256",
                                       path, NULL, NULL, NULL, err, sizeof(err)));
    EXPECT(GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES);
    EXPECT(GetFileAttributesA(sha_path) == INVALID_FILE_ATTRIBUTES);
    EXPECT(strcmp(g_fake_asset_sha, "") != 0);

    f.sidecar_override =
        "0000000000000000000000000000000000000000000000000000000000000000  asset.exe";
    EXPECT(!updater_download_and_verify(&b, "https://example/asset.exe", "https://example/asset.exe.sha256",
                                        path, NULL, NULL, NULL, err, sizeof(err)));
    EXPECT(GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES);
    EXPECT(strstr(err, "SHA-256") != NULL);
    f.sidecar_override = "not-a-hash";
    EXPECT(!updater_download_and_verify(&b, "https://example/asset.exe", "https://example/asset.exe.sha256",
                                        path, NULL, NULL, NULL, err, sizeof(err)));
    EXPECT(GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES);
    EXPECT(!updater_download_and_verify(&b, "https://example/asset.exe", "",
                                        path, NULL, NULL, NULL, err, sizeof(err)));
    EXPECT(f.download_calls >= 5);
    DeleteFileA(path);
    DeleteFileA(sha_path);
    RemoveDirectoryA(dir);

    /* DEV wall: real network/run backends refuse before touching the network. */
    EXPECT(dev_apply_identity(1) == 1);
    {
        char *text = NULL;
        size_t len = 0;
        int down = updater_real_backend()->http_download(NULL, "https://example/x", path, NULL, NULL, NULL,
                                                         err, sizeof(err));
        int text_ok = updater_real_backend()->http_get_text(NULL, "https://example/x", &text, &len,
                                                            err, sizeof(err));
        int setup_ok = updater_real_backend()->run_setup(NULL, "C:\\no-such-setup.exe", err, sizeof(err));
        EXPECT(!down && !text_ok && !setup_ok);
        EXPECT(text == NULL);
        EXPECT(strstr(err, "DEV") != NULL || strstr(err, "disabled") != NULL);
    }
    dev_apply_identity(0);
    return ok;
}

static int test_settings_readiness(void)
{
    int ok = 1;
    EXPECT(dev_apply_identity(1) == 1);
    dev_fake_reset();
    EXPECT(load_api() == 1);
    EXPECT(enumerate_monitors() == FAKE_MON_COUNT);
    EXPECT(open_monitor(0) == 1);
    init_software_color();
    settings_refresh_device_check();
    EXPECT(g_settings.device_bad == 0);
    EXPECT(strstr(g_settings.device_summary, "Ready") != NULL);
    EXPECT(strstr(g_settings.device_value[0], "2 detected") != NULL);
    EXPECT(strstr(g_settings.device_value[1], "Responding") != NULL);
    EXPECT(g_settings.device_severity[0] == 2 && g_settings.device_severity[1] == 2);
    EXPECT(g_settings.device_severity[2] == 2 && g_settings.device_severity[3] == 2);
    EXPECT(strstr(g_settings.device_value[3], "no administrator") != NULL);
    g_fake_ddc_fail = 1;
    settings_refresh_device_check();
    EXPECT(g_settings.device_bad == 1 && g_settings.device_severity[1] == 0);
    EXPECT(strstr(g_settings.device_hint, "DDC/CI") != NULL);
    g_fake_ddc_fail = 0;
    g_mag_ok = 0;
    settings_refresh_device_check();
    EXPECT(g_settings.device_severity[2] == 1);
    g_mag_ok = 1;
    settings_refresh_device_check();
    EXPECT(g_settings.device_bad == 0);

    update_test_set_backend(NULL);
    memset(&g_settings, 0, sizeof(g_settings));
    settings_set_version();
    /* Real backend is blocked in DEV: check ends in a clear error, no network. */
    settings_start_check(NULL);
    EXPECT(g_settings.state == SET_UPD_ERROR);
    EXPECT(strstr(g_settings.detail, "DEV") != NULL || strstr(g_settings.detail, "disabled") != NULL);
    dev_apply_identity(0);
    return ok;
}

static int test_settings_update_flow(void)
{
    int ok = 1;
    FAKE_UPD f;
    UPDATER_BACKEND b;
    char hex[65];
    char temp[MAX_PATH], path[MAX_PATH * 2], updir[MAX_PATH * 2];
    DWORD n;
    HANDLE h;
    DWORD wrote = 0;

    EXPECT(dev_apply_identity(1) == 1);
    dev_fake_reset();
    EXPECT(load_api() == 1);
    EXPECT(enumerate_monitors() == FAKE_MON_COUNT);
    EXPECT(open_monitor(0) == 1);
    init_software_color();
    memset(&g_settings, 0, sizeof(g_settings));
    settings_set_version();
    settings_refresh_device_check();

    /* Sidecar hash is the real SHA-256 of the fake asset content. */
    memset(&f, 0, sizeof(f));
    fake_backend_fill(&b, &f);
    f.json = kReleaseJson;
    f.content = "fake-setup-binary";
    n = GetTempPathA(sizeof(temp), temp);
    EXPECT(n > 0 && n < sizeof(temp));
    wsprintfA(path, "%sLightMonitor-tests-sha-%lu.bin", temp,
              (unsigned long)GetCurrentProcessId());
    h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    EXPECT(h != INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE) {
        WriteFile(h, f.content, (DWORD)strlen(f.content), &wrote, NULL);
        CloseHandle(h);
    }
    EXPECT(updater_real_backend()->sha256_file(NULL, path, hex, NULL, 0));
    DeleteFileA(path);
    lstrcpynA(g_fake_asset_sha, hex, sizeof(g_fake_asset_sha));
    update_test_set_backend(&b);

    /* 1. Check -> update available with setup installer. */
    settings_start_check(NULL);
    EXPECT(g_settings.state == SET_UPD_AVAILABLE);
    EXPECT(g_settings.update_available == 1);
    EXPECT(strstr(g_settings.status, "Update available: v9.9.9") != NULL);
    EXPECT(strstr(g_settings.detail, "SHA-256") != NULL);
    EXPECT(settings_action_enabled(&g_settings, SET_ACT_UPDATE) == 1);

    /* 2. Download -> verify SHA-256 -> run setup. */
    settings_start_install(NULL);
    EXPECT(g_settings.state == SET_UPD_DONE);
    EXPECT(strcmp(g_settings.status, "Update installed.") == 0);
    EXPECT(f.setup_calls == 1 && f.portable_calls == 0);
    EXPECT(f.download_calls == 2);

    /* 3. Hash mismatch blocks execution and removes the download. */
    memset(&g_settings, 0, sizeof(g_settings));
    settings_set_version();
    settings_refresh_device_check();
    f.setup_calls = f.portable_calls = f.download_calls = 0;
    f.sidecar_override =
        "0000000000000000000000000000000000000000000000000000000000000000  setup.exe";
    settings_start_check(NULL);
    EXPECT(g_settings.state == SET_UPD_AVAILABLE);
    settings_start_install(NULL);
    EXPECT(g_settings.state == SET_UPD_ERROR);
    EXPECT(strstr(g_settings.detail, "SHA-256") != NULL);
    EXPECT(f.setup_calls == 0 && f.portable_calls == 0);
    f.sidecar_override = NULL;

    /* 4. Portable-only release falls back to the portable installer. */
    memset(&g_settings, 0, sizeof(g_settings));
    settings_set_version();
    settings_refresh_device_check();
    f.setup_calls = f.portable_calls = f.download_calls = 0;
    f.json = kPortableOnlyJson;
    settings_start_check(NULL);
    EXPECT(g_settings.state == SET_UPD_AVAILABLE && g_settings.release.has_setup == 0);
    settings_start_install(NULL);
    EXPECT(g_settings.state == SET_UPD_DONE);
    EXPECT(f.portable_calls == 1 && f.setup_calls == 0);

    /* 5. Cancel button while downloading requests cancellation. */
    memset(&g_settings, 0, sizeof(g_settings));
    settings_set_version();
    g_settings.state = SET_UPD_DOWNLOADING;
    g_settings.busy = 1;
    g_settings.update_available = 1;
    g_settings.release.has_setup = 1;
    settings_copy(g_settings.release.setup_url, sizeof(g_settings.release.setup_url), "u");
    settings_copy(g_settings.release.setup_sha_url, sizeof(g_settings.release.setup_sha_url), "s");
    InterlockedExchange(&g_update_cancel, 0);
    settings_do_action(NULL, &g_settings, SET_ACT_UPDATE);
    EXPECT(g_settings.cancel_requested == 1);
    EXPECT(InterlockedCompareExchange(&g_update_cancel, 0, 0) == 1);
    EXPECT(strcmp(g_settings.status, "Canceling download...") == 0);
    g_settings.busy = 0;
    InterlockedExchange(&g_update_cancel, 0);

    /* Cleanup temp update folder. */
    if (settings_update_dir(updir, sizeof(updir))) {
        settings_clean_updates_dir(updir);
        RemoveDirectoryA(updir);
    }
    update_test_set_backend(NULL);
    dev_apply_identity(0);
    return ok;
}

static int test_ui_scale(void)
{
    int ok = 1;
    EXPECT(resolve_ui_dpi(96, 1920, 1040, UI_MAIN_W, UI_MAIN_H) == 96);
    EXPECT(resolve_ui_dpi(96, 2560, 1400, UI_MAIN_W, UI_MAIN_H) == 129);
    EXPECT(resolve_ui_dpi(96, 3840, 2120, UI_MAIN_W, UI_MAIN_H) == 196);
    EXPECT(resolve_ui_dpi(144, 3840, 2120, UI_MAIN_W, UI_MAIN_H) == 196);
    EXPECT(resolve_ui_dpi(240, 2560, 1400, UI_MAIN_W, UI_MAIN_H) == 142);
    EXPECT(resolve_ui_dpi(96, 1366, 728, UI_MAIN_W, UI_MAIN_H) == 75);
    EXPECT(resolve_ui_dpi(0, 1920, 1040, UI_MAIN_W, UI_MAIN_H) == 96);
    EXPECT(resolve_ui_dpi(120, 0, 0, UI_MAIN_W, UI_MAIN_H) == 120);
    {
        /* Settings outer rect = logical client 560x804 scaled by effective DPI
         * plus frame metrics computed at that same effective DPI. */
        const DWORD style = LM_SETTINGS_WINDOW_STYLE;
        static const int dpis[] = { 96, 120, 144, 192 };
        static const int cws[] = { 560, 700, 840, 1120 };
        static const int chs[] = { 818, 1023, 1227, 1636 };
        EXPECT((LM_MAIN_WINDOW_STYLE & WS_THICKFRAME) == 0);
        EXPECT((LM_SETTINGS_WINDOW_STYLE & WS_THICKFRAME) == 0);
        EXPECT((LM_MAIN_WINDOW_STYLE & WS_CAPTION) == WS_CAPTION);
        for (int i = 0; i < 4; ++i) {
            RECT outer = window_rect_for_client_logical(UI_SETTINGS_W, UI_SETTINGS_H,
                                                         dpis[i], style);
            RECT main_outer = window_rect_for_client_logical(UI_SETTINGS_W, UI_SETTINGS_H,
                                                             dpis[i], LM_MAIN_WINDOW_STYLE);
            RECT expected = { 0, 0, cws[i], chs[i] };
            adjust_window_rect_for_dpi(&expected, style, dpis[i]);
            EXPECT(EqualRect(&outer, &expected));
            EXPECT(EqualRect(&outer, &main_outer)); /* same native caption/frame metrics */
            EXPECT(outer.right - outer.left >= cws[i]);
            EXPECT(outer.bottom - outer.top >= chs[i]);
            EXPECT(MulDiv(UI_SETTINGS_W, dpis[i], 96) == cws[i]);
            EXPECT(MulDiv(UI_SETTINGS_H, dpis[i], 96) == chs[i]);
        }
        /* Tray popup placement uses monitor bounds and an 8 px safe guard:
         * cursor on the bottom-right taskbar opens left/up with its bottom at
         * the cursor y (in front of the taskbar), clamped to monitor bounds. */
        {
            const RECT bounds = { 0, 0, 1920, 1080 };
            int mx = 0, my = 0;
            POINT taskbar = { 1900, 1060 };
            tray_menu_place(&bounds, 220, 180, taskbar, 8, &mx, &my);
            EXPECT(mx == 1900 - 220);
            EXPECT(my == 1060 - 180);
            POINT top_left = { 2, 2 };
            tray_menu_place(&bounds, 220, 180, top_left, 8, &mx, &my);
            EXPECT(mx == 8);
            EXPECT(my == 8);
            POINT mid = { 900, 500 };
            tray_menu_place(&bounds, 220, 180, mid, 8, &mx, &my);
            EXPECT(mx == 900);
            EXPECT(my == 500);
            POINT bottom_edge = { 100, 1078 };
            tray_menu_place(&bounds, 220, 300, bottom_edge, 8, &mx, &my);
            EXPECT(mx == 100);
            EXPECT(my == 1080 - 8 - 300);
        }
    }
    return ok;
}

static int fake_has_fluent(const char *face)
{
    return strcmp(face, "Segoe Fluent Icons") == 0;
}

static int fake_has_mdl2(const char *face)
{
    return strcmp(face, "Segoe MDL2 Assets") == 0;
}

static int fake_has_none(const char *face)
{
    (void)face;
    return 0;
}

static int test_ui_icons(void)
{
    int ok = 1;
    EXPECT(strcmp(resolve_icon_face(fake_has_fluent), "Segoe Fluent Icons") == 0);
    EXPECT(strcmp(resolve_icon_face(fake_has_mdl2), "Segoe MDL2 Assets") == 0);
    EXPECT(strcmp(resolve_icon_face(fake_has_none), "Segoe UI") == 0);
    EXPECT(strcmp(resolve_icon_face(NULL), "Segoe UI") == 0);
    load_theme_mode(0);
    EXPECT(T.thumb_edge == RGB(204, 204, 204));
    EXPECT(T.accent_hover != 0);
    EXPECT(T.menu_bg != 0 && T.menu_text != 0 && T.menu_hover != 0);
    EXPECT(T.menu_check == T.accent);
    load_theme_mode(1);
    EXPECT(T.thumb_edge == T.border);
    EXPECT(T.accent_hover != 0);
    EXPECT(T.menu_bg != 0 && T.menu_text != 0 && T.menu_hover != 0);
    EXPECT(T.menu_check == T.accent);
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
        { "updater_parse",  test_updater_parse },
        { "updater_verify", test_updater_verify },
        { "settings_readiness", test_settings_readiness },
        { "settings_update", test_settings_update_flow },
        { "ui_scale",       test_ui_scale },
        { "ui_icons",       test_ui_icons },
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
