ESP32-NESEMU
============

Emulador de NES, Game Boy (DMG) e Game Boy Color (GBC) para ESP32-D0WD sem
PSRAM. O vídeo usa um ST7789 240x240 por SPI e o controle é um DualShock 4
via Bluetooth.

Estado atual
------------

* NES via Nofrendo, com ROMs mapeadas por ``mmap`` na partição ``roms``.
* Game Boy e Game Boy Color via Peanut-GB, no mesmo firmware.
* Game Boy/GBC em 160x144 nativo (1:1), centralizado no painel 240x240.
  As bordas ficam pretas; isso reduz a banda SPI de ~23 ms para ~9 ms por
  quadro a 40 MHz.
* Sem áudio nesta versão (``ENABLE_SOUND=0``).
* Saves em LittleFS na partição ``saves`` (128 KB) para NES e para cart RAM
  de GB/GBC de até 8 KB. Jogos com cart RAM de 32 KB rodam, mas não salvam,
  porque a RAM interna não comporta o núcleo CGB + framebuffer + 32 KB com
  Bluetooth ativo.
* MicroSD e áudio I2S ficam para uma fase posterior; o hardware atual não
  tem esses módulos.

Desempenho medido
-----------------

Com SPI a 40 MHz e vídeo 160x144 nativo:

* GBC ``cgb-acid2``: **55,7 FPS**, heap em jogo de 23.668 B.
* GB ``Pokémon Red``: **55,8 FPS**, heap em jogo de 23.684 B.
* NES ``Megaman III``: **25 FPS**, heap de 14.548 B após ``vid_setmode``.

O NES mantém o comportamento anterior; no GB/GBC o limite agora é o núcleo de
emulação, não a transferência SPI.

Hardware
--------

Display ST7789 240x240 (SPI):

    =====  =====
    Sinal  GPIO
    =====  =====
    MOSI   23
    SCLK   18
    CS     GND (usa-se ``TFT_CS=-1``)
    DC     2
    RST    4
    BL     5
    =====  =====

O pino CS do display não é controlado por GPIO. Por isso, um cartão SD
futuro deve usar um barramento HSPI separado, com pinos livres (por exemplo,
SCLK 27, MOSI 13, MISO 14 e CS 21), nunca 23/18/2/4/5.

Controle DualShock 4 (Bluetooth):

* D-pad: direcional.
* Cross: A; Circle/Quadrado: B.
* Options: Start; Share: Select.
* L1 + R1 + Triângulo (mantidos por 30 frames): volta ao menu.

ROMs e partições
----------------

A tabela ``partitions.csv`` reserva:

    ==========  ==========  ===============================================
    Partição    Tamanho     Uso
    ==========  ==========  ===============================================
    factory     1,625 MB    firmware
    saves       128 KB      LittleFS (saves de NES/GB/GBC)
    roms        2,19 MB     container de ROMs via ``mmap``
    ==========  ==========  ===============================================

O container aceita ``.nes``, ``.gb`` e ``.gbc``. O menu mostra ``[GB]`` e
``[GBC]`` para diferenciar os sistemas.

Compilação e gravação
---------------------

Requisitos: PlatformIO com o framework Arduino-ESP32 2.0.x.

.. code-block:: sh

   pio run
   python3 tools/pack_roms.py roms/ -o build/roms.bin
   pio run -t upload

O upload grava o firmware, a tabela de partições e, pelo hook
``tools/upload_roms.py``, o container ``build/roms.bin`` na partição
``roms``. Para pular a gravação das ROMs:

.. code-block:: sh

   NESEMU_SKIP_ROM_FLASH=1 pio run -t upload

A porta serial padrão é ``/dev/ttyUSB0`` (ajuste ``upload_port`` no
``platformio.ini`` se necessário).

Saves
-----

* Backend atual: LittleFS na partição ``saves``.
* Formato: cabeçalho ``NSAV`` com versão, sistema, tamanho da ROM, tamanho do
  payload, CRC32 e campo RTC reservado.
* A gravação é feita em arquivo temporário seguida de ``rename`` para reduzir
  o risco de corrupção.
* NES: SRAM de bateria é carregada ao abrir o jogo, salva a cada 2 minutos e
  ao sair.
* GB/GBC: cart RAM é carregada ao abrir, salva a cada 2 minutos se o jogo
  escreveu nela e ao sair com L1 + R1 + Triângulo.
* Teste em hardware: SRAM NES de 8 KB gravada ao sair, recuperada após reset
  e regravada. O teste revelou que o LittleFS exige caminho absoluto; a chave
  passou a ser ``/s<hash>.sav``.
* Limite conhecido: cart RAM de 32 KB não é alocada sem PSRAM; o jogo roda
  sem persistência.

Estrutura do repositório
------------------------

* ``src/main.cpp``: inicialização, menu e despacho NES/GB/GBC.
* ``src/menu.cpp``: lista de ROMs e navegação.
* ``src/romstore.c``: container e ``mmap`` da flash.
* ``src/gb_emu.cpp``: frontend Peanut-GB, paletas, input e saves.
* ``src/lcd.cpp`` / ``src/lcd.h``: display, DMA e envio dos quadros.
* ``src/save_store.cpp`` / ``.h``: backend de saves.
* ``lib/nofrendo``: núcleo NES.
* ``lib/peanut-gb``: núcleo Game Boy/GBC.

Branches
--------

* ``main`` / ``nes-baseline``: baseline estável apenas com NES.
* ``feature/peanut-gb-gbc``: versão com NES + Game Boy + Game Boy Color,
  saves e display GB nativo.

Licença
-------

O código original deste repositório é Copyright (C) 2016 Espressif Systems,
licenciado sob Apache License 2.0 (veja ``LICENSE``). O Nofrendo é
Copyright (c) 1998-2000 Matthew Conte e é distribuído sob GPLv2. O
Peanut-GB é distribuído sob licença MIT.
