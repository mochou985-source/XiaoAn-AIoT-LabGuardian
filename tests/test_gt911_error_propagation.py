"""Fault-inject the project's actual GT911 read_data function; no hardware IO."""
from pathlib import Path
import argparse
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument('--project', type=Path, default=Path(__file__).resolve().parents[1])
p.add_argument('--cc', default='gcc')
args = p.parse_args()
source = (args.project/'components/esp_lcd_touch_gt911/esp_lcd_touch_gt911.c').read_text(encoding='utf-8')
start = source.index('static esp_err_t esp_lcd_touch_gt911_read_data(esp_lcd_touch_handle_t tp)\n{')
stop = source.index('static bool esp_lcd_touch_gt911_get_xy(', start)
function = source[start:stop]
stub = r'''
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <assert.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_INVALID_ARG 1
#define ESP_ERR_TIMEOUT 2
#define CONFIG_ESP_LCD_TOUCH_MAX_POINTS 5
#define ESP_GT911_TOUCH_MAX_BUTTONS 3
#define ESP_LCD_TOUCH_GT911_READ_XY_REG 0x814e
#define ESP_LCD_TOUCH_GT911_READ_KEY_REG 0x8093
#define ESP_RETURN_ON_FALSE(c,e,...) do{if(!(c))return e;}while(0)
#define ESP_RETURN_ON_ERROR(e,...) do{int r=(e);if(r!=ESP_OK)return r;}while(0)
#define portENTER_CRITICAL(p) ((void)(p))
#define portEXIT_CRITICAL(p) ((void)(p))
typedef struct {
    struct { int lock,points,buttons;
        struct { int status; } button[5];
        struct { int track_id,x,y,strength; } coords[5];
    } data;
} touch_t;
typedef touch_t *esp_lcd_touch_handle_t;
static uint8_t status;
static int read_error,write_error,writes;
static esp_err_t touch_gt911_i2c_read(esp_lcd_touch_handle_t tp,uint16_t reg,uint8_t *data,uint8_t len){
    (void)tp;memset(data,0,len);
    if(read_error)return read_error;
    if(reg==ESP_LCD_TOUCH_GT911_READ_XY_REG)data[0]=status;
    return ESP_OK;
}
static esp_err_t touch_gt911_i2c_write(esp_lcd_touch_handle_t tp,uint16_t reg,uint8_t value){
    (void)tp;(void)reg;(void)value;writes++;return write_error;
}
'''
cases = r'''
int main(void){
    touch_t touch={0};
    const uint8_t clear_cases[]={0x00,0x80,0x86,0x81,
#if CONFIG_ESP_LCD_TOUCH_MAX_BUTTONS > 0
        0x90,
#endif
    };
    for(size_t i=0;i<sizeof(clear_cases);i++){
        status=clear_cases[i];write_error=ESP_ERR_TIMEOUT;writes=0;
        assert(esp_lcd_touch_gt911_read_data(&touch)==ESP_ERR_TIMEOUT);
        assert(writes==1);
    }
    write_error=ESP_OK;status=0x81;
    assert(esp_lcd_touch_gt911_read_data(&touch)==ESP_OK);
    assert(touch.data.points==1);
    read_error=ESP_ERR_TIMEOUT;writes=0;
    assert(esp_lcd_touch_gt911_read_data(&touch)==ESP_ERR_TIMEOUT);
    assert(writes==0);
    puts("PASS actual GT911 read: status/empty/invalid/point/key clear errors propagated; valid point and read errors preserved");
}
'''
with tempfile.TemporaryDirectory(prefix='gt911_fault_') as temp:
    temp = Path(temp)
    c = temp/'gt911.c'
    c.write_text(stub+function+cases, encoding='utf-8')
    for buttons in (0, 3):
        exe = temp/f'gt911_{buttons}.exe'
        subprocess.run([args.cc,'-std=c11','-Wall','-Wextra','-Werror',
                        f'-DCONFIG_ESP_LCD_TOUCH_MAX_BUTTONS={buttons}',str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
