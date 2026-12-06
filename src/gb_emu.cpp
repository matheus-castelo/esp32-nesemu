/*
** gb_emu.cpp -- frontend do emulador Game Boy / Game Boy Color para ESP32
**
** Nucleo: Peanut-GB (fork tvecera@gbc-rtc-fix, commit a7919bb8be09)
** Hardware: ESP32-D0WD @ 240 MHz, 520 kB SRAM, sem PSRAM
**
** ROM mapeada via mmap na flash (romstore_data()) -- sem copia para RAM.
** Sem audio (ENABLE_SOUND=0) ate adicionar hardware I2S.
** Framebuffer: 8 bits/pixel (1 byte = indice de paleta do Peanut-GB).
** Video: 160x144 em 1:1, centralizado no painel 240x240 (bordas pretas).
** Saves: cart RAM persistida no LittleFS da particao "saves" quando cabe
** na RAM; jogos com 32 kB de cart RAM rodam sem salvar (limite sem PSRAM).
** Saida: L1 + R1 + Triangulo (debounce de 30 frames).
*/

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>

#define PEANUT_GB_IS_LITTLE_ENDIAN 1
#include "peanut_gb.h"

#undef LCD_WIDTH
#undef LCD_HEIGHT

extern "C" {
#include "emu_arena.h"
#include "lcd.h"
#include "nes_input.h"
#include "romstore.h"
#include "save_store.h"
}

#include "gb_emu.h"

#define GB_LCD_W      160
#define GB_LCD_H      144
#define GB_FPS        59.73
#define GB_FRAME_US   (1000000.0 / GB_FPS)

#define EXIT_FRAMES   30

#define GB_AUTOSAVE_US (120LL * 1000000LL)

#define FB_PIXELS     ((size_t)GB_LCD_W * GB_LCD_H)

struct gb_priv
{
   struct gb_s  *gb;
   uint8_t      *fb;
   uint8_t      *cart_ram;
   size_t        cart_ram_size;
   uint16_t      palette[64];
};

static struct gb_priv *s_priv = NULL;

static bool     s_cart_dirty = false;
static bool     s_save_key_valid = false;
static char     s_save_key[SAVE_STORE_KEY_MAX];
static int64_t  s_last_save_us = 0;

static const uint8_t *s_rom_base       = NULL;
static size_t         s_rom_size       = 0;
static uint8_t       *s_cart_ram_base  = NULL;
static size_t         s_cart_ram_size  = 0;
static uint8_t       *s_fb_base        = NULL;
static volatile bool  s_gb_error       = false;

IRAM_ATTR static uint8_t gb_rom_read(struct gb_s *gb, const uint_fast32_t addr)
{
   (void)gb;
   if (NULL == s_rom_base || addr >= s_rom_size)
      return 0xFF;

   return s_rom_base[addr];
}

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
   s_cart_dirty = true;
}

static void gb_error(struct gb_s *gb, const enum gb_error_e err,
                     const uint16_t val)
{
   (void)gb;
   s_gb_error = true;
   printf("[gb] erro %d (val=0x%04X)\n", (int)err, (unsigned)val);
}

IRAM_ATTR static void gb_lcd_draw_line(struct gb_s *gb, const uint8_t *pixels,
                                       const uint_fast8_t line)
{
   (void)gb;
   uint8_t *dst = s_fb_base + (size_t)line * GB_LCD_W;
   memcpy(dst, pixels, GB_LCD_W);
}

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
   return (uint16_t)(((uint16_t)(r >> 3) << 11) |
                     ((uint16_t)(g >> 2) <<  5) |
                     ((uint16_t)(b >> 3)));
}

static const uint16_t s_dmg_palette[4] = {
    rgb565(0xF8, 0xF8, 0xF8),
    rgb565(0xAC, 0xAC, 0xAC),
    rgb565(0x54, 0x54, 0x54),
    rgb565(0x00, 0x00, 0x00),
};

static inline uint16_t rgb555_to_565(uint16_t v)
{
   uint16_t r = (v >> 10) & 0x1F;
   uint16_t g = (v >>  5) & 0x1F;
   uint16_t b =  v        & 0x1F;

   return (uint16_t)((r << 11) | (((g << 1) | (g >> 4)) << 5) | b);
}

static void gb_update_palette(struct gb_priv *p)
{
   int i;

#if PEANUT_FULL_GBC_SUPPORT
   if (p->gb->cgb.cgbMode)
   {
      for (i = 0; i < 64; i++)
         p->palette[i] = rgb555_to_565(p->gb->cgb.fixPalette[i]);
      return;
   }
#endif

   for (i = 0; i < 4; i++)
   {
      uint16_t c = s_dmg_palette[i];

      p->palette[i]          = c;
      p->palette[0x10 | i]   = c;
      p->palette[0x20 | i]   = c;
      p->palette[0x30 | i]   = c;
   }
}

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

static int gb_check_exit(uint16_t btn)
{
   static int exit_count = 0;

   if (nes_input_ps_pressed())
   {
      printf("[gb] voltando ao menu pelo botao PS\n");
      return 1;
   }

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

static struct gb_priv *gb_priv_alloc(void)
{
   struct gb_priv *p =
      (struct gb_priv *)heap_caps_malloc(sizeof(struct gb_priv),
                                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
   if (NULL == p)
      return NULL;

   memset(p, 0, sizeof(*p));

   p->gb = (struct gb_s *)emu_arena_alloc(sizeof(struct gb_s));
   if (NULL == p->gb)
   {
      free(p);
      return NULL;
   }
   memset(p->gb, 0, sizeof(struct gb_s));

   p->fb = (uint8_t *)emu_arena_alloc(FB_PIXELS);
   if (NULL == p->fb)
   {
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
   s_rom_size       = 0;
   s_cart_ram_base  = NULL;
   s_cart_ram_size  = 0;
   s_fb_base        = NULL;
   s_gb_error       = false;
   s_cart_dirty     = false;
   s_save_key_valid = false;
   s_save_key[0]    = '\0';
   s_last_save_us   = 0;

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
      if (!emu_arena_owns(p->fb))
         free(p->fb);
      p->fb = NULL;
   }

   if (NULL != p->gb)
   {
      if (!emu_arena_owns(p->gb))
         free(p->gb);
      p->gb = NULL;
   }

   free(p);
}

static int gb_save_prepare_key(void)
{
   if (s_save_key_valid)
      return 0;

   if (0 != save_store_make_key(romstore_current_name(),
                                romstore_current_size(),
                                (uint8_t)romstore_current_system(),
                                s_save_key, sizeof(s_save_key)))
   {
      printf("[save] nao foi possivel gerar a chave do jogo\n");
      return -1;
   }

   s_save_key_valid = true;
   return 0;
}

static void gb_save_load(void)
{
   size_t got = 0;
   int r;

   if (NULL == s_priv || NULL == s_priv->cart_ram ||
       s_priv->cart_ram_size == 0)
      return;

   if (0 != gb_save_prepare_key())
      return;

   r = save_store_read(s_save_key,
                       (uint8_t)romstore_current_system(),
                       romstore_current_size(),
                       s_priv->cart_ram,
                       s_priv->cart_ram_size,
                       &got);

   if (SAVE_STORE_OK == r && got == s_priv->cart_ram_size)
   {
      s_cart_dirty = false;
      printf("[save] cart RAM carregada: %u bytes (%s)\n",
             (unsigned)got, s_save_key);
   }
   else if (SAVE_STORE_NOT_FOUND == r)
   {
      printf("[save] sem save anterior; cart RAM inicializada em 0xFF\n");
   }
   else if (SAVE_STORE_SIZE == r)
   {
      printf("[save] save com tamanho diferente (%u esperado) -- ignorado\n",
             (unsigned)s_priv->cart_ram_size);
   }
   else
   {
      printf("[save] aviso: falha ao ler save (%d) -- comecando em 0xFF\n", r);
   }

   s_last_save_us = esp_timer_get_time();
}

static int gb_save_flush(const char *motivo)
{
   int r;

   if (NULL == s_priv || NULL == s_priv->cart_ram ||
       s_priv->cart_ram_size == 0 || !s_cart_dirty)
      return SAVE_STORE_OK;

   if (0 != gb_save_prepare_key())
      return SAVE_STORE_ERR;

   r = save_store_write(s_save_key,
                        (uint8_t)romstore_current_system(),
                        romstore_current_size(),
                        s_priv->cart_ram,
                        s_priv->cart_ram_size);

   if (SAVE_STORE_OK == r)
   {
      s_cart_dirty = false;
      s_last_save_us = esp_timer_get_time();
      printf("[save] cart RAM gravada: %u bytes (%s, %s)\n",
             (unsigned)s_priv->cart_ram_size, s_save_key, motivo);
   }
   else
   {
      printf("[save] erro ao gravar cart RAM (%d, %s)\n", r, motivo);
   }

   return r;
}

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

   s_rom_base = (const uint8_t *)romstore_data();
   s_rom_size = romstore_current_size();
   s_gb_error = false;

   s_priv = gb_priv_alloc();
   if (NULL == s_priv)
   {
      printf("[gb] erro: sem RAM para struct gb_s (%u bytes necessarios)\n",
             (unsigned)sizeof(struct gb_s));
      return;
   }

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
         printf("[gb] aviso: sem RAM para cart RAM (%u bytes, heap livre %u) -- progresso nao salvo\n",
                (unsigned)cart_ram_size,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
         s_priv->cart_ram_size = 0;
         s_cart_ram_base       = NULL;
         s_cart_ram_size       = 0;
      }

      gb_save_load();
   }

   gb_init_lcd(s_priv->gb, gb_lcd_draw_line);
   s_priv->gb->direct.frame_skip = 0;

   gb_update_palette(s_priv);

   lcd_display_wait_idle();
   lcd_clear(LCD_COLOR_BLACK);

   printf("[gb] heap livre em jogo: %u bytes\n",
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
   printf("[gb] sizeof(gb_s)=%u  fb=%u cgb=%d\n",
          (unsigned)sizeof(struct gb_s), (unsigned)FB_PIXELS,
#if PEANUT_FULL_GBC_SUPPORT
          (int)s_priv->gb->cgb.cgbMode
#else
          0
#endif
          );
   printf("[gb] iniciado. L1+R1+Tri para sair.\n");

   uint32_t frame     = 0;
   int64_t  target_us = esp_timer_get_time();
   int64_t  fps_t     = target_us;
   int64_t  rtc_us    = target_us;
   uint32_t fps_f     = 0;

   for (;;)
   {
      target_us += (int64_t)GB_FRAME_US;

      uint16_t btn = gb_update_input(s_priv->gb);

      gb_run_frame(s_priv->gb);
      frame++;
      fps_f++;

      if (s_gb_error)
      {
         printf("[gb] parando: erro fatal do nucleo no frame %u\n", frame);
         break;
      }

      gb_update_palette(s_priv);

      lcd_push_gb_frame(s_priv->fb, GB_LCD_W, GB_LCD_H, s_priv->palette);

      {
         int64_t rtc_now = esp_timer_get_time();

         while (rtc_now - rtc_us >= 1000000)
         {
            gb_tick_rtc(s_priv->gb);
            rtc_us += 1000000;
         }
      }

      if (s_cart_dirty &&
          (esp_timer_get_time() - s_last_save_us) >= GB_AUTOSAVE_US)
      {
         gb_save_flush("auto");
      }

      if (fps_f >= 300)
      {
         int64_t now_us = esp_timer_get_time();
         double elapsed = (double)(now_us - fps_t) / 1e6;
         double fps     = (double)fps_f / elapsed;

         printf("[gb] frame=%u fps=%.1f heap=%u disp=%u\n",
                frame, fps,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                (unsigned)lcd_display_frames());

         fps_t = now_us;
         fps_f = 0;
      }

      if (gb_check_exit(btn))
      {
         printf("[gb] saindo por L1+R1+Tri\n");
         break;
      }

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

   gb_save_flush(s_gb_error ? "erro" : "saida");

   lcd_display_wait_idle();

   gb_priv_free(s_priv);
   s_priv = NULL;

   printf("[gb] recursos liberados. heap livre: %u bytes\n",
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}
