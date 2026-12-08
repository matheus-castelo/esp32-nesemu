# Regras do Projeto esp32-nesemu

- Codigo ativo: `src/`, `lib/nofrendo/src/`, `lib/peanut-gb/`, `platformio.ini`, `partitions.csv` e `tools/`.
- Ignore `legacy/`: nao leia, edite nem use esses arquivos como referencia.
- Hardware: ESP32 sem PSRAM, display ST7789 no VSPI e cartao MicroSD no HSPI separado. Evite grandes alocacoes dinamicas; prefira buffers estaticos ou blocos limitados.
- Apos alterar C/C++, rode `pio run` e `pio check --skip-packages`.
