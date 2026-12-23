#include "fileio.h"
#include <dirent.h>
#include <pthread.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include "preset.h"
#include "menu_config.h"
#include "esp_log.h"
#include "errno.h"
#include "esp_system.h"
#include "esp_heap_caps.h"

/*
static int print_list_elements(list_item_t* it){
    printf("%s\n", (char*)it->value);
    return 0;
}
*/

static void recoverJSONFile(const char *fileName);
static void recoverDir(const char *directory);

static void createSilenceFile(){
    ESP_LOGI("SD", "Creating silence file");
    FILE * f = fopen("/sdcard/SILENCE.RAW", "wb");
    if(f == NULL){
        ESP_LOGE("SD", "Could not create silence file");
        return;
    }
    uint32_t zero = 0;
    for(int i=0;i<8192*4;i++){
        fwrite(&zero, sizeof(uint32_t), 1, f);
    }
    fclose(f);
}

void ensureSilenceFile(void){
    struct stat st;
    if(stat("/sdcard/SILENCE.RAW", &st) == 0 && st.st_size > 0) return;
    createSilenceFile();
}

static void createConfigFile(){
    ESP_LOGI("SD", "Creating config file");
    createSilenceFile();
    cJSON *root = cJSON_CreateObject();
    cJSON *array = cJSON_CreateArray();
    cJSON *val = NULL;
    int i;
    for(i=0; i<2; i++){
        cJSON *obj = cJSON_CreateObject();
        val = cJSON_CreateString("SILENCE");
        cJSON_AddItemToObject(obj, "name", val);
        val = cJSON_CreateString("/SILENCE.RAW");
        cJSON_AddItemToObject(obj, "file", val);
        cJSON_AddItemToArray(array, obj);
    }
    cJSON_AddItemToObject(root, "slots", array);
    cJSON* settings = cJSON_CreateObject();
    val = cJSON_CreateString("myssid");
    cJSON_AddItemToObject(settings, "ssid", val);
    val = cJSON_CreateString("mypasswd");
    cJSON_AddItemToObject(settings, "passwd", val);
    val = cJSON_CreateString("myapikey");
    cJSON_AddItemToObject(settings, "apikey", val);
    val = cJSON_CreateNumber(0);
    cJSON_AddItemToObject(settings, "tz_shift", val);
    val = cJSON_CreateString("");
    cJSON_AddItemToObject(settings, "preset", val);
    val = cJSON_CreateString("");
    cJSON_AddItemToObject(settings, "bank", val);
    cJSON_AddItemToObject(root, "settings", settings);
    writeJSONObject("/sdcard/CONFIG.JSN", root);
    cJSON_Delete(root);
}

void checkSDStructure(){
    // check if directory structure exists, if not, create
    struct stat st = {0};
    if (stat("/sdcard/pool", &st) == -1) {
        mkdir("/sdcard/pool", 0777);
    }

    if (stat("/sdcard/raw", &st) == -1) {
        mkdir("/sdcard/raw", 0777);
    }

    if (stat("/sdcard/banks", &st) == -1) {
        mkdir("/sdcard/banks", 0777);
    }

    if (stat("/sdcard/usr", &st) == -1) {
        mkdir("/sdcard/usr", 0777);
    }

    // what a power cut during a save or an upload left behind
    recoverJSONFile("/sdcard/CONFIG.JSN");
    recoverJSONFile("/sdcard/GAME.JSN");        // the easter egg's best score
    recoverDir("/sdcard/banks");
    recoverDir("/sdcard/usr");
    recoverDir("/sdcard/pool");

    // check if config file exists & has valid structure, else create/rewrite
    if (stat("/sdcard/CONFIG.JSN", &st) == -1 || validateConfig() == -1) {
        ESP_LOGE("SD", "Config not found/invalid");
        createConfigFile(); 
    }
    
    // check if default preset bank file exists, if not, create
    if (stat("/sdcard/banks/default.JSN", &st) == -1) {
        initBank("/sdcard/banks/default.JSN");
    }
}

void printHeapInfo(const char* c){
    printf("%s Free external Heap - %d\n", c, heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    printf("%s Free internal Heap - %d\n",c, heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

int getFileSize(const char *file){
    struct stat st;
    if(stat(file, &st) != 0) return 0;
    return st.st_size;
}

int fileExists(const char *file){
    struct stat st = {0};
    // check of config file exists, if not, create
    if (stat(file, &st) == -1) {
        return 0;
    }
    return st.st_size;
}

// reads json file and returns cJSON structure, adds tags_s item containing tags as string
// One task at a time reads or writes a JSON file: FatFS neither removes nor renames a file that
// another task has open, so a save would fail, and while it is replaced there is none to read.
static pthread_mutex_t json_lock = PTHREAD_MUTEX_INITIALIZER;

static cJSON* read_json(const char *fileName){
    struct stat st;
    int sz, cnt;
    char *buf;
    FILE *fin;
    cJSON *data;
    if(stat(fileName, &st) != 0){
        ESP_LOGE("FILEIO", "Could not stat file %s", fileName);
        return NULL;
    }
    sz = st.st_size;

    fin = fopen(fileName, "rb");
    if(fin == NULL){
        ESP_LOGE("FILEIO", "Could not open file %s for reading", fileName);
        return NULL;
    }
    // +1: cJSON_Parse needs a NUL-terminated string
    buf = (char*) heap_caps_malloc(sz + 1, MALLOC_CAP_SPIRAM);

    if(buf == NULL){
        ESP_LOGE("FILEIO", "Could not allocate memory");
        fclose(fin);
        return NULL;
    }

    cnt = fread(buf, 1, sz, fin);
    if(cnt != sz){
        ESP_LOGE("FILEIO", "Error reading from file");
        heap_caps_free(buf);
        fclose(fin);
        return NULL;
    }

    fclose(fin);
    buf[sz] = '\0';
    data = cJSON_Parse(buf);
    heap_caps_free(buf);

    return data;
}

cJSON* readJSONFileAsCJSON(const char *fileName){
    pthread_mutex_lock(&json_lock);
    cJSON *data = read_json(fileName);
    pthread_mutex_unlock(&json_lock);
    return data;
}

void parseJSONAudioTags(cJSON* data){
    // adding string with tags
    cJSON *tags = cJSON_GetObjectItem(data, "tags");
    int n = cJSON_GetArraySize(tags), i, len=0;
    if(n == 0){
        cJSON_AddStringToObject(data, "tags_s", "### no tags ###");
        return;
    }

    char *wrPtr;
    char *buf;
    for(i=0;i<n;i++){
        len += strlen(cJSON_GetArrayItem(tags, i)->valuestring) + 2;
    }
    buf = calloc(1, len);
    wrPtr = buf;
    for(i=0;i<n;i++){
        len = strlen(cJSON_GetArrayItem(tags, i)->valuestring);
        memcpy(wrPtr, cJSON_GetArrayItem(tags, i)->valuestring, len);
        wrPtr += len;
        *wrPtr++ = ',';
        *wrPtr++ = ' ';
    }
    wrPtr -= 2;
    *wrPtr = '\0';
    cJSON_AddStringToObject(data, "tags_s", buf);
    free(buf);
}

// Replaces a file as a whole: the new text goes to <file>.NEW, which takes the old one's place
// only when it is all on the card. A card that is full, or the power lost at any point, leaves
// the old file or the new one, never half of one (recoverJSONFile at start-up).
#define NEW_EXT ".NEW"

static bool write_json(const char *fileName, const char* data){
    char tmp[160];
    if(data == NULL){
        ESP_LOGE("FILEIO", "data is NULL");
        return false;
    }
    if(snprintf(tmp, sizeof(tmp), "%s" NEW_EXT, fileName) >= (int)sizeof(tmp)){
        ESP_LOGE("FILEIO", "Name too long: %s", fileName);
        return false;
    }
    FILE *fout = fopen(tmp, "wb");
    if(fout == NULL){
        ESP_LOGE("FILEIO", "Could not open file %s for writing", tmp);
        return false;
    }
    size_t len = strlen(data);
    bool ok = fwrite(data, 1, len, fout) == len;
    if(fclose(fout) != 0) ok = false;
    if(!ok){
        ESP_LOGE("FILEIO", "Short write to %s", tmp);
        remove(tmp);
        return false;
    }
    // FatFS does not rename over a file
    struct stat st;
    if(stat(fileName, &st) == 0 && remove(fileName) != 0){
        ESP_LOGE("FILEIO", "Could not replace %s", fileName);
        remove(tmp);
        return false;
    }
    if(rename(tmp, fileName) != 0){     // (the .NEW stays: it is the only copy now)
        ESP_LOGE("FILEIO", "Could not rename %s", tmp);
        return false;
    }
    return true;
}

bool writeJSONFile(const char *fileName, const char* data){     // false: not written, the old one is kept
    pthread_mutex_lock(&json_lock);
    const bool ok = write_json(fileName, data);
    pthread_mutex_unlock(&json_lock);
    return ok;
}

// At start-up, for a <file>.NEW left behind: it becomes the file if that is missing and the
// .NEW is complete, else it goes.
static void recoverJSONFile(const char *fileName){
    char tmp[160];
    struct stat st;
    if(snprintf(tmp, sizeof(tmp), "%s" NEW_EXT, fileName) >= (int)sizeof(tmp) || stat(tmp, &st) != 0) return;
    if(stat(fileName, &st) != 0){
        cJSON *j = readJSONFileAsCJSON(tmp);
        const bool complete = j != NULL;
        cJSON_Delete(j);
        if(complete && rename(tmp, fileName) == 0){
            ESP_LOGW("SD", "%s: saving was interrupted, finished now", fileName);
            return;
        }
    }
    ESP_LOGW("SD", "%s: saving was interrupted, the earlier one is kept", fileName);
    remove(tmp);
}

static bool hasEnding(const char *name, const char *end){
    size_t n = strlen(name), e = strlen(end);
    return n > e && strcasecmp(name + n - e, end) == 0;
}

// Finishes or removes what an interrupted save or upload left in a directory: JSON files
// (above) and uploads (rest-api.c: .UPL while it arrives, .UPN once it is complete).
static void recoverDir(const char *directory){
    list_t *list = list_create();       // first the names: the directory is not changed while it is read
    DIR *d = opendir(directory);
    struct dirent *e;
    while(d != NULL && (e = readdir(d)) != NULL)
        if(hasEnding(e->d_name, ".JSN" NEW_EXT) || hasEnding(e->d_name, UPLOAD_PART_EXT) || hasEnding(e->d_name, UPLOAD_DONE_EXT)){
            char *s = ext_strdup(e->d_name);
            if(s != NULL && list_add_element(list, s) == NULL) free(s);
        }
    if(d != NULL) closedir(d);
    for(list_item_t *li = list_get_item(list, 0); li != NULL; li = li->next){
        const char *name = li->value;
        char path[160], raw[160];
        const int stem = (int)strlen(name) - 4;
        if(snprintf(path, sizeof(path), "%s/%s", directory, name) >= (int)sizeof(path)) continue;
        if(hasEnding(name, NEW_EXT)){
            path[strlen(path) - 4] = '\0';
            recoverJSONFile(path);
        }else if(hasEnding(name, UPLOAD_PART_EXT)){
            ESP_LOGW("SD", "Removing the broken-off upload %s", path);
            remove(path);
        }else{
            snprintf(raw, sizeof(raw), "%s/%.*s.RAW", directory, stem, name);
            ESP_LOGW("SD", "Finishing the upload of %s", raw);
            remove(raw);
            rename(path, raw);
        }
    }
    list_free(list);
}

// a cJSON object to a file; false: not written, the old one is kept
bool writeJSONObject(const char *fileName, const cJSON *obj){
    char *s = cJSON_Print(obj);
    const bool ok = s != NULL && writeJSONFile(fileName, s);
    cJSON_free(s);
    if(!ok) ESP_LOGE("FILEIO", "%s: not saved", fileName);
    return ok;
}

// returns list of file names without extension
void getFilesInDir(list_t *list, const char *directory, const char *ext){
    DIR *d;
    struct dirent *dir;
    d = opendir(directory);
    //ESP_LOGI("FILEIO", "In getFileInDir");
    if (d != NULL)
    {
        //ESP_LOGI("FILEIO", "Dir openend");
        while((dir = readdir(d)) != NULL){
            if(dir->d_type != DT_REG) continue;
            int len = strlen(dir->d_name);
            if(len <= 4) continue;
            // FAT names are case-insensitive: with long file names on, new files keep their
            // case (e.g. "123.mp3"), older ones read back in upper case
            if(strncasecmp(dir->d_name - 4 + len, ext, 4) == 0){
                dir->d_name[len - 4] = '\0';
                char *s = ext_strdup(dir->d_name);
                if(s != NULL && list_add_element(list, s) != NULL) continue;
                free(s);
                ESP_LOGE("FILEIO", "No memory for the list of %s: cut short", directory);
                break;
            }
        }
        closedir(d);
    }
}

int deleteFile(const char* file){
    struct stat st = {0};
    // check if bank file exists, 
    if (stat(file, &st) == 0) {
        //delete file
        //ESP_LOGI("FILEIO", "Deleting file %s", file);
        if(remove(file) == 0) return 1;
    }
    return 0;  
}



