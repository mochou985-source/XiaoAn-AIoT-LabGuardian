#include "ui_touch_io.h"
#include "esp_lcd_panel_io_interface.h"
#include <stdlib.h>
#include <string.h>

#define TOUCH_IO_TIMEOUT_MS 50
typedef struct {
    esp_lcd_panel_io_t base;
    i2c_master_dev_handle_t device;
} touch_io_t;

static esp_err_t touch_rx(esp_lcd_panel_io_t *base, int reg, void *data, size_t size)
{
    if (reg < 0 || reg > UINT16_MAX || !data || size == 0 || size > 255)
        return ESP_ERR_INVALID_ARG;
    touch_io_t *io = (touch_io_t *)base;
    const uint8_t command[] = {(uint8_t)(reg >> 8), (uint8_t)reg};
    return i2c_master_transmit_receive(io->device, command, sizeof(command),
                                       data, size, TOUCH_IO_TIMEOUT_MS);
}

static esp_err_t touch_tx(esp_lcd_panel_io_t *base, int reg, const void *data, size_t size)
{
    /* GT911 currently writes only one-byte status/sleep registers. */
    if (reg < 0 || reg > UINT16_MAX || !data || size != 1) return ESP_ERR_INVALID_ARG;
    touch_io_t *io = (touch_io_t *)base;
    uint8_t bytes[] = {(uint8_t)(reg >> 8), (uint8_t)reg, *(const uint8_t *)data};
    return i2c_master_transmit(io->device, bytes, sizeof(bytes), TOUCH_IO_TIMEOUT_MS);
}

static esp_err_t touch_delete(esp_lcd_panel_io_t *base)
{
    touch_io_t *io = (touch_io_t *)base;
    esp_err_t error = i2c_master_bus_rm_device(io->device);
    if (error == ESP_OK) free(io);
    return error;
}

esp_err_t ui_touch_io_create(i2c_master_bus_handle_t bus, uint8_t address,
                             uint32_t clock_hz, esp_lcd_panel_io_handle_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    *out = NULL;
    if (!bus || address > 0x7f || !clock_hz) return ESP_ERR_INVALID_ARG;
    touch_io_t *io = calloc(1, sizeof(*io));
    if (!io) return ESP_ERR_NO_MEM;
    const i2c_device_config_t device = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address,
        .scl_speed_hz = clock_hz,
    };
    esp_err_t error = i2c_master_bus_add_device(bus, &device, &io->device);
    if (error != ESP_OK) { free(io); return error; }
    io->base.rx_param = touch_rx;
    io->base.tx_param = touch_tx;
    io->base.del = touch_delete;
    *out = &io->base;
    return ESP_OK;
}
