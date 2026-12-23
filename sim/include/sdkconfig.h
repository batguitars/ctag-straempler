/* Simulator: the firmware's configuration. sdkconfig_gen.h is generated at configure time
 * from the project's sdkconfig (or sdkconfig.defaults), so e.g. FatFS long file names and
 * the FreeRTOS tick rate match the firmware. Fallbacks below cover keys it may lack. */
#pragma once
#include "sdkconfig_gen.h"
#ifndef CONFIG_FREERTOS_HZ
#define CONFIG_FREERTOS_HZ 100
#endif
/* ESP-IDF's defaults, which a minimal sdkconfig.defaults leaves out (as CI builds from it) */
#ifndef CONFIG_FATFS_MAX_LFN
#define CONFIG_FATFS_MAX_LFN 255
#endif
#if !defined(CONFIG_FATFS_API_ENCODING_ANSI_OEM) && !defined(CONFIG_FATFS_API_ENCODING_UTF_8) && !defined(CONFIG_FATFS_API_ENCODING_UTF_16)
#define CONFIG_FATFS_API_ENCODING_ANSI_OEM 1
#endif
#if !defined(CONFIG_FATFS_USE_STRFUNC_NONE) && !defined(CONFIG_FATFS_USE_STRFUNC_WITHOUT_CRLF_CONV) && !defined(CONFIG_FATFS_USE_STRFUNC_WITH_CRLF_CONV)
#define CONFIG_FATFS_USE_STRFUNC_NONE 1
#endif
#ifndef CONFIG_FATFS_VOLUME_COUNT
#define CONFIG_FATFS_VOLUME_COUNT 2
#endif
#ifndef CONFIG_FATFS_CODEPAGE
#define CONFIG_FATFS_CODEPAGE 437
#endif
#ifndef CONFIG_FATFS_TIMEOUT_MS
#define CONFIG_FATFS_TIMEOUT_MS 10000
#endif
#ifndef CONFIG_FATFS_FS_LOCK
#define CONFIG_FATFS_FS_LOCK 10   /* as on the module: no writing to a file that is open */
#endif
#ifndef CONFIG_FATFS_PER_FILE_CACHE
#define CONFIG_FATFS_PER_FILE_CACHE 1
#endif
#ifndef CONFIG_FATFS_USE_FASTSEEK
#define CONFIG_FATFS_USE_FASTSEEK 1
#endif
#ifndef CONFIG_FATFS_USE_LABEL
#define CONFIG_FATFS_USE_LABEL 0
#endif
#ifndef CONFIG_WL_SECTOR_SIZE
#define CONFIG_WL_SECTOR_SIZE 4096
#endif
#ifndef CONFIG_FATFS_DONT_TRUST_FREE_CLUSTER_CNT
#define CONFIG_FATFS_DONT_TRUST_FREE_CLUSTER_CNT 0
#endif
#ifndef CONFIG_FATFS_DONT_TRUST_LAST_ALLOC
#define CONFIG_FATFS_DONT_TRUST_LAST_ALLOC 0
#endif
#ifndef CONFIG_FATFS_USE_DYN_BUFFERS
#define CONFIG_FATFS_USE_DYN_BUFFERS 0
#endif
