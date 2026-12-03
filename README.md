# smart-ai-orologio

Firmware per l'orologio Waveshare ESP32-S3-Touch-AMOLED-2.06, usato come telecomando da polso
per un assistente sul PC.

Nel codice non c'e' nessun segreto: rete, credenziali e PIN si inseriscono sul dispositivo.

## Tasti in alto

Da sbloccato, sopra la schermata dell'assistente: a sinistra la rotella delle Impostazioni, subito a destra l'**altoparlante**
(50 x 46 px), a destra il Wifi. L'altoparlante e' il tasto veloce della voce dell'AI: un tocco la silenzia (icona barrata) o la
riattiva. Vale per tutto il PC, quindi anche per telefono, PC e Watcher insieme: lo stato sta sul PC, che lo dice a ogni
aggiornamento della schermata (`sil`), e il tocco manda `{"t":"silenzioso","v":0|1}`. L'icona cambia subito e poi si allinea alla
risposta; se il PC non risponde o non conosce il messaggio, torna com'era e la fascia lo dice. Silenziata, l'orologio non legge
da solo le risposte (vibrazione e avvisi restano; Ripeti, premuto apposta, funziona). Il suono nelle Impostazioni
(Silenzioso, Vibrazione, Volume) e il volume restano com'erano.

## Compilazione

GitHub Actions (`.github/workflows/firmware.yml`), ESP-IDF v5.5.5. Il risultato,
`smart-ai-orologio.bin`, si scrive all'indirizzo `0x0`, per esempio con
https://espressif.github.io/esptool-js/, dopo aver confrontato la sua sha256.

## Origine

Parti di configurazione e di struttura vengono dal repository ufficiale
https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.06 (esempio `02_lvgl_demo_v9` e
componenti `VibrationTest`, `ButtonTest`, `Recorder` e `bsp_extra` del firmware di fabbrica, questi ultimi tre
per il tasto BOOT e i microfoni), distribuito con licenza Apache 2.0:
vedi `LICENSE-APACHE-2.0`.
