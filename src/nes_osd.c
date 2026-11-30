/*
** nes_osd.c -- camada OSD (sistema operacional) do nofrendo para o ESP32
**
** Display : ST7789 240x240 via TFT_eSPI (src/lcd.cpp)
** Controle: PS4 via Bluetooth (src/nes_input.cpp)
** ROMs    : particao "roms" mapeada na flash (src/romstore.c)
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <esp_timer.h>
#include <esp_system.h>
#include <esp_heap_caps.h>

/*
** O nofrendo define bool/false/true como enum em noftypes.h, o que conflita
** com o stdbool.h que vem junto dos headers do ESP-IDF. Como os headers do
** ESP ja foram incluidos acima, basta remover os macros antes de incluir o
** nucleo do emulador.
*/
#undef bool
#undef false
#undef true

#include <noftypes.h>
#include <nofconfig.h>
#include <log.h>
#include <osd.h>
#include <nofrendo.h>
#include <bitmap.h>
#include <vid_drv.h>
#include <nes.h>
#include <event.h>
#include <gui.h>
#include <nesinput.h>

#include "lcd.h"
#include "nes_input.h"
#include "romstore.h"
#include "save_store.h"

#define DEFAULT_WIDTH   256
#define DEFAULT_HEIGHT  240

/* Amostras de audio geradas pelo APU (ainda nao tocando em nenhum DAC) */
#define DEFAULT_SAMPLERATE   22100
#define DEFAULT_BPS          16

static char configfilename[] = "nofrendo.cfg";

/* ------------------------------------------------------------------ */
/* Video                                                               */
/* ------------------------------------------------------------------ */

static uint16_t s_palette[256];

/* Diagnostico sob demanda (tecla 's' na serial durante o jogo). Nao imprime
** nada quando desligado, portanto nao introduz engasgo no uso normal. */
extern int nesemu_serial_poll(void);

static int      s_stat_enabled = 0;
static uint32_t s_stat_frames = 0;
static uint32_t s_stat_window_us = 0;

static int  v_init(int width, int height);
static void v_shutdown(void);
static int  v_setmode(int width, int height);
static void v_set_palette(rgb_t *pal);
static void v_clear(uint8 color);
static bitmap_t *v_lock_write(void);
static void v_free_write(int num_dirties, rect_t *dirty_rects);
static void v_custom_blit(bitmap_t *bmp, int num_dirties, rect_t *dirty_rects);

static viddriver_t s_driver =
{
   "ESP32 ST7789",     /* name */
   v_init,              /* init */
   v_shutdown,          /* shutdown */
   v_setmode,           /* set_mode */
   v_set_palette,       /* set_palette */
   v_clear,             /* clear */
   v_lock_write,        /* lock_write */
   v_free_write,        /* free_write */
   v_custom_blit,       /* custom_blit */
   false                /* invalidate */
};

/* Bitmap "de tela" ficticio: o nofrendo so usa para informar dimensoes.
** O desenho real acontece em v_custom_blit (ver src/lcd.cpp). */
static uint8    s_dummy[16];
static bitmap_t *s_dummy_bmp = NULL;

void osd_getvideoinfo(vidinfo_t *info)
{
   info->default_width = DEFAULT_WIDTH;
   info->default_height = DEFAULT_HEIGHT;
   info->driver = &s_driver;
}

static int v_init(int width, int height)
{
   (void)width;
   (void)height;

   /* Diagnostico sempre comeca desligado em cada partida. */
   s_stat_enabled = 0;
   s_stat_frames = 0;
   s_stat_window_us = 0;

   /* Este bitmap e' so um descritor para vid_findmode()/lock_write(); nao
   ** recebe pixels (o blit customizado usa o framebuffer do nofrendo). Uma
   ** linha basta e economiza ~1 kB de heap durante o jogo. */
   if (NULL == s_dummy_bmp)
      s_dummy_bmp = bmp_createhw(s_dummy, LCD_WIDTH, 1, LCD_WIDTH * 2);

   if (NULL == s_dummy_bmp)
   {
      printf("osd: sem RAM para o bitmap de video\n");
      return -1;
   }

   return 0;
}

static void v_shutdown(void)
{
   if (NULL != s_dummy_bmp)
   {
      bmp_destroy(&s_dummy_bmp);
   }
}

static int v_setmode(int width, int height)
{
   (void)width;
   (void)height;
   return 0;
}

/* Converte a paleta do NES (256 entradas RGB) para RGB565 */
static void v_set_palette(rgb_t *pal)
{
   int i;

   for (i = 0; i < 256; i++)
      s_palette[i] = lcd_rgb565((uint8_t)pal[i].r, (uint8_t)pal[i].g, (uint8_t)pal[i].b);
}

static void v_clear(uint8 color)
{
   (void)color;
   lcd_clear(LCD_COLOR_BLACK);
}

static bitmap_t *v_lock_write(void)
{
   return s_dummy_bmp;
}

static void v_free_write(int num_dirties, rect_t *dirty_rects)
{
   (void)num_dirties;
   (void)dirty_rects;
}

static void v_custom_blit(bitmap_t *bmp, int num_dirties, rect_t *dirty_rects)
{
   (void)num_dirties;
   (void)dirty_rects;

   if (NULL == bmp)
      return;

   /* Quadro do NES (256x240 indexado) -> display 240x240.
   ** A conversao acontece nesta thread (core 1) e o envio pelo SPI na task
   ** de display (core 0). Nao ha HUD nem printf por frame: ambos usariam
   ** o mesmo SPI/UART e produziriam engasgos periodicos. */
   lcd_push_nes_frame(bmp->line[0], bmp->width, bmp->pitch, bmp->height, s_palette);

   if (s_stat_enabled)
   {
      uint32_t now = (uint32_t)esp_timer_get_time();

      s_stat_frames++;

      if (0 == s_stat_window_us)
         s_stat_window_us = now;
      else if (now - s_stat_window_us >= 1000000)
      {
         uint32_t elapsed = now - s_stat_window_us;

         printf("stat: fps=%u frame=%u.%02u ms heap=%u pend=%d\n",
                (unsigned)((s_stat_frames * 1000000U) / elapsed),
                (unsigned)(elapsed / (s_stat_frames * 1000U)),
                (unsigned)((elapsed / s_stat_frames) % 1000U) / 10U,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                lcd_display_pending());

         s_stat_frames = 0;
         s_stat_window_us = now;
      }
   }
}

/* ------------------------------------------------------------------ */
/* Som (APU roda, mas ainda nao ha saida de audio)                      */
/* ------------------------------------------------------------------ */

static void (*s_audio_callback)(void *buffer, int length) = NULL;

void osd_setsound(void (*playfunc)(void *buffer, int length))
{
   s_audio_callback = playfunc;
}

void osd_getsoundinfo(sndinfo_t *info)
{
   info->sample_rate = DEFAULT_SAMPLERATE;
   info->bps = DEFAULT_BPS;
}

/* ------------------------------------------------------------------ */
/* Timer (esp_timer de 60 Hz)                                          */
/* ------------------------------------------------------------------ */

static esp_timer_handle_t s_timer = NULL;
static void (*s_timer_func)(void) = NULL;

static void timer_cb(void *arg)
{
   (void)arg;
   if (NULL != s_timer_func)
      s_timer_func();
}

int osd_installtimer(int frequency, void *func, int funcsize, void *counter,
                     int countersize)
{
   esp_timer_create_args_t args;

   (void)funcsize;
   (void)counter;
   (void)countersize;

   if (s_timer != NULL)
      return 0;

   s_timer_func = (void (*)(void))func;

   memset(&args, 0, sizeof(args));
   args.callback = timer_cb;
   args.name = "nes";
   args.dispatch_method = ESP_TIMER_TASK;

   if (ESP_OK != esp_timer_create(&args, &s_timer))
   {
      printf("osd: falha ao criar o timer\n");
      return -1;
   }

   /* 60 Hz -> 16666 us */
   if (ESP_OK != esp_timer_start_periodic(s_timer, 1000000 / frequency))
   {
      printf("osd: falha ao iniciar o timer\n");
      esp_timer_delete(s_timer);
      s_timer = NULL;
      s_timer_func = NULL;
      return -1;
   }

   return 0;
}

/* ------------------------------------------------------------------ */
/* Entrada                                                             */
/* ------------------------------------------------------------------ */

void osd_getinput(void)
{
   /* Disposicao dos bits (ver nesinput.h / event.c do nofrendo):
   **   bit 0 = select, bit 3 = start, bits 4-7 = dpad,
   **   bit 12 = soft reset, bit 13 = A, bit 14 = B, bit 15 = hard reset */
   static const int ev[16] =
   {
      event_joypad1_select, 0, 0, event_joypad1_start,
      event_joypad1_up, event_joypad1_right, event_joypad1_down, event_joypad1_left,
      0, 0, 0, 0, event_soft_reset, event_joypad1_a, event_joypad1_b, event_hard_reset
   };
   /* Comeca em "nenhum botao": com 0xffff o primeiro poll gerava um evento
   ** MAKE para todos os bits, inclusive hard/soft reset, e o jogo reiniciava
   ** tres vezes logo ao entrar. */
   static uint16_t oldb = 0;

   int cmd = nesemu_serial_poll();

   if ('q' == cmd || 'Q' == cmd)
   {
      printf("osd: saindo por comando serial\n");
      main_quit();
      return;
   }

   if ('s' == cmd || 'S' == cmd)
   {
      s_stat_enabled = !s_stat_enabled;
      s_stat_frames = 0;
      s_stat_window_us = 0;
      printf("stat: %s\n", s_stat_enabled ? "ligado" : "desligado");
   }

   uint16_t b = nes_input_poll();
   uint16_t chg = (uint16_t)(b ^ oldb);
   int x;

   oldb = b;

   /* L1 + R1 + Triangulo: volta para o menu */
   if ((b & (INP_EXT_L1 | INP_EXT_R1 | INP_EXT_TRI)) ==
       (INP_EXT_L1 | INP_EXT_R1 | INP_EXT_TRI))
   {
      printf("osd: voltando ao menu\n");
      main_quit();
      return;
   }

   for (x = 0; x < 16; x++)
   {
      if (chg & 1)
      {
         event_t evh = event_get(ev[x]);
         if (evh)
            evh((b & 1) ? INP_STATE_MAKE : INP_STATE_BREAK);
      }
      chg >>= 1;
      b >>= 1;
   }

   {
      static int64_t s_last_nes_save_us = 0;
      int64_t now_us = esp_timer_get_time();

      if (0 == s_last_nes_save_us)
      {
         s_last_nes_save_us = now_us;
      }
      else if (now_us - s_last_nes_save_us >= (120LL * 1000000LL))
      {
         nes_t *machine = nes_getcontextptr();
         if (machine && machine->rominfo &&
             (machine->rominfo->flags & ROM_FLAG_BATTERY) &&
             machine->rominfo->sram)
         {
            size_t len = (size_t)0x0400 * machine->rominfo->sram_banks;
            osd_savesram(machine->rominfo->sram, len);
         }
         s_last_nes_save_us = now_us;
      }
   }
}

void osd_getmouse(int *x, int *y, int *button)
{
   if (x) *x = 0;
   if (y) *y = 0;
   if (button) *button = 0;
}

/* ------------------------------------------------------------------ */
/* Sistema de arquivos / ROM                                           */
/* ------------------------------------------------------------------ */

void osd_fullname(char *fullname, const char *shortname)
{
   strncpy(fullname, shortname, PATH_MAX);
   fullname[PATH_MAX] = '\0';
}

char *osd_newextension(char *string, char *ext)
{
   (void)ext;
   return string;
}

int osd_makesnapname(char *filename, int len)
{
   (void)filename;
   (void)len;
   return -1;
}

/* Entrega ao nofrendo o .nes selecionado (mapeado na flash ou copiado
** para a RAM, conforme a espaco disponivel -- ver romstore.c). */
char *osd_getromdata(void)
{
   return (char *)romstore_data();
}

int osd_savesram(const void *data, size_t len)
{
   char key[SAVE_STORE_KEY_MAX];

   if (NULL == data || 0 == len)
      return SAVE_STORE_ERR;

   if (0 != save_store_make_key(romstore_current_name(),
                                romstore_current_size(),
                                (uint8_t)romstore_current_system(),
                                key, sizeof(key)))
   {
      printf("[save] nes: falha ao gerar chave para '%s'\n", romstore_current_name());
      return SAVE_STORE_ERR;
   }

   int r = save_store_write(key, (uint8_t)romstore_current_system(),
                            romstore_current_size(), data, len);
   if (r == SAVE_STORE_OK)
      printf("[save] nes: SRAM gravada (%u bytes, %s)\n", (unsigned)len, key);
   else
      printf("[save] nes: erro ao gravar SRAM (%d)\n", r);

   return r;
}

int osd_loadsram(void *data, size_t max_len, size_t *out_len)
{
   char key[SAVE_STORE_KEY_MAX];

   if (NULL == data || 0 == max_len)
      return SAVE_STORE_ERR;

   if (0 != save_store_make_key(romstore_current_name(),
                                romstore_current_size(),
                                (uint8_t)romstore_current_system(),
                                key, sizeof(key)))
   {
      printf("[save] nes: falha ao gerar chave para '%s'\n", romstore_current_name());
      return SAVE_STORE_ERR;
   }

   int r = save_store_read(key, (uint8_t)romstore_current_system(),
                           romstore_current_size(), data, max_len, out_len);
   if (r == SAVE_STORE_OK)
      printf("[save] nes: SRAM carregada (%u bytes, %s)\n",
             (unsigned)(out_len ? *out_len : max_len), key);
   else if (r == SAVE_STORE_NOT_FOUND)
      printf("[save] nes: sem save anterior para %s\n", key);
   else
      printf("[save] nes: erro ao carregar SRAM (%d)\n", r);

   return r;
}

/* ------------------------------------------------------------------ */
/* Inicializacao / encerramento                                         */
/* ------------------------------------------------------------------ */

static int logprint(const char *string)
{
   printf("%s", string);
   fflush(stdout);
   return (int)strlen(string);
}

/* Diagnostico de heap: mostra quanto de RAM ainda existe em cada etapa */
void osd_memtrace(const char *tag)
{
   printf("osd: %-24s RAM livre %7u bytes\n", tag,
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
   fflush(stdout);
}

int osd_init(void)
{
   log_chain_logfunc(logprint);

   osd_memtrace("osd_init");

   return 0;
}

void osd_shutdown(void)
{
   if (NULL != s_timer)
   {
      esp_timer_stop(s_timer);
      esp_timer_delete(s_timer);
      s_timer = NULL;
   }
   s_timer_func = NULL;
}

int osd_main(int argc, char *argv[])
{
   const char *name = romstore_current_name();

   (void)argc;
   (void)argv;

   config.filename = configfilename;

   if (NULL == name || '\0' == name[0])
      name = "jogo.nes";

   return main_loop(name, system_nes);
}
