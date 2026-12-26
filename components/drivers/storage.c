#include <stdio.h>
#include <string.h>
#include <sys/unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include "esp_err.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "driver/sdmmc_host.h"
#include "driver/sdspi_host.h"
#include "sdmmc_cmd.h"
#include "fileio.h"
#include "cJSON.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "card_retry.h"
#include "sd_protocol_defs.h"
#include "soc/sdmmc_struct.h"
#if CONFIG_STRAEMPLER_TEST_HARNESS
#include <stdatomic.h>
#include "soc/io_mux_reg.h"
#endif

static sdmmc_card_t *sd_card;   // the mounted one
static sdmmc_host_t host;       // as it was started, for starting it again
static sdmmc_slot_config_t slot_config;

/* ------------------------------------------ a card that stops is started again (card_retry.h) */

esp_err_t __real_sdmmc_read_sectors(sdmmc_card_t *card, void *dst, size_t start, size_t count);
esp_err_t __real_sdmmc_write_sectors(sdmmc_card_t *card, const void *src, size_t start, size_t count);

typedef struct {
    void *in;                   // NULL: a write
    const void *out;
    size_t start, count;
} sectors_t;

#if CONFIG_STRAEMPLER_TEST_HARNESS
static _Atomic int cut;
void cardCut(int reads) { atomic_store(&cut, reads); }
#endif

#define READ_TIMEOUT_MS 300     // the driver waits this long for a sign of the controller (else 1 s; the card has 100 ms)
#define ASK_TIMEOUT_MS 100

static int card_access(void *arg)
{
    const sectors_t *s = arg;
    sd_card->host.command_timeout_ms = s->in ? READ_TIMEOUT_MS : 0;     // (a write: the driver's own, up to 5 s)
#if CONFIG_STRAEMPLER_TEST_HARNESS
    // a true fault: the controller's data line taken off its pin during a read (never a write)
    if (s->in && atomic_load(&cut) > 0)
    {
        atomic_fetch_sub(&cut, 1);
        PIN_FUNC_SELECT(IO_MUX_GPIO2_REG, FUNC_GPIO2_GPIO2);
        const esp_err_t e = __real_sdmmc_read_sectors(sd_card, s->in, s->start, s->count);
        PIN_FUNC_SELECT(IO_MUX_GPIO2_REG, FUNC_GPIO2_HS2_DATA0);
        return e;
    }
#endif
    return s->in ? __real_sdmmc_read_sectors(sd_card, s->in, s->start, s->count)
                 : __real_sdmmc_write_sectors(sd_card, s->out, s->start, s->count);
}

static bool card_fault(int err)
{
    return err != ESP_ERR_NO_MEM && err != ESP_ERR_INVALID_ARG && err != ESP_ERR_INVALID_SIZE && err != ESP_ERR_NOT_SUPPORTED;
}

static bool card_state(int *state)
{
    sdmmc_command_t ask = { .opcode = MMC_SEND_STATUS, .arg = MMC_ARG_RCA(sd_card->rca), .flags = SCF_CMD_AC | SCF_RSP_R1, .timeout_ms = ASK_TIMEOUT_MS };
    if (host.do_transaction(host.slot, &ask) != ESP_OK || ask.error != ESP_OK) return false;
    *state = MMC_R1_CURRENT_STATE(ask.response);
    return true;
}

static bool card_answers(void)
{
    int state;
    return card_state(&state) || card_state(&state);
}

esp_err_t sdmmc_host_reset(void);       // (the driver's own: resets controller, DMA and FIFO and waits for them)

// The driver stops a transfer that failed, but resets the controller only when it is started. The registers are kept, but
// not what the clock commands gave to the controller's inside: without the clock set again no command has an answer
static card_start_t controller_start(void)
{
    ESP_LOGW("SD", "rintsts %08x status %08x ctrl %08x idsts %08x bytes %u/%u", (unsigned)SDMMC.rintsts.val, (unsigned)SDMMC.status.val,
             (unsigned)SDMMC.ctrl.val, (unsigned)SDMMC.idsts.val, (unsigned)SDMMC.tcbcnt, (unsigned)SDMMC.tbbcnt);
    if (sdmmc_host_reset() != ESP_OK) return CARD_START_FAILED;
    SDMMC.bmod.sw_reset = 1;
    if (sdmmc_host_set_card_clk(host.slot, sd_card->max_freq_khz) != ESP_OK) return CARD_START_FAILED;
    int state;
    if (!card_state(&state)) return CARD_START_FAILED;
    if (state == 5 || state == 6)       // a card still in the middle of a transfer has to be told that it is over
    {
        sdmmc_command_t end = { .opcode = MMC_STOP_TRANSMISSION, .flags = SCF_CMD_AC | SCF_RSP_R1B, .timeout_ms = ASK_TIMEOUT_MS };
        host.do_transaction(host.slot, &end);
    }
    return CARD_STARTED;
}

static card_start_t card_start(card_level_t level, bool ask)
{
    static sdmmc_card_t fresh;  // (too large for the stacks of the tasks that read)
    if (level == CARD_CONTROLLER) return controller_start();
    if (level == CARD_ALL)
    {
        sdmmc_host_deinit_slot(host.slot);      // (an error: it was not started, the last try got no further)
        esp_err_t err = sdmmc_host_init();
        if (err == ESP_OK) err = sdmmc_host_init_slot(host.slot, &slot_config);
        if (err == ESP_OK) err = sdmmc_host_set_card_clk(host.slot, SDMMC_FREQ_PROBING);
        if (err != ESP_OK)
        {
            ESP_LOGE("SD", "Starting the ESP32's side failed (0x%x)", err);
            return CARD_START_FAILED;
        }
    }
    if (ask && !card_answers()) return CARD_GONE;
    const esp_err_t err = sdmmc_card_init(&host, &fresh);
    if (err != ESP_OK)
    {
        ESP_LOGE("SD", "Starting the card failed (0x%x)", err);
        return CARD_START_FAILED;
    }
    const sdmmc_cid_t *a = &fresh.cid, *b = &sd_card->cid;
    if (a->serial != b->serial || a->mfg_id != b->mfg_id || a->oem_id != b->oem_id || a->date != b->date ||
        fresh.csd.capacity != sd_card->csd.capacity) return CARD_GONE;
    *sd_card = fresh;
    ESP_LOGI("SD", "Started again; stack left %u", (unsigned)uxTaskGetStackHighWaterMark(NULL));
    return CARD_STARTED;
}

static uint32_t card_ms(void) { return esp_timer_get_time() / 1000; }
static void card_wait(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms) + 1); }

static const card_ops_t card_ops = { card_access, card_fault, card_answers, card_start, card_ms, card_wait };

// The file system calls these (--wrap in CMakeLists.txt)
esp_err_t __wrap_sdmmc_read_sectors(sdmmc_card_t *card, void *dst, size_t start, size_t count)
{
    if (!sd_card || card != sd_card) return __real_sdmmc_read_sectors(card, dst, start, count);     // (while it is mounted)
    return cardAccess(&card_ops, &(sectors_t){ .in = dst, .start = start, .count = count });
}

esp_err_t __wrap_sdmmc_write_sectors(sdmmc_card_t *card, const void *src, size_t start, size_t count)
{
    if (!sd_card || card != sd_card) return __real_sdmmc_write_sectors(card, src, start, count);
    return cardAccess(&card_ops, &(sectors_t){ .out = src, .start = start, .count = count });
}

void mountSDStorage(){
    ESP_LOGI("SD", "Initializing SD card");
    host = (sdmmc_host_t)SDMMC_HOST_DEFAULT();

    // To use 1-line SD mode, uncomment the following line:
    host.flags = SDMMC_HOST_FLAG_1BIT;

    // This initializes the slot without card detect (CD) and write protect (WP) signals.
    // Modify slot_config.gpio_cd and slot_config.gpio_wp if your board has these signals.
    slot_config = (sdmmc_slot_config_t)SDMMC_SLOT_CONFIG_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
        esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 10,
        .allocation_unit_size = 8192
    };
    
    sdmmc_card_t* card;
    esp_err_t ret = esp_vfs_fat_sdmmc_mount("/sdcard", &host, &slot_config, &mount_config, &card);

    if (ret != ESP_OK) {
        if (ret == ESP_FAIL) {
            ESP_LOGE("SD", "Failed to mount filesystem. "
                "If you want the card to be formatted, set format_if_mount_failed = true.");
        } else {
            ESP_LOGE("SD", "Failed to initialize the card (%d). "
                "Make sure SD card lines have pull-up resistors in place.", ret);
        }
        return;
    }
    sd_card = card;

    checkSDStructure();

    // Card has been initialized, print its properties
    sdmmc_card_print_info(stdout, card);
}

void unmountSDStorage(){
    ESP_LOGI("SD", "Unmounting SD card");
    sdmmc_card_t *card = sd_card;
    sd_card = NULL;
    esp_vfs_fat_sdcard_unmount("/sdcard", card);
}