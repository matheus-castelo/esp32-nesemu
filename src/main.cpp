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

int nofrendo_main(int argc, char *argv[]);
}

#include "gb_emu.h"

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

void setup()
{
   Serial.begin(115200);
   delay(300);

   printf("\n=== ESP32-NESEMU ===\n");

   memtrace("inicio do setup");

   /* 1) display */
   lcd_init();
   lcd_display_start();

   memtrace("apos o display");

   /* 2) ROMs gravados na particao "roms" da flash */
   if (0 != romstore_init())
      printf("aviso: nenhum ROM gravado (use tools/pack_roms.py)\n");
   else
      printf("%d ROM(s) disponivel(is)\n", romstore_count());

   memtrace("apos o store de ROMs");

   save_store_init();

   memtrace("apos o save store");

   /* 3) controle PS4 via Bluetooth */
   nes_input_init();

   memtrace("apos o Bluetooth (PS4)");

   /* 4) mede a taxa efetiva do barramento de video */
   lcd_benchmark();

   memtrace("fim do setup");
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

   /* A task de display e os slots de video foram liberados ao voltar ao
   ** menu; recria antes de emular. */
   lcd_display_start();

   /* Despacha pelo sistema do ROM selecionado */
   int sys = romstore_current_system();

   if (sys == ROMS_SYSTEM_GB || sys == ROMS_SYSTEM_GBC)
   {
      gb_main();
   }
   else
   {
      /* O nofrendo roda o jogo aqui e devolve quando o jogador pede para sair
      ** (L1 + R1 + Triangulo) ou quando o ROM falha ao carregar. */
      nofrendo_main(0, NULL);
   }

   printf("menu: voltando ao menu (pend=%d slots=%d dma=%d stack=%u)\n",
          lcd_display_pending(), lcd_display_slots(), lcd_display_dma(),
          (unsigned)lcd_display_stack_free());

   lcd_display_wait_idle();

   /* Devolve ao menu/Bluetooth toda a RAM que so' era necessaria durante
   ** o jogo: buffers do anel, task de display e copia do ROM. */
   lcd_display_stop();
   romstore_unload();

   memtrace("apos o jogo");
   delay(100);
}
