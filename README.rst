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
* Saves no cartão MicroSD (pasta ``/saves``) quando ele está presente;
  sem cartão, o firmware cai automaticamente para o LittleFS da partição
  ``saves`` (128 KB). O formato ``NSAV`` é o mesmo nos dois meios.
* Cart RAM de GB/GBC de até 8 KB é persistida. Jogos com 32 KB rodam, mas
  não salvam, porque a RAM interna não comporta o núcleo CGB + framebuffer
  + 32 KB com Bluetooth ativo. O SD não resolve essa limitação de RAM.
* As ROMs continuam na partição ``roms`` da flash (``mmap``); o SD é usado
  para saves nesta versão, não para carregar ROMs.
* Áudio I2S fica para uma fase posterior.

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

O pino CS do display não é controlado por GPIO. Por isso, o cartão SD usa um
barramento **HSPI separado** do display (VSPI), nunca os pinos 23/18/2/4/5:

    =====  =====
    Sinal  GPIO
    =====  =====
    SCLK   21 (D21)
    MOSI   22 (D22)
    MISO   19 (D19)
    CS     17 (Tx2)
    =====  =====

Os pinos 1/3 (Tx0/Rx0) não são usados porque pertencem à UART0 do USB, a
mesma usada para gravar e para o monitor serial. O GPIO16 (Rx2) fica livre.

Use preferencialmente um módulo MicroSD **3,3 V nativo** (ou alimente o VCC
em 5 V/VIN, se o módulo tiver regulador). GND comum, fios curtos e um
capacitor de 100 µF na alimentação ajudam na estabilidade. O SPI do SD começa
em 20 MHz; ``SD_FREQ`` no ``platformio.ini`` pode ser ajustado.

A pinagem é configurável em ``platformio.ini``: ``SD_SCLK``, ``SD_MOSI``,
``SD_MISO`` e ``SD_CS``.

O cartão deve estar formatado em **FAT32**; a biblioteca ``SD`` do core
Arduino-ESP32 2.0.x não monta exFAT/SDXC. Cartões de 8 a 32 GB em FAT32 são
a opção mais compatível.

Nesta montagem o módulo é alimentado pelo **trilho de 3,3 V** e o pino ``5``
fica sem ligar. Isso funciona bem em módulos 3,3 V nativos ou que aceitam
3,3 V na entrada. Se o módulo tiver regulador e exigir 5 V, a alternativa é
alimentar pelo **5 V/VIN** e deixar o pino ``3.3`` como saída, sem ligar os
dois ao mesmo tempo. Antes de conectar os sinais, confirme com um multímetro
que MISO/MOSI/SCK/CS ficam em ~3,3 V; se ficarem em 5 V, use um conversor de
nível. Os dois pinos GND do módulo são equivalentes: basta um GND comum com o
ESP32.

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

Menu, flash e cartão SD
-----------------------

O menu separa claramente a origem dos jogos:

* ``Jogos na flash do ESP32``: lista o container da partição ``roms``. Cada
  linha termina com ``[ESP32]``.
* ``Jogos no cartão SD``: lista os arquivos ``.nes``/``.gb``/``.gbc``
  encontrados em ``/roms`` (ou na raiz do cartão). Cada linha termina com
  ``[SD]``.

Use **L1/R1** no controle (ou a tecla ``d`` na serial) para alternar a fonte.
A linha de status mostra:

* ``Modulo SD OK, sem cartao`` em amarelo quando o módulo está conectado e
  alimentado, mas ainda não há cartão;
* ``Sem cartao SD (modulo ausente?)`` em vermelho quando o módulo não dá sinal;
* ``SD: 14.9 GB (12.3 GB livres)`` em verde quando o cartão está montado.

O cartão e o módulo são verificados automaticamente a cada 2 segundos. Se você
ligar a placa sem o cartão e inseri-lo depois, não precisa apertar nada: a tela
atualiza sozinha assim que o SD for reconhecido. A tecla ``s`` na serial apenas
força uma verificação imediata.

Escolher um jogo da lista ``[SD]`` **copia o arquivo para a flash** antes de
executar, porque o emulador precisa ler a ROM em alta velocidade e este ESP32
não tem PSRAM. Uma tela de loading mostra o progresso e o tempo/velocidade
reais aparecem no log serial (``[import] ... kB/s``). A importação substitui o
container atual da flash por um container de um único jogo; o arquivo original
continua no cartão. Para voltar a ter vários jogos na flash, regrave o
container pelo PC (``tools/pack_roms.py`` + ``tools/flash_roms.sh``).

A pasta ``copy/`` na raiz do projeto (ignorada pelo Git) contém os ROMs atuais
para copiar ao cartão. Coloque os arquivos em ``/roms`` ou na raiz; o cartão
deve estar em FAT32.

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

* Backend preferido: cartão MicroSD, na pasta ``/saves``.
* Fallback automático: se o cartão não estiver presente ou falhar na
  montagem, usa o LittleFS da partição ``saves`` (128 KB da flash).
* Formato: cabeçalho ``NSAV`` com versão, sistema, tamanho da ROM, tamanho do
  payload, CRC32 e campo RTC reservado.
* A gravação é feita em arquivo temporário seguida de ``rename`` para reduzir
  o risco de corrupção, tanto no SD quanto na flash.
* O menu mostra ``Saves: cartao SD`` ou ``Saves: flash``, além do estado e do
  tamanho do cartão. O SD é reavaliado automaticamente a cada 2 segundos, então
  inserir o cartão depois do boot não exige reiniciar a placa nem apertar nada.
* Saves antigos que ficaram no LittleFS **não são copiados automaticamente**
  para o SD. Se precisar mantê-los, remova o cartão ao abrir o jogo uma vez
  ou copie os arquivos ``/s<hash>.sav`` manualmente para ``/saves`` no cartão.
* A montagem do SD consome alguns KB de heap; os números de FPS/heap da seção
  de desempenho foram medidos sem cartão. Meça novamente na placa com o SD
  conectado.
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
* ``src/menu.cpp``: lista de ROMs, origem flash/SD e navegação.
* ``src/romstore.c``: container e ``mmap`` da flash.
* ``src/sd_roms.cpp`` / ``.h``: varredura dos ROMs no cartão SD.
* ``src/rom_import.cpp`` / ``.h``: cópia SD → flash e validação do container.
* ``src/loading.cpp`` / ``.h``: tela de loading/progresso da importação.
* ``src/gb_emu.cpp``: frontend Peanut-GB, paletas, input e saves.
* ``src/lcd.cpp`` / ``src/lcd.h``: display, DMA e envio dos quadros.
* ``src/save_store.cpp`` / ``.h``: API de saves e backend LittleFS.
* ``src/save_store_sd.cpp``: backend do cartão MicroSD (HSPI).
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
