# Orologio, stato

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
