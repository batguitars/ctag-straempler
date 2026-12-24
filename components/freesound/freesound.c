#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "wifi.h"
#include "cJSON.h"
#include "fileio.h"
#include "ui_events.h"
#include "list.h"
#include "freesound.h"
#include "testharness.h"
#include "worm.h"

static const char *TAG = "FREESOUND";

// the tasks' stacks (internal RAM, while they run), measured with their logged high-water
// marks (2026-12-22): a download used 8.2 KB (its FIL, 4.6 KB, is on it), a search 4.2 KB
// (a web search, in the server's task, 4.9 KB with the TLS handshake). Were 16 KB each.
#define DOWNLOAD_STACK (12 * 1024)
#define SEARCH_STACK (10 * 1024)

// how long a request waits for WiFi before reporting failure
#define FREESOUND_WIFI_WAIT_MS   15000
// IDF v5 counts the whole TLS handshake against the HTTP client timeout (v4.1 only the TCP
// connect); with the audio tasks busy the handshake can take well over the 5 s default
#define FREESOUND_TIMEOUT_MS     20000
// how long a request waits for another freesound connection to finish
#define FREESOUND_LOCK_WAIT_MS   60000
// the sound info and search responses are small JSON documents
#define FREESOUND_MAX_JSON       (64 * 1024)
// results shown in the module menu (one screen)
#define FREESOUND_UI_RESULTS     10
#define FREESOUND_ID_MAX_DIGITS  10

static QueueHandle_t ui_ev_queue = NULL;
static char freesound_token[FREESOUND_KEY_MAX + 1];
static volatile int last_status;    // the last request's HTTP status; -1: no connection (About)

/* ---------------------------------------------------------------------------------------
 * helpers
 * ------------------------------------------------------------------------------------ */

// Only one freesound connection at a time: each TLS session needs a lot of internal RAM.
static SemaphoreHandle_t net_lock(void)
{
    static StaticSemaphore_t buf;
    static SemaphoreHandle_t lock = NULL;
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    taskENTER_CRITICAL(&mux);
    if (lock == NULL) lock = xSemaphoreCreateMutexStatic(&buf);
    taskEXIT_CRITICAL(&mux);
    return lock;
}

static bool valid_sound_id(const char *id)
{
    size_t n = id ? strlen(id) : 0;
    if (n == 0 || n > FREESOUND_ID_MAX_DIGITS) return false;
    for (size_t i = 0; i < n; i++)
        if (!isdigit((unsigned char)id[i])) return false;
    return true;
}

// percent-encodes everything except RFC 3986 unreserved characters
static bool url_encode(const char *in, char *out, size_t out_sz)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; *in; in++) {
        unsigned char c = (unsigned char)*in;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            if (o + 1 >= out_sz) return false;
            out[o++] = c;
        } else {
            if (o + 3 >= out_sz) return false;
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    out[o] = '\0';
    return true;
}

// Fetches a (small) HTTPS resource into a NUL-terminated heap buffer (free with
// heap_caps_free). Handles both Content-Length and chunked responses. NULL on failure,
// with a reason in err. The HTTP status is returned in *status either way.
static char *https_get(const char *url, int max_len, int *status, char *err, size_t err_sz)
{
    char *buf = NULL;
    *status = 0;
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .crt_bundle_attach = esp_crt_bundle_attach, // verify the server certificate
        .timeout_ms = FREESOUND_TIMEOUT_MS,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        snprintf(err, err_sz, "out of memory");
        return NULL;
    }

    int64_t t_start = esp_timer_get_time();
    TH_STAGE("api connect");
    esp_err_t e = esp_http_client_open(client, 0);
    TH_STAGE("api read");
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "Connecting to freesound.org failed after %lld ms: %s",
                 (esp_timer_get_time() - t_start) / 1000, esp_err_to_name(e));
        snprintf(err, err_sz, "connection failed (%s)", esp_err_to_name(e));
        last_status = -1;
        goto out;
    }
    ESP_LOGI(TAG, "Connected to freesound.org in %lld ms", (esp_timer_get_time() - t_start) / 1000);

    int64_t len = esp_http_client_fetch_headers(client);
    *status = esp_http_client_get_status_code(client);
    last_status = *status;
    if (len > max_len) {
        snprintf(err, err_sz, "response too large");
        goto out;
    }
    int cap = len > 0 ? (int)len : 4096;
    buf = heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM);
    if (buf == NULL) {
        snprintf(err, err_sz, "out of memory");
        goto out;
    }
    int total = 0;
    for (;;) {
        if (total == cap) {
            if (len > 0) break;                      // got everything announced
            if (cap >= max_len) {
                snprintf(err, err_sz, "response too large");
                goto fail;
            }
            int new_cap = cap * 2 > max_len ? max_len : cap * 2;
            char *nb = heap_caps_realloc(buf, new_cap + 1, MALLOC_CAP_SPIRAM);
            if (nb == NULL) {
                snprintf(err, err_sz, "out of memory");
                goto fail;
            }
            buf = nb;
            cap = new_cap;
        }
        worm_net_busy();
        int r = esp_http_client_read(client, buf + total, cap - total);
        if (r < 0) {
            snprintf(err, err_sz, "read error");
            goto fail;
        }
        if (r == 0) {
            if (!esp_http_client_is_complete_data_received(client)) {
                snprintf(err, err_sz, "connection closed early");
                goto fail;
            }
            break;
        }
        total += r;
    }
    buf[total] = '\0';
    goto out;

fail:
    heap_caps_free(buf);
    buf = NULL;
out:
    TH_STAGE("api close");
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    TH_STAGE("");
    return buf;
}

// error text for a non-200 freesound API response ({"detail": "..."} when present)
static void api_error(int status, const cJSON *root, char *err, size_t err_sz)
{
    const cJSON *detail = cJSON_GetObjectItem(root, "detail");
    if (status == 401 || status == 403)
        snprintf(err, err_sz, "API key rejected (HTTP %d)", status);
    else if (cJSON_IsString(detail))
        snprintf(err, err_sz, "HTTP %d: %.40s", status, detail->valuestring);
    else
        snprintf(err, err_sz, "HTTP %d", status);
}

/* ---------------------------------------------------------------------------------------
 * downloads
 * ------------------------------------------------------------------------------------ */

typedef struct {
    char id[FREESOUND_ID_MAX_DIGITS + 1];
    bool notify_ui;              // false for downloads started from the web page
} dl_req_t;

static freesound_dl_status_t dl_status;
static portMUX_TYPE dl_mux = portMUX_INITIALIZER_UNLOCKED;

static void set_dl_status(freesound_dl_state_t state, int id, int progress, const char *msg)
{
    taskENTER_CRITICAL(&dl_mux);
    dl_status.state = state;
    dl_status.id = id;
    dl_status.progress = progress;
    snprintf(dl_status.message, sizeof(dl_status.message), "%s", msg ? msg : "");
    taskEXIT_CRITICAL(&dl_mux);
}

void freesoundGetDownloadStatus(freesound_dl_status_t *out)
{
    taskENTER_CRITICAL(&dl_mux);
    *out = dl_status;
    taskEXIT_CRITICAL(&dl_mux);
}

static void send_ui(ui_ev_t event, int data)
{
    ui_ev_ts_t ev = { .event = event, .event_data = (void *)data };
    xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);
}

static void download_task(void *pvParameters)
{
    dl_req_t *req = (dl_req_t *)pvParameters;
    char url[256];
    char fnamebuf[64];
    char err[64] = "failed";
    bool ok = false, locked = false, file_open = false;
    FIL mp3_file;
    cJSON *root = NULL;
    char *body = NULL, *buffer = NULL;
    esp_http_client_handle_t client = NULL;
    int status = 0;
    int i_id = atoi(req->id);

    ESP_LOGI(TAG, "Requesting sound %s%s", req->id, req->notify_ui ? "" : " (from web page)");
    set_dl_status(FS_DL_RUNNING, i_id, 0, "waiting for WiFi");
    // don't hang the download screen forever when there is no network
    if (!wifiWaitForConnectedTimeout(FREESOUND_WIFI_WAIT_MS)) {
        ESP_LOGE(TAG, "WiFi not connected after %d s, giving up", FREESOUND_WIFI_WAIT_MS / 1000);
        snprintf(err, sizeof(err), "WiFi not connected");
        goto done;
    }
    if (xSemaphoreTake(net_lock(), pdMS_TO_TICKS(FREESOUND_LOCK_WAIT_MS)) != pdTRUE) {
        snprintf(err, sizeof(err), "busy with another freesound request");
        goto done;
    }
    locked = true;
    set_dl_status(FS_DL_RUNNING, i_id, 0, "fetching sound info");

    // sound info (don't log the URL: it carries the API token)
    snprintf(url, sizeof(url), "https://freesound.org/apiv2/sounds/%s/?token=%s", req->id, freesound_token);
    body = https_get(url, FREESOUND_MAX_JSON, &status, err, sizeof(err));
    if (body == NULL) goto done;
    root = cJSON_Parse(body);
    if (status != 200 || root == NULL) {
        api_error(status, root, err, sizeof(err));
        ESP_LOGE(TAG, "Sound info request failed: %s", err);
        goto done;
    }
    cJSON *id_obj = cJSON_GetObjectItem(root, "id");
    cJSON *mp3_obj = cJSON_GetObjectItem(cJSON_GetObjectItem(root, "previews"), "preview-hq-mp3");
    if (!cJSON_IsNumber(id_obj) || !cJSON_IsString(mp3_obj)) {
        snprintf(err, sizeof(err), "sound info lacks id or preview");
        ESP_LOGE(TAG, "%s", err);
        goto done;
    }
    i_id = id_obj->valueint;
    const char *mp3_url = mp3_obj->valuestring;

    // to a file of its own first: a download that fails leaves the sound already there alone
    snprintf(fnamebuf, sizeof(fnamebuf), "/pool/%d" UPLOAD_PART_EXT, i_id);
    ESP_LOGI(TAG, "mp3 URL is: %s, fname: %s", mp3_url, fnamebuf);
    TH_STAGE("dl file open");
    FRESULT fr = f_open(&mp3_file, fnamebuf, FA_CREATE_ALWAYS | FA_WRITE);
    if (fr != FR_OK) {
        snprintf(err, sizeof(err), "could not create /pool/%d" UPLOAD_PART_EXT " (SD card?)", i_id);
        ESP_LOGE(TAG, "%s (%d)", err, fr);
        goto done;
    }
    file_open = true;

    // mp3 preview, streamed to the SD card
    buffer = heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
    esp_http_client_config_t config = {
        .url = mp3_url,
        .method = HTTP_METHOD_GET,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = FREESOUND_TIMEOUT_MS,
    };
    client = esp_http_client_init(&config);
    if (buffer == NULL || client == NULL) {
        snprintf(err, sizeof(err), "out of memory");
        goto done;
    }
    set_dl_status(FS_DL_RUNNING, i_id, 0, "downloading preview");
    int64_t t_start = esp_timer_get_time();
    TH_STAGE("dl connect");
    esp_err_t e = esp_http_client_open(client, 0);
    TH_STAGE("dl headers");
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "Connecting for the mp3 preview failed after %lld ms: %s",
                 (esp_timer_get_time() - t_start) / 1000, esp_err_to_name(e));
        snprintf(err, sizeof(err), "preview connection failed (%s)", esp_err_to_name(e));
        last_status = -1;
        goto done;
    }
    ESP_LOGI(TAG, "Connected for the mp3 preview in %lld ms, downloading", (esp_timer_get_time() - t_start) / 1000);
    int64_t content_length = esp_http_client_fetch_headers(client);
    status = esp_http_client_get_status_code(client);
    last_status = status;
    if (status != 200 || content_length <= 0) {
        ESP_LOGE(TAG, "Preview download failed (HTTP %d, length %lld)", status, content_length);
        snprintf(err, sizeof(err), "preview download failed (HTTP %d)", status);
        goto done;
    }

    int progress = 0, old_progress = -1;
    int64_t total = 0;
    while (total < content_length) {
        int to_read = content_length - total > 512 ? 512 : (int)(content_length - total);
        TH_STAGE("dl receive");
        worm_net_busy();
        int read_len = esp_http_client_read(client, buffer, to_read);
        TH_STAGE("dl card write");
        if (read_len <= 0) {
            snprintf(err, sizeof(err), "error reading preview data");
            ESP_LOGE(TAG, "%s", err);
            goto done;
        }
        UINT bw;
        if (f_write(&mp3_file, buffer, read_len, &bw) != FR_OK || bw != (UINT)read_len) {
            snprintf(err, sizeof(err), "writing to SD card failed (full?)");
            ESP_LOGE(TAG, "%s", err);
            goto done;
        }
        TH_STAGE("dl progress");
        total += read_len;
        progress = (int)(total * 100 / content_length);
        if (progress != old_progress) {
            set_dl_status(FS_DL_RUNNING, i_id, progress, "downloading preview");
            if (req->notify_ui) send_ui(EV_PROGRESS_UPDATE, progress);
        }
        old_progress = progress;
    }

    TH_STAGE("dl file close");
    const bool closed = f_close(&mp3_file) == FR_OK;    // (its last part is written here)
    file_open = false;
    // keep the sound's metadata next to it, only once the preview is complete
    snprintf(fnamebuf, sizeof(fnamebuf), "/sdcard/pool/%d.jsn", i_id);
    ok = closed && writeJSONObject(fnamebuf, root);
    if (ok) {
        char part[32];
        snprintf(part, sizeof(part), "/pool/%d" UPLOAD_PART_EXT, i_id);
        snprintf(fnamebuf, sizeof(fnamebuf), "/pool/%d.mp3", i_id);
        fr = f_unlink(fnamebuf);        // FatFS does not rename over a file
        ok = (fr == FR_OK || fr == FR_NO_FILE) && f_rename(part, fnamebuf) == FR_OK;
    }
    if (!ok) {
        snprintf(err, sizeof(err), "writing to SD card failed (full?)");
        snprintf(fnamebuf, sizeof(fnamebuf), "/pool/%d" UPLOAD_PART_EXT, i_id);
        f_unlink(fnamebuf);
        goto done;
    }
    ESP_LOGI(TAG, "Completed");

done:
    if (file_open) {
        // don't leave a truncated mp3 in the pool
        f_close(&mp3_file);
        snprintf(fnamebuf, sizeof(fnamebuf), "/pool/%d" UPLOAD_PART_EXT, i_id);
        f_unlink(fnamebuf);
    }
    TH_STAGE("dl close");
    if (client != NULL) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
    }
    TH_STAGE("");
    if (locked) xSemaphoreGive(net_lock());
    cJSON_Delete(root);
    heap_caps_free(body);
    heap_caps_free(buffer);
    if (ok) {
        set_dl_status(FS_DL_DONE, i_id, 100, "saved to the module's sound pool");
    } else {
        ESP_LOGE(TAG, "Download of sound %s failed: %s", req->id, err);
        set_dl_status(FS_DL_FAILED, i_id, 0, err);
    }
    if (req->notify_ui) send_ui(ok ? EV_FREESND_MP3_COMPLETE : EV_FREESND_NOT_FOUND, 0);
    free(req);
    ESP_LOGI(TAG, "Download task: %u bytes of its stack never used", (unsigned)uxTaskGetStackHighWaterMark(NULL));
    vTaskDelete(NULL);
}

static esp_err_t start_download(const char *id, bool notify_ui)
{
    if (!valid_sound_id(id)) return ESP_ERR_INVALID_ARG;
    dl_req_t *req = calloc(1, sizeof(dl_req_t));
    if (req == NULL) return ESP_ERR_NO_MEM;
    snprintf(req->id, sizeof(req->id), "%s", id);
    req->notify_ui = notify_ui;
    if (xTaskCreatePinnedToCore(&download_task, "fs_download", DOWNLOAD_STACK, req, 5, NULL, 0) != pdPASS) {
        free(req);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void freesoundGetInstance(const char *id)
{
    esp_err_t err = start_download(id, true);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not start download of '%s': %s", id ? id : "", esp_err_to_name(err));
        send_ui(EV_FREESND_NOT_FOUND, 0);
    }
}

esp_err_t freesoundDownloadFromWeb(const char *id)
{
    if (!valid_sound_id(id)) return ESP_ERR_INVALID_ARG;
    // one web download at a time; claim the slot before the task exists
    taskENTER_CRITICAL(&dl_mux);
    bool busy = dl_status.state == FS_DL_RUNNING;
    if (!busy) {
        dl_status.state = FS_DL_RUNNING;
        dl_status.id = atoi(id);
        dl_status.progress = 0;
        snprintf(dl_status.message, sizeof(dl_status.message), "starting");
    }
    taskEXIT_CRITICAL(&dl_mux);
    if (busy) return ESP_ERR_INVALID_STATE;

    esp_err_t err = start_download(id, false);
    if (err != ESP_OK) set_dl_status(FS_DL_FAILED, atoi(id), 0, "could not start download");
    return err;
}

/* ---------------------------------------------------------------------------------------
 * search
 * ------------------------------------------------------------------------------------ */

cJSON *freesoundSearchBlocking(const char *query, bool by_tag, int max_results, char *err, size_t err_sz)
{
    char enc[FREESOUND_QUERY_MAX * 3 + 1];
    char url[512];
    int status = 0;

    if (query == NULL || query[0] == '\0' || strlen(query) > FREESOUND_QUERY_MAX) {
        snprintf(err, err_sz, "enter 1 to %d characters", FREESOUND_QUERY_MAX);
        return NULL;
    }
    if (freesound_token[0] == '\0') {
        snprintf(err, err_sz, "no API key set (Settings > Api Key)");
        return NULL;
    }
    if (max_results < 1) max_results = 1;
    if (max_results > 50) max_results = 50;
    if (!url_encode(query, enc, sizeof(enc))) {
        snprintf(err, err_sz, "query too long");
        return NULL;
    }
    // tag search: empty text query plus filter=tag:"<tag>" (%22 = quote)
    int n;
    if (by_tag)
        n = snprintf(url, sizeof(url),
                     "https://freesound.org/apiv2/search/?query=&filter=tag:%%22%s%%22"
                     "&fields=id,name,username,duration,previews&page_size=%d&token=%s",
                     enc, max_results, freesound_token);
    else
        n = snprintf(url, sizeof(url),
                     "https://freesound.org/apiv2/search/?query=%s"
                     "&fields=id,name,username,duration,previews&page_size=%d&token=%s",
                     enc, max_results, freesound_token);
    if (n < 0 || n >= (int)sizeof(url)) {
        snprintf(err, err_sz, "query too long");
        return NULL;
    }

    ESP_LOGI(TAG, "Searching freesound by %s: %s", by_tag ? "tag" : "text", query);
    if (!wifiWaitForConnectedTimeout(FREESOUND_WIFI_WAIT_MS)) {
        snprintf(err, err_sz, "WiFi not connected");
        return NULL;
    }
    if (xSemaphoreTake(net_lock(), pdMS_TO_TICKS(FREESOUND_LOCK_WAIT_MS)) != pdTRUE) {
        snprintf(err, err_sz, "busy with another freesound request");
        return NULL;
    }
    char *body = https_get(url, FREESOUND_MAX_JSON, &status, err, err_sz);
    xSemaphoreGive(net_lock());
    if (body == NULL) {
        ESP_LOGE(TAG, "Search failed: %s", err);
        return NULL;
    }

    cJSON *root = cJSON_Parse(body);
    heap_caps_free(body);
    if (status != 200 || root == NULL) {
        api_error(status, root, err, err_sz);
        ESP_LOGE(TAG, "Search failed: %s", err);
        cJSON_Delete(root);
        return NULL;
    }

    // copy only the fields we use: the response's next/previous links contain the API token
    cJSON *out = cJSON_CreateArray();
    cJSON *item = NULL;
    cJSON_ArrayForEach(item, cJSON_GetObjectItem(root, "results")) {
        cJSON *id = cJSON_GetObjectItem(item, "id");
        cJSON *name = cJSON_GetObjectItem(item, "name");
        cJSON *user = cJSON_GetObjectItem(item, "username");
        cJSON *dur = cJSON_GetObjectItem(item, "duration");
        if (!cJSON_IsNumber(id) || !cJSON_IsString(name)) continue;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", id->valueint);
        cJSON_AddStringToObject(o, "name", name->valuestring);
        cJSON_AddStringToObject(o, "username", cJSON_IsString(user) ? user->valuestring : "");
        cJSON_AddNumberToObject(o, "duration", cJSON_IsNumber(dur) ? dur->valuedouble : 0);
        // the page plays it from freesound's servers (a plain https link, no token)
        cJSON *pv = cJSON_GetObjectItem(cJSON_GetObjectItem(item, "previews"), "preview-lq-mp3");
        if (cJSON_IsString(pv) && strncmp(pv->valuestring, "https://", 8) == 0)
            cJSON_AddStringToObject(o, "preview", pv->valuestring);
        cJSON_AddItemToArray(out, o);
    }
    cJSON *count = cJSON_GetObjectItem(root, "count");
    ESP_LOGI(TAG, "Search found %d sound(s), returning %d",
             cJSON_IsNumber(count) ? count->valueint : -1, cJSON_GetArraySize(out));
    cJSON_Delete(root);
    return out;
}

typedef struct {
    char query[FREESOUND_QUERY_MAX + 1];
    bool by_tag;
} search_req_t;

static list_t *search_results = NULL;
static char search_err[64];
static portMUX_TYPE search_mux = portMUX_INITIALIZER_UNLOCKED;

static void search_task(void *pvParameters)
{
    search_req_t *req = (search_req_t *)pvParameters;
    char err[64] = "";
    list_t *list = NULL;
    int n = -1;

    cJSON *arr = freesoundSearchBlocking(req->query, req->by_tag, FREESOUND_UI_RESULTS, err, sizeof(err));
    if (arr != NULL) {
        list = list_create();
        cJSON *o = NULL;
        cJSON_ArrayForEach(o, arr) {
            freesound_result_t *r = calloc(1, sizeof(*r));
            if (r == NULL) break;
            r->id = cJSON_GetObjectItem(o, "id")->valueint;
            r->duration = (float)cJSON_GetObjectItem(o, "duration")->valuedouble;
            snprintf(r->name, sizeof(r->name), "%s", cJSON_GetObjectItem(o, "name")->valuestring);
            snprintf(r->username, sizeof(r->username), "%s", cJSON_GetObjectItem(o, "username")->valuestring);
            if (list_add_element(list, r) == NULL) {
                free(r);
                break;
            }
        }
        n = list != NULL ? list->count : 0;
        cJSON_Delete(arr);
    }

    // hand the results over; drop any the menu never collected
    taskENTER_CRITICAL(&search_mux);
    list_t *old = search_results;
    search_results = list;
    snprintf(search_err, sizeof(search_err), "%s", err);
    taskEXIT_CRITICAL(&search_mux);
    if (old != NULL) list_free(old);

    send_ui(EV_FREESND_SEARCH_DONE, n);
    free(req);
    ESP_LOGI(TAG, "Search task: %u bytes of its stack never used", (unsigned)uxTaskGetStackHighWaterMark(NULL));
    vTaskDelete(NULL);
}

void freesoundStartSearch(const char *query, bool by_tag)
{
    search_req_t *req = calloc(1, sizeof(search_req_t));
    if (req != NULL) {
        snprintf(req->query, sizeof(req->query), "%s", query ? query : "");
        req->by_tag = by_tag;
        if (xTaskCreatePinnedToCore(&search_task, "fs_search", SEARCH_STACK, req, 5, NULL, 0) == pdPASS)
            return;
        free(req);
    }
    taskENTER_CRITICAL(&search_mux);
    snprintf(search_err, sizeof(search_err), "out of memory");
    taskEXIT_CRITICAL(&search_mux);
    send_ui(EV_FREESND_SEARCH_DONE, -1);
}

list_t *freesoundTakeSearchResults(void)
{
    taskENTER_CRITICAL(&search_mux);
    list_t *l = search_results;
    search_results = NULL;
    taskEXIT_CRITICAL(&search_mux);
    return l;
}

const char *freesoundSearchError(void)
{
    return search_err;
}

/* ---------------------------------------------------------------------------------------
 * setup
 * ------------------------------------------------------------------------------------ */

static void init_token(void)
{
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *val = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "settings"), "apikey");
    if (cJSON_IsString(val)) {
        freesoundSetToken(val->valuestring);
    } else {
        ESP_LOGE(TAG, "No API key in config");
    }
    cJSON_Delete(root);
}

void freesoundInit(QueueHandle_t queueui)
{
    ui_ev_queue = queueui;
    init_token();
}

// "myapikey" is what a new CONFIG.JSN holds (fileio.c)
bool freesoundHasToken(void) { return freesound_token[0] != 0 && strcmp(freesound_token, "myapikey") != 0; }
int freesoundLastStatus(void) { return last_status; }

void freesoundSetToken(const char *token)
{
    memset(freesound_token, 0, sizeof(freesound_token));
    if (token == NULL) return;
    if (strlen(token) >= sizeof(freesound_token)) {
        ESP_LOGE(TAG, "API key too long (max %d characters)", (int)sizeof(freesound_token) - 1);
        return;
    }
    strcpy(freesound_token, token);
}
