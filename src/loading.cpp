/*
** loading.cpp -- tela de carregamento para copia SD -> flash
*/

#include <Arduino.h>
#include <stdio.h>

#include "lcd.h"
#include "loading.h"

#define LOADING_BAR_X       16
#define LOADING_BAR_Y       140
#define LOADING_BAR_W       208
#define LOADING_BAR_H       20

static void clear_line(int y)
{
   lcd_fill_rect(0, y - 2, LCD_WIDTH, 12, LCD_COLOR_BLACK);
}

void loading_begin(const char *title)
{
   /* A task de video pode estar ativa no primeiro menu; garante que nenhum
   ** bloco pendente esta usando o SPI antes de desenhar direto. */
   lcd_display_wait_idle();

   lcd_clear(LCD_COLOR_BLACK);

   lcd_set_font(2);
   lcd_text_center(8, "ESP32 NESEMU", LCD_COLOR_CYAN, LCD_COLOR_BLACK);
   lcd_set_font(1);

   clear_line(36);
   lcd_text_center(36, (NULL != title) ? title : "Carregando...",
                   LCD_COLOR_WHITE, LCD_COLOR_BLACK);

   lcd_draw_rect(LOADING_BAR_X, LOADING_BAR_Y,
                 LOADING_BAR_W, LOADING_BAR_H, LCD_COLOR_GRAY);

   clear_line(206);
   lcd_text_center(206, "Nao desligue o ESP32", LCD_COLOR_ORANGE,
                   LCD_COLOR_BLACK);
}

void loading_status(const char *line1, const char *line2, uint16_t color)
{
   clear_line(58);
   clear_line(72);

   if (NULL != line1)
      lcd_text_center(58, line1, color, LCD_COLOR_BLACK);
   if (NULL != line2)
      lcd_text_center(72, line2, LCD_COLOR_GRAY, LCD_COLOR_BLACK);
}

void loading_progress(int percent, const char *line)
{
   int w;

   if (percent < 0)
      percent = 0;
   if (percent > 100)
      percent = 100;

   clear_line(96);
   if (NULL != line)
      lcd_text_center(96, line, LCD_COLOR_WHITE, LCD_COLOR_BLACK);

   lcd_fill_rect(LOADING_BAR_X + 2, LOADING_BAR_Y + 2,
                 LOADING_BAR_W - 4, LOADING_BAR_H - 4, LCD_COLOR_BLACK);
   lcd_draw_rect(LOADING_BAR_X, LOADING_BAR_Y,
                 LOADING_BAR_W, LOADING_BAR_H, LCD_COLOR_GRAY);

   w = (LOADING_BAR_W - 4) * percent / 100;
   if (w > 0)
      lcd_fill_rect(LOADING_BAR_X + 2, LOADING_BAR_Y + 2,
                    w, LOADING_BAR_H - 4, LCD_COLOR_GREEN);

   {
      char buf[8];
      snprintf(buf, sizeof(buf), "%d%%", percent);
      clear_line(172);
      lcd_text_center(172, buf, LCD_COLOR_WHITE, LCD_COLOR_BLACK);
   }
}

void loading_done(const char *line)
{
   clear_line(196);
   lcd_text_center(196, (NULL != line) ? line : "Concluido!",
                   LCD_COLOR_GREEN, LCD_COLOR_BLACK);
   delay(900);
}

void loading_fail(const char *line1, const char *line2)
{
   clear_line(196);
   clear_line(212);
   lcd_text_center(196, (NULL != line1) ? line1 : "Falha!",
                   LCD_COLOR_RED, LCD_COLOR_BLACK);
   if (NULL != line2)
      lcd_text_center(212, line2, LCD_COLOR_WHITE, LCD_COLOR_BLACK);
   delay(2200);
}
