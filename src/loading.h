/*
** loading.h -- tela simples de carregamento/gravacao
**
** Usada quando um jogo precisa ser copiado do cartao SD para a flash antes
** de executar. Desenha titulo, arquivo atual, barra de progresso e resultado.
*/

#ifndef ESP32_NESEMU_LOADING_H
#define ESP32_NESEMU_LOADING_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void loading_begin(const char *title);
void loading_status(const char *line1, const char *line2, uint16_t color);
void loading_progress(int percent, const char *line);
void loading_done(const char *line);
void loading_fail(const char *line1, const char *line2);

#ifdef __cplusplus
}
#endif

#endif /* ESP32_NESEMU_LOADING_H */
