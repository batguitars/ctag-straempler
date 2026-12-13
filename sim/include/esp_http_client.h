/* Simulator: the part of ESP-IDF's HTTP client that components/freesound uses, run by the
 * curl command line tool (src/http_client_sim.c). */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

typedef enum { HTTP_METHOD_GET = 0 } esp_http_client_method_t;

typedef struct {
    const char *url;
    esp_http_client_method_t method;
    esp_err_t (*crt_bundle_attach)(void *conf);
    int timeout_ms;
} esp_http_client_config_t;

typedef struct sim_http_client *esp_http_client_handle_t;

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config);
esp_err_t esp_http_client_open(esp_http_client_handle_t client, int write_len);
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t client);
int esp_http_client_get_status_code(esp_http_client_handle_t client);
int esp_http_client_read(esp_http_client_handle_t client, char *buffer, int len);
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t client);
esp_err_t esp_http_client_close(esp_http_client_handle_t client);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client);

/* --freesound URL: requests to https://freesound.org and https://cdn.freesound.org go to
 * URL instead (a local stand-in for tests); NULL: the real ones */
extern const char *sim_freesound_url;
