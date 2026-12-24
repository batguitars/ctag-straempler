#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include <time.h>
#include <sys/time.h>
#include "ui.h"
#include "ui_events.h"
#include "storage.h"
#include "gpio.h"
#include "pin_defs.h"
#include "tft.h"
#include "menu.h"
#include "menutft.h"
#include "freesound.h"
#include "mp3.h"
#include "wifi.h"
#include "c_timeutils.h"
#include "timer_utils.h"
#include "audio.h"
#include "rest-api.h"
#include "display.h"
#include "testharness.h"
#include "game.h"
#include "esp_timer.h"
#include "menu_utils.h"
#include "menu_config.h"

#define SPI_BUS TFT_HSPI_HOST

static TaskHandle_t *ui_task;
static QueueHandle_t ui_ev_queue = NULL;
static QueueHandle_t ui_param_queue_v1 = NULL;
static QueueHandle_t ui_param_queue_v0 = NULL;
static QueueHandle_t effect_param_queue = NULL;
static QueueHandle_t pbs_state_queue_v0 = NULL;
static QueueHandle_t pbs_state_queue_v1 = NULL;
static QueueHandle_t mode_queue_v0 = NULL;
static QueueHandle_t mode_queue_v1 = NULL;
static QueueHandle_t matrix_event_queue = NULL;

// when an encoder event happened (esp_timer's time): the queue may have waited for a busy
// screen, so its handling says nothing about how fast or how long the button was pressed
static int64_t happened_us(const ui_ev_ts_t *ev)
{
    const int64_t now = esp_timer_get_time();
    return now - (uint32_t)((uint32_t)now - (uint32_t)(uintptr_t)ev->event_data);
}

static void ui_ev_loop(void* pvParams)
{
    ui_handler_param_t *params = pvParams;
    QueueHandle_t ui_evt_queue = params->ui_evt_queue;
    ui_ev_ts_t ev;
    int64_t btn_us = esp_timer_get_time();      // the button's last edge that counted

    // the boot logo stays until the audio is ready (start-up done, the radio's first
    // connection over: main.c), then the main screen; events meanwhile wait in the queue
    while (!audioReady()) vTaskDelay(pdMS_TO_TICKS(50));
    menuShowMain();

    for(;;) {
        // the game's frame, if due: after the event before it, so that it counts in this frame
        if(gameActive() && !gameFrame()) menuProcessEvent(EV_GAME_LEAVE, NULL);
        // while a long line scrolls, this task wakes every 50 ms to move it on
        // (the game: when its next frame is due, at least a tick, so the other tasks run too)
        const TickType_t wait = gameActive() ? pdMS_TO_TICKS(gameWaitMs()) + 1
                              : menuTFTScrolling() ? pdMS_TO_TICKS(50) : portMAX_DELAY;
        const bool got = xQueueReceive(ui_evt_queue, &ev, wait);
        if(!screensaverActive()) menuTFTScrollTick();
        if(got) {
            
            static ui_ev_t btn_state = EV_NONE, btn_serviced = 0; 
            // the screensaver takes the encoder action that wakes it up
            if((ev.event == EV_ENC1_FWD || ev.event == EV_ENC1_BWD ||
                ev.event == EV_ENC1_BT_DWN || ev.event == EV_ENC1_BT_UP) && screensaverInput(ev.event))
                continue;
            if(ev.event == EV_TIMER_REPEATING_SLOW) screensaverTick();
            if(ev.event == EV_SCREENSAVER_START){ menuTFTListForget(); menuTFTScrollStop(); screensaverStart(); continue; }
            if(ev.event == EV_SCREENSAVER_STOP){ screensaverStop(); continue; }
            if(ev.event == EV_SET_APIKEY){
                // here, as this task makes all of CONFIG.JSN's changes while the module runs
                restAPIKeyStored(menuStoreApiKey((const char *)ev.event_data));
                free(ev.event_data);
                continue;
            }
            if(ev.event == EV_EDIT_SOUND){
                restAPIEditAnswer(menuEditSound((const edit_sound_t *)ev.event_data));
                free(ev.event_data);
                continue;
            }
            if(ev.event == EV_SET_SLOT){        // here for the same reason
                restAPISlotAnswer(menuSetSlot((const set_slot_t *)ev.event_data));
                free(ev.event_data);
                continue;
            }
            if(ev.event == EV_ENC1_FWD || ev.event == EV_ENC1_BWD) encoderClick((uint32_t)(uintptr_t)ev.event_data);
            switch(ev.event){
                case EV_ENC1_FWD:
                    if(gameActive()) gameTurn(1, (uint32_t)(uintptr_t)ev.event_data);
                    else menuProcessEvent(EV_FWD, NULL);
                    break;
                case EV_ENC1_BWD:
                    if(gameActive()) gameTurn(-1, (uint32_t)(uintptr_t)ev.event_data);
                    else menuProcessEvent(EV_BWD, NULL);
                    break;
                case EV_ENC1_BT_DWN: {
                    const int64_t at = happened_us(&ev);
                    if(at - btn_us < 120000 || btn_state == EV_ENC1_BT_DWN) break;     // bounce
                    btn_us = at;
                    btn_state = EV_ENC1_BT_DWN;
                    btn_serviced = 0;
                    if(gameActive()){       // at once, and nothing for the menus on release
                        btn_serviced = 1;
                        gameButton(true, at);
                        break;
                    }
                    setTimerSingleShot(longPressMs(), ui_ev_queue);
                    break;
                }
                case EV_ENC1_BT_UP: {
                    const int64_t at = happened_us(&ev), held = at - btn_us;
                    if(gameActive()) gameButton(false, at);
                    if(held < 20000 || btn_state == EV_ENC1_BT_UP) break;       // bounce
                    btn_us = at;
                    btn_state = EV_ENC1_BT_UP;
                    if(!btn_serviced){
                        btn_serviced = 1;
                        // (long, when the press was handled so late that its timer still runs)
                        const bool is_long = held >= longPressMs() * 1000;
                        // the page it opens need not wait for its list as long as a long press takes
                        if(!is_long && longPressMs() > UI_LIST_MS)
                            setTimerSingleShot(held < (UI_LIST_MS - 20) * 1000 ? UI_LIST_MS - (int)(held / 1000) : 20, ui_ev_queue);
                        menuProcessEvent(is_long ? EV_LONG_PRESS : EV_SHORT_PRESS, NULL);
                    }
                    break;
                }
                case EV_TIMER_ONE_SHOT:
                    // (not when it is the press before's timer, which ended just as this press
                    // came: 20 ms, as the timer counts in ticks of 10 ms)
                    if(!btn_serviced && esp_timer_get_time() - btn_us >= (longPressMs() - 20) * 1000){
                        btn_serviced = 1;
                        menuProcessEvent(EV_LONG_PRESS, NULL);
                    }
                    menuProcessEvent(EV_TIMER_COMPLETE, NULL);
                    break;
                default:
                    menuProcessEvent(ev.event, ev.event_data);
                    break;
            }
        }
    }
    vTaskDelete(NULL);
}

void configDisplay(){
    esp_err_t ret;
    // set up TFT
    TFT_PinsInit();
    // ====  CONFIGURE SPI DEVICES(s)  ====================================================================================

    spi_lobo_device_handle_t spi;
    
    spi_lobo_bus_config_t buscfg={
        .miso_io_num=SPI_TFT_MISO_PIN,				// set SPI MISO pin
        .mosi_io_num=SPI_TFT_MOSI_PIN,				// set SPI MOSI pin
        .sclk_io_num=SPI_TFT_SCK_PIN,				// set SPI CLK pin
        .quadwp_io_num=-1,
        .quadhd_io_num=-1,
        .max_transfer_sz = 6*1024,
    };
    spi_lobo_device_interface_config_t devcfg={
        .clock_speed_hz=8000000,                // Initial clock out at 8 MHz
        .mode=0,                                // SPI mode 0
        .spics_io_num=-1,                       // we will use external CS pin
        .spics_ext_io_num=SPI_TFT_CS_PIN,           // external CS pin
        .flags=LB_SPI_DEVICE_HALFDUPLEX,           // ALWAYS SET  to HALF DUPLEX MODE!! for display spi
    };
    vTaskDelay(500 / portTICK_PERIOD_MS);
    // ==== Initialize the SPI bus and attach the LCD to the SPI bus ====

	ret=spi_lobo_bus_add_device(SPI_BUS, &buscfg, &devcfg, &spi);
    assert(ret==ESP_OK);
	printf("SPI: display device added to spi bus (%d)\r\n", SPI_BUS);
	disp_spi = spi;

	// ==== Test select/deselect ====
	ret = spi_lobo_device_select(spi, 1);
    assert(ret==ESP_OK);
	ret = spi_lobo_device_deselect(spi);
    assert(ret==ESP_OK);

	printf("SPI: attached display device, speed=%" PRIu32 "\r\n", spi_lobo_get_speed(spi));
    printf("SPI: bus uses native pins: %s\r\n", spi_lobo_uses_native_pins(spi) ? "true" : "false");
    
    printf("SPI: display init...\r\n");
    TFT_display_init();
    printf("OK\r\n");
	
	// ---- Detect maximum read speed ----
	max_rdclock = find_rd_speed();
	printf("SPI: Max rd speed = %" PRIu32 "\r\n", max_rdclock);

    // ==== Set SPI clock used for display operations ====
	spi_lobo_set_speed(spi, DEFAULT_SPI_CLOCK);
    printf("SPI: Changed speed to %" PRIu32 "\r\n", spi_lobo_get_speed(spi));
    TFT_setGammaCurve(DEFAULT_GAMMA_CURVE);
	TFT_setRotation(LANDSCAPE_FLIP);
	TFT_setFont(DEFAULT_FONT, NULL);
    TFT_resetclipwin();
    _fg = TFT_CYAN;
    //TFT_print("Freesound Sampler", CENTER, CENTER); 
    struct stat st = {0};
    if (stat("/sdcard/bootlogo.bmp", &st) != -1) {
        //ESP_LOGE("Boot", "logo file %s", "/sdcard/bootlogo.bmp");
        // up until the audio is ready (ui_ev_loop draws the main screen then)
        TFT_bmp_image(CENTER, CENTER, 0, "/sdcard/bootlogo.bmp", NULL, 0);
#ifdef STRAEMPLER_SIM
        // the simulator has no start-up time (no flash, no radio): its audio is ready at once,
        // so the logo is held 3 s, as the module did before 2026-12-16 (the tests' timing)
        vTaskDelay(3000 / portTICK_PERIOD_MS);
#endif
    }
    
}

// the menus' ticks, from esp_timer's task (tasks of their own took 4.5 KB of internal RAM). They never
// wait there: with the queue full the screen is busy, and the next tick will do
static void tick_cb(void *event){
    ui_ev_ts_t ev = {.event = (ui_ev_t)(intptr_t)event};
    xQueueSend(ui_ev_queue, &ev, 0);
}

static void startTick(const char *name, ui_ev_t event, int ms){
    esp_timer_handle_t t;
    const esp_timer_create_args_t args = {.callback = tick_cb, .arg = (void *)(intptr_t)event, .name = name, .skip_unhandled_events = true};
    ESP_ERROR_CHECK( esp_timer_create(&args, &t) );
    ESP_ERROR_CHECK( esp_timer_start_periodic(t, ms * 1000) );
}

void initUI(){
    //Init queue size
    ui_param_queue_v0 = xQueueCreate(1, sizeof( param_data_t));
    ui_param_queue_v1 = xQueueCreate(1, sizeof( param_data_t));
    effect_param_queue = xQueueCreate(1, sizeof(effect_data_t));
    pbs_state_queue_v0 = xQueueCreate(1, sizeof(bool));
    pbs_state_queue_v1 = xQueueCreate(1, sizeof(bool));
    mode_queue_v0 = xQueueCreate(1, sizeof(play_state_data_t));
    mode_queue_v1 = xQueueCreate(1, sizeof(play_state_data_t));
    matrix_event_queue = xQueueCreate(MTX_SOURCES + 2, sizeof(matrix_event_t));      // (a preset sends every row)
    ui_ev_queue = xQueueCreate(64, sizeof(ui_ev_ts_t));
    ui_handler_param_t *params = calloc(1, sizeof(ui_handler_param_t));
    params->ui_evt_queue = ui_ev_queue;
    params->user_data = NULL;

    mountSDStorage();
    configDisplay();
    initGPIO(ui_ev_queue);
    
    initAudio(ui_param_queue_v0, ui_param_queue_v1, effect_param_queue, 
        pbs_state_queue_v0, pbs_state_queue_v1, mode_queue_v0, mode_queue_v1, 
        matrix_event_queue, ui_ev_queue);

    initMenu(ui_param_queue_v0, ui_param_queue_v1, effect_param_queue, pbs_state_queue_v0, pbs_state_queue_v1, mode_queue_v0, mode_queue_v1, matrix_event_queue, ui_ev_queue);

    //xTaskCreatePinnedToCore(ui_task, "ui_task", usStackDepth, params, 10, gpio_task, 1);
    xTaskCreatePinnedToCore(ui_ev_loop, "ui_ev_loop", 4096*2, params, 11, ui_task, 0);
    
    //initGPIO(ui_ev_queue, au_q);
    startTick("tick_slow", EV_TIMER_REPEATING_SLOW, 1000);
    startTick("tick_fast", EV_TIMER_REPEATING_FAST, 300);
    
    initWifi();
    freesoundInit(ui_ev_queue);
    initMP3Engine(ui_ev_queue);
    startRestAPI(ui_ev_queue);

    // test builds only (sdkconfig.test): commands from the serial console
    TH_START(ui_ev_queue);
}