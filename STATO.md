# Orologio, stato

20/12/2026, misura con a580482: 93% alle 19:21, 80% alle 20:30, schermo spento, al polso, Bluetooth collegato: circa 11% l'ora (prima 25%). Col Bluetooth collegato il blocco "sveglio" vieta il sonno leggero (telefono_attivo, riga 7 qui sotto): resta da misurare col Bluetooth staccato e da valutare il sonno anche a Bluetooth collegato.

20/12/2026: Aggiorna con la wifi spenta e senza telefono accende la wifi solo per quel tocco (fino a 45 s, rilasciata a ogni uscita; se non si collega lo dice); "non_ancora_compilato" detto in parole. Non provato sul vero.

20/12/2026 (commit 96123e9, fcb778c, 9cf4989, f4bd359, 3fc3107): sonno leggero automatico a schermo spento
- Misurato prima: 64% a 39% in 3635 s a riposo (circa 25% l'ora) con schermo acceso 69 s, wifi 33 s, processore veloce 65 s, Bluetooth 70 s: il consumo di base veniva dal processore che non dormiva mai.
- Fatto: sonno leggero automatico di ESP-IDF (tickless, sdkconfig.defaults). Blocco "sveglio" (main.c, veglia) che lo vieta con schermo acceso, voce o registrazione, aggiornamento, wifi accesa, Bluetooth collegato o in annuncio (telefono_attivo), firmware in prova; col cavo USB collegato non dorme (CONFIG_USJ_NO_AUTO_LS_ON_CONNECTION). Cristallo principale acceso nel sonno per il Bluetooth (senza, il Bluetooth vieta il sonno per sempre).
- A schermo spento: BOOT a interruzione (sveglia dal sonno, rilettura comunque ogni secondo) invece della lettura ogni 10 ms; `parla` ogni 200 ms invece di 10; PWR letto ogni 400 ms invece di 200; LVGL senza contatore a 5 ms e senza ridisegno (tempo da FreeRTOS), il suo compito si sveglia al piu' ogni 500 ms.
- Telemetria: nuove chiavi l (secondi nel sonno leggero) e r (risvegli) in "batt". Il PC (pc/batteria.mjs) oggi tiene solo f, w, b: per salvarle va aggiunto l e r li', nel repo smart-AI (non toccato).
- Il touch non sveglia il chip dal sonno (scelta: niente sveglia sul suo piedino, cambierebbe l'interruzione del driver). Non serve: dal 29/11 il tocco non accende lo schermo.
- Rischi: non compilato in locale (opzioni e funzioni verificate sui sorgenti di ESP-IDF v5.5.5, esp_lvgl_port 2.9 e LVGL 9.5.0); cristallo acceso nel sonno (consuma un po'); con BOOT tenuto giu' a lungo dopo una registrazione il chip si risveglia di continuo finche' non si rilascia; LVGL fermato e ripreso a ogni spegnimento e accensione (se lo schermo non si riaccende bene, e' il primo sospetto); touch, schermo e I2C nel sonno non provati sul vero.
- Da misurare: %/ora a schermo spento (obiettivo molto sotto il 25%), l rispetto a u (quota del tempo nel sonno), r (risvegli), e che BOOT, PWR, controllo periodico e Bluetooth funzionino come prima.

19/12/2026 (commit e5b7c92, 1b1665b): batteria prima di tutto
- Misurato prima: in 1655 s wifi accesa 1550 s e processore a 240 MHz 1548 s, schermo acceso 163 s, Bluetooth mai collegato dal 13/12.
- Attesa della risposta a un messaggio: a schermo spento senza telefono la wifi si spegne fra una domanda e l'altra; domande dopo 20 s, 40, 80, 160, poi ogni 5 minuti (l'ultima prima dei 35 minuti limite); lo schermo che si accende ne fa partire una subito. Processore a 80 MHz mentre si aspetta. Il PC tiene la risposta (pc/orologio_voce.mjs: nessuna modifica).
- Wifi a riposo: spenta salvo aggiornamento, schermata Wifi, programma in prova, messaggio vocale, tocchi che chiedono qualcosa al PC, messaggi in coda. Lo schermo acceso non la riaccende piu'. Punto, richieste, approvatore e visto non la riaccendono mai da soli: partono solo se la wifi e' gia' collegata o il telefono e' pronto.
- Controllo periodico: punto e richieste ogni ora in Risparmio, ogni 15 minuti In ascolto, e una volta dopo l'avvio; dal telefono se si ricollega entro 20 s (solo se visto in questo avvio), se no wifi accesa e rispenta subito dopo (20 s per risposte e telemetria). Un punto con audio arrivato a schermo spento non si legge ne' vibra: si annuncia a schermo acceso.
- Bluetooth solo in uso: annuncio e collegamento a schermo acceso, durante un messaggio, nel controllo e per 30 s dopo lo spegnimento dello schermo; poi a riposo senza spegnere la pila (riavviarla chiede memoria interna, 13/12). Il telefono abbinato si ricollega da solo (tempo non misurato).
- Bluetooth mai collegato dal 13/12: causa probabile sul telefono (servizio fermo, abbinamento fallito che ferma i tentativi, o chiavi perse dall'orologio). Ipotesi, non certa: da vedere nell'app del telefono (Stato e righe del registro). App non modificata.
- Proposta, non attivata: sonno leggero del processore (light sleep) fra un giro e l'altro; guadagno potenzialmente grande a schermo spento, rischi con schermo, microfoni, seriale USB e Bluetooth. Da provare solo misurando.
- Watcher: stesso schema di prima (wifi accesa per tutta l'attesa della risposta e a schermo acceso, watcher/main/main.c, ritocco): la stessa cura servirebbe anche li'. Non toccato.
- Da misurare dopo l'aggiornamento: f, w, b in orologio_batteria.jsonl.

16/12/2026 (commit 222364f)
- Stile nero caldo e oro allineato all'app 190 (`main.c` e `wifi_schermo.c`).
- Tasto Aggiornami in oro nella schermata principale, con audio preparato al momento dal PC (app 194, 202).
- Limiti di Claude (5h e 7g rimanenti, azzeramento ed eta') in cima alle Impostazioni (app 201).
- Cestino sulle domande (`punto_superata`, app 118); "nasce da" e scadenza su una riga e tasti Letto/Fatto piu' compatti (app 200).
- Non compilato in locale: da pubblicare con il si' sul telefono per la compilazione su GitHub Actions, poi Aggiorna sull'orologio.
