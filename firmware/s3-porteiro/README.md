# s3-porteiro — firmware do ESP32-S3 N16R8

Baseado no exemplo oficial [`human_face_recognition`](https://github.com/espressif/esp-dl/tree/master/examples/human_face_recognition) do ESP-DL 3.3.13.

## Estado atual (marco 1)

O `app_main` ainda é o do exemplo: cadastra `bill1`, `bill2` e `musk1` (imagens embutidas em `faces/`) e reconhece `musk2`. Foi instrumentado para:

- confirmar a PSRAM (`PSRAM inicializada: sim, tamanho: 8192 KB`);
- medir o tempo de cada etapa (`[tempo] ...`): decode, carga dos modelos, detecção, cadastro, reconhecimento;
- medir a memória livre, interna e PSRAM, no boot, após carregar os modelos e após a inferência (`[memoria] ...`).

## Ajustes em relação ao exemplo

- Flash de 16 MB (`sdkconfig.defaults.esp32s3`); o exemplo assume 8 MB.
- `human_face_recognition` travado em `==0.3.2` (esp-dl 3.3.13).
- Removidos os perfis de outros chips (P4, S31).
- O exemplo ainda depende do BSP `esp32_s3_eye_noglib`. Funciona no N16R8; será substituído por montagem direta do FAT quando o webserver entrar.

## Gravar e monitorar

Nesta placa o reset automático pelo USB-Serial/JTAG funcionou (03/out); se o flash não conectar, segure **BOOT**, toque **RST** e solte **BOOT**.

```
idf.py set-target esp32s3   # só na primeira vez
idf.py build
idf.py -p /dev/cu.usbmodemXXXX flash monitor
```

Resultados do primeiro boot: [docs/resultados/marco1.md](../../docs/resultados/marco1.md).
