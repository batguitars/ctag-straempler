/* Simulator: replaces the TFT library's SPI driver. The display is a framebuffer
 * (sim/src/tft_sim.c), so these only keep ui.c's configDisplay() compiling unchanged. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
typedef struct spi_lobo_device_t *spi_lobo_device_handle_t;
typedef struct {
    int mosi_io_num, miso_io_num, sclk_io_num, quadwp_io_num, quadhd_io_num, max_transfer_sz;
} spi_lobo_bus_config_t;
typedef struct {
    uint8_t command_bits, address_bits, dummy_bits, mode;
    uint8_t duty_cycle_pos, cs_ena_pretrans, cs_ena_posttrans;
    int clock_speed_hz, spics_io_num, spics_ext_io_num;
    uint32_t flags;
    void (*pre_cb)(void *), (*post_cb)(void *);
    uint8_t selected;
} spi_lobo_device_interface_config_t;
typedef int spi_lobo_host_device_t;
#define TFT_SPI_HOST 1
#define TFT_HSPI_HOST 1
#define TFT_VSPI_HOST 2
#define LB_SPI_DEVICE_HALFDUPLEX (1 << 4)
esp_err_t spi_lobo_bus_add_device(spi_lobo_host_device_t host, spi_lobo_bus_config_t *bus,
                                  spi_lobo_device_interface_config_t *dev, spi_lobo_device_handle_t *handle);
esp_err_t spi_lobo_device_select(spi_lobo_device_handle_t h, int force);
esp_err_t spi_lobo_device_deselect(spi_lobo_device_handle_t h);
uint32_t spi_lobo_get_speed(spi_lobo_device_handle_t h);
uint32_t spi_lobo_set_speed(spi_lobo_device_handle_t h, uint32_t speed);
bool spi_lobo_uses_native_pins(spi_lobo_device_handle_t h);
