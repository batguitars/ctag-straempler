#include "preset.h"

// a bank's file from its name (its own name on the card may be longer than the menus allow)
static void bankPath(char *path, size_t size, const char *name){
    snprintf(path, size, "/sdcard/banks/%s.JSN", name);
}

// a preset's name, "" when it has none (a damaged bank)
static const char *presetNameOf(const cJSON *preset){
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(preset, "presetName");
    return cJSON_IsString(name) ? name->valuestring : "";
}

bool initBank(char* fileName){       // false: not written
    char buf[20];
    cJSON *val;

    cJSON *root = cJSON_CreateObject();
    cJSON *rootArray = cJSON_CreateArray();
    cJSON_AddItemToObject(root, "bank", rootArray);

    cJSON *preset = cJSON_CreateObject();
    cJSON_AddItemToArray(rootArray, preset);

    //add name
    val = cJSON_CreateString ("Init");
    cJSON_AddItemToObject(preset, "presetName", val);

    cJSON *paramData = cJSON_CreateObject();
    cJSON_AddItemToObject(preset, "paramData", paramData);
    cJSON *voiceParamArray = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "voiceParameters", voiceParamArray);
   
    for(int i=0; i<2; i++){
        cJSON* paramObject = cJSON_CreateObject();
        val = cJSON_CreateString (itoa(false, buf, 10));
        cJSON_AddItemToObject(paramObject, "trig_mode_latch", val); 
        val = cJSON_CreateString (itoa(100, buf, 10));
        cJSON_AddItemToObject(paramObject, "volume", val);  
        val = cJSON_CreateString (itoa(0, buf, 10));
        cJSON_AddItemToObject(paramObject, "pan", val);
        val = cJSON_CreateString (itoa(12, buf, 10));
        cJSON_AddItemToObject(paramObject, "pitch", val);
        val = cJSON_CreateString (itoa(0, buf, 10));
        cJSON_AddItemToObject(paramObject, "pitch_cv_active", val);
        val = cJSON_CreateString (itoa(16384, buf, 10));
        cJSON_AddItemToObject(paramObject, "playback_speed", val);
        val = cJSON_CreateString (itoa(0, buf, 10));
        cJSON_AddItemToObject(paramObject, "delay_send", val);
        if(i){
            val = cJSON_CreateString (itoa(1, buf, 10));
            cJSON_AddItemToObject(paramObject, "pbs_state", val);
            val = cJSON_CreateString (itoa(SINGLE, buf, 10));
            cJSON_AddItemToObject(paramObject, "play_state", val);
        }else{
            val = cJSON_CreateString (itoa(1, buf, 10));
            cJSON_AddItemToObject(paramObject, "pbs_state", val);
            val = cJSON_CreateString (itoa(SINGLE, buf, 10));
            cJSON_AddItemToObject(paramObject, "play_state", val);
        }
        val = cJSON_CreateString (itoa(0, buf, 10));
        cJSON_AddItemToObject(paramObject, "dist_drive", val);
        val = cJSON_CreateString (itoa(0, buf, 10));
        cJSON_AddItemToObject(paramObject, "dist_active", val);
        val = cJSON_CreateString (itoa(0, buf, 10));
        cJSON_AddItemToObject(paramObject, "filter_is_active", val);
        // (the filter's other settings: their defaults when loaded)
        val = cJSON_CreateString (itoa(msLut[1], buf, 10));
        cJSON_AddItemToObject(paramObject, "adsr_attack", val);
        val = cJSON_CreateString (itoa(msLut[138], buf, 10));
        cJSON_AddItemToObject(paramObject, "adsr_decay", val);
        val = cJSON_CreateString (itoa(100, buf, 10));
        cJSON_AddItemToObject(paramObject, "adsr_sustain", val);
        val = cJSON_CreateString (itoa(msLut[192], buf, 10));
        cJSON_AddItemToObject(paramObject, "adsr_release", val);

        cJSON *arr = cJSON_CreateArray();
        cJSON_AddItemToObject(paramObject, "envelope_indices", arr);
        val = cJSON_CreateString (itoa(1, buf, 10));
        cJSON_AddItemToArray(arr, val);
        val = cJSON_CreateString (itoa(138, buf, 10));
        cJSON_AddItemToArray(arr, val);
        val = cJSON_CreateString (itoa(192, buf, 10));
        cJSON_AddItemToArray(arr, val);

        val = cJSON_CreateString (itoa(SINGLE, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_mode", val);
        val = cJSON_CreateString (itoa(0, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_start", val);
        val = cJSON_CreateString (itoa(0, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_loop_start", val);
        val = cJSON_CreateString (itoa(800, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_loop_end", val);
        val = cJSON_CreateString (itoa(0, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_loop_position", val);
        val = cJSON_CreateString (itoa(800, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_loop_length", val);

        cJSON_AddItemToArray(voiceParamArray, paramObject);
    }

    cJSON *efx = cJSON_CreateObject();
    cJSON_AddItemToObject(paramData, "effectsParameters", efx);

    //delay parameters
    val = cJSON_CreateString (itoa(0, buf, 10));
    cJSON_AddItemToObject(efx, "delay_is_active", val);
    val = cJSON_CreateString (itoa(250, buf, 10));
    cJSON_AddItemToObject(efx, "delay_time", val);
    val = cJSON_CreateString (itoa(64, buf, 10));
    cJSON_AddItemToObject(efx, "delay_pan", val);
    val = cJSON_CreateString (itoa(0, buf, 10));
    cJSON_AddItemToObject(efx, "delay_mode", val);
    val = cJSON_CreateString (itoa(32, buf, 10));
    cJSON_AddItemToObject(efx, "delay_feedback", val);
    val = cJSON_CreateString (itoa(50, buf, 10));
    cJSON_AddItemToObject(efx, "delay_volume", val);

    //extin parameters
    val = cJSON_CreateString (itoa(0, buf, 10));
    cJSON_AddItemToObject(efx, "extin_is_active", val);
    val = cJSON_CreateString (itoa(100, buf, 10));
    cJSON_AddItemToObject(efx, "extin_volume", val);
    val = cJSON_CreateString (itoa(0, buf, 10));
    cJSON_AddItemToObject(efx, "extin_pan", val);
    val = cJSON_CreateString (itoa(0, buf, 10));
    cJSON_AddItemToObject(efx, "extin_delay_send", val);

    cJSON *modMatrixArray = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "modMatrixParameters", modMatrixArray);
    for(int i = 0; i < CV_JACKS; i++)
    {
        cJSON* matrixObject = cJSON_CreateObject();
        val = cJSON_CreateString (itoa(0, buf, 10));
        cJSON_AddItemToObject(matrixObject, "amount", val);  
        
        if(i == 0) val = cJSON_CreateString (itoa(MTX_V0_PITCH, buf, 10));
        else if(i == 1) val = cJSON_CreateString (itoa(MTX_V1_PITCH, buf, 10));
        else val = cJSON_CreateString (itoa(MTX_NONE, buf, 10));

        cJSON_AddItemToObject(matrixObject, "destination", val);  
        cJSON_AddItemToArray(modMatrixArray, matrixObject);
    }

    char* s = cJSON_PrintUnformatted(root);
    const bool ok = s != NULL && writeJSONFile(fileName, s);
    free(s);
    cJSON_Delete(root);
    ESP_LOGI("UI", "New bank %s: %s", fileName, ok ? "stored" : "not written");
    return ok;
}

bool saveBank(cJSON* root, char* fileName, preset_action_t action){     // false: not written
    bool ok = false;
    //ESP_LOGI("PRESET", "Saving bank to %s...", fileName);
    char fn[96];
    char* buf;
    buf = cJSON_PrintUnformatted(root);
    if( buf != NULL){   
        bankPath(fn, sizeof(fn), fileName);
        ok = writeJSONFile(fn, buf);
        free(buf);
    }else{
        ESP_LOGE("PRESET", "JSON char array is NULL");
    }
    if(action == DELETE_JSON)cJSON_Delete(root);    // (also when it could not be printed)
    return ok;
}

int deleteBank(const char* fileName){
    char fn[96];
    bankPath(fn, sizeof(fn), fileName);
    return deleteFile(fn);
}

cJSON* getPresetByName(const char* presetName, cJSON* root){
    if(root == NULL) return NULL;
    cJSON* element = NULL;
    cJSON* bank = cJSON_GetObjectItemCaseSensitive(root, "bank");
    //Iterate over preset objects in bank array
    cJSON_ArrayForEach(element, bank){
        if(cJSON_IsObject(element) && strcmp(presetNameOf(element), presetName) == 0)
            return cJSON_DetachItemViaPointer(bank, element);
    }
    // (not found: the bank stays in root, which the caller deletes; deleting it here as well
    // freed it twice)
    return NULL;
}

int getPresetIndex(const char* presetName, cJSON* root){
    if(root == NULL) return -1;
    cJSON* element = NULL;
    cJSON* bank = cJSON_GetObjectItemCaseSensitive(root, "bank");
    int i = 0;

    //Iterate over preset objects in bank array
    cJSON_ArrayForEach(element, bank){
        if(cJSON_IsObject(element) && element != NULL){
            if(strcasecmp(presetNameOf(element), presetName) == 0){
                ESP_LOGI("PRESET", "Found preset, returning...");
                return i;
            } 
            i++;
        }
    }    
    return -1;
}

char* getPresetNameAtIndex(cJSON* array, int* preset_index){
    cJSON* element = NULL;
    cJSON* bank = array;
    int i = 0;

    //Iterate over preset objects in bank array
    if(bank != NULL){
        cJSON_ArrayForEach(element, bank){
            if(cJSON_IsObject(element) && element != NULL){
                if(i == *preset_index) return (char*) presetNameOf(element);
                i++;
            }
        }  
    }
    return NULL;
}

void addPreset(cJSON* bank, cJSON* preset){
    cJSON_AddItemToArray(bank, preset);
}

void deletePreset(cJSON* bank, int* preset_index){
    cJSON_DeleteItemFromArray(bank, *preset_index);
}

cJSON* getBankRoot(char* bank_name){
    char fn[96];
    //ESP_LOGI("PRESET", "Getting root object from file %s...", bank_name);
    bankPath(fn, sizeof(fn), bank_name);
    cJSON* root = readJSONFileAsCJSON(fn);
    if(root != NULL) return root;
    ESP_LOGE("PRESET", "Root is NULL");
    return NULL;
}

int validatePresetNameInput(char* presetName, cJSON* bank){
    cJSON* element = NULL;
    //Iterate over preset objects in bank array
    if(bank != NULL){
        cJSON_ArrayForEach(element, bank){
            if(cJSON_IsObject(element)){
                if(strcasecmp(presetNameOf(element), presetName) == 0) return 0;
            }
        }
    }
    return 1;
}