/*
** nes_input.h -- controle PS4 (Bluetooth) traduzido para botoes do NES
*/

#ifndef ESP32_NESEMU_NES_INPUT_H
#define ESP32_NESEMU_NES_INPUT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define INP_SELECT     0x0001
#define INP_SQUARE     0x0002
#define INP_CIRCLE     0x0004
#define INP_START      0x0008
#define INP_UP         0x0010
#define INP_RIGHT      0x0020
#define INP_DOWN       0x0040
#define INP_LEFT       0x0080
#define INP_SOFT_RESET 0x1000
#define INP_A          0x2000
#define INP_B          0x4000
#define INP_HARD_RESET 0x8000

#define INP_EXT_L1     0x0100
#define INP_EXT_R1     0x0200
#define INP_EXT_TRI    0x0400

void nes_input_init(void);

int nes_input_connected(void);

int nes_input_ps_pressed(void);

uint16_t nes_input_poll(void);

int nes_input_menu_move(uint16_t buttons);

int nes_input_menu_pressed(uint16_t mask);

#ifdef __cplusplus
}
#endif

#endif
