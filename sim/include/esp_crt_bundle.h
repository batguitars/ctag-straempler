/* Simulator: curl verifies server certificates with the system's CA store. */
#pragma once
#include "esp_err.h"
esp_err_t esp_crt_bundle_attach(void *conf);
