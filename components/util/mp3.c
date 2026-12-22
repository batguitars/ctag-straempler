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

// returns 1 if the RAW file is at OUT_RATE (converted, or no conversion needed)
static int decode(FIL *mp3File, FIL* rawOut, int sz){
    ui_ev_ts_t ev;
    uint32_t toRead = sz, progress = 0;
    ev.event = EV_DECODING_PROGRESS;
    HMP3Decoder decoder = MP3InitDecoder();

    if(decoder == NULL){
        ESP_LOGE("MP3", "No decoder allocated");
        return 0;
    }

    ESP_LOGI("MP3", "Decoder instantiated");

    UINT nRead = 0; 
    int offset, foundStartOfFrame = 0, oldProgress = 0;
    do
    {
        // Read the input file
        f_read(mp3File, input, MAX_FRAME_SIZE, &nRead);
        toRead -= nRead;
        progress = (sz - toRead) * 100;
        progress /= sz;
        ev.event_data = (void*)progress;
        xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);

        if(nRead == 0)
        {
        // We have reached end of file and a valid MP3 start of frame was not found.
        // Do something.
        break;
        }
        else
        {
        offset = MP3FindSyncWord(input,MAX_FRAME_SIZE);
        //ESP_LOGI("MP3", "Offset: %d", offset);
        if(offset < 0)
        {
        // The input buffer does not contain a start of frame. Read another frame.
        continue;
        }
        else
        {
        // We found a start of frame. offset contains location of the start of frame
        // within input buffer.
        foundStartOfFrame = 1;
        break;
        }
        }
    }while(nRead!=0);

    MP3FrameInfo frameInfo;
    if(foundStartOfFrame == 1)
    {
        int error;
        error = MP3GetNextFrameInfo(decoder, &frameInfo, input);
        ESP_LOGI("MP3", "MP3 Error %d", error);
        /*if(error == MP3_INVALID_FRAME_HEADER)
        {
        // This means that the MP3FindSyncWord function has found the sync word,
        // but this was not a start of frame. This may have happened because
        // the sync word may have found in an ID3 tag.
        //GetAnotherFrame();
        }
        else if(frameInfo.sampRate != 44100)
        {
        // For this example, we want only data which
        // was sampled at 44100 Hz. Ignore this frame.
        //IgnoreThisFrame();
        }
        */
    }

    ESP_LOGI("MP3", "FrameInfo: %d", frameInfo.samprate);
    
    // Decode a MP3 frame. It is assumed that the MP3FindSyncWord() function was used
    // to find a start of frame.
    short output[2 * 1152]; // stereo
    int err, formatLogged = 0;
    resampler_t rs;
    int rsRate = 0, rsCap = 0, rateWarned = 0;   // rsRate: converting from it, 0: not
    int atOutRate = 0;                             // the output is at OUT_RATE
    int16_t *rsOut = NULL;
    int bytesLeft = MAX_FRAME_SIZE;
    readPtr = input;
    do{
        err = MP3Decode(decoder, &readPtr, &bytesLeft, output, 0);
        //ESP_LOGI("MP3", "Error %d", err);
        //ESP_LOGI("MP3", "bytes remaining %d", bytesLeft);
        // bytesLeft will have number of bytes left in the input buffer. Input buffer will
        // point to the first unconsumed byte.
        // This code example shows how the errors can be handled.
        // This may differ between applications.
        memmove(input, readPtr, bytesLeft);
        f_read(mp3File, input + bytesLeft, MAX_FRAME_SIZE - bytesLeft, &nRead);
        toRead -= nRead;
        progress = (sz - toRead) * 100;
        progress /= sz;
        ev.event_data = (void*)progress;
        if(progress != oldProgress){
            xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);
        }
        oldProgress = progress;;
        //ESP_LOGI("MP3", "Read %d, size %d, to read %d, progress %d", nRead, sz, toRead, progress);
        readPtr = input;
        bytesLeft += nRead;

        UINT nWrite;
        if(err == ERR_MP3_NONE ){
            // The MP3GetLastFrameInfo() function can be used to obtain information about the
            // frame. The following shows an example.
            // Get information about the last decoded frame. It is assumed that the frame was
            // decoded by calling the decode function.
            MP3FrameInfo mp3frameInfo;
            MP3GetLastFrameInfo(decoder, &mp3frameInfo);
            // Get the size of the output raw audio frame.
            //ESP_LOGI("MP3", "Decoded samples %d", mp3frameInfo.outputSamps );
            if(!formatLogged){
                formatLogged = 1;
                ESP_LOGI("MP3", "%d channel(s), %d Hz", mp3frameInfo.nChans, mp3frameInfo.samprate);
                atOutRate = mp3frameInfo.samprate == OUT_RATE;
                if(mp3frameInfo.samprate != OUT_RATE && mp3frameInfo.samprate > 0){
                    // other rates are converted to 44.1 kHz, or the sample plays at the wrong pitch
                    resampler_init(&rs, mp3frameInfo.samprate, OUT_RATE);
                    rsRate = mp3frameInfo.samprate;
                    rsCap = resampler_max_out(&rs, 1152);
                    rsOut = heap_caps_malloc(rsCap * 4, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                    if(rsOut == NULL) rsOut = malloc(rsCap * 4);
                    if(rsOut == NULL){
                        ESP_LOGE("MP3", "No memory to convert %d Hz: the sample will play at the wrong pitch",
                                 mp3frameInfo.samprate);
                        rsRate = 0;
                    }else{
                        ESP_LOGI("MP3", "Converting %d Hz to %d Hz", mp3frameInfo.samprate, OUT_RATE);
                        atOutRate = 1;
                    }
                }
            }
            if(rsRate && mp3frameInfo.samprate != rsRate && !rateWarned){
                rateWarned = 1;
                ESP_LOGW("MP3", "Sample rate changes to %d Hz in the stream: still converting from %d Hz",
                         mp3frameInfo.samprate, rsRate);
            }
            int nSamps = mp3frameInfo.outputSamps;
            if(mp3frameInfo.nChans == 1 && nSamps <= 1152)
            {
                // the player reads 16 bit stereo frames: duplicate mono samples into left and
                // right (from the end, in place), or a mono sample plays an octave too high
                for(int i = nSamps - 1; i >= 0; i--){
                    output[2 * i + 1] = output[i];
                    output[2 * i] = output[i];
                }
                nSamps *= 2;
            }
            if(nSamps != 0 && rsRate)
            {
                int n = resampler_process(&rs, output, nSamps / 2, rsOut, rsCap);
                f_write(rawOut, rsOut, n * 4, &nWrite);
            }
            else if(nSamps != 0)
            {
                f_write(rawOut, output, nSamps*2, &nWrite);
                //ESP_LOGI("MP3", "Number of output samples decoded %d", mp3frameInfo.outputSamps)
            }
        }else{
            ESP_LOGI("MP3", "Error %d", err);
        }

    }
    while(!err && bytesLeft > 0);

    if(rsRate){
        UINT nWrite;
        int n = resampler_finish(&rs, rsOut, rsCap);   // the last frames held back
        f_write(rawOut, rsOut, n * 4, &nWrite);
    }
    free(rsOut);

    MP3FreeDecoder(decoder);
    return atOutRate;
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
    long pos = 0;
    if(fread(h, 1, 10, f) == 10 && memcmp(h, "ID3", 3) == 0)   // skip an ID3v2 tag
        pos = 10 + ((h[6] & 0x7f) << 21 | (h[7] & 0x7f) << 14 | (h[8] & 0x7f) << 7 | (h[9] & 0x7f));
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
    bool in_open = false, out_open = false;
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
    out_open = true;

    // in PSRAM (the SD driver copies through a small DMA buffer of its own); the two FILs
    // above stay internal: their sector buffers are the SD card's DMA buffers
    input = heap_caps_malloc(MAX_FRAME_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if(input == NULL) input = malloc(MAX_FRAME_SIZE);
    if(input == NULL){
        ESP_LOGE("MP3", "Out of memory for the frame buffer");
        goto done;
    }
    ev.event = EV_DECODING_PROGRESS;
    ev.event_data = (void*)progress;
    xQueueSend(ui_ev_queue, &ev, portMAX_DELAY);

    int atOutRate = decode(fin, fout, mp3FileSize);
    free(input);
    input = NULL;

    f_close(fin);
    f_close(fout);
    in_open = out_open = false;
    if(atOutRate) mark_converted(params->id);
    ESP_LOGI("MP3", "Decoder task: %u bytes of its stack never used", (unsigned)uxTaskGetStackHighWaterMark(NULL));

done:
    if(in_open) f_close(fin);
    if(out_open) f_close(fout);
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
