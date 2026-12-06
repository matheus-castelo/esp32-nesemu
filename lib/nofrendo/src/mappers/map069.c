/*
** Nofrendo (c) 1998-2000 Matthew Conte (matt@conte.com)
**
** map069.c -- mapper 69 (Sunsoft FME-7 / 5A / 5B)
**
** Portado do fork nwagyu/nofrendo. Banco de PRG em $6000 usa SRAM quando o
** bit 6 do parametro esta ligado; os demais bancos sao ROM de 8 kB.
*/

#include <noftypes.h>
#include <nes_mmc.h>
#include <nes.h>
#include <nes_ppu.h>
#include <log.h>

static struct
{
   int counter;
   bool ctr_enabled;
   bool enabled;
   int lastcmd;
} irq;

static void map69_write(uint32 address, uint8 value)
{
   if ((address & 0xE000) == 0x8000)
   {
      irq.lastcmd = value & 0x0F;
   }
   else if ((address & 0xE000) == 0xA000)
   {
      int cmd = irq.lastcmd;

      if (cmd <= 7)
      {
         mmc_bankvrom(1, 0x0400 * cmd, value);
      }
      else if (8 == cmd)
      {
         if (value & 0x40)
            mmc_bankram(8, 0x6000, value & 0x3F);
         else
            mmc_bankrom(8, 0x6000, value & 0x3F);
      }
      else if (cmd >= 9 && cmd <= 0x0B)
      {
         mmc_bankrom(8, 0x8000 + 0x2000 * (cmd - 9), value & 0x3F);
      }
      else if (0x0C == cmd)
      {
         value &= 3;

         if (0 == value)
            ppu_mirror(0, 1, 0, 1);
         else if (1 == value)
            ppu_mirror(0, 0, 1, 1);
         else if (2 == value)
            ppu_mirror(0, 0, 0, 0);
         else
            ppu_mirror(1, 1, 1, 1);
      }
      else if (0x0D == cmd)
      {
         irq.enabled = (value & 1) ? true : false;
         irq.ctr_enabled = (value & 0x80) ? true : false;
      }
      else if (0x0E == cmd)
      {
         irq.counter = (irq.counter & 0xFF00) | value;
      }
      else if (0x0F == cmd)
      {
         irq.counter = (irq.counter & 0x00FF) | (value << 8);
      }
   }
}

static void map69_hblank(int vblank)
{
   UNUSED(vblank);

   if (irq.ctr_enabled)
   {
      irq.counter -= 113;

      if (irq.counter < 0)
      {
         if (irq.enabled)
            nes_irq();

         irq.counter += 0x10000;
      }
   }
}

static map_memwrite map69_memwrite[] =
{
   { 0x8000, 0xFFFF, map69_write },
   {     -1,     -1, NULL }
};

static void map69_init(void)
{
   mmc_bankrom(8, 0x6000, 0);
   mmc_bankrom(8, 0x8000, 1);
   mmc_bankrom(8, 0xA000, 2);
   mmc_bankrom(8, 0xC000, MMC_LASTBANK);
   mmc_bankrom(8, 0xE000, MMC_LASTBANK);
   mmc_bankvrom(8, 0x0000, 0);

   irq.counter = 0;
   irq.enabled = false;
   irq.ctr_enabled = false;
   irq.lastcmd = 0;
}

mapintf_t map69_intf =
{
   69,
   "Sunsoft FME-7",
   map69_init,
   NULL,
   map69_hblank,
   NULL,
   NULL,
   NULL,
   map69_memwrite,
   NULL
};
