/*
** emu_arena.h -- arena unica de buffers grandes (framebuffer NES, VRAM/SRAM
** e estruturas do Game Boy), reservada antes do Bluetooth para evitar
** fragmentacao do heap do ESP32.
*/

#ifndef EMU_ARENA_H
#define EMU_ARENA_H

#include <stddef.h>

#define EMU_ARENA_SIZE 74240u
#define EMU_ARENA_NES_FB 66000u

#ifdef __cplusplus
extern "C" {
#endif

void  emu_arena_reset(size_t reserved_prefix);
void *emu_arena_alloc(size_t size);
int   emu_arena_owns(const void *ptr);

#ifdef __cplusplus
}
#endif

#endif
