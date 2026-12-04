/*
** menu.c -- menu de selecao dos ROMs
**
** Navegacao: D-pad do DS4 (com repeticao) ou teclas de seta na serial.
** Selecao : X (Cross) do DS4 ou digito 1..9 na serial.
**
** A serial tambem permite escolher o jogo sem controle -- util para testar
** o display antes de parear o DS4.
*/

#include <stdio.h>
#include <string.h>

#include <Arduino.h>

#include "lcd.h"
#include "menu.h"
#include "nes_input.h"
#include "romstore.h"
#include "save_store.h"

#define MENU_MAX_VISIBLE  8
#define MENU_LINE_H       18
#define MENU_LIST_Y       64

/* Teste de cores pela serial: cada cor fica ~0,7 s na tela. Se o backlight
** estiver ligado mas nenhuma cor aparecer, o problema esta nos dados/SPI. */
static void menu_color_test(void)
{
   static const uint16_t colors[] =
   {
      LCD_COLOR_RED, LCD_COLOR_GREEN, LCD_COLOR_BLUE,
      LCD_COLOR_WHITE, LCD_COLOR_BLACK
   };
   static const char *names[] =
   {
      "vermelho", "verde", "azul", "branco", "preto"
   };
   int i;

   for (i = 0; i < (int)(sizeof(colors) / sizeof(colors[0])); i++)
   {
      printf("menu: teste de cor %s\n", names[i]);
      lcd_clear(colors[i]);
      delay(700);
   }
}

static void menu_serial_debug(int c, int *redraw)
{
   switch (c)
   {
      case 'r':
      case 'R':
         lcd_set_rotation((uint8_t)((lcd_get_rotation() + 1) & 0x03));
         printf("menu: rotacao -> %u\n", (unsigned)lcd_get_rotation());
         *redraw = 1;
         break;

      case 'b':
      case 'B':
         lcd_set_backlight(!lcd_get_backlight());
         printf("menu: backlight -> %s\n",
                lcd_get_backlight() ? "ligado" : "desligado");
         break;

      case 'c':
      case 'C':
         menu_color_test();
         *redraw = 1;
         break;

      case 't':
      case 'T':
         printf("menu: padrao de teste (barras de cor)\n");
         lcd_test_pattern();
         delay(2500);
         *redraw = 1;
         break;

      case 'm':
      case 'M':
         *redraw = 1;
         break;

      case 's':
      case 'S':
         printf("menu: backend de saves: %s\n", save_store_backend_name());
         printf("menu: reavaliando o cartao SD...\n");
         save_store_rescan();
         printf("menu: backend ativo: %s\n", save_store_backend_name());
         *redraw = 1;
         break;

      default:
         break;
   }
}

static void menu_draw(int sel)
{
   int count = romstore_count();
   int first = 0;
   int i;

   lcd_clear(LCD_COLOR_BLACK);

   lcd_set_font(2);
   lcd_text_center(6, "ESP32 NESEMU", LCD_COLOR_CYAN, LCD_COLOR_BLACK);
   lcd_set_font(1);

   if (count <= 0)
   {
      lcd_text_center(90, "Nenhum ROM gravado na flash.", LCD_COLOR_RED, LCD_COLOR_BLACK);
      lcd_text_center(104, "Use tools/pack_roms.py", LCD_COLOR_WHITE, LCD_COLOR_BLACK);
      lcd_text_center(114, "e tools/flash_roms.sh", LCD_COLOR_WHITE, LCD_COLOR_BLACK);
      return;
   }

   lcd_text_center(28, "Selecione o jogo:", LCD_COLOR_WHITE, LCD_COLOR_BLACK);

   /* Meio de armazenamento ativo: SD (quando presente) ou flash interna. */
   {
      const char *backend = save_store_backend_name();
      int is_sd = (0 == strcmp(backend, "sd"));
      char info[32];

      snprintf(info, sizeof(info), "Saves: %s", is_sd ? "cartao SD" : "flash");
      lcd_text_center(44, info,
                      is_sd ? LCD_COLOR_GREEN : LCD_COLOR_GRAY,
                      LCD_COLOR_BLACK);
   }

   /* janela da lista (rola para manter o item selecionado visivel) */
   if (sel >= MENU_MAX_VISIBLE)
      first = sel - MENU_MAX_VISIBLE + 1;

   for (i = 0; i < MENU_MAX_VISIBLE; i++)
   {
      int idx = first + i;
      char line[64];
      const roms_entry_t *e;

      if (idx >= count)
         break;

      e = romstore_get(idx);

      if (NULL == e)
         continue;

      /* Sufixo: mXXX para NES, [GB] ou [GBC] para Game Boy */
      char suffix[8];
      if (e->system == ROMS_SYSTEM_GB)
         snprintf(suffix, sizeof(suffix), "[GB]");
      else if (e->system == ROMS_SYSTEM_GBC)
         snprintf(suffix, sizeof(suffix), "[GBC]");
      else
         snprintf(suffix, sizeof(suffix), "m%03u", (unsigned)e->mapper);

      snprintf(line, sizeof(line), "%c %-22s %s", (idx == sel) ? '>' : ' ',
               e->name, suffix);

      if (idx == sel)
         lcd_fill_rect(4, MENU_LIST_Y + i * MENU_LINE_H - 2, LCD_WIDTH - 8, MENU_LINE_H,
                       LCD_COLOR_DARK);
      lcd_text(10, MENU_LIST_Y + i * MENU_LINE_H, line,
               (idx == sel) ? LCD_COLOR_YELLOW : LCD_COLOR_GRAY,
               (idx == sel) ? LCD_COLOR_DARK : LCD_COLOR_BLACK);
   }

   /* rodape */
   lcd_draw_rect(0, LCD_HEIGHT - 26, LCD_WIDTH, 26, LCD_COLOR_GRAY);
   lcd_text(4, LCD_HEIGHT - 22, "X=escolher  Serial=1..9", LCD_COLOR_WHITE, LCD_COLOR_BLACK);

   if (!nes_input_connected())
      lcd_text_center(LCD_HEIGHT - 12, "PS4 nao conectado", LCD_COLOR_RED, LCD_COLOR_BLACK);
   else
      lcd_text_center(LCD_HEIGHT - 12, "PS4 conectado", LCD_COLOR_GREEN, LCD_COLOR_BLACK);
}

int menu_run(void)
{
   int count = romstore_count();
   int sel = 0;
   int redraw = 1;

   /* garante que a task de display nao esta mandando nada para a tela */
   lcd_display_wait_idle();

   printf("menu: teclas seriais: 1-9=jogo r=rotacao b=backlight c=cores t=teste s=SD\n");

   if (count <= 0)
   {
      menu_draw(sel);

      /* sem ROMs nao ha o que fazer: fica esperando um ROM pela serial */
      for (;;)
      {
         if (Serial.available())
         {
            int c = Serial.read();
            if (('r' == c) || ('R' == c))
            {
               romstore_init();
               count = romstore_count();
               redraw = 1;
            }
            else
            {
               menu_serial_debug(c, &redraw);
            }
         }
         if (redraw)
         {
            menu_draw(sel);
            redraw = 0;
         }
         delay(20);
      }
   }

   menu_draw(sel);

   for (;;)
   {
      /* Uma unica leitura por iteracao: move e pressed usam a mesma amostra,
      ** senao a borda de um aperto podia ser consumida antes de ser vista. */
      uint16_t buttons = nes_input_poll();
      int move = nes_input_menu_move(buttons);

      if (0 != move)
      {
         sel += move;
         if (sel < 0)
            sel = count - 1;
         if (sel >= count)
            sel = 0;
         redraw = 1;
      }

      /* X (Cross) = A = escolhe o jogo */
      if (nes_input_menu_pressed(INP_A))
      {
         printf("menu: ROM '%s' selecionado\n", romstore_get(sel)->name);
         return sel;
      }

      /* Serial: digito 1..9 escolhe o jogo; as outras teclas sao
      ** diagnosticos de display (rotacao, backlight, cores, teste). */
      if (Serial.available())
      {
         int c = Serial.read();

         if ((c >= '1') && (c <= '9'))
         {
            int idx = c - '1';
            if (idx < count)
            {
               sel = idx;
               printf("menu: ROM '%s' selecionado (serial)\n", romstore_get(sel)->name);
               return sel;
            }
         }
         else
         {
            menu_serial_debug(c, &redraw);
         }
      }

      if (redraw)
      {
         menu_draw(sel);
         redraw = 0;
      }

      delay(10);
   }

   return -1;
}
