/*
** gb_emu.cpp -- frontend do emulador Game Boy / Game Boy Color para ESP32
**
** Nucleo: Peanut-GB (fork tvecera@gbc-rtc-fix, commit a7919bb8be09)
** Hardware: ESP32-D0WD @ 240 MHz, 520 kB SRAM, sem PSRAM
**
** ROM mapeada via mmap na flash (romstore_data()) -- sem copia para RAM.
** Sem audio (ENABLE_SOUND=0) ate adicionar hardware I2S.
** Framebuffer: 8 bits/pixel (1 byte = indice de paleta do Peanut-GB).
** Salvar progresso: cart RAM em RAM (sem persistencia nesta versao).
** Saida: L1 + R1 + Triangulo (debounce de 30 frames).
*/

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>

/* Peanut-GB: inclui o nucleo. As flags sao definidas no platformio.ini:
**   PEANUT_FULL_GBC_SUPPORT=0  -> DMG
**   PEANUT_FULL_GBC_SUPPORT=1  -> GBC
**   ENABLE_SOUND=0
**   PEANUT_GB_HIGH_LCD_ACCURACY=0
*/
#define PEANUT_GB_IS_LITTLE_ENDIAN 1
#include "peanut_gb.h"

extern "C" {
#include "lcd.h"
#include "nes_input.h"
#include "romstore.h"
}

#include "gb_emu.h"

/* ------------------------------------------------------------------ */
/* Constantes                                                          */
/* ------------------------------------------------------------------ */

#define GB_LCD_W      160
#define GB_LCD_H      144
#define GB_FPS        59.73          /* taxa real do hardware Game Boy */
#define GB_FRAME_US   (1000000.0 / GB_FPS)

/* Combo de saida: L1 + R1 + Triangulo, mantidos por N frames */
#define EXIT_FRAMES   30

/* Numero de pixels no framebuffer (1 byte por pixel) */
#define FB_PIXELS     ((size_t)GB_LCD_W * GB_LCD_H)

/* ------------------------------------------------------------------ */
/* Estado global do emulador (alocado dinamicamente, nao estatico)     */
/* ------------------------------------------------------------------ */

struct gb_priv
{
   struct gb_s  *gb;           /* estrutura principal do Peanut-GB */
   uint8_t      *fb;           /* framebuffer 160x144 (1 byte/pixel) */
   uint8_t      *cart_ram;     /* save RAM do cartucho (se houver) */
   size_t        cart_ram_size;
   uint16_t      palette[4];   /* paleta DMG em RGB565 */
};

static struct gb_priv *s_priv = NULL;

/* Cache de ponteiros diretos em IRAM: elimina milhoes de chamadas indiretas */
static const uint8_t *s_rom_base       = NULL;
static uint8_t       *s_cart_ram_base  = NULL;
static size_t         s_cart_ram_size  = 0;
static uint8_t       *s_fb_base        = NULL;

/* ------------------------------------------------------------------ */
/* Callbacks criticos de desempenho em IRAM                           */
/* ------------------------------------------------------------------ */

/* Le um byte da ROM (acesso direto a flash via MMU mmap sem overhead de funcao). */
IRAM_ATTR static uint8_t gb_rom_read(struct gb_s *gb, const uint_fast32_t addr)
{
   (void)gb;
   return s_rom_base[addr];
}

/* Le/escreve na cart RAM em RAM interna. */
IRAM_ATTR static uint8_t gb_cart_ram_read(struct gb_s *gb, const uint_fast32_t addr)
{
   (void)gb;
   if (NULL == s_cart_ram_base || addr >= s_cart_ram_size)
      return 0xFF;

   return s_cart_ram_base[addr];
}

IRAM_ATTR static void gb_cart_ram_write(struct gb_s *gb, const uint_fast32_t addr,
                                        const uint8_t val)
{
   (void)gb;
   if (NULL == s_cart_ram_base || addr >= s_cart_ram_size)
      return;

   s_cart_ram_base[addr] = val;
}

/* Erro de ROM: imprime e retorna. */
static void gb_error(struct gb_s *gb, const enum gb_error_e err,
                     const uint16_t val)
{
   (void)gb;
   printf("[gb] erro %d (val=0x%04X)\n", (int)err, (unsigned)val);
}

/* Callback de scanline do LCD: preenche a linha do framebuffer. */
IRAM_ATTR static void gb_lcd_draw_line(struct gb_s *gb, const uint8_t *pixels,
                                       const uint_fast8_t line)
{
   (void)gb;
   uint8_t *dst = s_fb_base + (size_t)line * GB_LCD_W;
   memcpy(dst, pixels, GB_LCD_W);
}

/* ------------------------------------------------------------------ */
/* Paleta DMG                                                          */
/* ------------------------------------------------------------------ */

/* Converte R,G,B (0-255) para RGB565 */
static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
   return (uint16_t)(((uint16_t)(r >> 3) << 11) |
                     ((uint16_t)(g >> 2) <<  5) |
                     ((uint16_t)(b >> 3)));
}

/* Paleta estilo Game Boy Pocket / Monocromático (nítido em tela IPS, sem tons avermelhados/amarelados) */
static const uint16_t s_dmg_palette[4] = {
   /* shade 0 (mais claro - fundo branco) */ rgb565(0xF8, 0xF8, 0xF8),
   /* shade 1 (cinza claro)               */ rgb565(0xAC, 0xAC, 0xAC),
   /* shade 2 (cinza escuro)              */ rgb565(0x54, 0x54, 0x54),
   /* shade 3 (preto - texto/linhas)      */ rgb565(0x00, 0x00, 0x00),
};

/* ------------------------------------------------------------------ */
/* Input: DS4 -> JOYPAD do Game Boy                                    */
/* ------------------------------------------------------------------ */

#define GB_KEY_A       0x01
#define GB_KEY_B       0x02
#define GB_KEY_SELECT  0x04
#define GB_KEY_START   0x08
#define GB_KEY_RIGHT   0x10
#define GB_KEY_LEFT    0x20
#define GB_KEY_UP      0x40
#define GB_KEY_DOWN    0x80

static uint16_t gb_update_input(struct gb_s *gb)
{
   uint16_t btn = nes_input_poll();

   /* 1 = solto, 0 = pressionado (padrão oficial Peanut-GB) */
   uint8_t pad = 0xFF;

   if (btn & INP_A)      pad &= ~GB_KEY_A;
   if (btn & INP_B)      pad &= ~GB_KEY_B;
   if (btn & INP_SELECT) pad &= ~GB_KEY_SELECT;
   if (btn & INP_START)  pad &= ~GB_KEY_START;
   if (btn & INP_RIGHT)  pad &= ~GB_KEY_RIGHT;
   if (btn & INP_LEFT)   pad &= ~GB_KEY_LEFT;
   if (btn & INP_UP)     pad &= ~GB_KEY_UP;
   if (btn & INP_DOWN)   pad &= ~GB_KEY_DOWN;

   gb->direct.joypad = pad;
   return btn;
}

/* ------------------------------------------------------------------ */
/* Verificacao de combo de saida                                        */
/* ------------------------------------------------------------------ */

static int gb_check_exit(uint16_t btn)
{
   static int exit_count = 0;

   if ((btn & INP_EXT_L1) && (btn & INP_EXT_R1) && (btn & INP_EXT_TRI))
   {
      exit_count++;
      if (exit_count >= EXIT_FRAMES)
      {
         exit_count = 0;
         return 1;
      }
   }
   else
   {
      exit_count = 0;
   }

   return 0;
}

/* ------------------------------------------------------------------ */
/* Alocacao e liberacao                                                 */
/* ------------------------------------------------------------------ */

static struct gb_priv *gb_priv_alloc(void)
{
   struct gb_priv *p =
      (struct gb_priv *)heap_caps_malloc(sizeof(struct gb_priv),
                                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
   if (NULL == p)
      return NULL;

   memset(p, 0, sizeof(*p));

   p->gb = (struct gb_s *)heap_caps_malloc(sizeof(struct gb_s),
                                            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
   if (NULL == p->gb)
   {
      free(p);
      return NULL;
   }
   memset(p->gb, 0, sizeof(struct gb_s));

   p->fb = (uint8_t *)heap_caps_malloc(FB_PIXELS,
                                        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
   if (NULL == p->fb)
   {
      free(p->gb);
      free(p);
      return NULL;
   }
   memset(p->fb, 0, FB_PIXELS);
   s_fb_base = p->fb;

   return p;
}

static void gb_priv_free(struct gb_priv *p)
{
   s_rom_base       = NULL;
   s_cart_ram_base  = NULL;
   s_cart_ram_size  = 0;
   s_fb_base        = NULL;

   if (NULL == p)
      return;

   if (NULL != p->cart_ram)
   {
      free(p->cart_ram);
      p->cart_ram      = NULL;
      p->cart_ram_size = 0;
   }

   if (NULL != p->fb)
   {
      free(p->fb);
      p->fb = NULL;
   }

   if (NULL != p->gb)
   {
      free(p->gb);
      p->gb = NULL;
   }

   free(p);
}

/* ------------------------------------------------------------------ */
/* gb_main()                                                           */
/* ------------------------------------------------------------------ */

extern "C" void gb_main(void)
{
   enum gb_init_error_e init_err;
   size_t cart_ram_size;
   int sys = romstore_current_system();
   bool is_gbc = (sys == ROMS_SYSTEM_GBC);

   printf("[gb] iniciando %s: '%s'\n",
          is_gbc ? "GBC" : "GB",
          romstore_current_name());

   printf("[gb] heap livre antes: %u bytes\n",
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));

   /* Cache direto da ROM mapeada em flash */
   s_rom_base = (const uint8_t *)romstore_data();

   /* 1) Aloca estruturas */
   s_priv = gb_priv_alloc();
   if (NULL == s_priv)
   {
      printf("[gb] erro: sem RAM para struct gb_s (%u bytes necessarios)\n",
             (unsigned)sizeof(struct gb_s));
      return;
   }

   /* 2) Inicializa o nucleo */
   s_priv->gb->direct.priv = s_priv;

   init_err = gb_init(s_priv->gb, gb_rom_read, gb_cart_ram_read,
                      gb_cart_ram_write, gb_error, s_priv);

   if (GB_INIT_NO_ERROR != init_err)
   {
      printf("[gb] erro de inicializacao: %d\n", (int)init_err);
      gb_priv_free(s_priv);
      s_priv = NULL;
      return;
   }

   /* 3) Cart RAM */
   cart_ram_size = (size_t)gb_get_save_size(s_priv->gb);
   if (cart_ram_size > 0)
   {
      s_priv->cart_ram = (uint8_t *)heap_caps_malloc(
         cart_ram_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

      if (NULL != s_priv->cart_ram)
      {
         memset(s_priv->cart_ram, 0xFF, cart_ram_size);
         s_priv->cart_ram_size = cart_ram_size;
         s_cart_ram_base       = s_priv->cart_ram;
         s_cart_ram_size       = cart_ram_size;
         printf("[gb] cart RAM: %u bytes alocados\n", (unsigned)cart_ram_size);
      }
      else
      {
         printf("[gb] aviso: sem RAM para cart RAM (%u bytes) -- progresso nao salvo\n",
                (unsigned)cart_ram_size);
         s_priv->cart_ram_size = 0;
         s_cart_ram_base       = NULL;
         s_cart_ram_size       = 0;
      }
   }

   /* 4) LCD callback */
   gb_init_lcd(s_priv->gb, gb_lcd_draw_line);
   s_priv->gb->direct.frame_skip = 0;

   /* 5) Paleta DMG */
   memcpy(s_priv->palette, s_dmg_palette, sizeof(s_dmg_palette));

   /* 6) Limpa a tela e bordas */
   lcd_display_wait_idle();
   lcd_clear_gb_borders();
   lcd_clear(LCD_COLOR_BLACK);

   printf("[gb] heap livre em jogo: %u bytes\n",
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
   printf("[gb] sizeof(gb_s)=%u  fb=%u\n",
          (unsigned)sizeof(struct gb_s), (unsigned)FB_PIXELS);
   printf("[gb] iniciado. L1+R1+Tri para sair.\n");

   /* 7) Loop principal */
   uint32_t frame     = 0;
   int64_t  target_us = esp_timer_get_time();
   int64_t  fps_t     = target_us;
   uint32_t fps_f     = 0;

   for (;;)
   {
      target_us += (int64_t)GB_FRAME_US;

      /* Atualiza o joypad antes do frame */
      uint16_t btn = gb_update_input(s_priv->gb);

      /* Roda um frame do emulador */
      gb_run_frame(s_priv->gb);
      frame++;
      fps_f++;

      /* Envia o frame para o display */
      lcd_push_gb_frame(s_priv->fb, GB_LCD_W, GB_LCD_H, s_priv->palette);

      /* Log a cada 300 frames (~5 s) */
      if (fps_f >= 300)
      {
         int64_t now_us = esp_timer_get_time();
         double elapsed = (double)(now_us - fps_t) / 1e6;
         double fps     = (double)fps_f / elapsed;

         printf("[gb] frame=%u fps=%.1f heap=%u\n",
                frame, fps,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));

         fps_t = now_us;
         fps_f = 0;
      }

      /* Verifica combo de saida */
      if (gb_check_exit(btn))
      {
         printf("[gb] saindo por L1+R1+Tri\n");
         break;
      }

      /* Pacing suave sem efeito elastico:
      ** Se estivermos no tempo, aguarda a diferenca.
      ** Se atrasar mais de 2 frames (quedas bruscas de FPS), resincroniza target_us
      ** para nao acelerar nem engasgar tentando pagar divida passada. */
      int64_t now   = esp_timer_get_time();
      int64_t delta = target_us - now;

      if (delta > 500)
      {
         delayMicroseconds((uint32_t)delta);
      }
      else if (delta < -(int64_t)(GB_FRAME_US * 2))
      {
         target_us = now;
      }
   }

   /* 8) Libera recursos */
   lcd_display_wait_idle();

   gb_priv_free(s_priv);
   s_priv = NULL;

   printf("[gb] recursos liberados. heap livre: %u bytes\n",
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}
