/*
 * updater.c - GitHub release check, SHA-256 verification and install helpers
 * for LightMonitor.
 *
 * Network access is limited to api.github.com and github.com release assets
 * through WinHTTP. Real backend calls are structurally disabled in DEV mode.
 * Tests/harness inject a fake UPDATER_BACKEND (no sockets, no processes).
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "app_version.h"
#include "updater.h"

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif
#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif
#ifndef WINHTTP_QUERY_FLAG_NUMBER64
#define WINHTTP_QUERY_FLAG_NUMBER64 0x10000000
#endif
#ifndef BCRYPT_SUCCESS
#define BCRYPT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

static volatile LONG g_updater_dev;
static HWND g_updater_owner;

void updater_set_dev_mode(int dev) { InterlockedExchange(&g_updater_dev, dev ? 1 : 0); }
int updater_dev_mode(void) { return InterlockedCompareExchange(&g_updater_dev, 0, 0) != 0; }
void updater_set_owner_hwnd(HWND hwnd) { g_updater_owner = hwnd; }

static void set_err(char *err, size_t errsz, const char *msg)
{
    if (err && errsz) {
        if (!msg)
            msg = "";
        strncpy(err, msg, errsz - 1);
        err[errsz - 1] = '\0';
    }
}

static void copy_str(char *dst, size_t dstsz, const char *src)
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

/* ------------------------------------------------------------ versions --- */

static int next_version_number(const char **pp)
{
    const char *p = *pp;
    int value = 0;
    while (*p >= '0' && *p <= '9') {
        if (value < 1000000)
            value = value * 10 + (*p - '0');
        ++p;
    }
    *pp = p;
    return value;
}

static void skip_version_separators(const char **pp)
{
    while (**pp && **pp != '.' && !(**pp >= '0' && **pp <= '9'))
        ++*pp;
}

int updater_compare_versions(const char *a, const char *b)
{
    const char *pa = a ? a : "";
    const char *pb = b ? b : "";
    if (*pa == 'v' || *pa == 'V')
        ++pa;
    if (*pb == 'v' || *pb == 'V')
        ++pb;
    for (int i = 0; i < 8; ++i) {
        int va = 0, vb = 0;
        skip_version_separators(&pa);
        skip_version_separators(&pb);
        va = next_version_number(&pa);
        vb = next_version_number(&pb);
        if (va != vb)
            return va < vb ? -1 : 1;
        if (*pa == '.')
            ++pa;
        if (*pb == '.')
            ++pb;
        if (!*pa && !*pb)
            break;
        if (*pa && !(*pa >= '0' && *pa <= '9') && *pa != '.')
            break;
        if (*pb && !(*pb >= '0' && *pb <= '9') && *pb != '.')
            break;
    }
    return 0;
}

/* --------------------------------------------------------- JSON parser --- */

typedef struct {
    const char *p;
    const char *end;
    int depth;
} JSON;

typedef struct {
    char name[UPDATER_NAME_MAX];
    char url[UPDATER_URL_MAX];
    long long size;
} JSON_ASSET;

static void json_ws(JSON *j)
{
    while (j->p < j->end &&
           (*j->p == ' ' || *j->p == '\t' || *j->p == '\r' || *j->p == '\n'))
        ++j->p;
}

static int json_hex4(JSON *j, unsigned *out)
{
    unsigned v = 0;
    if (j->end - j->p < 4)
        return 0;
    for (int i = 0; i < 4; ++i) {
        char c = j->p[i];
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v |= (unsigned)(c - 'A' + 10);
        else
            return 0;
    }
    j->p += 4;
    *out = v;
    return 1;
}

/* Parses a JSON string into out (truncated safely when too long). When out is
 * NULL the string is validated and skipped. */
static int json_string(JSON *j, char *out, size_t outsz)
{
    size_t n = 0;
    if (j->p >= j->end || *j->p != '"')
        return 0;
    ++j->p;
    if (out && outsz)
        out[0] = '\0';
    while (j->p < j->end) {
        unsigned char c = (unsigned char)*j->p++;
        if (c == '"') {
            if (out && outsz)
                out[n < outsz ? n : outsz - 1] = '\0';
            return 1;
        }
        if (c == '\\') {
            if (j->p >= j->end)
                return 0;
            char e = *j->p++;
            if (e == '"' || e == '\\' || e == '/')
                c = (unsigned char)e;
            else if (e == 'b') c = '\b';
            else if (e == 'f') c = '\f';
            else if (e == 'n') c = '\n';
            else if (e == 'r') c = '\r';
            else if (e == 't') c = '\t';
            else if (e == 'u') {
                unsigned cp = 0;
                if (!json_hex4(j, &cp))
                    return 0;
                c = cp <= 0x7F ? (unsigned char)cp : (unsigned char)'?';
            } else {
                return 0;
            }
        }
        if (out && outsz && n + 1 < outsz)
            out[n] = (char)c;
        ++n;
    }
    return 0;
}

static int json_number(JSON *j, long long *out)
{
    int neg = 0;
    long long v = 0;
    if (j->p < j->end && *j->p == '-') {
        neg = 1;
        ++j->p;
    }
    if (j->p >= j->end || *j->p < '0' || *j->p > '9')
        return 0;
    while (j->p < j->end && *j->p >= '0' && *j->p <= '9') {
        if (v < 1000000000000000LL)
            v = v * 10 + (*j->p - '0');
        ++j->p;
    }
    if (j->p < j->end && *j->p == '.') {
        ++j->p;
        while (j->p < j->end && *j->p >= '0' && *j->p <= '9')
            ++j->p;
    }
    if (j->p < j->end && (*j->p == 'e' || *j->p == 'E')) {
        ++j->p;
        if (j->p < j->end && (*j->p == '+' || *j->p == '-'))
            ++j->p;
        while (j->p < j->end && *j->p >= '0' && *j->p <= '9')
            ++j->p;
    }
    if (out)
        *out = neg ? -v : v;
    return 1;
}

static int json_skip_value(JSON *j);

static int json_skip_object(JSON *j)
{
    if (j->depth >= 32)
        return 0;
    ++j->depth;
    ++j->p;
    json_ws(j);
    if (j->p < j->end && *j->p == '}') {
        ++j->p;
        --j->depth;
        return 1;
    }
    for (;;) {
        json_ws(j);
        if (!json_string(j, NULL, 0))
            return 0;
        json_ws(j);
        if (j->p >= j->end || *j->p != ':')
            return 0;
        ++j->p;
        json_ws(j);
        if (!json_skip_value(j))
            return 0;
        json_ws(j);
        if (j->p < j->end && *j->p == ',') {
            ++j->p;
            continue;
        }
        if (j->p < j->end && *j->p == '}') {
            ++j->p;
            --j->depth;
            return 1;
        }
        return 0;
    }
}

static int json_skip_array(JSON *j)
{
    if (j->depth >= 32)
        return 0;
    ++j->depth;
    ++j->p;
    json_ws(j);
    if (j->p < j->end && *j->p == ']') {
        ++j->p;
        --j->depth;
        return 1;
    }
    for (;;) {
        json_ws(j);
        if (!json_skip_value(j))
            return 0;
        json_ws(j);
        if (j->p < j->end && *j->p == ',') {
            ++j->p;
            continue;
        }
        if (j->p < j->end && *j->p == ']') {
            ++j->p;
            --j->depth;
            return 1;
        }
        return 0;
    }
}

static int json_skip_value(JSON *j)
{
    json_ws(j);
    if (j->p >= j->end)
        return 0;
    char c = *j->p;
    if (c == '"')
        return json_string(j, NULL, 0);
    if (c == '{')
        return json_skip_object(j);
    if (c == '[')
        return json_skip_array(j);
    if (c == 't' && j->end - j->p >= 4 && strncmp(j->p, "true", 4) == 0) {
        j->p += 4;
        return 1;
    }
    if (c == 'f' && j->end - j->p >= 5 && strncmp(j->p, "false", 5) == 0) {
        j->p += 5;
        return 1;
    }
    if (c == 'n' && j->end - j->p >= 4 && strncmp(j->p, "null", 4) == 0) {
        j->p += 4;
        return 1;
    }
    return json_number(j, NULL);
}

static int parse_asset(JSON *j, JSON_ASSET *a)
{
    memset(a, 0, sizeof(*a));
    if (j->depth >= 32)
        return 0;
    if (j->p >= j->end || *j->p != '{')
        return 0;
    ++j->depth;
    ++j->p;
    json_ws(j);
    if (j->p < j->end && *j->p == '}') {
        ++j->p;
        --j->depth;
        return 1;
    }
    for (;;) {
        char key[64];
        json_ws(j);
        if (!json_string(j, key, sizeof(key)))
            return 0;
        json_ws(j);
        if (j->p >= j->end || *j->p != ':')
            return 0;
        ++j->p;
        json_ws(j);
        if (strcmp(key, "name") == 0) {
            if (!json_string(j, a->name, sizeof(a->name)))
                return 0;
        } else if (strcmp(key, "browser_download_url") == 0) {
            if (!json_string(j, a->url, sizeof(a->url)))
                return 0;
        } else if (strcmp(key, "size") == 0) {
            if (!json_number(j, &a->size))
                return 0;
        } else if (!json_skip_value(j)) {
            return 0;
        }
        json_ws(j);
        if (j->p < j->end && *j->p == ',') {
            ++j->p;
            continue;
        }
        if (j->p < j->end && *j->p == '}') {
            ++j->p;
            --j->depth;
            return 1;
        }
        return 0;
    }
}

static int parse_assets(JSON *j, JSON_ASSET **out_assets, int *out_count)
{
    JSON_ASSET *assets = NULL;
    int count = 0, cap = 0;
    if (j->depth >= 32)
        return 0;
    if (j->p >= j->end || *j->p != '[')
        return 0;
    ++j->depth;
    ++j->p;
    json_ws(j);
    if (j->p < j->end && *j->p == ']') {
        ++j->p;
        --j->depth;
        *out_assets = NULL;
        *out_count = 0;
        return 1;
    }
    for (;;) {
        JSON_ASSET tmp;
        json_ws(j);
        if (!parse_asset(j, &tmp)) {
            free(assets);
            return 0;
        }
        if (count == cap) {
            int ncap = cap ? cap * 2 : 8;
            JSON_ASSET *grown = (JSON_ASSET *)realloc(assets, (size_t)ncap * sizeof(JSON_ASSET));
            if (!grown) {
                free(assets);
                return 0;
            }
            assets = grown;
            cap = ncap;
        }
        if (count < 128)
            assets[count++] = tmp;
        json_ws(j);
        if (j->p < j->end && *j->p == ',') {
            ++j->p;
            continue;
        }
        if (j->p < j->end && *j->p == ']') {
            ++j->p;
            --j->depth;
            *out_assets = assets;
            *out_count = count;
            return 1;
        }
        free(assets);
        return 0;
    }
}

static int ends_with_ci(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);
    if (a < b)
        return 0;
    return _stricmp(s + a - b, suffix) == 0;
}

static int contains_ci(const char *s, const char *needle)
{
    size_t n = strlen(needle);
    if (n == 0)
        return 1;
    for (; *s; ++s)
        if (_strnicmp(s, needle, n) == 0)
            return 1;
    return 0;
}

static int is_checksum_asset(const char *name)
{
    return ends_with_ci(name, ".sha256");
}

static int is_setup_asset(const char *name)
{
    return !is_checksum_asset(name) && ends_with_ci(name, ".exe");
}

static int is_portable_asset(const char *name)
{
    return !is_checksum_asset(name) && ends_with_ci(name, ".zip");
}

static const JSON_ASSET *find_sidecar(const JSON_ASSET *assets, int count, const char *asset_name)
{
    char want[UPDATER_NAME_MAX + 16];
    if (!asset_name || !asset_name[0])
        return NULL;
    snprintf(want, sizeof(want), "%s.sha256", asset_name);
    for (int i = 0; i < count; ++i)
        if (_stricmp(assets[i].name, want) == 0 && assets[i].url[0])
            return &assets[i];
    return NULL;
}

int updater_parse_release_json(const char *json, const char *current_version,
                               UPDATER_RELEASE *out, char *err, size_t errsz)
{
    JSON j;
    JSON_ASSET *assets = NULL;
    int asset_count = 0;
    char tag[UPDATER_VERSION_MAX] = "";
    char html[UPDATER_URL_MAX] = "";
    int has_assets = 0;
    if (err && errsz)
        err[0] = '\0';
    if (!out)
        return 0;
    memset(out, 0, sizeof(*out));
    copy_str(out->current_version, sizeof(out->current_version), current_version);
    if (!json || !*json) {
        set_err(err, errsz, "Empty release response.");
        return 0;
    }
    j.p = json;
    j.end = json + strlen(json);
    j.depth = 0;
    json_ws(&j);
    if (j.p >= j.end || *j.p != '{') {
        set_err(err, errsz, "Release response is not JSON.");
        return 0;
    }
    ++j.depth;
    ++j.p;
    json_ws(&j);
    if (j.p < j.end && *j.p == '}') {
        ++j.p;
    } else {
        for (;;) {
            char key[64];
            json_ws(&j);
            if (!json_string(&j, key, sizeof(key)))
                goto bad_json;
            json_ws(&j);
            if (j.p >= j.end || *j.p != ':')
                goto bad_json;
            ++j.p;
            json_ws(&j);
            if (strcmp(key, "tag_name") == 0) {
                if (!json_string(&j, tag, sizeof(tag)))
                    goto bad_json;
            } else if (strcmp(key, "html_url") == 0) {
                if (!json_string(&j, html, sizeof(html)))
                    goto bad_json;
            } else if (strcmp(key, "assets") == 0) {
                if (!parse_assets(&j, &assets, &asset_count))
                    goto bad_json;
                has_assets = 1;
            } else if (!json_skip_value(&j)) {
                goto bad_json;
            }
            json_ws(&j);
            if (j.p < j.end && *j.p == ',') {
                ++j.p;
                continue;
            }
            if (j.p < j.end && *j.p == '}') {
                ++j.p;
                break;
            }
            goto bad_json;
        }
    }
    json_ws(&j);
    if (j.p != j.end)
        goto bad_json;
    if (!tag[0]) {
        free(assets);
        set_err(err, errsz, "Release has no tag_name.");
        return 0;
    }
    copy_str(out->tag_name, sizeof(out->tag_name), tag);
    copy_str(out->html_url, sizeof(out->html_url), html);
    copy_str(out->latest_version, sizeof(out->latest_version),
             (tag[0] == 'v' || tag[0] == 'V') ? tag + 1 : tag);
    out->update_available = updater_compare_versions(out->latest_version, current_version) > 0;

    {
        const JSON_ASSET *setup = NULL;
        const JSON_ASSET *exe_fallback = NULL;
        const JSON_ASSET *portable = NULL;
        for (int i = 0; i < asset_count; ++i) {
            const JSON_ASSET *a = &assets[i];
            if (!a->name[0] || !a->url[0])
                continue;
            if (is_setup_asset(a->name)) {
                if (!setup && contains_ci(a->name, "setup"))
                    setup = a;
                if (!exe_fallback)
                    exe_fallback = a;
            } else if (is_portable_asset(a->name)) {
                if (!portable && (contains_ci(a->name, "win64") ||
                                  contains_ci(a->name, "portable")))
                    portable = a;
                if (!portable)
                    portable = a;
            }
        }
        if (!setup)
            setup = exe_fallback;
        if (setup) {
            const JSON_ASSET *sha = find_sidecar(assets, asset_count, setup->name);
            copy_str(out->setup_name, sizeof(out->setup_name), setup->name);
            copy_str(out->setup_url, sizeof(out->setup_url), setup->url);
            out->setup_size = setup->size;
            out->has_setup = 1;
            if (sha) {
                copy_str(out->setup_sha_name, sizeof(out->setup_sha_name), sha->name);
                copy_str(out->setup_sha_url, sizeof(out->setup_sha_url), sha->url);
            }
        }
        if (portable) {
            const JSON_ASSET *sha = find_sidecar(assets, asset_count, portable->name);
            copy_str(out->portable_name, sizeof(out->portable_name), portable->name);
            copy_str(out->portable_url, sizeof(out->portable_url), portable->url);
            out->portable_size = portable->size;
            out->has_portable = 1;
            if (sha) {
                copy_str(out->portable_sha_name, sizeof(out->portable_sha_name), sha->name);
                copy_str(out->portable_sha_url, sizeof(out->portable_sha_url), sha->url);
            }
        }
    }
    (void)has_assets;
    free(assets);
    return 1;

bad_json:
    free(assets);
    set_err(err, errsz, "Could not parse the release JSON.");
    return 0;
}

int updater_check(const UPDATER_BACKEND *backend, const char *current_version,
                  UPDATER_RELEASE *out, char *err, size_t errsz)
{
    char *text = NULL;
    size_t len = 0;
    int ok;
    if (err && errsz)
        err[0] = '\0';
    if (!backend || !backend->http_get_text || !out) {
        set_err(err, errsz, "Update backend is unavailable.");
        return 0;
    }
    if (!backend->http_get_text(backend->ctx, UPDATER_API_LATEST, &text, &len, err, errsz))
        return 0;
    ok = updater_parse_release_json(text, current_version, out, err, errsz);
    free(text);
    return ok;
}

int updater_parse_sha256_text(const char *text, char out_hex[65])
{
    if (!text || !out_hex)
        return 0;
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n')
        ++text;
    for (int i = 0; i < 64; ++i) {
        char c = text[i];
        if (c >= 'A' && c <= 'F')
            c = (char)(c - 'A' + 'a');
        else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return 0;
        out_hex[i] = c;
    }
    out_hex[64] = '\0';
    return 1;
}

static int read_small_file(const char *path, char *buf, size_t cap)
{
    HANDLE f;
    DWORD got = 0;
    if (!buf || cap == 0)
        return 0;
    buf[0] = '\0';
    f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    if (cap > 1) {
        if (!ReadFile(f, buf, (DWORD)(cap - 1), &got, NULL))
            got = 0;
    }
    CloseHandle(f);
    buf[got < cap ? got : cap - 1] = '\0';
    return got > 0;
}

static void delete_file_quiet(const char *path)
{
    if (!path || !*path)
        return;
    SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
    DeleteFileA(path);
}

int updater_download_and_verify(const UPDATER_BACKEND *backend,
                                const char *asset_url, const char *sha_url,
                                const char *dest_path,
                                void (*progress)(void *pc, int percent), void *pc,
                                volatile LONG *cancel, char *err, size_t errsz)
{
    char sha_path[MAX_PATH * 2];
    char sidecar[4096];
    char expected[65];
    char actual[65];
    int ok = 0;
    if (err && errsz)
        err[0] = '\0';
    if (!backend || !backend->http_download || !backend->sha256_file || !asset_url ||
        !sha_url || !dest_path || !dest_path[0]) {
        set_err(err, errsz, "Update backend is unavailable.");
        return 0;
    }
    if (!asset_url[0] || !sha_url[0]) {
        set_err(err, errsz, "Update asset has no SHA-256 checksum.");
        return 0;
    }
    if (strlen(dest_path) + 8 >= sizeof(sha_path)) {
        set_err(err, errsz, "Update download path is too long.");
        return 0;
    }
    snprintf(sha_path, sizeof(sha_path), "%s.sha256", dest_path);
    delete_file_quiet(dest_path);
    delete_file_quiet(sha_path);

    if (cancel && InterlockedCompareExchange(cancel, 0, 0)) {
        set_err(err, errsz, "Download canceled.");
        return 0;
    }
    if (!backend->http_download(backend->ctx, asset_url, dest_path, progress, pc, cancel,
                                err, errsz)) {
        delete_file_quiet(dest_path);
        delete_file_quiet(sha_path);
        return 0;
    }
    if (!backend->http_download(backend->ctx, sha_url, sha_path, NULL, NULL, cancel,
                                err, errsz)) {
        delete_file_quiet(dest_path);
        delete_file_quiet(sha_path);
        return 0;
    }
    if (progress)
        progress(pc, -1);
    if (cancel && InterlockedCompareExchange(cancel, 0, 0)) {
        set_err(err, errsz, "Download canceled.");
        delete_file_quiet(dest_path);
        delete_file_quiet(sha_path);
        return 0;
    }
    if (!read_small_file(sha_path, sidecar, sizeof(sidecar)) ||
        !updater_parse_sha256_text(sidecar, expected)) {
        set_err(err, errsz, "Downloaded SHA-256 sidecar is invalid.");
        delete_file_quiet(dest_path);
        delete_file_quiet(sha_path);
        return 0;
    }
    if (!backend->sha256_file(backend->ctx, dest_path, actual, err, errsz)) {
        delete_file_quiet(dest_path);
        delete_file_quiet(sha_path);
        return 0;
    }
    if (_stricmp(expected, actual) != 0) {
        set_err(err, errsz, "SHA-256 verification failed; the download was removed.");
        delete_file_quiet(dest_path);
        delete_file_quiet(sha_path);
        return 0;
    }
    delete_file_quiet(sha_path);
    ok = 1;
    return ok;
}

/* ------------------------------------------------------- real backend --- */

typedef struct {
    wchar_t scheme[16];
    wchar_t host[256];
    wchar_t path[4096];
    INTERNET_PORT port;
    int secure;
} PARSED_URL;

static int wide_from_utf8(const char *in, wchar_t *out, int cap)
{
    int n;
    if (!in || !out || cap <= 0)
        return 0;
    n = MultiByteToWideChar(CP_UTF8, 0, in, -1, out, cap);
    if (n <= 0)
        n = MultiByteToWideChar(CP_ACP, 0, in, -1, out, cap);
    if (n <= 0) {
        out[0] = L'\0';
        return 0;
    }
    out[cap - 1] = L'\0';
    return 1;
}

static int crack_url(const wchar_t *url, PARSED_URL *out)
{
    URL_COMPONENTS uc;
    size_t path_len, i;
    memset(&uc, 0, sizeof(uc));
    memset(out, 0, sizeof(*out));
    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = (DWORD)-1;
    uc.dwHostNameLength = (DWORD)-1;
    uc.dwUrlPathLength = (DWORD)-1;
    uc.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(url, 0, 0, &uc))
        return 0;
    if (!uc.lpszHostName || uc.dwHostNameLength == 0)
        return 0;
    for (i = 0; i < uc.dwSchemeLength && i + 1 < sizeof(out->scheme) / sizeof(out->scheme[0]); ++i)
        out->scheme[i] = uc.lpszScheme[i];
    out->scheme[i] = L'\0';
    for (i = 0; i < uc.dwHostNameLength && i + 1 < sizeof(out->host) / sizeof(out->host[0]); ++i)
        out->host[i] = uc.lpszHostName[i];
    out->host[i] = L'\0';
    path_len = 0;
    if (uc.lpszUrlPath)
        path_len = uc.dwUrlPathLength;
    if (uc.lpszExtraInfo && uc.dwExtraInfoLength && path_len + uc.dwExtraInfoLength <
            sizeof(out->path) / sizeof(out->path[0])) {
        for (i = 0; i < uc.dwUrlPathLength; ++i)
            out->path[i] = uc.lpszUrlPath[i];
        for (i = 0; i < uc.dwExtraInfoLength; ++i)
            out->path[path_len + i] = uc.lpszExtraInfo[i];
        path_len += uc.dwExtraInfoLength;
        out->path[path_len] = L'\0';
    } else if (path_len > 0 && path_len < sizeof(out->path) / sizeof(out->path[0])) {
        for (i = 0; i < path_len; ++i)
            out->path[i] = uc.lpszUrlPath[i];
        out->path[path_len] = L'\0';
    } else {
        wcscpy(out->path, L"/");
    }
    if (!out->path[0])
        wcscpy(out->path, L"/");
    out->port = uc.nPort;
    out->secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    return 1;
}

static void resolve_redirect(const wchar_t *base_url, const wchar_t *location,
                             wchar_t *out, size_t outsz)
{
    PARSED_URL base;
    if (!location || !location[0]) {
        wcsncpy(out, base_url, outsz - 1);
        out[outsz - 1] = L'\0';
        return;
    }
    if (_wcsnicmp(location, L"http://", 7) == 0 || _wcsnicmp(location, L"https://", 8) == 0) {
        wcsncpy(out, location, outsz - 1);
        out[outsz - 1] = L'\0';
        return;
    }
    if (!crack_url(base_url, &base)) {
        wcsncpy(out, location, outsz - 1);
        out[outsz - 1] = L'\0';
        return;
    }
    if (location[0] == L'/' && location[1] == L'/')
        _snwprintf(out, outsz, L"%s:%s", base.scheme, location);
    else if (location[0] == L'/')
        _snwprintf(out, outsz, L"%s://%s%s", base.scheme, base.host, location);
    else {
        wchar_t dir[4096];
        wchar_t *slash;
        wcsncpy(dir, base.path, sizeof(dir) / sizeof(dir[0]) - 1);
        dir[sizeof(dir) / sizeof(dir[0]) - 1] = L'\0';
        slash = wcsrchr(dir, L'/');
        if (slash)
            slash[1] = L'\0';
        else
            dir[0] = L'\0';
        _snwprintf(out, outsz, L"%s://%s%s%s", base.scheme, base.host, dir, location);
    }
    out[outsz - 1] = L'\0';
}

typedef struct {
    HINTERNET session;
    HINTERNET connect;
    HINTERNET request;
} WINHTTP_SET;

static void winhttp_close(WINHTTP_SET *h)
{
    if (h->request)
        WinHttpCloseHandle(h->request);
    if (h->connect)
        WinHttpCloseHandle(h->connect);
    if (h->session)
        WinHttpCloseHandle(h->session);
    h->request = h->connect = h->session = NULL;
}

static void winhttp_close_request(WINHTTP_SET *h)
{
    if (h->request) {
        WinHttpCloseHandle(h->request);
        h->request = NULL;
    }
    if (h->connect) {
        WinHttpCloseHandle(h->connect);
        h->connect = NULL;
    }
}

static int http_status(HINTERNET request, DWORD *status)
{
    DWORD size = sizeof(*status);
    *status = 0;
    return WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                               WINHTTP_HEADER_NAME_BY_INDEX, status, &size,
                               WINHTTP_NO_HEADER_INDEX) != FALSE;
}

static int real_http_open(const char *url_utf8, WINHTTP_SET *h, DWORD *status,
                          char *err, size_t errsz)
{
    wchar_t current[4096];
    DWORD protocols;
    memset(h, 0, sizeof(*h));
    if (!wide_from_utf8(url_utf8, current, (int)(sizeof(current) / sizeof(current[0])))) {
        set_err(err, errsz, "Invalid update URL.");
        return 0;
    }
    h->session = WinHttpOpen(L"LightMonitor/" LIGHTMONITOR_VERSION_WIDE,
                             WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                             WINHTTP_NO_PROXY_BYPASS, 0);
    if (!h->session)
        h->session = WinHttpOpen(L"LightMonitor/" LIGHTMONITOR_VERSION_WIDE,
                                 WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!h->session) {
        set_err(err, errsz, "Could not initialize HTTP.");
        return 0;
    }
    WinHttpSetTimeouts(h->session, 15000, 15000, 15000, 15000);
    protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(h->session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols,
                          sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(h->session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols,
                         sizeof(protocols));
    }
    for (int hop = 0; hop < 8; ++hop) {
        PARSED_URL parsed;
        wchar_t headers[256];
        if (!crack_url(current, &parsed)) {
            set_err(err, errsz, "Invalid update URL.");
            winhttp_close(h);
            return 0;
        }
        h->connect = WinHttpConnect(h->session, parsed.host, parsed.port, 0);
        if (!h->connect) {
            set_err(err, errsz, "Could not connect to the update server.");
            winhttp_close(h);
            return 0;
        }
        h->request = WinHttpOpenRequest(h->connect, L"GET", parsed.path, NULL,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        parsed.secure ? WINHTTP_FLAG_SECURE : 0);
        if (!h->request) {
            set_err(err, errsz, "Could not create the HTTP request.");
            winhttp_close(h);
            return 0;
        }
        swprintf(headers, sizeof(headers) / sizeof(headers[0]),
                 L"User-Agent: LightMonitor/%s\r\nAccept: application/vnd.github+json\r\n",
                 LIGHTMONITOR_VERSION_WIDE);
        WinHttpAddRequestHeaders(h->request, headers, (DWORD)-1,
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        if (!WinHttpSendRequest(h->request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(h->request, NULL)) {
            set_err(err, errsz, "The update server did not respond.");
            winhttp_close(h);
            return 0;
        }
        if (!http_status(h->request, status)) {
            set_err(err, errsz, "Could not read the HTTP status.");
            winhttp_close(h);
            return 0;
        }
        if (*status == 301 || *status == 302 || *status == 303 || *status == 307 ||
            *status == 308) {
            wchar_t location[4096];
            DWORD size = (DWORD)(sizeof(location) - sizeof(wchar_t));
            wchar_t next[4096];
            location[0] = L'\0';
            if (!WinHttpQueryHeaders(h->request, WINHTTP_QUERY_LOCATION,
                                     WINHTTP_HEADER_NAME_BY_INDEX, location, &size,
                                     WINHTTP_NO_HEADER_INDEX)) {
                set_err(err, errsz, "HTTP redirect without a Location header.");
                winhttp_close(h);
                return 0;
            }
            location[sizeof(location) / sizeof(location[0]) - 1] = L'\0';
            if (!location[0]) {
                set_err(err, errsz, "HTTP redirect with an empty Location header.");
                winhttp_close(h);
                return 0;
            }
            resolve_redirect(current, location, next, sizeof(next) / sizeof(next[0]));
            winhttp_close_request(h);
            wcsncpy(current, next, sizeof(current) / sizeof(current[0]) - 1);
            current[sizeof(current) / sizeof(current[0]) - 1] = L'\0';
            continue;
        }
        return 1;
    }
    set_err(err, errsz, "Too many HTTP redirects.");
    winhttp_close(h);
    return 0;
}

static int real_http_get_text(void *ctx, const char *url, char **out, size_t *out_len,
                              char *err, size_t errsz)
{
    WINHTTP_SET h;
    DWORD status = 0;
    char *buf = NULL;
    size_t len = 0, cap = 0;
    (void)ctx;
    if (err && errsz)
        err[0] = '\0';
    if (!out)
        return 0;
    *out = NULL;
    if (out_len)
        *out_len = 0;
    if (updater_dev_mode()) {
        set_err(err, errsz, "Updates are disabled in the DEV build.");
        return 0;
    }
    if (!real_http_open(url, &h, &status, err, errsz))
        return 0;
    if (status != 200) {
        char msg[96];
        snprintf(msg, sizeof(msg), "Update server returned HTTP %lu.", (unsigned long)status);
        set_err(err, errsz, msg);
        winhttp_close(&h);
        return 0;
    }
    for (;;) {
        DWORD avail = 0, got = 0;
        if (!WinHttpQueryDataAvailable(h.request, &avail)) {
            set_err(err, errsz, "Could not read the update response.");
            free(buf);
            winhttp_close(&h);
            return 0;
        }
        if (avail == 0)
            break;
        if (len + avail + 1 > 4u * 1024u * 1024u) {
            set_err(err, errsz, "Update response is too large.");
            free(buf);
            winhttp_close(&h);
            return 0;
        }
        if (len + avail + 1 > cap) {
            size_t ncap = cap ? cap : 16384;
            char *grown;
            while (ncap < len + avail + 1)
                ncap *= 2;
            grown = (char *)realloc(buf, ncap);
            if (!grown) {
                set_err(err, errsz, "Out of memory reading the update response.");
                free(buf);
                winhttp_close(&h);
                return 0;
            }
            buf = grown;
            cap = ncap;
        }
        if (!WinHttpReadData(h.request, buf + len, avail, &got)) {
            set_err(err, errsz, "Could not read the update response.");
            free(buf);
            winhttp_close(&h);
            return 0;
        }
        if (got == 0)
            break;
        len += got;
    }
    winhttp_close(&h);
    if (!buf)
        buf = (char *)calloc(1, 1);
    else
        buf[len] = '\0';
    *out = buf;
    if (out_len)
        *out_len = len;
    return 1;
}

static void ensure_dir_w(const wchar_t *dir)
{
    wchar_t tmp[MAX_PATH * 2];
    size_t len;
    if (!dir || !dir[0])
        return;
    wcsncpy(tmp, dir, sizeof(tmp) / sizeof(tmp[0]) - 1);
    tmp[sizeof(tmp) / sizeof(tmp[0]) - 1] = L'\0';
    len = wcslen(tmp);
    for (size_t i = 3; i < len; ++i) {
        if (tmp[i] == L'\\' || tmp[i] == L'/') {
            wchar_t save = tmp[i];
            tmp[i] = L'\0';
            CreateDirectoryW(tmp, NULL);
            tmp[i] = save;
        }
    }
    CreateDirectoryW(tmp, NULL);
}

static int real_http_download(void *ctx, const char *url, const char *dest,
                              void (*progress)(void *pc, int percent), void *pc,
                              volatile LONG *cancel, char *err, size_t errsz)
{
    WINHTTP_SET h;
    DWORD status = 0;
    wchar_t wdest[MAX_PATH * 4];
    HANDLE file = INVALID_HANDLE_VALUE;
    long long total = -1;
    unsigned long long received = 0;
    int last_percent = -2;
    char *buffer = NULL;
    (void)ctx;
    if (err && errsz)
        err[0] = '\0';
    if (updater_dev_mode()) {
        set_err(err, errsz, "Updates are disabled in the DEV build.");
        return 0;
    }
    if (!dest || !*dest || !wide_from_utf8(dest, wdest,
            (int)(sizeof(wdest) / sizeof(wdest[0])))) {
        set_err(err, errsz, "Invalid download path.");
        return 0;
    }
    {
        /* Create only the parent directory, never a directory named after the file. */
        wchar_t *last_sep = wcsrchr(wdest, L'\\');
        wchar_t *last_fwd = wcsrchr(wdest, L'/');
        wchar_t *sep = last_sep;
        if (last_fwd && (!sep || last_fwd > sep))
            sep = last_fwd;
        if (sep && sep != wdest) {
            wchar_t saved = *sep;
            *sep = L'\0';
            ensure_dir_w(wdest);
            *sep = saved;
        }
    }
    if (!real_http_open(url, &h, &status, err, errsz))
        return 0;
    if (status != 200) {
        char msg[96];
        snprintf(msg, sizeof(msg), "Download server returned HTTP %lu.",
                 (unsigned long)status);
        set_err(err, errsz, msg);
        winhttp_close(&h);
        return 0;
    }
    {
        unsigned long long length64 = 0;
        DWORD size = sizeof(length64);
        if (WinHttpQueryHeaders(h.request,
                                WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER64,
                                WINHTTP_HEADER_NAME_BY_INDEX, &length64, &size,
                                WINHTTP_NO_HEADER_INDEX)) {
            if (length64 <= 0x7FFFFFFFFFFFFFFFULL)
                total = (long long)length64;
        } else {
            DWORD length32 = 0;
            size = sizeof(length32);
            if (WinHttpQueryHeaders(h.request,
                                    WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &length32, &size,
                                    WINHTTP_NO_HEADER_INDEX))
                total = (long long)length32;
        }
    }
    SetFileAttributesW(wdest, FILE_ATTRIBUTE_NORMAL);
    file = CreateFileW(wdest, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        set_err(err, errsz, "Could not create the update download file.");
        winhttp_close(&h);
        return 0;
    }
    buffer = (char *)malloc(64 * 1024);
    if (!buffer) {
        CloseHandle(file);
        DeleteFileW(wdest);
        set_err(err, errsz, "Out of memory downloading the update.");
        winhttp_close(&h);
        return 0;
    }
    if (progress) {
        int initial = total > 0 ? 0 : -2;
        progress(pc, initial);
        last_percent = initial;
    }
    for (;;) {
        DWORD got = 0;
        if (cancel && InterlockedCompareExchange(cancel, 0, 0)) {
            set_err(err, errsz, "Download canceled.");
            goto fail;
        }
        if (!WinHttpReadData(h.request, buffer, 64 * 1024, &got)) {
            set_err(err, errsz, "Download failed while reading data.");
            goto fail;
        }
        if (got == 0)
            break;
        {
            DWORD offset = 0;
            while (offset < got) {
                DWORD wrote = 0;
                if (!WriteFile(file, buffer + offset, got - offset, &wrote, NULL) ||
                    wrote == 0) {
                    set_err(err, errsz, "Could not write the update download file.");
                    goto fail;
                }
                offset += wrote;
            }
        }
        received += got;
        {
            int percent = -2;
            if (total > 0) {
                unsigned long long value =
                    (received * 100ULL) / (unsigned long long)total;
                if (value > 100)
                    value = 100;
                percent = (int)value;
            }
            if (percent != last_percent && progress) {
                progress(pc, percent);
                last_percent = percent;
            }
        }
    }
    FlushFileBuffers(file);
    CloseHandle(file);
    free(buffer);
    winhttp_close(&h);
    if (progress && last_percent != 100)
        progress(pc, 100);
    return 1;
fail:
    CloseHandle(file);
    free(buffer);
    SetFileAttributesW(wdest, FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(wdest);
    winhttp_close(&h);
    return 0;
}

static int real_sha256_file(void *ctx, const char *path, char out_hex[65],
                            char *err, size_t errsz)
{
    wchar_t wpath[MAX_PATH * 4];
    HANDLE file;
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    DWORD obj_len = 0, res_len = 0, cb = 0;
    UCHAR *obj = NULL;
    UCHAR digest[64];
    unsigned char buffer[64 * 1024];
    static const char hex[] = "0123456789abcdef";
    NTSTATUS st;
    (void)ctx;
    if (err && errsz)
        err[0] = '\0';
    if (!path || !out_hex || !wide_from_utf8(path, wpath,
            (int)(sizeof(wpath) / sizeof(wpath[0])))) {
        set_err(err, errsz, "Invalid file path for SHA-256.");
        return 0;
    }
    file = CreateFileW(wpath, GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        set_err(err, errsz, "Could not open the downloaded file for SHA-256.");
        return 0;
    }
    st = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0);
    if (!BCRYPT_SUCCESS(st) || !alg) {
        set_err(err, errsz, "Could not start SHA-256.");
        CloseHandle(file);
        return 0;
    }
    st = BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&obj_len,
                           sizeof(obj_len), &cb, 0);
    if (!BCRYPT_SUCCESS(st) || obj_len == 0) {
        set_err(err, errsz, "Could not start SHA-256.");
        BCryptCloseAlgorithmProvider(alg, 0);
        CloseHandle(file);
        return 0;
    }
    st = BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, (PUCHAR)&res_len,
                           sizeof(res_len), &cb, 0);
    if (!BCRYPT_SUCCESS(st) || res_len == 0 || res_len > sizeof(digest)) {
        set_err(err, errsz, "Could not start SHA-256.");
        BCryptCloseAlgorithmProvider(alg, 0);
        CloseHandle(file);
        return 0;
    }
    obj = (UCHAR *)malloc(obj_len);
    if (!obj) {
        set_err(err, errsz, "Out of memory hashing the update.");
        BCryptCloseAlgorithmProvider(alg, 0);
        CloseHandle(file);
        return 0;
    }
    st = BCryptCreateHash(alg, &hash, obj, obj_len, NULL, 0, 0);
    if (!BCRYPT_SUCCESS(st) || !hash) {
        set_err(err, errsz, "Could not start SHA-256.");
        free(obj);
        BCryptCloseAlgorithmProvider(alg, 0);
        CloseHandle(file);
        return 0;
    }
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(file, buffer, sizeof(buffer), &got, NULL)) {
            set_err(err, errsz, "Could not read the downloaded file for SHA-256.");
            BCryptDestroyHash(hash);
            free(obj);
            BCryptCloseAlgorithmProvider(alg, 0);
            CloseHandle(file);
            return 0;
        }
        if (got == 0)
            break;
        st = BCryptHashData(hash, buffer, got, 0);
        if (!BCRYPT_SUCCESS(st))
            break;
    }
    if (BCRYPT_SUCCESS(st))
        st = BCryptFinishHash(hash, digest, res_len, 0);
    BCryptDestroyHash(hash);
    free(obj);
    BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);
    if (!BCRYPT_SUCCESS(st)) {
        set_err(err, errsz, "SHA-256 hashing failed.");
        return 0;
    }
    for (DWORD i = 0; i < res_len; ++i) {
        out_hex[i * 2] = hex[(digest[i] >> 4) & 0xF];
        out_hex[i * 2 + 1] = hex[digest[i] & 0xF];
    }
    out_hex[res_len * 2] = '\0';
    return 1;
}

static int real_run_setup(void *ctx, const char *setup_path, char *err, size_t errsz)
{
    wchar_t wpath[MAX_PATH * 4];
    wchar_t wdir[MAX_PATH * 4];
    SHELLEXECUTEINFOW sei;
    DWORD code = 1;
    wchar_t *slash;
    (void)ctx;
    if (err && errsz)
        err[0] = '\0';
    if (updater_dev_mode()) {
        set_err(err, errsz, "Updates are disabled in the DEV build.");
        return 0;
    }
    if (!setup_path || !wide_from_utf8(setup_path, wpath,
            (int)(sizeof(wpath) / sizeof(wpath[0])))) {
        set_err(err, errsz, "Invalid installer path.");
        return 0;
    }
    wcsncpy(wdir, wpath, sizeof(wdir) / sizeof(wdir[0]) - 1);
    wdir[sizeof(wdir) / sizeof(wdir[0]) - 1] = L'\0';
    slash = wcsrchr(wdir, L'\\');
    if (slash)
        *slash = L'\0';
    memset(&sei, 0, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.hwnd = g_updater_owner;
    sei.lpVerb = L"runas";
    sei.lpFile = wpath;
    sei.lpParameters = L"--unattended";
    sei.lpDirectory = slash ? wdir : NULL;
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) {
        DWORD e = GetLastError();
        if (e == ERROR_CANCELLED)
            set_err(err, errsz, "Elevation was canceled.");
        else {
            char msg[128];
            snprintf(msg, sizeof(msg), "Could not start setup (error %lu).",
                     (unsigned long)e);
            set_err(err, errsz, msg);
        }
        return 0;
    }
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, INFINITE);
        if (!GetExitCodeProcess(sei.hProcess, &code))
            code = 1;
        CloseHandle(sei.hProcess);
    }
    if (code != 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Setup failed (exit code %lu).",
                 (unsigned long)code);
        set_err(err, errsz, msg);
        return 0;
    }
    return 1;
}

/* Recursive helpers for the portable fallback. */
static void rm_tree_w(const wchar_t *dir, int depth)
{
    wchar_t pattern[MAX_PATH * 4];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    if (!dir || !dir[0] || depth > 32)
        return;
    _snwprintf(pattern, sizeof(pattern) / sizeof(pattern[0]), L"%s\\*", dir);
    pattern[sizeof(pattern) / sizeof(pattern[0]) - 1] = L'\0';
    h = FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            wchar_t child[MAX_PATH * 4];
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
                continue;
            _snwprintf(child, sizeof(child) / sizeof(child[0]), L"%s\\%s", dir,
                       fd.cFileName);
            child[sizeof(child) / sizeof(child[0]) - 1] = L'\0';
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                    RemoveDirectoryW(child);
                else
                    rm_tree_w(child, depth + 1);
            } else {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                    SetFileAttributesW(child, fd.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
                DeleteFileW(child);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (RemoveDirectoryW(dir))
            return;
        Sleep(80);
    }
}

static int copy_tree_w(const wchar_t *src, const wchar_t *dst, char *err, size_t errsz)
{
    wchar_t pattern[MAX_PATH * 4];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    if (!src || !dst) {
        set_err(err, errsz, "Invalid portable update path.");
        return 0;
    }
    ensure_dir_w(dst);
    _snwprintf(pattern, sizeof(pattern) / sizeof(pattern[0]), L"%s\\*", src);
    pattern[sizeof(pattern) / sizeof(pattern[0]) - 1] = L'\0';
    h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 1;
    do {
        wchar_t from[MAX_PATH * 4], to[MAX_PATH * 4];
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
            continue;
        _snwprintf(from, sizeof(from) / sizeof(from[0]), L"%s\\%s", src, fd.cFileName);
        _snwprintf(to, sizeof(to) / sizeof(to[0]), L"%s\\%s", dst, fd.cFileName);
        from[sizeof(from) / sizeof(from[0]) - 1] = L'\0';
        to[sizeof(to) / sizeof(to[0]) - 1] = L'\0';
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!copy_tree_w(from, to, err, errsz)) {
                FindClose(h);
                return 0;
            }
        } else {
            if (!CopyFileW(from, to, FALSE)) {
                FindClose(h);
                set_err(err, errsz, "Could not copy the portable update files.");
                return 0;
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return 1;
}

static int wait_child_process(const wchar_t *exe, const wchar_t *cmdline,
                              const wchar_t *workdir, DWORD flags)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    wchar_t *mutable_cmd = _wcsdup(cmdline);
    DWORD code = 1;
    if (!mutable_cmd)
        return 1;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessW(exe, mutable_cmd, NULL, NULL, FALSE, flags, NULL,
                        workdir && workdir[0] ? workdir : NULL, &si, &pi)) {
        free(mutable_cmd);
        return 1;
    }
    free(mutable_cmd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}

static int real_install_portable(void *ctx, const char *zip_path, char *err, size_t errsz)
{
    wchar_t wlocal[MAX_PATH * 2] = L"";
    wchar_t wzip[MAX_PATH * 4];
    wchar_t updates[MAX_PATH * 4], stage[MAX_PATH * 4], helper[MAX_PATH * 4];
    wchar_t windir[MAX_PATH * 2] = L"", tar[MAX_PATH * 2];
    wchar_t self[MAX_PATH * 4] = L"";
    wchar_t cmd[MAX_PATH * 8];
    DWORD n;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    (void)ctx;
    if (err && errsz)
        err[0] = '\0';
    if (updater_dev_mode()) {
        set_err(err, errsz, "Updates are disabled in the DEV build.");
        return 0;
    }
    if (!zip_path || !wide_from_utf8(zip_path, wzip,
            (int)(sizeof(wzip) / sizeof(wzip[0])))) {
        set_err(err, errsz, "Invalid portable package path.");
        return 0;
    }
    n = GetEnvironmentVariableW(L"LOCALAPPDATA", wlocal,
                                (DWORD)(sizeof(wlocal) / sizeof(wlocal[0])));
    if (n == 0 || n >= sizeof(wlocal) / sizeof(wlocal[0])) {
        set_err(err, errsz, "Could not resolve the local app data folder.");
        return 0;
    }
    _snwprintf(updates, sizeof(updates) / sizeof(updates[0]),
               L"%s\\LightMonitor\\updates", wlocal);
    _snwprintf(stage, sizeof(stage) / sizeof(stage[0]), L"%s\\portable", updates);
    _snwprintf(helper, sizeof(helper) / sizeof(helper[0]),
               L"%s\\LightMonitor-update-helper.exe", updates);
    updates[sizeof(updates) / sizeof(updates[0]) - 1] = L'\0';
    stage[sizeof(stage) / sizeof(stage[0]) - 1] = L'\0';
    helper[sizeof(helper) / sizeof(helper[0]) - 1] = L'\0';
    ensure_dir_w(updates);
    rm_tree_w(stage, 0);
    ensure_dir_w(stage);

    n = GetWindowsDirectoryW(windir, (DWORD)(sizeof(windir) / sizeof(windir[0])));
    if (n == 0 || n >= sizeof(windir) / sizeof(windir[0])) {
        set_err(err, errsz, "Could not resolve the Windows directory.");
        return 0;
    }
    _snwprintf(tar, sizeof(tar) / sizeof(tar[0]), L"%s\\System32\\tar.exe", windir);
    tar[sizeof(tar) / sizeof(tar[0]) - 1] = L'\0';
    _snwprintf(cmd, sizeof(cmd) / sizeof(cmd[0]), L"\"%s\" -xf \"%s\" -C \"%s\"",
               tar, wzip, stage);
    cmd[sizeof(cmd) / sizeof(cmd[0]) - 1] = L'\0';
    if (wait_child_process(tar, cmd, updates, CREATE_NO_WINDOW) != 0) {
        rm_tree_w(stage, 0);
        set_err(err, errsz, "Could not extract the portable update package.");
        return 0;
    }
    {
        wchar_t exe[MAX_PATH * 4];
        _snwprintf(exe, sizeof(exe) / sizeof(exe[0]), L"%s\\LightMonitor.exe", stage);
        if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) {
            rm_tree_w(stage, 0);
            set_err(err, errsz, "Portable package has no LightMonitor.exe at its root.");
            return 0;
        }
    }
    if (!GetModuleFileNameW(NULL, self, (DWORD)(sizeof(self) / sizeof(self[0])))) {
        rm_tree_w(stage, 0);
        set_err(err, errsz, "Could not locate the running LightMonitor executable.");
        return 0;
    }
    SetFileAttributesW(helper, FILE_ATTRIBUTE_NORMAL);
    if (!CopyFileW(self, helper, FALSE)) {
        rm_tree_w(stage, 0);
        set_err(err, errsz, "Could not prepare the portable update helper.");
        return 0;
    }
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    _snwprintf(cmd, sizeof(cmd) / sizeof(cmd[0]),
               L"\"%s\" --apply-portable-update \"%s\" \"%s\" %lu",
               helper, stage, wzip, (unsigned long)GetCurrentProcessId());
    cmd[sizeof(cmd) / sizeof(cmd[0]) - 1] = L'\0';
    {
        wchar_t *mutable_cmd = _wcsdup(cmd);
        if (!mutable_cmd) {
            rm_tree_w(stage, 0);
            set_err(err, errsz, "Out of memory starting the portable update.");
            return 0;
        }
        if (!CreateProcessW(helper, mutable_cmd, NULL, NULL, FALSE, 0, NULL, updates,
                            &si, &pi)) {
            free(mutable_cmd);
            rm_tree_w(stage, 0);
            set_err(err, errsz, "Could not start the portable update helper.");
            return 0;
        }
        free(mutable_cmd);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return 1;
}

static const UPDATER_BACKEND g_real_backend = {
    NULL,
    real_http_get_text,
    real_http_download,
    real_sha256_file,
    real_run_setup,
    real_install_portable
};

const UPDATER_BACKEND *updater_real_backend(void) { return &g_real_backend; }

/* ------------------------------------------------- portable update helper --- */

static void portable_make_shortcut(const wchar_t *lnk, const wchar_t *target,
                                   const wchar_t *workdir)
{
    IShellLinkW *sl = NULL;
    IPersistFile *pf = NULL;
    if (!lnk || !lnk[0] || !target || !target[0])
        return;
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IShellLinkW, (void **)&sl)) || !sl)
        return;
    sl->lpVtbl->SetPath(sl, target);
    sl->lpVtbl->SetArguments(sl, L"--window");
    sl->lpVtbl->SetWorkingDirectory(sl, workdir);
    sl->lpVtbl->SetDescription(sl, L"LightMonitor - monitor control over DDC/CI");
    sl->lpVtbl->SetIconLocation(sl, target, 0);
    if (SUCCEEDED(sl->lpVtbl->QueryInterface(sl, &IID_IPersistFile, (void **)&pf)) && pf) {
        pf->lpVtbl->Save(pf, lnk, TRUE);
        pf->lpVtbl->Release(pf);
    }
    sl->lpVtbl->Release(sl);
}

int updater_run_portable_helper(const char *stage_dir, const char *zip_path,
                                unsigned long parent_pid)
{
    wchar_t wlocal[MAX_PATH * 2] = L"";
    wchar_t expected_stage[MAX_PATH * 4], expected_updates[MAX_PATH * 4];
    wchar_t wstage[MAX_PATH * 4], wzip[MAX_PATH * 4];
    wchar_t target[MAX_PATH * 4], exe[MAX_PATH * 4];
    wchar_t folder[MAX_PATH * 2], lnk[MAX_PATH * 4];
    HANDLE parent;
    DWORD n;
    char err[UPDATER_ERROR_MAX];
    if (updater_dev_mode())
        return 1;
    if (!stage_dir || !zip_path ||
        !wide_from_utf8(stage_dir, wstage, (int)(sizeof(wstage) / sizeof(wstage[0]))) ||
        !wide_from_utf8(zip_path, wzip, (int)(sizeof(wzip) / sizeof(wzip[0]))))
        return 1;
    n = GetEnvironmentVariableW(L"LOCALAPPDATA", wlocal,
                                (DWORD)(sizeof(wlocal) / sizeof(wlocal[0])));
    if (n == 0 || n >= sizeof(wlocal) / sizeof(wlocal[0]))
        return 1;
    _snwprintf(expected_updates, sizeof(expected_updates) / sizeof(expected_updates[0]),
               L"%s\\LightMonitor\\updates", wlocal);
    _snwprintf(expected_stage, sizeof(expected_stage) / sizeof(expected_stage[0]),
               L"%s\\portable", expected_updates);
    expected_updates[sizeof(expected_updates) / sizeof(expected_updates[0]) - 1] = L'\0';
    expected_stage[sizeof(expected_stage) / sizeof(expected_stage[0]) - 1] = L'\0';
    if (_wcsicmp(wstage, expected_stage) != 0 ||
        _wcsnicmp(wzip, expected_updates, wcslen(expected_updates)) != 0)
        return 1;
    _snwprintf(target, sizeof(target) / sizeof(target[0]),
               L"%s\\Programs\\LightMonitor", wlocal);
    _snwprintf(exe, sizeof(exe) / sizeof(exe[0]), L"%s\\LightMonitor.exe", target);
    target[sizeof(target) / sizeof(target[0]) - 1] = L'\0';
    exe[sizeof(exe) / sizeof(exe[0]) - 1] = L'\0';
    if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES)
        return 1;

    if (parent_pid) {
        parent = OpenProcess(SYNCHRONIZE, FALSE, parent_pid);
        if (parent) {
            WaitForSingleObject(parent, 15000);
            CloseHandle(parent);
        }
    } else {
        Sleep(500);
    }
    rm_tree_w(target, 0);
    ensure_dir_w(target);
    if (!copy_tree_w(wstage, target, err, sizeof(err)))
        return 1;
    rm_tree_w(wstage, 0);
    SetFileAttributesW(wzip, FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(wzip);

    if (SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) {
        if (SHGetSpecialFolderPathW(NULL, folder, CSIDL_DESKTOPDIRECTORY, FALSE)) {
            _snwprintf(lnk, sizeof(lnk) / sizeof(lnk[0]), L"%s\\LightMonitor.lnk", folder);
            lnk[sizeof(lnk) / sizeof(lnk[0]) - 1] = L'\0';
            portable_make_shortcut(lnk, exe, target);
        }
        if (SHGetSpecialFolderPathW(NULL, folder, CSIDL_PROGRAMS, FALSE)) {
            _snwprintf(lnk, sizeof(lnk) / sizeof(lnk[0]), L"%s\\LightMonitor.lnk", folder);
            lnk[sizeof(lnk) / sizeof(lnk[0]) - 1] = L'\0';
            portable_make_shortcut(lnk, exe, target);
        }
        CoUninitialize();
    }
    {
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        wchar_t cmd[MAX_PATH * 4];
        wchar_t *mutable_cmd;
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        memset(&pi, 0, sizeof(pi));
        _snwprintf(cmd, sizeof(cmd) / sizeof(cmd[0]), L"\"%s\" --window", exe);
        cmd[sizeof(cmd) / sizeof(cmd[0]) - 1] = L'\0';
        mutable_cmd = _wcsdup(cmd);
        if (mutable_cmd) {
            if (CreateProcessW(exe, mutable_cmd, NULL, NULL, FALSE, 0, NULL, target,
                               &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
            free(mutable_cmd);
        }
    }
    return 0;
}
