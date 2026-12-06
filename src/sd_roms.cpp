/*
** sd_roms.cpp -- varredura dos ROMs no cartao MicroSD
*/

#include <Arduino.h>
#include <SD.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "romstore.h"
#include "save_store.h"
#include "sd_roms.h"

/* Definido em nes_osd.c: verifica se o mapper NES tem driver no nofrendo. */
extern "C" int nesemu_mapper_supported(int mapper);

static sd_rom_entry_t s_roms[SD_ROMS_MAX];
static int            s_count = 0;

static void log_msg(const char *fmt, ...)
{
   va_list ap;
   char buf[160];

   va_start(ap, fmt);
   vsnprintf(buf, sizeof(buf), fmt, ap);
   va_end(ap);

   printf("[sd] %s\n", buf);
   fflush(stdout);
}

static int has_ext_ci(const char *name, const char *ext)
{
   size_t name_len;
   size_t ext_len;

   if (NULL == name || NULL == ext)
      return 0;

   name_len = strlen(name);
   ext_len = strlen(ext);

   if (name_len <= ext_len)
      return 0;

   return (0 == strcasecmp(name + name_len - ext_len, ext)) ? 1 : 0;
}

static int gb_mbc_supported(uint8_t mbc)
{
   switch (mbc)
   {
      case 0x00:
      case 0x01:
      case 0x02:
      case 0x03:
      case 0x05:
      case 0x06:
      case 0x08:
      case 0x09:
      case 0x0B:
      case 0x0C:
      case 0x0D:
      case 0x0F:
      case 0x10:
      case 0x11:
      case 0x12:
      case 0x13:
      case 0x19:
      case 0x1A:
      case 0x1B:
      case 0x1C:
      case 0x1D:
      case 0x1E:
         return 1;
      default:
         return 0;
   }
}

static int gb_mbc_battery(uint8_t mbc)
{
   switch (mbc)
   {
      case 0x03:
      case 0x06:
      case 0x09:
      case 0x0D:
      case 0x0F:
      case 0x10:
      case 0x13:
      case 0x1B:
      case 0x1E:
         return 1;
      default:
         return 0;
   }
}

static void sanitize_name(const char *src, char *dst, size_t dst_size)
{
   const char *dot;
   size_t n;
   size_t i;
   size_t j = 0;

   if (NULL == src || NULL == dst || dst_size == 0)
      return;

   dot = strrchr(src, '.');
   n = (NULL != dot) ? (size_t)(dot - src) : strlen(src);

   for (i = 0; i < n && (j + 1) < dst_size; i++)
   {
      unsigned char c = (unsigned char)src[i];
      dst[j++] = (c >= 32 && c < 127) ? (char)c : '_';
   }

   while (j > 0 && ' ' == dst[j - 1])
      j--;

   dst[j] = '\0';

   if (0 == j)
      snprintf(dst, dst_size, "ROM");
}

static int parse_entry(File &f, const char *path, const char *file_name,
                       uint32_t size, sd_rom_entry_t *out)
{
   uint8_t hdr[0x150];
   size_t want;
   size_t got;

   if (NULL == path || NULL == file_name || NULL == out || size < 16)
      return 0;

   if (strlen(path) >= SD_ROM_PATH_MAX)
      return 0;

   want = (size < sizeof(hdr)) ? size : sizeof(hdr);
   got = f.read(hdr, want);

   if (got < 16)
      return 0;

   memset(out, 0, sizeof(*out));

   if (has_ext_ci(file_name, ".nes"))
   {
      /* cppcheck-suppress identicalConditionAfterEarlyExit */
      if (0 != memcmp(hdr, "NES\x1a", 4))
         return 0;

      out->system = ROMS_SYSTEM_NES;
      out->mapper = (uint16_t)((hdr[7] & 0xF0u) | (hdr[6] >> 4));
      out->flags  = (hdr[6] & 0x02u) ? ROMS_FLAG_BATTERY : 0;
      if (hdr[6] & 0x04u)
         out->flags |= ROMS_FLAG_TRAINER;

      /* Nao lista mappers sem driver: importar um deles substituiria o jogo
      ** ESP atual e so depois falharia no lançamento. */
      if (!nesemu_mapper_supported(out->mapper))
         return 0;
   }
   else if (has_ext_ci(file_name, ".gb") || has_ext_ci(file_name, ".gbc"))
   {
      uint8_t mbc;

      if (got < 0x150)
         return 0;

      mbc = hdr[0x147];
      if (!gb_mbc_supported(mbc))
         return 0;

      out->system = (hdr[0x143] & 0x80u) ? ROMS_SYSTEM_GBC : ROMS_SYSTEM_GB;
      out->mapper = mbc;
      if (gb_mbc_battery(mbc))
         out->flags = ROMS_FLAG_BATTERY;
   }
   else
   {
      return 0;
   }

   out->size = size;
   snprintf(out->path, sizeof(out->path), "%s", path);
   sanitize_name(file_name, out->name, sizeof(out->name));

   return 1;
}

int sd_roms_scan(void)
{
   File dir;
   uint64_t total = 0;

   s_count = 0;

   if (!save_store_sd_info(&total, NULL))
   {

      save_store_rescan();
      if (!save_store_sd_info(&total, NULL))
         return 0;
   }

   dir = SD.open("/roms");
   if (!dir || !dir.isDirectory())
   {
      if (dir)
         dir.close();
      dir = SD.open("/");
   }

   if (!dir || !dir.isDirectory())
   {
      if (dir)
         dir.close();
      log_msg("nao consegui abrir /roms nem a raiz do cartao");
      return 0;
   }

   for (;;)
   {
      File f = dir.openNextFile();

      if (!f)
         break;

      if (f.isDirectory())
      {
         f.close();
         continue;
      }

      if (s_count >= SD_ROMS_MAX)
      {
         log_msg("limite de %d ROMs atingido; ignorando o resto", SD_ROMS_MAX);
         f.close();
         break;
      }

      {
         const char *name = f.name();
         const char *path = f.path();
         uint32_t size = (uint32_t)f.size();
         sd_rom_entry_t e;

         if (NULL != name && NULL != path && size >= 16 &&
             (has_ext_ci(name, ".nes") || has_ext_ci(name, ".gb") ||
              has_ext_ci(name, ".gbc")))
         {
            if (parse_entry(f, path, name, size, &e))
               s_roms[s_count++] = e;
         }
      }

      f.close();
   }

   dir.close();

   log_msg("%d ROM(s) encontrados no cartao", s_count);
   return s_count;
}

int sd_roms_count(void)
{
   return s_count;
}

const sd_rom_entry_t *sd_roms_get(int index)
{
   if (index < 0 || index >= s_count)
      return NULL;

   return &s_roms[index];
}
