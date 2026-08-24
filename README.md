# Photon Zero Smart

Controller esterno per rendere smart una **Anycubic Photon Zero** senza
modificarne l'elettronica interna. Il progetto usa una Waveshare ESP32-S3
Touch AMOLED 2.16, una microSD e la USB nativa dell'ESP32-S3.

Il controller può analizzare i file `.pw0`, riceverli dalla rete e presentare
la memoria alla stampante come dispositivo USB Mass Storage. L'interfaccia
LVGL mostra stato, archivio dei file, anteprima/profilo del modello e dati
stimati di stampa.

## Versione corrente: V2

La V2 consolida il lavoro fatto sulla prima versione e introduce il backend
necessario alla nuova gestione dell'archivio PW0.

Funzioni già presenti nel repository:

- catalogo PW0 indicizzato per la UI V2;
- anteprima PW0 reale e API compatibili con la gestione resina V2;
- geometria cumulativa per la stima della resina;
- refresh esplicito dell'archivio;
- eliminazione protetta dei file, consentita solo quando la microSD è in
  modalità locale e non è occupata da upload o USB MSC;
- upload dei file via rete;
- gestione microSD FAT32;
- USB Mass Storage verso la Photon Zero;
- monitor delle letture USB durante la stampa;
- integrazione ESPHome / Home Assistant;
- interfaccia LVGL su Waveshare ESP32-S3 Touch AMOLED 2.16.

La V2 è ancora un progetto sperimentale: l'obiettivo è mantenere l'archivio
completo disponibile al controller e presentare alla stampante solo il file
selezionato per la stampa, conservando analisi PW0, anteprima, stima resina e
monitor della stampa.

## Componenti principali

- `photon_sd_card`: accesso FAT32 e gestione esclusiva della microSD;
- `photon_usb_msc`: esposizione USB MSC e monitor delle letture;
- `photon_network_upload`: caricamento `.pw0` via HTTP e API archivio V2;
- `photon_pw0_analyzer`: analisi del file, anteprima/profilo e geometria resina;
- `photon_print_monitor`: mappatura FAT16/FAT32 e monitor della stampa;
- `photon_zero_uart`: conservato in `experimental/`; la UART non è necessaria
  alla configurazione principale.

## Installazione

1. Copiare `photon-zero-smart.yaml` nella cartella ESPHome.
2. Copiare `my_components/` accanto al file YAML.
3. Copiare `secrets.example.yaml` come `secrets.yaml`.
4. Sostituire tutti i valori pseudocasuali in `secrets.yaml` con valori nuovi.
5. In ESPHome eseguire **Clean Build Files**, quindi validare e installare.

La configurazione è stata sviluppata con ESPHome 2026.7.x e framework
ESP-IDF. Aggiornamenti importanti di ESPHome o TinyUSB possono richiedere
adeguamenti ai componenti custom.

## Collegamenti hardware principali

MicroSD integrata Waveshare:

| Segnale | GPIO |
|---|---:|
| MOSI/CMD | 1 |
| CLK | 2 |
| MISO/D0 | 3 |
| CS | 41 |

La porta USB nativa dell'ESP32-S3 viene collegata alla Photon Zero come memoria
di massa. ESPHome e la stampante non devono accedere contemporaneamente allo
stesso filesystem: i componenti gestiscono il passaggio di proprietà e il
blocco della scheda.

## Sicurezza

Le informazioni sensibili presenti nei file originali non sono state
pubblicate. Chiave API, credenziali Wi-Fi, password dell'hotspot, token di
upload e seriale USB sono letti da `secrets.yaml`. Il file d'esempio contiene
solo valori pseudocasuali non associati alla rete o ai dispositivi originali.

Il server di upload usa HTTP sulla rete locale: scegliere un token lungo e non
esporre la porta 8080 direttamente su Internet.

## Cronologia e materiale sperimentale

- `docs/history/` conserva le configurazioni precedenti già anonimizzate;
- `docs/images/` contiene materiale relativo alle anteprime PW0;
- `experimental/photon_zero_uart/` contiene la prova UART iniziale.

I commit V2 del 21 agosto 2026 introducono il catalogo indicizzato, la preview
PW0 reale, le API resina V2 e la gestione refresh/delete dell'archivio.

## Avvertenza

Progetto sperimentale e non affiliato ad Anycubic o Waveshare. Prima di
restituire la microSD a ESPHome, espellere sempre il volume dal computer o
dalla stampante e verificare che non siano in corso letture o scritture.
