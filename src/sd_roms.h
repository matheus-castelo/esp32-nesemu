/*
** sd_roms.h -- lista os ROMs .nes/.gb/.gbc encontrados no cartao SD
**
** O firmware nao executa um ROM direto do cartao (sem PSRAM isso exigiria
** paginacao/cache). A lista serve para o menu mostrar o que esta no cartao
** com a etiqueta [SD] e permitir importar o jogo para a flash.
*/

#ifndef ESP32_NESEMU_SD_ROMS_H
#define ESP32_NESEMU_SD_ROMS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SD_ROM_NAME_MAX  32
#define SD_ROM_PATH_MAX  80
#define SD_ROMS_MAX      32

typedef struct
{
   char     name[SD_ROM_NAME_MAX];
   char     path[SD_ROM_PATH_MAX];
   uint32_t size;
   uint16_t mapper;
   uint8_t  flags;
   uint8_t  system;
} sd_rom_entry_t;

int sd_roms_scan(void);

int sd_roms_count(void);
const sd_rom_entry_t *sd_roms_get(int index);

#ifdef __cplusplus
}
#endif

#endif
