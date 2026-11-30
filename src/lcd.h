/*
** lcd.h -- display ST7789 240x240 (wrapper C sobre TFT_eSPI)
**
** Espaco de nomes: o nucleo do emulador e C puro, entao esta camada expoe
** uma API C para poder ser chamada tanto de .c quanto de .cpp.
*/

#ifndef ESP32_NESEMU_LCD_H
#define ESP32_NESEMU_LCD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LCD_WIDTH        240
#define LCD_HEIGHT       240

/* Cores RGB565 */
#define LCD_COLOR_BLACK    0x0000
#define LCD_COLOR_WHITE    0xFFFF
#define LCD_COLOR_RED      0xF800
#define LCD_COLOR_GREEN    0x07E0
#define LCD_COLOR_BLUE     0x001F
#define LCD_COLOR_YELLOW   0xFFE0
#define LCD_COLOR_CYAN     0x07FF
#define LCD_COLOR_MAGENTA  0xF81F
#define LCD_COLOR_GRAY     0x8410
#define LCD_COLOR_DARK     0x18E3
#define LCD_COLOR_ORANGE   0xFD20

/* Inicializa o display (rotacao 0, igual aos projetos funcionais deste
** hardware) e aloca os buffers de staging */
void lcd_init(void);

/* Diagnostico de hardware (nao altera a pinagem):
** - rotacao 0 e' a usada pelos projetos funcionais deste ST7789 240x240.
** - os comandos seriais do menu ('r', 'b', 'c', 't') chamam estas funcoes. */
void    lcd_set_rotation(uint8_t rotation);
uint8_t lcd_get_rotation(void);
void    lcd_set_backlight(int on);
int     lcd_get_backlight(void);

/* Padrao de barras de cor + texto, para confirmar que o controlador
** recebe comandos e dados (e nao apenas que o SPI do ESP32 esta rapido). */
void lcd_test_pattern(void);

/* Limpa a tela inteira */
void lcd_clear(uint16_t color);

/* Preenche um retangulo (coordenadas da tela, 0 = topo/esquerda) */
void lcd_fill_rect(int x, int y, int w, int h, uint16_t color);

/* Contorno de retangulo */
void lcd_draw_rect(int x, int y, int w, int h, uint16_t color);

/* Texto na posicao (x, y). fonte 1 = GLCD 6x8, fonte 2 = 8x16 */
void lcd_set_font(uint8_t font);
void lcd_text(int x, int y, const char *s, uint16_t fg, uint16_t bg);
void lcd_text_center(int y, const char *s, uint16_t fg, uint16_t bg);
int  lcd_text_width(const char *s);

/* Converte 8:8:8 para RGB565 */
uint16_t lcd_rgb565(uint8_t r, uint8_t g, uint8_t b);

/*
** Envia um frame do NES para o display.
**
**   pixels  : buffer indexado (1 byte por pixel) do nofrendo
**   width   : largura visivel da imagem (256 no NES)
**   pitch   : bytes entre linhas (256 sem padding, 264 com overdraw)
**   height  : numero de linhas validas
**   palette : 256 entradas RGB565 (indice do pixel -> cor)
**
** A imagem NES e 256x240 e o painel e 240x240: cortamos 8 pixels de cada
** lado (centro preservado) e mantemos a altura inteira. O pitch pode ser
** maior que a largura por causa do overdraw do framebuffer; o corte usa a
** largura visivel, nunca o pitch.
**
** A conversao para RGB565 e feita aqui (thread do emulador) e o envio pelo
** SPI e feito pela task de display (outro core) -- ver lcd_display_start().
*/
void lcd_push_nes_frame(const uint8_t *pixels, int width, int pitch, int height,
                        const uint16_t *palette);

/*
** Envia um frame do Game Boy para o display.
**
**   pixels  : buffer indexado (1 byte por pixel) do Peanut-GB
**              DMG: shade (bits 0-1) + camada (bits 4-5)
**              GBC: indice de paleta 0-63 (BG 0-31, OBJ 32-63)
**   width   : largura visivel (160 para GB/GBC)
**   height  : numero de linhas (144 para GB/GBC)
**   palette : 64 entradas RGB565 (indice -> cor)
**
** A imagem GB e' 160x144 e o painel e' 240x240: centralizamos em
** x=40, y=48 (borda de 40px nos lados, 48px em cima/baixo).
** As bordas sao limpas (preto) uma vez por sessao de jogo.
**
** A conversao RGB565 e' feita no core do emulador (core 1) e o envio
** SPI na task de display (core 0) -- mesmo mecanismo do NES.
*/
void lcd_push_gb_frame(const uint8_t *pixels, int width, int height,
                       const uint16_t *palette);

/*
** Limpa as bordas ao redor da imagem 160x144 do GB (chamado uma vez ao
** iniciar o jogo GB para apagar os artefatos do menu).
*/
void lcd_clear_gb_borders(void);

/* ------------------------------------------------------------------ */
/* Paralelismo de video                                                */
/* ------------------------------------------------------------------ */

/*
** Cria a task de display (fixada no core 0) que envia os blocos RGB565
** pelo SPI. A thread do emulador (core 1) converte o quadro e enfileira os
** blocos; assim o SPI trabalha em paralelo com a emulacao.
*/
void lcd_display_start(void);

/* Encerra a task de display e descarta blocos pendentes. */
void lcd_display_stop(void);

/* Espera ate que todos os blocos enfileirados tenham sido enviados. */
void lcd_display_wait_idle(void);

/* Numero de blocos ainda nao enviados. */
int lcd_display_pending(void);

/* Diagnostico: slots do anel realmente alocados, DMA ativo e stack livre
** (high-water mark) da task de display. Nao sao chamados por frame. */
int      lcd_display_slots(void);
int      lcd_display_dma(void);
uint32_t lcd_display_stack_free(void);

/* Texto do HUD (ex.: "58FPS") desenhado por cima do quadro, no fim do frame.
** Desligado por padrao (LCD_SHOW_HUD=0) para nao usar SPI todo frame. */
void lcd_set_hud(const char *text);

/* Mede a taxa efetiva do SPI (usado para validar a frequencia do barramento). */
void lcd_benchmark(void);

#ifdef __cplusplus
}
#endif

#endif /* ESP32_NESEMU_LCD_H */
