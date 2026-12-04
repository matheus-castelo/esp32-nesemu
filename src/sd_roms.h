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
#define SD_ROM_PATH_MAX  96
#define SD_ROMS_MAX      16

typedef struct
{
   char     name[SD_ROM_NAME_MAX];
   char     path[SD_ROM_PATH_MAX];
   uint32_t size;
   uint16_t mapper;
   uint8_t  flags;
   uint8_t  system;   /* ROMS_SYSTEM_NES, _GB ou _GBC */
} sd_rom_entry_t;

/* Le /roms (ou a raiz) do cartao. Tenta montar o SD se ainda nao estiver
** montado. Retorna o numero de ROMs validos encontrados. */
int sd_roms_scan(void);

int sd_roms_count(void);
const sd_rom_entry_t *sd_roms_get(int index);

#ifdef __cplusplus
}
#endif

#endif /* ESP32_NESEMU_SD_ROMS_H */
