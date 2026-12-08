/*
** menu.cpp -- menu de selecao dos ROMs
**
** Navegacao: D-pad do DS4 (com repeticao) ou teclas de seta na serial.
** Selecao : X (Cross) do DS4 ou digito 1..9 na serial.
** Lista   : jogos da flash ([ESP]) e do cartao SD ([SD]) no mesmo menu.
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
#include "rom_delete.h"
#include "rom_import.h"
#include "romstore.h"
#include "save_store.h"
#include "sd_roms.h"

#define MENU_MAX_VISIBLE  7
#define MENU_LINE_H       18
#define MENU_LIST_Y       68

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

static void menu_print_list(int flash_count, int sd_count, int sel)
{
   int i;

   printf("menu: lista (%d ESP + %d SD), selecionado %d\n",
          flash_count, sd_count, sel);

   for (i = 0; i < flash_count; i++)
   {
      const roms_entry_t *e = romstore_get(i);

      if (NULL != e)
         printf("menu: %3d [ESP] %s (mapper %u)\n", i, e->name, e->mapper);
   }

   for (i = 0; i < sd_count; i++)
   {
      const sd_rom_entry_t *e = sd_roms_get(i);

      if (NULL != e)
         printf("menu: %3d [SD]  %s (mapper %u)\n", flash_count + i,
                e->name, e->mapper);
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
         romstore_free();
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

static void menu_draw(int sel, int flash_count, int count)
{
   int first = 0;
   int i;

   lcd_clear(LCD_COLOR_BLACK);

   lcd_set_font(2);
   lcd_text_center(6, "ESP32 NESEMU", LCD_COLOR_CYAN, LCD_COLOR_BLACK);
   lcd_set_font(1);

   {
      char line[48];
      snprintf(line, sizeof(line), "Jogos disponiveis (%d)", count);
      lcd_text_center(28, line, LCD_COLOR_YELLOW, LCD_COLOR_BLACK);
   }

   menu_draw_sd_status();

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
      if (!save_store_sd_info(NULL, NULL))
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
            lcd_text_center(100, "Sem jogos na flash nem no SD.",
                            LCD_COLOR_RED, LCD_COLOR_BLACK);
            lcd_text_center(116, "Insira o cartao ou grave ROMs.",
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
      if (sel >= MENU_MAX_VISIBLE)
         first = sel - MENU_MAX_VISIBLE + 1;

      for (i = 0; i < MENU_MAX_VISIBLE; i++)
      {
         int idx = first + i;
         char line[64];
         char suffix[8];
         const char *name = NULL;
         const char *origin;
         uint16_t mapper = 0;
         uint8_t system = ROMS_SYSTEM_NES;
         uint16_t color;
         int is_flash;

         if (idx >= count)
            break;

         is_flash = (idx < flash_count) ? 1 : 0;

         if (is_flash)
         {
            const roms_entry_t *e = romstore_get(idx);

            if (NULL == e)
               continue;

            name = e->name;
            system = e->system;
            mapper = e->mapper;
            origin = "ESP";
            color = LCD_COLOR_GRAY;
         }
         else
         {
            const sd_rom_entry_t *e = sd_roms_get(idx - flash_count);

            if (NULL == e)
               continue;

            name = e->name;
            system = e->system;
            mapper = e->mapper;
            origin = "SD";
            color = LCD_COLOR_CYAN;
         }

         if (system == ROMS_SYSTEM_GB)
            snprintf(suffix, sizeof(suffix), "[GB]");
         else if (system == ROMS_SYSTEM_GBC)
            snprintf(suffix, sizeof(suffix), "[GBC]");
         else
            snprintf(suffix, sizeof(suffix), "m%03u", (unsigned)mapper);

         snprintf(line, sizeof(line), "%c %-21s %-5s [%s]",
                  (idx == sel) ? '>' : ' ', name, suffix, origin);

         if (idx == sel)
            lcd_fill_rect(4, MENU_LIST_Y + i * MENU_LINE_H - 2,
                          LCD_WIDTH - 8, MENU_LINE_H, LCD_COLOR_DARK);

         lcd_text(10, MENU_LIST_Y + i * MENU_LINE_H, line,
                  (idx == sel) ? LCD_COLOR_YELLOW : color,
                  (idx == sel) ? LCD_COLOR_DARK : LCD_COLOR_BLACK);
      }
   }

   lcd_draw_rect(0, LCD_HEIGHT - 26, LCD_WIDTH, 26, LCD_COLOR_GRAY);
   lcd_text(4, LCD_HEIGHT - 22, "X=abrir  Quadrado=excluir [ESP]",
            LCD_COLOR_WHITE, LCD_COLOR_BLACK);

   if (!nes_input_connected())
      lcd_text_center(LCD_HEIGHT - 12, "PS4 nao conectado",
                      LCD_COLOR_RED, LCD_COLOR_BLACK);
   else
      lcd_text_center(LCD_HEIGHT - 12, "PS4 conectado",
                      LCD_COLOR_GREEN, LCD_COLOR_BLACK);

   if (count > 0 && sel >= flash_count)
      lcd_text_center(206, "X importa e substitui a flash",
                      LCD_COLOR_ORANGE, LCD_COLOR_BLACK);
}

static int menu_confirm_delete(const char *name)
{
   printf("menu: confirmacao de exclusao para '%s'\n",
          (NULL != name) ? name : "?");
   lcd_clear(LCD_COLOR_BLACK);

   lcd_set_font(2);
   lcd_text_center(36, "Excluir jogo?", LCD_COLOR_YELLOW, LCD_COLOR_BLACK);
   lcd_set_font(1);

   lcd_text_center(82, "Voce deixa excluir esse jogo do ESP32?",
                   LCD_COLOR_WHITE, LCD_COLOR_BLACK);
   lcd_text_center(104, (NULL != name) ? name : "",
                   LCD_COLOR_CYAN, LCD_COLOR_BLACK);
   lcd_text_center(160, "X/Quadrado = Sim   O = Nao",
                   LCD_COLOR_GREEN, LCD_COLOR_BLACK);

   for (;;)
   {
      nes_input_poll();

      if (nes_input_menu_pressed(INP_A) ||
          nes_input_menu_pressed(INP_SQUARE))
         return 1;

      if (nes_input_menu_pressed(INP_B) || nes_input_ps_pressed())
         return 0;

      if (Serial.available())
      {
         int c = Serial.read();

         if (('x' == c) || ('X' == c))
            return 1;

         if (('o' == c) || ('O' == c) || ('q' == c) || ('Q' == c))
            return 0;
      }

      delay(10);
   }
}

static void menu_sd_delete_blocked(const char *name)
{
   lcd_clear(LCD_COLOR_BLACK);

   lcd_set_font(2);
   lcd_text_center(40, "Exclusao bloqueada", LCD_COLOR_RED, LCD_COLOR_BLACK);
   lcd_set_font(1);

   lcd_text_center(82, (NULL != name) ? name : "",
                   LCD_COLOR_CYAN, LCD_COLOR_BLACK);
   lcd_text_center(112, "Jogos do cartao SD nao podem ser excluidos.",
                   LCD_COLOR_WHITE, LCD_COLOR_BLACK);
   lcd_text_center(132, "Somente jogos [ESP] podem ser excluidos.",
                   LCD_COLOR_GRAY, LCD_COLOR_BLACK);

   delay(2200);
}

int menu_run(void)
{
   int sel = 0;
   int flash_count = romstore_count();
   int sd_count = sd_roms_scan();
   int count = flash_count + sd_count;
   int redraw = 1;
   int last_hint = save_store_sd_module_hint();
   uint32_t next_sd_poll = millis() + 2000;

   lcd_display_start();
   lcd_display_wait_idle();

   printf("menu: teclas seriais: 1-9=jogo e=excluir d=reler SD s=SD r=rotacao b=backlight c=cores t=teste f=flash\n");

   menu_draw(sel, flash_count, count);

   for (;;)
   {
      uint16_t buttons = nes_input_poll();
      int move;
      int choose = 0;
      int delete_req = 0;
      int rescan_sd = 0;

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

      if (nes_input_menu_pressed(INP_A) ||
          nes_input_menu_pressed(INP_CIRCLE))
         choose = 1;

      if (nes_input_menu_pressed(INP_SQUARE))
      {
         printf("menu: quadrado -> exclusao (sel=%d flash=%d)\n",
                sel, flash_count);
         delete_req = 1;
      }

      if (Serial.available())
      {
         int c = Serial.read();

         if (('d' == c) || ('D' == c))
         {
            rescan_sd = 1;
         }
         else if (('e' == c) || ('E' == c))
         {
            printf("menu: e -> exclusao (sel=%d flash=%d)\n", sel, flash_count);
            delete_req = 1;
         }
         else if (('l' == c) || ('L' == c))
         {
            menu_print_list(flash_count, sd_count, sel);
         }
         else if (('p' == c) || ('P' == c))
         {
            choose = 1;
         }
         else if (('+' == c) || ('=' == c))
         {
            if (count > 0)
            {
               sel = (sel + 1) % count;
               redraw = 1;
               printf("menu: selecionado %d\n", sel);
            }
         }
         else if (('-' == c) || ('_' == c))
         {
            if (count > 0)
            {
               sel = (sel + count - 1) % count;
               redraw = 1;
               printf("menu: selecionado %d\n", sel);
            }
         }
         else if (('s' == c) || ('S' == c))
         {
            printf("menu: backend de saves: %s\n", save_store_backend_name());
            printf("menu: reavaliando o cartao SD...\n");
            save_store_rescan();
            printf("menu: backend ativo: %s\n", save_store_backend_name());
            rescan_sd = 1;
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
            flash_count = romstore_count();
            count = flash_count + sd_count;
            if (count <= 0)
               sel = 0;
            else if (sel >= count)
               sel = count - 1;
         }
      }

      if (rescan_sd)
      {
         sd_count = sd_roms_scan();
         flash_count = romstore_count();
         count = flash_count + sd_count;
         if (count <= 0)
            sel = 0;
         else if (sel >= count)
            sel = count - 1;
         redraw = 1;
         printf("menu: lista -> %d ESP + %d SD\n", flash_count, sd_count);
      }

      if (delete_req)
      {
         if (count > 0)
         {
            if (sel < flash_count)
            {
               const roms_entry_t *e = romstore_get(sel);

               if (NULL != e && menu_confirm_delete(e->name))
               {
                  int r = rom_delete_entry(sel);

                  printf("menu: exclusao retornou %d\n", r);
                  flash_count = romstore_count();
                  sd_count = sd_roms_scan();
                  count = flash_count + sd_count;
                  if (count <= 0)
                     sel = 0;
                  else if (sel >= count)
                     sel = count - 1;
               }

               redraw = 1;
            }
            else
            {
               const sd_rom_entry_t *e = sd_roms_get(sel - flash_count);

               menu_sd_delete_blocked((NULL != e) ? e->name : NULL);
               redraw = 1;
            }
         }

         delete_req = 0;
         choose = 0;
      }

      if (choose)
      {
         if (count <= 0)
         {
            choose = 0;
         }
         else if (sel < flash_count)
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
            const sd_rom_entry_t *e = sd_roms_get(sel - flash_count);

            if (NULL != e)
            {
               int r;

               printf("menu: importando '%s' do cartao SD...\n", e->name);
               r = rom_import_sd_entry(e);

               if (0 == r)
               {
                  printf("menu: importado; iniciando o jogo...\n");
                  return 0;
               }

               printf("menu: importacao falhou (%d)\n", r);
               flash_count = romstore_count();
               sd_count = sd_roms_scan();
               count = flash_count + sd_count;
               if (count <= 0)
                  sel = 0;
               else if (sel >= count)
                  sel = count - 1;
               redraw = 1;
            }
         }
         choose = 0;
      }

      if (!save_store_sd_info(NULL, NULL))
      {
         uint32_t now = millis();

         if ((int32_t)(now - next_sd_poll) >= 0)
         {
            next_sd_poll = now + 2000;

            if (SAVE_STORE_OK == save_store_poll_sd())
            {
               printf("menu: cartao SD reconhecido automaticamente\n");
               sd_count = sd_roms_scan();
               flash_count = romstore_count();
               count = flash_count + sd_count;
               if (count <= 0)
                  sel = 0;
               else if (sel >= count)
                  sel = count - 1;
               redraw = 1;
            }
            else
            {
               int hint = save_store_sd_module_hint();

               if (hint != last_hint)
               {
                  last_hint = hint;
                  redraw = 1;
               }
            }
         }
      }

      if (redraw)
      {
         menu_draw(sel, flash_count, count);
         redraw = 0;
      }

      delay(10);
   }

   return -1;
}
