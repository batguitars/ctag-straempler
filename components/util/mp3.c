#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#define MIPS
#include "mp3dec.h"
#include "cJSON.h"
#include "fileio.h"
#include "esp_log.h"
#include "ui_events.h"
#include "mp3.h"
#include "esp_vfs_fat.h"
#include "esp_heap_caps.h"
#include "resample.h"
#include <stdint.h>
#include <stdbool.h>

#define OUT_RATE 44100          /* the player's rate: RAW files are 16 bit stereo at it */

#define MAX_FRAME_SIZE 4096
#define INPUT_PAD 64            /* the decoder may look at a frame's start past the end of the data */

// the decoder task's stack: it uses about 7 KB (measured, a stereo 44.1 kHz preview; its
// 4.6 KB output buffer is on it). Was 16 KB: with the file buffers, a decode took the
// internal RAM down to 3.4 KB.
#define DECODER_STACK (11 * 1024)

static QueueHandle_t ui_ev_queue = NULL;

typedef struct{
    char id[32];
    char fin[64];
    char fout[64];
    int nChannels;
    int mp3FileSize;
}task_param_t;

unsigned char *input;
unsigned char *readPtr;
    
void initMP3Engine(QueueHandle_t queueui){
    ui_ev_queue = queueui;
}

static bool write_all(FIL *f, const void *data, UINT bytes){
    UINT written = 0;
    if(f_write(f, data, bytes, &written) == FR_OK && written == bytes) return true;
    ESP_LOGE("MP3", "The card cannot be written, or is full");
    return false;
}

// the length of the ID3v2 tag that starts with these 10 bytes; 0: no tag
static uint32_t id3_length(const unsigned char *h){
    if(memcmp(h, "ID3", 3) != 0 || ((h[6] | h[7] | h[8] | h[9]) & 0x80)) return 0;
    return 10 + ((uint32_t)h[6] << 21 | h[7] << 14 | h[8] << 7 | h[9]) + (h[5] & 0x10 ? 10 : 0);
}

// h starts a frame of the same stream as the one ref starts: its version, layer and sample
// rate, and a bitrate in both or in neither (free format)
static bool same_stream(const unsigned char *h, const unsigned char *ref){
    return h[0] == 0xff && (h[1] & 0xfe) == (ref[1] & 0xfe) && (h[2] & 0x0c) == (ref[2] & 0x0c)
        && (h[2] & 0xf0) != 0xf0 && !(h[2] & 0xf0) == !(ref[2] & 0xf0);
}

// the length in bytes of the frame that starts at h; 0: free format (not in its header),
// -1: no frame starts there
static int frame_length(HMP3Decoder decoder, unsigned char *h){
    MP3FrameInfo info;
    if(MP3GetNextFrameInfo(decoder, &info, h) != ERR_MP3_NONE) return -1;
    if((h[2] & 0xf0) == 0) return 0;
    return info.outputSamps / info.nChans / 8 * info.bitrate / info.samprate + (h[2] >> 1 & 1);
}

typedef enum { DECODE_FAILED, DECODE_OTHER_RATE, DECODE_OUT_RATE } decode_result_t;

// Decodes the file into rawOut. What is damaged is left out, or silent where the frames around
// it are there (so what follows stays in time); the sound goes on after it. DECODE_FAILED: no
// sound found, or the card failed or is full.
static decode_result_t decode(FIL *mp3File, FIL* rawOut, uint32_t sz){
    ui_ev_ts_t ev = { .event = EV_DECODING_PROGRESS };
    HMP3Decoder decoder = MP3InitDecoder();
    if(decoder == NULL){
        ESP_LOGE("MP3", "No decoder allocated");
        return DECODE_FAILED;
    }

    short output[2 * 1152]; // stereo
    resampler_t rs;
    int rsRate = 0, rsCap = 0;                      // rsRate: converting from it, 0: not
    int16_t *rsOut = NULL;
    decode_result_t result = DECODE_FAILED;         // (until the first frame)
    UINT n;
    uint32_t start = 0, taken;                      // the file's first byte after its tags
    while(f_lseek(mp3File, start) == FR_OK && f_read(mp3File, input, 10, &n) == FR_OK && n == 10
          && (taken = id3_length(input)) != 0 && taken < sz - start) start += taken;
    bool cardOk = f_lseek(mp3File, start) == FR_OK, eof = false;
    uint32_t read = start, skipped = 0, silent = 0, frames = 0;
    int pos = 0, left = 0, oldProgress = 0;         // the bytes in input not used yet
    unsigned char ref[4];                           // the first frame's header
    bool haveRef = false, inSync = false;           // inSync: the frame before ended here

    while(cardOk){
        if(!eof && left < MAX_FRAME_SIZE / 2){      // (more than the longest frame)
            memmove(input, input + pos, left);
            pos = 0;
            if(f_read(mp3File, input + left, MAX_FRAME_SIZE - left, &n) != FR_OK){
                ESP_LOGE("MP3", "The card cannot be read");
                cardOk = false;
                break;
            }
            eof = n == 0;
            left += n;
            read += n;
            int progress = sz ? (int)((uint64_t)read * 100 / sz) : 100;
            if(progress != oldProgress){
                ev.event_data = (void*)progress;
                xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);
            }
            oldProgress = progress;
        }
        if(left < 4) break;

        // a frame starts at pos? After the frame before, or a lost one: the next header must
        // follow too, as sound data and tags hold bytes that look like one
        unsigned char *h = input + pos;
        int skip = MP3FindSyncWord(h, left);
        if(skip < 0) skip = left - 1;               // (the last byte may be half of one)
        else if(skip == 0){
            bool ok = !haveRef || same_stream(h, ref);
            if(ok && !inSync){
                const int len = frame_length(decoder, h);
                ok = len == 0 || (len > 0 && (len + 4 > left || same_stream(h + len, h)));
            }
            if(!ok) skip = 1;
        }
        if(skip > 0){
            pos += skip;
            left -= skip;
            skipped += skip;
            inSync = false;
            continue;
        }

        const unsigned char head[4] = {h[0], h[1], h[2], h[3]};
        int bytes = left;
        readPtr = h;
        const int err = MP3Decode(decoder, &readPtr, &bytes, output, 0);
        if(err != ERR_MP3_NONE && err != ERR_MP3_MAINDATA_UNDERFLOW && err > ERR_MP3_INVALID_SCALEFACT){
            // no frame, or not all of it: go on looking after its first byte
            pos++;
            left--;
            skipped++;
            inSync = false;
            continue;
        }
        pos += left - bytes;
        left = bytes;
        inSync = true;
        if(!haveRef){
            memcpy(ref, head, sizeof(ref));
            haveRef = true;
        }
        if(err != ERR_MP3_NONE){                    // its sound is damaged: silence (output is clear)
            if(frames == 0) continue;               // (not at the start)
            silent++;
        }

        MP3FrameInfo info;
        MP3GetLastFrameInfo(decoder, &info);
        if(frames++ == 0){
            ESP_LOGI("MP3", "%d channel(s), %d Hz", info.nChans, info.samprate);
            result = info.samprate == OUT_RATE ? DECODE_OUT_RATE : DECODE_OTHER_RATE;
            if(info.samprate != OUT_RATE){
                // other rates are converted to 44.1 kHz, or the sample plays at the wrong pitch
                resampler_init(&rs, info.samprate, OUT_RATE);
                rsCap = resampler_max_out(&rs, 1152);
                rsOut = heap_caps_malloc(rsCap * 4, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if(rsOut == NULL) rsOut = malloc(rsCap * 4);
                if(rsOut == NULL){
                    ESP_LOGE("MP3", "No memory to convert %d Hz: the sample will play at the wrong pitch", info.samprate);
                }else{
                    ESP_LOGI("MP3", "Converting %d Hz to %d Hz", info.samprate, OUT_RATE);
                    rsRate = info.samprate;
                    result = DECODE_OUT_RATE;
                }
            }
        }
        int nFrames = info.outputSamps / info.nChans;
        if(info.nChans == 1){
            // the player reads 16 bit stereo frames: duplicate mono samples into left and
            // right (from the end, in place), or a mono sample plays an octave too high
            for(int i = nFrames - 1; i >= 0; i--) output[2 * i + 1] = output[2 * i] = output[i];
        }
        const int16_t *sound = output;
        if(rsRate){
            nFrames = resampler_process(&rs, output, nFrames, rsOut, rsCap);
            sound = rsOut;
        }
        cardOk = write_all(rawOut, sound, nFrames * 4);
    }

    if(cardOk && rsRate) cardOk = write_all(rawOut, rsOut, resampler_finish(&rs, rsOut, rsCap) * 4);   // (the last frames held back)
    free(rsOut);
    MP3FreeDecoder(decoder);
    ESP_LOGI("MP3", "%u frames, %u of them silent (damaged), %u bytes skipped, a tag of %u",
             (unsigned)frames, (unsigned)silent, (unsigned)skipped, (unsigned)start);
    if(frames == 0) ESP_LOGE("MP3", "No MP3 sound in the file");
    return cardOk ? result : DECODE_FAILED;
}

// the menu waits for this (also when decoding failed, or it would wait forever)
// wait: from the decoder task; not from the menu's own task (it empties this queue)
static void decoding_done(TickType_t wait){
    ui_ev_ts_t ev = { .event = EV_DECODING_DONE, .event_data = (void*)1 };     // (1: not an upload's)
    xQueueSend(ui_ev_queue, &ev, wait);
}

// the RAW file of a pool sound is at OUT_RATE: recorded in its JSN as "raw_rate", so that a
// RAW decoded before sample rate conversion existed can be told apart (mp3NeedsConversion)
static void mark_converted(const char *id){
    char path[64];
    snprintf(path, sizeof(path), "/sdcard/pool/%s.JSN", id);
    cJSON *info = readJSONFileAsCJSON(path);
    if(info == NULL) return;
    cJSON *rate = cJSON_CreateNumber(OUT_RATE);
    if(!cJSON_ReplaceItemInObjectCaseSensitive(info, "raw_rate", rate))
        cJSON_AddItemToObject(info, "raw_rate", rate);
    writeJSONObject(path, info);
    cJSON_Delete(info);
}

// the sample rate in the first MPEG audio frame header of an MP3 file; 0 if unknown
static int mp3_file_rate(const char *path){
    static const int rates[4][3] = {      // [version bits][rate bits]
        {11025, 12000, 8000}, {0, 0, 0}, {22050, 24000, 16000}, {44100, 48000, 32000} };
    FILE *f = fopen(path, "rb");
    if(f == NULL) return 0;
    unsigned char h[10];
    long pos = 0, tag;
    while(fseek(f, pos, SEEK_SET) == 0 && fread(h, 1, 10, f) == 10 && (tag = id3_length(h)) != 0) pos += tag;
    fseek(f, pos, SEEK_SET);
    int rate = 0, prev = -1, c, n = 0;
    while((c = fgetc(f)) != EOF && n++ < 65536){     // the first frame sync
        if(prev == 0xff && (c & 0xe0) == 0xe0){
            // a frame header: version not reserved (1), layer not reserved (0), bitrate
            // index not invalid (15), rate index not reserved (3)
            int c2 = fgetc(f);
            if(c2 == EOF) break;
            int ver = (c >> 3) & 3, layer = (c >> 1) & 3, bi = (c2 >> 4) & 15, ri = (c2 >> 2) & 3;
            if(ver != 1 && layer != 0 && bi != 15 && ri != 3) { rate = rates[ver][ri]; break; }
            c = c2;   // not a header: go on from its second byte
        }
        prev = c;
    }
    fclose(f);
    return rate;
}

int mp3NeedsConversion(const char *id){
    char path[64];
    snprintf(path, sizeof(path), "/sdcard/pool/%s.MP3", id);
    int rate = mp3_file_rate(path);
    if(rate == 0 || rate == OUT_RATE) return 0;
    snprintf(path, sizeof(path), "/sdcard/pool/%s.JSN", id);
    cJSON *info = readJSONFileAsCJSON(path);
    cJSON *raw_rate = cJSON_GetObjectItemCaseSensitive(info, "raw_rate");
    int done = cJSON_IsNumber(raw_rate) && raw_rate->valueint == OUT_RATE;
    cJSON_Delete(info);
    if(!done) ESP_LOGI("MP3", "%s is %d Hz and was decoded without conversion: decoding again", id, rate);
    return !done;
}

static void decoder_task(void* pvParams){
    ui_ev_ts_t ev;
    int progress = 0;
    FRESULT fr;
    task_param_t *params = (task_param_t*) pvParams;
    // the two FILs (4 KB sector buffer each) on the heap, not on this task's stack
    FIL *fin = heap_caps_malloc(sizeof(FIL), MALLOC_CAP_DMA);
    FIL *fout = heap_caps_malloc(sizeof(FIL), MALLOC_CAP_DMA);
    bool in_open = false, out_open = false, created = false;
    decode_result_t result = DECODE_FAILED;
    ESP_LOGI("MP3", "Decoder task, working with: fin %s, fout %s", params->fin, params->fout);
    if(fin == NULL || fout == NULL){
        ESP_LOGE("MP3", "Out of memory for the files");
        goto done;
    }

    fr = f_open(fin, params->fin, FA_READ);
    if(fr){
        ESP_LOGE("MP3", "Could not open infile %s", params->fin);
        goto done;
    }
    in_open = true;
    uint32_t mp3FileSize = f_size(fin);
    ESP_LOGI("MP3", "Size of mp3 file to be decoded %d", mp3FileSize);

    fr = f_open(fout, params->fout, FA_CREATE_ALWAYS | FA_WRITE);
    if(fr){
        ESP_LOGE("MP3", "Could not open outfile %s (error %d)", params->fout, fr);
        goto done;
    }
    out_open = created = true;

    // in PSRAM (the SD driver copies through a small DMA buffer of its own); the two FILs
    // above stay internal: their sector buffers are the SD card's DMA buffers
    input = heap_caps_calloc(1, MAX_FRAME_SIZE + INPUT_PAD, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if(input == NULL) input = calloc(1, MAX_FRAME_SIZE + INPUT_PAD);
    if(input == NULL){
        ESP_LOGE("MP3", "Out of memory for the frame buffer");
        goto done;
    }
    ev.event = EV_DECODING_PROGRESS;
    ev.event_data = (void*)progress;
    xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);

    result = decode(fin, fout, mp3FileSize);
    free(input);
    input = NULL;
    if(f_close(fout) != FR_OK) result = DECODE_FAILED;      // (its last part is written here)
    out_open = false;
    if(result == DECODE_OUT_RATE) mark_converted(params->id);
    ESP_LOGI("MP3", "Decoder task: %u bytes of its stack never used", (unsigned)uxTaskGetStackHighWaterMark(NULL));

done:
    if(in_open) f_close(fin);
    if(out_open) f_close(fout);
    // part of a sound would pass for all of it, and never be decoded again
    if(created && result == DECODE_FAILED) f_unlink(params->fout);
    heap_caps_free(fin);
    heap_caps_free(fout);
    decoding_done(portMAX_DELAY);
    free(pvParams);
    vTaskDelete(NULL);
}


void decodeMP3File(const char *id){
    ESP_LOGI("MP3","Decode MP3");
    task_param_t *taskParams = (task_param_t*)calloc(1, sizeof(task_param_t));
    if(taskParams == NULL){
        ESP_LOGE("MP3", "Out of memory for the decoder");
        decoding_done(0);       // the menu waits for it
        return;
    }
    char s[64]; cJSON *fPars;
    snprintf(taskParams->id, sizeof(taskParams->id), "%s", id);
    snprintf(s, 64, "/pool/%s.MP3", id);
    strcpy(taskParams->fin, s);
    snprintf(s, 64, "/raw/%s.RAW", id);
    strcpy(taskParams->fout, s);
    snprintf(s, 64, "/sdcard/pool/%s.JSN", id);
    // the channel count is only logged (the decoder takes it from the MP3's frames): a
    // description without it, or none at all, must not stop the decoding
    fPars = readJSONFileAsCJSON(s);
    cJSON *channels = cJSON_GetObjectItem(fPars, "channels");
    int known = cJSON_IsNumber(channels);
    taskParams->nChannels = known ? channels->valueint : 0;
    cJSON_Delete(fPars);
    ESP_LOGI("MP3", "Infile %s, outfile %s", taskParams->fin, taskParams->fout);
    ESP_LOGI("MP3", "nChannels %d%s", taskParams->nChannels, known ? "" : " (not in the description)");
    if(xTaskCreatePinnedToCore(decoder_task, "decoder_task", DECODER_STACK, (void*)taskParams, 10, NULL, 0) != pdPASS){
        ESP_LOGE("MP3", "Out of memory for the decoder task");
        free(taskParams);
        decoding_done(0);
    }
}



/*
void decodeMP3(unsigned char* inputData, unsigned int len, FILE* outfile){
    
    static int bytesLeft = 0;
    static int ent = 0, left = 0;
    // first fill up frame buffer
    int cpySz, inpRemain;
    cpySz = len > MP3_FR_SZ - bytesLeft ? MP3_FR_SZ - bytesLeft : len;
    inpRemain = len - cpySz;
    memcpy((void*)&_mp3_frame_buf[bytesLeft], inputData, cpySz);
    bytesLeft += cpySz;
    ESP_LOGW("MP3", "Entered %d inpRemain %d bytesLeft %d", ent++, inpRemain, bytesLeft);
    if(bytesLeft < MP3_FR_SZ) return; // i.e. frame buffer not yet full
    
    // if frame buffer is filled, start decode
    if(_isInitialized == 0){
        // find sync
        int offset;
        do{
            offset = MP3FindSyncWord(_mp3_frame_buf, MP3_FR_SZ);
            ESP_LOGI("MP3", "Offset: %d", offset);
            if(offset < 0){
                ESP_LOGW("MP3", "No frame sync found in MP3 stream!");
                bytesLeft = 0; // discard entire frame buffer
                // still something to read from input?
                if(inpRemain > 0){
                    cpySz = inpRemain > MP3_FR_SZ ? MP3_FR_SZ : inpRemain;
                    memcpy(_mp3_frame_buf, (void*)&inputData[inpRemain], cpySz);
                    inpRemain -= cpySz;
                    bytesLeft += cpySz;
                }
                if(bytesLeft < MP3_FR_SZ) return; // i.e. buffer not full
            }
        }while(offset < 0);
    }


    // get info of first frame
    MP3FrameInfo frameInfo;
    int err;
    if(_isInitialized == 0){
        _isInitialized = 1;
        err = MP3GetNextFrameInfo(_decoder, &frameInfo, _mp3_frame_buf);
        ESP_LOGI("MP3", "Frame Info Err %d", err);
        ESP_LOGI("MP3", "Sample Rate: %d", frameInfo.samprate);
    }

 
    // decode frame 16 bit stereo
    short output[2 * 1152]; // stereo
    unsigned char* readPtr;
    int bytesLeftAfterDecode;
    do{
        readPtr = _mp3_frame_buf;
        ESP_LOGI("MP3", "Before bytes in buf %d input %d", bytesLeft, inpRemain);
        err = MP3Decode(_decoder, &readPtr, &bytesLeftAfterDecode, output, 0);
        ESP_LOGI("MP3", "Decode Err %d", err);
        ESP_LOGI("MP3", "After bytes in buf %d input %d", bytesLeftAfterDecode, inpRemain);
        //if(!err){
            bytesLeft = bytesLeftAfterDecode;
            memmove(_mp3_frame_buf, readPtr, bytesLeft);
        //}
        // fill up more in framebuffer if more input available
        if(inpRemain > 0){
            cpySz = inpRemain > MP3_FR_SZ - bytesLeft ? MP3_FR_SZ - bytesLeft : inpRemain;
            memcpy((void*)&_mp3_frame_buf[bytesLeft], (void*)&inputData[inpRemain], cpySz);
            inpRemain -= cpySz;
            bytesLeft += cpySz;
        }
        if(err == ERR_MP3_NONE){
            int nOutputSamples;
            MP3GetLastFrameInfo(_decoder, &frameInfo);
            nOutputSamples = frameInfo.outputSamps;
            ESP_LOGI("MP3", "Decoded amount of samples %d", nOutputSamples);
        }
    }while(!err && bytesLeft == MP3_FR_SZ);
    ESP_LOGW("MP3", "Left %d inpRemain %d bytesLeft %d", left++, inpRemain, bytesLeft);
}
*/
