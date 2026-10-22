/*
** gb_emu.h -- frontend do emulador Game Boy / Game Boy Color
**
** Utiliza o Peanut-GB (fork tvecera@gbc-rtc-fix) como nucleo de emulacao.
** ROM lida diretamente via mmap da flash (sem copia para RAM).
** Sem audio (ENABLE_SOUND=0) ate adicionar hardware I2S.
**
** Chamado por main.cpp quando o usuario seleciona um jogo GB ou GBC.
** Retorna quando: L1+R1+Triangulo e' pressionado, ou o ROM falha ao carregar.
*/

#ifndef ESP32_NESEMU_GB_EMU_H
#define ESP32_NESEMU_GB_EMU_H

#ifdef __cplusplus
extern "C" {
#endif

/*
** Roda o jogo GB/GBC selecionado (romstore_current_system() == GB ou GBC).
** Bloqueia ate o jogador sair (L1 + R1 + Triangulo) ou o ROM falhar.
** Libera todos os recursos alocados antes de retornar.
*/
void gb_main(void);

#ifdef __cplusplus
}
#endif

#endif /* ESP32_NESEMU_GB_EMU_H */
