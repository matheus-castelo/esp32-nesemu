/*
** menu.h -- menu de selecao dos ROMs gravados na flash
*/

#ifndef ESP32_NESEMU_MENU_H
#define ESP32_NESEMU_MENU_H

#ifdef __cplusplus
extern "C" {
#endif

/*
** Desenha o menu e fica esperando o jogador escolher um jogo.
** Devolve o indice do ROM escolhido, ou -1 se o menu foi cancelado.
*/
int menu_run(void);

#ifdef __cplusplus
}
#endif

#endif /* ESP32_NESEMU_MENU_H */
