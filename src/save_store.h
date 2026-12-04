/*
** save_store.h -- armazenamento persistente de saves (flash hoje, SD depois)
**
** A ideia e' ter uma interface unica para o frontend (GB/GBC e NES) e trocar
** apenas o backend quando o cartao SD for adicionado. O backend padrao usa
** LittleFS na particao "saves" da flash interna.
**
** Formato do arquivo (little-endian):
**
**   struct save_header {
**       char     magic[4];       // "NSAV"
**       uint16_t version;        // 1
**       uint8_t  system;         // 0=NES, 1=GB, 2=GBC
**       uint8_t  flags;          // reservado (0)
**       uint32_t rom_size;       // tamanho da ROM de origem
**       uint32_t payload_size;   // tamanho do save (cart RAM / SRAM)
**       uint32_t payload_crc;    // CRC32 do payload
**       uint32_t rtc;            // reservado para RTC / timestamp
**   };
**
** O payload e' gravado logo depois do cabecalho, sem compressao.
*/

#ifndef ESP32_NESEMU_SAVE_STORE_H
#define ESP32_NESEMU_SAVE_STORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SAVE_STORE_KEY_MAX   40
#define SAVE_STORE_OK         0
#define SAVE_STORE_ERR       (-1)
#define SAVE_STORE_NOT_FOUND (-2)
#define SAVE_STORE_BAD_FILE  (-3)
#define SAVE_STORE_SIZE      (-4)
#define SAVE_STORE_NO_BACKEND (-5)

typedef struct save_backend_s
{
   const char *name;
   int  (*init)(void);
   int  (*write)(const char *key, const void *header, size_t header_len,
                 const void *payload, size_t payload_len);
   int  (*read)(const char *key, void *header, size_t header_len,
                void *payload, size_t max_payload, size_t *payload_len);
   int  (*exists)(const char *key);
   int  (*remove)(const char *key);
} save_backend_t;


/* Inicializa o armazenamento. Tenta o cartao SD primeiro; se ele nao estiver
** presente ou falhar, usa o LittleFS da particao "saves" da flash. */
int save_store_init(void);

/* Reavalia o meio de armazenamento (util para inserir o cartao depois do
** boot). Volta ao SD se ele estiver disponivel, senao mantem o LittleFS. */
int save_store_rescan(void);

/* Backend do cartao SD (definido em save_store_sd.cpp). */
const save_backend_t *save_store_sd_backend(void);

/* Informacoes do cartao SD. Retorna 1 se ele estiver montado, 0 caso
** contrario. total/used sao preenchidos em bytes quando nao forem NULL. */
int save_store_sd_info(uint64_t *total_bytes, uint64_t *used_bytes);

/* Indicativo de modulo SD presente, obtido pelas pull-ups das linhas MISO/CS
** quando o cartao nao responde. Retorna 1 = provavelmente presente,
** 0 = nao detectado e -1 = ainda nao testado. Nao substitui o cartao. */
int save_store_sd_module_hint(void);


int save_store_set_backend(const save_backend_t *backend);


const save_backend_t *save_store_get_backend(void);
const char *save_store_backend_name(void);


int save_store_make_key(const char *rom_name, uint32_t rom_size,
                        uint8_t system, char *out, size_t out_size);


int save_store_write(const char *key, uint8_t system, uint32_t rom_size,
                     const void *payload, size_t len);
int save_store_read(const char *key, uint8_t system, uint32_t rom_size,
                    void *payload, size_t max_len, size_t *out_len);

int save_store_exists(const char *key);
int save_store_remove(const char *key);

#ifdef __cplusplus
}
#endif

#endif
