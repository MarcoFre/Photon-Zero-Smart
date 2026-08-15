# Photon Network Upload v0.1.1

Caricamento dei file `.pw0` via Wi-Fi direttamente sulla microSD del controller
Photon Zero Smart.

Versione sviluppata per:

- ESPHome 2026.7.3;
- ESP-IDF;
- Waveshare ESP32-S3 Touch AMOLED 2.16;
- `photon_sd_card` v0.2.1;
- `photon_usb_msc` v0.1.2 con blocco condiviso della microSD.

## Come funziona

Il componente avvia un server HTTP dedicato sulla porta `8080`.

Aprire dal browser:

    http://INDIRIZZO_IP_DEL_CONTROLLER:8080/

La pagina permette di selezionare un file `.pw0` e inviarlo alla microSD.
Il browser trasmette il file come corpo binario della richiesta HTTP, senza
caricarlo prima nella RAM dell'ESP32. Il controller lo scrive a blocchi da
8 KiB.

## Sicurezza della scrittura

Il file non viene scritto immediatamente con il nome definitivo.

1. viene creato `/sdcard/.photon_upload.tmp`;
2. i dati vengono ricevuti e scritti progressivamente;
3. il file viene sincronizzato con `fflush()` e `fsync()`;
4. solo dopo il completamento viene rinominato con il nome `.pw0` richiesto;
5. in caso di sostituzione, il vecchio file viene temporaneamente conservato
   come backup e ripristinato se l'installazione del nuovo fallisce;
6. se la connessione si interrompe, il file incompleto viene eliminato.

## Esclusione reciproca USB / upload

La microSD dispone ora di un blocco condiviso.

Durante il caricamento:

- scansione periodica, test locale e passaggio alla modalità USB sono bloccati;
- il pulsante `Mostra alla Photon` non può smontare il filesystem;
- la Photon Zero non può leggere una scheda mentre il file è ancora in scrittura.

Quando il caricamento termina, il blocco viene rilasciato e l'elenco dei file
`.pw0` viene aggiornato automaticamente.

## Protezione con token

Nel YAML è previsto:

    upload_token: !secret photon_upload_token

Aggiungere in `secrets.yaml`:

    photon_upload_token: "scegli-un-token-lungo-e-personale"

Il token viene inviato nell'header HTTP `X-Photon-Token`. La connessione è HTTP
locale e non cifrata: non esporre la porta 8080 su Internet.

Per un primo test isolato si può usare temporaneamente:

    upload_token: ""

## Installazione

1. Copiare le tre cartelle contenute in `my_components` dentro:

       /config/esphome/my_components/

2. Sostituire le versioni precedenti di `photon_sd_card` e
   `photon_usb_msc` con quelle incluse.
3. Aggiungere `photon_network_upload` a `external_components`.
4. Inserire il blocco `photon_network_upload:` e le entità del file
   `yaml_snippet.yaml`.
5. Aggiungere il token a `secrets.yaml`.
6. Eseguire **Clean Build Files** e compilare.

## Primo test consigliato

Per il primo test non collegare la Photon Zero.

1. Avviare il controller con la microSD in modalità locale.
2. Verificare nei log:

       Photon SD Card component v0.2.1
       Photon USB MSC component v0.1.2-upload-lock
       Photon network upload component v0.1.1
       Upload page available on HTTP port 8080

3. Aprire `http://IP:8080/`.
4. Caricare un piccolo file `.pw0`.
5. Controllare che la barra raggiunga il 100%.
6. Verificare in Home Assistant che `Photon ultimo file caricato` mostri il
   nome corretto.
7. Controllare che il file compaia nell'elenco `.pw0` della microSD.
8. Solo dopo premere `Mostra alla Photon` e verificare che il file venga visto
   dalla stampante.

## Correzione v0.1.1

- sostituito `statvfs()`, non disponibile nell'ambiente ESP-IDF di ESPHome,
  con `esp_vfs_fat_info()` per il controllo dello spazio libero sulla FAT;
- mantenuta la riserva di sicurezza da 1 MB prima dell'upload.

## Limiti della v0.1.1

- accetta esclusivamente file con estensione `.pw0`;
- un solo caricamento contemporaneo;
- nessuna cancellazione file dalla pagina web;
- nessuna selezione del file dal touchscreen;
- nessun HTTPS;
- la dimensione massima predefinita è 450 MB.

Il passo successivo potrà aggiungere una pagina LVGL dedicata e la gestione
dei file presenti sulla microSD. Il monitor MSC READ10 rimane previsto per la
successiva `photon_usb_msc v0.1.3`.
