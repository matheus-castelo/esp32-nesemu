/*
** romstore.c -- acesso aos ROMs .nes na particao "roms" da flash
*/

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>

#include <esp_partition.h>
#include <esp_idf_version.h>
#include <esp_heap_caps.h>

#include "romstore.h"

#if ESP_IDF_VERSION_MAJOR >= 5
#define ROMS_MMAP_HANDLE_T   esp_partition_mmap_handle_t
#define ROMS_MMAP_MODE       ESP_PARTITION_MMAP_DATA
#define ROMS_MUNMAP(h)       esp_partition_munmap(h)
#else
#define ROMS_MMAP_HANDLE_T   spi_flash_mmap_handle_t
#define ROMS_MMAP_MODE       SPI_FLASH_MMAP_DATA
#define ROMS_MUNMAP(h)       spi_flash_munmap(h)
#endif

/* Memoria RAM interna livre (o que o heap pode entregar para o emulador) */
#define ROMS_RAM_CAPS        (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)

/* Margem de RAM livre que precisamos deixar para o framebuffer (61 kB) e
** demais buffers do emulador antes de copiar um ROM para a RAM. */
#define ROMS_RAM_MARGIN   (96 * 1024)

static const uint8_t    *s_map = NULL;      /* container mapeado na flash */
static ROMS_MMAP_HANDLE_T s_map_handle;
static uint32_t            s_map_size = 0;  /* tamanho da particao mapeada */
static uint32_t            s_data_off = 0;  /* inicio da area de dados */
static const roms_entry_t *s_index = NULL;  /* tabela de indices */
static int                s_count = 0;

static const uint8_t    *s_rom = NULL;      /* ROM selecionado */
static uint8_t          *s_rom_ram = NULL;  /* copia na RAM (se houver espaco) */
static char               s_name[ROMS_NAME_MAX + 1] = "";
static int                s_mapper = -1;
static int                s_system = ROMS_SYSTEM_NES;
static uint32_t           s_size = 0;

static void log_msg(const char *fmt, ...)
{
   va_list ap;
   char buf[160];

   va_start(ap, fmt);
   vsnprintf(buf, sizeof(buf), fmt, ap);
   va_end(ap);

   printf("[roms] %s\n", buf);
   fflush(stdout);
}

int romstore_init(void)
{
   const esp_partition_t *part;
   esp_err_t err;

   if (NULL != s_map)
      return 0;   /* ja inicializado */

   part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                   ESP_PARTITION_SUBTYPE_ANY,
                                   ROMS_LABEL);
   if (NULL == part)
   {
      log_msg("particao '%s' nao encontrada -- grave os ROMs com tools/flash_roms.sh", ROMS_LABEL);
      return -1;
   }

   if (part->size < sizeof(roms_header_t))
   {
      log_msg("particao '%s' pequena demais", ROMS_LABEL);
      return -1;
   }

   {
      roms_header_t hdr;

      /* Le apenas o cabecalho antes do mmap. Mapear a particao inteira
      ** (2,19 MB) ocupava MMU/flash sem necessidade: o container real tem
      ** apenas hdr.total bytes. */
      err = esp_partition_read(part, 0, &hdr, sizeof(hdr));
      if (ESP_OK != err)
      {
         log_msg("falha ao ler o cabecalho da particao '%s' (%s)",
                 ROMS_LABEL, esp_err_to_name(err));
         return -1;
      }

      if (0 != memcmp(hdr.magic, ROMS_MAGIC, 4))
      {
         log_msg("container invalido (magic) -- grave os ROMs com tools/flash_roms.sh");
         return -1;
      }

      if (ROMS_VERSION != hdr.version)
      {
         log_msg("versao do container %u (esperada %u)", hdr.version, ROMS_VERSION);
         return -1;
      }

      if (0 == hdr.count)
      {
         log_msg("nenhum ROM no container");
         return -1;
      }

      if (hdr.total < sizeof(roms_header_t) || hdr.total > part->size)
      {
         log_msg("tamanho do container invalido (%u, particao %u)",
                 (unsigned)hdr.total, (unsigned)part->size);
         return -1;
      }

      if (hdr.index_off < sizeof(roms_header_t) ||
          hdr.index_off > hdr.total ||
          (uint32_t)hdr.count * sizeof(roms_entry_t) > hdr.total - hdr.index_off)
      {
         log_msg("indice do container corrompido");
         return -1;
      }

      if (hdr.data_off < hdr.index_off || hdr.data_off > hdr.total)
      {
         log_msg("area de dados do container invalida");
         return -1;
      }

      err = esp_partition_mmap(part, 0, hdr.total, ROMS_MMAP_MODE,
                               (const void **)&s_map, &s_map_handle);
      if (ESP_OK != err || NULL == s_map)
      {
         log_msg("falha no mmap do container '%s' (%s)",
                 ROMS_LABEL, esp_err_to_name(err));
         s_map = NULL;
         return -1;
      }

      s_index = (const roms_entry_t *)(s_map + hdr.index_off);
      s_count = hdr.count;
      s_data_off = hdr.data_off;
      s_map_size = hdr.total;

      log_msg("%d ROM(s) na particao '%s' (container %u de %u bytes)",
              s_count, ROMS_LABEL, (unsigned)hdr.total, (unsigned)part->size);
   }

   return 0;
}

void romstore_free(void)
{
   if (NULL != s_rom_ram)
   {
      free(s_rom_ram);
      s_rom_ram = NULL;
   }
   s_rom = NULL;
   s_mapper = -1;
   s_system = ROMS_SYSTEM_NES;
   s_size = 0;
   s_name[0] = '\0';

   if (NULL != s_map)
   {
      ROMS_MUNMAP(s_map_handle);
      s_map = NULL;
   }
   s_index = NULL;
   s_count = 0;
   s_map_size = 0;
   s_data_off = 0;
}

void romstore_unload(void)
{
   /* Libera a copia em RAM do ROM, mas mantem o container mapeado para o
   ** menu continuar listando os jogos. Chamado ao voltar para o menu. */
   if (NULL != s_rom_ram)
   {
      free(s_rom_ram);
      s_rom_ram = NULL;
   }
   s_rom = NULL;
   s_mapper = -1;
   s_system = ROMS_SYSTEM_NES;
   s_size = 0;
   s_name[0] = '\0';
}

int romstore_count(void)
{
   return s_count;
}

const roms_entry_t *romstore_get(int index)
{
   if (NULL == s_index || index < 0 || index >= s_count)
      return NULL;

   return &s_index[index];
}

int romstore_select(int index)
{
   const roms_entry_t *e = romstore_get(index);

   if (NULL == e)
      return -1;

   /* Garante que a entrada do indice aponta para dentro do container
   ** mapeado (um indice corrompido nao pode virar leitura fora da flash). */
   if (0 == e->size ||
       e->offset < s_data_off ||
       e->offset > s_map_size ||
       e->size > s_map_size - e->offset)
   {
      log_msg("entrada %d do indice invalida (offset %u, tamanho %u)",
              index, (unsigned)e->offset, (unsigned)e->size);
      return -1;
   }

   if (NULL != s_rom_ram)
   {
      free(s_rom_ram);
      s_rom_ram = NULL;
   }

   /* O ponteiro pode estar apontando para a copia em RAM do jogo anterior;
   ** sem isto ele ficaria pendurado se o proximo ROM nao couber na RAM. */
   s_rom = NULL;

   /* O .nes esta mapeado na flash. Se couber na RAM com folga, copiamos:
      o emulador le a ROM o tempo todo e a RAM e bem mais rapida. */
   if (heap_caps_get_free_size(ROMS_RAM_CAPS) > (size_t)e->size + ROMS_RAM_MARGIN)
   {
      s_rom_ram = (uint8_t *)malloc(e->size);
      if (NULL != s_rom_ram)
      {
         memcpy(s_rom_ram, s_map + e->offset, e->size);
         s_rom = s_rom_ram;
         log_msg("'%s' carregado na RAM (%u bytes)", e->name, (unsigned)e->size);
      }
   }

   if (NULL == s_rom)
   {
      s_rom = s_map + e->offset;
      log_msg("'%s' mapeado na flash (%u bytes)", e->name, (unsigned)e->size);
   }

   strncpy(s_name, e->name, ROMS_NAME_MAX);
   s_name[ROMS_NAME_MAX] = '\0';
   s_mapper = e->mapper;
   s_system = (int)e->system;   /* 0=NES, 1=GB, 2=GBC */
   s_size = e->size;

   return 0;
}

const uint8_t *romstore_data(void)
{
   return s_rom;
}

const char *romstore_current_name(void)
{
   return s_name;
}

int romstore_current_mapper(void)
{
   return s_mapper;
}


int romstore_current_system(void)
{
   return s_system;
}

uint32_t romstore_current_size(void)
{
   return s_size;
}
