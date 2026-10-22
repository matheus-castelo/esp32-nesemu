/*
** romstore.h -- armazenamento dos ROMs .nes na flash (particao "roms")
**
** Os ROMs ficam num container binario dentro de uma particao da flash e sao
** acessados por mmap (endereco virtual fixo). Nenhum byte de ROM e copiado
** para a heap -- essencial neste ESP32, que nao tem PSRAM.
**
** Formato do container (little-endian):
**
**   struct roms_header {
**       char     magic[4];   // "NRMS"
**       uint16_t version;   // 1
**       uint16_t count;     // numero de ROMs
**       uint32_t index_off; // offset da tabela de indices
**       uint32_t data_off;  // offset do primeiro .nes
**       uint32_t total;     // tamanho total do container
**   };
**
**   struct roms_entry {
**       char     name[32];   // nome para o menu (preenchido com zeros)
**       uint32_t offset;    // offset absoluto do .nes no container
**       uint32_t size;      // tamanho do .nes em bytes
**       uint16_t mapper;    // mapper do iNES
**       uint8_t  flags;     // bit0 = bateria, bit1 = trainer
**       uint8_t  pad;
**   };
*/

#ifndef ESP32_NESEMU_ROMSTORE_H
#define ESP32_NESEMU_ROMSTORE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROMS_MAGIC      "NRMS"
#define ROMS_VERSION    1
#define ROMS_NAME_MAX   32
#define ROMS_LABEL      "roms"

#define ROMS_FLAG_BATTERY  0x01
#define ROMS_FLAG_TRAINER  0x02

typedef struct
{
   char     name[ROMS_NAME_MAX];
   uint32_t offset;
   uint32_t size;
   uint16_t mapper;
   uint8_t  flags;
   uint8_t  pad;
} __attribute__((packed)) roms_entry_t;

typedef struct
{
   char     magic[4];
   uint16_t version;
   uint16_t count;
   uint32_t index_off;
   uint32_t data_off;
   uint32_t total;
} __attribute__((packed)) roms_header_t;

/* Abre a particao e le o indice. Retorna 0 em caso de sucesso. */
int romstore_init(void);

/* Libera o mapeamento (so no fim do programa). */
void romstore_free(void);

/* Libera a copia em RAM do ROM atual, mantendo o indice/container mapeado.
** Use ao voltar ao menu para devolver a RAM ao Bluetooth/menu. */
void romstore_unload(void);

/* Numero de ROMs disponiveis. */
int romstore_count(void);

/* Entrada do indice (NULL se o indice for invalido). */
const roms_entry_t *romstore_get(int index);

/* Prepara o ROM para execucao: copia para a RAM se houver espaco, senao usa
** o ponteiro mapeado na flash. Retorna 0 em caso de sucesso. */
int romstore_select(int index);

/* Dados do ROM selecionado (pronto para o nofrendo). */
const uint8_t *romstore_data(void);

/* Nome do ROM selecionado. */
const char *romstore_current_name(void);

/* Mapper do ROM selecionado (-1 se nenhum). */
int romstore_current_mapper(void);

#ifdef __cplusplus
}
#endif

#endif /* ESP32_NESEMU_ROMSTORE_H */
