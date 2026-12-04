/*
** save_store.cpp -- implementacao do armazenamento de saves
**
** Backend padrao: LittleFS na particao "saves" (128 kB).
** O backend e' uma vtable (save_backend_t), entao o SD podera' substituir
** a flash sem mudar o codigo do GB/GBC, do NES ou do menu.
*/

#include <Arduino.h>
#include <LittleFS.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "save_store.h"

#define SAVE_HEADER_MAGIC   "NSAV"
#define SAVE_HEADER_VERSION 1

typedef struct __attribute__((packed))
{
   char     magic[4];
   uint16_t version;
   uint8_t  system;
   uint8_t  flags;
   uint32_t rom_size;
   uint32_t payload_size;
   uint32_t payload_crc;
   uint32_t rtc;
} save_header_t;

static const save_backend_t *s_backend = NULL;
static bool s_backend_explicit = false;
static bool s_flash_ready = false;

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

static uint32_t crc32_le(const void *data, size_t len)
{
   const uint8_t *p = (const uint8_t *)data;
   uint32_t crc = 0xFFFFFFFFu;
   size_t i;

   for (i = 0; i < len; i++)
   {
      int bit;
      crc ^= p[i];
      for (bit = 0; bit < 8; bit++)
         crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
   }

   return ~crc;
}

static uint32_t hash_key(const char *name, uint32_t rom_size, uint8_t system)
{
   const uint8_t *p = (const uint8_t *)name;
   uint32_t h = 2166136261u;

   while (NULL != p && *p)
   {
      h ^= *p++;
      h *= 16777619u;
   }

   h ^= rom_size;
   h *= 16777619u;
   h ^= system;
   h *= 16777619u;

   return h;
}

static int flash_init(void)
{
   if (s_flash_ready)
      return SAVE_STORE_OK;

   if (!LittleFS.begin(true, "/saves", 10, "saves"))
   {
      log_msg("falha ao montar LittleFS na particao 'saves'");
      return SAVE_STORE_ERR;
   }

   s_flash_ready = true;
   log_msg("backend flash pronto: %u de %u bytes usados",
           (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
   return SAVE_STORE_OK;
}

static int flash_write(const char *key, const void *header, size_t header_len,
                       const void *payload, size_t payload_len)
{
   char tmp[SAVE_STORE_KEY_MAX + 8];
   File f;

   if (!s_flash_ready)
      return SAVE_STORE_ERR;

   snprintf(tmp, sizeof(tmp), "%s.tmp", key);

   f = LittleFS.open(tmp, "w");
   if (!f)
   {
      log_msg("nao consegui abrir '%s' para escrita", tmp);
      return SAVE_STORE_ERR;
   }

   bool ok = (f.write((const uint8_t *)header, header_len) == header_len);
   if (ok && payload_len > 0)
      ok = (f.write((const uint8_t *)payload, payload_len) == payload_len);

   f.flush();
   f.close();

   if (!ok)
   {
      LittleFS.remove(tmp);
      log_msg("escrita incompleta em '%s'", tmp);
      return SAVE_STORE_ERR;
   }

   if (LittleFS.exists(key))
      LittleFS.remove(key);

   if (!LittleFS.rename(tmp, key))
   {
      LittleFS.remove(tmp);
      log_msg("falha ao renomear '%s' para '%s'", tmp, key);
      return SAVE_STORE_ERR;
   }

   return SAVE_STORE_OK;
}

static int flash_read(const char *key, void *header, size_t header_len,
                      void *payload, size_t max_payload, size_t *payload_len)
{
   File f;
   size_t n;

   if (!s_flash_ready)
      return SAVE_STORE_ERR;

   if (!LittleFS.exists(key))
      return SAVE_STORE_NOT_FOUND;

   f = LittleFS.open(key, "r");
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

   bool too_big = f.available() > 0;
   f.close();

   if (too_big)
      return SAVE_STORE_SIZE;

   return SAVE_STORE_OK;
}

static int flash_exists(const char *key)
{
   if (!s_flash_ready)
      return 0;

   return LittleFS.exists(key) ? 1 : 0;
}

static int flash_remove(const char *key)
{
   if (!s_flash_ready)
      return SAVE_STORE_ERR;

   if (!LittleFS.exists(key))
      return SAVE_STORE_NOT_FOUND;

   return LittleFS.remove(key) ? SAVE_STORE_OK : SAVE_STORE_ERR;
}

static const save_backend_t s_flash_backend =
{
   "flash",
   flash_init,
   flash_write,
   flash_read,
   flash_exists,
   flash_remove
};

int save_store_init(void)
{
   int r;

   if (!s_backend_explicit)
   {
      const save_backend_t *sd = save_store_sd_backend();

      if (NULL != sd && SAVE_STORE_OK == sd->init())
         s_backend = sd;
      else
         s_backend = &s_flash_backend;
   }

   if (NULL == s_backend)
      return SAVE_STORE_NO_BACKEND;

   r = s_backend->init();
   if (SAVE_STORE_OK == r)
      log_msg("backend ativo: %s", s_backend->name);
   else
      log_msg("backend '%s' indisponivel (%d)", s_backend->name, r);

   return r;
}

int save_store_rescan(void)
{
   s_backend_explicit = false;
   s_backend = NULL;
   return save_store_init();
}

int save_store_poll_sd(void)
{
   const save_backend_t *sd;

   if (s_backend_explicit)
      return SAVE_STORE_ERR;

   if (save_store_sd_info(NULL, NULL))
      return SAVE_STORE_OK;

   sd = save_store_sd_backend();
   if (NULL == sd)
      return SAVE_STORE_ERR;

   if (SAVE_STORE_OK != save_store_sd_try_mount())
      return SAVE_STORE_ERR;

   s_backend = sd;
   log_msg("backend ativo: %s (cartao inserido)", s_backend->name);
   return SAVE_STORE_OK;
}

int save_store_set_backend(const save_backend_t *backend)
{
   if (NULL == backend || NULL == backend->init ||
       NULL == backend->write || NULL == backend->read ||
       NULL == backend->exists || NULL == backend->remove)
      return SAVE_STORE_ERR;

   s_backend_explicit = true;
   s_backend = backend;
   return s_backend->init();
}

const save_backend_t *save_store_get_backend(void)
{
   return s_backend;
}

const char *save_store_backend_name(void)
{
   return (NULL != s_backend && NULL != s_backend->name) ? s_backend->name : "none";
}

int save_store_make_key(const char *rom_name, uint32_t rom_size,
                        uint8_t system, char *out, size_t out_size)
{
   uint32_t h;

   if (NULL == out || out_size < 16)
      return SAVE_STORE_ERR;

   if (NULL == rom_name)
      rom_name = "";

   h = hash_key(rom_name, rom_size, system);
   snprintf(out, out_size, "/s%08x.sav", (unsigned)h);
   return SAVE_STORE_OK;
}

int save_store_write(const char *key, uint8_t system, uint32_t rom_size,
                     const void *payload, size_t len)
{
   save_header_t hdr;

   if (NULL == s_backend)
      save_store_init();

   if (NULL == s_backend || NULL == key || (NULL == payload && len > 0))
      return SAVE_STORE_ERR;

   memset(&hdr, 0, sizeof(hdr));
   memcpy(hdr.magic, SAVE_HEADER_MAGIC, 4);
   hdr.version      = SAVE_HEADER_VERSION;
   hdr.system       = system;
   hdr.flags        = 0;
   hdr.rom_size     = rom_size;
   hdr.payload_size = (uint32_t)len;
   hdr.payload_crc  = crc32_le(payload, len);
   hdr.rtc          = 0;

   return s_backend->write(key, &hdr, sizeof(hdr), payload, len);
}

int save_store_read(const char *key, uint8_t system, uint32_t rom_size,
                    void *payload, size_t max_len, size_t *out_len)
{
   save_header_t hdr;
   size_t got = 0;
   int r;

   if (NULL == s_backend)
      save_store_init();

   if (NULL == s_backend || NULL == key || NULL == payload)
      return SAVE_STORE_ERR;

   r = s_backend->read(key, &hdr, sizeof(hdr), payload, max_len, &got);
   if (r != SAVE_STORE_OK)
      return r;

   if (0 != memcmp(hdr.magic, SAVE_HEADER_MAGIC, 4) ||
       hdr.version != SAVE_HEADER_VERSION)
      return SAVE_STORE_BAD_FILE;

   if (hdr.system != system || hdr.rom_size != rom_size)
      return SAVE_STORE_BAD_FILE;

   if (hdr.payload_size > max_len || got != hdr.payload_size)
      return SAVE_STORE_SIZE;

   if (crc32_le(payload, got) != hdr.payload_crc)
   {
      log_msg("CRC invalido em '%s'", key);
      return SAVE_STORE_BAD_FILE;
   }

   if (NULL != out_len)
      *out_len = got;

   return SAVE_STORE_OK;
}

int save_store_exists(const char *key)
{
   if (NULL == s_backend)
      save_store_init();

   if (NULL == s_backend || NULL == key)
      return 0;

   return (s_backend->exists(key) > 0) ? 1 : 0;
}

int save_store_remove(const char *key)
{
   if (NULL == s_backend)
      save_store_init();

   if (NULL == s_backend || NULL == key)
      return SAVE_STORE_ERR;

   return s_backend->remove(key);
}
