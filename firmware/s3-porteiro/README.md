# s3-porteiro — firmware do ESP32-S3 N16R8

Baseado no exemplo oficial [`human_face_recognition`](https://github.com/espressif/esp-dl/tree/master/examples/human_face_recognition) do ESP-DL 3.3.13.

## Estado atual (marco 3)

O S3 conecta no Wi-Fi e serve:

- `GET /`: página de captura para o celular. Reduz a foto para 640 px no navegador e desenha o resultado.
- `POST /api/consulta[?limiar=]`: JPEG cru. Conta pessoas e reconhece cada rosto.
- `POST /api/cadastro?nome=` (header `X-Admin-Token`): cadastra o único rosto da foto.
- `GET` / `DELETE /api/cadastros`, `GET /api/status`.

Resultados: [marco 1](../../docs/resultados/marco1.md) · [marco 2](../../docs/resultados/marco2.md) · [marco 3](../../docs/resultados/marco3.md).

## Acesso pela rede

- O S3 tenta a rede de `secrets.h` por 20 s.
  - Se conectar, mantém **ao mesmo tempo** a própria rede `porteiro-iot` (modo AP+STA).
  - Se não conectar, sobe só a `porteiro-iot`.
- Endereços:
  - na rede própria: `http://192.168.4.1`;
  - na rede local: o IP mostrado na serial;
  - nas duas: **`http://porteiro.local`** (mDNS; funciona no iOS e no macOS, e no Android depende da versão).
- Para a demonstração, o `secrets.h` local usa a senha da rede própria `demo1234` (o WPA2 exige no mínimo 8 caracteres) e o token de cadastro `demo`. Troque fora da demo.

## Configuração

1. Copie `main/secrets.h.example` para `main/secrets.h` (fica fora do git) e preencha:
   - Wi-Fi: **rede de 2,4 GHz**, porque o ESP32-S3 não opera em 5 GHz;
   - nome e senha do AP de reserva;
   - token de administrador.
2. `idf.py menuconfig` → **Porteiro**:
   - limiar de similaridade padrão;
   - tamanho máximo do upload;
   - benchmark no boot (opcional).

Teste ponta a ponta da API, de um computador na mesma rede:

```
python3 tools/teste_api.py http://IP_DO_S3 --token SEU_TOKEN
```

## Ajustes em relação ao exemplo

- Flash de 16 MB (`sdkconfig.defaults.esp32s3`); o exemplo assume 8 MB.
- Partição `storage` (base de rostos, FAT) com **4 MB**: ~1.900 cadastros estimados; com 1 MB, a capacidade medida era de 479 (ver avaliação).
- `CONFIG_SPIRAM_XIP_FROM_PSRAM=n`: dobra a PSRAM livre com custo de latência < 1% (ver marco 2).
- `pedestrian_detect` travado em `==0.3.2`.
- `human_face_recognition` travado em `==0.3.2` (esp-dl 3.3.13).
- Removidos os perfis de outros chips (P4, S31).
- BSP `esp32_s3_eye_noglib` removido (marco 3): o FAT é montado direto pelo componente `spiflash_fatfs`.

## Gravar e monitorar

Nesta placa o reset automático pelo USB-Serial/JTAG funcionou (03/out); se o flash não conectar, segure **BOOT**, toque **RST** e solte **BOOT**.

```
idf.py set-target esp32s3   # só na primeira vez
idf.py build
idf.py -p /dev/cu.usbmodemXXXX flash monitor
```

