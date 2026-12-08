/*
** lcd.cpp -- display ST7789 240x240 sobre TFT_eSPI
**
** Paralelismo (maximo de concorrencia no barramento de video):
**
**   core 1 : thread do emulador (nofrendo) -> converte o quadro indexado
**            do NES (256x240, 1 byte/pixel) para RGB565 em blocos de
**            LCD_CHUNK_ROWS linhas e enfileira esses blocos.
**   core 0 : task de display -> tira os blocos da fila e envia pelo SPI.
**
** O envio de um quadro NES 240x240 a 40 MHz leva ~23 ms; o GB/GBC usa
** 160x144 nativo (1:1) e leva ~9 ms. A conversao de cada bloco acontece
** enquanto o bloco anterior e' enviado. A RAM usada e' pequena:
** LCD_SLOTS x LCD_CHUNK_ROWS x 240 px x 2 bytes = 3,84 kB para o NES e
** 2 x 4 x 160 x 2 = 2,56 kB para o GB (nao existe PSRAM neste ESP32, entao
** um quadro completo em RGB565, que custaria 115 kB, nao cabe).
** O emulador e o envio ainda se alternam por bloco: para sobrepor o quadro
** inteiro seria preciso um framebuffer RGB565 duplo, impossivel sem PSRAM.
*/

#include <Arduino.h>
#include <TFT_eSPI.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>

#include <stdlib.h>
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include "lcd.h"

static TFT_eSPI tft = TFT_eSPI();

static uint8_t s_rotation = 0;
static int     s_backlight = 1;

#ifndef LCD_CHUNK_ROWS
#define LCD_CHUNK_ROWS   2
#endif

#ifndef LCD_SLOTS
#define LCD_SLOTS        2
#endif

#define LCD_SLOT_BYTES   ((size_t)LCD_CHUNK_ROWS * LCD_WIDTH * sizeof(uint16_t))

#ifndef LCD_USE_DMA
#define LCD_USE_DMA       1
#endif

#ifndef LCD_QUEUE_TIMEOUT_MS
#define LCD_QUEUE_TIMEOUT_MS  250
#endif

#ifndef LCD_SHOW_HUD
#define LCD_SHOW_HUD      0
#endif

#ifndef LCD_DISPLAY_CORE
#define LCD_DISPLAY_CORE 0
#endif

#ifndef LCD_DISPLAY_PRIO
#define LCD_DISPLAY_PRIO 20
#endif

#ifndef LCD_DISPLAY_STACK
#define LCD_DISPLAY_STACK 4096
#endif

typedef struct
{
   uint8_t  slot;
   uint16_t y;
   uint8_t  rows;
   uint8_t  last;
   uint16_t x;
   uint16_t w;
} lcd_chunk_t;

static uint16_t       *s_slot_buf[LCD_SLOTS] = { NULL };

static int             s_slots = 0;
static int             s_slots_ready = 0;

static QueueHandle_t   s_q_ready = NULL;
static QueueHandle_t   s_q_free  = NULL;

static volatile int    s_pending = 0;
static volatile uint32_t s_frames_done = 0;
static portMUX_TYPE    s_pending_mux = portMUX_INITIALIZER_UNLOCKED;

static int             s_dma = 0;

#if LCD_SHOW_HUD
static char            s_hud[24] = "";
static portMUX_TYPE    s_hud_mux = portMUX_INITIALIZER_UNLOCKED;
#endif

static TaskHandle_t    s_task = NULL;

static void pending_add(int delta)
{
   portENTER_CRITICAL(&s_pending_mux);
   s_pending += delta;
   portEXIT_CRITICAL(&s_pending_mux);
}

static void display_task(void *arg)
{
   lcd_chunk_t chunk;

   (void)arg;

   for (;;)
   {
      uint8_t slot;

      if (pdTRUE != xQueueReceive(s_q_ready, &chunk, portMAX_DELAY))
         continue;

      if (s_dma)
      {

         tft.pushImageDMA(chunk.x, chunk.y, chunk.w, chunk.rows,
                          s_slot_buf[chunk.slot]);
         tft.dmaWait();
      }
      else
      {
         tft.pushImage(chunk.x, chunk.y, chunk.w, chunk.rows, s_slot_buf[chunk.slot]);
      }

#if LCD_SHOW_HUD

      if (chunk.last)
      {
         char txt[24];

         portENTER_CRITICAL(&s_hud_mux);
         strncpy(txt, s_hud, sizeof(txt) - 1);
         portEXIT_CRITICAL(&s_hud_mux);
         txt[sizeof(txt) - 1] = '\0';

         if (txt[0] != '\0')
         {
            tft.setTextFont(1);
            tft.setTextColor(LCD_COLOR_WHITE, LCD_COLOR_BLACK);
            tft.fillRect(0, 0, tft.textWidth(txt) + 4, 10, LCD_COLOR_BLACK);
            tft.setCursor(2, 1);
            tft.print(txt);
         }
      }
#else
      (void)chunk.last;
#endif

      pending_add(-1);

      if (chunk.last)
         s_frames_done++;

      slot = chunk.slot;
      xQueueSend(s_q_free, &slot, portMAX_DELAY);
   }
}

void lcd_display_start(void)
{
   if (NULL != s_task)
      return;

   s_q_ready = xQueueCreate(LCD_SLOTS, sizeof(lcd_chunk_t));
   s_q_free  = xQueueCreate(LCD_SLOTS, sizeof(uint8_t));

   if (NULL == s_q_ready || NULL == s_q_free)
   {
      printf("lcd: falha ao criar as filas do display\n");
      if (NULL != s_q_ready)
      {
         vQueueDelete(s_q_ready);
         s_q_ready = NULL;
      }
      if (NULL != s_q_free)
      {
         vQueueDelete(s_q_free);
         s_q_free = NULL;
      }
      return;
   }

   s_slots = 0;
   s_slots_ready = 0;
   s_pending = 0;
   s_frames_done = 0;

   if (pdPASS != xTaskCreatePinnedToCore(&display_task, "disp", LCD_DISPLAY_STACK, NULL,
                                        LCD_DISPLAY_PRIO, &s_task,
                                        LCD_DISPLAY_CORE))
   {
      printf("lcd: falha ao criar a task de display\n");
      s_task = NULL;
      vQueueDelete(s_q_ready);
      vQueueDelete(s_q_free);
      s_q_ready = NULL;
      s_q_free = NULL;
   }
}

void lcd_display_stop(void)
{
   int i;

   lcd_display_wait_idle();

   if (NULL != s_task)
   {
      vTaskDelete(s_task);
      s_task = NULL;
   }

   if (NULL != s_q_ready)
   {
      vQueueDelete(s_q_ready);
      s_q_ready = NULL;
   }
   if (NULL != s_q_free)
   {
      vQueueDelete(s_q_free);
      s_q_free = NULL;
   }

   for (i = 0; i < LCD_SLOTS; i++)
   {
      if (NULL != s_slot_buf[i])
      {
         free(s_slot_buf[i]);
         s_slot_buf[i] = NULL;
      }
   }

   s_slots = 0;
   s_slots_ready = 0;
   s_pending = 0;
   s_frames_done = 0;
}

void lcd_display_wait_idle(void)
{
   int guard = 0;
   int pending;

   do
   {
      portENTER_CRITICAL(&s_pending_mux);
      pending = s_pending;
      portEXIT_CRITICAL(&s_pending_mux);

      if (pending <= 0)
         break;

      delay(1);
      guard++;
   } while (guard < 2000);
}

int lcd_display_pending(void)
{
   int pending;

   portENTER_CRITICAL(&s_pending_mux);
   pending = s_pending;
   portEXIT_CRITICAL(&s_pending_mux);

   return pending;
}

uint32_t lcd_display_frames(void)
{
   return s_frames_done;
}

int lcd_display_slots(void)
{
   return s_slots;
}

int lcd_display_dma(void)
{
   return s_dma;
}

uint32_t lcd_display_stack_free(void)
{
   if (NULL == s_task)
      return 0;

   return (uint32_t)uxTaskGetStackHighWaterMark(s_task);
}

void lcd_set_rotation(uint8_t rotation)
{
   s_rotation = (uint8_t)(rotation & 0x03);
   tft.setRotation(s_rotation);
}

uint8_t lcd_get_rotation(void)
{
   return s_rotation;
}

void lcd_set_backlight(int on)
{
#if defined (TFT_BL) && defined (TFT_BACKLIGHT_ON)
   s_backlight = on ? 1 : 0;
   pinMode(TFT_BL, OUTPUT);
   digitalWrite(TFT_BL, on ? TFT_BACKLIGHT_ON : (TFT_BACKLIGHT_ON == HIGH ? LOW : HIGH));
#else
   (void)on;
#endif
}

int lcd_get_backlight(void)
{
   return s_backlight;
}

void lcd_init(void)
{

   lcd_set_backlight(1);

   tft.init();
   lcd_set_rotation(0);
   lcd_set_backlight(1);

#if LCD_USE_DMA

   s_dma = (tft.initDMA(false) || tft.DMA_Enabled) ? 1 : 0;
#else
   s_dma = 0;
#endif

   tft.fillScreen(TFT_BLACK);
   tft.setTextWrap(false);

   printf("lcd: init ok, rotacao %u, backlight %s, DMA %s\n",
          (unsigned)lcd_get_rotation(), lcd_get_backlight() ? "ligado" : "desligado",
          s_dma ? "ligado" : "desligado");
}

void lcd_test_pattern(void)
{
   static const uint16_t bars[8] =
   {
      LCD_COLOR_RED, LCD_COLOR_GREEN, LCD_COLOR_BLUE, LCD_COLOR_YELLOW,
      LCD_COLOR_CYAN, LCD_COLOR_MAGENTA, LCD_COLOR_WHITE, LCD_COLOR_BLACK
   };
   int i;

   for (i = 0; i < 8; i++)
      tft.fillRect(i * (LCD_WIDTH / 8), 0, LCD_WIDTH / 8 + 1, LCD_HEIGHT,
                   bars[i]);

   tft.drawRect(0, 0, LCD_WIDTH, LCD_HEIGHT, LCD_COLOR_WHITE);
   tft.setTextFont(2);
   tft.setTextColor(LCD_COLOR_WHITE, LCD_COLOR_BLACK);
   tft.setCursor(76, 108);
   tft.print("LCD OK");
}

void lcd_clear(uint16_t color)
{
   tft.fillScreen(color);
}

void lcd_fill_rect(int x, int y, int w, int h, uint16_t color)
{
   tft.fillRect(x, y, w, h, color);
}

void lcd_draw_rect(int x, int y, int w, int h, uint16_t color)
{
   tft.drawRect(x, y, w, h, color);
}

void lcd_set_font(uint8_t font)
{

   tft.setTextFont(font);
}

void lcd_text(int x, int y, const char *s, uint16_t fg, uint16_t bg)
{
   tft.setTextColor(fg, bg);
   tft.setCursor(x, y);
   tft.print(s);
}

void lcd_text_center(int y, const char *s, uint16_t fg, uint16_t bg)
{
   int w = lcd_text_width(s);
   int x = (LCD_WIDTH - w) / 2;
   if (x < 0)
      x = 0;
   lcd_text(x, y, s, fg, bg);
}

int lcd_text_width(const char *s)
{
   return tft.textWidth(s);
}

uint16_t lcd_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
   return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

void lcd_set_hud(const char *text)
{
#if LCD_SHOW_HUD
   portENTER_CRITICAL(&s_hud_mux);

   if (NULL == text)
   {
      s_hud[0] = '\0';
   }
   else
   {
      strncpy(s_hud, text, sizeof(s_hud) - 1);
      s_hud[sizeof(s_hud) - 1] = '\0';
   }

   portEXIT_CRITICAL(&s_hud_mux);
#else
   (void)text;
#endif
}

void lcd_push_nes_frame(const uint8_t *pixels, int width, int pitch, int height,
                        const uint16_t *palette)
{
   int dst_w = LCD_WIDTH;
   int src_x;
   int y;

   if (NULL == pixels || NULL == palette)
      return;

   if (width < 1 || pitch < 1 || height < 1)
      return;

   if (pitch < width)
      width = pitch;
   if (width < dst_w)
      dst_w = width;

   src_x = (width - dst_w) / 2;
   if (src_x < 0)
      src_x = 0;

   if (NULL == s_task || NULL == s_q_ready)
   {
      static uint16_t *tmp = NULL;

      if (NULL == tmp)
         tmp = (uint16_t *)heap_caps_malloc((size_t)LCD_CHUNK_ROWS * LCD_WIDTH * sizeof(uint16_t), MALLOC_CAP_8BIT);

      if (NULL == tmp)
         return;

      for (y = 0; y < height; )
      {
         int rows = height - y;
         int r, x;

         if (rows > LCD_CHUNK_ROWS)
            rows = LCD_CHUNK_ROWS;

         for (r = 0; r < rows; r++)
         {
            const uint8_t *src = pixels + (size_t)(y + r) * pitch + src_x;
            uint16_t *dst = tmp + (size_t)r * dst_w;

            for (x = 0; x < dst_w; x++)
               dst[x] = palette[src[x]];
         }

         tft.pushImage(0, y, dst_w, rows, tmp);
         y += rows;
      }
      return;
   }

   if (!s_slots_ready)
   {
      size_t avail = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
      size_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT | MALLOC_CAP_DMA;
      int n = (int)(avail / LCD_SLOT_BYTES);
      int i;

      if (n > LCD_SLOTS)
         n = LCD_SLOTS;

      while (n > 0)
      {
         int ok = 1;

         for (i = 0; i < n; i++)
         {
            s_slot_buf[i] = (uint16_t *)heap_caps_malloc(LCD_SLOT_BYTES, caps);
            if (NULL == s_slot_buf[i])
            {
               ok = 0;
               break;
            }
         }

         if (ok)
            break;

         for (i = 0; i < LCD_SLOTS; i++)
         {
            if (NULL != s_slot_buf[i])
            {
               free(s_slot_buf[i]);
               s_slot_buf[i] = NULL;
            }
         }
         n--;
      }

      s_slots = n;
      s_slots_ready = 1;

      if (n < 1)
      {
         printf("lcd: sem RAM para o anel de video (livre %u bytes)\n",
                (unsigned)avail);
         return;
      }

      for (i = 0; i < n; i++)
      {
         uint8_t slot = (uint8_t)i;
         xQueueSend(s_q_free, &slot, 0);
      }

      printf("lcd: anel de %d slot(s) x %d linhas (%u bytes), RAM livre %u, DMA %s\n",
             n, LCD_CHUNK_ROWS, (unsigned)(n * LCD_SLOT_BYTES),
             (unsigned)avail, s_dma ? "ligado" : "desligado");
   }

   if (s_slots < 1)
      return;

   for (y = 0; y < height; )
   {
      lcd_chunk_t chunk;
      uint8_t slot;
      TickType_t timeout = pdMS_TO_TICKS(LCD_QUEUE_TIMEOUT_MS);
      int rows = height - y;
      int r, x;

      if (timeout < 1)
         timeout = 1;

      if (rows > LCD_CHUNK_ROWS)
         rows = LCD_CHUNK_ROWS;

      if (pdTRUE != xQueueReceive(s_q_free, &slot, timeout))
      {
         static uint32_t last_warn = 0;
         uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);

         if (now - last_warn >= 5000)
         {
            last_warn = now;
            printf("lcd: display nao devolveu slot em %d ms; quadro descartado\n",
                   LCD_QUEUE_TIMEOUT_MS);
         }
         return;
      }

      if (NULL == s_slot_buf[slot])
      {
         xQueueSend(s_q_free, &slot, 0);
         return;
      }

      for (r = 0; r < rows; r++)
      {
         const uint8_t *src = pixels + (size_t)(y + r) * pitch + src_x;
         uint16_t *dst = s_slot_buf[slot] + (size_t)r * dst_w;

         for (x = 0; x < dst_w; x++)
            dst[x] = palette[src[x]];
      }

      chunk.slot = slot;
      chunk.y    = (uint16_t)y;
      chunk.rows = (uint8_t)rows;
      chunk.last = (uint8_t)((y + rows >= height) ? 1 : 0);
      chunk.x    = 0;
      chunk.w    = (uint16_t)dst_w;

      pending_add(1);

      if (pdTRUE != xQueueSend(s_q_ready, &chunk, timeout))
      {
         pending_add(-1);
         xQueueSend(s_q_free, &slot, 0);
         return;
      }

      y += rows;
   }
}

void lcd_benchmark(void)
{
   uint32_t t0, t1;
   int i;
   const int frames = 10;

   t0 = esp_timer_get_time();
   for (i = 0; i < frames; i++)
      tft.fillScreen(LCD_COLOR_RED);
   t1 = esp_timer_get_time();

   double ms = (double)(t1 - t0) / 1000.0 / frames;
   double mhz = (115200.0 * 8.0) / (ms * 1000.0);

   printf("lcd: %.2f ms/quadro -> %.1f MHz efetivos no SPI\n", ms, mhz);
}

#define GB_FRAME_W   160
#define GB_FRAME_H   144
#define GB_FRAME_X   ((LCD_WIDTH  - GB_FRAME_W) / 2)
#define GB_FRAME_Y   ((LCD_HEIGHT - GB_FRAME_H) / 2)

#ifndef GB_CHUNK_ROWS
#define GB_CHUNK_ROWS  LCD_CHUNK_ROWS
#endif

#define GB_SLOT_BYTES ((size_t)GB_CHUNK_ROWS * GB_FRAME_W * sizeof(uint16_t))

void lcd_clear_gb_borders(void)
{

   lcd_display_wait_idle();

   tft.fillRect(0, 0, LCD_WIDTH, GB_FRAME_Y, LCD_COLOR_BLACK);
   tft.fillRect(0, GB_FRAME_Y + GB_FRAME_H, LCD_WIDTH,
                LCD_HEIGHT - (GB_FRAME_Y + GB_FRAME_H), LCD_COLOR_BLACK);
   tft.fillRect(0, GB_FRAME_Y, GB_FRAME_X, GB_FRAME_H, LCD_COLOR_BLACK);
   tft.fillRect(GB_FRAME_X + GB_FRAME_W, GB_FRAME_Y,
                LCD_WIDTH - (GB_FRAME_X + GB_FRAME_W), GB_FRAME_H,
                LCD_COLOR_BLACK);
}

void lcd_push_gb_frame(const uint8_t *pixels, int width, int height,
                       const uint16_t *palette)
{
   int y;

   if (NULL == pixels || NULL == palette)
      return;

   if (width < 1 || height < 1)
      return;

   if (width > GB_FRAME_W)
      width = GB_FRAME_W;
   if (height > GB_FRAME_H)
      height = GB_FRAME_H;

   if (NULL == s_task || NULL == s_q_ready)
   {
      static uint16_t *tmp = NULL;

      if (NULL == tmp)
         tmp = (uint16_t *)heap_caps_malloc(GB_SLOT_BYTES, MALLOC_CAP_8BIT);

      if (NULL == tmp)
         return;

      for (y = 0; y < height; )
      {
         int rows = height - y;
         int r, x;

         if (rows > GB_CHUNK_ROWS)
            rows = GB_CHUNK_ROWS;

         for (r = 0; r < rows; r++)
         {
            const uint8_t *src = pixels + (size_t)(y + r) * width;
            uint16_t      *dst = tmp + (size_t)r * width;

            for (x = 0; x < width; x++)
               dst[x] = palette[src[x]];
         }

         tft.pushImage(GB_FRAME_X, GB_FRAME_Y + y, width, rows, tmp);
         y += rows;
      }
      return;
   }

   if (!s_slots_ready)
   {
      size_t avail = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
      size_t caps  = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT | MALLOC_CAP_DMA;
      int n = (int)(avail / GB_SLOT_BYTES);
      int i;

      if (n > LCD_SLOTS)
         n = LCD_SLOTS;

      while (n > 0)
      {
         int ok = 1;

         for (i = 0; i < n; i++)
         {
            s_slot_buf[i] = (uint16_t *)heap_caps_malloc(GB_SLOT_BYTES, caps);
            if (NULL == s_slot_buf[i])
            {
               ok = 0;
               break;
            }
         }

         if (ok)
            break;

         for (i = 0; i < LCD_SLOTS; i++)
         {
            if (NULL != s_slot_buf[i])
            {
               free(s_slot_buf[i]);
               s_slot_buf[i] = NULL;
            }
         }
         n--;
      }

      s_slots = n;
      s_slots_ready = 1;

      if (n < 1)
      {
         printf("lcd: sem RAM para o anel GB (livre %u bytes)\n",
                (unsigned)avail);
         return;
      }

      for (i = 0; i < n; i++)
      {
         uint8_t slot = (uint8_t)i;
         xQueueSend(s_q_free, &slot, 0);
      }

      printf("lcd: anel GB %d slot(s) x %d linhas (%u bytes), RAM livre %u\n",
             n, GB_CHUNK_ROWS, (unsigned)(n * GB_SLOT_BYTES), (unsigned)avail);
   }

   if (s_slots < 1)
      return;

   for (y = 0; y < height; )
   {
      lcd_chunk_t chunk;
      uint8_t slot;
      TickType_t timeout = pdMS_TO_TICKS(LCD_QUEUE_TIMEOUT_MS);
      int rows = height - y;
      int r, x;

      if (timeout < 1)
         timeout = 1;

      if (rows > GB_CHUNK_ROWS)
         rows = GB_CHUNK_ROWS;

      if (pdTRUE != xQueueReceive(s_q_free, &slot, timeout))
      {
         static uint32_t last_warn = 0;
         uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);

         if (now - last_warn >= 5000)
         {
            last_warn = now;
            printf("lcd: display GB nao devolveu slot em %d ms\n",
                   LCD_QUEUE_TIMEOUT_MS);
         }
         return;
      }

      if (NULL == s_slot_buf[slot])
      {
         xQueueSend(s_q_free, &slot, 0);
         return;
      }

      for (r = 0; r < rows; r++)
      {
         const uint8_t *src = pixels + (size_t)(y + r) * width;
         uint16_t      *dst = s_slot_buf[slot] + (size_t)r * width;

         for (x = 0; x < width; x++)
            dst[x] = palette[src[x]];
      }

      chunk.slot = slot;
      chunk.y    = (uint16_t)(GB_FRAME_Y + y);
      chunk.rows = (uint8_t)rows;
      chunk.last = (uint8_t)((y + rows >= height) ? 1 : 0);
      chunk.x    = GB_FRAME_X;
      chunk.w    = (uint16_t)width;

      pending_add(1);

      if (pdTRUE != xQueueSend(s_q_ready, &chunk, timeout))
      {
         pending_add(-1);
         xQueueSend(s_q_free, &slot, 0);
         return;
      }

      y += rows;
   }
}
