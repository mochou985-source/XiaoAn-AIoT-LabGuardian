#pragma once
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"

/* GT911-only 16-bit register IO. Every transaction has a finite deadline. */
esp_err_t ui_touch_io_create(i2c_master_bus_handle_t bus, uint8_t address,
                             uint32_t clock_hz, esp_lcd_panel_io_handle_t *out);
