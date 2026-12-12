#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "wifi.h"
#include "cJSON.h"
#include "mp3.h"
#include "fileio.h"
#include "ui_events.h"
#include "list.h"
#include "esp_vfs_fat.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "freesound.h"
#include <stdint.h>

static QueueHandle_t ui_ev_queue = NULL;
static char freesound_token[48];

static int print_list_elements(list_item_t* it){
    printf("%s\n", (char*)it->value);
    return 0;
}

static int if_element(list_item_t* it, void* ptr){
    int res = strcmp((char*)it->value, (char*)ptr);
    if(res==0) return 1;
    return 0;
}
/*
static int tag_callback(request_t *req, char *data, int len)
{
    req_list_t *found = req->response->header;
    static int rcv = 0, sz = 0;
    static list_t *tag_list = NULL;
    static int progress = 0;
    ui_ev_ts_t ev;
    
    while(found->next != NULL) {
        found = found->next;
        if(!strcmp((char*)found->key, "Content-Length")){
            //ESP_LOGI("rcv","Response header %s:%s", (char*)found->key, (char*)found->value);
            sz = atoi((char*)found->value);
            if(rcv == 0){
                progress = 0;
                rcv = sz;
                if(tag_list != NULL) list_free(tag_list);
                tag_list = list_create();
            }
            break;
        }
    }
    if(rcv > 0){
        rcv -= len;
        char *p1 = data;
        do{
            p1 = strstr(p1, "<a href=\"/browse/tags/");
            if(p1!=NULL){
                p1 += 22;
                char *p2 = strchr(p1, '/');
                if(p2!=NULL){
                    int len = p2 - p1;
                    char *buf = calloc(len + 1, 1);
                    memcpy(buf, p1, len);
                    //printf("%s\n", buf);
                    //free(buf);
                    list_add_element_if(tag_list, if_element, (void*)buf);
                    p1 = p2;
                }
            }
        }while(p1!=NULL);
        progress = (sz - rcv) * 100 / sz;
        ev.event = EV_PROGRESS_UPDATE;
        ev.event_data = (void*)progress;
        xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);
    } 
    //ESP_LOGI("rcv", "rcv %d", rcv);
    
    if(rcv == 0){
        ev.event = EV_FREESND_TAGLIST;
        ev.event_data = (void*)tag_list;
        xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);
    } 
    
    return 0;
}

static void tag_request(void *pvParameters)
{
    const char *path = (const char*) pvParameters;
    char url[1024];
    sprintf(url, "https://freesound.org/browse/tags/%s", path);
    request_t *req;
    wifiWaitForConnected();
    req = req_new(url); 
    req_setopt(req, REQ_SET_METHOD, "GET");
    req_setopt(req, REQ_FUNC_DOWNLOAD_CB, tag_callback);
    
    req_perform(req);
    
    req_clean(req);
    
    vTaskDelete(NULL);
}

static int mp3_callback(request_t *req, char *data, int len)
{
    req_list_t *found = req->response->header;
    static int rcv = 0, progress = 0, sz = 0, oldProgress = 0;
    ui_ev_ts_t ev;

    while(found->next != NULL) {
        found = found->next;
        if(!strcmp((char*)found->key, "Content-Length")){
            //ESP_LOGI("MP3","Response header %s:%s", (char*)found->key, (char*)found->value);
            sz = atoi((char*)found->value);
            if(rcv == 0){
                ESP_LOGI("MP3","File size %d", sz);
                rcv = sz;
                progress = 0;
                //initMP3Engine();
            }
            break;
        }
    }
     
    if(rcv > 0){
        //ESP_LOGI("MP3","Remaining bytes %d", rcv);
        rcv -= len;
        //decodeMP3((unsigned char*)data, len, _mp3_file);
        progress = (sz - rcv) * 100 / sz;
        ev.event = EV_PROGRESS_UPDATE;
        ev.event_data = (void*)progress;
        if(oldProgress != progress)
            xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);
        oldProgress = progress;
        UINT bw;
        f_write(&_mp3_file, data, len, &bw);
    } 

    if(rcv == 0){
        f_close(&_mp3_file);
        ESP_LOGI("MP3","Completed");
        //freeMP3Engine();
        ev.event = EV_FREESND_MP3_COMPLETE;
        ev.event_data = NULL;
        xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);    
    }
        
    return 0;
}


int instance_callback(request_t *req, char *data, int len)
{
    req_list_t *found = req->response->header;
    static int rcv = 0;
    static char *buf = NULL, *pbuf = NULL;
    ui_ev_ts_t ev;

    while(found->next != NULL) {
        found = found->next;
        //  ESP_LOGW("HEADER", "%s:%s", (char*)found->key, (char*)found->value);
        if(!strcmp((char*)found->key, "Content-Length")){
            //ESP_LOGI("FREESOUND","Response header %s:%s", (char*)found->key, (char*)found->value);
            int sz = atoi((char*)found->value);
            if(rcv == 0){
                rcv = sz;
                buf = (char*)malloc(sz+1);
                pbuf = buf;
            }
            break;
        }
    }
  
    if(rcv > 0){
        rcv -= len;
        memcpy(pbuf, data, len);
        pbuf += len;
    } 
    //ESP_LOGI("FREESOUND","rcv %d", rcv);
    
    if(rcv == 0){
        (*pbuf) = '\0';
        //ESP_LOGW("FREESOUND","%s", buf);
        char fnamebuf[64];
        cJSON *root = cJSON_Parse(buf);
        // test is file exists at all at freesound, if not leave
        if(cJSON_GetObjectItem(root,"detail") != NULL){
            if(!strcmp(cJSON_GetObjectItem(root,"detail")->valuestring, "Not found.")){
                cJSON_Delete(root);
                free(buf);
                ev.event = EV_FREESND_NOT_FOUND;
                ev.event_data = NULL;
                xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);    
                return 0;
            };
        }
        // otherwise acquire preview for decoding
        cJSON *previews = cJSON_GetObjectItem(root,"previews");
        int id = cJSON_GetObjectItem(root, "id")->valueint;
        char* mp3_url = cJSON_GetObjectItem(previews,"preview-hq-mp3")->valuestring;
        snprintf(fnamebuf, 64, "/pool/%d.mp3", id);
        ESP_LOGI("ID","mp3 URL is: %s, fname: %s", mp3_url, fnamebuf);
        FRESULT fr;
        fr = f_open(&_mp3_file, fnamebuf, FA_CREATE_ALWAYS | FA_WRITE);
        snprintf(fnamebuf, 64, "/sdcard/pool/%d.jsn", id);
        writeJSONFile(fnamebuf, buf);
        if(fr == 0){
            request_t *req;
            req = req_new(mp3_url); 
            req_setopt(req, REQ_SET_METHOD, "GET");
            req_setopt(req, REQ_FUNC_DOWNLOAD_CB, mp3_callback);
            int status = req_perform(req);
            req_clean(req);
        }else{
            ESP_LOGE("ID","Could not write file %s", fnamebuf);
        }

        cJSON_Delete(root);
        free(buf);
        
    } 
    return 0;
}

int search_callback(request_t *req, char *data, int len)
{
    req_list_t *found = req->response->header;
    static int rcv = 0;
    static char *buf = NULL, *pbuf = NULL;
    while(found->next != NULL) {
        found = found->next;
        if(!strcmp((char*)found->key, "Content-Length")){
            //ESP_LOGI("FREESOUND","Response header %s:%s", (char*)found->key, (char*)found->value);
            int sz = atoi((char*)found->value);
            if(rcv == 0){
                rcv = sz;
                buf = (char*)malloc(sz+1);
                pbuf = buf;
            }
            break;
        }
    }
    
    
    if(rcv > 0){
        rcv -= len;
        memcpy(pbuf, data, len);
        pbuf += len;
    } 
    //ESP_LOGI("FREESOUND","rcv %d", rcv);
    
    if(rcv == 0){
        (*pbuf) = '\0';
        ESP_LOGW("FREESOUND","%s", buf);

        cJSON *root = cJSON_Parse(buf);
        cJSON *previews = cJSON_GetObjectItem(root,"previews");
        char* mp3_url = cJSON_GetObjectItem(previews,"preview-hq-mp3")->valuestring;
        ESP_LOGI("FREESOUND","mp3 URL is: %s", mp3_url);
        request_t *req;
        req = req_new(mp3_url); 
        req_setopt(req, REQ_SET_METHOD, "GET");
        req_setopt(req, REQ_FUNC_DOWNLOAD_CB, mp3_callback);
        int status = req_perform(req);
        req_clean(req);
        cJSON_Delete(root);
        free(buf);

    } 
    return 0;
}
*/

/*
static void search_request(void *pvParameters)
{
    const char *query = (const char*) pvParameters;
    char url[1024];
    ESP_LOGW("search", "%s", query);
    sprintf(url, "https://freesound.org/apiv2/search/text/?token=%s&filter=tag:%s", freesound_token, query);
    request_t *req;
    wifiWaitForConnected();
    req = req_new(url); 
    req_setopt(req, REQ_SET_METHOD, "GET");
    req_setopt(req, REQ_FUNC_DOWNLOAD_CB, search_callback);
    
    req_perform(req);
    
    req_clean(req);
    
    vTaskDelete(NULL);
}
*/
// how long a download request waits for WiFi before reporting failure
#define FREESOUND_WIFI_WAIT_MS 15000

static void instance_request(void *pvParameters)
{
    const char *id = (const char*) pvParameters;
    char url[256];
    char fnamebuf[64];
    ui_ev_ts_t ev = { .event = EV_FREESND_NOT_FOUND, .event_data = NULL }; // result unless we succeed
    FIL _mp3_file;
    bool file_open = false;
    cJSON *root = NULL;
    char *buffer = NULL;
    esp_err_t err;
    int status;
    int i_id = 0;

    snprintf(url, sizeof(url), "https://freesound.org/apiv2/sounds/%s/?token=%s", id, freesound_token);
    ESP_LOGI("FREESOUND", "Requesting sound %s", id); // don't log the URL: it carries the API token
    esp_http_client_handle_t client = NULL;
    int64_t t_start = esp_timer_get_time();
    // don't hang the download screen forever when there is no network
    if (!wifiWaitForConnectedTimeout(FREESOUND_WIFI_WAIT_MS)) {
        ESP_LOGE("FREESOUND", "WiFi not connected after %d s, giving up", FREESOUND_WIFI_WAIT_MS / 1000);
        goto done;
    }

    esp_http_client_config_t config = {
            .url = url,
            .method = HTTP_METHOD_GET,
            .crt_bundle_attach = esp_crt_bundle_attach, // verify the server certificate
            // IDF v5 counts the whole TLS handshake against this timeout (v4.1 only the TCP
            // connect); with the audio tasks busy the handshake can take well over the 5 s default
            .timeout_ms = 20000,
    };
    t_start = esp_timer_get_time();
    client = esp_http_client_init(&config);
    if(client == NULL) goto done;

    if ((err = esp_http_client_open(client, 0)) != ESP_OK) {
        ESP_LOGE("FREESOUND", "Connecting to freesound.org for sound info failed after %lld ms: %s",
                 (esp_timer_get_time() - t_start) / 1000, esp_err_to_name(err));
        goto done;
    }
    ESP_LOGI("FREESOUND", "Connected to freesound.org in %lld ms", (esp_timer_get_time() - t_start) / 1000);

    int64_t content_length = esp_http_client_fetch_headers(client);
    status = esp_http_client_get_status_code(client);
    // the sound info is a small JSON document; refuse chunked/unknown or absurd lengths
    if (content_length <= 0 || content_length > 64 * 1024) {
        ESP_LOGE("FREESOUND", "Unexpected info response (HTTP %d, length %lld)", status, content_length);
        goto done;
    }
    buffer = heap_caps_malloc(content_length + 1 < 512 ? 512 : content_length + 1, MALLOC_CAP_SPIRAM);
    if (buffer == NULL) goto done;

    int64_t total_read_len = 0;
    while (total_read_len < content_length) {
        int to_read = content_length - total_read_len > 512 ? 512 : (int)(content_length - total_read_len);
        int read_len = esp_http_client_read(client, &buffer[total_read_len], to_read);
        if (read_len <= 0) goto done;
        total_read_len += read_len;
    }
    buffer[content_length] = 0;
    esp_http_client_close(client);

    root = cJSON_Parse(buffer);
    if (status != 200 || root == NULL) {
        // e.g. 404 {"detail":"Not found."} or 401 for an invalid API key
        cJSON *detail = cJSON_GetObjectItem(root, "detail");
        ESP_LOGE("FREESOUND", "Sound info request failed (HTTP %d): %s", status,
                 cJSON_IsString(detail) ? detail->valuestring : "no details");
        goto done;
    }

    cJSON *id_obj = cJSON_GetObjectItem(root, "id");
    cJSON *mp3_obj = cJSON_GetObjectItem(cJSON_GetObjectItem(root, "previews"), "preview-hq-mp3");
    if (!cJSON_IsNumber(id_obj) || !cJSON_IsString(mp3_obj)) {
        ESP_LOGE("FREESOUND", "Sound info lacks id or preview URL");
        goto done;
    }
    i_id = id_obj->valueint;
    const char *mp3_url = mp3_obj->valuestring;

    snprintf(fnamebuf, sizeof(fnamebuf), "/pool/%d.mp3", i_id);
    ESP_LOGI("FREESOUND", "mp3 URL is: %s, fname: %s", mp3_url, fnamebuf);
    FRESULT fr = f_open(&_mp3_file, fnamebuf, FA_CREATE_ALWAYS | FA_WRITE);
    if (fr != FR_OK) {
        ESP_LOGE("FREESOUND", "Could not create %s (%d)", fnamebuf, fr);
        goto done;
    }
    file_open = true;

    // fetch the preview
    esp_http_client_set_url(client, mp3_url);
    t_start = esp_timer_get_time();
    if ((err = esp_http_client_open(client, 0)) != ESP_OK) {
        ESP_LOGE("FREESOUND", "Connecting for the mp3 preview failed after %lld ms: %s",
                 (esp_timer_get_time() - t_start) / 1000, esp_err_to_name(err));
        goto done;
    }
    ESP_LOGI("FREESOUND", "Connected for the mp3 preview in %lld ms, downloading", (esp_timer_get_time() - t_start) / 1000);
    content_length = esp_http_client_fetch_headers(client);
    status = esp_http_client_get_status_code(client);
    if (status != 200 || content_length <= 0) {
        ESP_LOGE("FREESOUND", "Preview download failed (HTTP %d, length %lld)", status, content_length);
        goto done;
    }

    int progress = 0, oldProgress = 0;
    total_read_len = 0;
    while (total_read_len < content_length) {
        int to_read = content_length - total_read_len > 512 ? 512 : (int)(content_length - total_read_len);
        int read_len = esp_http_client_read(client, buffer, to_read);
        if (read_len <= 0) {
            ESP_LOGE("FREESOUND", "Error reading freesound data!");
            goto done;
        }
        UINT bw;
        if (f_write(&_mp3_file, buffer, read_len, &bw) != FR_OK || bw != (UINT)read_len) {
            ESP_LOGE("FREESOUND", "Writing %s failed (SD card full?)", fnamebuf);
            goto done;
        }
        total_read_len += read_len;
        progress = (int)(total_read_len * 100 / content_length);
        if (oldProgress != progress) {
            ui_ev_ts_t pev = { .event = EV_PROGRESS_UPDATE, .event_data = (void*)progress };
            xQueueSend(ui_ev_queue, &pev, portMAX_DELAY);
        }
        oldProgress = progress;
    }

    f_close(&_mp3_file);
    file_open = false;
    // keep the sound's metadata next to it, only once the preview is complete
    snprintf(fnamebuf, sizeof(fnamebuf), "/sdcard/pool/%d.jsn", i_id);
    writeJSONObject(fnamebuf, root);
    ESP_LOGI("FREESOUND", "Completed");
    ev.event = EV_FREESND_MP3_COMPLETE;

done:
    if (file_open) {
        // don't leave a truncated mp3 in the pool
        f_close(&_mp3_file);
        snprintf(fnamebuf, sizeof(fnamebuf), "/pool/%d.mp3", i_id);
        f_unlink(fnamebuf);
    }
    if (client != NULL) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
    }
    cJSON_Delete(root);
    heap_caps_free(buffer);
    xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);
    vTaskDelete(NULL);
}

static void init_token(){
    cJSON* root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *val = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "settings"), "apikey");
    if(cJSON_IsString(val)){
        freesoundSetToken(val->valuestring);
    }else{
        ESP_LOGE("FREESOUND", "No API key in config");
    }
    cJSON_Delete(root);
}

void freesoundGetTags(const char *path){
    void *params = (void*) path;
    //xTaskCreatePinnedToCore(&tag_request, "tag_request", 8192, params, 5, NULL, 0);
}

void freesoundSearch(const char *query){
    void *params = (void*) query;
    //xTaskCreatePinnedToCore(&search_request, "search_request", 8192, params, 5, NULL, 0);
}


void freesoundGetInstance(const char *id){
    void *params = (void*) id;
    
    xTaskCreatePinnedToCore(&instance_request, "instance_request", 8192*2, params, 5, NULL, 0);
}


void freesoundInit(QueueHandle_t queueui){
    ui_ev_queue = queueui;
    init_token();
}

void freesoundSetToken(const char *token){
    memset(freesound_token, 0, sizeof(freesound_token));
    if(token == NULL) return;
    if(strlen(token) >= sizeof(freesound_token)){
        ESP_LOGE("FREESOUND", "API key too long (max %d characters)", (int)sizeof(freesound_token) - 1);
        return;
    }
    strcpy(freesound_token, token);
}