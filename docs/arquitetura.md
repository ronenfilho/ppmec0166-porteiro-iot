# Arquitetura

```mermaid
flowchart LR
    Cel["Celular<br/>(navegador)"] -- "POST image/jpeg 640px" --> S3
    S3 -- "JSON: contagem + identidades" --> Cel
    subgraph S3["ESP32-S3 N16R8"]
        Web["esp_http_server<br/>página + API"] --> Fila["fila de jobs"]
        Fila --> Dec["decode JPEG"]
        Dec --> Ped["detector de pedestres<br/>(contagem)"]
        Dec --> Face["detector facial MSR+MNP<br/>→ MobileFaceNet<br/>→ cosseno vs base"]
        Base[("base de embeddings<br/>FAT 1 MB")] --- Face
    end
    S3 -- "MQTT (só eventos)" --> Broker[(Broker)]
    Broker --> W
    subgraph W["ESP32 WROOM — atuador"]
        LCD["LCD 16x2"]
        LED["LED RGB"]
        Buz["Buzzer"]
        Rel["Relé (fechadura)"]
    end
```

## Decisões

| Decisão | Motivo |
|---|---|
| Inferência no S3, não no celular | A porta não pode confiar num veredito calculado no aparelho de quem quer entrar; a base biométrica não se espalha pelos celulares. |
| Redimensionar no navegador (≤ 640 px) | Uma foto de 12 MP decodificada ocupa ~36 MB, contra 8 MB de PSRAM. Com 640 px, o rosto continua grande o bastante para o recorte de 112×112 do modelo. |
| Sem YOLO genérico | YOLO detecta, mas não identifica. O YOLO11n COCO leva ~6,2 s a 320 px no S3; os detectores dedicados do ESP-DL são muito mais leves. |
| MQTT só com eventos | Imagem e embedding nunca saem do S3. |
| Só embeddings na base, com exclusão | Minimização de dados (LGPD, dado biométrico sensível). Cadastro só com consentimento. |
| Rede da demo: hotspot do celular | Independe da rede da universidade e não exige firmware extra. |

## Limitações declaradas

- HTTP sem TLS no S3 (rede local isolada da demo).
- Sem câmera dedicada: o celular faz o papel de câmera remota.
