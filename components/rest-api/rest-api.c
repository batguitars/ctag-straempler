#include "rest-api.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include <esp_http_server.h>
#include "ui_events.h"
#include "string_tools.h"
#include "fileio.h"
#include "close_file.h"
#include "list.h"
#include "freesound.h"
#include "cJSON.h"
#include "wifi.h"
#include "sysinfo.h"
#include "worm.h"
#include "audio.h"
#include "tape_deck.h"
#include "strampler_version.h"

static const char *TAG="REST-API";

// at each 4 KB moved: a WORM that sounds is rendered on this core, below WiFi, and a sample needs the card.
// They get 10 to 20 ms. A tape that runs low (four tracks, a take and two fast samples are about what the card gives)
// gets up to 0.3 s: the page is slow then, but it does not hang
static void sound_first(void){
    if(worm_net_busy() || audioSamplePlaying()) vTaskDelay(2);
    for(int i = 0; i < 15 && deck_runs_low(); i++) vTaskDelay(2);
}

// Uploads and WAV downloads need the card as much as the samples do: refused while one plays. One under way
// waits until it has stopped, PLAY_WAIT_MS in all (the server does nothing else meanwhile), then it is given up
#define PLAYING_MSG "The module is playing. Try again when it has stopped"
#define PLAY_WAIT_MS 20000
static bool wait_for_quiet(int *left_ms){
    while(audioSamplePlaying()){
        if(*left_ms <= 0) return false;
        vTaskDelay(pdMS_TO_TICKS(100));
        *left_ms -= 100;
    }
    return true;
}
static esp_err_t send_error_json(httpd_req_t *req, const char *status, const char *msg);

// The page and long lists, status, type and headers set: in pieces of two packets, for the same reason. In one go
// the page (41 KB, not compressed then) kept WiFi busy for longer than two WORMs are rendered ahead (8.7 ms)
#define PIECE 2800
static esp_err_t send_gently(httpd_req_t *req, const char *text, size_t left){
    if(left <= PIECE){
        worm_net_busy();
        return httpd_resp_send(req, text, left);
    }
    esp_err_t err = ESP_OK;
    for(size_t n; err == ESP_OK && left > 0; text += n, left -= n){
        n = MIN(left, PIECE);
        sound_first();
        err = httpd_resp_send_chunk(req, text, n);
    }
    return err == ESP_OK ? httpd_resp_send_chunk(req, NULL, 0) : ESP_FAIL;
}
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
#define UPLOAD_MAX_SLICES 32    // slice markers in an upload or a download (wave.h WAVE_MAX_SLICES)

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

// Uploads are accepted at any time. The User screen (Sample > User) shows their progress;
// elsewhere the menu shows it in the top bar via restAPIGetUploadStatus().
static volatile bool receive_mode = false;
static volatile int upload_state = UPLOAD_IDLE, upload_progress = 0;

void restAPIGetUploadStatus(int *state, int *progress){
    *state = upload_state;
    *progress = upload_progress;
}

// The optional "Slices" header of an upload: slice markers in frames, comma separated (the
// web page sends a WAV's cue points). Stored as the JSN's "edit" (as Rec > Edit does);
// out-of-range or unordered values are dropped, at most 32 (wave.h WAVE_MAX_SLICES).
static int parseSlices(httpd_req_t *req, uint32_t frames, uint32_t *out){
    size_t len = httpd_req_get_hdr_value_len(req, "Slices");
    if(len == 0 || len > 1024) return 0;
    char *buf = malloc(len + 1);
    if(buf == NULL) return 0;
    int n = 0;
    if(httpd_req_get_hdr_value_str(req, "Slices", buf, len + 1) == ESP_OK){
        char *p = buf;
        while(*p && n < UPLOAD_MAX_SLICES){
            char *end;
            unsigned long v = strtoul(p, &end, 10);
            if(end == p) break;
            if(v > 0 && v < frames && (n == 0 || v > out[n - 1])) out[n++] = (uint32_t)v;
            p = end;
            while(*p == ',' || *p == ' ') p++;
        }
    }
    free(buf);
    return n;
}

// An upload is complete (in <name>.UPL): it takes the place of the sound of that name
static bool upload_put_in_place(const char *part, const char *raw, const char *base_name){
    char pks[USR_NAME_MAX + 16], vpart[USR_NAME_MAX + 24], vraw[USR_NAME_MAX + 24];
    snprintf(pks, sizeof(pks), "/usr/%s.PKS", base_name);
    f_unlink(pks);      // the old sound's waveform: made again when it is needed
    snprintf(vpart, sizeof(vpart), "/sdcard%s", part);
    snprintf(vraw, sizeof(vraw), "/sdcard%s", raw);
    return putFileInPlace(vpart, vraw);
}

static esp_err_t drop_sample_receive(httpd_req_t *req){
    int ret, remaining, total = 0, timeouts = 0;
    const int content_len = req->content_len;
    char *buf, *hdr;
    FIL *raw_file;      // on the heap: its 4 KB sector buffer is too much for the server task's stack
    UINT bw;
    FRESULT fr;
    ui_ev_ts_t ev;
    char base_name[USR_NAME_MAX + 1];
    char file_name[USR_NAME_MAX + 16], part_name[USR_NAME_MAX + 16];
    char file_name_jsn[USR_NAME_MAX + 24];
    cJSON *root;

    ESP_LOGI(TAG, "Incoming put request, data length %d", content_len);

    if(content_len <= 0){
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Empty upload");
        return ESP_FAIL;
    }
    if(audioSamplePlaying()){
        send_error_json(req, "409 Conflict", PLAYING_MSG);
        return ESP_FAIL;        // (closes the connection: the data is not read)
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
    // the data goes to a file of its own first, so that a broken-off upload leaves the sound
    // of that name alone
    snprintf(part_name, sizeof(part_name), "/usr/%s" UPLOAD_PART_EXT, base_name);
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
    raw_file = heap_caps_malloc(sizeof(FIL), MALLOC_CAP_DMA);
    if(buf == NULL || raw_file == NULL){
        free(buf);
        heap_caps_free(raw_file);
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }

    // a sound that a voice has open cannot be replaced: say so before the data comes
    fr = f_open(raw_file, file_name, FA_OPEN_EXISTING | FA_WRITE);
    if(fr == FR_OK) fr = close_file(raw_file);
    if(fr == FR_OK || fr == FR_NO_FILE) fr = f_open(raw_file, part_name, FA_CREATE_ALWAYS | FA_WRITE);
    if(fr != FR_OK){
        ESP_LOGE(TAG, "Could not create %s (%d)", file_name, fr);
        free(buf);
        heap_caps_free(raw_file);
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not create file");
        return ESP_FAIL;
    }

    remaining = content_len;
    int wait_ms = PLAY_WAIT_MS;
    while (remaining > 0) {
        /* Read the data for the request */
        sound_first();
        if(!wait_for_quiet(&wait_ms)){
            ESP_LOGW(TAG, "Upload given up: the module plays");
            close_file(raw_file);
            f_unlink(part_name);
            free(buf);
            heap_caps_free(raw_file);
            cJSON_Delete(root);
            send_error_json(req, "409 Conflict", PLAYING_MSG);
            return ESP_FAIL;
        }
        if ((ret = httpd_req_recv(req, buf, MIN(remaining, 4096))) <= 0) {
            if (ret == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 10) {
                ESP_LOGW(TAG, "Socket Timeout, retrying");
                continue;
            }
            ESP_LOGE(TAG, "Receiving data file error!");
            close_file(raw_file);
            f_unlink(part_name);
            free(buf);
            heap_caps_free(raw_file);
            cJSON_Delete(root);
            return ESP_FAIL;
        }
        timeouts = 0;
        total += ret;
        remaining -= ret;

        if(f_write(raw_file, buf, ret, &bw) != FR_OK || bw != (UINT)ret){
            ESP_LOGE(TAG, "Writing %s failed (SD card full?)", part_name);
            close_file(raw_file);
            f_unlink(part_name);
            free(buf);
            heap_caps_free(raw_file);
            cJSON_Delete(root);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Write failed");
            return ESP_FAIL;
        }

        upload_progress = (int)(((int64_t)total * 100) / content_len);
        // only the User screen expects these events (other screens use them for mp3 decoding)
        if(receive_mode){
            ev.event = EV_DECODING_PROGRESS;
            ev.event_data = (void*)upload_progress;
            xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);
        }
    }

    // the player reads 32 bit stereo frames: pad the end of the file to a 4 byte boundary
    bool ok = true;
    int pad = (4 - (content_len % 4)) % 4;
    if(pad != 0){
        ESP_LOGW(TAG, "File size not on mod 4 boundary, appending %d zeros!", pad);
        const char zeros[3] = {0};
        ok = f_write(raw_file, zeros, pad, &bw) == FR_OK && bw == (UINT)pad;
    }
    if(close_file(raw_file) != FR_OK) ok = false;      // (the last of the data is written here)
    if(ok) ok = upload_put_in_place(part_name, file_name, base_name);
    free(buf);
    heap_caps_free(raw_file);
    if(!ok){
        ESP_LOGE(TAG, "Could not finish %s (SD card full?)", file_name);
        f_unlink(part_name);
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Write failed");
        return ESP_FAIL;
    }

    {
        uint32_t frames = (uint32_t)(content_len + pad) / 4, slices[UPLOAD_MAX_SLICES];
        int n = parseSlices(req, frames, slices);
        if(n > 0){
            cJSON *e = cJSON_CreateObject();
            cJSON_AddNumberToObject(e, "start", 0);
            cJSON_AddNumberToObject(e, "end", frames);
            cJSON *a = cJSON_AddArrayToObject(e, "slices");
            for(int i = 0; i < n; i++) cJSON_AddItemToArray(a, cJSON_CreateNumber(slices[i]));
            cJSON_AddItemToObject(root, "edit", e);
            ESP_LOGI(TAG, "Upload with %d slice marker(s)", n);
        }
    }
    // these fields may be populated with user values in future
    cJSON_AddStringToObject(root, "username", "myself");
    cJSON_AddStringToObject(root, "url", "local");
    cJSON_AddStringToObject(root, "license", "own license");
    ok = writeJSONObject(file_name_jsn, root);      // (its slices are in there)
    cJSON_Delete(root);

    // End response
    if(ok) httpd_resp_send(req, NULL, 0);
    else httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "The sound is saved, its description is not (SD card full?)");

    ESP_LOGI(TAG, "Saved upload as %s", file_name);
    if(receive_mode){
        ev.event = EV_DECODING_DONE;
        ev.event_data = NULL;           // an upload's, not a decoder's (menuProcessEvent)
        xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);
    }
    return ok ? ESP_OK : ESP_FAIL;
}

static esp_err_t drop_sample_put_handler(httpd_req_t *req){
    upload_progress = 0;
    upload_state = UPLOAD_RUNNING;
    esp_err_t err = drop_sample_receive(req);
    upload_state = err == ESP_OK ? UPLOAD_DONE : UPLOAD_FAILED;
    return err;
}

httpd_uri_t drop_sample = {
    .uri       = "/drop_sample",
    .method    = HTTP_PUT,
    .handler   = drop_sample_put_handler,
    .user_ctx  = NULL
};

// the web page, compressed and embedded by components/rest-api/CMakeLists.txt. Sent so to everyone: all browsers
// take it, and WiFi's work for it is a quarter
extern const char page_start[] asm("_binary_index_html_gz_start"), page_end[] asm("_binary_index_html_gz_end");

static esp_err_t send_json(httpd_req_t *req, const char *status, cJSON *obj){
    char *s = cJSON_PrintUnformatted(obj);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = send_gently(req, s ? s : "{}", s ? strlen(s) : 2);
    cJSON_free(s);
    return err;
}

static esp_err_t send_error_json(httpd_req_t *req, const char *status, const char *msg){
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", msg);
    esp_err_t err = send_json(req, status, o);
    cJSON_Delete(o);
    return err;
}

static int hexval(char c){
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// decodes a URL query value in place ('+' and %XX)
static void url_decode(char *s){
    char *o = s;
    for(; *s; s++){
        if(*s == '+'){
            *o++ = ' ';
        }else if(*s == '%' && hexval(s[1]) >= 0 && hexval(s[2]) >= 0){
            *o++ = (char)(hexval(s[1]) * 16 + hexval(s[2]));
            s += 2;
        }else{
            *o++ = *s;
        }
    }
    *o = '\0';
}

// copies decoded query parameter `key` into out; false if missing
static bool get_query_param(httpd_req_t *req, const char *key, char *out, size_t out_sz){
    char query[256];
    size_t len = httpd_req_get_url_query_len(req);
    if(len == 0 || len >= sizeof(query)) return false;
    if(httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) return false;
    if(httpd_query_key_value(query, key, out, out_sz) != ESP_OK) return false;
    url_decode(out);
    return true;
}

static esp_err_t page_handler(httpd_req_t *req){
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    return send_gently(req, page_start, page_end - page_start);
}

// GET /api/state -> {"receive_mode": bool}
static esp_err_t state_handler(httpd_req_t *req){
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "receive_mode", receive_mode);
    esp_err_t err = send_json(req, "200 OK", o);
    cJSON_Delete(o);
    return err;
}

// The first f_getfree after start-up may count the whole FAT (seconds on a large card whose
// free count is not recorded); it is quick from then on. The first time it is done by a task of
// its own, and the page's status line has the card's figures from its next request on.
static volatile enum { CARD_NOT_ASKED, CARD_COUNTING, CARD_COUNTED } card_count;

static void card_count_task(void *arg){
    FATFS *fs;
    DWORD free_cl;
    card_count = f_getfree("", &free_cl, &fs) == FR_OK ? CARD_COUNTED : CARD_NOT_ASKED;
    vTaskDelete(NULL);
}

static bool card_counted(void){
    if(card_count == CARD_NOT_ASKED){
        card_count = CARD_COUNTING;
        if(xTaskCreate(card_count_task, "card_count", 4096, NULL, 2, NULL) != pdPASS) card_count = CARD_NOT_ASKED;
    }
    for(int i = 0; i < 30 && card_count == CARD_COUNTING; i++) vTaskDelay(1);      // (usually done at once)
    return card_count == CARD_COUNTED;
}

// GET /api/info -> {"version", "card_free", "card_size" (bytes; absent when the card cannot be
// read, or while it is being counted: "card_counting"), "card_real" (bytes; only when the card is smaller than its file system), "ip", "ssid", "rssi" (absent while not connected)}: the page's status line
static esp_err_t info_handler(httpd_req_t *req){
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "version", STRAMPLER_FW_VERSION);
    FATFS *fs;
    DWORD free_cl;
    if(card_counted() && f_getfree("", &free_cl, &fs) == FR_OK){
#if FF_MAX_SS != FF_MIN_SS
        double cl = (double)fs->csize * fs->ssize;
#else
        double cl = (double)fs->csize * FF_MAX_SS;
#endif
        cJSON_AddNumberToObject(o, "card_free", free_cl * cl);
        cJSON_AddNumberToObject(o, "card_size", (fs->n_fatent - 2) * cl);
        const uint64_t real = cardTooSmall(fs);
        if(real) cJSON_AddNumberToObject(o, "card_real", real);
    }else if(card_count == CARD_COUNTING) cJSON_AddBoolToObject(o, "card_counting", true);
    cJSON_AddBoolToObject(o, "playing", audioSamplePlaying());      // (no uploads or WAV downloads now)
    char ip[16], ssid[33];
    int rssi;
    if(wifiGetIP(ip, sizeof(ip))) cJSON_AddStringToObject(o, "ip", ip);
    if(sysinfoSSID(ssid, sizeof(ssid))) cJSON_AddStringToObject(o, "ssid", ssid);
    if(sysinfoRSSI(&rssi)) cJSON_AddNumberToObject(o, "rssi", rssi);
    esp_err_t err = send_json(req, "200 OK", o);
    cJSON_Delete(o);
    return err;
}

// GET /api/freesound/search?q=<text>&tag=0|1 -> {"results":[{id,name,username,duration,preview}]}
static esp_err_t fs_search_handler(httpd_req_t *req){
    char q[FREESOUND_QUERY_MAX * 3 + 1], tag[4] = "0", err[64];
    if(!get_query_param(req, "q", q, sizeof(q)) || q[0] == '\0')
        return send_error_json(req, "400 Bad Request", "enter something to search for");
    get_query_param(req, "tag", tag, sizeof(tag));
    // runs in the server task: the page waits a few seconds for freesound
    cJSON *results = freesoundSearchBlocking(q, tag[0] == '1', 30, err, sizeof(err));
    if(results == NULL) return send_error_json(req, "502 Bad Gateway", err);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "results", results);
    esp_err_t e = send_json(req, "200 OK", o);
    cJSON_Delete(o);
    return e;
}

// Browsers let any web page send a POST to the module, but name the page's site in Origin:
// only the module's own page may. Without Origin it is no web page (curl, a script).
static bool from_other_site(httpd_req_t *req){
    char origin[96], host[80];
    const esp_err_t err = httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin));
    if(err == ESP_ERR_NOT_FOUND) return false;
    if(err != ESP_OK || httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK) return true;
    const char *site = strstr(origin, "://");
    return site == NULL || strcasecmp(site + 3, host) != 0;
}

// POST /api/freesound/download?id=<sound id> -> 202, then poll /api/freesound/status
static esp_err_t fs_download_handler(httpd_req_t *req){
    char id[16];
    if(from_other_site(req)) return send_error_json(req, "403 Forbidden", "only from the module's own page");
    if(!get_query_param(req, "id", id, sizeof(id)))
        return send_error_json(req, "400 Bad Request", "missing sound id");
    esp_err_t err = freesoundDownloadFromWeb(id);
    if(err == ESP_ERR_INVALID_ARG) return send_error_json(req, "400 Bad Request", "invalid sound id");
    if(err == ESP_ERR_INVALID_STATE) return send_error_json(req, "409 Conflict", "another download is running");
    if(err != ESP_OK) return send_error_json(req, "500 Internal Server Error", "could not start download");
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    esp_err_t e = send_json(req, "202 Accepted", o);
    cJSON_Delete(o);
    return e;
}

// GET /api/freesound/status -> {"state","id","progress","message"}
static esp_err_t fs_status_handler(httpd_req_t *req){
    static const char *names[] = {"idle", "running", "done", "failed"};
    freesound_dl_status_t st;
    freesoundGetDownloadStatus(&st);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "state", (unsigned)st.state < 4 ? names[st.state] : "idle");
    cJSON_AddNumberToObject(o, "id", st.id);
    cJSON_AddNumberToObject(o, "progress", st.progress);
    cJSON_AddStringToObject(o, "message", st.message);
    esp_err_t e = send_json(req, "200 OK", o);
    cJSON_Delete(o);
    return e;
}

// ---- the Freesound API key: can be set from the page, never read back ----
static SemaphoreHandle_t key_stored = NULL;     // given by the UI task when it has saved a key
static volatile bool key_stored_ok = false;

void restAPIKeyStored(bool ok){
    key_stored_ok = ok;
    xSemaphoreGive(key_stored);
}

// GET /api/freesound/key -> {"set": bool}
static esp_err_t fs_key_get_handler(httpd_req_t *req){
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "set", freesoundHasToken());
    esp_err_t e = send_json(req, "200 OK", o);
    cJSON_Delete(o);
    return e;
}

// PUT /api/freesound/key (body: the key) -> saved in CONFIG.JSN and used at once. In the
// body, not the URL, so it stays out of logs and the browser's history.
static esp_err_t fs_key_put_handler(httpd_req_t *req){
    const int len = req->content_len;
    if(len < 1 || len > FREESOUND_KEY_MAX)
        return send_error_json(req, "400 Bad Request", "an API key has 1 to 47 characters");
    char *key = calloc(1, FREESOUND_KEY_MAX + 1);
    if(key == NULL) return send_error_json(req, "500 Internal Server Error", "out of memory");
    for(int got = 0, timeouts = 0; got < len;){
        int ret = httpd_req_recv(req, key + got, len - got);
        if(ret > 0){
            got += ret;
        }else if(ret != HTTPD_SOCK_ERR_TIMEOUT || ++timeouts >= 10){
            free(key);
            return ESP_FAIL;
        }
    }
    // it goes into freesound's URLs as it is
    for(int i = 0; i < len; i++){
        char c = key[i];
        if(!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')){
            free(key);
            return send_error_json(req, "400 Bad Request", "an API key has only letters, digits, - and _");
        }
    }
    // saved by the UI task, as the menus also write CONFIG.JSN; it frees the key
    ui_ev_ts_t ev = {.event = EV_SET_APIKEY, .event_data = key};
    xSemaphoreTake(key_stored, 0);      // an answer that came too late for an earlier request
    if(xQueueSend(ui_ev_queue, &ev, pdMS_TO_TICKS(2000)) != pdTRUE){
        free(key);
        return send_error_json(req, "503 Service Unavailable", "the module is busy, try again");
    }
    if(xSemaphoreTake(key_stored, pdMS_TO_TICKS(10000)) != pdTRUE)
        return send_error_json(req, "503 Service Unavailable", "the module is busy, try again");
    if(!key_stored_ok)
        return send_error_json(req, "500 Internal Server Error", "cannot write to the card");
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    esp_err_t e = send_json(req, "200 OK", o);
    cJSON_Delete(o);
    return e;
}

// ---- the boot logo: /sdcard/bootlogo.bmp, shown by ui.c when the module starts ----
// The TFT library draws only uncompressed 24 bit BMPs with the 40-byte header and a file
// size field equal to the file's size; the page converts any picture to that. Nothing
// else on the card can be read or written over the network (CONFIG.JSN holds secrets),
// except the sounds below and setting the API key above.
#define LOGO_PATH "/sdcard/bootlogo.bmp"
#define LOGO_TMP  "/sdcard/bootlogo.tmp"
#define LOGO_MAX  (54 + 320 * 240 * 3)

static uint32_t le32(const uint8_t *p){ return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p){ return p[0] | p[1] << 8; }

// NULL if the header describes a BMP the screen can show, else why not
static const char *logo_check(const uint8_t *h, size_t len){
    if(h[0] != 'B' || h[1] != 'M') return "not a BMP file";
    if(le32(h + 2) != len) return "the BMP's size field does not match its length";
    if(le32(h + 14) != 40 || le16(h + 26) != 1 || le16(h + 28) != 24 || le32(h + 30) != 0)
        return "needs an uncompressed 24 bit BMP (40-byte header)";
    int32_t w = (int32_t)le32(h + 18), ht = (int32_t)le32(h + 22);
    if(w < 8 || w > 320 || ht < 8 || ht > 240) return "needs 8x8 to 320x240 pixels, stored bottom-up";
    uint32_t off = le32(h + 10), row = ((uint32_t)w * 3 + 3) & ~3u;
    if(off < 54 || off + row * (uint32_t)ht > len) return "the pixel data is cut short";
    return NULL;
}

// GET /api/bootlogo -> the BMP, or 404
static esp_err_t logo_get_handler(httpd_req_t *req){
    FILE *f = fopen(LOGO_PATH, "rb");
    if(f == NULL) return send_error_json(req, "404 Not Found", "no boot logo");
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    // up to 230 KB: from PSRAM (plain malloc only takes internal RAM in this firmware)
    char *buf = size > 0 && size <= LOGO_MAX ? heap_caps_malloc(size, MALLOC_CAP_SPIRAM) : NULL;
    size_t n = buf ? fread(buf, 1, size, f) : 0;
    fclose(f);
    if(buf == NULL || n != (size_t)size){
        heap_caps_free(buf);
        return send_error_json(req, "500 Internal Server Error", "cannot read the boot logo");
    }
    httpd_resp_set_type(req, "image/bmp");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = ESP_OK;
    for(long at = 0; err == ESP_OK && at < size; at += 4096){
        sound_first();
        err = httpd_resp_send_chunk(req, buf + at, MIN(size - at, 4096));
    }
    heap_caps_free(buf);
    return err == ESP_OK ? httpd_resp_send_chunk(req, NULL, 0) : ESP_FAIL;
}

// PUT /api/bootlogo (body: the BMP) -> checked, written as bootlogo.tmp, then renamed
static esp_err_t logo_put_handler(httpd_req_t *req){
    const int len = req->content_len;
    if(len < 54 || len > LOGO_MAX)
        return send_error_json(req, "400 Bad Request", "needs a BMP of at most 320x240 pixels");
    char *buf = malloc(4096);
    if(buf == NULL) return send_error_json(req, "500 Internal Server Error", "out of memory");
    int got = 0, timeouts = 0, ret;
    FILE *f = NULL;
    const char *why = NULL;
    while(got < len){
        // the header first (54 bytes), checked before anything is written
        int want = got < 54 ? 54 - got : MIN(len - got, 4096);
        sound_first();
        ret = httpd_req_recv(req, buf + (got < 54 ? got : 0), want);
        if(ret <= 0){
            if(ret == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 10) continue;
            why = "the upload broke off";
            break;
        }
        timeouts = 0;
        int was = got;
        got += ret;
        if(was < 54){
            if(got < 54) continue;
            if((why = logo_check((const uint8_t *)buf, len)) != NULL) break;
            if((f = fopen(LOGO_TMP, "wb")) == NULL){ why = "cannot write to the card"; break; }
            ret = 54;
        }
        if(fwrite(buf, 1, ret, f) != (size_t)ret){ why = "writing failed (card full?)"; break; }
    }
    free(buf);
    if(f && !close_stream(f) && why == NULL) why = "writing failed (card full?)";
    if(why == NULL){
        remove(LOGO_PATH);              // FatFS does not rename over a file
        if(rename(LOGO_TMP, LOGO_PATH) != 0) why = "cannot rename it on the card";
    }
    if(why != NULL){
        remove(LOGO_TMP);
        ESP_LOGW(TAG, "Boot logo refused: %s", why);
        return send_error_json(req, "400 Bad Request", why);
    }
    ESP_LOGI(TAG, "Boot logo saved (%d bytes)", len);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    esp_err_t e = send_json(req, "200 OK", o);
    cJSON_Delete(o);
    return e;
}

// DELETE /api/bootlogo
static esp_err_t logo_delete_handler(httpd_req_t *req){
    if(remove(LOGO_PATH) != 0) return send_error_json(req, "404 Not Found", "no boot logo");
    ESP_LOGI(TAG, "Boot logo removed");
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    esp_err_t e = send_json(req, "200 OK", o);
    cJSON_Delete(o);
    return e;
}

// The USR sounds (recordings, uploads, copies, trims): listed and downloaded as WAV,
// nothing else; renaming and deleting are only on the module.
#define USR_DIR "/sdcard/USR"

// a USR name as the card has it: [A-Za-z0-9_-], 1..USR_NAME_MAX
static bool usr_name_ok(const char *name){
    char clean[USR_NAME_MAX + 1];
    return sanitizeFileName(name, clean, sizeof(clean)) > 0 && strcmp(clean, name) == 0;
}

static int by_name(const void *a, const void *b){
    return strcasecmp(cJSON_GetObjectItem(*(cJSON *const *)a, "name")->valuestring,
                      cJSON_GetObjectItem(*(cJSON *const *)b, "name")->valuestring);
}

// GET /api/sounds -> {"sounds":[{"name","bytes","seconds"}]}, by name
static esp_err_t sounds_handler(httpd_req_t *req){
    cJSON *o = cJSON_CreateObject(), *arr = cJSON_AddArrayToObject(o, "sounds"), **all = NULL;
    int n_all = 0;
    // the sizes come with the names: a stat for each would search the folder again every time
    FF_DIR *d = heap_caps_malloc_prefer(sizeof(FF_DIR), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    FILINFO *e = heap_caps_malloc_prefer(sizeof(FILINFO), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if(d != NULL && e != NULL && f_opendir(d, "/usr") == FR_OK){
        while(f_readdir(d, e) == FR_OK && e->fname[0]){
            size_t n = strlen(e->fname);
            if((e->fattrib & AM_DIR) || n < 5 || strcasecmp(e->fname + n - 4, ".RAW") != 0) continue;
            char name[USR_NAME_MAX + 1];
            if(n - 4 > USR_NAME_MAX) continue;
            snprintf(name, sizeof(name), "%.*s", (int)(n - 4), e->fname);
            if(!usr_name_ok(name)) continue;
            cJSON *s = cJSON_CreateObject();
            cJSON_AddStringToObject(s, "name", name);
            cJSON_AddNumberToObject(s, "bytes", (double)e->fsize);
            cJSON_AddNumberToObject(s, "seconds", (double)e->fsize / (44100.0 * 4));
            cJSON **more = n_all % 32 ? all : ext_realloc(all, (n_all + 32) * sizeof(*all));
            if(more == NULL){
                cJSON_Delete(s);
                break;
            }
            all = more;
            all[n_all++] = s;
        }
        f_closedir(d);
    }
    heap_caps_free(d);
    heap_caps_free(e);
    if(n_all) qsort(all, n_all, sizeof(*all), by_name);
    for(int i = 0; i < n_all; i++) cJSON_AddItemToArray(arr, all[i]);
    free(all);
    esp_err_t r = send_json(req, "200 OK", o);
    cJSON_Delete(o);
    return r;
}

// GET /api/sounds/wav?name=N -> /USR/N.RAW as a WAV file (44.1 kHz, 16 bit, stereo)
static esp_err_t sound_wav_handler(httpd_req_t *req){
    char q[160], name[USR_NAME_MAX + 2], path[sizeof(USR_DIR) + USR_NAME_MAX + 8];
    if(httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK ||
       httpd_query_key_value(q, "name", name, sizeof(name)) != ESP_OK || !usr_name_ok(name))
        return send_error_json(req, "400 Bad Request", "needs ?name= of a sound");
    if(audioSamplePlaying()) return send_error_json(req, "409 Conflict", PLAYING_MSG);
    snprintf(path, sizeof(path), USR_DIR "/%s.RAW", name);
    FILE *f = fopen(path, "rb");
    if(f == NULL) return send_error_json(req, "404 Not Found", "no such sound");
    fseek(f, 0, SEEK_END);
    long size = ftell(f) & ~3L;
    fseek(f, 0, SEEK_SET);
    char *buf = malloc(4096);
    if(buf == NULL){
        fclose(f);
        return send_error_json(req, "500 Internal Server Error", "out of memory");
    }
    // the sound's slice markers (Rec > Edit) as a cue chunk, so they survive a DAW and come
    // back as slices when the file is uploaded again
    uint32_t cues[UPLOAD_MAX_SLICES];
    int n_cues = 0;
    {
        char jpath[sizeof(USR_DIR) + USR_NAME_MAX + 8];
        snprintf(jpath, sizeof(jpath), USR_DIR "/%s.JSN", name);
        cJSON *j = readJSONFileAsCJSON(jpath);
        const cJSON *sl = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(j, "edit"), "slices"), *v;
        cJSON_ArrayForEach(v, sl){
            if(n_cues < UPLOAD_MAX_SLICES && cJSON_IsNumber(v) && v->valuedouble > 0 && v->valuedouble < size / 4 &&
               (n_cues == 0 || (uint32_t)v->valuedouble > cues[n_cues - 1]))
                cues[n_cues++] = (uint32_t)v->valuedouble;
        }
        cJSON_Delete(j);
    }
    const uint32_t data = size, rate = 44100, cue_len = n_cues ? 8 + 4 + 24 * n_cues : 0;
    uint8_t h[44 + 12 + 24 * UPLOAD_MAX_SLICES], *p = h;
    #define PUT32(v) do { uint32_t _v = (v); *p++ = _v; *p++ = _v >> 8; *p++ = _v >> 16; *p++ = _v >> 24; } while(0)
    #define PUT16(v) do { uint16_t _v = (v); *p++ = _v; *p++ = _v >> 8; } while(0)
    memcpy(p, "RIFF", 4); p += 4; PUT32(36 + cue_len + data);
    memcpy(p, "WAVEfmt ", 8); p += 8; PUT32(16);
    PUT16(1); PUT16(2); PUT32(rate); PUT32(rate * 4); PUT16(4); PUT16(16);
    if(n_cues){
        memcpy(p, "cue ", 4); p += 4; PUT32(4 + 24 * n_cues); PUT32(n_cues);
        for(int i = 0; i < n_cues; i++){
            PUT32(i + 1); PUT32(cues[i]);               // id, position
            memcpy(p, "data", 4); p += 4;               // in the data chunk
            PUT32(0); PUT32(0); PUT32(cues[i]);         // chunk start, block start, sample offset
        }
    }
    memcpy(p, "data", 4); p += 4; PUT32(data);
    #undef PUT32
    #undef PUT16
    char disp[USR_NAME_MAX + 40];
    snprintf(disp, sizeof(disp), "attachment; filename=\"%s.wav\"", name);
    httpd_resp_set_type(req, "audio/wav");
    httpd_resp_set_hdr(req, "Content-Disposition", disp);
    esp_err_t err = httpd_resp_send_chunk(req, (const char *)h, p - h);
    long left = size;
    int wait_ms = PLAY_WAIT_MS;
    while(err == ESP_OK && left > 0){
        if(!wait_for_quiet(&wait_ms)){
            err = ESP_ERR_TIMEOUT;      // (the browser sees a download that broke off)
            break;
        }
        size_t n = fread(buf, 1, left < 4096 ? left : 4096, f);
        if(n == 0) break;
        left -= n;
        sound_first();
        err = httpd_resp_send_chunk(req, buf, n);
    }
    fclose(f);
    free(buf);
    if(err == ESP_OK && left > 0) ESP_LOGW(TAG, "%s: read stopped %ld bytes short", path, left);
    if(err != ESP_OK){
        ESP_LOGW(TAG, "%s: download broke off", path);
        return ESP_FAIL;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

static const httpd_uri_t uri_page        = { .uri = "/",                      .method = HTTP_GET,  .handler = page_handler };
static const httpd_uri_t uri_state       = { .uri = "/api/state",             .method = HTTP_GET,  .handler = state_handler };
static const httpd_uri_t uri_info        = { .uri = "/api/info",              .method = HTTP_GET,  .handler = info_handler };
static const httpd_uri_t uri_fs_search   = { .uri = "/api/freesound/search",  .method = HTTP_GET,  .handler = fs_search_handler };
static const httpd_uri_t uri_fs_download = { .uri = "/api/freesound/download",.method = HTTP_POST, .handler = fs_download_handler };
static const httpd_uri_t uri_fs_status   = { .uri = "/api/freesound/status",  .method = HTTP_GET,  .handler = fs_status_handler };
static const httpd_uri_t uri_fs_key_get  = { .uri = "/api/freesound/key",     .method = HTTP_GET,  .handler = fs_key_get_handler };
static const httpd_uri_t uri_fs_key_put  = { .uri = "/api/freesound/key",     .method = HTTP_PUT,  .handler = fs_key_put_handler };
static const httpd_uri_t uri_logo_get    = { .uri = "/api/bootlogo",          .method = HTTP_GET,    .handler = logo_get_handler };
static const httpd_uri_t uri_logo_put    = { .uri = "/api/bootlogo",          .method = HTTP_PUT,    .handler = logo_put_handler };
static const httpd_uri_t uri_sounds      = { .uri = "/api/sounds",            .method = HTTP_GET,    .handler = sounds_handler };
static const httpd_uri_t uri_sound_wav   = { .uri = "/api/sounds/wav",        .method = HTTP_GET,    .handler = sound_wav_handler };
static const httpd_uri_t uri_logo_delete = { .uri = "/api/bootlogo",          .method = HTTP_DELETE, .handler = logo_delete_handler };

// ---- the slots: the sound each voice plays, set from the page ----
static SemaphoreHandle_t slot_answered = NULL;  // given by the UI task
static volatile int slot_answer;
static volatile bool slot_decoding = false, slot_decode_failed = false;

void restAPISlotAnswer(int result){
    slot_answer = result;
    slot_decoding = result == SLOT_DECODING || (result == SLOT_BUSY && slot_decoding);
    xSemaphoreGive(slot_answered);
}

void restAPISlotDecoded(bool ok){
    slot_decode_failed = !ok;
    slot_decoding = false;
}

// GET /api/slots -> {"slots":[name, name], "decoding":bool, "failed":bool}
static esp_err_t slots_handler(httpd_req_t *req){
    cJSON *o = cJSON_CreateObject(), *cfg = NULL;
    cJSON_AddBoolToObject(o, "decoding", slot_decoding);
    cJSON_AddBoolToObject(o, "failed", slot_decode_failed);
    // the UI task may be writing the file just now: once more then
    for(int i = 0; i < 3 && cfg == NULL; i++){
        if(i) vTaskDelay(pdMS_TO_TICKS(100));
        cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    }
    cJSON *a = cJSON_AddArrayToObject(o, "slots");
    const cJSON *slot;
    cJSON_ArrayForEach(slot, cJSON_GetObjectItemCaseSensitive(cfg, "slots")){
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(slot, "name");
        cJSON_AddItemToArray(a, cJSON_CreateString(cJSON_IsString(name) ? name->valuestring : ""));
    }
    cJSON_Delete(cfg);
    esp_err_t e = send_json(req, "200 OK", o);
    cJSON_Delete(o);
    return e;
}

// POST /api/slots?slot=1|2&kind=user|freesound&name=N -> {"decoding":bool}: true if a
// Freesound sound has to be decoded first; GET /api/slots says when that is done
static esp_err_t slot_set_handler(httpd_req_t *req){
    char n[4], kind[12];
    if(from_other_site(req)) return send_error_json(req, "403 Forbidden", "only from the module's own page");
    set_slot_t *s = calloc(1, sizeof(*s));
    if(s == NULL) return send_error_json(req, "500 Internal Server Error", "out of memory");
    bool ok = get_query_param(req, "slot", n, sizeof(n)) && (strcmp(n, "1") == 0 || strcmp(n, "2") == 0) &&
              get_query_param(req, "kind", kind, sizeof(kind)) &&
              (strcmp(kind, "user") == 0 || strcmp(kind, "freesound") == 0) &&
              get_query_param(req, "name", s->name, sizeof(s->name)) && usr_name_ok(s->name);
    if(ok){
        s->slot = n[0] - '1';
        s->fs = kind[0] == 'f';
        if(s->fs && (strspn(s->name, "0123456789") != strlen(s->name) || strlen(s->name) > 12)) ok = false;
    }
    if(!ok){
        free(s);
        return send_error_json(req, "400 Bad Request", "needs slot=1 or 2, kind=user or freesound, and a sound's name");
    }
    ui_ev_ts_t ev = {.event = EV_SET_SLOT, .event_data = s};    // the UI task frees it
    xSemaphoreTake(slot_answered, 0);   // an answer that came too late for an earlier request
    slot_decode_failed = false;
    if(xQueueSend(ui_ev_queue, &ev, pdMS_TO_TICKS(2000)) != pdTRUE){
        free(s);
        return send_error_json(req, "503 Service Unavailable", "the module is busy, try again");
    }
    if(xSemaphoreTake(slot_answered, pdMS_TO_TICKS(10000)) != pdTRUE)
        return send_error_json(req, "503 Service Unavailable", "the module is busy, try again");
    switch(slot_answer){
        case SLOT_NO_SOUND: return send_error_json(req, "404 Not Found", "no such sound on the module");
        case SLOT_FAILED:   return send_error_json(req, "500 Internal Server Error", "cannot write to the card");
        case SLOT_BUSY:     return send_error_json(req, "409 Conflict", "the module is decoding another sound, try again soon");
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "decoding", slot_answer == SLOT_DECODING);
    esp_err_t e = send_json(req, "200 OK", o);
    cJSON_Delete(o);
    return e;
}
static const httpd_uri_t uri_slots_get   = { .uri = "/api/slots",             .method = HTTP_GET,    .handler = slots_handler };
static const httpd_uri_t uri_slots_post  = { .uri = "/api/slots",             .method = HTTP_POST,   .handler = slot_set_handler };

// ---- rename and delete a sound, as Rec > Edit does ----
static SemaphoreHandle_t edit_answered = NULL;  // given by the UI task
static volatile int edit_answer;

void restAPIEditAnswer(int result){
    edit_answer = result;
    xSemaphoreGive(edit_answered);
}

// PUT /api/sounds?name=N&to=M renames, DELETE /api/sounds?name=N deletes. (Not POST: browsers
// let any web page send that to the module; these only its own page.)
static esp_err_t sound_edit_handler(httpd_req_t *req){
    edit_sound_t *e = calloc(1, sizeof(*e));
    if(e == NULL) return send_error_json(req, "500 Internal Server Error", "out of memory");
    const bool rename = req->method == HTTP_PUT;
    if(!get_query_param(req, "name", e->name, sizeof(e->name)) || !usr_name_ok(e->name) ||
       (rename && (!get_query_param(req, "to", e->to, sizeof(e->to)) || !usr_name_ok(e->to)))){
        free(e);
        return send_error_json(req, "400 Bad Request", "a name has 1 to 64 letters, digits, - and _");
    }
    ui_ev_ts_t ev = {.event = EV_EDIT_SOUND, .event_data = e};  // the UI task frees it
    xSemaphoreTake(edit_answered, 0);   // an answer that came too late for an earlier request
    if(xQueueSend(ui_ev_queue, &ev, pdMS_TO_TICKS(2000)) != pdTRUE){
        free(e);
        return send_error_json(req, "503 Service Unavailable", "the module is busy, try again");
    }
    if(xSemaphoreTake(edit_answered, pdMS_TO_TICKS(10000)) != pdTRUE)
        return send_error_json(req, "503 Service Unavailable", "the module is busy, try again");
    switch(edit_answer){
        case EDIT_DONE: break;
        case EDIT_NO_SOUND:   return send_error_json(req, "404 Not Found", "no such sound");
        case EDIT_NAME_TAKEN: return send_error_json(req, "409 Conflict", "that name is taken");
        case EDIT_IN_SLOT:    return send_error_json(req, "409 Conflict", "it is in a slot: put another sound there first");
        case EDIT_BUSY:       return send_error_json(req, "409 Conflict", "the sound editor or the Presets page is open on the module: leave it first");
        default:              return send_error_json(req, "500 Internal Server Error", "the card refused it");
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    esp_err_t r = send_json(req, "200 OK", o);
    cJSON_Delete(o);
    return r;
}
static const httpd_uri_t uri_sound_ren   = { .uri = "/api/sounds",            .method = HTTP_PUT,    .handler = sound_edit_handler };
static const httpd_uri_t uri_sound_del   = { .uri = "/api/sounds",            .method = HTTP_DELETE, .handler = sound_edit_handler };

static httpd_handle_t start_webserver(void){
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 4096*2;    // freesound searches run TLS in the server task: 4.9 KB used (measured)
    config.core_id = 0;
    config.task_priority = 5;
    config.max_uri_handlers = 24;
    config.lru_purge_enable = true;

    // Start the httpd server
    ESP_LOGI(TAG, "Starting server on port: '%d', prio %d", config.server_port, config.task_priority);
    if (httpd_start(&server, &config) == ESP_OK) {
        // the page, the freesound API and uploads are always available
        ESP_LOGI(TAG, "Registering URI handlers");
        httpd_register_uri_handler(server, &uri_page);
        httpd_register_uri_handler(server, &uri_state);
        httpd_register_uri_handler(server, &uri_info);
        httpd_register_uri_handler(server, &uri_fs_search);
        httpd_register_uri_handler(server, &uri_fs_download);
        httpd_register_uri_handler(server, &uri_fs_status);
        httpd_register_uri_handler(server, &uri_fs_key_get);
        httpd_register_uri_handler(server, &uri_fs_key_put);
        httpd_register_uri_handler(server, &drop_sample);
        httpd_register_uri_handler(server, &uri_logo_get);
        httpd_register_uri_handler(server, &uri_logo_put);
        httpd_register_uri_handler(server, &uri_logo_delete);
        httpd_register_uri_handler(server, &uri_sounds);
        httpd_register_uri_handler(server, &uri_sound_wav);
        httpd_register_uri_handler(server, &uri_slots_get);
        httpd_register_uri_handler(server, &uri_slots_post);
        httpd_register_uri_handler(server, &uri_sound_ren);
        httpd_register_uri_handler(server, &uri_sound_del);
        httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, http_404_error_handler);
        return server;
    }

    ESP_LOGI(TAG, "Error starting server!");
    return NULL;
}

void startRestAPI(QueueHandle_t queueui){
    ui_ev_queue = queueui;
    key_stored = xSemaphoreCreateBinary();
    slot_answered = xSemaphoreCreateBinary();
    edit_answered = xSemaphoreCreateBinary();
    start_webserver();
}

void setRestAPIUserReceiveOn(){
    receive_mode = true;
}

void setRestAPIUserReceiveOff(){
    receive_mode = false;
}

void stopRestAPI(){
    httpd_stop(server);
}
