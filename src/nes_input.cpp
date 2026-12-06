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
#include <esp_bt.h>
#include <esp_bt_device.h>
#include <esp_bt_main.h>

#include "nes_input.h"

static uint16_t s_current = 0;
static uint16_t s_previous = 0;
static uint16_t s_edges = 0;
static volatile uint16_t s_latched = 0;
static uint16_t s_cb_previous = 0;
static portMUX_TYPE s_latch_mux = portMUX_INITIALIZER_UNLOCKED;

static uint32_t s_hold_start = 0;
static uint32_t s_hold_next = 0;
static uint16_t s_hold_mask = 0;

#define MENU_REPEAT_DELAY    400
#define MENU_REPEAT_RATE     150

static uint16_t ps4_read_mask(void)
{
   uint16_t mask = 0;

   if (!PS4.isConnected())
      return 0;

   if (PS4.Up())       mask |= INP_UP;
   if (PS4.Down())     mask |= INP_DOWN;
   if (PS4.Left())     mask |= INP_LEFT;
   if (PS4.Right())    mask |= INP_RIGHT;

   if (PS4.Cross())    mask |= INP_A;

   if (PS4.Square())   mask |= INP_B | INP_SQUARE;
   if (PS4.Circle())   mask |= INP_B | INP_CIRCLE;

   if (PS4.Options() || PS4.Touchpad()) mask |= INP_START;

   if (PS4.Share())    mask |= INP_SELECT;

   if (PS4.L1())       mask |= INP_EXT_L1;
   if (PS4.R1())       mask |= INP_EXT_R1;
   if (PS4.Triangle()) mask |= INP_EXT_TRI;

   if (PS4.Triangle() && PS4.PSButton())
      mask |= INP_SOFT_RESET;
   else if (PS4.Triangle())
      mask |= INP_HARD_RESET;

   return mask;
}

static void ps4_on_event(void)
{
   uint16_t mask = ps4_read_mask();
   uint16_t edges = (uint16_t)(mask & ~s_cb_previous);

   if (0 != edges)
   {
      portENTER_CRITICAL(&s_latch_mux);
      s_latched |= edges;
      portEXIT_CRITICAL(&s_latch_mux);
   }

   s_cb_previous = mask;
}

static void ps4_on_connect(void)
{
   portENTER_CRITICAL(&s_latch_mux);
   s_cb_previous = 0;
   s_latched = 0;
   portEXIT_CRITICAL(&s_latch_mux);
   printf("input: PS4 conectado\n");
}

static void ps4_on_disconnect(void)
{
   printf("input: PS4 desconectado\n");
}

static bool bt_classic_init(void)
{
   esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
   esp_err_t err;

   cfg.mode = ESP_BT_MODE_CLASSIC_BT;

   /* So usamos Classic BT: devolve a memoria reservada para o BLE. */
   err = esp_bt_controller_mem_release(ESP_BT_MODE_BLE);
   printf("input: mem_release(BLE) = %s (heap %u)\n",
          esp_err_to_name(err),
          (unsigned)esp_get_free_heap_size());

   if (ESP_BT_CONTROLLER_STATUS_IDLE == esp_bt_controller_get_status())
   {
      err = esp_bt_controller_init(&cfg);
      if (ESP_OK != err)
      {
         printf("input: esp_bt_controller_init falhou (%s)\n", esp_err_to_name(err));
         return false;
      }
   }

   if (ESP_BT_CONTROLLER_STATUS_INITED == esp_bt_controller_get_status())
   {
      err = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT);
      if (ESP_OK != err)
      {
         printf("input: esp_bt_controller_enable falhou (%s)\n", esp_err_to_name(err));
         return false;
      }
   }


   if (ESP_BLUEDROID_STATUS_UNINITIALIZED == esp_bluedroid_get_status())
   {
      err = esp_bluedroid_init();
      if (ESP_OK != err)
      {
         printf("input: esp_bluedroid_init falhou (%s)\n", esp_err_to_name(err));
         return false;
      }
   }

   if (ESP_BLUEDROID_STATUS_ENABLED != esp_bluedroid_get_status())
   {
      err = esp_bluedroid_enable();
      if (ESP_OK != err)
      {
         printf("input: esp_bluedroid_enable falhou (%s)\n", esp_err_to_name(err));
         return false;
      }
   }

   return true;
}

void nes_input_init(void)
{
   bool ok;

   PS4.attach(ps4_on_event);
   PS4.attachOnConnect(ps4_on_connect);
   PS4.attachOnDisconnect(ps4_on_disconnect);

   if (!bt_classic_init())
      printf("input: falha ao iniciar Bluetooth Classico\n");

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

int nes_input_ps_pressed(void)
{
   return (PS4.isConnected() && PS4.PSButton()) ? 1 : 0;
}

uint16_t nes_input_poll(void)
{
   uint16_t mask;
   uint16_t latched;

   s_previous = s_current;

   if (!PS4.isConnected())
   {
      s_current = 0;
      s_edges = 0;
      s_latched = 0;
      return 0;
   }

   mask = ps4_read_mask();

   portENTER_CRITICAL(&s_latch_mux);
   latched = s_latched;
   s_latched = 0;
   portEXIT_CRITICAL(&s_latch_mux);

   s_current = mask;
   s_edges = (uint16_t)((mask & ~s_previous) | latched);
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
