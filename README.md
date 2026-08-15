# Photon Zero Smart

Controller esterno per rendere smart una **Anycubic Photon Zero** senza
modificarne l'elettronica interna. Il progetto usa una Waveshare ESP32-S3
Touch AMOLED 2.16, una microSD e la USB nativa dell'ESP32-S3.

Il controller può analizzare i file `.pw0`, riceverli dalla rete e presentare
la microSD alla stampante come dispositivo USB Mass Storage. L'interfaccia
LVGL mostra stato, contenuto della scheda, profilo laterale del modello e dati
stimati di stampa.

## Stato del repository

Questa pubblicazione ricostruisce il progetto dai bundle di sviluppo
disponibili fino al set di componenti compatibile **v1.1.3**. Il file di
configurazione principale deriva dal profilo ESPHome v1.0; il monitor di stampa
più recente è incluso tra i componenti, ma non è ancora collegato nel file
YAML principale.

Componenti inclusi:

- `photon_sd_card` v0.2.1: accesso FAT32 e gestione esclusiva della microSD;
- `photon_usb_msc` v0.1.3: esposizione USB MSC e monitor delle letture;
- `photon_network_upload` v0.1.1: caricamento `.pw0` via HTTP con token;
- `photon_pw0_analyzer` v0.1.4: analisi del file e profilo laterale;
- `photon_print_monitor` v0.1.1: mappatura FAT16/FAT32 e monitor di stampa;
- `photon_zero_uart` v0.1.1, conservato in `experimental/` perché la UART non
  è usata dalla configurazione finale.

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

- `docs/history/` conserva le configurazioni v0.3, v0.4, v0.5 e v0.9 già
  anonimizzate;
- `docs/images/` contiene le anteprime del profilo PW0;
- `experimental/photon_zero_uart/` contiene la prova UART iniziale.

## Avvertenza

Progetto sperimentale e non affiliato ad Anycubic o Waveshare. Prima di
restituire la microSD a ESPHome, espellere sempre il volume dal computer o
dalla stampante e verificare che non siano in corso letture o scritture.
