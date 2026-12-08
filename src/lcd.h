/*
** lcd.h -- display ST7789 240x240 (wrapper C sobre TFT_eSPI)
**
** Espaco de nomes: o nucleo do emulador e C puro, entao esta camada expoe
** uma API C para poder ser chamada tanto de .c quanto de .cpp.
*/

#ifndef ESP32_NESEMU_LCD_H
#define ESP32_NESEMU_LCD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LCD_WIDTH        240
#define LCD_HEIGHT       240

#define LCD_COLOR_BLACK    0x0000
#define LCD_COLOR_WHITE    0xFFFF
#define LCD_COLOR_RED      0xF800
#define LCD_COLOR_GREEN    0x07E0
#define LCD_COLOR_BLUE     0x001F
#define LCD_COLOR_YELLOW   0xFFE0
#define LCD_COLOR_CYAN     0x07FF
#define LCD_COLOR_MAGENTA  0xF81F
#define LCD_COLOR_GRAY     0x8410
#define LCD_COLOR_DARK     0x18E3
#define LCD_COLOR_ORANGE   0xFD20

void lcd_init(void);

void    lcd_set_rotation(uint8_t rotation);
uint8_t lcd_get_rotation(void);
void    lcd_set_backlight(int on);
int     lcd_get_backlight(void);

void lcd_test_pattern(void);

void lcd_clear(uint16_t color);

void lcd_fill_rect(int x, int y, int w, int h, uint16_t color);

void lcd_draw_rect(int x, int y, int w, int h, uint16_t color);

void lcd_set_font(uint8_t font);
void lcd_text(int x, int y, const char *s, uint16_t fg, uint16_t bg);
void lcd_text_center(int y, const char *s, uint16_t fg, uint16_t bg);
int  lcd_text_width(const char *s);

uint16_t lcd_rgb565(uint8_t r, uint8_t g, uint8_t b);

void lcd_push_nes_frame(const uint8_t *pixels, int width, int pitch, int height,
                        const uint16_t *palette);

void lcd_push_gb_frame(const uint8_t *pixels, int width, int height,
                       const uint16_t *palette);

void lcd_clear_gb_borders(void);

void lcd_display_start(void);

void lcd_display_stop(void);

void lcd_display_wait_idle(void);

int lcd_display_pending(void);

uint32_t lcd_display_frames(void);

int      lcd_display_slots(void);
int      lcd_display_dma(void);
uint32_t lcd_display_stack_free(void);

void lcd_set_hud(const char *text);

void lcd_benchmark(void);

#ifdef __cplusplus
}
#endif

#endif
