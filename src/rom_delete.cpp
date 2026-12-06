/*
** rom_delete.cpp -- remove um jogo do container "roms" usando o SD como area
** temporaria. O novo container e' montado inteiro no cartao antes de qualquer
** apagamento da flash, para que uma falha no SD nao destrua o jogo atual.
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
#include "rom_delete.h"
#include "romstore.h"
#include "save_store.h"

#define DELETE_BUF_SIZE  4096
#define DELETE_TMP_PATH  "/nesdel.tmp"
#define DELETE_BAK_PATH  "/nesdel.bak"

static void log_msg(const char *fmt, ...)
{
   va_list ap;
   char buf[160];

   va_start(ap, fmt);
   vsnprintf(buf, sizeof(buf), fmt, ap);
   va_end(ap);

   printf("[delete] %s\n", buf);
   fflush(stdout);
}

static uint32_t align16(uint32_t value)
{
   return (value + 15u) & ~15u;
}

static uint32_t align4k(uint32_t value)
{
   return (value + 0xFFFu) & ~0xFFFu;
}

int rom_delete_entry(int index)
{
   const esp_partition_t *part;
   roms_header_t hdr;
   roms_header_t new_hdr;
   roms_entry_t *entries = NULL;
   roms_entry_t *new_entries = NULL;
   File f;
   uint8_t *buf = NULL;
   uint32_t new_data_off;
   uint32_t new_total;
   uint32_t erase_size;
   uint32_t cur;
   uint32_t dst;
   uint32_t done;
   uint32_t erased;
   uint32_t tmp_size;
   int count;
   int new_count;
   int i;
   int j;
   int rc = -1;
   bool flash_touched = false;
   bool have_file = false;
   bool have_backup = false;
   File bf;
   uint32_t backup_total = 0;
   esp_err_t err;

   if (index < 0)
      return -1;

   part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                   ESP_PARTITION_SUBTYPE_ANY, ROMS_LABEL);
   if (NULL == part)
   {
      log_msg("particao '%s' nao encontrada", ROMS_LABEL);
      return -2;
   }

   err = esp_partition_read(part, 0, &hdr, sizeof(hdr));
   if (ESP_OK != err || 0 != memcmp(hdr.magic, ROMS_MAGIC, 4))
   {
      log_msg("container invalido");
      return -3;
   }

   count = (int)hdr.count;
   if (index >= count || count < 1)
      return -4;

   if (hdr.index_off < sizeof(roms_header_t) ||
       hdr.data_off < hdr.index_off ||
       hdr.data_off > hdr.total ||
       (uint32_t)count * sizeof(roms_entry_t) > hdr.data_off - hdr.index_off)
   {
      log_msg("indice do container invalido");
      return -5;
   }

   entries = (roms_entry_t *)malloc(sizeof(roms_entry_t) * (size_t)count);
   if (NULL == entries)
   {
      log_msg("sem RAM para o indice");
      return -6;
   }

   err = esp_partition_read(part, hdr.index_off, entries,
                            sizeof(roms_entry_t) * (size_t)count);
   if (ESP_OK != err)
   {
      log_msg("falha ao ler o indice: %s", esp_err_to_name(err));
      goto out;
   }

   for (i = 0; i < count; i++)
   {
      if (0 == entries[i].size ||
          entries[i].offset < hdr.data_off ||
          entries[i].offset > hdr.total ||
          entries[i].size > hdr.total - entries[i].offset)
      {
         log_msg("entrada %d invalida", i);
         goto out;
      }
   }

   new_count = count - 1;
   if (new_count > 0)
   {
      new_entries = (roms_entry_t *)malloc(sizeof(roms_entry_t) * (size_t)new_count);
      if (NULL == new_entries)
      {
         log_msg("sem RAM para o novo indice");
         goto out;
      }
   }

   new_data_off = sizeof(roms_header_t) +
                  (uint32_t)new_count * sizeof(roms_entry_t);
   cur = new_data_off;

   for (i = 0, j = 0; i < count; i++)
   {
      if (i == index)
         continue;

      new_entries[j] = entries[i];
      new_entries[j].offset = cur;
      cur += align16(entries[i].size);
      j++;
   }

   new_total = cur;
   if (new_total > part->size)
   {
      log_msg("novo container nao cabe na particao");
      goto out;
   }

   erase_size = align4k(new_total);
   if (erase_size > part->size)
      erase_size = part->size;

   loading_begin("Excluindo do ESP32");

   if (!save_store_sd_info(NULL, NULL))
   {
      loading_fail("Cartao SD necessario", "Insira o cartao e tente de novo");
      goto out;
   }

   loading_status(entries[index].name, "Preparando o novo container...",
                  LCD_COLOR_WHITE);

   SD.remove(DELETE_TMP_PATH);
   f = SD.open(DELETE_TMP_PATH, FILE_WRITE);
   if (!f)
   {
      log_msg("nao consegui criar '%s'", DELETE_TMP_PATH);
      loading_fail("Falha ao criar o arquivo temporario", "Veja o log serial");
      goto out;
   }
   have_file = true;

   buf = (uint8_t *)malloc(DELETE_BUF_SIZE);
   if (NULL == buf)
   {
      log_msg("sem RAM para o buffer");
      loading_fail("Sem memoria para excluir", "Feche outros jogos e tente de novo");
      goto out;
   }

   memset(&new_hdr, 0, sizeof(new_hdr));
   memcpy(new_hdr.magic, ROMS_MAGIC, 4);
   new_hdr.version = ROMS_VERSION;
   new_hdr.count = (uint16_t)new_count;
   new_hdr.index_off = sizeof(roms_header_t);
   new_hdr.data_off = new_data_off;
   new_hdr.total = new_total;

   if (f.write(reinterpret_cast<const uint8_t *>(&new_hdr), sizeof(new_hdr)) !=
       sizeof(new_hdr))
   {
      log_msg("falha ao gravar o cabecalho temporario");
      goto out;
   }

   if (new_count > 0 &&
       f.write(reinterpret_cast<const uint8_t *>(new_entries),
               sizeof(roms_entry_t) * (size_t)new_count) !=
          (size_t)(sizeof(roms_entry_t) * (size_t)new_count))
   {
      log_msg("falha ao gravar o indice temporario");
      goto out;
   }

   for (i = 0, j = 0; i < count; i++)
   {
      uint32_t pad;

      if (i == index)
         continue;

      done = 0;
      while (done < entries[i].size)
      {
         uint32_t want = entries[i].size - done;

         if (want > DELETE_BUF_SIZE)
            want = DELETE_BUF_SIZE;

         err = esp_partition_read(part, entries[i].offset + done, buf, want);
         if (ESP_OK != err)
         {
            log_msg("falha ao ler a ROM %d: %s", i, esp_err_to_name(err));
            goto out;
         }

         if (f.write(buf, want) != want)
         {
            log_msg("falha ao gravar a ROM %d no temporario", i);
            goto out;
         }

         done += want;
      }

      pad = align16(entries[i].size) - entries[i].size;
      if (pad > 0)
      {
         memset(buf, 0xFF, pad);
         if (f.write(buf, pad) != pad)
         {
            log_msg("falha ao gravar o alinhamento da ROM %d", i);
            goto out;
         }
      }

      j++;
      loading_progress((int)(((int64_t)j * 100) / (new_count > 0 ? new_count : 1)),
                       entries[index].name);
   }

   f.flush();
   tmp_size = (uint32_t)f.size();
   f.close();
   have_file = false;

   if (tmp_size != new_total)
   {
      log_msg("temporario com tamanho errado (%u, esperado %u)",
              (unsigned)tmp_size, (unsigned)new_total);
      goto out;
   }

   loading_status(entries[index].name, "Apagando a area de ROMs...",
                  LCD_COLOR_ORANGE);

   /* Salva o container ORIGINAL inteiro no SD antes de tocar na flash.
   ** Se qualquer etapa falhar, restauramos este backup em vez de zerar
   ** o cabecalho e inutilizar todos os jogos restantes. */
   backup_total = hdr.total;
   if (backup_total > part->size)
   {
      log_msg("tamanho do container original invalido (%u)", (unsigned)backup_total);
      goto out;
   }

   loading_status(entries[index].name, "Salvando backup do container...",
                  LCD_COLOR_WHITE);

   SD.remove(DELETE_BAK_PATH);
   bf = SD.open(DELETE_BAK_PATH, FILE_WRITE);
   if (!bf)
   {
      log_msg("nao consegui criar '%s'", DELETE_BAK_PATH);
      loading_fail("Falha ao criar backup no SD", "Veja o log serial");
      goto out;
   }

   for (done = 0; done < backup_total; )
   {
      uint32_t want = backup_total - done;

      if (want > DELETE_BUF_SIZE)
         want = DELETE_BUF_SIZE;

      err = esp_partition_read(part, done, buf, want);
      if (ESP_OK != err)
      {
         log_msg("falha ao ler o container original: %s", esp_err_to_name(err));
         bf.close();
         goto out;
      }

      if (bf.write(buf, want) != want)
      {
         log_msg("falha ao gravar o backup no SD");
         bf.close();
         goto out;
      }

      done += want;
   }

   bf.close();
   have_backup = true;

   romstore_free();
   flash_touched = true;

   erased = 0;
   while (erased < erase_size)
   {
      uint32_t chunk = erase_size - erased;

      if (chunk > 65536u)
         chunk = 65536u;

      err = esp_partition_erase_range(part, erased, chunk);
      if (ESP_OK != err)
      {
         log_msg("falha ao apagar a flash: %s", esp_err_to_name(err));
         goto out;
      }

      erased += chunk;
   }

   f = SD.open(DELETE_TMP_PATH, FILE_READ);
   if (!f)
   {
      log_msg("nao consegui reabrir '%s'", DELETE_TMP_PATH);
      goto out;
   }
   have_file = true;

   loading_status(entries[index].name, "Gravando na flash...", LCD_COLOR_WHITE);

   dst = 0;
   done = 0;
   while (done < new_total)
   {
      uint32_t want = new_total - done;
      size_t n;
      size_t w;

      if (want > DELETE_BUF_SIZE)
         want = DELETE_BUF_SIZE;

      n = f.read(buf, want);
      if (0 == n)
      {
         log_msg("leitura curta no temporario");
         goto out;
      }

      w = (n + 3u) & ~3u;
      if (w > n)
         memset(buf + n, 0xFF, w - n);

      err = esp_partition_write(part, dst, buf, w);
      if (ESP_OK != err)
      {
         log_msg("falha ao gravar a flash: %s", esp_err_to_name(err));
         goto out;
      }

      dst += (uint32_t)w;
      done += (uint32_t)n;
      loading_progress((int)(((uint64_t)done * 100u) / new_total),
                       entries[index].name);
   }

   f.close();
   have_file = false;
   SD.remove(DELETE_TMP_PATH);

   err = esp_partition_read(part, 0, buf, sizeof(new_hdr));
   if (ESP_OK != err)
   {
      log_msg("falha ao verificar o novo container: %s", esp_err_to_name(err));
      goto out;
   }

   memcpy(&new_hdr, buf, sizeof(new_hdr));
   if (0 != memcmp(new_hdr.magic, ROMS_MAGIC, 4) ||
       (uint32_t)new_hdr.count != (uint32_t)new_count ||
       new_hdr.total != new_total)
   {
      log_msg("verificacao do novo container falhou");
      goto out;
   }

   if (0 != romstore_init() && new_count > 0)
   {
      log_msg("container gravado, mas romstore_init falhou");
      goto out;
   }

   log_msg("'%s' excluido (%d ROM(s) restante(s))",
           entries[index].name, new_count);
   loading_done("Jogo excluido do ESP32!");
   SD.remove(DELETE_BAK_PATH);
   have_backup = false;
   rc = 0;
   goto out;

out:
   if (have_file && f)
      f.close();

   if (rc < 0 && flash_touched)
   {
      if (have_backup)
      {
         uint32_t restore_erase = align4k(backup_total);
         bool restored = true;

         if (restore_erase > part->size)
            restore_erase = part->size;

         loading_status(entries[index].name, "Restaurando o container...",
                        LCD_COLOR_ORANGE);
         bf = SD.open(DELETE_BAK_PATH, FILE_READ);

         if (!bf)
         {
            log_msg("nao consegui abrir '%s' para restaurar", DELETE_BAK_PATH);
            restored = false;
         }
         else
         {
            romstore_free();

            for (done = 0; done < restore_erase; )
            {
               uint32_t chunk = restore_erase - done;

               if (chunk > 65536u)
                  chunk = 65536u;

               if (ESP_OK != esp_partition_erase_range(part, done, chunk))
               {
                  log_msg("falha ao apagar para restaurar");
                  restored = false;
                  break;
               }

               done += chunk;
            }

            done = 0;
            while (restored && done < backup_total)
            {
               uint32_t want = backup_total - done;
               size_t n;
               size_t w;

               if (want > DELETE_BUF_SIZE)
                  want = DELETE_BUF_SIZE;

               n = bf.read(buf, want);
               if (0 == n)
               {
                  log_msg("leitura curta no backup");
                  restored = false;
                  break;
               }

               w = (n + 3u) & ~3u;
               if (w > n)
                  memset(buf + n, 0xFF, w - n);

               if (ESP_OK != esp_partition_write(part, done, buf, w))
               {
                  log_msg("falha ao regravar o backup");
                  restored = false;
                  break;
               }

               done += (uint32_t)w;
            }

            bf.close();
            (void)romstore_init();

            if (restored)
               log_msg("container anterior restaurado apos falha");
         }
      }
      else
      {
         /* Sem backup nao ha como recuperar; deixa o cabecalho intacto em
         ** vez de zera-lo, para nao destruir o que ainda for valido. */
         (void)romstore_init();
      }
   }

   if (rc < 0)
   {
      SD.remove(DELETE_TMP_PATH);
      if (have_backup)
         SD.remove(DELETE_BAK_PATH);
   }

   free(entries);
   free(new_entries);
   free(buf);
   return rc;
}
