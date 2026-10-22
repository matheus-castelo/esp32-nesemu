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
** O envio de um quadro a 40 MHz leva ~23 ms; a conversao de cada bloco
** acontece enquanto o bloco anterior e' enviado. A RAM usada e' pequena:
** LCD_SLOTS x LCD_CHUNK_ROWS x 240 px x 2 bytes = 7,68 kB na plataforma
** (8 linhas x 2 slots; nao existe PSRAM neste ESP32, entao um quadro
** completo em RGB565, que custaria 115 kB, nao cabe).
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

/* Rotacao efetiva e estado do backlight (usados pelos diagnosticos seriais) */
static uint8_t s_rotation = 0;
static int     s_backlight = 1;

/* ------------------------------------------------------------------ */
/* Parametros do paralelismo                                           */
/* ------------------------------------------------------------------ */

/* Linhas por bloco enviado ao display (240 x 4 x 2 = 1,92 kB por bloco) */
#ifndef LCD_CHUNK_ROWS
#define LCD_CHUNK_ROWS   8
#endif

/* Numero maximo de blocos em circulo (conversao + envio em paralelo).
** O numero real de slots e calculado em tempo de execucao, conforme a
** RAM livre depois que o emulador alocou o framebuffer (63 kB!). */
#ifndef LCD_SLOTS
#define LCD_SLOTS        2
#endif

/* Bytes de RAM de cada slot do anel */
#define LCD_SLOT_BYTES   ((size_t)LCD_CHUNK_ROWS * LCD_WIDTH * sizeof(uint16_t))

/* DMA no SPI: libera a CPU do core 0 durante os ~23 ms de cada quadro.
** Sem isto, a pilha Bluetooth (prioridade maior) precisa interromper a task
** de display no meio da transferencia, o que produz variacao no frame time.
** Se o modulo ST7789 nao aceitar o modo, compile com LCD_USE_DMA=0. */
#ifndef LCD_USE_DMA
#define LCD_USE_DMA       0
#endif

/* Tempo maximo esperando o display consumir um slot. Antes era
** portMAX_DELAY: se a task de display travasse, o emulador ficava travado
** junto. Com timeout o quadro e' descartado e o jogo continua. */
#ifndef LCD_QUEUE_TIMEOUT_MS
#define LCD_QUEUE_TIMEOUT_MS  250
#endif

/* HUD por cima do quadro. Desligado por padrao: o desenho de texto no fim
** de cada frame usa o mesmo SPI do video e causa engasgos periodicos. */
#ifndef LCD_SHOW_HUD
#define LCD_SHOW_HUD      0
#endif

/* Core da task de display: 0 = deixa o core 1 livre para o emulador */
#ifndef LCD_DISPLAY_CORE
#define LCD_DISPLAY_CORE 0
#endif

/* Prioridade da task de display (maior = menos chance de ser preemptada
** no meio de uma transferencia SPI) */
#ifndef LCD_DISPLAY_PRIO
#define LCD_DISPLAY_PRIO 20
#endif

/* Stack da task de display. O high-water mark medido com 4096 era de
** ~3,3 kB livres; 3072 libera 1 kB de heap e mantem folga. */
#ifndef LCD_DISPLAY_STACK
#define LCD_DISPLAY_STACK 3072
#endif

typedef struct
{
   uint8_t  slot;    /* indice do buffer usado */
   uint16_t y;       /* primeira linha no display */
   uint8_t  rows;    /* numero de linhas */
   uint8_t  last;    /* 1 = ultimo bloco do quadro */
   uint16_t x;       /* coluna inicial no display (0 para NES, 40 para GB) */
   uint16_t w;       /* largura da imagem (LCD_WIDTH para NES, 160 para GB) */
} lcd_chunk_t;

/* Buffers de staging (um por slot do anel) */
static uint16_t       *s_slot_buf[LCD_SLOTS] = { NULL };

/* Quantos slots do anel estao em uso (definido na 1a imagem, conforme a
** RAM livre depois das alocacoes do emulador) */
static int             s_slots = 0;
static int             s_slots_ready = 0;

/* Fila de blocos prontos para envio / fila de buffers livres */
static QueueHandle_t   s_q_ready = NULL;
static QueueHandle_t   s_q_free  = NULL;

/* Quantidade de blocos enviados mas ainda em transito (para wait_idle) */
static volatile int    s_pending = 0;
static portMUX_TYPE    s_pending_mux = portMUX_INITIALIZER_UNLOCKED;

/* Estado do DMA (inicializado depois do tft.init()) */
static int             s_dma = 0;

/* HUD desenhado por cima do quadro (protegido por spinlock: e' escrito
** pela thread do emulador e lido pela task de display) */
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

/* ------------------------------------------------------------------ */
/* Task de display                                                     */
/* ------------------------------------------------------------------ */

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
         /* pushImageDMA apenas enfileira a transferencia; dmaWait bloqueia a
         ** task (liberando a CPU) ate o DMA terminar. Assim a pilha Bluetooth
         ** continua rodando e o buffer pode ser reutilizado com seguranca. */
         tft.pushImageDMA(chunk.x, chunk.y, chunk.w, chunk.rows,
                          s_slot_buf[chunk.slot]);
         tft.dmaWait();
      }
      else
      {
         tft.pushImage(chunk.x, chunk.y, chunk.w, chunk.rows, s_slot_buf[chunk.slot]);
      }

#if LCD_SHOW_HUD
      /* HUD por cima do quadro (so depois que o quadro inteiro foi enviado) */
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

      /* devolve o buffer para o anel */
      slot = chunk.slot;
      xQueueSend(s_q_free, &slot, portMAX_DELAY);
   }
}

void lcd_display_start(void)
{
   if (NULL != s_task)
      return;

   /* Os buffers do anel NAO sao alocados aqui: o emulador precisa de
   ** ~82 kB (framebuffer de 63 kB + PPU + CPU), e o ESP32 nao tem PSRAM.
   ** Eles sao alocados na primeira imagem, com o que sobrar da heap. */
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

   /* Primeiro espera os blocos em transito; se a task estiver travada, o
   ** timeout evita um deadlock aqui. */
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

   /* Libera explicitamente os buffers de staging. Sem isto cada partida
   ** deixava ~7,7 kB presos e o heap caia a cada entrada/saida do jogo. */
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

/* ------------------------------------------------------------------ */
/* API basica                                                          */
/* ------------------------------------------------------------------ */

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
   /* O projeto funcional do mesmo hardware liga o BL antes do init e usa
   ** rotacao 0. Os modulos ST7789 240x240 desse lote nao usam o offset de
   ** 80 linhas/colunas que o TFT_eSPI aplica nas rotacoes 2/3. */
   lcd_set_backlight(1);

   tft.init();
   lcd_set_rotation(0);
   lcd_set_backlight(1);

#if LCD_USE_DMA
   /* ctrl_cs=false: o CS do painel esta fixo em GND (TFT_CS=-1). O DMA
   ** controla apenas MOSI/SCLK; o DC e' mantido em nivel de dados pelo
   ** setAddrWindow antes de cada transferencia. */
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
   /* 1 = GLCD 6x8 (rapido), 2 = 8x16 (menu) */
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

/* ------------------------------------------------------------------ */
/* Envio do quadro do NES                                              */
/* ------------------------------------------------------------------ */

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

   /* Usa a largura visivel, nao o pitch: o framebuffer pode ter overdraw. */
   if (pitch < width)
      width = pitch;
   if (width < dst_w)
      dst_w = width;

   /* corta o excesso lateral mantendo o centro da imagem */
   src_x = (width - dst_w) / 2;
   if (src_x < 0)
      src_x = 0;

   /* Sem task de display (ou sem buffers): envia direto, bloqueando. */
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

   /* Caminho paralelo: converte e enfileira, a task de display envia. */

   /* Na primeira imagem decide quantos slots do anel cabem na RAM livre
   ** (o emulador ja alocou o framebuffer de 61 kB antes disso). */
   if (!s_slots_ready)
   {
      size_t avail = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
      size_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT | MALLOC_CAP_DMA;
      int n = (int)(avail / LCD_SLOT_BYTES);
      int i;

      if (n > LCD_SLOTS)
         n = LCD_SLOTS;

      /* Aloca todos os slots de uma vez, antes de comecar a enfileirar.
      ** Assim a heap nao e' mexida no meio do quadro e os buffers ficam
      ** prontos para o DMA (MALLOC_CAP_DMA). Se faltar RAM para n slots,
      ** tenta n-1 em vez de falhar o quadro inteiro. */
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

      /* espera um buffer livre (throttle: se o display for mais lento que a
      ** emulacao, o emulador espera aqui; com timeout ele nao trava) */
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

/* ------------------------------------------------------------------ */
/* Benchmark do barramento de video                                    */
/* ------------------------------------------------------------------ */

void lcd_benchmark(void)
{
   uint32_t t0, t1;
   int i;
   const int frames = 10;

   /* 240x240x2 bytes = 115200 bytes por quadro */
   t0 = esp_timer_get_time();
   for (i = 0; i < frames; i++)
      tft.fillScreen(LCD_COLOR_RED);
   t1 = esp_timer_get_time();

   double ms = (double)(t1 - t0) / 1000.0 / frames;
   double mhz = (115200.0 * 8.0) / (ms * 1000.0);

   printf("lcd: %.2f ms/quadro -> %.1f MHz efetivos no SPI\n", ms, mhz);
}

/* ------------------------------------------------------------------ */
/* Game Boy frame (160x144, centralizado em x=40, y=48)               */
/* ------------------------------------------------------------------ */

#define GB_FRAME_W   160
#define GB_FRAME_H   144
/* ------------------------------------------------------------------ */
/* Game Boy frame (escalado para 240x240 em tela cheia)               */
/* ------------------------------------------------------------------ */

#define GB_SRC_W     160
#define GB_SRC_H     144
#define GB_CHUNK_ROWS 8

/* Tabelas de lookup pré-calculadas: mapeiam 240 pixels para 160x144
** Elimina qualquer divisão ou multiplicação no loop de desenho! */
static const uint8_t s_gb_scale_x[240] = {
     0,   0,   1,   2,   2,   3,   4,   4,   5,   6,   6,   7,   8,   8,   9,  10,
    10,  11,  12,  12,  13,  14,  14,  15,  16,  16,  17,  18,  18,  19,  20,  20,
    21,  22,  22,  23,  24,  24,  25,  26,  26,  27,  28,  28,  29,  30,  30,  31,
    32,  32,  33,  34,  34,  35,  36,  36,  37,  38,  38,  39,  40,  40,  41,  42,
    42,  43,  44,  44,  45,  46,  46,  47,  48,  48,  49,  50,  50,  51,  52,  52,
    53,  54,  54,  55,  56,  56,  57,  58,  58,  59,  60,  60,  61,  62,  62,  63,
    64,  64,  65,  66,  66,  67,  68,  68,  69,  70,  70,  71,  72,  72,  73,  74,
    74,  75,  76,  76,  77,  78,  78,  79,  80,  80,  81,  82,  82,  83,  84,  84,
    85,  86,  86,  87,  88,  88,  89,  90,  90,  91,  92,  92,  93,  94,  94,  95,
    96,  96,  97,  98,  98,  99, 100, 100, 101, 102, 102, 103, 104, 104, 105, 106,
   106, 107, 108, 108, 109, 110, 110, 111, 112, 112, 113, 114, 114, 115, 116, 116,
   117, 118, 118, 119, 120, 120, 121, 122, 122, 123, 124, 124, 125, 126, 126, 127,
   128, 128, 129, 130, 130, 131, 132, 132, 133, 134, 134, 135, 136, 136, 137, 138,
   138, 139, 140, 140, 141, 142, 142, 143, 144, 144, 145, 146, 146, 147, 148, 148,
   149, 150, 150, 151, 152, 152, 153, 154, 154, 155, 156, 156, 157, 158, 158, 159,
};

static const uint8_t s_gb_scale_y[240] = {
     0,   0,   1,   1,   2,   3,   3,   4,   4,   5,   6,   6,   7,   7,   8,   9,
     9,  10,  10,  11,  12,  12,  13,  13,  14,  15,  15,  16,  16,  17,  18,  18,
    19,  19,  20,  21,  21,  22,  22,  23,  24,  24,  25,  25,  26,  27,  27,  28,
    28,  29,  30,  30,  31,  31,  32,  33,  33,  34,  34,  35,  36,  36,  37,  37,
    38,  39,  39,  40,  40,  41,  42,  42,  43,  43,  44,  45,  45,  46,  46,  47,
    48,  48,  49,  49,  50,  51,  51,  52,  52,  53,  54,  54,  55,  55,  56,  57,
    57,  58,  58,  59,  60,  60,  61,  61,  62,  63,  63,  64,  64,  65,  66,  66,
    67,  67,  68,  69,  69,  70,  70,  71,  72,  72,  73,  73,  74,  75,  75,  76,
    76,  77,  78,  78,  79,  79,  80,  81,  81,  82,  82,  83,  84,  84,  85,  85,
    86,  87,  87,  88,  88,  89,  90,  90,  91,  91,  92,  93,  93,  94,  94,  95,
    96,  96,  97,  97,  98,  99,  99, 100, 100, 101, 102, 102, 103, 103, 104, 105,
   105, 106, 106, 107, 108, 108, 109, 109, 110, 111, 111, 112, 112, 113, 114, 114,
   115, 115, 116, 117, 117, 118, 118, 119, 120, 120, 121, 121, 122, 123, 123, 124,
   124, 125, 126, 126, 127, 127, 128, 129, 129, 130, 130, 131, 132, 132, 133, 133,
   134, 135, 135, 136, 136, 137, 138, 138, 139, 139, 140, 141, 141, 142, 142, 143,
};

void lcd_clear_gb_borders(void)
{
   /* Em tela cheia 240x240, toda a tela é preenchida pelo jogo */
}

void lcd_push_gb_frame(const uint8_t *pixels, int width, int height,
                       const uint16_t *palette)
{
   int y;

   if (NULL == pixels || NULL == palette)
      return;

   if (width < 1 || height < 1)
      return;

   /* Sem task de display: envia direto bloqueando */
   if (NULL == s_task || NULL == s_q_ready)
   {
      static uint16_t *tmp = NULL;

      if (NULL == tmp)
         tmp = (uint16_t *)heap_caps_malloc(
            (size_t)GB_CHUNK_ROWS * LCD_WIDTH * sizeof(uint16_t),
            MALLOC_CAP_8BIT);

      if (NULL == tmp)
         return;

      for (y = 0; y < LCD_HEIGHT; )
      {
         int rows = LCD_HEIGHT - y;
         int r, x;

         if (rows > GB_CHUNK_ROWS)
            rows = GB_CHUNK_ROWS;

         for (r = 0; r < rows; r++)
         {
            const uint8_t src_y    = s_gb_scale_y[y + r];
            const uint8_t *src_row = pixels + (size_t)src_y * width;
            uint16_t      *dst     = tmp + (size_t)r * LCD_WIDTH;

            for (x = 0; x < LCD_WIDTH; x++)
               dst[x] = palette[src_row[s_gb_scale_x[x]] & 0x03];
         }

         tft.pushImage(0, y, LCD_WIDTH, rows, tmp);
         y += rows;
      }
      return;
   }

   /* Caminho paralelo: converte para 240x240 e enfileira para a task DMA */
   if (!s_slots_ready)
   {
      size_t avail = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
      size_t caps  = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT | MALLOC_CAP_DMA;
      size_t gb_slot = (size_t)GB_CHUNK_ROWS * LCD_WIDTH * sizeof(uint16_t);
      int n = (int)(avail / gb_slot);
      int i;

      if (n > LCD_SLOTS)
         n = LCD_SLOTS;

      while (n > 0)
      {
         int ok = 1;

         for (i = 0; i < n; i++)
         {
            s_slot_buf[i] = (uint16_t *)heap_caps_malloc(gb_slot, caps);
            if (NULL == s_slot_buf[i])
            {
               ok = 0;
               break;
            }
         }

         if (ok) break;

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
         printf("lcd: sem RAM para anel GB 240x240 (livre %u bytes)\n",
                (unsigned)avail);
         return;
      }

      for (i = 0; i < n; i++)
      {
         uint8_t slot = (uint8_t)i;
         xQueueSend(s_q_free, &slot, 0);
      }

      printf("lcd: anel GB 240x240 %d slot(s) x %d linhas (%u bytes), RAM livre %u\n",
             n, GB_CHUNK_ROWS, (unsigned)(n * gb_slot), (unsigned)avail);
   }

   if (s_slots < 1)
      return;

   for (y = 0; y < LCD_HEIGHT; )
   {
      lcd_chunk_t chunk;
      uint8_t slot;
      TickType_t timeout = pdMS_TO_TICKS(LCD_QUEUE_TIMEOUT_MS);
      int rows = LCD_HEIGHT - y;
      int r, x;

      if (timeout < 1) timeout = 1;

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

      /* Escala e converte as linhas do bloco para 240 pixels de largura */
      for (r = 0; r < rows; r++)
      {
         const uint8_t src_y    = s_gb_scale_y[y + r];
         const uint8_t *src_row = pixels + (size_t)src_y * width;
         uint16_t      *dst     = s_slot_buf[slot] + (size_t)r * LCD_WIDTH;

         for (x = 0; x < LCD_WIDTH; x++)
            dst[x] = palette[src_row[s_gb_scale_x[x]] & 0x03];
      }

      chunk.slot = slot;
      chunk.y    = (uint16_t)y;
      chunk.rows = (uint8_t)rows;
      chunk.last = (uint8_t)((y + rows >= LCD_HEIGHT) ? 1 : 0);
      chunk.x    = 0;
      chunk.w    = (uint16_t)LCD_WIDTH;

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
