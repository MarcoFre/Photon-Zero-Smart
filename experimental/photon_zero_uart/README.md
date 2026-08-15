# Photon Zero UART v0.1.1

Primo componente esterno ESPHome del progetto Photon Zero Smart.

## Obiettivo di questa versione

- Verificare che ESPHome 2026.7.x carichi e compili un componente esterno locale.
- Gestire la UART senza bloccare il loop di ESPHome.
- Leggere risposte terminate da CR/LF.
- Conservare l'ultima riga ricevuta.
- Inviare comandi testuali dalla UI di Home Assistant.
- Esporre contatori e stato tramite entità template.

Questa versione NON interpreta ancora il protocollo Chitu e NON gestisce USB
Mass Storage o microSD.

## Cartelle

Copia la cartella `my_components` nella stessa directory del file YAML ESPHome.

Con Home Assistant OS il risultato deve essere simile a:

    /config/esphome/photon-zero-remote-controller.yaml
    /config/esphome/my_components/photon_zero_uart/__init__.py
    /config/esphome/my_components/photon_zero_uart/photon_zero_uart.h
    /config/esphome/my_components/photon_zero_uart/photon_zero_uart.cpp

## YAML

Apri `yaml_snippet.yaml` e unisci i blocchi al YAML corrente.

Attenzione: se nel file esistono già sezioni come `sensor:`, `button:`,
`text_sensor:` o `binary_sensor:`, non crearle una seconda volta. Aggiungi
le nuove voci sotto la sezione già esistente.

## Primo test

1. Copiare i file.
2. Aggiungere il YAML.
3. Eseguire VALIDATE.
4. Eseguire INSTALL via OTA.
5. Non collegare ancora la Photon: il componente deve avviarsi anche senza UART.
6. Nei log deve comparire:

       [C][photon_zero_uart]: Photon Zero UART:
       [I][photon_zero_uart]: Photon Zero UART component started

## Cablaggio successivo

Solo dopo aver verificato il livello logico della Photon:

    ESP32 GPIO43 TX  -> Photon RX
    ESP32 GPIO44 RX  <- Photon TX
    ESP32 GND        -- Photon GND

Non collegare il 5 V.

## Nota sullo stato "UART attiva"

Diventa attivo soltanto dopo aver ricevuto almeno una riga e resta attivo
per il tempo indicato da `response_timeout`.


## Correzioni v0.1.1

- Rimossa la macro non disponibile `LOG_UART_DEVICE`.
- Usato `PRIu32` per la stampa sicura dei valori `uint32_t`.
- Aggiunti cast espliciti per i valori `uint16_t` nei log.
