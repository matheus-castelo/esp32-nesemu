/*
** main.cpp -- ponto de entrada do ESP32-NESEMU
**
** Fluxo:
**   display -> store de ROMs (mmap da flash) -> Bluetooth (DS4) -> menu
**   menu -> escolher ROM -> nofrendo_main() ou gb_main() -> volta ao menu
*/

#include <Arduino.h>
#include <esp_heap_caps.h>

extern "C" {
#include "lcd.h"
#include "menu.h"
#include "nes_input.h"
#include "romstore.h"
#include "save_store.h"
#include "vid_drv.h"

int nofrendo_main(int argc, char *argv[]);
int nesemu_mapper_supported(int mapper);
}

#include "gb_emu.h"
#include "emu_arena.h"

static uint8_t *s_arena = NULL;
static size_t   s_arena_size = 0;
static size_t   s_arena_used = 0;

void emu_arena_reset(size_t reserved_prefix)
{
   s_arena_used = (reserved_prefix <= s_arena_size) ? reserved_prefix : 0;
}

void *emu_arena_alloc(size_t size)
{
   size_t aligned = (size + 15u) & ~(size_t)15u;
   void *ptr;

   if (NULL == s_arena || aligned > s_arena_size - s_arena_used)
      return NULL;

   ptr = s_arena + s_arena_used;
   s_arena_used += aligned;
   return ptr;
}

int emu_arena_owns(const void *ptr)
{
   uintptr_t p = (uintptr_t)ptr;
   uintptr_t base = (uintptr_t)s_arena;

   if (NULL == s_arena || NULL == ptr)
      return 0;

   return (p >= base && p < base + s_arena_size);
}

extern "C" int nesemu_serial_poll(void)
{
   if (!Serial.available())
      return -1;

   return Serial.read();
}

static void memtrace(const char *tag)
{
   printf("main: %-22s RAM livre %7u  min %7u  maior %6u  DMA %6u\n", tag,
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
          (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
          (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA));
}

/* Bloco reservado no setup para o framebuffer (evita malloc posterior) */
uint8_t *framebuffer_pool = NULL;
static void reserve_framebuffer_pool(void)
{
   s_arena = (uint8_t *)malloc(EMU_ARENA_SIZE);
   if (NULL == s_arena)
   {
      printf("AVISO: falha ao reservar a arena de emulacao\n");
      return;
   }

   s_arena_size = EMU_ARENA_SIZE;
   s_arena_used = 0;
   framebuffer_pool = s_arena;
}

void setup()
{
   reserve_framebuffer_pool();  /* Reserva ANTES de qualquer outra alocação */

   Serial.begin(115200);
   delay(300);

   printf("\n=== ESP32-NESEMU ===\n");

   memtrace("inicio do setup");

   lcd_init();
   lcd_display_start();

   memtrace("apos o display");

   if (0 != romstore_init())
      printf("aviso: nenhum ROM gravado (use tools/pack_roms.py)\n");
   else
      printf("%d ROM(s) disponivel(is)\n", romstore_count());

   memtrace("apos o store de ROMs");

   save_store_init();

   memtrace("apos o save store");

   nes_input_init();

   memtrace("apos o Bluetooth (PS4)");

   lcd_benchmark();

   memtrace("fim do setup");
}

static void show_unsupported_mapper(int mapper)
{
   char line[40];

   printf("menu: mapper %d nao suportado pelo nofrendo\n", mapper);
   lcd_display_wait_idle();
   lcd_clear(LCD_COLOR_BLACK);
   lcd_set_font(2);
   lcd_text_center(70, "Jogo nao suportado", LCD_COLOR_RED, LCD_COLOR_BLACK);
   lcd_set_font(1);
   snprintf(line, sizeof(line), "Mapper NES %d", mapper);
   lcd_text_center(112, line, LCD_COLOR_WHITE, LCD_COLOR_BLACK);
   lcd_text_center(136, "Escolha outro jogo", LCD_COLOR_GRAY, LCD_COLOR_BLACK);
   delay(2500);
}

static void show_launch_error(void)
{
   lcd_display_wait_idle();
   lcd_clear(LCD_COLOR_BLACK);
   lcd_set_font(2);
   lcd_text_center(80, "Nao foi possivel", LCD_COLOR_RED, LCD_COLOR_BLACK);
   lcd_text_center(108, "iniciar o jogo", LCD_COLOR_RED, LCD_COLOR_BLACK);
   lcd_set_font(1);
   lcd_text_center(146, "Memoria insuficiente", LCD_COLOR_GRAY, LCD_COLOR_BLACK);
   delay(2200);
}

void loop()
{
   int idx = menu_run();

   if (idx < 0)
      return;

   if (0 != romstore_select(idx))
   {
      printf("menu: falha ao preparar o ROM\n");
      delay(1000);
      return;
   }

   printf("menu: iniciando '%s' (mapper %d)\n",
          romstore_current_name(), romstore_current_mapper());

   lcd_display_start();

   int sys = romstore_current_system();

   if (ROMS_SYSTEM_NES == sys &&
       !nesemu_mapper_supported(romstore_current_mapper()))
   {
      show_unsupported_mapper(romstore_current_mapper());
      romstore_unload();
      delay(100);
      return;
   }

   if (sys == ROMS_SYSTEM_GB || sys == ROMS_SYSTEM_GBC)
   {
      /* O Game Boy usa a arena desde o inicio (gb_s + framebuffer). */
      emu_arena_reset(0);
      vid_reset_framebuffer();
      printf("gb: arena de %u bytes (%u livres no heap)\n",
             (unsigned)EMU_ARENA_SIZE,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
      gb_main();
   }
   else
   {
      /* Framebuffer NES nos primeiros 66 kB; o restante serve de VRAM/SRAM. */
      emu_arena_reset(EMU_ARENA_NES_FB);
      vid_reset_framebuffer();

      if (0 != nofrendo_main(0, NULL))
         show_launch_error();
   }

   printf("menu: voltando ao menu (pend=%d slots=%d dma=%d stack=%u)\n",
          lcd_display_pending(), lcd_display_slots(), lcd_display_dma(),
          (unsigned)lcd_display_stack_free());

   lcd_display_wait_idle();

   lcd_display_stop();
   romstore_unload();

   memtrace("apos o jogo");
   delay(100);
}
