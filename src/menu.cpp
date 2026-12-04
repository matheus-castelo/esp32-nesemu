/*
** menu.cpp -- menu de selecao dos ROMs
**
** Navegacao: D-pad do DS4 (com repeticao) ou teclas de seta na serial.
** Selecao : X (Cross) do DS4 ou digito 1..9 na serial.
** Fonte   : L1/R1 do DS4 ou tecla 'd' na serial alterna entre a flash do
**           ESP32 ([ESP32]) e o cartao SD ([SD]).
**
** Um jogo do cartao SD nao roda direto dele: ao selecionar, ele e' copiado
** para a particao "roms" da flash (com tela de loading) e entao executado.
*/

#include <stdio.h>
#include <string.h>

#include <Arduino.h>

#include "lcd.h"
#include "loading.h"
#include "menu.h"
#include "nes_input.h"
#include "rom_import.h"
#include "romstore.h"
#include "save_store.h"
#include "sd_roms.h"

#define MENU_MAX_VISIBLE  7
#define MENU_LINE_H       18
#define MENU_LIST_Y       68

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

      case 'f':
      case 'F':
         printf("menu: relendo o container da flash...\n");
         romstore_init();
         *redraw = 1;
         break;

      case 'm':
      case 'M':
         *redraw = 1;
         break;

      default:
         break;
   }
}

static void format_size(uint64_t bytes, char *out, size_t out_size)
{
   uint64_t unit;
   unsigned whole;
   unsigned frac;

   if (bytes >= (1024ull * 1024ull * 1024ull))
   {
      unit = 1024ull * 1024ull * 1024ull;
      whole = (unsigned)(bytes / unit);
      frac = (unsigned)(((bytes % unit) * 10ull) / unit);
      snprintf(out, out_size, "%u.%u GB", whole, frac);
   }
   else if (bytes >= (1024ull * 1024ull))
   {
      unit = 1024ull * 1024ull;
      whole = (unsigned)(bytes / unit);
      frac = (unsigned)(((bytes % unit) * 10ull) / unit);
      snprintf(out, out_size, "%u.%u MB", whole, frac);
   }
   else
   {
      unit = 1024ull;
      whole = (unsigned)(bytes / unit);
      frac = (unsigned)(((bytes % unit) * 10ull) / unit);
      snprintf(out, out_size, "%u.%u kB", whole, frac);
   }
}

static void menu_draw_sd_status(void)
{
   uint64_t total = 0;
   uint64_t used = 0;

   if (save_store_sd_info(&total, &used))
   {
      char total_s[16];
      char free_s[16];
      char line[48];
      uint64_t free_bytes = (total > used) ? (total - used) : 0;

      format_size(total, total_s, sizeof(total_s));
      format_size(free_bytes, free_s, sizeof(free_s));
      snprintf(line, sizeof(line), "SD: %s (%s livres)", total_s, free_s);
      lcd_text_center(44, line, LCD_COLOR_GREEN, LCD_COLOR_BLACK);
   }
   else
   {
      /* Sem cartao, o modulo e' passivo. O melhor indicativo que temos sao as
      ** pull-ups de MISO/CS amostradas por save_store_sd.cpp. */
      int hint = save_store_sd_module_hint();

      if (hint > 0)
         lcd_text_center(44, "Modulo SD OK, sem cartao",
                         LCD_COLOR_YELLOW, LCD_COLOR_BLACK);
      else if (hint == 0)
         lcd_text_center(44, "Sem cartao SD (modulo ausente?)",
                         LCD_COLOR_RED, LCD_COLOR_BLACK);
      else
         lcd_text_center(44, "Sem cartao SD",
                         LCD_COLOR_RED, LCD_COLOR_BLACK);
   }
}

static void menu_draw(int sel, int source)
{
   int count = (source == 0) ? romstore_count() : sd_roms_count();
   int first = 0;
   int i;

   lcd_clear(LCD_COLOR_BLACK);

   lcd_set_font(2);
   lcd_text_center(6, "ESP32 NESEMU", LCD_COLOR_CYAN, LCD_COLOR_BLACK);
   lcd_set_font(1);

   /* Linha 1: de onde vem a lista atual. */
   {
      char line[48];
      if (source == 0)
         snprintf(line, sizeof(line), "Jogos na flash do ESP32 (%d)", count);
      else
         snprintf(line, sizeof(line), "Jogos no cartao SD (%d)", count);

      lcd_text_center(28, line,
                      (source == 0) ? LCD_COLOR_YELLOW : LCD_COLOR_CYAN,
                      LCD_COLOR_BLACK);
   }

   /* Linha 2: estado fisico do modulo/cartao SD. */
   menu_draw_sd_status();

   /* Linha 3: onde os saves estao sendo gravados agora. */
   {
      const char *backend = save_store_backend_name();
      int is_sd = (0 == strcmp(backend, "sd"));
      char info[32];

      snprintf(info, sizeof(info), "Saves: %s", is_sd ? "cartao SD" : "flash");
      lcd_text_center(56, info,
                      is_sd ? LCD_COLOR_GREEN : LCD_COLOR_GRAY,
                      LCD_COLOR_BLACK);
   }

   if (count <= 0)
   {
      if (source == 0)
      {
         lcd_text_center(100, "Nenhum jogo na flash.", LCD_COLOR_RED,
                         LCD_COLOR_BLACK);
         lcd_text_center(116, "Pressione d para ver o cartao SD.",
                         LCD_COLOR_WHITE, LCD_COLOR_BLACK);
      }
      else if (!save_store_sd_info(NULL, NULL))
      {
         int hint = save_store_sd_module_hint();

         if (hint > 0)
         {
            lcd_text_center(100, "Modulo OK, mas sem cartao.",
                            LCD_COLOR_YELLOW, LCD_COLOR_BLACK);
            lcd_text_center(116, "Insira um cartao e pressione d.",
                            LCD_COLOR_WHITE, LCD_COLOR_BLACK);
         }
         else
         {
            lcd_text_center(100, "Cartao SD ausente.", LCD_COLOR_RED,
                            LCD_COLOR_BLACK);
            lcd_text_center(116, "Conecte o modulo e pressione d.",
                            LCD_COLOR_WHITE, LCD_COLOR_BLACK);
         }
      }
      else
      {
         lcd_text_center(100, "Nenhum .nes/.gb/.gbc no cartao.",
                         LCD_COLOR_RED, LCD_COLOR_BLACK);
         lcd_text_center(116, "Copie os jogos para /roms ou a raiz.",
                         LCD_COLOR_WHITE, LCD_COLOR_BLACK);
      }
   }
   else
   {
      /* janela da lista (rola para manter o item selecionado visivel) */
      if (sel >= MENU_MAX_VISIBLE)
         first = sel - MENU_MAX_VISIBLE + 1;

      for (i = 0; i < MENU_MAX_VISIBLE; i++)
      {
         int idx = first + i;
         char line[64];
         char suffix[8];

         if (idx >= count)
            break;

         if (source == 0)
         {
            const roms_entry_t *e = romstore_get(idx);

            if (NULL == e)
               continue;

            if (e->system == ROMS_SYSTEM_GB)
               snprintf(suffix, sizeof(suffix), "[GB]");
            else if (e->system == ROMS_SYSTEM_GBC)
               snprintf(suffix, sizeof(suffix), "[GBC]");
            else
               snprintf(suffix, sizeof(suffix), "m%03u", (unsigned)e->mapper);

            snprintf(line, sizeof(line), "%c %-21s %-5s [ESP32]",
                     (idx == sel) ? '>' : ' ', e->name, suffix);
         }
         else
         {
            const sd_rom_entry_t *e = sd_roms_get(idx);

            if (NULL == e)
               continue;

            if (e->system == ROMS_SYSTEM_GB)
               snprintf(suffix, sizeof(suffix), "[GB]");
            else if (e->system == ROMS_SYSTEM_GBC)
               snprintf(suffix, sizeof(suffix), "[GBC]");
            else
               snprintf(suffix, sizeof(suffix), "m%03u", (unsigned)e->mapper);

            snprintf(line, sizeof(line), "%c %-21s %-5s [SD]",
                     (idx == sel) ? '>' : ' ', e->name, suffix);
         }

         if (idx == sel)
            lcd_fill_rect(4, MENU_LIST_Y + i * MENU_LINE_H - 2,
                          LCD_WIDTH - 8, MENU_LINE_H, LCD_COLOR_DARK);

         lcd_text(10, MENU_LIST_Y + i * MENU_LINE_H, line,
                  (idx == sel) ? LCD_COLOR_YELLOW :
                  ((source == 0) ? LCD_COLOR_GRAY : LCD_COLOR_CYAN),
                  (idx == sel) ? LCD_COLOR_DARK : LCD_COLOR_BLACK);
      }
   }

   /* rodape */
   lcd_draw_rect(0, LCD_HEIGHT - 26, LCD_WIDTH, 26, LCD_COLOR_GRAY);
   lcd_text(4, LCD_HEIGHT - 22, "X=escolher  L1/R1=fonte",
            LCD_COLOR_WHITE, LCD_COLOR_BLACK);

   if (!nes_input_connected())
      lcd_text_center(LCD_HEIGHT - 12, "PS4 nao conectado",
                      LCD_COLOR_RED, LCD_COLOR_BLACK);
   else
      lcd_text_center(LCD_HEIGHT - 12, "PS4 conectado",
                      LCD_COLOR_GREEN, LCD_COLOR_BLACK);

   /* Dica quando a lista do SD esta' aberta: o jogo sera' gravado na flash. */
   if (source == 1 && count > 0)
      lcd_text_center(206, "X importa e substitui a flash",
                      LCD_COLOR_ORANGE, LCD_COLOR_BLACK);
}

int menu_run(void)
{
   int sel = 0;
   int source = 0;   /* 0 = flash do ESP32, 1 = cartao SD */
   int count = romstore_count();
   int redraw = 1;

   /* garante que a task de display nao esta mandando nada para a tela */
   lcd_display_wait_idle();

   printf("menu: teclas seriais: 1-9=jogo d=fonte s=SD r=rotacao b=backlight c=cores t=teste f=flash\n");

   menu_draw(sel, source);

   for (;;)
   {
      /* Uma unica leitura por iteracao: move e pressed usam a mesma amostra,
      ** senao a borda de um aperto podia ser consumida antes de ser vista. */
      uint16_t buttons = nes_input_poll();
      int move;
      int choose = 0;
      int toggle_source = 0;

      if (nes_input_menu_pressed(INP_EXT_L1) ||
          nes_input_menu_pressed(INP_EXT_R1))
         toggle_source = 1;

      if (toggle_source)
      {
         source = (source == 0) ? 1 : 0;
         sel = 0;
         count = (source == 0) ? romstore_count() : sd_roms_scan();
         redraw = 1;
         printf("menu: fonte -> %s (%d jogo(s))\n",
                (source == 0) ? "flash ESP32" : "cartao SD", count);
      }

      move = nes_input_menu_move(buttons);
      if (0 != move && count > 0)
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
         choose = 1;

      /* Serial: digito 1..9 escolhe o jogo; 'd' troca a fonte; 's' reavalia
      ** o cartao; as outras teclas sao diagnosticos de display. */
      if (Serial.available())
      {
         int c = Serial.read();

         if (('d' == c) || ('D' == c))
         {
            source = (source == 0) ? 1 : 0;
            sel = 0;
            count = (source == 0) ? romstore_count() : sd_roms_scan();
            redraw = 1;
            printf("menu: fonte -> %s (%d jogo(s))\n",
                   (source == 0) ? "flash ESP32" : "cartao SD", count);
         }
         else if (('s' == c) || ('S' == c))
         {
            printf("menu: backend de saves: %s\n", save_store_backend_name());
            printf("menu: reavaliando o cartao SD...\n");
            save_store_rescan();
            printf("menu: backend ativo: %s\n", save_store_backend_name());
            if (source == 1)
               count = sd_roms_scan();
            redraw = 1;
         }
         else if ((c >= '1') && (c <= '9'))
         {
            int idx = c - '1';
            if (idx < count)
            {
               sel = idx;
               choose = 1;
            }
         }
         else
         {
            menu_serial_debug(c, &redraw);
            if (source == 0)
               count = romstore_count();
         }
      }

      if (choose)
      {
         if (count <= 0)
         {
            choose = 0;
         }
         else if (source == 0)
         {
            const roms_entry_t *e = romstore_get(sel);

            if (NULL != e)
            {
               printf("menu: ROM '%s' selecionado (flash)\n", e->name);
               return sel;
            }
         }
         else
         {
            const sd_rom_entry_t *e = sd_roms_get(sel);

            if (NULL != e)
            {
               int r;

               printf("menu: importando '%s' do cartao SD...\n", e->name);
               r = rom_import_sd_entry(e);

               if (0 == r)
               {
                  printf("menu: importado; iniciando o jogo...\n");
                  return 0;   /* o container da flash agora tem 1 ROM */
               }

               printf("menu: importacao falhou (%d)\n", r);
               sel = 0;
               count = sd_roms_scan();
               redraw = 1;
            }
         }
         choose = 0;
      }

      if (redraw)
      {
         menu_draw(sel, source);
         redraw = 0;
      }

      delay(10);
   }

   return -1;
}
