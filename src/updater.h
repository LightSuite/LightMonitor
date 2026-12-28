#ifndef LIGHTMONITOR_UPDATER_H
#define LIGHTMONITOR_UPDATER_H

#include <windows.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UPDATER_VERSION_MAX 32
#define UPDATER_NAME_MAX 160
#define UPDATER_URL_MAX 1024
#define UPDATER_ERROR_MAX 320
#define UPDATER_API_LATEST "https://api.github.com/repos/LightSuite/LightMonitor/releases/latest"

typedef struct {
    int update_available;
    int has_setup;
    int has_portable;
    char current_version[UPDATER_VERSION_MAX];
    char latest_version[UPDATER_VERSION_MAX];
    char tag_name[UPDATER_VERSION_MAX];
    char html_url[UPDATER_URL_MAX];
    char setup_name[UPDATER_NAME_MAX];
    char setup_url[UPDATER_URL_MAX];
    char setup_sha_name[UPDATER_NAME_MAX];
    char setup_sha_url[UPDATER_URL_MAX];
    long long setup_size;
    char portable_name[UPDATER_NAME_MAX];
    char portable_url[UPDATER_URL_MAX];
    char portable_sha_name[UPDATER_NAME_MAX];
    char portable_sha_url[UPDATER_URL_MAX];
    long long portable_size;
} UPDATER_RELEASE;

typedef struct {
    void *ctx;
    int (*http_get_text)(void *ctx, const char *url, char **out, size_t *out_len,
                         char *err, size_t errsz);
    int (*http_download)(void *ctx, const char *url, const char *dest,
                         void (*progress)(void *pc, int percent), void *pc,
                         volatile LONG *cancel, char *err, size_t errsz);
    int (*sha256_file)(void *ctx, const char *path, char out_hex[65],
                       char *err, size_t errsz);
    int (*run_setup)(void *ctx, const char *setup_path, char *err, size_t errsz);
    int (*install_portable)(void *ctx, const char *zip_path, char *err, size_t errsz);
} UPDATER_BACKEND;

void updater_set_dev_mode(int dev);
int updater_dev_mode(void);
void updater_set_owner_hwnd(HWND hwnd);
const UPDATER_BACKEND *updater_real_backend(void);

int updater_compare_versions(const char *a, const char *b);
int updater_parse_release_json(const char *json, const char *current_version,
                               UPDATER_RELEASE *out, char *err, size_t errsz);
int updater_check(const UPDATER_BACKEND *backend, const char *current_version,
                  UPDATER_RELEASE *out, char *err, size_t errsz);
int updater_parse_sha256_text(const char *text, char out_hex[65]);
int updater_download_and_verify(const UPDATER_BACKEND *backend,
                                const char *asset_url, const char *sha_url,
                                const char *dest_path,
                                void (*progress)(void *pc, int percent), void *pc,
                                volatile LONG *cancel, char *err, size_t errsz);
int updater_run_portable_helper(const char *stage_dir, const char *zip_path,
                                unsigned long parent_pid);

#ifdef __cplusplus
}
#endif

#endif
