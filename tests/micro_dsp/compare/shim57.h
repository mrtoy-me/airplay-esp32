/* The ESP-IDF names tas57xx_cram.c uses, enough to build it on the host. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
typedef int esp_err_t;
#define ESP_OK              0
#define ESP_FAIL            -1
#define ESP_ERR_NO_MEM      0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND   0x105
#define ESP_LOGE(tag, ...)  ((void)(tag))
#define ESP_LOGW(tag, ...)  ((void)(tag))
#define ESP_LOGI(tag, ...)  ((void)(tag))
#define ESP_LOGD(tag, ...)  ((void)(tag))
typedef void *i2c_master_dev_handle_t;
esp_err_t board_i2c_write(i2c_master_dev_handle_t dev, uint8_t reg,
                          const uint8_t *data, size_t len);
