#include "soc/rtc_cntl_reg.h"
#include "soc/rtc_io_reg.h"
#include "soc/rtc.h"
#include "driver/rtc_io.h"
#include "esp_private/rtc_ctrl.h"   // rtc_isr_register
#include "esp32/ulp.h"
#include "esp_rom_sys.h"      // esp_rom_delay_us
#include "ulp_drivers.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/portmacro.h"
#include "esp_log.h"
#include "sdkconfig.h"


extern const uint8_t ulp_drivers_bin_start[] asm("_binary_ulp_drivers_bin_start");
extern const uint8_t ulp_drivers_bin_end[]   asm("_binary_ulp_drivers_bin_end");

const gpio_num_t GPIO_CS1 = GPIO_NUM_4;
const gpio_num_t GPIO_CS0 = GPIO_NUM_32;
const gpio_num_t GPIO_MOSI = GPIO_NUM_13;
const gpio_num_t GPIO_SCLK = GPIO_NUM_12;
const gpio_num_t GPIO_MISO = GPIO_NUM_0;

static QueueHandle_t adcDataQueue = NULL;

static void init_ulp_program()
{
    // A ULP program left running by the last boot is stopped first. The ULP is not reset by a
    // software restart (the harness's reboot, a panic, an update), and this program loops for
    // ever: loading the new copy over it while it runs, and setting up its pins under it, could
    // clock a stray word into the codec, and its entry (the codec's setup) would never run
    // again. Filling its memory with HALT stops it wherever it is; with its wake timer off it
    // stays stopped until ulp_run() below starts the fresh copy at its entry, which sets the
    // codec up as at power-on. (After a power-on there is nothing running: this costs 20 ms.)
    {
        const ulp_insn_t halt[] = { I_HALT() };
        const size_t words = (ulp_drivers_bin_end - ulp_drivers_bin_start) / sizeof(uint32_t);
        for (size_t i = 0; i < words && i < CONFIG_ULP_COPROC_RESERVE_MEM / sizeof(uint32_t); i++)
            RTC_SLOW_MEM[i] = *(const uint32_t *)&halt[0];
        CLEAR_PERI_REG_MASK(RTC_CNTL_STATE0_REG, RTC_CNTL_ULP_CP_SLP_TIMER_EN);
        esp_rom_delay_us(20000);
    }
    ESP_ERROR_CHECK( ulp_load_binary(0, ulp_drivers_bin_start,(ulp_drivers_bin_end - ulp_drivers_bin_start) / sizeof(uint32_t)));

    rtc_gpio_init(GPIO_CS0);
    rtc_gpio_set_direction(GPIO_CS0, RTC_GPIO_MODE_OUTPUT_ONLY);
    rtc_gpio_set_level(GPIO_CS0, 0);

    rtc_gpio_init(GPIO_CS1);
    rtc_gpio_set_direction(GPIO_CS1, RTC_GPIO_MODE_OUTPUT_ONLY);
    rtc_gpio_set_level(GPIO_CS1, 0);

    rtc_gpio_init(GPIO_MOSI);
    rtc_gpio_set_direction(GPIO_MOSI, RTC_GPIO_MODE_OUTPUT_ONLY);
    rtc_gpio_set_level(GPIO_MOSI, 0);

    rtc_gpio_init(GPIO_SCLK);
    rtc_gpio_set_direction(GPIO_SCLK, RTC_GPIO_MODE_OUTPUT_ONLY);
    rtc_gpio_set_level(GPIO_SCLK, 0);

    rtc_gpio_init(GPIO_MISO);
    rtc_gpio_set_direction(GPIO_MISO, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pullup_en(GPIO_MISO);
    
}

// adc_data is a 16-word double buffer in the ULP program (ulp/spi-bb.S), but the
// generated ulp_drivers.h declares ulp_adc_data as a single uint32_t. Declare the
// same linker symbol with its real array type so indexing it is well defined.
extern volatile uint32_t ulp_adc_data_buf[16] __asm__("ulp_adc_data");

static void IRAM_ATTR ulp_isr(void* arg)
{
    uint16_t data[8];
    uint16_t offs;
    /* hardware debugging 
    gpio_set_level(SPI_TFT_MISO_PIN, 1);
    */
    const volatile uint32_t *adc = ulp_adc_data_buf;
    offs = (uint16_t)ulp_adc_data_offset;
    data[0] = (uint16_t)adc[0 + offs];
    data[1] = (uint16_t)adc[1 + offs];
    data[2] = (uint16_t)adc[2 + offs];
    data[3] = (uint16_t)adc[3 + offs];
    data[4] = (uint16_t)adc[4 + offs];
    // swap these due to logic on PCB / UI layout
    data[6] = (uint16_t)adc[5 + offs];
    data[5] = (uint16_t)adc[6 + offs];
    // end swap
    data[7] = (uint16_t)adc[7 + offs];
    
    xQueueOverwriteFromISR( adcDataQueue, data, NULL );    // (a queue of 1: always the newest)
    /* hardware debugging 
    gpio_set_level(SPI_TFT_MISO_PIN, 0);
    */
}


void blink_task(void *pvParameter)
{
    uint16_t v[8];
    while(1) {
        xQueueReceive( adcDataQueue, &v,  portMAX_DELAY); 
        ESP_LOGI("DATA", "%d, %d, %d, %d, %d, %d, %d, %d", v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
    }
}


int spiPerCodecWrite(uint16_t word)
{
    if (word == 0 || word > 0x1fff) return -1;     // 0x4000 asks for the whole setup
    ulp_codec_cmd = word;
    for (int i = 0; i < 50; i++) {      // the ULP's loop takes well under 1 ms
        vTaskDelay(1);
        if ((ulp_codec_cmd & 0xffff) == 0) return 0;
    }
    ulp_codec_cmd = 0;
    return -1;
}

int spiPerCodecSetup(void)
{
    ulp_codec_cmd = 0x4000;             // (spi-bb.S CODEC_CMD_SETUP) the ULP sends the codec's whole setup (11 words)
    for (int i = 0; i < 20; i++) {      // about 1.5 ms of the ULP's time
        vTaskDelay(1);
        if ((ulp_codec_cmd & 0xffff) == 0) return 0;
    }
    ulp_codec_cmd = 0;
    return -1;
}

void initSpiPer(QueueHandle_t queue)
{
    esp_err_t err;
    adcDataQueue = queue;
    //adcDataQueue = xQueueCreate(1, sizeof(uint16_t)*8);
    err = rtc_isr_register(&ulp_isr, 0, RTC_CNTL_SAR_INT_ST_M, 0);
    ESP_ERROR_CHECK(err);
    REG_SET_BIT(RTC_CNTL_INT_ENA_REG, RTC_CNTL_ULP_CP_INT_ENA_M);
    //xTaskCreate(&blink_task, "blink_task", 4096, NULL, 5, NULL);
    //rtc_clk_slow_freq_set(RTC_SLOW_FREQ_RTC);
    rtc_clk_fast_freq_set(RTC_FAST_FREQ_XTALD4);
    // set RTC FAST CLOCK to XTAL/4 = 10MHz at 40Mhz XTAL speed
    //ESP_LOGI("RTC CLOCK", "Frequency %d", rtc_clk_fast_freq_get());
    init_ulp_program();
    ESP_ERROR_CHECK( ulp_run((&ulp_entry - RTC_SLOW_MEM) / sizeof(uint32_t)));
}
