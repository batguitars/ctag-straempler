#include "rest-api.h"
#include "index.html.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include <esp_http_server.h>
#include "ui_events.h"
#include "string_tools.h"
#include "fileio.h"

static const char *TAG="REST-API";
static httpd_handle_t server = NULL;
static QueueHandle_t ui_ev_queue = NULL;

// increasing max header size in make menuconfig to 2048

static esp_err_t http_404_error_handler(httpd_req_t *req, httpd_err_code_t err){
    /* For any other URI send 404 and close socket */
    httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Error 404 not found!");
    return ESP_FAIL;
}

// Longest name for an uploaded sample (FatFS has long file names enabled). The player's
// path buffer (audio_types.h fname) must hold "/USR/" + name + ".RAW".
#define USR_NAME_MAX 64

// Builds a safe file base name from an untrusted header value: only [A-Za-z0-9_-] are
// kept (spaces become '_'), so the name can't contain path separators or "..", and it is
// truncated to USR_NAME_MAX. Returns the length of the result (0 = unusable).
static int sanitizeFileName(const char *in, char *out, size_t out_sz){
    size_t n = 0;
    for(; *in != '\0' && n + 1 < out_sz && n < USR_NAME_MAX; in++){
        char c = *in;
        if(c == ' ') c = '_';
        if((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'){
            out[n++] = c;
        }
    }
    out[n] = '\0';
    return n;
}

// Reads an optional request header into a newly allocated, cleaned string ("" if absent).
static char* getHeaderString(httpd_req_t *req, const char *field){
    size_t len = httpd_req_get_hdr_value_len(req, field) + 1;
    char *buf = calloc(len, 1);
    if(buf == NULL) return NULL;
    if(len > 1 && httpd_req_get_hdr_value_str(req, field, buf, len) == ESP_OK){
        cleanString(buf);
    }else{
        buf[0] = '\0';
    }
    return buf;
}

static esp_err_t drop_sample_put_handler(httpd_req_t *req){
    int ret, remaining, total = 0, timeouts = 0;
    const int content_len = req->content_len;
    char *buf, *hdr;
    FIL raw_file;
    UINT bw;
    FRESULT fr;
    ui_ev_ts_t ev;
    char base_name[USR_NAME_MAX + 1];
    char file_name[USR_NAME_MAX + 16];
    char file_name_jsn[USR_NAME_MAX + 24];
    cJSON *root;

    ESP_LOGI(TAG, "Incoming put request, data length %d", content_len);

    if(content_len <= 0){
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Empty upload");
        return ESP_FAIL;
    }

    hdr = getHeaderString(req, "Name");
    if(hdr == NULL || sanitizeFileName(hdr, base_name, sizeof(base_name)) == 0){
        ESP_LOGE(TAG, "Error: Could not derive file name from http header!");
        free(hdr);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing or invalid Name header");
        return ESP_FAIL;
    }
    free(hdr);
    snprintf(file_name, sizeof(file_name), "/usr/%s.RAW", base_name);           // FatFS path
    snprintf(file_name_jsn, sizeof(file_name_jsn), "/sdcard/usr/%s.JSN", base_name); // VFS path

    root = cJSON_CreateObject();
    char jname[USR_NAME_MAX + 5];
    snprintf(jname, sizeof(jname), "%s.raw", base_name);
    cJSON_AddStringToObject(root, "name", jname);
    cJSON_AddStringToObject(root, "id", base_name);
    hdr = getHeaderString(req, "Description");
    cJSON_AddStringToObject(root, "description", hdr ? hdr : "");
    free(hdr);
    hdr = getHeaderString(req, "Tags");
    cJSON_AddStringToObject(root, "tags_s", hdr ? hdr : "");
    free(hdr);

    buf = (char*) malloc(4096);
    if(buf == NULL){
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }

    fr = f_open(&raw_file, file_name, FA_CREATE_ALWAYS | FA_WRITE);
    if(fr != FR_OK){
        ESP_LOGE(TAG, "Could not create %s (%d)", file_name, fr);
        free(buf);
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not create file");
        return ESP_FAIL;
    }

    remaining = content_len;
    while (remaining > 0) {
        /* Read the data for the request */
        if ((ret = httpd_req_recv(req, buf, MIN(remaining, 4096))) <= 0) {
            if (ret == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 10) {
                ESP_LOGW(TAG, "Socket Timeout, retrying");
                continue;
            }
            ESP_LOGE(TAG, "Receiving data file error!");
            f_close(&raw_file);
            f_unlink(file_name);
            free(buf);
            cJSON_Delete(root);
            return ESP_FAIL;
        }
        timeouts = 0;
        total += ret;
        remaining -= ret;

        if(f_write(&raw_file, buf, ret, &bw) != FR_OK || bw != (UINT)ret){
            ESP_LOGE(TAG, "Writing %s failed (SD card full?)", file_name);
            f_close(&raw_file);
            f_unlink(file_name);
            free(buf);
            cJSON_Delete(root);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Write failed");
            return ESP_FAIL;
        }

        ev.event = EV_DECODING_PROGRESS;
        ev.event_data = (void*)(int)(((int64_t)total * 100) / content_len);
        xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);
    }

    // the player reads 32 bit stereo frames: pad the end of the file to a 4 byte boundary
    int pad = (4 - (content_len % 4)) % 4;
    if(pad != 0){
        ESP_LOGW(TAG, "File size not on mod 4 boundary, appending %d zeros!", pad);
        const char zeros[3] = {0};
        f_write(&raw_file, zeros, pad, &bw);
    }
    f_close(&raw_file);
    free(buf);

    // these fields may be populated with user values in future
    cJSON_AddStringToObject(root, "username", "myself");
    cJSON_AddStringToObject(root, "url", "local");
    cJSON_AddStringToObject(root, "license", "own license");
    writeJSONObject(file_name_jsn, root);
    cJSON_Delete(root);

    // End response
    httpd_resp_send(req, NULL, 0);

    ev.event = EV_DECODING_DONE;
    xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);
    return ESP_OK;
}

httpd_uri_t drop_sample = {
    .uri       = "/drop_sample",
    .method    = HTTP_PUT,
    .handler   = drop_sample_put_handler,
    .user_ctx  = NULL
};

static esp_err_t landing_handler_off(httpd_req_t *req){
    /* send landing page*/
    httpd_resp_send(req, "Set your Straempler to user receive mode!", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t landing_handler_on(httpd_req_t *req){
    /* send landing page*/
    httpd_resp_send(req, index_html, index_html_len);
    return ESP_OK;
}

httpd_uri_t landing_off = {
    .uri       = "/",
    .method    = HTTP_GET,
    .handler   = landing_handler_off,
    .user_ctx  = NULL
};

httpd_uri_t landing_on = {
    .uri       = "/",
    .method    = HTTP_GET,
    .handler   = landing_handler_on,
    .user_ctx  = NULL
};

static httpd_handle_t start_webserver(void){
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 4096*2;
    config.core_id = 0;
    config.task_priority = 5;

    // Start the httpd server
    ESP_LOGI(TAG, "Starting server on port: '%d', prio %d", config.server_port, config.task_priority);
    if (httpd_start(&server, &config) == ESP_OK) {
        // Set URI handlers
        ESP_LOGI(TAG, "Registering URI handlers");
        httpd_register_uri_handler(server, &landing_off);
        //httpd_register_uri_handler(server, &drop_sample);
        httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, http_404_error_handler);
        return server;
    }

    ESP_LOGI(TAG, "Error starting server!");
    return NULL;
}

void startRestAPI(QueueHandle_t queueui){
    ui_ev_queue = queueui;
    start_webserver();
}

void setRestAPIUserReceiveOn(){
    httpd_unregister_uri(server, "/");
    httpd_register_uri_handler(server, &drop_sample);
    httpd_register_uri_handler(server, &landing_on);
}

void setRestAPIUserReceiveOff(){
    httpd_unregister_uri(server, "/");
    httpd_unregister_uri(server, "/drop_sample");
    httpd_register_uri_handler(server, &landing_off);
}

void stopRestAPI(){
    httpd_stop(server);
}