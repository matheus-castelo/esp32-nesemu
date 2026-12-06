/*
** rom_import.cpp -- SD -> flash com tela de loading
**
** O container gerado e' o mesmo "NRMS" lido por romstore.c, com um unico
** indice. A particao inteira nao e' apagada: apagamos apenas o tamanho que o
** novo container ocupa (arredondado para setor de 4 kB), o que reduz o tempo
** e o desgaste da flash.
*/

#include <Arduino.h>
#include <SD.h>
#include <esp_err.h>
#include <esp_partition.h>
#include <esp_timer.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lcd.h"
#include "loading.h"
#include "rom_import.h"
#include "romstore.h"
#include "sd_roms.h"

#define IMPORT_BUF_SIZE  4096
#define IMPORT_TMP_PATH  "/nesbak.tmp"

static void log_msg(const char *fmt, ...)
{
   va_list ap;
   char buf[160];

   va_start(ap, fmt);
   vsnprintf(buf, sizeof(buf), fmt, ap);
   va_end(ap);

   printf("[import] %s\n", buf);
   fflush(stdout);
}

static uint32_t align16(uint32_t value)
{
   return (value + 15u) & ~15u;
}

int rom_import_sd_entry(const sd_rom_entry_t *item)
{
   const esp_partition_t *part;
   roms_header_t hdr;
   roms_entry_t ent;
   File f;
   uint8_t *buf = NULL;
   uint32_t index_off;
   uint32_t data_off;
   uint32_t total;
   uint32_t erase_size;
   uint32_t dst;
   uint32_t done;
   uint32_t old_total = 0;
   uint32_t old_erase = 0;
   int last_pct = -1;
   int rc = -1;
   bool flash_touched = false;
   bool have_backup = false;
   esp_err_t err;
   int64_t t0;

   if (NULL == item || item->size < 16 || '\0' == item->path[0])
      return -1;

   loading_begin("Importando do cartao SD");
   loading_status(item->name, "Verificando espaco na flash...", LCD_COLOR_WHITE);

   part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                   ESP_PARTITION_SUBTYPE_ANY, ROMS_LABEL);
   if (NULL == part)
   {
      log_msg("particao '%s' nao encontrada", ROMS_LABEL);
      loading_fail("Particao de ROMs ausente", "Regrave a flash pelo USB");
      return -2;
   }

   index_off = sizeof(roms_header_t);
   data_off = index_off + sizeof(roms_entry_t);
   total = data_off + align16(item->size);

   if (total > part->size)
   {
      char detail[48];
      snprintf(detail, sizeof(detail), "Precisa de %u kB, limite %u kB",
               (unsigned)((total + 1023u) / 1024u),
               (unsigned)(part->size / 1024u));
      log_msg("'%s' nao cabe: %u > %u bytes", item->name,
              (unsigned)total, (unsigned)part->size);
      loading_fail("ROM grande demais para a flash", detail);
      return -3;
   }

   erase_size = (total + 0xFFFu) & ~0xFFFu;
   if (erase_size > part->size)
      erase_size = part->size;

   f = SD.open(item->path, FILE_READ);
   if (!f)
   {
      log_msg("nao consegui abrir '%s'", item->path);
      loading_fail("Falha ao abrir o arquivo", "Veja o log serial");
      return -4;
   }

   if ((uint32_t)f.size() != item->size)
   {
      log_msg("tamanho de '%s' mudou (%u -> %u)", item->path,
              (unsigned)item->size, (unsigned)f.size());
      f.close();
      loading_fail("Arquivo mudou de tamanho", "Releia o cartao SD");
      return -5;
   }

   buf = (uint8_t *)malloc(IMPORT_BUF_SIZE);
   if (NULL == buf)
   {
      log_msg("sem RAM para o buffer de importacao");
      f.close();
      loading_fail("Sem memoria para importar", "Feche o jogo e tente de novo");
      return -6;
   }

   {
      roms_header_t old_hdr;

      err = esp_partition_read(part, 0, &old_hdr, sizeof(old_hdr));
      if (ESP_OK == err && 0 == memcmp(old_hdr.magic, ROMS_MAGIC, 4) &&
          old_hdr.count > 0 && old_hdr.total >= sizeof(roms_header_t) &&
          old_hdr.total <= part->size && old_hdr.data_off <= old_hdr.total &&
          old_hdr.index_off >= sizeof(roms_header_t) &&
          (uint32_t)old_hdr.count * sizeof(roms_entry_t) <=
             old_hdr.data_off - old_hdr.index_off)
      {
         File bak;
         uint32_t copied;

         old_total = old_hdr.total;
         old_erase = (old_total + 0xFFFu) & ~0xFFFu;
         if (old_erase > part->size)
            old_erase = part->size;

         loading_status(item->name, "Salvando backup do jogo atual...",
                        LCD_COLOR_ORANGE);

         SD.remove(IMPORT_TMP_PATH);
         bak = SD.open(IMPORT_TMP_PATH, FILE_WRITE);
         if (!bak)
         {
            log_msg("nao consegui criar o backup '%s'", IMPORT_TMP_PATH);
            loading_fail("Falha ao criar backup", "Libere espaco no cartao SD");
            f.close();
            free(buf);
            return -8;
         }

         copied = 0;
         while (copied < old_total)
         {
            uint32_t want = old_total - copied;

            if (want > IMPORT_BUF_SIZE)
               want = IMPORT_BUF_SIZE;

            err = esp_partition_read(part, copied, buf, want);
            if (ESP_OK != err || bak.write(buf, want) != want)
            {
               log_msg("falha ao copiar o backup em 0x%x", (unsigned)copied);
               bak.close();
               SD.remove(IMPORT_TMP_PATH);
               loading_fail("Falha ao criar backup", "Veja o log serial");
               f.close();
               free(buf);
               return -9;
            }

            copied += want;
         }

         bak.flush();
         if ((uint32_t)bak.size() != old_total)
         {
            log_msg("backup com tamanho errado");
            bak.close();
            SD.remove(IMPORT_TMP_PATH);
            loading_fail("Falha ao criar backup", "Veja o log serial");
            f.close();
            free(buf);
            return -9;
         }

         bak.close();
         have_backup = true;
      }
   }

   loading_status(item->name, "Apagando a area de ROMs...", LCD_COLOR_ORANGE);
   loading_progress(0, item->name);

   romstore_free();
   flash_touched = true;
   t0 = esp_timer_get_time();

   {
      uint32_t erased = 0;

      while (erased < erase_size)
      {
         uint32_t chunk = erase_size - erased;
         int pct;

         if (chunk > 65536u)
            chunk = 65536u;

         err = esp_partition_erase_range(part, erased, chunk);
         if (ESP_OK != err)
         {
            log_msg("falha ao apagar a flash em 0x%x: %s",
                    (unsigned)erased, esp_err_to_name(err));
            goto fail;
         }

         erased += chunk;
         pct = (int)(((uint64_t)erased * 100u) / erase_size);
         loading_progress(pct, item->name);
         delay(1);
      }
   }

   memset(&hdr, 0, sizeof(hdr));
   memcpy(hdr.magic, ROMS_MAGIC, 4);
   hdr.version   = ROMS_VERSION;
   hdr.count     = 1;
   hdr.index_off = index_off;
   hdr.data_off  = data_off;
   hdr.total     = total;

   memset(&ent, 0, sizeof(ent));
   strncpy(ent.name, item->name, sizeof(ent.name) - 1);
   ent.offset = data_off;
   ent.size   = item->size;
   ent.mapper = item->mapper;
   ent.flags  = item->flags;
   ent.system = item->system;

   memcpy(buf, &hdr, sizeof(hdr));
   err = esp_partition_write(part, 0, buf, sizeof(hdr));
   if (ESP_OK != err)
   {
      log_msg("falha ao gravar o cabecalho: %s", esp_err_to_name(err));
      goto fail;
   }

   memcpy(buf, &ent, sizeof(ent));
   err = esp_partition_write(part, index_off, buf, sizeof(ent));
   if (ESP_OK != err)
   {
      log_msg("falha ao gravar o indice: %s", esp_err_to_name(err));
      goto fail;
   }

   loading_status(item->name, "Gravando na flash...", LCD_COLOR_WHITE);

   dst = data_off;
   done = 0;

   while (done < item->size)
   {
      uint32_t want = item->size - done;
      size_t n;
      size_t w;
      int pct;

      if (want > IMPORT_BUF_SIZE)
         want = IMPORT_BUF_SIZE;

      n = f.read(buf, want);
      if (0 == n)
      {
         log_msg("leitura curta em '%s' (%u de %u)", item->path,
                 (unsigned)done, (unsigned)item->size);
         goto fail;
      }

      w = (n + 3u) & ~3u;
      if (w > n)
         memset(buf + n, 0xFF, w - n);

      err = esp_partition_write(part, dst, buf, w);
      if (ESP_OK != err)
      {
         log_msg("falha ao gravar dados em 0x%x: %s", (unsigned)dst,
                 esp_err_to_name(err));
         goto fail;
      }

      dst += (uint32_t)w;
      done += (uint32_t)n;

      pct = (int)(((uint64_t)done * 100u) / item->size);
      if (pct != last_pct)
      {
         loading_progress(pct, item->name);
         last_pct = pct;
      }
   }

   f.close();

   {
      uint32_t pad = (16u - (dst % 16u)) % 16u;
      if (pad > 0)
      {
         memset(buf, 0xFF, pad);
         err = esp_partition_write(part, dst, buf, pad);
         if (ESP_OK != err)
         {
            log_msg("falha ao gravar padding: %s", esp_err_to_name(err));
            goto fail;
         }
         dst += pad;
      }
   }

   {
      roms_header_t check = { 0 };

      err = esp_partition_read(part, 0, buf, sizeof(check));
      if (ESP_OK == err)
         memcpy(&check, buf, sizeof(check));
      if (ESP_OK != err || 0 != memcmp(check.magic, ROMS_MAGIC, 4) ||
          check.count != 1 || check.total != total)
      {
         log_msg("verificacao do container falhou");
         goto fail;
      }
   }

   if (0 != romstore_init())
   {
      log_msg("container gravado, mas romstore_init falhou");
      goto fail;
   }

   {
      int64_t dt_us = esp_timer_get_time() - t0;
      unsigned long kbps = 0;

      if (dt_us > 0)
         kbps = (unsigned long)(((uint64_t)item->size * 1000000ull) /
                                ((uint64_t)dt_us * 1024ull));

      log_msg("'%s' importado: %u bytes em %u ms (%lu kB/s)",
              item->name, (unsigned)item->size,
              (unsigned)(dt_us / 1000), kbps);
   }

   loading_progress(100, item->name);
   loading_done("Jogo gravado na flash!");
   SD.remove(IMPORT_TMP_PATH);
   free(buf);
   return 0;

fail:
   if (f)
      f.close();

   if (flash_touched)
   {
      bool restored = false;

      if (have_backup && old_total > 0)
      {
         File bak = SD.open(IMPORT_TMP_PATH, FILE_READ);

         if (bak)
         {
            uint32_t erased = 0;
            bool ok = true;

            while (erased < old_erase)
            {
               uint32_t chunk = old_erase - erased;

               if (chunk > 65536u)
                  chunk = 65536u;

               if (ESP_OK != esp_partition_erase_range(part, erased, chunk))
               {
                  ok = false;
                  break;
               }

               erased += chunk;
            }

            dst = 0;
            while (ok && dst < old_total)
            {
               uint32_t want = old_total - dst;
               size_t n;
               size_t w;

               if (want > IMPORT_BUF_SIZE)
                  want = IMPORT_BUF_SIZE;

               n = bak.read(buf, want);
               if (0 == n)
               {
                  ok = false;
                  break;
               }

               w = (n + 3u) & ~3u;
               if (w > n)
                  memset(buf + n, 0xFF, w - n);

               if (ESP_OK != esp_partition_write(part, dst, buf, w))
               {
                  ok = false;
                  break;
               }

               dst += (uint32_t)w;
            }

            bak.close();

            if (ok && 0 == romstore_init())
               restored = true;
         }
      }

      if (!restored)
      {
         uint32_t zero = 0;
         (void)esp_partition_write(part, 0, &zero, sizeof(zero));
         (void)romstore_init();
      }

      SD.remove(IMPORT_TMP_PATH);
   }

   loading_fail("Falha ao importar o jogo", "Veja o log serial");
   free(buf);
   rc = -7;
   return rc;
}
