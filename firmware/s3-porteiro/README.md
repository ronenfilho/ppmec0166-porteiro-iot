# s3-porteiro — firmware do ESP32-S3 N16R8

Baseado no exemplo oficial [`human_face_recognition`](https://github.com/espressif/esp-dl/tree/master/examples/human_face_recognition) do ESP-DL 3.3.13.

## Estado atual (marco 2)

O `app_main` é um **benchmark na placa**, ainda sem rede, sobre JPEGs embutidos em `faces/`:

- **Reconhecimento facial:** cadastra `bill1`, `bill2` e `musk1` e reconhece `musk2`.
- **Contagem de pessoas:** `pedestrian_detect` na cena `pedestrian.jpg`, de 640×480.
- **Consulta combinada:** decodificar + pessoas + rosto, sobre 640×480.
- **Medição:** cada etapa roda 10 vezes, com mín/mediana/p95. A memória (interna e PSRAM, incluindo o maior bloco livre) é registrada em cada fase.

Resultados: [marco 1](../../docs/resultados/marco1.md) · [marco 2](../../docs/resultados/marco2.md).

## Ajustes em relação ao exemplo

- Flash de 16 MB (`sdkconfig.defaults.esp32s3`); o exemplo assume 8 MB.
- `CONFIG_SPIRAM_XIP_FROM_PSRAM=n`: dobra a PSRAM livre com custo de latência < 1% (ver marco 2).
- `pedestrian_detect` travado em `==0.3.2`.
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

