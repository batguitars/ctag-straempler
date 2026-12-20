#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_err.h"
#include "cJSON.h"
#include "list.h"

// one search result (list_t values in freesoundTakeSearchResults() are of this type)
typedef struct {
    int id;
    float duration;          // seconds
    char name[64];
    char username[32];
} freesound_result_t;

// state of the most recent download, for the web page
typedef enum {
    FS_DL_IDLE = 0,
    FS_DL_RUNNING,
    FS_DL_DONE,
    FS_DL_FAILED,
} freesound_dl_state_t;

typedef struct {
    freesound_dl_state_t state;
    int id;
    int progress;            // percent
    char message[64];
} freesound_dl_status_t;

#define FREESOUND_QUERY_MAX 48   // longest search query / tag accepted

void freesoundInit(QueueHandle_t);
#define FREESOUND_KEY_MAX 47     // longest API key

void freesoundSetToken(const char *token);
bool freesoundHasToken(void);
// the last request's HTTP status (200: fine), -1 if it could not connect, 0 if none yet
int freesoundLastStatus(void);

// Downloads the mp3 preview of sound `id` into /pool and sends EV_PROGRESS_UPDATE and
// EV_FREESND_MP3_COMPLETE / EV_FREESND_NOT_FOUND to the UI. `id` is copied.
void freesoundGetInstance(const char *id);

// Same download for the web page: no UI events, progress via freesoundGetDownloadStatus().
// ESP_ERR_INVALID_STATE if a web download is already running, ESP_ERR_INVALID_ARG for a bad id.
esp_err_t freesoundDownloadFromWeb(const char *id);
void freesoundGetDownloadStatus(freesound_dl_status_t *out);

// Blocking search (text query, or a single tag if by_tag). Returns a JSON array of
// {id, name, username, duration} objects, or NULL with a reason in err. Caller deletes it.
cJSON *freesoundSearchBlocking(const char *query, bool by_tag, int max_results, char *err, size_t err_sz);

// Search for the module menu: runs in a task and sends EV_FREESND_SEARCH_DONE with
// event_data = number of results, or -1 on failure (message in freesoundSearchError()).
void freesoundStartSearch(const char *query, bool by_tag);
// Takes ownership of the results of the last completed search (list of freesound_result_t);
// NULL if none. Free with list_free().
list_t *freesoundTakeSearchResults(void);
const char *freesoundSearchError(void);
