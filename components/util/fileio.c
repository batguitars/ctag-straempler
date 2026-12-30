#include "fileio.h"
#include "close_file.h"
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
#include "diskio.h"

uint64_t cardTooSmall(const FATFS *fs)
{
    LBA_t sectors = 0;      // (of 512 bytes, as the driver counts them for every card)
    if (disk_ioctl(fs->pdrv, GET_SECTOR_COUNT, &sectors) != RES_OK || sectors == 0) return 0;
    const uint64_t end = fs->database + (uint64_t)(fs->n_fatent - 2) * fs->csize;
    return end > sectors ? (uint64_t)sectors * 512 : 0;
}

/*
static int print_list_elements(list_item_t* it){
    printf("%s\n", (char*)it->value);
    return 0;
}
*/

static void recoverDir(const char *directory);

static void createSilenceFile(){
    ESP_LOGI("SD", "Creating silence file");
    FILE * f = fopen("/sdcard/SILENCE.RAW", "wb");
    if(f == NULL){
        ESP_LOGE("SD", "Could not create silence file");
        return;
    }
    uint32_t zero = 0;
    bool ok = true;
    for(int i=0;i<8192*4 && ok;i++) ok = fwrite(&zero, sizeof(uint32_t), 1, f) == 1;
    if(!close_stream(f) || !ok) ESP_LOGE("SD", "The silence file is not complete");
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

// it is not there (and not only that the card did not answer)
static bool missing(const char *path){
    struct stat st;
    return stat(path, &st) != 0 && errno == ENOENT;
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
    // (asked again: one failed read must not cost the settings. One that makes no sense is kept as CONFIG.BAD)
    bool config_ok = false;
    for (int i = 0; i < 3 && !config_ok && !missing("/sdcard/CONFIG.JSN"); i++) {
        if (i) vTaskDelay(pdMS_TO_TICKS(100));
        config_ok = validateConfig() != -1;
    }
    if (!config_ok) {
        ESP_LOGE("SD", "Config not found/invalid");
        if (!missing("/sdcard/CONFIG.JSN")) {
            remove("/sdcard/CONFIG.BAD");
            rename("/sdcard/CONFIG.JSN", "/sdcard/CONFIG.BAD");
        }
        createConfigFile();
    }
    
    // check if default preset bank file exists, if not, create
    if (missing("/sdcard/banks/default.JSN")) {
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
    const cJSON *tags = cJSON_GetObjectItem(data, "tags"), *t;
    size_t len = 1, at = 0;
    cJSON_ArrayForEach(t, tags) if(cJSON_IsString(t)) len += strlen(t->valuestring) + 2;
    char *buf = len > 1 ? calloc(1, len) : NULL;
    if(buf == NULL){
        cJSON_AddStringToObject(data, "tags_s", "### no tags ###");
        return;
    }
    cJSON_ArrayForEach(t, tags)
        if(cJSON_IsString(t)) at += snprintf(buf + at, len - at, "%s%s", at ? ", " : "", t->valuestring);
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
    // the last rename of the save before failed: the .NEW is the only copy, not to be written over
    struct stat st;
    if(missing(fileName) && stat(tmp, &st) == 0) rename(tmp, fileName);
    FILE *fout = fopen(tmp, "wb");
    if(fout == NULL){
        ESP_LOGE("FILEIO", "Could not open file %s for writing", tmp);
        return false;
    }
    size_t len = strlen(data);
    bool ok = fwrite(data, 1, len, fout) == len;
    if(!close_stream(fout)) ok = false;
    if(!ok){
        ESP_LOGE("FILEIO", "Short write to %s", tmp);
        remove(tmp);
        return false;
    }
    // FatFS does not rename over a file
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

// The titles of the Freesound sounds, as their .JSN files say: the lists of them read every
// file each time they opened. In the order asked for, so the next one is where the last was.
typedef struct { char *id, *title; } pool_title_t;
static pool_title_t *titles;            // in PSRAM
static int n_titles;
static unsigned titles_gen;             // a description was written: those read before do not count
static pthread_mutex_t titles_lock = PTHREAD_MUTEX_INITIALIZER;

static void forget_titles(const char *fileName){
    if(strncasecmp(fileName, "/sdcard/pool/", 13) != 0) return;
    pthread_mutex_lock(&titles_lock);
    for(int i = 0; i < n_titles; i++){ free(titles[i].id); free(titles[i].title); }
    n_titles = 0;
    titles_gen++;
    pthread_mutex_unlock(&titles_lock);
}

void poolTitle(const char *id, char *out, size_t len){      // "": none
    static int last;
    out[0] = '\0';
    pthread_mutex_lock(&titles_lock);
    for(int k = 0; k < n_titles; k++){
        const int i = (last + 1 + k) % n_titles;
        if(strcasecmp(titles[i].id, id) != 0) continue;
        snprintf(out, len, "%s", titles[i].title);
        last = i;
        pthread_mutex_unlock(&titles_lock);
        return;
    }
    const unsigned gen = titles_gen;
    pthread_mutex_unlock(&titles_lock);
    char path[96];
    snprintf(path, sizeof(path), "/sdcard/POOL/%s.JSN", id);
    cJSON *info = readJSONFileAsCJSON(path);
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(info, "name");
    const char *title = cJSON_IsString(name) ? name->valuestring : "";
    snprintf(out, len, "%s", title);
    pthread_mutex_lock(&titles_lock);
    // (one that could not be read is not kept: the card may be back next time)
    if(info != NULL && gen == titles_gen){
        pool_title_t *t = n_titles % 32 ? titles : ext_realloc(titles, (n_titles + 32) * sizeof(*t));
        if(t != NULL){
            titles = t;
            t[n_titles].id = ext_strdup(id);
            t[n_titles].title = ext_strdup(title);
            if(t[n_titles].id != NULL && t[n_titles].title != NULL) last = n_titles++;
            else { free(t[n_titles].id); free(t[n_titles].title); }
        }
    }
    pthread_mutex_unlock(&titles_lock);
    cJSON_Delete(info);
}

bool writeJSONFile(const char *fileName, const char* data){     // false: not written, the old one is kept
    pthread_mutex_lock(&json_lock);
    const bool ok = write_json(fileName, data);
    pthread_mutex_unlock(&json_lock);
    forget_titles(fileName);
    return ok;
}

// At start-up, for a <file>.NEW left behind: it becomes the file if that is missing and the
// .NEW is complete, else it goes.
void recoverJSONFile(const char *fileName){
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

// A complete new file (<name>.UPL) takes the place of `file`, if there is one, by way of <name>.UPN,
// which says that it is complete: after a power cut in between, start-up finishes the job
// (recoverDir). false: the old one is kept (a voice may have it open), or, when only the last
// rename failed, the .UPN is the only copy and stays for the next start.
bool putFileInPlace(const char *part, const char *file){
    char done[160];
    if(!hasEnding(part, UPLOAD_PART_EXT) || snprintf(done, sizeof(done), "%s", part) >= (int)sizeof(done)) return false;
    strcpy(done + strlen(done) - 4, UPLOAD_DONE_EXT);
    struct stat st;
    if(stat(done, &st) == 0) remove(done);
    if(rename(part, done) != 0){
        remove(part);
        return false;
    }
    if(stat(file, &st) == 0 && remove(file) != 0){
        remove(done);
        return false;
    }
    return rename(done, file) == 0;     // FatFS does not rename over a file
}

// Finishes or removes what an interrupted save or upload left in a directory: JSON files
// (above), uploads and Freesound downloads (.UPL while it arrives, .UPN once it is complete).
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
            // (a Freesound sound is an MP3)
            snprintf(raw, sizeof(raw), "%s/%.*s%s", directory, stem, name, hasEnding(directory, "/pool") ? ".mp3" : ".RAW");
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



