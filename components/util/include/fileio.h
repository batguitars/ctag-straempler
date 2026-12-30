#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "list.h"
#include "cJSON.h"
#include "ff.h"

// the card's true size in bytes if its file system goes past its end (a larger card's image copied onto it, or
// a false card): writing fails once the room that is there is used up. 0: it fits, or the size is not known
uint64_t cardTooSmall(const FATFS *fs);

/**
 * @brief Get the Files In Dir object
 * 
 * @param list 
 * @param directory 
 * @param ext 
 */
void getFilesInDir(list_t *list, const char *directory, const char *ext);

/**
 * @brief 
 * 
 * @param fileName 
 * @return cJSON* 
 */
cJSON* readJSONFileAsCJSON(const char *fileName);

// an upload into /usr (rest-api.c): its RAW while it arrives, and once it is complete but
// not in the old one's place yet
#define UPLOAD_PART_EXT ".UPL"
#define UPLOAD_DONE_EXT ".UPN"
void poolTitle(const char *id, char *out, size_t len);      // a Freesound sound's title ("": none), kept in memory
bool putFileInPlace(const char *part, const char *file);     // <name>.UPL, complete, becomes file (VFS paths)

/**
 * @brief Replaces a file as a whole: after a failure or a power cut it is the old one or the
 *        new one, never a part (checkSDStructure finishes an interrupted one)
 * 
 * @param fileName 
 * @param data 
 * @return false: not written, the old file is kept
 */
bool writeJSONFile(const char *fileName, const char* data);
bool writeJSONObject(const char *fileName, const cJSON *obj);
// before reading one outside the folders checkSDStructure looks through: finishes a save the power cut
void recoverJSONFile(const char *fileName);

/**
 * @brief 
 * 
 * @param file 
 * @return int 
 */
int fileExists(const char *file);

/**
 * @brief Get the File Size object
 * 
 * @param file 
 * @return int 
 */
int getFileSize(const char *file);

/**
 * @brief 
 * 
 * @param data 
 */
void parseJSONAudioTags(cJSON* data);

/**
 * @brief 
 * 
 * @param file      path to file
 * @return int      return 1 if successful, 0 otherwise
 */
int deleteFile(const char* file);

/**
 * @brief Prints internal/external available heap
 * 
 * @param c 
 */
void printHeapInfo(const char* c);

/**
 * @brief Checks structure of SD card, data folders and cfg files
 * 
 */
void checkSDStructure();

/**
 * @brief Repairs config json file and erases file in doubt if it exists
 * 
 * @param id -> voice id
 */
// creates /sdcard/SILENCE.RAW if it is missing or empty
void ensureSilenceFile(void);