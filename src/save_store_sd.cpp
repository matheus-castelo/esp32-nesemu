/*
** save_store_sd.cpp -- backend de saves no cartao MicroSD
**
** O display usa o barramento VSPI (SPI global do Arduino) com CS fixo em GND.
** Para nao disputar esse barramento, o cartao SD usa o HSPI com pinos proprios:
**
**   SCLK = 21   MOSI = 22   MISO = 19   CS = 17
**
** Esses pinos podem ser trocados pelas flags SD_SCLK, SD_MOSI, SD_MISO e
** SD_CS no platformio.ini. A frequencia padrao e' 20 MHz (SD_FREQ), valor
** seguro para modulos com fios Dupont e conversor de nivel.
**
** Os arquivos ficam em /saves no cartao, com o mesmo nome e o mesmo formato
** do backend LittleFS. A pasta e' criada automaticamente no primeiro uso.
*/

#include <Arduino.h>
#include <SD.h>
#include <SPI.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "save_store.h"

#ifndef SD_SCLK
#define SD_SCLK 21
#endif
#ifndef SD_MOSI
#define SD_MOSI 22
#endif
#ifndef SD_MISO
#define SD_MISO 19
#endif
#ifndef SD_CS
#define SD_CS 17
#endif
#ifndef SD_FREQ
#define SD_FREQ 20000000
#endif

#define SD_MOUNT_POINT "/sd"
#define SAVE_SD_DIR    "/saves"

static bool      s_sd_ready = false;
static int       s_module_hint = -1;   /* -1=nao testado, 0=nao visto, 1=provavel */
static SPIClass  s_sdspi(HSPI);


static void log_msg(const char *fmt, ...)
{
   va_list ap;
   char buf[160];

   va_start(ap, fmt);
   vsnprintf(buf, sizeof(buf), fmt, ap);
   va_end(ap);

   printf("[save] %s\n", buf);
   fflush(stdout);
}


/* Monta o caminho completo no cartao: /saves/s<hash>.sav[.tmp] */
static int sd_path(char *out, size_t out_size, const char *key,
                   const char *suffix)
{
   int n;

   if (NULL == out || NULL == key || '/' != key[0])
      return SAVE_STORE_ERR;

   n = snprintf(out, out_size, "%s%s%s", SAVE_SD_DIR, key,
                (NULL != suffix) ? suffix : "");

   return (n > 0 && (size_t)n < out_size) ? SAVE_STORE_OK : SAVE_STORE_ERR;
}


/*
** Sem cartao, o modulo e' passivo: nao existe pino de card-detect nesta
** placa. Mas muitos modulos tem pull-ups de 10k em MISO/CS. Se o modulo
** estiver conectado e alimentado, essas linhas ficam em nivel alto mesmo sem
** cartao; se estiver ausente/desligado, ficam flutuando. O teste abaixo e'
** apenas um indicativo (nao substitui inserir o cartao).
*/
static void sd_probe_lines(void)
{
   int miso_high = 0;
   int cs_high = 0;
   int miso_pd;
   int cs_pd;
   int miso_pu;
   int cs_pu;
   int i;

   pinMode(SD_MISO, INPUT);
   pinMode(SD_CS, INPUT);

   for (i = 0; i < 8; i++)
   {
      delay(1);
      miso_high += digitalRead(SD_MISO) ? 1 : 0;
      cs_high += digitalRead(SD_CS) ? 1 : 0;
   }

   pinMode(SD_MISO, INPUT_PULLDOWN);
   pinMode(SD_CS, INPUT_PULLDOWN);
   delay(2);
   miso_pd = digitalRead(SD_MISO);
   cs_pd = digitalRead(SD_CS);

   pinMode(SD_MISO, INPUT_PULLUP);
   pinMode(SD_CS, INPUT_PULLUP);
   delay(2);
   miso_pu = digitalRead(SD_MISO);
   cs_pu = digitalRead(SD_CS);

   pinMode(SD_MISO, INPUT);
   pinMode(SD_CS, INPUT);

   s_module_hint = ((miso_high == 8) || (cs_high == 8)) ? 1 : 0;

   log_msg("teste SD: MISO alto=%d/8 (pd=%d pu=%d) CS alto=%d/8 (pd=%d pu=%d) -> modulo %s",
           miso_high, miso_pd, miso_pu, cs_high, cs_pd, cs_pu,
           (1 == s_module_hint) ? "provavelmente presente" : "nao detectado");
}


static int sd_init(void)
{
   if (s_sd_ready)
      return SAVE_STORE_OK;

   sd_probe_lines();

   /* O SD.begin() chama spi.begin() sem pinos; por isso o barramento e'
   ** iniciado antes, com os pinos customizados. A chamada interna vira
   ** no-op porque o barramento ja' esta' ativo. */
   s_sdspi.begin(SD_SCLK, SD_MISO, SD_MOSI, SD_CS);

   if (!SD.begin(SD_CS, s_sdspi, SD_FREQ, SD_MOUNT_POINT))
   {
      log_msg("cartao SD ausente ou invalido (SCLK=%d MISO=%d MOSI=%d CS=%d)",
              SD_SCLK, SD_MISO, SD_MOSI, SD_CS);
      s_sdspi.end();
      return SAVE_STORE_ERR;
   }

   if (!SD.exists(SAVE_SD_DIR))
   {
      if (!SD.mkdir(SAVE_SD_DIR))
      {
         log_msg("cartao SD montado, mas nao consegui criar '%s'", SAVE_SD_DIR);
         SD.end();
         s_sdspi.end();
         return SAVE_STORE_ERR;
      }
   }

   s_sd_ready = true;
   log_msg("cartao SD pronto: %llu de %llu bytes usados",
           (unsigned long long)SD.usedBytes(),
           (unsigned long long)SD.totalBytes());
   return SAVE_STORE_OK;
}


static int sd_write(const char *key, const void *header, size_t header_len,
                    const void *payload, size_t payload_len)
{
   char path[64];
   char tmp[68];
   File f;
   bool ok;

   if (!s_sd_ready)
      return SAVE_STORE_ERR;

   if (SAVE_STORE_OK != sd_path(path, sizeof(path), key, NULL) ||
       SAVE_STORE_OK != sd_path(tmp, sizeof(tmp), key, ".tmp"))
      return SAVE_STORE_ERR;

   f = SD.open(tmp, FILE_WRITE);
   if (!f)
   {
      log_msg("nao consegui abrir '%s' para escrita", tmp);
      return SAVE_STORE_ERR;
   }

   ok = (f.write((const uint8_t *)header, header_len) == header_len);
   if (ok && payload_len > 0)
      ok = (f.write((const uint8_t *)payload, payload_len) == payload_len);

   f.flush();
   f.close();

   if (!ok)
   {
      SD.remove(tmp);
      log_msg("escrita incompleta em '%s'", tmp);
      return SAVE_STORE_ERR;
   }

   /* Mesma gravacao atomica do backend flash: so' substitui o save antigo
   ** depois que o .tmp foi escrito e fechado por inteiro. */
   if (SD.exists(path))
      SD.remove(path);

   if (!SD.rename(tmp, path))
   {
      SD.remove(tmp);
      log_msg("falha ao renomear '%s' para '%s'", tmp, path);
      return SAVE_STORE_ERR;
   }

   return SAVE_STORE_OK;
}


static int sd_read(const char *key, void *header, size_t header_len,
                   void *payload, size_t max_payload, size_t *payload_len)
{
   char path[64];
   File f;
   size_t n;
   bool too_big;

   if (!s_sd_ready)
      return SAVE_STORE_ERR;

   if (SAVE_STORE_OK != sd_path(path, sizeof(path), key, NULL))
      return SAVE_STORE_ERR;

   if (!SD.exists(path))
      return SAVE_STORE_NOT_FOUND;

   f = SD.open(path, FILE_READ);
   if (!f)
      return SAVE_STORE_NOT_FOUND;

   n = f.read((uint8_t *)header, header_len);
   if (n != header_len)
   {
      f.close();
      return SAVE_STORE_BAD_FILE;
   }

   n = f.read((uint8_t *)payload, max_payload);
   if (NULL != payload_len)
      *payload_len = n;

   too_big = f.available() > 0;
   f.close();

   if (too_big)
      return SAVE_STORE_SIZE;

   return SAVE_STORE_OK;
}


static int sd_exists(const char *key)
{
   char path[64];

   if (!s_sd_ready)
      return 0;

   if (SAVE_STORE_OK != sd_path(path, sizeof(path), key, NULL))
      return 0;

   return SD.exists(path) ? 1 : 0;
}


static int sd_remove(const char *key)
{
   char path[64];

   if (!s_sd_ready)
      return SAVE_STORE_ERR;

   if (SAVE_STORE_OK != sd_path(path, sizeof(path), key, NULL))
      return SAVE_STORE_ERR;

   if (!SD.exists(path))
      return SAVE_STORE_NOT_FOUND;

   return SD.remove(path) ? SAVE_STORE_OK : SAVE_STORE_ERR;
}


static const save_backend_t s_sd_backend =
{
   "sd",
   sd_init,
   sd_write,
   sd_read,
   sd_exists,
   sd_remove
};


extern "C" const save_backend_t *save_store_sd_backend(void)
{
   return &s_sd_backend;
}


extern "C" int save_store_sd_info(uint64_t *total_bytes, uint64_t *used_bytes)
{
   if (!s_sd_ready)
      return 0;

   if (NULL != total_bytes)
      *total_bytes = SD.totalBytes();
   if (NULL != used_bytes)
      *used_bytes = SD.usedBytes();

   return 1;
}


extern "C" int save_store_sd_module_hint(void)
{
   return s_module_hint;
}
