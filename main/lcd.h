#ifndef LCD_H
#define LCD_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

esp_err_t lcd_init(void);
void lcd_clear(void);
void lcd_fill(uint8_t pattern); /* fill framebuffer with a byte pattern */
void lcd_draw_text(int x, int y, const char *text);
esp_err_t lcd_refresh(void);
esp_err_t lcd_all_pixels_on(bool on);
esp_err_t lcd_set_contrast(uint8_t value); /* 0..63 */ /* hardware test: bypasses display RAM */

#endif