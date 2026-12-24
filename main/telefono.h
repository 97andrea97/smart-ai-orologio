// Collegamento Bluetooth col telefono (07/12/2026). L'orologio e' quasi sempre vicino al telefono (fa da hotspot): invece di
// tenere accesa la wifi, l'orologio passa le buste al telefono via Bluetooth a basso consumo e il telefono le porta al ponte su
// internet, ritirando lui la risposta. Il telefono vede l'indirizzo del ponte e il gettone, non il contenuto: le buste sono
// sigillate qui con la chiave che il telefono non ha. Formato dei pacchetti in PROTOCOLLO.md, "Bluetooth".
// La wifi resta per quando il telefono non c'e' e per gli aggiornamenti.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Avvia il Bluetooth se c'e' abbastanza memoria interna; altrimenti resta spento e lo segnala al PC (telemetria). `avviso`
// mostra a schermo cosa fare se l'abbinamento (senza codice, fatto una volta sola) non riesce. true se e' partito: se no si
// puo' richiamare piu' tardi (13/12/2026).
bool telefono_avvia(void (*avviso)(const char *testo));
// true se il telefono e' collegato, abbinato, cifrato e in ascolto: le buste possono passare di li'.
bool telefono_pronto(void);
// true durante un trasferimento col telefono (invio fino alla conferma, o un messaggio che sta arrivando): main.c allora non
// fa dormire il chip. Collegamento a riposo e annuncio non lo vietano piu' (21/12/2026): il controllore dorme e si sveglia da solo.
bool telefono_occupato(void);
// Aspetta fino a ms che il telefono sia pronto (collegato, sicuro, iscritto). true se lo e'.  24/12/2026
bool telefono_attendi_pronto(uint32_t ms);
// true se un telefono e' abbinato e ricordato (chiavi nella memoria), anche se adesso non e' collegato. false prima dell'avvio
// della pila. Nella V decide se la wifi puo' accendersi da sola (rete_solo_telefono, 24/12/2026).
bool telefono_abbinato(void);
// Ritmo del collegamento (21/12/2026): con schermo_spento e senza trasferimenti da qualche secondo chiede al telefono un
// intervallo largo, se no torna a quello di prima. Da un compito solo (main.c, veglia), a ogni giro.
void telefono_ritmo(bool schermo_spento);
// Bluetooth a riposo (19/12/2026, batteria): con true smette di annunciarsi e chiude il collegamento col telefono, con false si
// riannuncia (il telefono abbinato si ricollega da solo). La pila resta avviata. Da un compito solo (main.c, ritocco), anche
// prima di telefono_avvia (vale dal suo avvio). false se non si puo' adesso (uno scambio col telefono in corso): si richiama dopo.
bool telefono_riposo(bool si);
// Stato in poche parole per lo schermo ("collegato", "in attesa del telefono", "spento: memoria"...).
const char *telefono_stato(void);
// Se il telefono e' collegato ma non pronto, cosa manca in parole; NULL altrimenti.
const char *telefono_mancante(void);

// Esiti di telefono_manda oltre allo stato HTTP che il telefono ha avuto dal ponte (200, 204, 401, 503...).
#define TELEFONO_NON_PRONTO      (-1)   // non collegato: niente e' partito, si usa la wifi
#define TELEFONO_NON_CONSEGNATO  (-2)   // il telefono non ha confermato di aver ricevuto: niente e' partito, si usa la wifi
#define TELEFONO_PERSO           (-3)   // il telefono aveva ricevuto, poi si e' perso: la busta puo' essere arrivata al PC
#define TELEFONO_SENZA_INTERNET  0      // il telefono non ha raggiunto il ponte: niente e' partito, si usa la wifi
#define TELEFONO_ERRORE_DOPO     1      // il telefono ha perso il ponte dopo aver spedito: la busta puo' essere arrivata

// Passa una busta al telefono, che la spedisce a `base`/o/invia col gettone e, se `attendi`, ritira la risposta per al massimo
// `attesa_ms`. Mette in `risposta` il corpo che il telefono ha avuto (con 200 la busta di risposta) e in `*letti` la sua
// lunghezza. Restituisce lo stato HTTP o uno dei codici sopra. Una sola alla volta (la chiama ponte_manda con `scambio`).
int telefono_manda(const char *base, const char *gettone, const uint8_t *busta, size_t lung, bool attendi, uint32_t attesa_ms,
                   uint8_t *risposta, size_t cap, int *letti);
