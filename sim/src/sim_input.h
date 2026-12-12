#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "ui_events.h"

/* posts a raw encoder event (EV_ENC1_FWD/BWD, EV_ENC1_BT_DWN/UP) as drivers/gpio.c does */
void sim_input_post(ui_ev_t event);
