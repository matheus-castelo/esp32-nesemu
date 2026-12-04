/*
** rom_import.h -- copia um ROM do cartao SD para a particao "roms" da flash
**
** A flash interna e' o unico lugar onde o emulador consegue ler a ROM em
** velocidade boa sem PSRAM. A importacao substitui o container atual por um
** container de um unico jogo; o jogo anterior continua no cartao SD.
*/

#ifndef ESP32_NESEMU_ROM_IMPORT_H
#define ESP32_NESEMU_ROM_IMPORT_H

#include "sd_roms.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Retorna 0 em caso de sucesso; negativo em caso de erro. Desenha a tela de
** loading/progresso e mede a velocidade no log serial. */
int rom_import_sd_entry(const sd_rom_entry_t *entry);

#ifdef __cplusplus
}
#endif

#endif /* ESP32_NESEMU_ROM_IMPORT_H */
