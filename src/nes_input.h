/*
** nes_input.h -- controle PS4 (Bluetooth) traduzido para botoes do NES
*/

#ifndef ESP32_NESEMU_NES_INPUT_H
#define ESP32_NESEMU_NES_INPUT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
** Mascara de botoes -- disposicao do nofrendo (event.h / nesinput.h).
** A ordem dos bits e' fixa: bit 0 = select, bit 3 = start, bits 4-7 = dpad,
** bit 12 = soft reset, bit 13 = A, bit 14 = B, bit 15 = hard reset.
*/
#define INP_SELECT     0x0001
#define INP_START      0x0008
#define INP_UP         0x0010
#define INP_RIGHT      0x0020
#define INP_DOWN       0x0040
#define INP_LEFT       0x0080
#define INP_SOFT_RESET 0x1000
#define INP_A          0x2000
#define INP_B          0x4000
#define INP_HARD_RESET 0x8000

/* Botoes extras do DS4, usados so pela aplicacao (nao pelo nofrendo) */
#define INP_EXT_L1     0x0100
#define INP_EXT_R1     0x0200
#define INP_EXT_TRI    0x0400

/* Liga o Bluetooth e comeca a procurar o controle. */
void nes_input_init(void);

/* 1 se o controle esta conectado. */
int nes_input_connected(void);

/* Mascara de botoes do instante (0 se o controle nao estiver conectado). */
uint16_t nes_input_poll(void);

/*
** Navegacao no menu, com repeticao de tecla.
** `buttons` deve ser a mascara devolvida por nes_input_poll() no mesmo
** instante (o menu faz uma unica leitura por iteracao).
** Devolve -1 (cima), +1 (baixo) ou 0 (nada).
*/
int nes_input_menu_move(uint16_t buttons);

/*
** 1 na transicao de "solto" para "pressionado" do botao indicado.
** Usa as bordas calculadas pela ultima chamada a nes_input_poll().
*/
int nes_input_menu_pressed(uint16_t mask);

#ifdef __cplusplus
}
#endif

#endif /* ESP32_NESEMU_NES_INPUT_H */
