/*
** nes_input.cpp -- PS4 (Bluetooth) -> botoes do NES
**
** Mapeamento adotado:
**   D-pad          -> direcional
**   X  (Cross)    -> A
**   O  (Circle)   -> B
**   Options       -> Start
**   Share         -> Select
**   Triangulo     -> hard reset
**   PS + Triangulo-> soft reset
**   L1 + R1 + Triangulo -> volta ao menu
**
** Para parear: por padrao o ESP32 usa o proprio MAC (o controle precisa
** estar pareado com ele -- use sixaxispairer). Se voce preferir spoofar o
** MAC do console PS4, defina NESEMU_PS4_MAC="aa:bb:cc:dd:ee:ff" no
** platformio.ini.
*/

#include <Arduino.h>
#include <PS4Controller.h>
#include <esp_bt_device.h>

#include "nes_input.h"

static uint16_t s_current = 0;   /* mascara atual */
static uint16_t s_previous = 0;  /* mascara da leitura anterior */
static uint16_t s_edges = 0;     /* botoes que acabaram de ser pressionados */

/* Repeticao de tecla no menu */
static uint32_t s_hold_start = 0;
static uint32_t s_hold_next = 0;
static uint16_t s_hold_mask = 0;

#define MENU_REPEAT_DELAY    400   /* ms ate comecar a repetir */
#define MENU_REPEAT_RATE     150   /* ms entre repeticoes */

static void ps4_on_connect(void)
{
   printf("input: PS4 conectado\n");
}

static void ps4_on_disconnect(void)
{
   printf("input: PS4 desconectado\n");
}

void nes_input_init(void)
{
   bool ok;

   PS4.attachOnConnect(ps4_on_connect);
   PS4.attachOnDisconnect(ps4_on_disconnect);

#ifdef NESEMU_PS4_MAC
   ok = PS4.begin(NESEMU_PS4_MAC);
#else
   ok = PS4.begin();
#endif

   if (!ok)
   {
      printf("input: falha ao iniciar o Bluetooth do PS4\n");
      return;
   }

   {
      const uint8_t *mac = esp_bt_dev_get_address();

      if (NULL != mac)
      {
         printf("input: Bluetooth MAC %02X:%02X:%02X:%02X:%02X:%02X\n",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
         printf("input: pareie o DS4 com esse MAC (sixaxispairer)\n");
      }
   }
}

int nes_input_connected(void)
{
   return PS4.isConnected() ? 1 : 0;
}

uint16_t nes_input_poll(void)
{
   uint16_t mask = 0;

   s_previous = s_current;

   if (!PS4.isConnected())
   {
      s_current = 0;
      s_edges = 0;
      return 0;
   }

   /* D-pad */
   if (PS4.Up())       mask |= INP_UP;
   if (PS4.Down())     mask |= INP_DOWN;
   if (PS4.Left())     mask |= INP_LEFT;
   if (PS4.Right())    mask |= INP_RIGHT;

   /* A (Confirmar / Interagir / Pular): Cross (X) */
   if (PS4.Cross())    mask |= INP_A;

   /* B (Cancelar / Correr / Voltar): Square ([]) ou Circle (O) */
   if (PS4.Square() || PS4.Circle()) mask |= INP_B;

   /* Start (Menu / Pausa): Options ou clique no Touchpad */
   if (PS4.Options() || PS4.Touchpad()) mask |= INP_START;

   /* Select (Organizar / Selecionar): Share */
   if (PS4.Share())    mask |= INP_SELECT;

   /* botoes extras (usados pela aplicacao) */
   if (PS4.L1())       mask |= INP_EXT_L1;
   if (PS4.R1())       mask |= INP_EXT_R1;
   if (PS4.Triangle()) mask |= INP_EXT_TRI;

   if (PS4.Triangle() && PS4.PSButton())
      mask |= INP_SOFT_RESET;
   else if (PS4.Triangle())
      mask |= INP_HARD_RESET;

   s_current = mask;
   s_edges = (uint16_t)(mask & ~s_previous);
   return mask;
}

int nes_input_menu_pressed(uint16_t mask)
{
   return (s_edges & mask) ? 1 : 0;
}

int nes_input_menu_move(uint16_t now)
{
   uint16_t dir = now & (INP_UP | INP_DOWN);
   uint32_t now_ms = millis();
   int result = 0;

   if (0 == dir)
   {
      s_hold_mask = 0;
      return 0;
   }

   if (dir != s_hold_mask)
   {
      /* novo aperto: dispara imediatamente */
      s_hold_mask = dir;
      s_hold_start = now_ms;
      s_hold_next = now_ms + MENU_REPEAT_DELAY;
      result = (dir & INP_UP) ? -1 : +1;
   }
   else if (now_ms >= s_hold_next)
   {
      s_hold_next = now_ms + MENU_REPEAT_RATE;
      result = (dir & INP_UP) ? -1 : +1;
   }

   return result;
}
