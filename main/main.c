// smart-AI, firmware dell'orologio Waveshare ESP32-S3-Touch-AMOLED-2.06.
//
// Giro 2 (24/11/2026): abbinamento col cavo (seriale.c), wifi e ponte (rete.c), PIN sul tastierino.
// Giro 3 (25/11/2026): aggiornamento via wifi (aggiorna.c), batteria, schermo che si spegne, ora; sblocco col gesto.
// Voce (25/11/2026): BOOT tenuto premuto registra (dal 28/11/2026 subito e in ogni caso, compito `orecchio`), al rilascio
// l'audio va al PC (voce.c); poi l'orologio
// chiede lo stato finche' arriva la risposta, che si legge nel pannello della voce e (26/11/2026) si ascolta
// dall'altoparlante, con la voce preparata dal PC.
// Nessun segreto nel codice: wifi, indirizzo del ponte, gettone e chiave delle buste li scrive la
// pagina Orologio dell'app attraverso il cavo, e restano nella memoria dell'orologio (memoria.c).
// Il PIN non resta nell'orologio: va al PC dentro una busta cifrata, il PC lo confronta con l'impronta.
// Sblocco con la frase (28/11/2026, al posto dello sblocco di un'ora): da bloccato BOOT registra come sempre e il
// PC sblocca fino a mezzanotte se il messaggio comincia con la frase di sblocco (PROTOCOLLO.md del PC, "sblocco"). La frase
// la conosce solo il PC: qui non c'e' e lo schermo non la mostra mai.
// Sblocco col gesto (29/11/2026, tornato accanto alla frase: "entrambe le opzioni di primo sblocco, con audio o con gesto"):
// una griglia 3x3 sullo schermo di blocco, il gesto va al PC nel messaggio "sblocca" e vale fino a mezzanotte come la frase.
// La griglia e' solo uno schermo: BOOT ascolta subito come prima (compito `orecchio`) e la voce non ne sa niente.
//
// Base: esempio 02_lvgl_demo_v9 e componente VibrationTest del firmware di fabbrica, dal repository
// ufficiale github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.06 (Apache 2.0).

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "cJSON.h"
#include "memoria.h"
#include "rete.h"
#include "seriale.h"
#include "aggiorna.h"
#include "batteria.h"
#include "voce.h"
#include "telemetria.h"
#include "wifi_schermo.h"
#include "telefono.h"
#include "variante.h"
#include "esp_system.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "mbedtls/base64.h"

static const char *TAG = "smart-ai";

// Motorino: piedino 18, mai acceso piu' di MOTORE_MAX_MS per volta (come VibrationTest di Waveshare).
#define MOTORE        GPIO_NUM_18
#define MOTORE_MAX_MS 250

static TaskHandle_t compito_motore = NULL;
static QueueHandle_t richieste = NULL;     // messaggi JSON da spedire al PC, uno per volta

static lv_obj_t *etichetta_ora, *etichetta_stato, *etichetta_messaggio;
// Pannello della voce: l'ultima risposta (testo_voce), scorrevole, con Chiudi. Niente tempi ne' modello sullo schermo (13/12/2026):
// vanno al PC e nel registro.
// Cio' che l'orologio sta facendo (registro, invio, attendo...) NON va qui ma nella fascia di stato, cioe' in etichetta_messaggio
// sopra il pannello (26/11/2026: premere BOOT cancellava l'ultima risposta e i tempi, che servono ancora da leggere).
static lv_obj_t *pannello_voce = NULL, *testo_voce = NULL;
// La fascia di stato: due righe del carattere da 18 px, e un testo piu' lungo si accorcia con "..." (il testo intero va al PC, telemetria.c).
#define FASCIA_ALTEZZA 44
#define FASCIA_MAX_CAR 72
// Palette nero caldo e oro (16/12/2026, allineata allo stile dell'app 190).
#define COLORE_SFONDO      0x0F0F0F   // nero caldo
#define COLORE_CARTA       0x161616   // riquadri e voci
#define COLORE_TASTO       0x1E1E1D   // tasti secondari
#define COLORE_BORDO       0x33312B   // bordo sottile caldo
#define COLORE_TESTO       0xF3EEE3   // avorio caldo
#define COLORE_TENUE       0xA9A395   // testo secondario
#define COLORE_VERSIONE    0x6E695E   // scritta versione in fondo
#define COLORE_ORO         0xE8C84A   // accento oro
#define COLORE_SU_ORO      0x141414   // testo scuro su oro o verde
#define COLORE_VERDE       0x5BBF8E   // fatto e scelta consigliata
#define COLORE_ROSSO       0xFF7A6E   // batteria bassa, cestino, live
#define COLORE_ARANCIO     0xF2A65A   // domande e avviso limiti
#define COLORE_PUNTO       0x2B2A26   // punti spenti della griglia gesto
#define COLORE_ACCESO      COLORE_ORO // traccia e punti accesi della griglia gesto
#define COLORE_STATO       COLORE_TENUE
#define COLORE_BATT_BASSA  COLORE_ROSSO
#define COLORE_VOCE        COLORE_CARTA
#define COLORE_RIMANDO     COLORE_ORO
#define COLORE_ARMATO      0x5C3D18   // sfondo caldo per Rispondi armato (diventa "Annulla")
#define COLORE_LIVE        COLORE_ROSSO
// Da bloccato il pannello della risposta si richiude da solo (aggiorna_bloccato). Un rifiuto dello sblocco non lo usa piu'
// (29/11/2026): va nella fascia di stato, cosi' la griglia del gesto resta subito usabile (era pannello_fisso, tolto).
// Modalita' del suono (29/11/2026, al posto di "Prova suono"; dal 29/11 sera nella schermata Impostazioni, non piu' in alto a
// sinistra): passa a giro Silenzioso -> Vibrazione -> Volume, salvata in NVS (memoria.c). Decide come avvisa una risposta:
// Volume la legge da sola, le altre mostrano "Ascolta" (che chiede la lettura a `parla`, ascolta_richiesta). La scrive il compito
// di LVGL, la legge la voce.
static volatile int modalita = MODALITA_VIBRAZIONE;
static volatile bool ascolta_richiesta = false;
static volatile bool ascoltabile = false;   // la risposta mostrata ha la voce pronta sul PC (campo audio): Ripeti funziona
static lv_obj_t *tasto_modalita_testo = NULL;
// Modalita' di consumo (29/11/2026, salvata in NVS come quella del suono; di partenza Risparmio): Risparmio = a schermo spento
// l'orologio non chiama mai il PC da solo (solo quando serve: la voce, la risposta che sta aspettando, un aggiornamento, un
// messaggio che l'utente stesso manda); In ascolto = a schermo spento chiede `richieste` ogni RICHIESTE_SPENTO_OGNI_MS, e una
// richiesta nuova vibra e accende lo schermo. La scrive il compito di LVGL, la leggono ritocco e dialogo.
// Dal 02/12/2026 Risparmio spegne anche la wifi a schermo spento, quando non c'e' lavoro (ritocco, rete_dormi): l'orologio e'
// quasi spento finche' PWR riaccende lo schermo o BOOT registra; il processore va a 80 MHz (processore_veloce).
static volatile int consumo = CONSUMO_RISPARMIO;
static lv_obj_t *tasto_consumo_testo = NULL;
// Volume dell'altoparlante (02/12/2026, Impostazioni): un tocco passa al livello dopo in VOLUME_LIVELLI, salvato in NVS come la
// velocita' e tenuto anche dopo un aggiornamento del firmware. Vale per ogni cosa che suona (voce_volume, voce.c). Al tocco un
// bip di prova al volume nuovo, suonato da `parla` (prova_volume_richiesta) solo se l'altoparlante e i microfoni sono liberi e
// non in Silenzioso. La scrive il compito di LVGL.
static const int VOLUME_LIVELLI[VOLUME_N] = { 40, 55, 70, 85, 100 };
static volatile int livello_volume = VOLUME_PARTENZA;
static volatile bool prova_volume_richiesta = false;
static lv_obj_t *tasto_volume_testo = NULL;
// Schermata Impostazioni (29/11/2026): al posto dei tasti sparsi. Suono, Volume (02/12/2026), Consumo, Wifi, Aggiorna, Stato,
// Blocca e Indietro, in una lista che scorre, creata una volta e nascosta (nessun oggetto nuovo a runtime). Si apre dal tasto
// Impostazioni in fondo alla schermata dell'assistente e si chiude da sola quando l'orologio si blocca.
static lv_obj_t *impostazioni = NULL;
static volatile bool in_impostazioni = false;
// Schermata Emily (21/12/2026): la chat privata, aperta dalle Impostazioni (in_emily vale solo con in_impostazioni). Il resto
// piu' sotto, "schermata Emily"; emily_esci_bloccato la chiude (e annulla un vocale non inviato).
static lv_obj_t *emily = NULL;
static volatile bool in_emily = false;
static void emily_esci_bloccato(void);
// Solo nella V (23/12/2026): la stessa schermata mostra Lista (1), Oggi (2) o Mail (3), chiesti al PC solo quando si apre.
// Nella variante A resta 0 (Emily).
static volatile int emily_modo = 0;
static lv_obj_t *emily_titolo = NULL;
// Il tasto che apre le Impostazioni (29/11/2026): in alto a sinistra, piccolo, con l'icona della rotella
// (LV_SYMBOL_SETTINGS dei caratteri Montserrat di LVGL) al posto della scritta in mezzo alla lista. Solo da sbloccato.
static lv_obj_t *tasto_ingranaggio = NULL;
// Silenzioso (03/12/2026): dal 21/12/2026 sera e' di nuovo l'altoparlante in alto (tocco_ferma), che fuori da una lettura passa
// fra voce e silenzioso. tasto_silenzio_testo resta NULL (niente voce nelle Impostazioni); la scritta si aggiorna solo se c'e'.
static lv_obj_t *tasto_silenzio_testo = NULL;
// Fila in alto (21/12/2026), sulla riga dell'ora spostata a sinistra: Aggiornami (freccia), Ferma (altoparlante) e rotella.
// Solo da sbloccato e abbinato, fuori dalle Impostazioni.
static lv_obj_t *tasto_aggiorna = NULL, *tasto_ferma = NULL;
// Posti sulla riga dell'ora (schermo 410 px, bordi arrotondati): ora da x 30 (circa 130 px), tasti da 56 px con 14 px fra
// l'uno e l'altro e 38 px dal bordo destro.
#define ORA_SINISTRA_X 30
#define FILA_ALTA_X0   176
#define FILA_ALTA_PASSO 70
// Perche' la radio wifi e' accesa (21/12/2026): lo scrive `ritocco` accanto alla decisione, la barra in alto lo mostra
// ("wifi: aggiorna"). NULL quando non c'e' un motivo da dire.
static const char *volatile wifi_motivo = NULL;
// `leggendo`: una lettura e' in corso (scarico o suono), lo scrive `parla`;
// `velocita`: indice in VELOCITA_PC, salvato in NVS, vale dalla prossima lettura (si sceglie nelle Impostazioni).
static volatile bool leggendo = false;
static volatile int velocita = 0;
static lv_obj_t *tasto_velocita_testo = NULL;
static size_t schermo_base = 0;             // lunghezza del testo della risposta, senza le righe sulla voce aggiunte dopo
// Schermata dell'assistente (29/11/2026, piu' sotto): il punto va richiesto (lo fa `ritocco`) quando si sblocca, quando lo schermo
// si riaccende, dopo la risposta a un messaggio. Lo alzano piu' compiti: volatile.
static volatile bool punto_da_chiedere = false;
static lv_obj_t *assistente = NULL;   // il contenitore della schermata (lo mostra aggiorna_bloccato)
// Sblocco (28/11/2026, col gesto accanto alla frase dal 29/11): `sbloccato` governa solo lo schermo (griglia del gesto da
// bloccato; da sbloccato la schermata dell'assistente, le Impostazioni e il pannello delle risposte): chi decide e' il PC, che
// rifiuta "stato" e "aggiorna" da bloccato e accetta la voce sempre.
// Lo scrivono il dialogo, la voce e il compito di LVGL: volatile. `scade_s`: la mezzanotte detta dal PC (secondi), 0 = non detta.
// Lo schermo di blocco dice le due strade (29/11/2026) e mai la frase: il gesto da disegnare sulla griglia, oppure BOOT tenuto
// premuto e la frase detta a voce.
#if VARIANTE_V
#define TESTO_BLOCCATO "Disegna il gesto per sbloccare"   // la V non si sblocca con la frase: il PC rifiuta la sua voce da bloccato
#else
#define TESTO_BLOCCATO "Disegna il gesto, oppure tieni\npremuto BOOT e di' la frase"
#endif
static volatile bool sbloccato = false;
static volatile int64_t scade_s = 0;
// Gesto di sblocco (25/11/2026 la prima volta, tolto il 28/11, riportato il 29/11/2026): 9 punti in una griglia 3x3, come lo
// sblocco a sequenza di Android. Il gesto e' la sequenza dei punti toccati (1-9 per righe, dall'alto a sinistra): un punto puo'
// tornare, ma non due volte di fila; da GESTO_MIN a GESTO_MAX punti (regola del PC, pc\gesto.mjs). Va al PC nel campo "pin" di
// "sblocca" e il PC lo confronta con l'impronta. Misure in pixel, assolute: dipendono dallo schermo da 410x502 e dal posto
// sotto la fascia di stato (la griglia sta dove stanno la schermata dell'assistente e il pannello della voce: 330 px di altezza,
// 24 px dal fondo, un lato di 3 passi). GESTO_RAGGIO largo apposta (quasi mezzo passo), perche' sia sensibile.
// Memoria: 11 oggetti di LVGL (nella PSRAM, malloc di LVGL con CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=0) e circa 300 byte di
// variabili qui sotto (memoria interna, statiche): niente di piu' si prende a runtime.
#define GESTO_PASSO  110
#define GESTO_LATO   (3 * GESTO_PASSO)
#define GESTO_RAGGIO 50
#define GESTO_PUNTO  40   // il diametro del punto disegnato
#define GESTO_MIN    4
#define GESTO_MAX    16
static lv_obj_t *griglia = NULL, *punti[9], *traccia = NULL;
static lv_point_precise_t tratti[GESTO_MAX];
static char gesto[GESTO_MAX + 1];
static int n_gesto = 0;
static int ultimo_x = -1, ultimo_y = -1;   // posizione precedente del dito, per i movimenti veloci
// Batteria: letta ogni LETTURA_BATTERIA_OGNI giri della riga di stato (un giro = 2 s, quindi ogni 30 s): assoluta, la
// percentuale cambia lentamente e ogni lettura e' una chiamata sul bus I2C. -1 = non letta.
#define LETTURA_BATTERIA_OGNI 15
// Avviso di batteria bassa (25/11/2026): sotto BATTERIA_BASSA_PERCENTO, se non e' in carica, la percentuale diventa rossa e
// l'orologio vibra UNA volta quando scende sotto la soglia. E' gia' una percentuale della capacita': 20% e' il consiglio
// comune per le batterie al litio (ricaricare prima di scendere oltre).
#define BATTERIA_BASSA_PERCENTO 20
// Cura della batteria (27/11/2026, riportata sul codice del 29/11/2026: avviso sotto il 20%, spegnimento al 10%). Le percentuali
// sono quelle del misuratore dell'AXP2101 (registro 0xA4, batteria.c), le stesse della riga di stato e di "batt" al PC.
// Avviso: scritta sullo schermo e vibrazione UNA volta per discesa (in ogni modalita': e' la batteria, non una risposta); si
// riarma in carica o risalendo a BATTERIA_RIARMO_PERCENTO (5 punti sopra: una percentuale che balla fra 20 e 21 non ripete).
#define BATTERIA_RIARMO_PERCENTO   (BATTERIA_BASSA_PERCENTO + 5)
// Spegnimento: a BATTERIA_SPEGNI_PERCENTO o sotto, non in carica e senza cavo, per BATTERIA_SPEGNI_LETTURE letture di fila
// (una ogni 30 s, LETTURA_BATTERIA_OGNI), mai prima di BATTERIA_SPEGNI_DOPO_MS dall'avvio e mai mentre si scarica un
// aggiornamento: una lettura sbagliata non spegne, e un orologio riacceso col cavo resta acceso. BATTERIA_SPEGNI_MV_MAX: con la
// tensione sopra (millivolt, registri 0x34-0x35) la cella e' tutt'altro che vuota e la percentuale e' sbagliata (una cella al
// litio a 3,8 V e' intorno a meta').
#define BATTERIA_SPEGNI_PERCENTO   10
#define BATTERIA_SPEGNI_LETTURE    3
#define BATTERIA_SPEGNI_DOPO_MS    60000
#define BATTERIA_SPEGNI_MV_MAX     3800
#define BATTERIA_SPEGNI_AVVISO_MS  4000   // il tempo di leggere "mi spengo"
static int batt_percento = -1;
// Schermo: si spegne dopo SCHERMO_SPENTO_DOPO_MS senza tocchi (25/11/2026, batteria). Assoluta: e' il tempo di lettura
// di una riga dello schermo; diventera' una preferenza impostabile dall'app. PWR a schermo acceso lo spegne subito.
// Controllo ogni VEGLIA_PASSO_MS.
// Lo riaccende SOLO il tasto PWR (richiesta del 29/11/2026: "voglio togliere l'impostazione che quando tocco lo schermo si
// accende, lo accendero' solo col tastino power"). Un tocco a schermo spento non fa niente (il velo lo assorbe), una risposta o
// un messaggio del PC si scrivono sullo schermo spento e si vedono alla prossima accensione. Due eccezioni volute: la fascia
// "Ti ascolto" mentre BOOT registra (serve a sapere da quanto ascolta) e una richiesta di approvazione NUOVA (altrimenti chi
// porta l'orologio non sa che deve guardare).
#define SCHERMO_SPENTO_DOPO_MS 60000   // 60 s, scelta del 03/12/2026 (erano 30 s dal 25/11/2026; 15 s era troppo poco)
#define VEGLIA_PASSO_MS        200
// A schermo spento (20/12/2026, batteria): meno letture I2C e meno risvegli. PWR non si perde: il chip della batteria tiene
// la pressione finche' non la si legge (batteria_tasto_pwr).
#define VEGLIA_SPENTO_MS       400
#define TASTO_BOOT             GPIO_NUM_0
static volatile bool schermo_spento = false;
static lv_obj_t *velo = NULL;   // copre tutto a schermo spento e assorbe i tocchi: non riaccende (29/11/2026), cosi' non arrivano ai tasti sotto
static bool batt_in_carica = false;
static int batt_mv = -1;   // tensione in millivolt, -1 = non letta
// Misura della batteria (25/11/2026, PROTOCOLLO.md del PC, "Batteria"): ogni messaggio al PC porta "batt" (percentuale,
// carica, tensione, schermo acceso adesso, secondi di schermo acceso e secondi dall'avvio, versione).
// Dal 29/11/2026 NON c'e' piu' il rapporto autonomo ogni 10 minuti ({"t":"batteria"} mandato da solo): "inutile, lo deve fare
// semmai solo quando comunica per altro di necessario". La batteria viaggia dentro i messaggi che l'orologio manda gia' per altro.
// Un messaggio con "batt" in coda: il piu' lungo (aggiorna, 75 caratteri) piu' "batt" (al massimo circa 170 dal 13/12/2026).
#define RICHIESTA_CON_BATTERIA 320
// Sonno leggero (20/12/2026): secondi passati a dormire e risvegli, dall'avvio. Li scrive solo uscito_dal_sonno (compito IDLE),
// a 32 bit per leggerli interi da un altro compito.
static volatile uint32_t sonno_s = 0, risvegli = 0;
static volatile uint32_t acceso_ms = 0;    // millisecondi di schermo acceso dall'avvio, fino all'ultimo spegnimento
static volatile uint32_t acceso_dal = 0;   // quando si e' acceso l'ultima volta (all'avvio e' acceso)
// Cosa resta acceso (13/12/2026, consumo da capire): millisecondi dall'avvio col processore a 240 MHz, con la radio wifi accesa e
// col telefono collegato in Bluetooth. Li somma `ritocco` a ogni giro (2 s: l'errore e' di un giro), vanno al PC in "batt".
static uint32_t veloce_tot_ms = 0, wifi_tot_ms = 0, telefono_tot_ms = 0;

// 160 (29/11/2026, era 96): ci sta "approva" con id e segreto (circa 132 caratteri).
typedef struct { char json[160]; } richiesta_t;

static uint32_t adesso_ms(void) { return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS); }

// Programma nuovo in prova (21/12/2026): tiene wifi e processore solo nei primi PROVA_WIFI_MS dall'avvio (il Bluetooth parte comunque, 24/12/2026).
// Prima li teneva senza limite finche' il PC non rispondeva: senza rete la wifi cercava per ore (l'icona con la wifi spenta).
// Dopo, la conferma arriva col primo scambio normale (wifi o telefono); se si riavvia prima, torna il programma precedente.
#define PROVA_WIFI_MS (10 * 60 * 1000)
static bool prova_tiene(void) { return aggiorna_in_prova() && adesso_ms() < PROVA_WIFI_MS; }
// L'Aggiorna di dialogo ha acceso la wifi spenta dalle Impostazioni (rete_forza): per wifi_motivo.
static volatile bool wifi_per_aggiorna = false;

// Vero mentre l'orologio lavora per la voce (BOOT premuto, invio, attesa della risposta, scaricamento, ascolto): la
// telemetria (telemetria.c) aspetta che finisca, cosi' non apre connessioni mentre servono memoria e tempo ai microfoni e
// all'altoparlante. Lo scrive solo il compito della voce (parla).
static volatile bool voce_occupata = false;
// Attesa della risposta senza radio (19/12/2026, batteria): vero mentre `parla` segue un messaggio gia' inviato e non fa altro
// (non registra, non manda, non chiede lo stato in quel momento). A schermo spento allora la wifi si spegne fra una richiesta di
// stato e l'altra e il processore resta a 80 MHz (ritocco, veglia). Lo scrive solo `parla`.
static volatile bool voce_in_attesa = false;
// Controllo periodico (19/12/2026): fino a questo istante le richieste di fondo (punto, richieste, approvatore, visto) possono
// riaccendere la wifi; fuori da qui partono solo se la wifi e' gia' collegata o il telefono e' pronto (dialogo). Lo scrive ritocco.
static volatile uint32_t controllo_fino_ms = 0;
// Quando lo schermo si e' spento l'ultima volta (ms dall'avvio): il Bluetooth va a riposo poco dopo (ritocco).
static volatile uint32_t spento_dal_ms = 0;
// Vero mentre `parla` usa l'altoparlante (risposta letta): microfoni e altoparlante sono lo stesso codec, e
// `orecchio` aspetta che si chiuda prima di registrare (28/11/2026).
static volatile bool audio_in_uso = false;
// Vero mentre si scarica un aggiornamento: la schermata Wifi (wifi_schermo.c) non si apre, fermerebbe la rete.
static volatile bool scarico_in_corso = false;

// ---- motorino --------------------------------------------------------------------------------------

static void motore(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t ms = 0;
        xTaskNotifyWait(0, UINT32_MAX, &ms, portMAX_DELAY);
        if (ms > MOTORE_MAX_MS) ms = MOTORE_MAX_MS;
        gpio_set_level(MOTORE, 1);
        vTaskDelay(pdMS_TO_TICKS(ms));
        gpio_set_level(MOTORE, 0);
    }
}

static void vibra(uint32_t ms) { if (compito_motore) xTaskNotify(compito_motore, ms, eSetValueWithOverwrite); }

static void vibra_due(void) { vibra(90); vTaskDelay(pdMS_TO_TICKS(220)); vibra(90); }

// ---- schermo (le funzioni *_bloccato vanno chiamate con il blocco di LVGL preso) --------------------

static void visibile(lv_obj_t *o, bool si)
{
    if (si) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

// In linea col PC: dalla wifi o, dal 07/12/2026, dal telefono (08/12/2026: con la wifi spenta e' l'unica via).
static bool in_linea_rete(void) { return rete_fase() == RETE_COLLEGATA || telefono_pronto(); }

static void aggiorna_bloccato(void)
{
    // 13/12/2026: un'icona per via, solo se davvero collegata (wifi: una rete qualsiasi; Bluetooth: telefono abbinato e in
    // ascolto). Senza nessuna delle due, stato esplicito (wifi in collegamento/errore, BT non pronto, scollegato).
    const rete_fase_t f = rete_fase();
    const bool wifi = f == RETE_COLLEGATA, bt = telefono_pronto();
    const char *prob = rete_problema();
    const char *manc = telefono_mancante();
    const char *r = wifi && bt ? LV_SYMBOL_WIFI "  " LV_SYMBOL_BLUETOOTH : wifi ? LV_SYMBOL_WIFI : bt ? LV_SYMBOL_BLUETOOTH
                  : f == RETE_IN_COLLEGAMENTO ? (prob ? "wifi: errore" : "wifi...")
                  : manc ? "BT non pronto" : "scollegato";
    char batt[16] = "--%";
    if (batt_percento >= 0) snprintf(batt, sizeof batt, "%d%%%s", batt_percento, batt_in_carica ? "+" : "");
    // 21/12/2026: con la radio wifi accesa si dice anche perche' (wifi_motivo, scritto da `ritocco`).
    const char *m = wifi_motivo;
    if ((f == RETE_IN_COLLEGAMENTO || f == RETE_COLLEGATA) && m && !(f == RETE_IN_COLLEGAMENTO && prob))
        lv_label_set_text_fmt(etichetta_stato, "%s   %s  wifi: %s", batt, r, m);
    else lv_label_set_text_fmt(etichetta_stato, "%s   %s", batt, r);
    bool bassa = batt_percento >= 0 && batt_percento <= BATTERIA_BASSA_PERCENTO && !batt_in_carica;
    lv_obj_set_style_text_color(etichetta_stato, lv_color_hex(bassa ? COLORE_BATT_BASSA : COLORE_STATO), 0);
    time_t adesso = time(NULL);
    struct tm t;
    localtime_r(&adesso, &t);
    const bool ora_valida = t.tm_year + 1900 >= 2025;
    if (ora_valida) lv_label_set_text_fmt(etichetta_ora, "%02d:%02d", t.tm_hour, t.tm_min);
    else lv_label_set_text(etichetta_ora, "--:--");   // ora non ancora presa dal wifi
    bool abbinato = memoria_abbinato();
    if (!abbinato) {
        lv_label_set_text(etichetta_messaggio, "Da abbinare: collega il cavo e apri\nsmart-AI > Impostazioni > Orologio");
    }
    // A mezzanotte (la scadenza detta dal PC) lo schermo torna bloccato da solo; senza ora valida decide la prossima risposta del PC.
    if (sbloccato && scade_s > 0 && ora_valida && (int64_t)adesso >= scade_s) {
        sbloccato = false;
        scade_s = 0;
        if (abbinato) lv_label_set_text(etichetta_messaggio, TESTO_BLOCCATO);
    }
    if (!(abbinato && sbloccato)) in_impostazioni = false;   // bloccato: le Impostazioni si chiudono con lo schermo
    if (in_emily && !in_impostazioni) emily_esci_bloccato();   // e con loro Emily
    if (assistente) visibile(assistente, abbinato && sbloccato && !in_impostazioni);
    if (impostazioni) visibile(impostazioni, abbinato && sbloccato && in_impostazioni && !in_emily);
    if (emily) visibile(emily, abbinato && sbloccato && in_emily);
    // Fila in alto (21/12/2026): con i tre tasti l'ora va a sinistra, sulla stessa riga; senza, torna in mezzo.
    const bool fila_alta = abbinato && sbloccato && !in_impostazioni;
    if (tasto_ingranaggio) visibile(tasto_ingranaggio, fila_alta);   // dentro c'e' Indietro
    if (tasto_aggiorna) visibile(tasto_aggiorna, fila_alta);
    if (tasto_ferma) visibile(tasto_ferma, fila_alta);
    static int ora_a_sinistra = -1;   // si sposta solo quando cambia: niente ridisegni inutili
    if (ora_a_sinistra != (int)fila_alta) {
        ora_a_sinistra = fila_alta;
        if (fila_alta) lv_obj_align(etichetta_ora, LV_ALIGN_TOP_LEFT, ORA_SINISTRA_X, 32);
        else lv_obj_align(etichetta_ora, LV_ALIGN_TOP_MID, 0, 32);
    }
    if (griglia) visibile(griglia, abbinato && !sbloccato);   // il gesto serve solo da bloccato (e da abbinato)
    if (pannello_voce && !(abbinato && sbloccato)) visibile(pannello_voce, false);
}

// Schermo spento davvero (passo 2 del piano batteria, 25/11/2026; riportato sul codice del 29/11/2026). Prima lo spegnimento
// era solo luminosita' a zero: il pannello restava acceso e LVGL ridisegnava ogni 2 s la riga di stato. Ora, spegnendo:
// luminosita' a zero, pannello a riposo (bsp_display_sleep, aggiunta nostra al pacchetto della scheda, components/LEGGIMI.md)
// e LVGL senza ridisegni (lv_display_enable_invalidation, lv_display.h di LVGL 9.5.0: le etichette cambiano solo in
// memoria). Riaccendendo: pannello sveglio, riga di stato aggiornata, tutto da ridisegnare e solo dopo la luce (niente
// lampo dell'immagine vecchia); la luce la accende ridisegnato() a fine ridisegno (LV_EVENT_REFR_READY, nel compito di
// LVGL), e se l'evento non arriva veglia la accende dopo LUCE_RISERVA_MS.
// Il riposo e il risveglio del pannello tengono il blocco di LVGL per circa 120 ms (bsp_display_sleep): per questo il
// registratore (`orecchio`) non prende mai quel blocco mentre registra (continua_registrazione) e BOOT ascolta subito anche a
// schermo spento; la fascia "Ti ascolto" la scrive veglia.
// Touch (dal 29/11/2026 non sveglia piu' lo schermo): dal 21/12/2026 (batteria) a riposo a schermo spento con
// bsp_touch_sleep, aggiunta nostra al pacchetto della scheda (fonti li', components/LEGGIMI.md): hibernate, circa 10 uA contro
// 30 uA in scansione rada e 1,5 mA se qualcosa lo tocca (al polso). Si sveglia prima del pannello (circa 90 ms in piu'
// all'accensione); se non risponde lo si scrive nel registro e il touch resta muto fino alla prossima accensione dello schermo.
// Se il pannello non risponde al comando, lo si scrive nel registro e si va avanti come prima (solo luce a zero).
#define LUCE_RISERVA_MS 300
static volatile bool luce_al_ridisegno = false;   // vero fra il risveglio del pannello e la luce accesa

static void ridisegnato(lv_event_t *e)   // evento del display, nel compito di LVGL: blocco gia' preso
{
    (void)e;
    if (!luce_al_ridisegno) return;
    luce_al_ridisegno = false;
    bsp_display_backlight_on();
}

// LVGL a schermo spento (20/12/2026, batteria): fermi il contatore a 5 ms del pacchetto (lvgl_port_stop) e il giro di ridisegno
// (ogni 33 ms), che terrebbero sveglio il chip. Il tempo di LVGL viene da FreeRTOS (lv_tick_set_cb in app_main), quindi scorre
// lo stesso; gli altri timer di LVGL restano accesi (la schermata Wifi) e il compito di LVGL si sveglia al piu' ogni
// LVGL_SONNO_MAX_MS. Il touch lavora a interruzione (esp_lvgl_port) e non sveglia il chip dal sonno leggero.
// Dal 20/12/2026 (risvegli, misura a580482: 12 al secondo) anche timer_conferma (ogni 500 ms) si ferma a schermo spento: rimette
// solo le scritte "Si'" scadute, e lo fa al primo giro dopo l'accensione. All'accensione il compito di LVGL si sveglia subito
// (lvgl_port_task_wake), senza aspettare la fine del suo sonno.
#define LVGL_SONNO_MAX_MS 500   // valore del pacchetto: 10 s rendeva il tocco lento e scattoso a schermo acceso
static lv_timer_t *conferma_timer = NULL;   // timer_conferma, creato in disegna()

static void lvgl_lento(bool si)
{
    lv_timer_t *ridisegno = lv_display_get_refr_timer(lv_display_get_default());
    if (si) {
        if (lvgl_port_stop() != ESP_OK) { ESP_LOGW(TAG, "LVGL: contatore non fermato"); return; }
        lv_timer_enable(true);   // lvgl_port_stop li ferma tutti: senza, il compito di LVGL girerebbe ogni 2 ms
        if (ridisegno) lv_timer_pause(ridisegno);
        if (conferma_timer) lv_timer_pause(conferma_timer);
    } else {
        if (ridisegno) lv_timer_resume(ridisegno);
        if (conferma_timer) lv_timer_resume(conferma_timer);
        if (lvgl_port_resume() != ESP_OK) ESP_LOGW(TAG, "LVGL: contatore non ripartito");
        lvgl_port_task_wake(LVGL_PORT_EVENT_USER, NULL);   // il compito puo' dormire fino a LVGL_SONNO_MAX_MS
    }
}

// A schermo spento `parla` e `ritocco` dormono a lungo (20/12/2026, risvegli): li svegliano subito lo schermo che si accende
// e BOOT premuto (orecchio), cioe' gli eventi a cui prima rispondevano entro 200 ms e 2 s.
static TaskHandle_t compito_parla = NULL, compito_ritocco = NULL;

static void sveglia_compiti(void)
{
    if (compito_parla) xTaskNotifyGive(compito_parla);
    if (compito_ritocco) xTaskNotifyGive(compito_ritocco);
}

static void accendi_bloccato(void)
{
    if (!schermo_spento) return;
    lvgl_lento(false);
    // Touch lasciato senza hibernate/reset (22/12/2026): il reset con registri FT5x06 generici rallentava e alterava il tocco per ~0,05 mA.
    if (bsp_display_sleep(false) != ESP_OK) ESP_LOGW(TAG, "pannello: risveglio non riuscito");
    lv_display_enable_invalidation(NULL, true);
    lv_obj_add_flag(velo, LV_OBJ_FLAG_HIDDEN);
    aggiorna_bloccato();                      // ora e batteria di adesso, non di quando si e' spento
    lv_obj_invalidate(lv_screen_active());
    luce_al_ridisegno = true;                 // la luce la accende ridisegnato(), a schermo ridisegnato
    lv_display_trigger_activity(NULL);
    acceso_dal = adesso_ms();
    schermo_spento = false;
    punto_da_chiedere = true;   // la schermata dell'assistente si aggiorna appena lo schermo si riaccende
    sveglia_compiti();          // dopo schermo_spento = false: si svegliano col passo di schermo acceso
}

static void spegni_bloccato(void)
{
    if (schermo_spento) return;
    luce_al_ridisegno = false;   // spento prima del ridisegno: la luce resta spenta
    lv_obj_remove_flag(velo, LV_OBJ_FLAG_HIDDEN);
    bsp_display_backlight_off();
    lv_display_enable_invalidation(NULL, false);
    if (bsp_display_sleep(true) != ESP_OK) ESP_LOGW(TAG, "pannello: riposo non riuscito");
    lvgl_lento(true);
    acceso_ms += adesso_ms() - acceso_dal;
    spento_dal_ms = adesso_ms();
    schermo_spento = true;
}

// Secondi di schermo acceso dall'avvio, compreso il tratto in corso. Si legge senza il blocco di LVGL: sono interi a 32
// bit, e una lettura a cavallo di un'accensione sbaglia al piu' di qualche millisecondo.
static uint32_t secondi_acceso(void)
{
    uint32_t ms = acceso_ms;
    if (!schermo_spento) ms += adesso_ms() - acceso_dal;
    return ms / 1000;
}

// Aggiunge "batt" a un messaggio per il PC (`json` finisce con '}'), in `fuori`. Se la batteria non e' ancora stata
// letta, o non c'e' posto, torna il messaggio com'era. I secondi dall'avvio vengono dal contatore di FreeRTOS: dopo 49
// giorni senza riavvio ricominciano da zero e il PC lo tratta come un riavvio (un tratto in meno, niente di sbagliato).
static const char *con_batteria(const char *json, char *fuori, size_t cap)
{
    size_t n = strlen(json);
    if (batt_percento < 0 || n < 2 || json[n - 1] != '}') return json;
    // Dal 20/12/2026: secondi nel sonno leggero (l) e risvegli dal sonno (r), dall'avvio (uscito_dal_sonno).
    int k = snprintf(fuori, cap, "%.*s,\"batt\":{\"p\":%d,\"c\":%d,\"mv\":%d,\"s\":%d,\"a\":%lu,\"u\":%lu,\"f\":%lu,\"w\":%lu,\"b\":%lu,"
                     "\"l\":%lu,\"r\":%lu,\"v\":\"%.24s\"}}",
                     (int)(n - 1), json, batt_percento, batt_in_carica ? 1 : 0, batt_mv, schermo_spento ? 0 : 1,
                     (unsigned long)secondi_acceso(), (unsigned long)(xTaskGetTickCount() / configTICK_RATE_HZ),
                     (unsigned long)(veloce_tot_ms / 1000), (unsigned long)(wifi_tot_ms / 1000),
                     (unsigned long)(telefono_tot_ms / 1000), (unsigned long)sonno_s, (unsigned long)risvegli,
                     esp_app_get_description()->version);
    if (k < 0 || (size_t)k >= cap) return json;
    return fuori;
}

// Scrive nella fascia di stato. A schermo spento il testo cambia solo in memoria e si vede alla prossima accensione (col tasto
// PWR): una risposta o un messaggio del PC non riaccendono piu' lo schermo (29/11/2026).
static void messaggio(const char *testo)
{
    bsp_display_lock(0);
    lv_label_set_text(etichetta_messaggio, testo);
    aggiorna_bloccato();
    bsp_display_unlock();
}

// Un errore sullo schermo, nella riga di messaggio: va anche al PC (telemetria.c), cosi' chi guarda l'orologio non deve riferirlo.
static void errore_msg(const char *origine, const char *testo)
{
    telemetria_errore(origine, testo);
    messaggio(testo);
}

// La fascia di stato della voce (registro, invio, attendo, errori): una zona piccola sopra il pannello, che lascia in vista l'ultima
// risposta e i suoi tempi. `sveglia`: riaccende lo schermo. Il pannello non si apre e non si chiude: lo apre la risposta nuova.
__attribute__((noinline)) static void stato_voce(const char *testo, bool sveglia)   // noinline: niente analisi sulle stringhe fisse (-Werror)
{
    char riga[FASCIA_MAX_CAR + 1];   // cio' che la fascia non fa stare (l'errore intero) esce comunque verso il PC: errore_voce()
    const size_t n = strlen(testo);
    if (n > FASCIA_MAX_CAR) {
        memcpy(riga, testo, FASCIA_MAX_CAR - 3);
        memcpy(riga + FASCIA_MAX_CAR - 3, "...", 4);
    } else {
        memcpy(riga, testo, n + 1);
    }
    bsp_display_lock(0);
    lv_label_set_text(etichetta_messaggio, riga);
    if (sveglia && !schermo_spento) lv_display_trigger_activity(NULL);   // schermo gia' acceso: resta acceso un po' di piu'; spento non si riaccende
    bsp_display_unlock();
}

// Un errore nella fascia di stato, e al PC con tutto il testo (la fascia ne mostra l'inizio).
static void errore_voce(const char *origine, const char *testo)
{
    telemetria_errore(origine, testo);
    stato_voce(testo, true);
}

// Ripiego sulla wifi col solo Bluetooth (24/12/2026, rete_avviso_ripiego): solo per un giro di voce, e dichiarato. Vibra, lo
// scrive nella fascia e lo segna al PC come errore con la causa. Fuori dalla voce false: il messaggio aspetta il telefono.
static bool ripiego_wifi(const char *causa)
{
    if (!voce_occupata) return false;
    char riga[128];
    snprintf(riga, sizeof riga, "voce in wifi: %s", causa);
    telemetria_errore("bt", riga);
    vibra(300);
    stato_voce("Bluetooth non collegato: uso la wifi", true);
    return true;
}

// Il pannello della voce con la risposta. `sveglia`: mostra il pannello (risposta arrivata); con lo schermo spento il pannello
// si apre in memoria e lo schermo NON si riaccende (dal 29/11/2026 solo PWR lo accende): la risposta si vede alla prossima
// accensione. Senza, cambia solo il testo: un pannello chiuso con Chiudi resta chiuso fino alla risposta.
static void mostra_voce(const char *testo, bool sveglia)
{
    bsp_display_lock(0);
    lv_label_set_text(testo_voce, testo);
    if (sveglia) {
        if (!schermo_spento) lv_display_trigger_activity(NULL);
        visibile(pannello_voce, true);
        lv_obj_scroll_to_y(pannello_voce, 0, LV_ANIM_OFF);
    }
    bsp_display_unlock();
}

// Lo sblocco e' riuscito (con la frase, con il gesto o perche' il PC dice che e' gia' sbloccato): da qui lo schermo e' quello
// dell'assistente. 29/11/2026, difetto riferito: dopo uno sblocco con la frase giusta il tasto Aggiorna non compariva subito. Causa:
// dopo un rifiuto un pannello fisso (pannello_fisso, ora tolto: il rifiuto sta nella fascia) restava sopra la schermata, e la
// schermata dell'assistente si mostrava solo al giro di `ritocco`, fino a 2 s dopo. Qui si mostra subito, a ogni sblocco riuscito.
// Va chiamata da un compito (dialogo, voce), mai da una callback di LVGL.
static void sblocco_riuscito(void)
{
    sbloccato = true;
    punto_da_chiedere = true;
    bsp_display_lock(0);
    aggiorna_bloccato();
    bsp_display_unlock();
}

static volatile bool ferma_ascolto = false;   // la risposta letta (piu' sotto, "risposta a voce"): Chiudi la ferma
static void tocco_chiudi_voce(lv_event_t *e) { (void)e; ferma_ascolto = true; visibile(pannello_voce, false); }   // callback di LVGL: blocco gia' preso

static const char *nome_modalita(int k)
{
    return k == MODALITA_SILENZIOSO ? "Silenzioso" : k == MODALITA_VOLUME ? "Volume" : "Vibrazione";
}

// Tasto della modalita' del suono, nelle Impostazioni (callback di LVGL, blocco gia' preso): la successiva, salvata subito. Il
// segno: niente in Silenzioso, una vibrazione in Vibrazione, una breve in Volume (che poi si sente).
static void silenzio_icona_bloccato(void);

static void tocco_modalita(lv_event_t *e)
{
    (void)e;
    const int k = modalita == MODALITA_SILENZIOSO ? MODALITA_VIBRAZIONE : modalita == MODALITA_VIBRAZIONE ? MODALITA_VOLUME : MODALITA_SILENZIOSO;
    modalita = k;
    memoria_imposta_modalita(k);
    lv_label_set_text_fmt(tasto_modalita_testo, "Suono: %s", nome_modalita(k));
    silenzio_icona_bloccato();
    if (k == MODALITA_VIBRAZIONE) vibra(90);
    else if (k == MODALITA_VOLUME) vibra(30);
}

static const char *nome_consumo(int k)
{
    return k == CONSUMO_IN_ASCOLTO ? "Ascolto 15m" : "Risparmio 1h";
}

// Tasto della modalita' di consumo, nelle Impostazioni (callback di LVGL, blocco gia' preso): l'altra, salvata subito. Una
// vibrazione breve in "In ascolto" (che a schermo spento chiede le richieste ogni 30 s: costa batteria), nessuna in Risparmio.
static void tocco_consumo(lv_event_t *e)
{
    (void)e;
    const int k = consumo == CONSUMO_RISPARMIO ? CONSUMO_IN_ASCOLTO : CONSUMO_RISPARMIO;
    consumo = k;
    memoria_imposta_consumo(k);
    lv_label_set_text_fmt(tasto_consumo_testo, "Consumo: %s", nome_consumo(k));
    if (k == CONSUMO_IN_ASCOLTO) vibra(60);
}

// "Volume: 70%" (al massimo 13 caratteri).
// Nella V (23/12/2026 sera) Volume 0% e' il muto: Suono non e' Volume e la risposta non si legge da sola.
static void scrivi_volume(char *testo, size_t cap, int k)
{
    snprintf(testo, cap, "Volume: %d%%", VARIANTE_V && modalita != MODALITA_VOLUME ? 0 : VOLUME_LIVELLI[k]);
}

// Tasto del volume, nelle Impostazioni (callback di LVGL, blocco gia' preso): il livello dopo (dal massimo si torna al minimo),
// salvato subito, come la velocita'. Una vibrazione breve e, se si puo', il bip di prova (lo suona `parla`).
static void tocco_volume(lv_event_t *e)
{
    (void)e;
    if (VARIANTE_V) {   // 0%, poi i livelli dal piu' basso al massimo, poi di nuovo 0%
        if (modalita != MODALITA_VOLUME) { modalita = MODALITA_VOLUME; livello_volume = 0; }
        else if (livello_volume + 1 >= VOLUME_N) modalita = MODALITA_VIBRAZIONE;
        else livello_volume = livello_volume + 1;
        memoria_imposta_modalita(modalita);
        silenzio_icona_bloccato();
    }
    const int k = VARIANTE_V ? livello_volume : (livello_volume + 1) % VOLUME_N;
    livello_volume = k;
    voce_volume = VOLUME_LIVELLI[k];
    memoria_imposta_volume(k);
    char testo[24];
    scrivi_volume(testo, sizeof testo, k);
    lv_label_set_text(tasto_volume_testo, testo);
    vibra(30);
    if (modalita != MODALITA_SILENZIOSO && !(VARIANTE_V && modalita != MODALITA_VOLUME)) prova_volume_richiesta = true;
}

// ---- Ripeti e Ferma (29/11/2026, rifatti il 21/12/2026) --------------------------------------------------------
// Due coppie: per il punto (QUALE_PUNTO) la freccia e l'altoparlante della fila in alto, sulla riga dell'ora; per la risposta
// (QUALE_RISPOSTA) gli stessi due tasti in fondo al pannello della voce. La freccia legge da capo, anche da fermo; se sta
// leggendo ferma la lettura e ne chiede una nuova (la voce si riscarica). L'altoparlante ferma e basta, senza ripresa: per
// riascoltare si tocca la freccia; da fermo e' spento. La velocita' si sceglie nelle Impostazioni.
// Alti almeno 44 px (un dito). Le callback girano nel compito di LVGL col blocco preso.
#define QUALE_PUNTO    0
#define QUALE_RISPOSTA 1
static const char *const VELOCITA_PC[VELOCITA_N] = { "1", "1.25", "1.5", "2" };          // il campo "v" di voce_audio
static const char *const VELOCITA_SCRITTA[VELOCITA_N] = { "1x", "1,25x", "1,5x", "2x" };
typedef struct { lv_obj_t *ripeti, *ferma; } tasti_voce_t;
static tasti_voce_t tasti_voce[2];
static volatile bool punto_ascolta_richiesta = false;   // la voce del punto, chiesta a `parla`
static char punto_id_ascolta[33];
// Aggiornami con un riepilogo vecchio (21/12/2026): il PC risponde senza_audio perche' l'id chiesto non e' piu' il suo punto
// (orologio_voce.mjs, audio). Allora si chiede il punto nuovo e, se arriva entro PUNTO_RILEGGI_MS con un id diverso, lo si
// legge una volta sola. `punto_rileggi_dal` (0 = no) e l'id vecchio li scrive `parla`, li legge e azzera il dialogo.
#define PUNTO_RILEGGI_MS 35000
static volatile uint32_t punto_rileggi_dal = 0;
static char punto_rileggi_id[33];
static volatile bool punto_ritentato = false;   // la prossima lettura del punto e' gia' il secondo tentativo
// Aggiornami come aggiornamento vero (21/12/2026): il tocco chiede prima il riepilogo al PC e legge quello che arriva.
// `punto_aggiorna_dal` (0 = no): da quando si aspetta. Senza risposta entro PUNTO_RILEGGI_MS, o con un errore, si legge quello
// sullo schermo. Nessuna radio in piu': e' la stessa richiesta "punto" che `ritocco` fa comunque a schermo acceso.
static volatile uint32_t punto_aggiorna_dal = 0;

// Spento o acceso un tasto (spento: piu' tenue e non risponde ai tocchi). Col blocco di LVGL preso.
static void abilita(lv_obj_t *o, bool si)
{
    if (!o) return;
    if (si) lv_obj_remove_state(o, LV_STATE_DISABLED);
    else lv_obj_add_state(o, LV_STATE_DISABLED);
}

// Gli stati dei tasti, da leggendo e velocita. Col blocco di LVGL preso.
static void aggiorna_tasti_voce_bloccato(void)
{
    if (tasto_velocita_testo) lv_label_set_text_fmt(tasto_velocita_testo, "Velocita' lettura: %s", VELOCITA_SCRITTA[velocita]);
}

static bool spedisci(const char *json);

// L'attesa di Aggiornami finita senza risposta: si segnala l'errore invece di restare fermi.
static void punto_aggiorna_scaduto(void)
{
    if (!punto_aggiorna_dal) return;
    punto_aggiorna_dal = 0;
    stato_voce("Riepilogo non aggiornato: controlla il collegamento", false);
}

static void tocco_ripeti(lv_event_t *e)
{
    const int q = (int)(intptr_t)lv_event_get_user_data(e);
    if (VARIANTE_V) {   // 23/12/2026 sera: niente riepilogo nella V, la freccia in alto rilegge l'ultima risposta di Vido
        if (!ascoltabile) { lv_label_set_text(etichetta_messaggio, "Niente da rileggere"); vibra(250); return; }
        ascolta_richiesta = true;
        vibra(30);
        if (leggendo) ferma_ascolto = true;
        return;
    }
    if (q == QUALE_PUNTO) {
        if (leggendo) ferma_ascolto = true;
        if (!telefono_pronto() && !rete_attiva()) {
            const char *m = telefono_mancante();
            lv_label_set_text(etichetta_messaggio, m ? m : "Bluetooth non collegato e wifi spenta");
            vibra(250);
            return;
        }
        punto_aggiorna_dal = adesso_ms() | 1;
        punto_da_chiedere = false;
        lv_label_set_text(etichetta_messaggio, in_linea_rete() ? "Aggiorno il riepilogo..." : "Collego la wifi per aggiornare...");
        if (!spedisci("{\"t\":\"punto\"}")) {
            punto_aggiorna_dal = 0;
            lv_label_set_text(etichetta_messaggio, "Occupato: riprova fra un attimo");
            vibra(250);
            return;
        }
        sveglia_compiti();
        vibra(30);
        return;
    } else {
        if (!ascoltabile) return;
        ascolta_richiesta = true;
    }
    vibra(30);
    if (leggendo) ferma_ascolto = true;   // da capo: la lettura in corso si chiude
}

static void tocco_silenzio(lv_event_t *e);    // piu' sotto, col resto del Silenzioso

// L'altoparlante (21/12/2026, al posto di Pausa; chiarito dal proprietario lo stesso giorno): durante una lettura la ferma, senza
// ripresa (per riascoltare la freccia); fuori da una lettura passa fra voce (gli aggiornamenti si leggono da soli) e silenzioso
// (solo schermo). L'icona dice lo stato: altoparlante o altoparlante barrato.
static void tocco_ferma(lv_event_t *e)
{
    if (leggendo) { ferma_ascolto = true; vibra(30); return; }
    if (VARIANTE_V) {   // 23/12/2026 sera: nella V muto o voce si decide qui (Volume 0% o il livello salvato), niente al PC
        modalita = modalita == MODALITA_VOLUME ? MODALITA_VIBRAZIONE : MODALITA_VOLUME;
        memoria_imposta_modalita(modalita);
        char testo[24];
        scrivi_volume(testo, sizeof testo, livello_volume);
        if (tasto_volume_testo) lv_label_set_text(tasto_volume_testo, testo);
        silenzio_icona_bloccato();
        lv_label_set_text(etichetta_messaggio, modalita == MODALITA_VOLUME ? "Voce accesa" : "Voce spenta (Volume 0%)");
        vibra(30);
        return;
    }
    tocco_silenzio(e);
}

static void tocco_velocita(lv_event_t *e)
{
    (void)e;
    velocita = (velocita + 1) % VELOCITA_N;
    memoria_imposta_velocita(velocita);
    vibra(30);
    aggiorna_tasti_voce_bloccato();
}

static lv_obj_t *tasto_voce_w(lv_obj_t *genitore, const char *testo, int larghezza, bool primario, lv_event_cb_t cb, int q, lv_obj_t **scritta)
{
    lv_obj_t *b = lv_button_create(genitore);
    lv_obj_set_size(b, larghezza, 52);
    lv_obj_set_style_radius(b, 26, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(primario ? COLORE_ORO : COLORE_TASTO), 0);
    lv_obj_set_style_border_width(b, primario ? 0 : 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(COLORE_BORDO), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)q);
    lv_obj_t *s = lv_label_create(b);
    lv_label_set_text(s, testo);
    lv_obj_set_style_text_font(s, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s, lv_color_hex(primario ? COLORE_SU_ORO : COLORE_TESTO), 0);
    lv_obj_center(s);
    if (scritta) *scritta = s;
    return b;
}

static lv_obj_t *tasto_voce(lv_obj_t *genitore, const char *testo, lv_event_cb_t cb, int q, lv_obj_t **scritta)
{
    return tasto_voce_w(genitore, testo, 118, false, cb, q, scritta);
}

// La fila della risposta in `genitore` (una colonna flex): freccia e altoparlante, come in alto. Col blocco di LVGL preso.
// La fila del punto non sta piu' qui: e' sulla riga dell'ora (disegna, 21/12/2026).
static void crea_tasti_voce(lv_obj_t *genitore, int q)
{
    tasti_voce_t *t = &tasti_voce[q];
    lv_obj_t *fila = lv_obj_create(genitore);
    lv_obj_remove_style_all(fila);
    lv_obj_set_size(fila, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(fila, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(fila, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(fila, 40, 0);   // lontani abbastanza da non toccare quello accanto
    lv_obj_remove_flag(fila, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(fila, LV_OBJ_FLAG_SCROLLABLE);
    t->ripeti = tasto_voce_w(fila, LV_SYMBOL_REFRESH, 96, true, tocco_ripeti, q, NULL);
    t->ferma = tasto_voce_w(fila, LV_SYMBOL_VOLUME_MAX, 96, false, tocco_ferma, q, NULL);
    abilita(t->ripeti, false);
    silenzio_icona_bloccato();   // altoparlante sempre attivo: ferma la lettura o passa fra voce e silenzioso
}

// Un tasto rotondo della fila in alto, con un'icona dei caratteri Montserrat di LVGL. Col blocco di LVGL preso.
static lv_obj_t *tasto_alto(lv_obj_t *schermo, int x, const char *icona, bool oro, lv_event_cb_t cb, int q)
{
    lv_obj_t *b = lv_button_create(schermo);
    lv_obj_set_size(b, 56, 46);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, x, 38);
    lv_obj_set_style_radius(b, 23, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(oro ? COLORE_ORO : COLORE_TASTO), 0);
    lv_obj_set_style_border_width(b, oro ? 0 : 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(COLORE_BORDO), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)q);
    lv_obj_t *s = lv_label_create(b);
    lv_label_set_text(s, icona);
    lv_obj_set_style_text_font(s, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s, lv_color_hex(oro ? COLORE_SU_ORO : COLORE_TESTO), 0);
    lv_obj_center(s);
    lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);   // la mostra aggiorna_bloccato, da sbloccato
    return b;
}

// Inizio e fine di una lettura (dal compito `parla`): i tasti cambiano stato.
static void lettura(bool inizio)
{
    leggendo = inizio;
    bsp_display_lock(0);
    aggiorna_tasti_voce_bloccato();
    bsp_display_unlock();
}

static void cambiato_dal_cavo(void)
{
    bsp_display_lock(0);
    aggiorna_bloccato();
    bsp_display_unlock();
}

// true se il messaggio e' in coda. La copia sulla pila si azzera sempre (puo' contenere il segreto dell'approvatore).
static bool spedisci(const char *json)
{
    richiesta_t r;
    strncpy(r.json, json, sizeof r.json - 1);
    r.json[sizeof r.json - 1] = 0;
    const bool ok = xQueueSend(richieste, &r, 0) == pdTRUE;
    memset(r.json, 0, sizeof r.json);
    return ok;
}

static void azzera_gesto(void)
{
    n_gesto = 0;
    ultimo_x = ultimo_y = -1;
    memset(gesto, 0, sizeof gesto);
    lv_line_set_points(traccia, tratti, 0);
    for (int i = 0; i < 9; i++) lv_obj_set_style_bg_color(punti[i], lv_color_hex(COLORE_PUNTO), 0);
}

// Callback di LVGL sulla griglia (blocco gia' preso): il dito accende i punti che attraversa; al rilascio, se i punti sono
// abbastanza, il gesto parte per il PC e il disegno si cancella subito (chi guarda non lo vede restare). Un gesto troppo corto
// non parte e dice solo "Errore PIN" (niente spiegazioni sulla regola, come per ogni rifiuto: 29/11/2026).
static void gesto_evento(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) azzera_gesto();
    if (c == LV_EVENT_PRESSED || c == LV_EVENT_PRESSING) {
        lv_indev_t *in = lv_indev_active();
        if (!in) return;
        lv_point_t p;
        lv_area_t a;
        lv_indev_get_point(in, &p);
        lv_obj_get_coords(griglia, &a);
        int x = p.x - a.x1, y = p.y - a.y1;
        // Si controlla tutto il tratto dalla posizione precedente a questa, a passi di 8 px: con un movimento veloce (le
        // diagonali) il dito puo' saltare un punto fra due letture del touch. Stessa logica del pad dell'app.
        int x0 = ultimo_x < 0 ? x : ultimo_x, y0 = ultimo_y < 0 ? y : ultimo_y;
        int dist = abs(x - x0) > abs(y - y0) ? abs(x - x0) : abs(y - y0);
        int passi = dist / 8 + 1;
        for (int s = 1; s <= passi && n_gesto < GESTO_MAX; s++) {
            int sx = x0 + (x - x0) * s / passi, sy = y0 + (y - y0) * s / passi;
            for (int i = 0; i < 9; i++) {
                int cx = GESTO_PASSO / 2 + (i % 3) * GESTO_PASSO, cy = GESTO_PASSO / 2 + (i / 3) * GESTO_PASSO;
                int dx = sx - cx, dy = sy - cy;
                if (dx * dx + dy * dy > GESTO_RAGGIO * GESTO_RAGGIO) continue;
                if (n_gesto > 0 && gesto[n_gesto - 1] == '1' + i) break;   // ancora sullo stesso punto
                gesto[n_gesto] = (char)('1' + i);
                tratti[n_gesto].x = cx;
                tratti[n_gesto].y = cy;
                n_gesto++;
                lv_line_set_points(traccia, tratti, n_gesto);
                lv_obj_set_style_bg_color(punti[i], lv_color_hex(COLORE_ACCESO), 0);
                vibra(15);
                break;
            }
        }
        ultimo_x = x;
        ultimo_y = y;
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if (n_gesto >= GESTO_MIN) {
            char json[80];
            snprintf(json, sizeof json, "{\"t\":\"sblocca\",\"pin\":\"%s\"}", gesto);
            lv_label_set_text(etichetta_messaggio, "Controllo...");
            if (!spedisci(json)) lv_label_set_text(etichetta_messaggio, "Errore, ripetere");
            memset(json, 0, sizeof json);
        } else if (n_gesto > 0) {
            lv_label_set_text(etichetta_messaggio, "Errore PIN");
        }
        azzera_gesto();
    }
}

static void tocco_stato(lv_event_t *e) { (void)e; vibra(30); lv_label_set_text(etichetta_messaggio, "Chiedo al PC..."); spedisci("{\"t\":\"stato\"}"); }
static void tocco_blocca(lv_event_t *e) { (void)e; vibra(30); spedisci("{\"t\":\"blocca\"}"); }
// Nuova conversazione (23/12/2026, solo nella V): il prossimo messaggio a voce comincia da capo con Vido. Il PC risponde {"ok":true}.
static void tocco_nuova(lv_event_t *e) { (void)e; vibra(30); lv_label_set_text(etichetta_messaggio, "Chiedo al PC..."); spedisci("{\"t\":\"nuova\"}"); }

// Chiede al PC se c'e' un programma nuovo; il PC risponde con indirizzo, lunghezza e impronta.
static void tocco_aggiorna(lv_event_t *e)
{
    (void)e;
    vibra(30);
    lv_label_set_text(etichetta_messaggio, "Chiedo al PC se c'e' un aggiornamento...");
    char json[96];
    snprintf(json, sizeof json, "{\"t\":\"aggiorna\",\"versione\":\"%.40s\"}", esp_app_get_description()->version);
    spedisci(json);
}

// Schermata Wifi (27/11/2026, wifi_schermo.c): aggiungere una rete senza cavo. Mai mentre la voce lavora (registra, attende o
// suona la risposta) o si scarica un aggiornamento: ferma il giro della wifi. Callback di LVGL: blocco gia' preso.
static void tocco_wifi(lv_event_t *e)
{
    (void)e;
    if (voce_occupata || scarico_in_corso) { vibra(250); lv_label_set_text(etichetta_messaggio, "Wifi: aspetta che finisca"); return; }
    if (!rete_attiva()) { vibra(250); lv_label_set_text(etichetta_messaggio, "Accendi prima la wifi"); return; }
    vibra(30);
    wifi_schermo_apri();
}

// Interruttore Wifi, nelle Impostazioni (08/12/2026, callback di LVGL, blocco gia' preso): accende o spegne la radio, salvato
// subito (di partenza e' spenta). Mai mentre si scarica un aggiornamento: lo spegnimento lo taglierebbe.
static lv_obj_t *tasto_wifi_testo = NULL;
static void tocco_wifi_interruttore(lv_event_t *e)
{
    (void)e;
    if (scarico_in_corso) { vibra(250); lv_label_set_text(etichetta_messaggio, "Wifi: aspetta che finisca"); return; }
    const bool si = !rete_attiva();
    rete_imposta_attiva(si);
    lv_label_set_text_fmt(tasto_wifi_testo, "Wifi: %s", si ? "accesa" : "spenta");
    vibra(30);
}

static lv_obj_t *bottone(lv_obj_t *genitore, const char *testo, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(genitore);
    lv_obj_set_size(b, 300, 72);
    lv_obj_set_style_radius(b, 36, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(COLORE_TASTO), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(COLORE_BORDO), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *s = lv_label_create(b);
    lv_label_set_text(s, testo);
    lv_obj_set_style_text_font(s, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s, lv_color_hex(COLORE_TESTO), 0);
    lv_obj_center(s);
    return b;
}

// ---- schermata dell'assistente (29/11/2026) ----------------------------------------------------------------------
// Da abbinato e sbloccato, al posto dei tasti Stato/Blocca/Aggiorna (che restano in fondo alla lista): il messaggio unico
// dell'assistente principale come nell'app del telefono, in quattro sezioni (PROTOCOLLO.md del PC, "punto"). Titolo in
// maiuscolo col colore della sezione, conteggio, le voci in righe toccabili (un tocco apre il contesto), "+N" per le altre;
// in FATTO "Letto" in testa e su ogni voce che ha un id; le domande col loro codice e le loro scelte pronte (un tocco manda "D1: Si'"
// alla conversazione che ha chiesto; altrimenti si risponde a voce: "D1 si'").
// Dal 02/12/2026 come l'app del telefono (PROTOCOLLO.md del PC, "Dal 02/12/2026"): la sigla di ogni voce (F1, L1, C1: si dice a voce),
// le scelte pronte con la consigliata, la quinta sezione AZIONI TUE (codice A1, "nasce da F3", tasto Fatto) e in un esito il rimando
// "azione A1". Quello che resta solo sul telefono: i passi di un lavoro, i file dello Scambio, "Allega file", "Altro...", gli altri "+N".
// Memoria: contenitore, tasto Ascolta e i tre tasti in fondo si creano una volta (disegna); le sezioni si rifanno solo
// quando il punto cambia, con lv_obj_clean sul loro contenitore. Gli oggetti di LVGL e i testi stanno nella PSRAM (malloc
// di LVGL, CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=0); la memoria interna resta alla connessione sicura.
#define PUNTO_SEZIONI 5
#define SEZ_FATTO     0
#define SEZ_DOMANDE   3
#define SEZ_AZIONI    4      // solo se ha voci: il PC non la manda vuota
#define PUNTO_VOCI    4      // il PC ne manda al massimo 4 per sezione; le altre sono "+N"
#define PUNTO_B       160    // parole chiave di una voce
#define PUNTO_P       640    // contesto di una voce (tutto il punto resta sotto i 5000 byte: PROTOCOLLO.md)
#define PUNTO_Q_N     4      // scelte pronte di una domanda (VOCE_OROLOGIO_PUNTO_MAX_SCELTE del PC)
#define PUNTO_Q       32     // una scelta: il PC la taglia a 28 caratteri (VOCE_OROLOGIO_PUNTO_MAX_CARATTERI_SCELTA)
#define PUNTO_CAP     6144   // la risposta piu' grande che il dialogo riceve (il punto); nella PSRAM
// Ogni quanto si richiede il punto a schermo acceso. Assoluto e cautela nostra: e' l'attesa piu' lunga per vedere da solo un
// lavoro finito o una domanda nuova; una richiesta costa meno di un secondo di radio, e a schermo spento non si chiede.
#define PUNTO_OGNI_MS  30000
// Dopo quanto il punto sullo schermo acceso conta come visto (punto_visto): lo stesso tempo del telefono (4 s in primo piano).
#define PUNTO_VISTO_MS 4000
#define PUNTO_U       104    // l'ultimo messaggio dell'utente: il PC lo taglia a 100 caratteri (VOCE_OROLOGIO_PUNTO_MAX_ULTIMO)
// g: sigla (F1, L1, C1); c: codice (D1, A1); d: "nasce da" (azioni); a: codici delle azioni che nascono da un esito ("A1 A2");
// q/nq: le scelte pronte di una domanda, r: indice della consigliata o -1; e: scadenza di un'azione (gg/mm/aaaa, 02/12/2026 sera).
typedef struct { char id[33]; char c[8]; char g[8]; char d[8]; char a[24]; char e[12]; char b[PUNTO_B]; char p[PUNTO_P]; char q[PUNTO_Q_N][PUNTO_Q]; int8_t nq, r; } voce_punto_t;
// rv: il PC lega una risposta a voce alla voce toccata (tasti Rispondi); loc: il PC ha il modello locale (scelta Claude | Locale);
// u: l'ultimo messaggio dell'utente (PROTOCOLLO.md del PC, "Risposte e motore dal dispositivo"). Un PC di prima non li manda.
// cl (03/12/2026): i modelli a consumo che il PC offre, un bit per MOTORE_SCALEWAY, MOTORE_CLAUDE_API e MOTORE_GOOGLE (uint8_t: il bit piu' alto e' il 4).
#define PUNTO_MV_N 8    // modelli per motore ed effort tenuti (il PC ne offre 4 o 5)
#define PUNTO_MV_L 28   // ASSOLUTO: il PC taglia le etichette a 24 caratteri
typedef struct {
    char id[33];
    double quando;
    bool audio, letto, rv, loc;
    uint8_t cl;
    // lim (16/12/2026, app 201): limiti dell'abbonamento Claude (% rimanente 5h e 7g, azzeramento, eta' in minuti; -1 = assente).
    int8_t lim_h, lim_s;
    char lim_hr[8], lim_sr[8];
    int16_t lim_eta;
    // mv, ef (08/12/2026): le etichette dei modelli di ogni motore (MOTORE_*) e degli effort di Claude, nell'ordine del PC.
    char mv[MOTORE_N][PUNTO_MV_N][PUNTO_MV_L];
    int8_t nmv[MOTORE_N];
    char ef[PUNTO_MV_N][PUNTO_MV_L];
    int8_t nef;
    char u[PUNTO_U];
    int n[PUNTO_SEZIONI], nv[PUNTO_SEZIONI];   // voci in tutto, voci arrivate
    voce_punto_t v[PUNTO_SEZIONI][PUNTO_VOCI];
} punto_t;
static const char *const PUNTO_CHIAVI[PUNTO_SEZIONI] = { "fatto", "lavoro", "coda", "domande", "azioni" };
static const char *const PUNTO_TITOLI[PUNTO_SEZIONI] = { "FATTO", "A LAVORO", "IN CODA", "DOMANDE", "AZIONI TUE" };
// I colori delle sezioni allineati alla palette dell'app 190 (verde, azzurro, lavanda, arancio, corallo).
static const uint32_t PUNTO_COLORI[PUNTO_SEZIONI] = { COLORE_VERDE, 0x8FB4D9, 0xB9A6D6, COLORE_ARANCIO, 0xE59A7A };
// `punto`: quello a schermo, si tocca col blocco di LVGL; `punto_nuovo`: quello appena letto dal dialogo. Si scambiano.
static punto_t *punto = NULL, *punto_nuovo = NULL;
static bool punto_mai = true;                         // nessun punto ancora disegnato
static lv_obj_t *sezioni = NULL;   // `assistente` e' dichiarato in testa
static lv_obj_t *p_voce[PUNTO_SEZIONI * PUNTO_VOCI];  // l'etichetta del contesto di ogni voce, NULL se non ce n'e'
static lv_obj_t *p_sc[PUNTO_SEZIONI * PUNTO_VOCI][PUNTO_Q_N];   // i tasti delle scelte di una domanda
static lv_obj_t *p_fatto[PUNTO_SEZIONI * PUNTO_VOCI];           // il tasto Fatto di un'azione
static lv_obj_t *p_riga[PUNTO_SEZIONI * PUNTO_VOCI];            // la riga di ogni voce (per arrivarci da "nasce da F3" e "azione A1")
static lv_obj_t *p_fila[PUNTO_SEZIONI * PUNTO_VOCI];            // la fila di scelte/azioni sotto una domanda o azione
static lv_obj_t *p_risp[PUNTO_SEZIONI * PUNTO_VOCI];            // il tasto Rispondi di ogni voce (in un esito si vede col contesto)
static lv_obj_t *tasto_limiti = NULL, *tasto_limiti_testo = NULL;   // limiti Claude nelle Impostazioni (app 201)
// Rispondi a voce (02/12/2026 sera, come Rispondi nell'app): il prossimo messaggio registrato con BOOT va alla conversazione della
// voce toccata (id del messaggio e sigla). Si scrivono col blocco di LVGL; li legge e li svuota `parla` quando manda la voce.
static char risp_id[33], risp_sigla[8];
// Chi risponde ai messaggi nuovi (memoria.h, MOTORE_*), come la scelta sopra il messaggio nell'app. Dal 03/12/2026 il tasto
// sta nelle Impostazioni e passa fra Claude, Locale, Scaleway, Claude API e Google, quelli che il PC offre (punto->loc, punto->cl); c'e' solo
// se il PC ne offre almeno uno oltre a Claude. La scrive il compito di LVGL, la legge `parla`.
static volatile int motore_scelto = MOTORE_CLAUDE;
static lv_obj_t *tasto_motore = NULL, *tasto_motore_testo = NULL;
static const char *const MOTORE_NOMI[MOTORE_N] = { "Claude", "Locale", "Scaleway", "Claude API", "Google" };
static const char *const MOTORE_MOD[MOTORE_N] = { "claude", "locale", "scaleway", "claude-api", "google" };   // il campo `mod` per il PC

// Il PC offre questo motore? Claude sempre. Col blocco di LVGL (legge `punto`).
static bool motore_offerto(int m)
{
    if (m == MOTORE_CLAUDE) return true;
    if (!punto || m < 0 || m >= MOTORE_N) return false;
    return m == MOTORE_LOCALE ? punto->loc : ((punto->cl >> m) & 1) != 0;
}

// Il motore che risponde davvero: quello scelto se il PC lo offre, altrimenti Claude. Col blocco di LVGL.
static int motore_effettivo(void)
{
    const int m = motore_scelto;
    return motore_offerto(m) ? m : MOTORE_CLAUDE;
}

// Modello ed effort (08/12/2026, come nell'app): la posizione nell'elenco del PC (punto->mv del motore, punto->ef), -1 = decide il
// PC. Uno per motore, salvati nell'orologio; l'effort vale solo per Claude. Li scrive il compito di LVGL, li legge `parla`.
static volatile int8_t modello_scelto[MOTORE_N] = { -1, -1, -1, -1, -1 };
static volatile int8_t effort_scelto = -1;
static lv_obj_t *tasto_modello = NULL, *tasto_modello_testo = NULL, *tasto_effort = NULL, *tasto_effort_testo = NULL;

// Quelli che valgono davvero: la scelta se c'e' ancora nell'elenco del PC, altrimenti -1. Col blocco di LVGL.
static int modello_effettivo(int m)
{
    const int i = modello_scelto[m];
    return punto && i >= 0 && i < punto->nmv[m] ? i : -1;
}

static int effort_effettivo(void)
{
    const int i = effort_scelto;
    return punto && i >= 0 && i < punto->nef ? i : -1;
}

static void scrivi_motore_bloccato(void)
{
    const int m = motore_effettivo();
    if (tasto_motore_testo) lv_label_set_text_fmt(tasto_motore_testo, "Risponde: %s", MOTORE_NOMI[m]);
    const int v = modello_effettivo(m), ef = effort_effettivo();
    if (tasto_modello) {
        visibile(tasto_modello, punto && punto->nmv[m] > 0);
        lv_label_set_text_fmt(tasto_modello_testo, "Modello: %s", v >= 0 ? punto->mv[m][v] : "automatico");   // 13/12/2026: lo sceglie l'assistente per il compito (era "dal PC")
    }
    if (tasto_effort) {
        visibile(tasto_effort, m == MOTORE_CLAUDE && punto && punto->nef > 0);
        lv_label_set_text_fmt(tasto_effort_testo, "Effort: %s", ef >= 0 ? punto->ef[ef] : "automatico");   // 13/12/2026: lo sceglie l'assistente per il compito (era "dal PC")
    }
}
static char scelta_inviata[33];                       // la domanda a cui si e' appena risposto: finche' c'e' nel messaggio i suoi tasti restano spenti (col blocco di LVGL)
static uint32_t punto_chiesto_ms = 0;                 // solo `ritocco`
static uint32_t punto_mostrato_ms = 0;                // solo `ritocco`: da quando il punto e' in vista (0 = non ancora)
static volatile bool punto_visto_mandato = false;
static char punto_annunciato[33];                     // solo il dialogo: l'ultimo id letto da solo o segnalato con la vibrazione
static bool punto_forza = false;                      // solo il dialogo: il prossimo punto si ridisegna anche se uguale (dopo un Letto)

static void copia(char *dst, size_t cap, const cJSON *x) { snprintf(dst, cap, "%s", cJSON_IsString(x) ? x->valuestring : ""); }

static void scrivi_limiti_bloccato(void)
{
    if (!tasto_limiti || !tasto_limiti_testo) return;
    const bool ha = punto && !punto_mai && (punto->lim_h >= 0 || punto->lim_s >= 0);
    visibile(tasto_limiti, ha);
    if (!ha) return;
    char h[12] = "--", s[12] = "--";
    if (punto->lim_h >= 0) snprintf(h, sizeof h, "%d%%", (int)punto->lim_h);
    if (punto->lim_s >= 0) snprintf(s, sizeof s, "%d%%", (int)punto->lim_s);
    lv_label_set_text_fmt(tasto_limiti_testo, "Limiti: 5h %s  7g %s", h, s);
    const int min_v = (punto->lim_h >= 0 && (punto->lim_s < 0 || punto->lim_h < punto->lim_s)) ? punto->lim_h : punto->lim_s;
    const uint32_t col = min_v <= 15 ? COLORE_ROSSO : min_v <= 30 ? COLORE_ARANCIO : COLORE_ORO;
    lv_obj_set_style_text_color(tasto_limiti_testo, lv_color_hex(col), 0);
}

static void tocco_limiti(lv_event_t *e)
{
    (void)e;
    vibra(30);
    if (!punto || punto_mai || (punto->lim_h < 0 && punto->lim_s < 0)) return;
    char msg[96] = "";
    int k = 0;
    if (punto->lim_h >= 0 && (size_t)k < sizeof msg) {
        if (punto->lim_hr[0]) k += snprintf(msg + k, sizeof msg - (size_t)k, "5h %d%% (%s)", (int)punto->lim_h, punto->lim_hr);
        else k += snprintf(msg + k, sizeof msg - (size_t)k, "5h %d%%", (int)punto->lim_h);
    }
    if (punto->lim_s >= 0 && (size_t)k < sizeof msg) {
        if (punto->lim_sr[0]) k += snprintf(msg + k, sizeof msg - (size_t)k, "%s7g %d%% (%s)", k ? "  " : "", (int)punto->lim_s, punto->lim_sr);
        else k += snprintf(msg + k, sizeof msg - (size_t)k, "%s7g %d%%", k ? "  " : "", (int)punto->lim_s);
    }
    if (punto->lim_eta >= 0 && (size_t)k < sizeof msg) {
        if (punto->lim_eta < 60) snprintf(msg + k, sizeof msg - (size_t)k, "  %dm fa", (int)punto->lim_eta);
        else snprintf(msg + k, sizeof msg - (size_t)k, "  %dh fa", (int)(punto->lim_eta / 60));
    }
    lv_label_set_text(etichetta_messaggio, msg);
}

static lv_obj_t *tasto_piccolo_stile(lv_obj_t *genitore, const char *testo, int larghezza, bool oro, lv_event_cb_t cb, int dato)
{
    lv_obj_t *b = lv_button_create(genitore);
    lv_obj_set_size(b, larghezza, 44);   // 44 px: un dito
    lv_obj_set_style_radius(b, 22, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(COLORE_TASTO), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(oro ? COLORE_ORO : COLORE_BORDO), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)dato);
    lv_obj_t *s = lv_label_create(b);
    lv_label_set_text(s, testo);
    lv_obj_set_style_text_font(s, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s, lv_color_hex(oro ? COLORE_ORO : COLORE_TESTO), 0);
    lv_obj_center(s);
    return b;
}

static lv_obj_t *tasto_piccolo(lv_obj_t *genitore, const char *testo, lv_event_cb_t cb, int dato)
{
    return tasto_piccolo_stile(genitore, testo, 96, false, cb, dato);
}

static lv_obj_t *tasto_cestino(lv_obj_t *genitore, lv_event_cb_t cb, int dato)
{
    lv_obj_t *b = lv_button_create(genitore);
    lv_obj_set_size(b, 48, 44);
    lv_obj_set_style_radius(b, 22, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(COLORE_TASTO), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x4A2E2B), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)dato);
    lv_obj_t *s = lv_label_create(b);
    lv_label_set_text(s, LV_SYMBOL_TRASH);
    lv_obj_set_style_text_font(s, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s, lv_color_hex(COLORE_ROSSO), 0);
    lv_obj_center(s);
    return b;
}

static void ricorda_aperta(int k, bool apri);   // piu' sotto, dopo sigla_voce

// Apre o chiude il contesto della voce k e, in un esito, il suo Rispondi (che sta col contesto, come nell'app). Blocco preso.
static void apri_voce(int k, bool apri)
{
    if (p_voce[k]) visibile(p_voce[k], apri);
    if (k / PUNTO_VOCI == SEZ_FATTO && p_risp[k]) visibile(p_risp[k], apri);
    ricorda_aperta(k, apri);
}

// Callback di LVGL (blocco gia' preso): un tocco sulla voce apre o chiude il suo contesto.
static void tocco_voce_punto(lv_event_t *e)
{
    const int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (k < 0 || k >= PUNTO_SEZIONI * PUNTO_VOCI) return;
    lv_obj_t *primo = p_voce[k] ? p_voce[k] : (k / PUNTO_VOCI == SEZ_FATTO ? p_risp[k] : NULL);
    if (!primo) return;
    apri_voce(k, lv_obj_has_flag(primo, LV_OBJ_FLAG_HIDDEN));
}

// La sigla con cui una voce si nomina: il codice (D1, A1) o la sigla (F1). Col blocco di LVGL preso.
static const char *sigla_voce(const voce_punto_t *v) { return v->c[0] ? v->c : v->g; }

// Le voci aperte restano aperte quando la schermata si ridisegna (come l'app 94, 30/11/2026: "mentre la sto leggendo si richiude da
// sola"): la chiave e' l'id del messaggio con la sigla, come VISTA_APERTE nell'app. Al ridisegno si riaprono e la prima resta in
// vista; una voce che non c'e' piu' si dimentica. Col blocco di LVGL preso.
#define APERTE_N (PUNTO_SEZIONI * PUNTO_VOCI)
static char aperte[APERTE_N][41];
static char disegnato_id[33];                         // l'id del punto disegnato l'ultima volta: stesso punto, stessa posizione

static void chiave_voce(const voce_punto_t *v, char *out, size_t cap) { snprintf(out, cap, "%.32s%.7s", v->id, sigla_voce(v)); }

static void ricorda_aperta(int k, bool apri)
{
    if (!punto || k < 0 || k >= APERTE_N) return;
    const voce_punto_t *v = &punto->v[k / PUNTO_VOCI][k % PUNTO_VOCI];
    if (!v->id[0] && !sigla_voce(v)[0]) return;   // senza id ne' sigla non c'e' una chiave che resti
    char c[41];
    chiave_voce(v, c, sizeof c);
    int libera = -1;
    for (int j = 0; j < APERTE_N; j++) {
        if (strcmp(aperte[j], c) == 0) { if (!apri) aperte[j][0] = 0; return; }
        if (!aperte[j][0] && libera < 0) libera = j;
    }
    if (apri && libera >= 0) snprintf(aperte[libera], sizeof aperte[libera], "%s", c);
}

// Scritte e colori dei tasti Rispondi secondo la voce scelta (risp_id, risp_sigla). Col blocco di LVGL preso.
static void aggiorna_rispondi_bloccato(void)
{
    if (!punto) return;
    for (int k = 0; k < PUNTO_SEZIONI * PUNTO_VOCI; k++) {
        if (!p_risp[k]) continue;
        const voce_punto_t *v = &punto->v[k / PUNTO_VOCI][k % PUNTO_VOCI];
        const bool scelta = risp_id[0] && strcmp(risp_id, v->id) == 0 && strcmp(risp_sigla, sigla_voce(v)) == 0;
        lv_obj_set_style_bg_color(p_risp[k], lv_color_hex(scelta ? COLORE_ARMATO : COLORE_TASTO), 0);
        lv_obj_set_style_border_color(p_risp[k], lv_color_hex(scelta ? COLORE_ORO : COLORE_BORDO), 0);
        if (lv_obj_get_child(p_risp[k], 0)) lv_label_set_text(lv_obj_get_child(p_risp[k], 0), scelta ? "Annulla" : "Rispondi");
    }
}

// Rispondi su una voce (02/12/2026 sera, come nell'app): il prossimo messaggio a voce (BOOT) va alla conversazione da cui nasce la
// voce; un secondo tocco annulla. La fascia di stato dice a chi va. Blocco di LVGL gia' preso (niente stato_voce, che lo prende).
static void tocco_rispondi(lv_event_t *e)
{
    const int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (!punto || k < 0 || k >= PUNTO_SEZIONI * PUNTO_VOCI) return;
    const voce_punto_t *v = &punto->v[k / PUNTO_VOCI][k % PUNTO_VOCI];
    if (!v->id[0]) return;
    const char *sigla = sigla_voce(v);
    if (risp_id[0] && strcmp(risp_id, v->id) == 0 && strcmp(risp_sigla, sigla) == 0) {
        risp_id[0] = 0;
        risp_sigla[0] = 0;
        lv_label_set_text(etichetta_messaggio, "Risposta annullata");
    } else {
        snprintf(risp_id, sizeof risp_id, "%s", v->id);
        snprintf(risp_sigla, sizeof risp_sigla, "%s", sigla);
        lv_label_set_text_fmt(etichetta_messaggio, "Risposta a %s: tieni premuto BOOT e parla", sigla[0] ? sigla : "questa voce");
    }
    vibra(30);
    aggiorna_rispondi_bloccato();
}

// "nasce da F3" e "azione A1" (02/12/2026 sera, come i rimandi toccabili dell'app): porta alla voce nominata e ne apre il contesto.
// `dato` = k * 2 + (0 per "nasce da", 1 per "azione"). Blocco di LVGL gia' preso.
static void tocco_rimando(lv_event_t *e)
{
    const int d = (int)(intptr_t)lv_event_get_user_data(e);
    const int k = d / 2;
    if (!punto || d < 0 || k >= PUNTO_SEZIONI * PUNTO_VOCI) return;
    const voce_punto_t *v = &punto->v[k / PUNTO_VOCI][k % PUNTO_VOCI];
    char cerca[8];
    if (d % 2 == 0) snprintf(cerca, sizeof cerca, "%s", v->d);
    else { size_t n = strcspn(v->a, " "); if (n >= sizeof cerca) n = sizeof cerca - 1; memcpy(cerca, v->a, n); cerca[n] = 0; }   // il primo codice
    if (!cerca[0]) return;
    for (int j = 0; j < PUNTO_SEZIONI * PUNTO_VOCI; j++) {
        const voce_punto_t *w = &punto->v[j / PUNTO_VOCI][j % PUNTO_VOCI];
        if (!p_riga[j] || strcmp(sigla_voce(w), cerca) != 0) continue;
        apri_voce(j, true);
        lv_obj_scroll_to_view_recursive(p_riga[j], LV_ANIM_ON);
        vibra(30);
        return;
    }
}

// Risponde (02/12/2026 sera; dal 03/12/2026 fra tutti quelli che il PC offre): un tocco passa al prossimo offerto, salvato
// nell'orologio. Blocco di LVGL gia' preso.
static void tocco_motore(lv_event_t *e)
{
    (void)e;
    const int ora = motore_effettivo();
    int prossimo = MOTORE_CLAUDE;
    for (int i = 1; i < MOTORE_N; i++) {
        const int m = (ora + i) % MOTORE_N;
        if (motore_offerto(m)) { prossimo = m; break; }
    }
    motore_scelto = prossimo;
    memoria_imposta_motore(prossimo);
    scrivi_motore_bloccato();
    vibra(30);
}

// Modello ed effort (08/12/2026): un tocco passa al prossimo dell'elenco del PC; dopo l'ultimo torna "automatico". Blocco di LVGL gia' preso.
static void tocco_modello(lv_event_t *e)
{
    (void)e;
    const int m = motore_effettivo();
    const int prossimo = modello_effettivo(m) + 1;
    modello_scelto[m] = (int8_t)(punto && prossimo < punto->nmv[m] ? prossimo : -1);
    memoria_imposta_modello(m, modello_scelto[m]);
    scrivi_motore_bloccato();
    vibra(30);
}

static void tocco_effort(lv_event_t *e)
{
    (void)e;
    const int prossimo = effort_effettivo() + 1;
    effort_scelto = (int8_t)(punto && prossimo < punto->nef ? prossimo : -1);
    memoria_imposta_effort(effort_scelto);
    scrivi_motore_bloccato();
    vibra(30);
}

// Tasto veloce della voce (scelta del 03/12/2026): un altoparlante in alto, accanto alla rotella delle Impostazioni, che zittisce
// o riattiva la voce dell'AI su TUTTO il PC (telefono, PC, orologio e Watcher insieme). Lo stato sta sul PC: `sil` (0 voce, 1
// silenzioso) arriva a ogni risposta a "punto"; un tocco manda {"t":"silenzioso","v":0|1}. L'icona cambia subito (ottimista), poi si
// allinea al `sil` della risposta; in errore torna com'era. Con sil=1 niente lettura da sola (punto_ricevi e parla); Ripeti, che si
// preme apposta, resta. La modalita' del suono nelle Impostazioni non cambia: il tasto e' in piu'. Se `sil` manca (PC vecchio)
// l'icona resta com'era. Lo stato lo scrivono il compito di LVGL e il dialogo, lo legge anche `parla`: volatile.
static volatile bool voce_silenziata = false;
static volatile bool silenzio_attesa = false;   // un tocco e' partito e la sua risposta non e' arrivata: un `sil` piu' vecchio non conta
static volatile bool silenzio_prima = false;    // lo stato di prima del tocco, a cui si torna in errore

// La voce suona davvero solo se Silenzioso sul PC e' spento E Suono sull'orologio e' Volume.
static bool voce_attiva_ora(void) { return !voce_silenziata && modalita == MODALITA_VOLUME; }

// L'icona dell'altoparlante riflette se l'orologio parla davvero (voce_attiva_ora), non il solo flag del PC. Col blocco preso.
static void silenzio_icona_bloccato(void)
{
    const bool accesa = voce_attiva_ora();
    for (int q = 0; q < 2; q++) {
        lv_obj_t *s = tasti_voce[q].ferma ? lv_obj_get_child(tasti_voce[q].ferma, 0) : NULL;
        if (s) lv_label_set_text(s, accesa ? LV_SYMBOL_VOLUME_MAX : LV_SYMBOL_MUTE);
    }
    if (!tasto_silenzio_testo) return;
    lv_label_set_text(tasto_silenzio_testo, accesa ? "Voce AI: attiva" : "Voce AI: silenziosa");
}

// Dal dialogo (blocco di LVGL non preso): nuovo stato e icona; `chiudi_attesa` chiude l'attesa del tocco.
static void silenzio_imposta(bool si, bool chiudi_attesa)
{
    voce_silenziata = si;
    if (chiudi_attesa) silenzio_attesa = false;
    bsp_display_lock(0);
    silenzio_icona_bloccato();
    bsp_display_unlock();
}

// Callback di LVGL (blocco gia' preso): se la voce qui e' spenta (Silenzioso sul PC o Suono != Volume) la accende davvero,
// portando Suono a Volume e togliendo Silenzioso sul PC se serve; se e' accesa la spegne. Un secondo tocco in volo non conta.
static void tocco_silenzio(lv_event_t *e)
{
    (void)e;
    if (silenzio_attesa) return;
    const bool accendi = !voce_attiva_ora();
    if (accendi && modalita != MODALITA_VOLUME) {
        modalita = MODALITA_VOLUME;
        memoria_imposta_modalita(MODALITA_VOLUME);
        if (tasto_modalita_testo) lv_label_set_text_fmt(tasto_modalita_testo, "Suono: %s", nome_modalita(MODALITA_VOLUME));
        if (!voce_silenziata) {
            silenzio_icona_bloccato();
            lv_label_set_text(etichetta_messaggio, "Voce accesa");
            vibra(30);
            return;
        }
    }
    const bool nuovo = !accendi;
    char json[40];
    snprintf(json, sizeof json, "{\"t\":\"silenzioso\",\"v\":%d}", nuovo ? 1 : 0);
    silenzio_prima = voce_silenziata;
    silenzio_attesa = true;
    if (!spedisci(json)) {   // coda piena: niente cambia
        silenzio_attesa = false;
        lv_label_set_text(etichetta_messaggio, "Voce: coda piena, riprova");
        vibra(250);
        return;
    }
    voce_silenziata = nuovo;
    // 13/12/2026: zittire ferma anche la lettura in corso, come Ripeti.
    if (nuovo && leggendo) ferma_ascolto = true;
    silenzio_icona_bloccato();
    lv_label_set_text(etichetta_messaggio, nuovo ? "Voce spenta" : "Voce accesa");
    vibra(30);
}

// `sil` di una risposta a "punto" (dal dialogo). Un valore che non e' un numero non conta; durante un tocco si aspetta la sua risposta.
static void silenzio_leggi(const cJSON *r)
{
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(r, "sil");
    if (!cJSON_IsNumber(x) || silenzio_attesa) return;
    const bool si = x->valueint != 0;
    if (si != voce_silenziata) silenzio_imposta(si, false);
}

// `ts` di una risposta a "punto" (08/12/2026): l'ora del PC in secondi dal 1970. Con la wifi spenta SNTP non c'e', e senza questo
// l'ora resterebbe `--:--`: si regola l'orologio se manca o se sbaglia di piu' di 30 s. Il fuso lo imposta rete_avvia.
static void ora_leggi(const cJSON *r)
{
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(r, "ts");
    if (!cJSON_IsNumber(x) || x->valuedouble < 1700000000.0) return;
    const time_t pc = (time_t)x->valuedouble;
    const time_t qui = time(NULL);
    if (qui > pc + 30 || qui < pc - 30) {
        struct timeval tv = { .tv_sec = pc, .tv_usec = 0 };
        settimeofday(&tv, NULL);
    }
}

// `rw` di una risposta a "punto" (13/12/2026): i nomi delle sole reti da tenere, dal PC (nel firmware pubblico non c'e' nessun
// nome). Le altre salvate si tolgono, ma solo se almeno una di quelle da tenere e' gia' salvata: un elenco sbagliato non lascia
// l'orologio senza reti. Senza il campo non cambia niente.
static void reti_leggi(const cJSON *r)
{
    const cJSON *w = cJSON_GetObjectItemCaseSensitive(r, "rw");
    if (!cJSON_IsArray(w) || cJSON_GetArraySize(w) == 0) return;
    rete_t salvate[MAX_RETI];
    const int n = memoria_reti(salvate);
    bool tenere[MAX_RETI] = { false };
    int tenute = 0;
    for (int i = 0; i < n; i++) {
        const cJSON *x;
        cJSON_ArrayForEach(x, w) if (cJSON_IsString(x) && strcmp(x->valuestring, salvate[i].ssid) == 0) tenere[i] = true;
        if (tenere[i]) tenute++;
    }
    bool tolte = false;
    if (tenute > 0) for (int i = 0; i < n; i++) if (!tenere[i] && memoria_togli_rete(salvate[i].ssid)) tolte = true;
    memset(salvate, 0, sizeof salvate);   // dentro ci sono le password
    if (tolte) rete_reti_tolte();
}

static void tocco_letto_tutto(lv_event_t *e)
{
    (void)e;
    if (!punto || !punto->id[0]) return;
    char json[96];
    snprintf(json, sizeof json, "{\"t\":\"punto_letto\",\"id\":\"%.32s\"}", punto->id);
    vibra(30);
    // Letto toglie subito (come l'app 87): le voci di FATTO spariscono al tocco; la schermata vera arriva col punto chiesto dopo.
    if (spedisci(json)) for (int i = 0; i < PUNTO_VOCI; i++) if (p_riga[SEZ_FATTO * PUNTO_VOCI + i]) visibile(p_riga[SEZ_FATTO * PUNTO_VOCI + i], false);
}

static void tocco_letto_voce(lv_event_t *e)
{
    const int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (!punto || k < 0 || k >= PUNTO_SEZIONI * PUNTO_VOCI) return;
    const voce_punto_t *v = &punto->v[k / PUNTO_VOCI][k % PUNTO_VOCI];
    if (!v->id[0]) return;
    char json[96];
    snprintf(json, sizeof json, "{\"t\":\"punto_letto\",\"m\":\"%.32s\"}", v->id);
    vibra(30);
    if (spedisci(json) && p_riga[k]) visibile(p_riga[k], false);   // sparisce subito, come nell'app 87
}

// Un tocco su una scelta pronta (02/12/2026): al PC va solo quale (id della domanda e indice), il testo "D1: Si'" lo mette lui dalla
// sua vista. I tasti di quella domanda si spengono subito (un secondo tocco su un'altra scelta darebbe due risposte) e restano spenti
// finche' la domanda e' nel messaggio. `dato` = k * PUNTO_Q_N + j, con k = sezione * PUNTO_VOCI + voce. Blocco di LVGL gia' preso.
static void tocco_scelta(lv_event_t *e)
{
    const int d = (int)(intptr_t)lv_event_get_user_data(e);
    const int k = d / PUNTO_Q_N, j = d % PUNTO_Q_N;
    if (!punto || d < 0 || k >= PUNTO_SEZIONI * PUNTO_VOCI) return;
    const voce_punto_t *v = &punto->v[k / PUNTO_VOCI][k % PUNTO_VOCI];
    if (!v->id[0] || j >= v->nq) return;
    char json[112];
    snprintf(json, sizeof json, "{\"t\":\"punto_scelta\",\"id\":\"%.32s\",\"i\":%d}", v->id, j);
    if (!spedisci(json)) { vibra(250); return; }   // coda piena: la scelta resta li', si riprova
    snprintf(scelta_inviata, sizeof scelta_inviata, "%s", v->id);
    for (int x = 0; x < PUNTO_Q_N; x++) abilita(p_sc[k][x], false);
    if (p_sc[k][j] && lv_obj_get_child(p_sc[k][j], 0)) lv_label_set_text(lv_obj_get_child(p_sc[k][j], 0), "Invio...");
    vibra(30);
}

// "Fatto" su un'azione di AZIONI TUE (02/12/2026): come il tasto del telefono, l'azione esce dal messaggio. Blocco di LVGL gia' preso.
static void tocco_fatta(lv_event_t *e)
{
    const int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (!punto || k < 0 || k >= PUNTO_SEZIONI * PUNTO_VOCI) return;
    const voce_punto_t *v = &punto->v[k / PUNTO_VOCI][k % PUNTO_VOCI];
    if (!v->id[0] || !v->c[0]) return;
    char json[112];
    snprintf(json, sizeof json, "{\"t\":\"punto_fatta\",\"id\":\"%.32s\",\"c\":\"%.7s\"}", v->id, v->c);
    if (!spedisci(json)) { vibra(250); return; }
    abilita(p_fatto[k], false);
    if (p_fatto[k] && lv_obj_get_child(p_fatto[k], 0)) lv_label_set_text(lv_obj_get_child(p_fatto[k], 0), "...");
    vibra(30);
}

// Cestino su una domanda (16/12/2026, app 118): non serve piu', esce senza svegliare la sessione. Blocco di LVGL gia' preso.
static void tocco_superata(lv_event_t *e)
{
    const int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (!punto || k < 0 || k >= PUNTO_SEZIONI * PUNTO_VOCI) return;
    const voce_punto_t *v = &punto->v[k / PUNTO_VOCI][k % PUNTO_VOCI];
    if (!v->id[0]) return;
    char json[96];
    snprintf(json, sizeof json, "{\"t\":\"punto_superata\",\"id\":\"%.32s\"}", v->id);
    if (!spedisci(json)) { vibra(250); return; }
    if (p_riga[k]) visibile(p_riga[k], false);
    if (p_fila[k]) visibile(p_fila[k], false);
    vibra(30);
}

static void scelta_riaccendi(void);   // piu' sotto: dopo un rifiuto del PC la domanda torna rispondibile

static lv_obj_t *scritta_punto(lv_obj_t *genitore, const lv_font_t *f, uint32_t colore)
{
    lv_obj_t *l = lv_label_create(genitore);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(colore), 0);
    return l;
}

// Un tasto di scelta pronta (02/12/2026): alto 48 px, largo quanto il testo, la consigliata col fondo verde e testo scuro.
static lv_obj_t *tasto_scelta(lv_obj_t *genitore, const char *testo, bool consigliata, int dato)
{
    lv_obj_t *b = lv_button_create(genitore);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 48);
    lv_obj_set_style_radius(b, 24, 0);
    lv_obj_set_style_pad_left(b, 18, 0);
    lv_obj_set_style_pad_right(b, 18, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(consigliata ? COLORE_VERDE : COLORE_TASTO), 0);
    lv_obj_set_style_border_width(b, consigliata ? 0 : 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(COLORE_BORDO), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_add_event_cb(b, tocco_scelta, LV_EVENT_CLICKED, (void *)(intptr_t)dato);
    lv_obj_t *s = lv_label_create(b);
    lv_label_set_text_fmt(s, "%s%s", testo, consigliata ? " *" : "");
    lv_obj_set_style_text_font(s, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s, lv_color_hex(consigliata ? COLORE_SU_ORO : COLORE_TESTO), 0);
    lv_obj_center(s);
    return b;
}

// Una voce: riga toccabile alta almeno 44 px, sigla o codice e parole chiave, contesto nascosto sotto; in FATTO con un id il suo
// "Letto" a destra, in AZIONI TUE il suo "Fatto"; le righe oro dicono "nasce da F3" (azione) e "azione A1" (esito); sotto una
// domanda le sue scelte pronte, Rispondi e il cestino. Col blocco di LVGL preso.
static void riga_punto(int s, int i)
{
    const voce_punto_t *v = &punto->v[s][i];
    const int k = s * PUNTO_VOCI + i;
    lv_obj_t *r = lv_obj_create(sezioni);
    p_riga[k] = r;
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(r, 44, 0);
    lv_obj_set_style_bg_color(r, lv_color_hex(COLORE_VOCE), 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_set_style_border_color(r, lv_color_hex(0x262522), 0);
    lv_obj_set_style_radius(r, 12, 0);
    lv_obj_set_style_pad_all(r, 8, 0);
    lv_obj_set_style_pad_column(r, 8, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(r, tocco_voce_punto, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    // Colonna dei testi: non toccabile, cosi' il tocco arriva alla riga.
    lv_obj_t *col = lv_obj_create(r);
    lv_obj_remove_style_all(col);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 4, 0);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *b = scritta_punto(col, &lv_font_montserrat_18, COLORE_TESTO);
    const char *sigla = sigla_voce(v);
    if (sigla[0]) lv_label_set_text_fmt(b, "%s  %s", sigla, v->b);
    else lv_label_set_text(b, v->b[0] ? v->b : "-");
    // "nasce da F3" e la scadenza su una riga sola (app 200); "azione A1" si tocca e porta all'azione.
    if (v->d[0] && v->e[0]) {
        lv_obj_t *info = lv_obj_create(col);
        lv_obj_remove_style_all(info);
        lv_obj_set_size(info, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(info, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_style_pad_column(info, 10, 0);
        lv_obj_remove_flag(info, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *l = lv_label_create(info);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(COLORE_RIMANDO), 0);
        lv_label_set_text_fmt(l, "nasce da %s", v->d);
        lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(l, tocco_rimando, LV_EVENT_CLICKED, (void *)(intptr_t)(k * 2));
        lv_obj_t *sc = lv_label_create(info);
        lv_obj_set_style_text_font(sc, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(sc, lv_color_hex(COLORE_TENUE), 0);
        lv_label_set_text_fmt(sc, "entro il %s", v->e);
    } else {
        if (v->d[0]) {
            lv_obj_t *l = scritta_punto(col, &lv_font_montserrat_16, COLORE_RIMANDO);
            lv_label_set_text_fmt(l, "nasce da %s", v->d);
            lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(l, tocco_rimando, LV_EVENT_CLICKED, (void *)(intptr_t)(k * 2));
        }
        if (v->e[0]) lv_label_set_text_fmt(scritta_punto(col, &lv_font_montserrat_16, COLORE_TENUE), "entro il %s", v->e);
    }
    if (v->a[0]) {
        lv_obj_t *l = scritta_punto(col, &lv_font_montserrat_16, COLORE_RIMANDO);
        lv_label_set_text_fmt(l, "azione %s", v->a);
        lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(l, tocco_rimando, LV_EVENT_CLICKED, (void *)(intptr_t)(k * 2 + 1));
    }
    if (v->p[0]) {
        lv_obj_t *c = scritta_punto(col, &lv_font_montserrat_16, COLORE_TENUE);
        lv_label_set_text(c, v->p);
        lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
        p_voce[k] = c;
    }
    // Rispondi su un esito (con la sua sigla, come nell'app): sta col contesto e si vede quando la voce si apre.
    if (s == SEZ_FATTO && punto->rv && v->id[0] && v->g[0]) {
        p_risp[k] = tasto_piccolo(col, "Rispondi", tocco_rispondi, k);
        lv_obj_add_flag(p_risp[k], LV_OBJ_FLAG_HIDDEN);
    }
    if (s == SEZ_FATTO && v->id[0]) tasto_piccolo_stile(r, "Letto", 78, true, tocco_letto_voce, k);
    if (s == SEZ_AZIONI && v->id[0] && v->c[0]) p_fatto[k] = tasto_piccolo_stile(r, "Fatto", 78, true, tocco_fatta, k);
    // Sotto una domanda le scelte pronte, Rispondi e il cestino (app 118); sotto un'azione il suo Rispondi.
    const bool domanda_id = s == SEZ_DOMANDE && v->id[0];
    const bool risp_domanda = domanda_id && punto->rv;
    const bool risp_azione = s == SEZ_AZIONI && v->id[0] && v->c[0] && punto->rv;
    if (domanda_id || risp_azione) {
        const bool inviata = scelta_inviata[0] && strcmp(scelta_inviata, v->id) == 0;
        lv_obj_t *fila = lv_obj_create(sezioni);
        p_fila[k] = fila;
        lv_obj_remove_style_all(fila);
        lv_obj_set_size(fila, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(fila, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_flex_align(fila, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(fila, 8, 0);
        lv_obj_set_style_pad_column(fila, 8, 0);
        lv_obj_remove_flag(fila, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(fila, LV_OBJ_FLAG_SCROLLABLE);
        for (int j = 0; s == SEZ_DOMANDE && j < v->nq && j < PUNTO_Q_N; j++) {
            p_sc[k][j] = tasto_scelta(fila, v->q[j], j == v->r, k * PUNTO_Q_N + j);
            if (inviata) abilita(p_sc[k][j], false);
        }
        if (risp_domanda || risp_azione) p_risp[k] = tasto_piccolo(fila, "Rispondi", tocco_rispondi, k);
        if (domanda_id) tasto_cestino(fila, tocco_superata, k);
    }
}

// Rifa le sezioni da `punto`. Col blocco di LVGL preso. Come sul telefono (02/12/2026 sera: "Fatto 0, In lavoro 0, In coda 0"
// occupano spazio): una sezione vuota non si disegna, e se sono vuote tutte resta una riga sola, "Niente di nuovo.". Sopra le sezioni
// l'ultimo messaggio dell'utente ("Tu: ..."), come nell'app; la scelta Claude | Locale si vede solo se il PC la offre.
static void disegna_punto_bloccato(void)
{
    const bool stesso = disegnato_id[0] && strcmp(disegnato_id, punto->id) == 0;
    const int32_t prima_y = lv_obj_get_scroll_y(assistente);
    lv_obj_clean(sezioni);
    memset(p_voce, 0, sizeof p_voce);
    memset(p_sc, 0, sizeof p_sc);
    memset(p_fatto, 0, sizeof p_fatto);
    memset(p_riga, 0, sizeof p_riga);
    memset(p_fila, 0, sizeof p_fila);
    memset(p_risp, 0, sizeof p_risp);
    abilita(tasti_voce[QUALE_PUNTO].ripeti, true);
    if (tasto_motore) visibile(tasto_motore, punto->loc || punto->cl);   // nelle Impostazioni (03/12/2026)
    scrivi_motore_bloccato();
    scrivi_limiti_bloccato();
    if (punto->u[0]) lv_label_set_text_fmt(scritta_punto(sezioni, &lv_font_montserrat_16, COLORE_TENUE), "Tu: %s", punto->u);
    int mostrate = 0;
    for (int s = 0; s < PUNTO_SEZIONI; s++) {
        if (punto->n[s] == 0 && punto->nv[s] == 0) continue;
        mostrate++;
        // Letto sta accanto al titolo di Fatto (21/12/2026), non su una riga sua: una fila col titolo che prende lo spazio rimasto.
        const bool con_letto = s == SEZ_FATTO && punto->nv[0] > 0 && punto->id[0];
        lv_obj_t *dove = sezioni;
        if (con_letto) {
            dove = lv_obj_create(sezioni);
            lv_obj_remove_style_all(dove);
            lv_obj_set_size(dove, LV_PCT(100), LV_SIZE_CONTENT);
            lv_obj_set_flex_flow(dove, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(dove, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_column(dove, 12, 0);
            lv_obj_remove_flag(dove, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_remove_flag(dove, LV_OBJ_FLAG_SCROLLABLE);
        }
        lv_obj_t *t = scritta_punto(dove, &lv_font_montserrat_18, PUNTO_COLORI[s]);
        lv_label_set_text_fmt(t, "%s  %d", PUNTO_TITOLI[s], punto->n[s]);
        if (con_letto) {
            lv_obj_set_width(t, 0);           // in fila: la larghezza la da' flex_grow, non il 100% di scritta_punto
            lv_obj_set_flex_grow(t, 1);
            tasto_piccolo_stile(dove, "Letto", 82, true, tocco_letto_tutto, 0);
        }
        for (int i = 0; i < punto->nv[s]; i++) riga_punto(s, i);
        if (punto->n[s] > punto->nv[s]) lv_label_set_text_fmt(scritta_punto(sezioni, &lv_font_montserrat_16, COLORE_TENUE), "+%d", punto->n[s] - punto->nv[s]);
    }
    if (!mostrate) lv_label_set_text(scritta_punto(sezioni, &lv_font_montserrat_18, COLORE_TENUE), "Niente di nuovo.");
    aggiorna_rispondi_bloccato();
    // Le voci che erano aperte si riaprono (in ordine di schermo: la prima fa da ancora); quelle sparite si dimenticano.
    bool trovata[APERTE_N] = { false };
    lv_obj_t *ancora = NULL;
    for (int k = 0; k < APERTE_N; k++) {
        if (!p_riga[k]) continue;
        char c[41];
        chiave_voce(&punto->v[k / PUNTO_VOCI][k % PUNTO_VOCI], c, sizeof c);
        for (int j = 0; j < APERTE_N; j++) {
            if (!aperte[j][0] || trovata[j] || strcmp(aperte[j], c) != 0) continue;
            trovata[j] = true;
            apri_voce(k, true);
            if (!ancora) ancora = p_riga[k];
            break;
        }
    }
    for (int j = 0; j < APERTE_N; j++) if (!trovata[j]) aperte[j][0] = 0;
    // La voce che si stava leggendo resta in vista; senza voci aperte lo stesso punto resta dov'era, uno nuovo riparte dall'alto.
    lv_obj_update_layout(assistente);
    if (ancora) lv_obj_scroll_to_view_recursive(ancora, LV_ANIM_OFF);
    else lv_obj_scroll_to_y(assistente, stesso ? prima_y : 0, LV_ANIM_OFF);
    snprintf(disegnato_id, sizeof disegnato_id, "%s", punto->id);
}

// Dopo un rifiuto del PC (dal dialogo): la domanda torna rispondibile. Prende il blocco di LVGL.
static void scelta_riaccendi(void)
{
    bsp_display_lock(0);
    scelta_inviata[0] = 0;
    if (punto && !punto_mai) disegna_punto_bloccato();
    bsp_display_unlock();
}

// Risposta a "punto", nel dialogo. Il JSON si legge senza il blocco di LVGL; il blocco solo per scambiare le copie e ridisegnare,
// e solo se il punto e' cambiato (id, quando o letto). Un punto con id nuovo, voce pronta e non letto si annuncia secondo la
// modalita': Volume lo legge, Vibrazione vibra una volta, Silenzioso niente. Col pannello di una risposta aperto non si
// annuncia (quella risposta si e' appena sentita o vista) e l'id conta come gia' annunciato.
// Il punto non e' arrivato (11/12/2026): finche' non se n'e' mai disegnato uno, al posto di "Chiedo al PC..." il motivo,
// cosi' la schermata non resta ferma senza dire perche'. Un punto gia' disegnato resta com'e'.
static char punto_stato_mostrato[128];

static void punto_non_arrivato(const char *testo)
{
    if (!sezioni || !testo) return;
    bsp_display_lock(0);
    if (!disegnato_id[0] && strcmp(punto_stato_mostrato, testo) != 0) {
        snprintf(punto_stato_mostrato, sizeof punto_stato_mostrato, "%s", testo);
        lv_obj_clean(sezioni);
        lv_label_set_text(scritta_punto(sezioni, &lv_font_montserrat_18, COLORE_TENUE), testo);
    }
    bsp_display_unlock();
}

static void punto_ricevi(const cJSON *r)
{
    silenzio_leggi(r);   // lo stato della voce vale anche se il punto non cambia (scelta del 03/12/2026)
    ora_leggi(r);
    reti_leggi(r);
    if (!punto || !punto_nuovo) return;
    punto_t *q = punto_nuovo;
    memset(q, 0, sizeof *q);
    q->lim_h = -1;
    q->lim_s = -1;
    q->lim_eta = -1;
    copia(q->id, sizeof q->id, cJSON_GetObjectItemCaseSensitive(r, "id"));
    const cJSON *quando = cJSON_GetObjectItemCaseSensitive(r, "quando");
    q->quando = cJSON_IsNumber(quando) ? quando->valuedouble : 0;
    q->audio = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "audio"));
    q->letto = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "letto"));
    q->rv = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "rv"));
    q->loc = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "loc"));
    const cJSON *lim = cJSON_GetObjectItemCaseSensitive(r, "lim");
    if (cJSON_IsObject(lim)) {
        const cJSON *lx = cJSON_GetObjectItemCaseSensitive(lim, "h");
        if (cJSON_IsNumber(lx) && lx->valueint >= 0 && lx->valueint <= 100) q->lim_h = (int8_t)lx->valueint;
        lx = cJSON_GetObjectItemCaseSensitive(lim, "s");
        if (cJSON_IsNumber(lx) && lx->valueint >= 0 && lx->valueint <= 100) q->lim_s = (int8_t)lx->valueint;
        copia(q->lim_hr, sizeof q->lim_hr, cJSON_GetObjectItemCaseSensitive(lim, "hr"));
        copia(q->lim_sr, sizeof q->lim_sr, cJSON_GetObjectItemCaseSensitive(lim, "sr"));
        lx = cJSON_GetObjectItemCaseSensitive(lim, "a");
        if (cJSON_IsNumber(lx) && lx->valueint >= 0) q->lim_eta = (int16_t)(lx->valueint > 30000 ? 30000 : lx->valueint);
    }
    const cJSON *nuvola = NULL;   // cl (03/12/2026): i nomi che non conosce non contano
    cJSON_ArrayForEach(nuvola, cJSON_GetObjectItemCaseSensitive(r, "cl")) {
        if (!cJSON_IsString(nuvola)) continue;
        for (int m = MOTORE_SCALEWAY; m < MOTORE_N; m++)
            if (strcmp(nuvola->valuestring, MOTORE_MOD[m]) == 0) q->cl |= (uint8_t)(1u << m);
    }
    // mv, ef (08/12/2026): un elemento che non e' un testo chiude l'elenco, cosi' le posizioni restano quelle del PC.
    const cJSON *mv = cJSON_GetObjectItemCaseSensitive(r, "mv"), *el = NULL;
    for (int m = 0; m < MOTORE_N && cJSON_IsObject(mv); m++) {
        cJSON_ArrayForEach(el, cJSON_GetObjectItemCaseSensitive(mv, MOTORE_MOD[m])) {
            if (!cJSON_IsString(el) || q->nmv[m] >= PUNTO_MV_N) break;
            copia(q->mv[m][q->nmv[m]++], PUNTO_MV_L, el);
        }
    }
    cJSON_ArrayForEach(el, cJSON_GetObjectItemCaseSensitive(r, "ef")) {
        if (!cJSON_IsString(el) || q->nef >= PUNTO_MV_N) break;
        copia(q->ef[q->nef++], PUNTO_MV_L, el);
    }
    copia(q->u, sizeof q->u, cJSON_GetObjectItemCaseSensitive(r, "u"));
    const cJSON *sez = NULL;
    cJSON_ArrayForEach(sez, cJSON_GetObjectItemCaseSensitive(r, "s")) {
        const cJSON *k = cJSON_GetObjectItemCaseSensitive(sez, "k");
        int s = -1;
        for (int j = 0; j < PUNTO_SEZIONI && cJSON_IsString(k); j++) if (strcmp(k->valuestring, PUNTO_CHIAVI[j]) == 0) s = j;
        if (s < 0) continue;
        int i = 0;
        const cJSON *x = NULL;
        cJSON_ArrayForEach(x, cJSON_GetObjectItemCaseSensitive(sez, "v")) {
            if (i >= PUNTO_VOCI) break;
            voce_punto_t *v = &q->v[s][i++];
            copia(v->id, sizeof v->id, cJSON_GetObjectItemCaseSensitive(x, "id"));
            copia(v->c, sizeof v->c, cJSON_GetObjectItemCaseSensitive(x, "c"));
            copia(v->g, sizeof v->g, cJSON_GetObjectItemCaseSensitive(x, "g"));
            copia(v->d, sizeof v->d, cJSON_GetObjectItemCaseSensitive(x, "d"));
            copia(v->e, sizeof v->e, cJSON_GetObjectItemCaseSensitive(x, "e"));
            copia(v->b, sizeof v->b, cJSON_GetObjectItemCaseSensitive(x, "b"));
            copia(v->p, sizeof v->p, cJSON_GetObjectItemCaseSensitive(x, "p"));
            // Codici delle azioni che nascono da un esito: ["A1","A2"] diventa "A1 A2".
            const cJSON *it = NULL;
            cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(x, "a")) {
                if (!cJSON_IsString(it)) continue;
                const size_t l = strlen(v->a);
                snprintf(v->a + l, sizeof v->a - l, "%s%s", l ? " " : "", it->valuestring);
            }
            // Scelte pronte di una domanda e indice della consigliata (-1 se il PC non ne indica una: la memoria azzerata direbbe 0).
            v->nq = 0;
            v->r = -1;
            cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(x, "q")) {
                if (v->nq >= PUNTO_Q_N) break;
                if (cJSON_IsString(it)) { copia(v->q[v->nq], PUNTO_Q, it); v->nq++; }
            }
            const cJSON *cons = cJSON_GetObjectItemCaseSensitive(x, "r");
            if (cJSON_IsNumber(cons) && cons->valueint >= 0 && cons->valueint < v->nq) v->r = (int8_t)cons->valueint;
        }
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(sez, "n");
        q->nv[s] = i;
        q->n[s] = cJSON_IsNumber(n) && n->valueint >= i ? n->valueint : i;
    }
    bsp_display_lock(0);
    // La domanda a cui si e' risposto non c'e' piu' nel messaggio: i suoi tasti spenti non servono piu'.
    if (scelta_inviata[0]) {
        bool ancora = false;
        for (int i = 0; i < q->nv[SEZ_DOMANDE]; i++) if (strcmp(q->v[SEZ_DOMANDE][i].id, scelta_inviata) == 0) ancora = true;
        if (!ancora) scelta_inviata[0] = 0;
    }
    // La voce a cui si stava per rispondere non c'e' piu' nel messaggio (risolta dal telefono o dal PC): la risposta si annulla e la
    // fascia lo dice, cosi' il prossimo messaggio a voce non finisce in una conversazione che non si vede piu'.
    if (risp_id[0]) {
        bool ancora = false;
        for (int s = 0; s < PUNTO_SEZIONI; s++)
            for (int i = 0; i < q->nv[s]; i++) if (strcmp(q->v[s][i].id, risp_id) == 0 && strcmp(sigla_voce(&q->v[s][i]), risp_sigla) == 0) ancora = true;
        if (!ancora) { risp_id[0] = 0; risp_sigla[0] = 0; lv_label_set_text(etichetta_messaggio, "Risposta annullata: la voce non c'e' piu'"); aggiorna_rispondi_bloccato(); }
    }
    // Uguale solo se uguale in tutto (seconda passata, 02/12/2026 sera): col solo id, quando e letto restavano sullo schermo i passi
    // vecchi di un lavoro, le voci tolte con Letto e il tasto Ripeti spento quando la voce arrivava dopo il messaggio provvisorio
    // (stesso id). Le due copie partono azzerate (memset qui sopra, calloc all'avvio), quindi il confronto byte per byte e' giusto.
    // punto_forza: dopo un Letto si ridisegna comunque, cosi' una voce nascosta al tocco torna se il PC non l'ha tolta.
    const bool uguale = !punto_mai && !punto_forza && memcmp(punto, q, sizeof *q) == 0;
    // "Visto" si rimanda solo per un punto nuovo (come prima: id, quando o letto cambiati), non per un passo in piu' o una voce tolta.
    const bool nuovo = punto_mai || strcmp(punto->id, q->id) != 0 || punto->quando != q->quando || punto->letto != q->letto;
    punto_forza = false;
    if (!uguale) {
        punto_nuovo = punto;
        punto = q;
        punto_mai = false;
        disegna_punto_bloccato();
        if (nuovo) punto_visto_mandato = false;
    }
    const bool pannello_aperto = !lv_obj_has_flag(pannello_voce, LV_OBJ_FLAG_HIDDEN);
    bsp_display_unlock();
    // Aggiornami (21/12/2026): il riepilogo appena arrivato, nuovo o uguale, si legge subito (se non e' muto).
    const uint32_t ad = punto_aggiorna_dal;
    if (ad) {
        punto_aggiorna_dal = 0;
        if (adesso_ms() - ad < PUNTO_RILEGGI_MS) {
            if (!punto->id[0]) {
                stato_voce("Aggiornato: niente di nuovo", false);
                return;
            }
            if (voce_silenziata) {
                stato_voce("Aggiornato (voce spenta)", false);
                return;
            }
            snprintf(punto_id_ascolta, sizeof punto_id_ascolta, "%s", punto->id);
            snprintf(punto_annunciato, sizeof punto_annunciato, "%s", punto->id);   // non lo rilegge anche da solo
            punto_ascolta_richiesta = true;
            sveglia_compiti();
            return;
        }
    }
    // Aggiornami andato a vuoto su un riepilogo vecchio (21/12/2026): col punto nuovo si rilegge, una volta.
    const uint32_t rd = punto_rileggi_dal;
    if (rd) {
        punto_rileggi_dal = 0;
        if (adesso_ms() - rd < PUNTO_RILEGGI_MS && punto->id[0] && strcmp(punto->id, punto_rileggi_id) != 0) {
            snprintf(punto_id_ascolta, sizeof punto_id_ascolta, "%s", punto->id);
            snprintf(punto_annunciato, sizeof punto_annunciato, "%s", punto->id);   // non lo rilegge anche da solo
            punto_ritentato = true;
            punto_ascolta_richiesta = true;
            sveglia_compiti();
            return;
        }
        stato_voce("Il PC non ha la voce pronta: riprova fra poco", false);   // stesso id o troppo tardi: l'errore di prima
    }
    if (!punto->id[0] || !punto->audio || punto->letto || strcmp(punto->id, punto_annunciato) == 0) return;
    // A schermo spento (il controllo periodico, 19/12/2026) non si legge ne' vibra: si annuncia al primo punto a schermo acceso.
    if (schermo_spento) return;
    snprintf(punto_annunciato, sizeof punto_annunciato, "%s", punto->id);
    if (pannello_aperto) return;
    if (modalita == MODALITA_VOLUME && !voce_silenziata) {
        snprintf(punto_id_ascolta, sizeof punto_id_ascolta, "%s", punto->id);
        punto_ascolta_richiesta = true;
        sveglia_compiti();
    } else if (modalita == MODALITA_VOLUME) {
        vibra(90);   // voce silenziata dal tasto: avvisa solo la vibrazione
    } else if (modalita == MODALITA_VIBRAZIONE) {
        vibra(90);
    }
}

// Visto (dal compito `ritocco`, ogni 2 s): il punto e' rimasto PUNTO_VISTO_MS sullo schermo acceso, col pannello della voce e
// la schermata Wifi e le Impostazioni chiusi. Una volta per punto.
static void punto_visto_controlla(uint32_t t)
{
    if (!punto) return;
    char id[33];
    bsp_display_lock(0);
    const bool in_vista = sbloccato && !schermo_spento && !in_impostazioni && !punto_mai && punto->id[0]
                          && lv_obj_has_flag(pannello_voce, LV_OBJ_FLAG_HIDDEN) && !wifi_schermo_aperto();
    snprintf(id, sizeof id, "%s", punto->id);
    bsp_display_unlock();
    if (!in_vista) { punto_mostrato_ms = 0; return; }
    if (punto_visto_mandato) return;
    if (!punto_mostrato_ms) { punto_mostrato_ms = t ? t : 1; return; }
    if (t - punto_mostrato_ms < PUNTO_VISTO_MS) return;
    punto_visto_mandato = true;
    char json[96];
    snprintf(json, sizeof json, "{\"t\":\"punto_visto\",\"id\":\"%.32s\"}", id);
    spedisci(json);
}

// ---- approvazioni dall'orologio (29/11/2026) ----------------------------------------------------------------------
// Decisione del 29/11/2026: le richieste di approvazione (chiavi dei comandi, pubblicazioni) si approvano anche da qui, con due
// tocchi: "Si'" diventa "Confermo" per CONFERMA_MS, e solo il secondo tocco manda "approva" (PROTOCOLLO.md del PC,
// "Approvazioni dall'orologio"). Il segreto che apre la serratura `orologio` lo genera l'orologio col generatore hardware
// (esp_fill_random, con la wifi accesa: numeri veri), lo scrive in NVS PRIMA di mandarlo e non lo mostra ne' lo scrive nel
// registro; al PC va solo dentro le buste cifrate. Finche' il PC non dice `ser` si rimanda "approvatore" ogni
// APPROVATORE_OGNI_MS. Le richieste si chiedono insieme al punto (stesso ritmo, `ritocco`) e stanno in cima alla schermata
// dell'assistente, una scheda per richiesta; una richiesta nuova vibra in ogni modalita' tranne Silenzioso.
#define RICHIESTE_MAX 3                       // OROLOGIO_RICHIESTE_MAX del PC: le altre restano sul telefono
// Ogni quanto, a schermo spento e in modalita' In ascolto, si chiedono le richieste (il PC non puo' chiamare l'orologio: e'
// l'orologio che chiede). Assoluto: e' il tempo d'attesa accettabile per un'approvazione. 13/12/2026, scelta dell'utente per la
// batteria: ogni 15 minuti (era 30 s); con lo schermo acceso si chiede subito (punto_da_chiedere) e poi a ogni PUNTO_OGNI_MS.
#define RICHIESTE_SPENTO_OGNI_MS (15u * 60u * 1000u)
#define CONFERMA_MS   5000                    // il tempo per il secondo tocco ("Confermo"), poi torna "Si'"
// Una richiesta di diventare approvatore vive sul PC VITA_RICHIESTA_SERRATURA_MS (10 minuti) e ne resta una sola in attesa:
// rimandarla piu' spesso farebbe solo suonare il telefono di nuovo. Lo stesso numero, non scalato.
#define APPROVATORE_OGNI_MS (10 * 60 * 1000)
typedef struct { char id[33]; char t[84]; char d[204]; char v[48]; bool live; } richiesta_app_t;
static richiesta_app_t *rich = NULL;          // PSRAM, RICHIESTE_MAX; si tocca col blocco di LVGL
static int n_rich = 0, n_rich_tot = 0;
static bool appr_ser = false;                 // il PC ha la serratura `orologio` (solo il dialogo)
static bool richieste_mai = true;             // nessun elenco ancora disegnato
static char rich_firma[RICHIESTE_MAX * 33 + 4];   // gli id a schermo in fila: lo stesso elenco non si ridisegna
static char rich_viste[RICHIESTE_MAX * 33 + 4];   // gli id gia' segnalati con la vibrazione (solo il dialogo)
static char appr_riga[72];                    // la riga discreta sullo stato dell'approvatore, "" = niente
static lv_obj_t *box_rich = NULL;
static lv_obj_t *si_tasto[RICHIESTE_MAX], *no_tasto[RICHIESTE_MAX], *si_testo[RICHIESTE_MAX];
static uint32_t conferma_fino[RICHIESTE_MAX];  // 0 = "Si'", altrimenti fino a quando vale "Confermo"
static uint32_t approvatore_inviato_ms = 0;
static bool approvatore_mai = true;

// Primo e secondo tocco su "Si'". Callback di LVGL, blocco gia' preso.
static void tocco_si(lv_event_t *e)
{
    const int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (!rich || k < 0 || k >= n_rich || !si_testo[k]) return;
    const uint32_t t = adesso_ms();
    if (!conferma_fino[k] || (int32_t)(t - conferma_fino[k]) >= 0) {
        conferma_fino[k] = (t + CONFERMA_MS) | 1;
        lv_label_set_text(si_testo[k], "Confermo");
        vibra(30);
        return;
    }
    conferma_fino[k] = 0;
    char s[65], json[160];
    if (!memoria_segreto_approva(s)) { lv_label_set_text(etichetta_messaggio, "Approvazioni: l'orologio non e' ancora approvatore"); vibra(250); return; }
    snprintf(json, sizeof json, "{\"t\":\"approva\",\"id\":\"%.32s\",\"segreto\":\"%.64s\"}", rich[k].id, s);
    const bool in_coda = spedisci(json);
    memset(s, 0, sizeof s);
    memset(json, 0, sizeof json);
    if (!in_coda) { lv_label_set_text(etichetta_messaggio, "Approvazione non partita: riprova"); vibra(250); lv_label_set_text(si_testo[k], "Si'"); return; }
    lv_label_set_text(si_testo[k], "Invio...");
    abilita(si_tasto[k], false);
    abilita(no_tasto[k], false);
    vibra(90);   // non vibra_due: aspetterebbe 220 ms col blocco di LVGL preso
}

static void tocco_no(lv_event_t *e)
{
    const int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (!rich || k < 0 || k >= n_rich) return;
    char json[96];
    snprintf(json, sizeof json, "{\"t\":\"nega\",\"id\":\"%.32s\"}", rich[k].id);
    if (!spedisci(json)) { lv_label_set_text(etichetta_messaggio, "Risposta non partita: riprova"); vibra(250); return; }
    conferma_fino[k] = 0;
    abilita(si_tasto[k], false);
    abilita(no_tasto[k], false);
    vibra(60);
}

// "Confermo" non toccato in tempo torna "Si'". Timer di LVGL (blocco gia' preso).
static void timer_conferma(lv_timer_t *tm)
{
    (void)tm;
    const uint32_t t = adesso_ms();
    for (int k = 0; k < RICHIESTE_MAX; k++) {
        if (!conferma_fino[k] || (int32_t)(t - conferma_fino[k]) < 0) continue;
        conferma_fino[k] = 0;
        if (si_testo[k]) lv_label_set_text(si_testo[k], "Si'");
    }
}

// Le schede in cima alla schermata, da `rich`. Col blocco di LVGL preso.
static void disegna_richieste_bloccato(void)
{
    lv_obj_clean(box_rich);
    memset(si_tasto, 0, sizeof si_tasto);
    memset(no_tasto, 0, sizeof no_tasto);
    memset(si_testo, 0, sizeof si_testo);
    memset(conferma_fino, 0, sizeof conferma_fino);
    for (int k = 0; k < n_rich; k++) {
        const richiesta_app_t *q = &rich[k];
        lv_obj_t *c = lv_obj_create(box_rich);
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(c, lv_color_hex(q->live ? 0x2B1515 : COLORE_VOCE), 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(c, 12, 0);
        lv_obj_set_style_pad_all(c, 10, 0);
        lv_obj_set_style_pad_row(c, 6, 0);
        lv_obj_set_style_border_color(c, lv_color_hex(q->live ? COLORE_LIVE : COLORE_ORO), 0);
        lv_obj_set_style_border_width(c, q->live ? 2 : 1, 0);
        lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
        lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
        if (q->live) lv_label_set_text(scritta_punto(c, &lv_font_montserrat_18, COLORE_LIVE), "PUBBLICAZIONE LIVE");
        lv_label_set_text(scritta_punto(c, &lv_font_montserrat_18, COLORE_TESTO), q->t[0] ? q->t : "Richiesta di approvazione");
        if (q->d[0]) lv_label_set_text(scritta_punto(c, &lv_font_montserrat_16, COLORE_TENUE), q->d);
        if (q->v[0]) lv_label_set_text_fmt(scritta_punto(c, &lv_font_montserrat_16, COLORE_TENUE), "Chiave: %s", q->v);
        lv_obj_t *fila = lv_obj_create(c);
        lv_obj_remove_style_all(fila);
        lv_obj_set_size(fila, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(fila, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(fila, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_remove_flag(fila, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(fila, LV_OBJ_FLAG_SCROLLABLE);
        si_tasto[k] = tasto_voce_w(fila, "Si'", 118, true, tocco_si, k, &si_testo[k]);
        no_tasto[k] = tasto_voce(fila, "No", tocco_no, k, NULL);
    }
    if (n_rich_tot > n_rich) lv_label_set_text_fmt(scritta_punto(box_rich, &lv_font_montserrat_16, COLORE_TENUE), "+%d sul telefono", n_rich_tot - n_rich);
    if (appr_riga[0]) lv_label_set_text(scritta_punto(box_rich, &lv_font_montserrat_16, COLORE_TENUE), appr_riga);
    visibile(box_rich, n_rich > 0 || appr_riga[0]);
}

static void ridisegna_richieste(void)
{
    if (!box_rich || !rich) return;
    bsp_display_lock(0);
    disegna_richieste_bloccato();
    bsp_display_unlock();
}

// Se serve, manda "approvatore" (dal dialogo, dopo un elenco con ser falso). Il segreto si genera solo se non c'e', e si
// scrive in NVS prima dell'invio: se la busta parte e la risposta si perde, l'orologio ha gia' il segreto che il PC conosce.
static void approvatore_se_serve(void)
{
    if (appr_ser) { if (appr_riga[0]) { appr_riga[0] = 0; ridisegna_richieste(); } return; }
    const uint32_t t = adesso_ms();
    if (!approvatore_mai && t - approvatore_inviato_ms < APPROVATORE_OGNI_MS) return;
    char s[65];
    if (!memoria_segreto_approva(s)) {
        uint8_t b[32];
        esp_fill_random(b, sizeof b);
        for (int i = 0; i < 32; i++) snprintf(s + 2 * i, 3, "%02x", b[i]);
        memset(b, 0, sizeof b);
        if (!memoria_imposta_segreto_approva(s)) { memset(s, 0, sizeof s); ESP_LOGW(TAG, "approvatore: segreto non salvato"); return; }
    }
    char json[160];
    snprintf(json, sizeof json, "{\"t\":\"approvatore\",\"segreto\":\"%.64s\"}", s);
    const bool in_coda = spedisci(json);
    memset(s, 0, sizeof s);
    memset(json, 0, sizeof json);
    if (!in_coda) return;   // coda piena: al prossimo elenco
    approvatore_inviato_ms = t;
    approvatore_mai = false;
}

// Risposta a "richieste" (dialogo): il JSON si legge senza blocco, il blocco solo per scambiare e ridisegnare.
static void richieste_ricevi(const cJSON *r)
{
    if (!rich) return;
    appr_ser = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "ser"));
    richiesta_app_t nuove[RICHIESTE_MAX];
    memset(nuove, 0, sizeof nuove);
    int k = 0;
    const cJSON *x = NULL;
    cJSON_ArrayForEach(x, cJSON_GetObjectItemCaseSensitive(r, "r")) {
        if (k >= RICHIESTE_MAX) break;
        richiesta_app_t *q = &nuove[k];
        copia(q->id, sizeof q->id, cJSON_GetObjectItemCaseSensitive(x, "id"));
        if (!q->id[0]) continue;
        copia(q->t, sizeof q->t, cJSON_GetObjectItemCaseSensitive(x, "t"));
        copia(q->d, sizeof q->d, cJSON_GetObjectItemCaseSensitive(x, "d"));
        copia(q->v, sizeof q->v, cJSON_GetObjectItemCaseSensitive(x, "v"));
        q->live = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(x, "live"));
        k++;
    }
    const cJSON *n = cJSON_GetObjectItemCaseSensitive(r, "n");
    const int tot = cJSON_IsNumber(n) && n->valueint >= k ? n->valueint : k;
    char firma[sizeof rich_firma];
    firma[0] = 0;
    bool nuova = false;
    for (int i = 0; i < k; i++) {
        strncat(firma, nuove[i].id, sizeof firma - strlen(firma) - 1);
        if (!strstr(rich_viste, nuove[i].id)) nuova = true;
    }
    snprintf(rich_viste, sizeof rich_viste, "%s", firma);
    if (nuova && modalita != MODALITA_SILENZIOSO) vibra_due();
    if (!richieste_mai && strcmp(firma, rich_firma) == 0 && tot == n_rich_tot) return;
    bsp_display_lock(0);
    memcpy(rich, nuove, sizeof nuove);
    n_rich = k;
    n_rich_tot = tot;
    snprintf(rich_firma, sizeof rich_firma, "%s", firma);
    richieste_mai = false;
    if (box_rich) disegna_richieste_bloccato();
    // Una richiesta NUOVA a schermo spento lo accende sulla richiesta con Si'/No (29/11/2026, eccezione voluta a "solo PWR
    // accende": senza, chi porta l'orologio non sa che deve guardare). La schermata dell'assistente si mostra in cima, dove stanno
    // le richieste; un pannello di risposta rimasto aperto si chiude (la risposta resta nell'app). Solo da sbloccato: da
    // bloccato la richiesta si vedrebbe comunque solo dopo lo sblocco.
    if (nuova && schermo_spento && sbloccato) {
        accendi_bloccato();
        if (pannello_voce) visibile(pannello_voce, false);
        in_impostazioni = false;
        aggiorna_bloccato();
        if (assistente) lv_obj_scroll_to_y(assistente, 0, LV_ANIM_OFF);
        lv_display_trigger_activity(NULL);
    }
    bsp_display_unlock();
}

// Le risposte del PC ai messaggi delle approvazioni (dialogo). Bloccato: lo schermo torna a quello di blocco.
static void approvazioni_risposta(const char *inviato, const cJSON *r, bool ok, const char *motivo)
{
    if (!ok && strcmp(motivo, "bloccato") == 0) { sbloccato = false; messaggio(TESTO_BLOCCATO); return; }
    if (strstr(inviato, "\"richieste\"")) {
        // L'approvatore si rimanda solo a schermo acceso: a schermo spento (modalita' In ascolto) rimandarlo ogni 10 minuti
        // farebbe suonare il telefono senza che nessuno guardi l'orologio.
        if (ok) { richieste_ricevi(r); if (!schermo_spento) approvatore_se_serve(); }
        return;
    }
    if (strstr(inviato, "\"approvatore\"")) {
        if (ok) snprintf(appr_riga, sizeof appr_riga, "Approvazioni: in attesa del si' sul telefono");
        else if (strcmp(motivo, "senza_telefono") == 0) snprintf(appr_riga, sizeof appr_riga, "Approvazioni: nessun telefono abbinato");
        else if (strcmp(motivo, "formato") == 0) {   // segreto rovinato: se ne fa uno nuovo al prossimo elenco
            memoria_togli_segreto_approva();
            approvatore_mai = true;
            snprintf(appr_riga, sizeof appr_riga, "Approvazioni: riprovo");
        } else snprintf(appr_riga, sizeof appr_riga, "Approvazioni: il PC dice %.40s", motivo);
        ridisegna_richieste();
        return;
    }
    // "approva" o "nega": un tocco di chi porta l'orologio, quindi l'esito si dice sempre.
    const bool si = strstr(inviato, "\"approva\"") != NULL;
    if (ok) {
        messaggio(si ? "Approvato" : "Negato");
    } else {
        char riga[80];
        const cJSON *rim = cJSON_GetObjectItemCaseSensitive(r, "rimasti");
        if (strcmp(motivo, "materiale") == 0 && cJSON_IsNumber(rim) && rim->valueint <= 0) {
            // La serratura `orologio` e' stata tolta: il segreto non vale piu'. Uno nuovo al prossimo elenco.
            memoria_togli_segreto_approva();
            appr_ser = false;
            approvatore_mai = true;
            snprintf(riga, sizeof riga, "Approvazioni tolte: chiedo di nuovo il si' al telefono");
        } else if (strcmp(motivo, "materiale") == 0) {
            snprintf(riga, sizeof riga, "Segreto rifiutato: restano %d tentativi", cJSON_IsNumber(rim) ? rim->valueint : 0);
        } else if (strcmp(motivo, "non_approvatore") == 0) {
            approvatore_mai = true;
            snprintf(riga, sizeof riga, "Orologio non approvatore: chiedo il si' al telefono");
        } else {
            snprintf(riga, sizeof riga, "%s",
                     strcmp(motivo, "scaduta") == 0 ? "Richiesta scaduta"
                     : strcmp(motivo, "decisa") == 0 ? "Richiesta gia' decisa"
                     : strcmp(motivo, "non_ammessa") == 0 ? "Questa la decide il telefono"
                     : strcmp(motivo, "voce_inesistente") == 0 ? "Chiave inesistente: richiesta caduta"
                     : strcmp(motivo, "formato") == 0 ? "Richiesta non valida"
                     : "Il PC non ha accettato");
        }
        errore_msg(si ? "approva" : "nega", riga);
        vibra(250);
    }
    spedisci("{\"t\":\"richieste\"}");   // l'elenco cambia comunque
}

// Il riquadro delle richieste in cima alla schermata (creato una volta, da disegna_assistente).
static void disegna_box_richieste(lv_obj_t *genitore)
{
    box_rich = lv_obj_create(genitore);
    lv_obj_remove_style_all(box_rich);
    lv_obj_set_size(box_rich, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box_rich, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(box_rich, 8, 0);
    lv_obj_remove_flag(box_rich, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(box_rich, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(box_rich, LV_OBJ_FLAG_HIDDEN);
    conferma_timer = lv_timer_create(timer_conferma, 500, NULL);   // fermato a schermo spento (lvgl_lento)
}

// ---- schermata Impostazioni (29/11/2026) -------------------------------------------------------------------------
// Al posto dei tasti sparsi: la schermata dell'assistente tiene solo cio' che serve a leggere e rispondere (sezioni, richieste,
// Ripeti/Pausa/Velocizza) piu' il tasto Impostazioni; Indietro, Suono (che stava in alto a sinistra), Volume (02/12/2026), Consumo,
// Aggiorna, Wifi (interruttore, spenta di partenza dall'08/12/2026), Reti wifi, Stato e Blocca stanno qui. Tasti larghi 370 e
// alti 56 px (almeno 48). Il tasto Wifi in alto a destra e' stato tolto: da bloccato questa schermata non c'e', quindi con la
// wifi spenta e senza telefono si sblocca solo dopo aver acceso la wifi da qui (o collegato il telefono).
// Memoria: 8 tasti con la loro scritta (16 oggetti di LVGL, nella PSRAM), creati una volta e nascosti insieme al contenitore.
#define IMP_TASTO_ALTEZZA 56

// Callback di LVGL (blocco gia' preso).
static void tocco_impostazioni(lv_event_t *e)
{
    (void)e;
    vibra(30);
    in_impostazioni = true;
    lv_obj_scroll_to_y(impostazioni, 0, LV_ANIM_OFF);
    aggiorna_bloccato();
}

static void tocco_impostazioni_indietro(lv_event_t *e)
{
    (void)e;
    vibra(30);
    in_impostazioni = false;
    aggiorna_bloccato();
}

static lv_obj_t *tasto_impostazione(lv_obj_t *genitore, const char *testo, lv_event_cb_t cb, lv_obj_t **scritta)
{
    lv_obj_t *b = lv_button_create(genitore);
    lv_obj_set_size(b, 370, IMP_TASTO_ALTEZZA);
    lv_obj_set_style_radius(b, IMP_TASTO_ALTEZZA / 2, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(COLORE_TASTO), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(COLORE_BORDO), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, testo);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(COLORE_TESTO), 0);
    lv_obj_center(l);
    if (scritta) *scritta = l;
    return b;
}

// ---- schermata Emily (21/12/2026) ---------------------------------------------------------------------------------
// La chat privata con Emily (a schermo "Mimichat"), tenuta dal PC (PROTOCOLLO.md del PC, "Emily"): gli ultimi messaggi (al
// piu' EMILY_MAX, il piu' recente in alto), un tocco su una riga la fa sentire (BOOT, Indietro o un altro tocco la fermano), BOOT tenuto premuto qui
// registra un vocale per Emily, che parte SOLO col tocco su Invia: mai al rilascio, mai da solo, mai ripetuto. Un vocale non
// inviato si annulla con Annulla o uscendo. Batteria: si chiede al PC solo a schermata aperta (all'apertura e dopo un invio),
// niente vibrazione ne' avviso per i messaggi nuovi, nessuna richiesta in sottofondo; la radio segue le regole di sempre
// (`ritocco`: Bluetooth a schermo acceso, wifi solo durante uno scambio). Il lavoro di rete lo fa `parla` (piu' sotto, "Emily:
// il lavoro di rete"); qui le callback di LVGL alzano le richieste. Memoria: le righe sono oggetti di LVGL creati quando arriva
// l'elenco e cancellati all'uscita; l'elenco si legge nel buffer della risposta di `parla` (PSRAM), l'audio come la risposta letta.
#define EMILY_MAX 8
#define EMILY_TESTO_MAX 400   // caratteri di un messaggio a schermo (il PC ne manda al piu' 6000 per tutto l'elenco)
#define EMILY_CHIEDO "Chiedo i messaggi..."
static lv_obj_t *emily_lista = NULL, *emily_riga = NULL, *emily_scelta = NULL, *emily_scelta_testo = NULL;
static lv_obj_t *emily_invia_tasto = NULL, *emily_annulla_tasto = NULL;
static int emily_ids[EMILY_MAX];
static int emily_n = 0;
// Richieste per `parla`: le alzano le callback, le consuma `parla`.
static volatile bool emily_chiedi = false, emily_manda = false, emily_suona_chiesto = false;
static volatile int emily_suona = 0;             // id del messaggio da sentire
static volatile bool emily_suona_ora = false;    // un messaggio di Emily sta suonando
// Il vocale registrato e non ancora inviato o annullato (l'id del giro dato dal PC) e la sua durata: li scrivono `parla` e le
// callback, sempre col blocco di LVGL preso. emily_sospeso lo specchia per `orecchio`, che non prende il blocco.
// emily_r_butta: il vocale da annullare (lo manda `parla`, una volta).
static char emily_r[9], emily_r_butta[9];
static int emily_s = 0;
static volatile bool emily_sospeso = false, emily_butta = false;

static void emily_stato_bloccato(const char *testo) { if (emily_riga) lv_label_set_text(emily_riga, testo); }

// La riga di stato di Emily, da un compito (prende il blocco). Solo a schermata aperta.
static void emily_stato(const char *testo)
{
    bsp_display_lock(0);
    if (in_emily) emily_stato_bloccato(testo);
    bsp_display_unlock();
}

// Durata del vocale con Invia e Annulla, o niente.
static void emily_scelta_bloccato(bool si)
{
    if (!emily_scelta) return;
    if (si) lv_label_set_text_fmt(emily_scelta_testo, "Vocale di %d s", emily_s);
    abilita(emily_invia_tasto, true);
    abilita(emily_annulla_tasto, true);
    visibile(emily_scelta, si);
}

// Il vocale in sospeso passa da annullare (a `parla`).
static void emily_butta_bloccato(void)
{
    if (!emily_r[0]) return;
    memcpy(emily_r_butta, emily_r, sizeof emily_r);
    emily_r[0] = 0;
    emily_sospeso = false;
    emily_butta = true;
    emily_scelta_bloccato(false);
    sveglia_compiti();
}

// Esce dalla schermata (Indietro, blocco): ferma l'audio, annulla il vocale non inviato (durante un invio no: decide l'esito,
// emily_invia) e cancella le righe.
static void emily_esci_bloccato(void)
{
    in_emily = false;
    emily_chiedi = false;
    emily_suona_chiesto = false;
    if (emily_suona_ora) ferma_ascolto = true;
    if (!emily_manda) emily_butta_bloccato();
    if (emily_lista) lv_obj_clean(emily_lista);
    emily_n = 0;
    emily_scelta_bloccato(false);
    emily_stato_bloccato("");
}

// Callback di LVGL (blocco gia' preso).
static void tocco_emily(lv_event_t *e)
{
    (void)e;
    vibra(30);
    in_emily = true;
    emily_stato_bloccato(EMILY_CHIEDO);
    emily_chiedi = true;
    sveglia_compiti();
    aggiorna_bloccato();
}

// Solo nella V: Lista, Oggi e Mail aprono la schermata di Emily in sola lettura (una richiesta al PC all'apertura, niente
// in sottofondo; per ricaricare si esce e si rientra).
static void apri_pannello_v(lv_event_t *e, int modo, const char *titolo)
{
    emily_modo = modo;
    if (emily_titolo) lv_label_set_text(emily_titolo, titolo);
    if (emily_lista) lv_obj_clean(emily_lista);
    emily_n = 0;
    tocco_emily(e);
}

// Solo nella V (23/12/2026): To do si apre dalla pagina principale; Indietro ci torna (in_impostazioni solo finche' e' aperta).
static void tocco_todo_v(lv_event_t *e)
{
    in_impostazioni = true;
    apri_pannello_v(e, 1, "To do");
}

// Solo nella V: Vido apre il pannello della risposta (vuoto, una riga di aiuto).
static void tocco_vido_v(lv_event_t *e)
{
    (void)e;
    vibra(30);
    const char *t = lv_label_get_text(testo_voce);
    if (!t || !t[0]) lv_label_set_text(testo_voce, "Tieni premuto il tasto e parla con Vido.");
    visibile(pannello_voce, true);
    lv_obj_scroll_to_y(pannello_voce, 0, LV_ANIM_OFF);
}

static void tocco_emily_indietro(lv_event_t *e)
{
    (void)e;
    vibra(30);
    if (VARIANTE_V) in_impostazioni = false;
    emily_esci_bloccato();
    aggiorna_bloccato();
}

static void tocco_emily_riga(lv_event_t *e)
{
    const int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (emily_suona_ora) { ferma_ascolto = true; return; }   // un tocco mentre suona la ferma
    if (k < 0 || k >= emily_n || emily_suona_chiesto) return;
    vibra(30);
    emily_suona = emily_ids[k];
    emily_suona_chiesto = true;
    emily_stato_bloccato("Scarico l'audio...");
    sveglia_compiti();
}

static void tocco_emily_invia(lv_event_t *e)
{
    (void)e;
    if (!emily_r[0] || emily_manda) return;
    vibra(30);
    emily_manda = true;
    abilita(emily_invia_tasto, false);
    abilita(emily_annulla_tasto, false);
    emily_stato_bloccato("Invio a Emily...");
    sveglia_compiti();
}

static void tocco_emily_annulla(lv_event_t *e)
{
    (void)e;
    if (emily_manda) return;
    vibra(30);
    emily_butta_bloccato();
    emily_stato_bloccato("Vocale annullato");
}

// Una riga dell'elenco (col blocco preso): `k` e' il posto in emily_ids.
static void emily_riga_bloccato(int k, const char *testo, bool mio)
{
    lv_obj_t *b = lv_button_create(emily_lista);
    lv_obj_set_size(b, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(mio ? COLORE_TASTO : COLORE_CARTA), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(mio ? COLORE_BORDO : COLORE_ORO), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 10, 0);
    lv_obj_add_event_cb(b, tocco_emily_riga, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(COLORE_TESTO), 0);
    lv_label_set_text(l, testo);
}

static lv_obj_t *tasto_emily_grande(lv_obj_t *genitore, const char *testo, bool oro, lv_event_cb_t cb)
{
    lv_obj_t *s = NULL;
    lv_obj_t *b = tasto_impostazione(genitore, testo, cb, &s);
    lv_obj_set_size(b, 180, 64);
    lv_obj_set_style_radius(b, 32, 0);
    lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
    if (oro) {
        lv_obj_set_style_border_color(b, lv_color_hex(COLORE_ORO), 0);
        lv_obj_set_style_text_color(s, lv_color_hex(COLORE_ORO), 0);
    }
    return b;
}

// Il contenitore, creato una volta (disegna) e nascosto: Indietro e titolo, la lista che scorre, il vocale da inviare, lo stato.
static void disegna_emily(lv_obj_t *schermo)
{
    emily = lv_obj_create(schermo);
    lv_obj_remove_style_all(emily);
    lv_obj_set_size(emily, 390, 330);   // lo stesso posto delle Impostazioni, che si nascondono quando questa si apre
    lv_obj_align(emily, LV_ALIGN_BOTTOM_MID, 0, -24);
    lv_obj_set_flex_flow(emily, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(emily, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(emily, 8, 0);
    lv_obj_remove_flag(emily, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *testa = lv_obj_create(emily);
    lv_obj_remove_style_all(testa);
    lv_obj_set_size(testa, 370, 44);
    lv_obj_remove_flag(testa, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *indietro = tasto_piccolo_stile(testa, "Indietro", 130, true, tocco_emily_indietro, 0);
    lv_obj_align(indietro, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *titolo = lv_label_create(testa);
    lv_label_set_text(titolo, "Mimichat");   // il nome della chat scelto il 21/12/2026
    lv_obj_set_style_text_font(titolo, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(titolo, lv_color_hex(COLORE_ORO), 0);
    lv_obj_align(titolo, LV_ALIGN_RIGHT_MID, -8, 0);
    emily_titolo = titolo;   // la V ci scrive Lista, Oggi o Mail
    emily_lista = lv_obj_create(emily);
    lv_obj_remove_style_all(emily_lista);
    lv_obj_set_width(emily_lista, 370);
    lv_obj_set_flex_grow(emily_lista, 1);
    lv_obj_set_flex_flow(emily_lista, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(emily_lista, 6, 0);
    lv_obj_add_flag(emily_lista, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(emily_lista, LV_DIR_VER);
    emily_scelta = lv_obj_create(emily);
    lv_obj_remove_style_all(emily_scelta);
    lv_obj_set_size(emily_scelta, 370, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(emily_scelta, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(emily_scelta, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(emily_scelta, 6, 0);
    lv_obj_remove_flag(emily_scelta, LV_OBJ_FLAG_SCROLLABLE);
    emily_scelta_testo = lv_label_create(emily_scelta);
    lv_obj_set_width(emily_scelta_testo, 370);
    lv_obj_set_style_text_font(emily_scelta_testo, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(emily_scelta_testo, lv_color_hex(COLORE_TESTO), 0);
    emily_invia_tasto = tasto_emily_grande(emily_scelta, "Invia", true, tocco_emily_invia);
    emily_annulla_tasto = tasto_emily_grande(emily_scelta, "Annulla", false, tocco_emily_annulla);
    lv_obj_add_flag(emily_scelta, LV_OBJ_FLAG_HIDDEN);
    emily_riga = lv_label_create(emily);
    lv_obj_set_width(emily_riga, 370);
    lv_label_set_long_mode(emily_riga, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(emily_riga, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(emily_riga, lv_color_hex(COLORE_TENUE), 0);
    lv_label_set_text(emily_riga, "");
    lv_obj_add_flag(emily, LV_OBJ_FLAG_HIDDEN);
}

static void disegna_impostazioni(lv_obj_t *schermo)
{
    impostazioni = lv_obj_create(schermo);
    lv_obj_remove_style_all(impostazioni);
    lv_obj_set_size(impostazioni, 390, 330);   // lo stesso posto della schermata dell'assistente, che si nasconde quando questa si apre
    lv_obj_align(impostazioni, LV_ALIGN_BOTTOM_MID, 0, -24);
    lv_obj_set_flex_flow(impostazioni, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(impostazioni, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(impostazioni, 10, 0);
    lv_obj_set_style_pad_bottom(impostazioni, 16, 0);
    lv_obj_add_flag(impostazioni, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(impostazioni, LV_DIR_VER);
    lv_obj_t *indietro = tasto_impostazione(impostazioni, "Indietro", tocco_impostazioni_indietro, NULL);
    lv_obj_set_style_border_color(indietro, lv_color_hex(COLORE_ORO), 0);
    if (lv_obj_get_child(indietro, 0)) lv_obj_set_style_text_color(lv_obj_get_child(indietro, 0), lv_color_hex(COLORE_ORO), 0);
    if (!VARIANTE_V) tasto_impostazione(impostazioni, "Mimichat", tocco_emily, NULL);   // la chat privata con Emily (21/12/2026); non nella V
    // La V (23/12/2026 sera, Andrea: piu' semplice possibile): nelle Impostazioni solo Volume (0% = muto) e Aggiorna. Sempre in
    // Risparmio, voce a 1x, modello scelto nell'app di smart-AI; To do sta nella pagina principale, Oggi e Mail non ci sono piu'.
    if (VARIANTE_V) {
        char tv[24];
        scrivi_volume(tv, sizeof tv, livello_volume);
        tasto_impostazione(impostazioni, tv, tocco_volume, &tasto_volume_testo);
        tasto_impostazione(impostazioni, "Aggiorna", tocco_aggiorna, NULL);
        lv_obj_add_flag(impostazioni, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    // Limiti di Claude (16/12/2026, app 201): quanto rimane di 5 ore e settimana; un tocco mostra azzeramento ed eta' nella fascia.
    tasto_limiti = tasto_impostazione(impostazioni, "Limiti: --", tocco_limiti, &tasto_limiti_testo);
    lv_obj_set_style_text_font(tasto_limiti_testo, &lv_font_montserrat_18, 0);
    lv_obj_set_style_bg_color(tasto_limiti, lv_color_hex(COLORE_CARTA), 0);
    lv_obj_add_flag(tasto_limiti, LV_OBJ_FLAG_HIDDEN);
    char testo[40];
    // Risponde (03/12/2026; prima era un tasto grande sotto il messaggio): secondo, nascosto finche' il PC non offre un motore
    // oltre a Claude (disegna_punto_bloccato). Con lui Aggiorna diventa il sesto e si raggiunge scorrendo.
    snprintf(testo, sizeof testo, "Risponde: %s", MOTORE_NOMI[motore_scelto]);
    tasto_motore = tasto_impostazione(impostazioni, testo, tocco_motore, &tasto_motore_testo);
    lv_obj_add_flag(tasto_motore, LV_OBJ_FLAG_HIDDEN);
    // Modello ed effort (08/12/2026): subito sotto, nascosti finche' il PC non manda gli elenchi (scrivi_motore_bloccato).
    tasto_modello = tasto_impostazione(impostazioni, "Modello: automatico", tocco_modello, &tasto_modello_testo);
    lv_obj_add_flag(tasto_modello, LV_OBJ_FLAG_HIDDEN);
    tasto_effort = tasto_impostazione(impostazioni, "Effort: automatico", tocco_effort, &tasto_effort_testo);
    lv_obj_add_flag(tasto_effort, LV_OBJ_FLAG_HIDDEN);
    snprintf(testo, sizeof testo, "Suono: %s", nome_modalita(modalita));
    tasto_impostazione(impostazioni, testo, tocco_modalita, &tasto_modalita_testo);
    scrivi_volume(testo, sizeof testo, livello_volume);
    tasto_impostazione(impostazioni, testo, tocco_volume, &tasto_volume_testo);
    // Velocita' di lettura e Silenzioso (21/12/2026): prima erano tasti accanto al punto e in alto.
    snprintf(testo, sizeof testo, "Velocita' lettura: %s", VELOCITA_SCRITTA[velocita]);
    tasto_impostazione(impostazioni, testo, tocco_velocita, &tasto_velocita_testo);
    silenzio_icona_bloccato();   // la voce Silenzioso non sta piu' qui: e' l'altoparlante in alto (21/12/2026)
    snprintf(testo, sizeof testo, "Consumo: %s", nome_consumo(consumo));
    tasto_impostazione(impostazioni, testo, tocco_consumo, &tasto_consumo_testo);
    // (Dal 21/12/2026 con Emily e' uno piu' in basso.) Quinto senza Risponde, sesto con: cinque righe da 56 px piu' quattro spazi da 10 = 320 px su 330, il sesto si raggiunge scorrendo.
    tasto_impostazione(impostazioni, "Aggiorna", tocco_aggiorna, NULL);
    snprintf(testo, sizeof testo, "Wifi: %s", rete_attiva() ? "accesa" : "spenta");
    tasto_impostazione(impostazioni, testo, tocco_wifi_interruttore, &tasto_wifi_testo);
    tasto_impostazione(impostazioni, "Reti wifi", tocco_wifi, NULL);
    tasto_impostazione(impostazioni, "Stato", tocco_stato, NULL);
    tasto_impostazione(impostazioni, "Blocca", tocco_blocca, NULL);
    lv_obj_add_flag(impostazioni, LV_OBJ_FLAG_HIDDEN);
}

// Il contenitore della schermata, creato una volta (disegna): le richieste da approvare, i tasti Ripeti, Pausa, Velocizza, le
// Ripeti/Pausa/Velocizza e il tasto Impostazioni (29/11/2026: Stato, Blocca e Aggiorna sono passati li'), poi le sezioni.
static void disegna_assistente(lv_obj_t *schermo)
{
    assistente = lv_obj_create(schermo);
    lv_obj_remove_style_all(assistente);
    lv_obj_set_size(assistente, 390, 330);   // lo stesso posto del pannello della voce, che ci si mette sopra
    lv_obj_align(assistente, LV_ALIGN_BOTTOM_MID, 0, -24);
    lv_obj_set_flex_flow(assistente, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(assistente, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(assistente, 10, 0);
    lv_obj_set_style_pad_bottom(assistente, 16, 0);
    lv_obj_add_flag(assistente, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(assistente, LV_DIR_VER);
    disegna_box_richieste(assistente);          // le approvazioni in cima (29/11/2026)
    // Aggiornami, Ferma e la rotella stanno sulla riga dell'ora dal 21/12/2026 (disegna).
    // Il tasto Risponde (Claude | Locale) stava qui fino al 03/12/2026: ora e' nelle Impostazioni (disegna_impostazioni).
    // Il tasto Impostazioni non sta piu' nella lista: e' la rotella in alto a sinistra (tasto_ingranaggio, 29/11/2026).
    sezioni = lv_obj_create(assistente);
    lv_obj_remove_style_all(sezioni);
    lv_obj_set_size(sezioni, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(sezioni, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(sezioni, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(sezioni, 8, 0);
    lv_obj_remove_flag(sezioni, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(sezioni, LV_OBJ_FLAG_SCROLLABLE);
    lv_label_set_text(scritta_punto(sezioni, &lv_font_montserrat_18, COLORE_TENUE), "Chiedo al PC...");
    // La V (23/12/2026, variante.h): niente sezioni, scelte, Fatto o Superata; il punto si chiede lo stesso per modelli e
    // Silenzioso, ma non si vede. Dal 23/12/2026 sera due voci sole: Vido (il pannello della risposta, con Nuova conversazione)
    // e To do (la lista).
    if (VARIANTE_V) {
        lv_obj_add_flag(sezioni, LV_OBJ_FLAG_HIDDEN);
        bottone(assistente, "Vido", tocco_vido_v);
        bottone(assistente, "To do", tocco_todo_v);
    }
    lv_obj_add_flag(assistente, LV_OBJ_FLAG_HIDDEN);
}

static void disegna(void)
{
    lv_obj_t *schermo = lv_screen_active();
    lv_obj_set_style_bg_color(schermo, lv_color_hex(COLORE_SFONDO), 0);
    lv_obj_set_style_text_color(schermo, lv_color_hex(COLORE_TESTO), 0);
    lv_obj_remove_flag(schermo, LV_OBJ_FLAG_SCROLLABLE);

    etichetta_stato = lv_label_create(schermo);
    lv_obj_set_style_text_font(etichetta_stato, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(etichetta_stato, lv_color_hex(COLORE_STATO), 0);
    lv_obj_align(etichetta_stato, LV_ALIGN_TOP_MID, 0, 10);

    etichetta_ora = lv_label_create(schermo);
    lv_obj_set_style_text_font(etichetta_ora, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(etichetta_ora, lv_color_hex(COLORE_TESTO), 0);
    lv_label_set_text(etichetta_ora, "--:--");
    lv_obj_align(etichetta_ora, LV_ALIGN_TOP_MID, 0, 32);

    // Fila in alto (21/12/2026), sulla riga dell'ora che da sbloccato va a sinistra (aggiorna_bloccato): Aggiornami (freccia,
    // in oro come nell'app), Ferma (altoparlante, spento da fermo) e la rotella delle Impostazioni. 56 x 46 ciascuno, 14 px
    // fra l'uno e l'altro, a x 176-372: lontani dal bordo arrotondato. Nascosti finche' l'orologio non e' sbloccato.
    tasto_aggiorna = tasto_alto(schermo, FILA_ALTA_X0, LV_SYMBOL_REFRESH, true, tocco_ripeti, QUALE_PUNTO);
    tasto_ferma = tasto_alto(schermo, FILA_ALTA_X0 + FILA_ALTA_PASSO, LV_SYMBOL_VOLUME_MAX, false, tocco_ferma, QUALE_PUNTO);
    tasto_ingranaggio = tasto_alto(schermo, FILA_ALTA_X0 + 2 * FILA_ALTA_PASSO, LV_SYMBOL_SETTINGS, false, tocco_impostazioni, 0);
    tasti_voce[QUALE_PUNTO].ripeti = tasto_aggiorna;
    tasti_voce[QUALE_PUNTO].ferma = tasto_ferma;
    abilita(tasto_aggiorna, true);
    silenzio_icona_bloccato();

    etichetta_messaggio = lv_label_create(schermo);
    lv_obj_set_width(etichetta_messaggio, 370);
    lv_obj_set_height(etichetta_messaggio, FASCIA_ALTEZZA);   // fascia di stato: sotto comincia il pannello della voce
    lv_label_set_long_mode(etichetta_messaggio, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(etichetta_messaggio, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(etichetta_messaggio, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(etichetta_messaggio, lv_color_hex(COLORE_TESTO), 0);
    lv_label_set_text(etichetta_messaggio, TESTO_BLOCCATO);
    lv_obj_align(etichetta_messaggio, LV_ALIGN_TOP_MID, 0, 96);

    // Griglia del gesto (29/11/2026): da bloccato e abbinato, nello stesso posto della schermata dell'assistente e del pannello
    // della voce. Creata una volta e poi mostrata o nascosta (aggiorna_bloccato). Il dito resta della griglia: niente
    // scorrimento passato allo schermo (rubava i movimenti in diagonale, 25/11/2026) e niente "pressione persa" se esce un
    // attimo dal bordo.
    griglia = lv_obj_create(schermo);
    lv_obj_remove_style_all(griglia);
    lv_obj_set_size(griglia, GESTO_LATO, GESTO_LATO);
    lv_obj_align(griglia, LV_ALIGN_BOTTOM_MID, 0, -24);
    lv_obj_add_flag(griglia, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(griglia, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(griglia, LV_OBJ_FLAG_SCROLL_CHAIN | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_flag(griglia, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(griglia, gesto_evento, LV_EVENT_ALL, NULL);
    traccia = lv_line_create(griglia);
    lv_obj_set_size(traccia, GESTO_LATO, GESTO_LATO);
    lv_obj_set_pos(traccia, 0, 0);
    lv_obj_set_style_line_width(traccia, 10, 0);
    lv_obj_set_style_line_color(traccia, lv_color_hex(COLORE_ACCESO), 0);
    lv_obj_set_style_line_rounded(traccia, true, 0);
    lv_obj_remove_flag(traccia, LV_OBJ_FLAG_CLICKABLE);
    for (int i = 0; i < 9; i++) {
        punti[i] = lv_obj_create(griglia);
        lv_obj_remove_style_all(punti[i]);
        lv_obj_set_size(punti[i], GESTO_PUNTO, GESTO_PUNTO);
        lv_obj_set_style_radius(punti[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(punti[i], LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(punti[i], lv_color_hex(COLORE_PUNTO), 0);
        lv_obj_remove_flag(punti[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_pos(punti[i], GESTO_PASSO / 2 + (i % 3) * GESTO_PASSO - GESTO_PUNTO / 2, GESTO_PASSO / 2 + (i / 3) * GESTO_PASSO - GESTO_PUNTO / 2);
    }

    // Schermata dell'assistente (29/11/2026): al posto dei tre tasti, che stanno in fondo alla sua lista.
    disegna_assistente(schermo);
    disegna_impostazioni(schermo);   // nascosta, si apre dal tasto Impostazioni (29/11/2026)
    disegna_emily(schermo);          // nascosta, si apre dal tasto Emily delle Impostazioni (21/12/2026)

    // Versione in piccolo in fondo: dopo un aggiornamento via wifi si vede subito se e' arrivato.
    lv_obj_t *versione = lv_label_create(schermo);
    lv_obj_set_style_text_font(versione, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(versione, lv_color_hex(COLORE_VERSIONE), 0);
    lv_label_set_text_fmt(versione, "%s  v %s", VARIANTE_LETTERA, esp_app_get_description()->version);
    lv_obj_align(versione, LV_ALIGN_BOTTOM_MID, 0, -2);
    // La lettera della variante (23/12/2026, variante.h) grande in alto a sinistra, lontana dal bordo arrotondato: A o V.
    // Dal 23/12/2026 sera non nella V (Andrea: il simbolo in alto a sinistra non serve; la V resta nella versione in fondo).
    if (!VARIANTE_V) {
        lv_obj_t *lettera = lv_label_create(schermo);
        lv_obj_set_style_text_font(lettera, &lv_font_montserrat_26, 0);
        lv_obj_set_style_text_color(lettera, lv_color_hex(COLORE_ORO), 0);
        lv_label_set_text(lettera, VARIANTE_LETTERA);
        lv_obj_align(lettera, LV_ALIGN_TOP_LEFT, 44, 6);
    }

    // Pannello della voce: copre i tasti da sbloccato, sotto l'ora e sotto la fascia di stato (etichetta_messaggio, y 96-140);
    // i tempi in cima, il testo lungo scorre col dito, Chiudi in fondo.
    pannello_voce = lv_obj_create(schermo);
    lv_obj_remove_style_all(pannello_voce);
    lv_obj_set_size(pannello_voce, 390, 330);
    lv_obj_align(pannello_voce, LV_ALIGN_BOTTOM_MID, 0, -24);
    lv_obj_set_style_bg_color(pannello_voce, lv_color_hex(COLORE_SFONDO), 0);
    lv_obj_set_style_bg_opa(pannello_voce, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(pannello_voce, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(pannello_voce, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(pannello_voce, 16, 0);
    lv_obj_set_style_pad_bottom(pannello_voce, 16, 0);
    lv_obj_add_flag(pannello_voce, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(pannello_voce, LV_DIR_VER);
    testo_voce = lv_label_create(pannello_voce);
    lv_obj_set_width(testo_voce, 370);
    lv_label_set_long_mode(testo_voce, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(testo_voce, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(testo_voce, lv_color_hex(COLORE_TESTO), 0);
    lv_label_set_text(testo_voce, "");
    // Ripeti, Pausa, Velocizza (29/11/2026, al posto di Ascolta): sempre visibili; Ripeti acceso se la risposta ha la voce.
    // Nella V (23/12/2026 sera) bastano freccia e altoparlante in alto; al loro posto Nuova conversazione.
    if (!VARIANTE_V) crea_tasti_voce(pannello_voce, QUALE_RISPOSTA);
    else bottone(pannello_voce, "Nuova conversazione", tocco_nuova);
    bottone(pannello_voce, "Chiudi", tocco_chiudi_voce);
    lv_obj_add_flag(pannello_voce, LV_OBJ_FLAG_HIDDEN);

    aggiorna_bloccato();

    velo = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(velo);
    lv_obj_set_size(velo, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(velo, LV_OBJ_FLAG_CLICKABLE);   // assorbe i tocchi a schermo spento; nessuna callback: non riaccende (29/11/2026)
    lv_obj_add_flag(velo, LV_OBJ_FLAG_HIDDEN);
    lv_display_add_event_cb(lv_display_get_default(), ridisegnato, LV_EVENT_REFR_READY, NULL);   // luce al risveglio
}

// ---- dialogo col PC ----------------------------------------------------------------------------------

static void avanzamento(int percento)
{
    char riga[48];
    snprintf(riga, sizeof riga, "Scarico l'aggiornamento: %d%%", percento);
    messaggio(riga);
}

// Risposta del PC a "aggiorna": gia' aperta e autenticata (busta del PC). Si scarica nel posto
// libero; se l'impronta coincide si riavvia sul programma nuovo, che parte "in prova".
static void aggiorna_da(cJSON *r, bool ok, const char *motivo)
{
    char riga[96];
    if (!ok) {
        if (strcmp(motivo, "gia_aggiornato") == 0) messaggio("Nessun aggiornamento: e' gia' l'ultima versione");
        else if (strcmp(motivo, "bloccato") == 0) { sbloccato = false; messaggio(TESTO_BLOCCATO); }
        // 20/12/2026: il firmware nuovo non e' ancora pronto su GitHub, detto in parole.
        else if (strcmp(motivo, "non_ancora_compilato") == 0) messaggio("Il firmware nuovo e' ancora in compilazione: riprova fra qualche minuto");
        else { snprintf(riga, sizeof riga, "Aggiornamento: il PC dice %s", motivo); errore_msg("aggiorna", riga); }
        vibra(60);
        return;
    }
    cJSON *u = cJSON_GetObjectItemCaseSensitive(r, "url");
    cJSON *d = cJSON_GetObjectItemCaseSensitive(r, "dim");
    cJSON *s = cJSON_GetObjectItemCaseSensitive(r, "sha256");
    if (!cJSON_IsString(u) || !cJSON_IsNumber(d) || d->valuedouble < 1 || !cJSON_IsString(s)) {
        errore_msg("aggiorna", "Aggiornamento: risposta del PC non valida"); vibra(250); return;
    }
    messaggio("Collego la wifi per scaricare...");
    ponte_chiudi();   // lo scaricamento apre la sua connessione, e la memoria (AES, PSRAM) e' scarsa (LEZIONI_OROLOGIO.md)
    scarico_in_corso = true;
    // Col telefono collegato o con la wifi spenta dalle Impostazioni (07 e 08/12/2026): l'aggiornamento si scarica sempre dalla
    // wifi, accesa per l'occasione (rete_forza) e rilasciata a ogni uscita, poi ritocco la rispegne.
    bool wifi_ok = rete_forza(true);
    if (wifi_ok) {
        const uint32_t inizio = adesso_ms();
        const char *ultimo_prob = NULL;
        wifi_ok = false;
        while ((int32_t)(adesso_ms() - inizio) < 35000) {
            if (rete_attendi(1000)) { wifi_ok = true; break; }
            const char *prob = rete_problema();
            if (prob && prob != ultimo_prob) {
                ultimo_prob = prob;
                snprintf(riga, sizeof riga, "Wifi: %.72s", prob);
                messaggio(riga);
            }
        }
    }
    if (!wifi_ok) {
        const char *prob = rete_problema();
        scarico_in_corso = false;
        rete_forza(false);
        if (prob) snprintf(riga, sizeof riga, "Aggiornamento: %.72s", prob);
        else snprintf(riga, sizeof riga, "Aggiornamento: wifi non collegata (hotspot a 2,4 GHz?)");
        errore_msg("aggiorna", riga); vibra(250); return;
    }
    messaggio("Scarico l'aggiornamento...");
    aggiorna_esito_t e = aggiorna_scarica(u->valuestring, (size_t)d->valuedouble, s->valuestring, avanzamento);
    scarico_in_corso = false;
    rete_forza(false);
    if (e != AGGIORNA_OK) { errore_msg("aggiorna", aggiorna_esito_testo(e)); vibra(250); return; }
    messaggio("Aggiornato e verificato: riavvio");
    vibra_due();
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

// Audio leggero (27/11/2026): il PC annuncia `"cod":"ima"` nelle risposte a sblocca, stato, voce_stato e all'ultimo pezzo. Si
// legge solo da quelle (il servizio nuovo lo mette sempre): se manca, il servizio e' quello di prima e si torna al PCM.
static void leggi_cod(const cJSON *r)
{
    const cJSON *c = cJSON_GetObjectItemCaseSensitive(r, "cod");
    voce_pc_ima = cJSON_IsString(c) && strcmp(c->valuestring, "ima") == 0;
}

// La scadenza dello sblocco (28/11/2026): "scade" in millisecondi dall'epoca, la mezzanotte del PC. Un numero strano non conta.
static void leggi_scade(const cJSON *r)
{
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(r, "scade");
    if (cJSON_IsNumber(x) && x->valuedouble > 1.7e12) scade_s = (int64_t)(x->valuedouble / 1000.0);
}

static void gestisci_risposta(const char *inviato, const char *testo)
{
    cJSON *r = cJSON_Parse(testo);
    bool ok = r && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "ok"));
    cJSON *m = r ? cJSON_GetObjectItemCaseSensitive(r, "motivo") : NULL;
    const char *motivo = cJSON_IsString(m) ? m->valuestring : "";
    // Risposta a stato (ha "scade"): dice se il PC sa leggere l'audio leggero (27/11/2026) e fino a quando e' sbloccato.
    if (ok && cJSON_GetObjectItemCaseSensitive(r, "scade")) { leggi_cod(r); leggi_scade(r); }
    char riga[96];

    // Schermata dell'assistente (29/11/2026). "punto" e "punto_visto" vanno in silenzio (si chiedono da soli); "punto_letto"
    // e' un tocco: se non arriva lo si dice. Bloccato: lo schermo torna a quello di blocco.
    // Approvazioni dall'orologio (29/11/2026).
    if (strstr(inviato, "\"richieste\"") || strstr(inviato, "\"approvatore\"") || strstr(inviato, "\"approva\"")
        || strstr(inviato, "\"nega\"")) {
        approvazioni_risposta(inviato, r, ok, motivo);
        cJSON_Delete(r);
        return;
    }
    // Il tasto veloce della voce (03/12/2026): il PC risponde {"ok":true,"sil":N}; si allinea a N (se manca resta il valore del tocco).
    // In errore (PC vecchio, bloccato) l'icona torna a com'era e lo dice la fascia. Gli errori di rete li gestisce il dialogo.
    if (strstr(inviato, "\"silenzioso\"")) {
        if (ok) {
            const cJSON *x = cJSON_GetObjectItemCaseSensitive(r, "sil");
            silenzio_imposta(cJSON_IsNumber(x) ? x->valueint != 0 : voce_silenziata, true);
        } else {
            silenzio_imposta(silenzio_prima, true);
            if (strcmp(motivo, "bloccato") == 0) { sbloccato = false; messaggio(TESTO_BLOCCATO); }
            else { snprintf(riga, sizeof riga, "Voce: il PC dice %.60s", motivo[0] ? motivo : "errore"); errore_msg("silenzioso", riga); }
            vibra(250);
        }
        cJSON_Delete(r);
        return;
    }
    const bool di_punto = strstr(inviato, "\"punto\"") || strstr(inviato, "\"punto_letto\"") || strstr(inviato, "\"punto_visto\"")
                          || strstr(inviato, "\"punto_scelta\"") || strstr(inviato, "\"punto_fatta\"") || strstr(inviato, "\"punto_superata\"");
    if (di_punto) {
        if (!ok && strcmp(motivo, "bloccato") == 0) { sbloccato = false; messaggio(TESTO_BLOCCATO); }
        else if (strstr(inviato, "\"punto\"")) { if (ok) punto_ricevi(r); }
        else if (strstr(inviato, "\"punto_letto\"") || strstr(inviato, "\"punto_superata\"")) {
            // La voce si e' nascosta al tocco: il punto che arriva si ridisegna in ogni caso (tolta davvero, o di nuovo in vista se no).
            punto_forza = true;
            spedisci("{\"t\":\"punto\"}");
            if (!ok && strcmp(motivo, "sparito") != 0) { snprintf(riga, sizeof riga, "Voce: il PC dice %.60s", motivo); errore_msg("punto", riga); vibra(250); }
        }
        // Una scelta pronta o un Fatto (02/12/2026): se il PC li ha presi si richiede il messaggio (la domanda o l'azione escono); se
        // la voce non c'e' piu' ("sparito": risolta altrove) si richiede e basta; altrimenti i tasti tornano accesi e lo dice.
        else if (strstr(inviato, "\"punto_scelta\"") || strstr(inviato, "\"punto_fatta\"")) {
            if (ok || strcmp(motivo, "sparito") == 0) spedisci("{\"t\":\"punto\"}");
            else {
                if (strstr(inviato, "\"punto_scelta\"")) scelta_riaccendi();
                snprintf(riga, sizeof riga, "Risposta: il PC dice %.60s", motivo);
                errore_msg("punto", riga);
                vibra(250);
            }
        }
        cJSON_Delete(r);
        return;
    }

    if (strstr(inviato, "\"sblocca\"")) {
        // Il gesto (29/11/2026, accanto alla frase): come lo sblocco con la frase vale fino a `scade` (letta qui sopra), e la
        // schermata dell'assistente si mostra subito. Un gesto sbagliato dice solo "Errore PIN" (niente tentativi rimasti,
        // niente spiegazioni: scelta del 29/11/2026); tre errori di fila, fra gesti e frasi, scollegano l'orologio.
        if (ok) { sblocco_riuscito(); messaggio("Sbloccato"); vibra_due(); }
        else if (strcmp(motivo, "pin_errato") == 0) { errore_msg("sblocca", "Errore PIN"); vibra(250); }
        else if (strcmp(motivo, "scollegato") == 0) { errore_msg("sblocca", "Orologio scollegato: va riabbinato col cavo"); vibra(250); }
        else { snprintf(riga, sizeof riga, "Il PC dice: %.60s", motivo); errore_msg("sblocca", riga); vibra(250); }
    } else if (strstr(inviato, "\"aggiorna\"")) {
        aggiorna_da(r, ok, motivo);
    } else if (strstr(inviato, "\"blocca\"")) {
        sbloccato = false; scade_s = 0; messaggio("Bloccato"); vibra(60);
    } else if (strstr(inviato, "\"nuova\"")) {
        // Nuova conversazione (23/12/2026, la V): {"ok":true}, oppure bloccato o un motivo.
        if (ok) { messaggio("Nuova conversazione: parla pure"); vibra_due(); }
        else if (strcmp(motivo, "bloccato") == 0) { sbloccato = false; messaggio(TESTO_BLOCCATO); vibra(60); }
        else { snprintf(riga, sizeof riga, "Nuova conversazione: il PC dice %.48s", motivo[0] ? motivo : "errore"); errore_msg("nuova", riga); vibra(250); }
    } else {
        // Dopo un riavvio l'orologio si crede bloccato: "stato" (all'avvio e col tasto) gli dice com'e' davvero sul PC.
        if (ok) { sblocco_riuscito(); messaggio("PC raggiungibile, orologio sbloccato"); vibra(60); }
        else if (strcmp(motivo, "bloccato") == 0) { sbloccato = false; messaggio(TESTO_BLOCCATO); vibra(60); }
        else { snprintf(riga, sizeof riga, "Il PC dice: %s", motivo); errore_msg("stato", riga); }
    }
    cJSON_Delete(r);
}

// Dove e' nato un errore del dialogo, per la telemetria: la parola dice a che richiesta appartiene.
static const char *origine_di(const char *json)
{
    return strstr(json, "\"sblocca\"") ? "sblocca" : strstr(json, "\"aggiorna\"") ? "aggiorna" : strstr(json, "\"blocca\"") ? "blocca" : strstr(json, "\"punto") ? "punto" : strstr(json, "\"silenzioso\"") ? "silenzioso"
         : strstr(json, "\"nuova\"") ? "nuova"
         : strstr(json, "\"approva") || strstr(json, "\"nega\"") || strstr(json, "\"richieste\"") ? "approva" : "stato";
}

// Telemetria (telemetria.c): quando il dialogo non ha niente in coda e la voce non lavora, spedisce al PC cio' che l'orologio ha da
// dire. Se non parte (PC spento, rete) riprova dopo un po', sempre piu' di rado: non deve costare batteria ne' disturbare la voce.
#define TELEMETRIA_PAUSA_MS       2000     // fra una spedizione riuscita e la prossima
#define TELEMETRIA_RIPROVA_MS     30000    // dopo un insuccesso, poi si raddoppia fino a...
#define TELEMETRIA_RIPROVA_MAX_MS 120000   // ...due minuti: abbastanza raro per la batteria, abbastanza presto quando il PC torna
#define DIALOGO_SPENTO_MS         10000    // attesa di `dialogo` quando la telemetria non puo' partire (20/12/2026, risvegli)

static bool in_controllo(void) { return (int32_t)(controllo_fino_ms - adesso_ms()) > 0; }

static void dialogo(void *arg)
{
    (void)arg;
    // Nella PSRAM e piu' grande di prima (1 KB): ci arriva anche il punto dell'assistente (fino a 5000 byte, 29/11/2026).
    char *risposta = (char *)heap_caps_calloc(1, PUNTO_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    static char con[RICHIESTA_CON_BATTERIA];
    if (!risposta) { ESP_LOGE(TAG, "dialogo: memoria"); vTaskDelete(NULL); return; }
    richiesta_t r;
    uint32_t telemetria_dopo = 0, telemetria_attesa = TELEMETRIA_RIPROVA_MS;
    for (;;) {
        // 20/12/2026 (risvegli): quando la telemetria non puo' partire comunque (schermo spento fuori dal controllo e, In
        // ascolto, senza rete) si guarda ogni DIALOGO_SPENTO_MS invece di ogni secondo. Le richieste in coda svegliano subito.
        const bool lento = schermo_spento && !in_controllo() && (consumo != CONSUMO_IN_ASCOLTO || !in_linea_rete());
        if (xQueueReceive(richieste, &r, pdMS_TO_TICKS(lento ? DIALOGO_SPENTO_MS : 1000)) != pdTRUE) {
            // Niente in coda: e' il momento della telemetria, se la voce non sta lavorando e la wifi c'e'. In Risparmio (29/11/2026)
            // a schermo spento non parte da sola, nemmeno a ritentare: gli eventi aspettano nella coda (poche voci) lo schermo
            // acceso, che c'e' quasi sempre nei 30 s dopo un giro di voce o un errore, cioe' quando nascono.
            // Dal 19/12/2026 anche durante il controllo periodico, che ha gia' la wifi accesa (in_controllo).
            if (!voce_occupata && (!schermo_spento || consumo == CONSUMO_IN_ASCOLTO || in_controllo()) && in_linea_rete()
                && memoria_abbinato() && telemetria_da_mandare() && (int32_t)(adesso_ms() - telemetria_dopo) >= 0) {
                if (telemetria_manda()) { telemetria_attesa = TELEMETRIA_RIPROVA_MS; telemetria_dopo = adesso_ms() + TELEMETRIA_PAUSA_MS; }
                else { telemetria_dopo = adesso_ms() + telemetria_attesa; telemetria_attesa = telemetria_attesa >= TELEMETRIA_RIPROVA_MAX_MS / 2 ? TELEMETRIA_RIPROVA_MAX_MS : telemetria_attesa * 2; }
            }
            continue;
        }
        // Il rapporto della batteria da solo ogni 10 minuti ({"t":"batteria"}) non c'e' piu' (29/11/2026): la batteria viaggia
        // dentro ogni messaggio che parte per altro (con_batteria).
        const char *json = con_batteria(r.json, con, sizeof con);
        // La wifi non c'e' ancora (appena acceso, o caduta): lo scambio la aspetta fino a un minuto (rete.c), e intanto
        // si dice. L'esito dello scambio, o il suo errore, prende poi il posto di questa riga.
        // Le richieste che l'orologio fa da solo (il punto e il suo "visto", le richieste di approvazione) non scrivono ne'
        // vibrano: ogni 30 s, senza rete, sarebbero un errore che nessuno ha chiesto.
        const bool punto_chiesto_ora = strstr(r.json, "\"punto\"") != NULL && (punto_aggiorna_dal != 0 || punto_rileggi_dal != 0);
        const bool di_fondo = (strstr(r.json, "\"punto\"") && !punto_chiesto_ora) || strstr(r.json, "\"punto_visto\"") || strstr(r.json, "\"richieste\"")
                              || strstr(r.json, "\"approvatore\"");
        // Batteria (19/12/2026): una richiesta di fondo non riaccende mai la wifi da sola, salvo nel controllo periodico (ritocco).
        // Senza wifi collegata ne' telefono si lascia cadere in silenzio: punto, richieste e approvatore tornano al giro dopo; il
        // "visto" si rimanda (punto_visto_controlla lo rimette in coda finche' non parte).
        if (di_fondo && !telefono_pronto() && rete_fase() != RETE_COLLEGATA && !in_controllo()) {
            if (strstr(r.json, "\"punto_visto\"")) punto_visto_mandato = false;
            memset(&r, 0, sizeof r);
            continue;
        }
        // Aggiorna con la wifi spenta dalle Impostazioni e senza telefono (20/12/2026): la richiesta non partirebbe. Solo per
        // questo tocco la wifi si accende (rete_forza, un si' e un no: non conta) fino a 45 s, e si rilascia a ogni uscita;
        // se si scarica, aggiorna_da la tiene ancora e la rilascia lei. Il rilascio qui dopo e' innocuo anche in quel caso.
        bool forzata_qui = false;
        if (strstr(r.json, "\"aggiorna\"") && !telefono_pronto() && !rete_attiva()) {
            messaggio("Accendo la wifi per l'aggiornamento...");
            forzata_qui = true;
            wifi_per_aggiorna = true;
            if (!rete_forza(true) || !rete_attendi(45000)) {
                rete_forza(false);
                wifi_per_aggiorna = false;
                errore_msg("aggiorna", "Wifi non collegata: aggiornamento non partito"); vibra(250);
                memset(&r, 0, sizeof r);
                memset(con, 0, sizeof con);
                continue;
            }
        }
        if (rete_fase() == RETE_IN_COLLEGAMENTO && !di_fondo) messaggio("Wifi in collegamento");
        ponte_esito_t e = ponte_scambia(json, risposta, PUNTO_CAP);
        if (e == PONTE_OK) {
            aggiorna_conferma();   // il PC ha risposto: il programma nuovo funziona e resta
            gestisci_risposta(r.json, risposta);
        }
        else {
            if (strstr(r.json, "\"silenzioso\"")) silenzio_imposta(silenzio_prima, true);   // rete o ponte: l'icona torna com'era
            if (!di_fondo) { errore_msg(origine_di(r.json), ponte_esito_testo(e)); vibra(250); }
            if (strstr(r.json, "\"punto\"")) {
                punto_non_arrivato(ponte_esito_testo(e));
                punto_aggiorna_dal = 0;
                punto_rileggi_dal = 0;
            }
        }
        if (forzata_qui) { rete_forza(false); wifi_per_aggiorna = false; }   // errore, rifiuto, gia' aggiornato: la wifi torna spenta
        memset(&r, 0, sizeof r);
        memset(con, 0, sizeof con);
        memset(risposta, 0, PUNTO_CAP);
    }
}

// ---- voce: BOOT tenuto premuto (25/11/2026) ----------------------------------------------------------
// BOOT e' GPIO0, attivo basso col pull-up interno: come ButtonTest del firmware di fabbrica Waveshare
// (examples/factory/components/ButtonTest), che lo legge a intervalli e lo considera cambiato dopo 3 letture uguali
// di fila (REQUIRED_STABLE_SAMPLES). Qui ogni PASSO_TASTO_MS, e durante la registrazione a ogni lettura dei microfoni
// (circa 11 ms). Un tasto fisico invece di uno sullo schermo: si trova al tatto e funziona anche a schermo spento.
#define PASSO_TASTO_MS 10
#define PASSO_QUIETO_MS 200   // `parla` a schermo spento e senza lavoro (20/12/2026, batteria): attesa minima
#define PARLA_SPENTO_MAX_MS 5000   // e massima (20/12/2026, risvegli); ponte_pulisci chiude dopo 15 s, quindi resta in tempo
#define TASTO_STABILE  3
// Fra due richieste di stato aspetta quanto dice il PC (riprova_ms, regola in pc/regole.mjs); questi limiti valgono solo
// se il numero arrivasse strano. Assoluti: tempi di chi guarda il polso.
#define RIPROVA_MIN_MS 1000
#define RIPROVA_MAX_MS 30000
// Attesa della risposta a schermo spento senza telefono (19/12/2026, parla): prima domanda dopo 20 s, poi il doppio fino a 5 minuti.
#define ATTESA_SPENTO_PRIMA_MS 20000
#define ATTESA_SPENTO_MAX_MS   300000
// Oltre questo tempo l'orologio smette di chiedere (la risposta resta nell'app). Assoluto: il lavoro piu' lungo che il
// PC concede (TEMPO_MASSIMO_LAVORO_MS, 30 min) piu' un margine. Cautela nostra per la batteria.
#define ATTESA_VOCE_MAX_MS (35 * 60 * 1000)
// Richieste di stato fallite di fila prima di arrendersi (una rete che cade per un attimo non deve fermare tutto).
#define ERRORI_STATO_MAX 3

// Uno stato del filtro per compito (28/11/2026): il registratore (`orecchio`) e la voce (`parla`, il suonatore) leggono BOOT
// ognuno per conto suo, e i contatori di uno non falsano le letture dell'altro.
typedef struct { int giu, su; bool tenuto; } filtro_boot_t;
static filtro_boot_t filtro_voce, filtro_orecchio;

// Una lettura di BOOT con il filtro delle 3 letture uguali; torna lo stato filtrato.
static bool filtra_boot(filtro_boot_t *f)
{
    // I contatori si fermano a TASTO_STABILE: un orologio acceso per mesi non li fa traboccare.
    if (gpio_get_level(TASTO_BOOT) == 0) { f->su = 0; if (f->giu < TASTO_STABILE) f->giu++; if (f->giu >= TASTO_STABILE) f->tenuto = true; }
    else { f->giu = 0; if (f->su < TASTO_STABILE) f->su++; if (f->su >= TASTO_STABILE) f->tenuto = false; }
    return f->tenuto;
}

static bool leggi_boot(void) { return filtra_boot(&filtro_voce); }

// Mentre registra (compito `orecchio`): BOOT ancora giu'? Alla prima chiamata, coi microfoni gia' aperti, una vibrazione breve
// dice che ascolta; poi ogni secondo circa aggiorna i secondi sullo schermo (e lo tiene acceso).
// Dal 29/11/2026 (schermo spento davvero) qui non si prende il blocco di LVGL: il risveglio del pannello lo tiene circa 120 ms,
// piu' dei 60 ms di audio che i buffer dei microfoni tengono, e si perderebbe l'inizio. Si scrive solo `ascolto_s`; la fascia e
// il risveglio dello schermo li fa veglia (ogni VEGLIA_PASSO_MS).
static uint32_t inizio_registrazione = 0, ultimo_secondo = 0;
static volatile int32_t ascolto_s = -1;   // secondi della registrazione in corso, -1 = nessuna
static bool continua_registrazione(void)
{
    uint32_t s = (adesso_ms() - inizio_registrazione) / 1000;
    if (s != ultimo_secondo) {
        if (ultimo_secondo == UINT32_MAX) vibra(40);
        ultimo_secondo = s;
        ascolto_s = (int32_t)s;
    }
    return filtra_boot(&filtro_orecchio);
}

static char id_voce[40];           // il messaggio di cui si aspetta la risposta
static uint32_t riprova_voce = RIPROVA_MIN_MS, voce_dal = 0;
static int errori_voce = 0;
static char *schermo_voce = NULL;   // testo composto per il pannello, nella PSRAM

static uint32_t riprova_da(cJSON *r)
{
    cJSON *x = cJSON_GetObjectItemCaseSensitive(r, "riprova_ms");
    uint32_t ms = cJSON_IsNumber(x) && x->valuedouble > 0 ? (uint32_t)x->valuedouble : RIPROVA_MIN_MS;
    return ms < RIPROVA_MIN_MS ? RIPROVA_MIN_MS : ms > RIPROVA_MAX_MS ? RIPROVA_MAX_MS : ms;
}

// Le parole per un motivo di rifiuto del PC; "bloccato" chiude anche lo sblocco.
static void rifiuto_voce(const char *motivo)
{
    char riga[96];
    vibra(250);
    telemetria_errore("pc", motivo);   // il codice del PC (formato, incompleto, bloccato...), mai testo di chi parla
    // Bloccato (un PC di prima del 28/11/2026, che da bloccato rifiuta la voce): il pannello si chiude (aggiorna_bloccato).
    if (strcmp(motivo, "bloccato") == 0) { sbloccato = false; messaggio(TESTO_BLOCCATO); return; }
    if (strcmp(motivo, "incompleto") == 0) snprintf(riga, sizeof riga, "L'audio e' arrivato a meta': riprova");
    else if (strcmp(motivo, "troppo_lungo") == 0) snprintf(riga, sizeof riga, "Audio troppo lungo per il PC");
    else if (strcmp(motivo, "troppi_aperti") == 0) snprintf(riga, sizeof riga, "Troppi messaggi aperti: chiudine qualcuno nell'app");
    else snprintf(riga, sizeof riga, "Il PC dice: %.60s", motivo);
    stato_voce(riga, true);
}

// ---- risposta a voce (26/11/2026) -----------------------------------------------------------------------
// Quando la risposta e' pronta e il PC dice "parla", l'orologio scarica la risposta letta dal PC (voce_audio, a pezzi da
// VOCE_PEZZO_BYTE, PROTOCOLLO.md del PC) e la fa sentire dall'altoparlante. Dal 27/11/2026 suona mentre scarica (suonatore,
// qui sotto): prima scaricava tutto e poi suonava, 38 s di attesa per 80 s di voce. BOOT o Chiudi la fermano;
// BOOT tenuto giu' registra subito un messaggio nuovo (il giro di `parla` vede il tasto premuto).
// ferma_ascolto e' dichiarato accanto a tocco_chiudi_voce, che lo accende.
static volatile bool ascolto_fermato = false;   // volatile: lo accende anche il suonatore (27/11/2026)
// Tempi dell'ultimo giro (26/11/2026: "dall'orologio e' molto piu' lento che dal telefono" andava misurato, non indovinato):
// durata dell'invio dell'audio, attesa fra la fine dell'invio e la risposta, scaricamento della voce. Stanno sullo schermo, in
// cima alla risposta, in secondi e decimi, e vanno al PC in millisecondi (telemetria.c) insieme alla durata dell'ascolto e a
// quanto e' costata la rete nel giro.
static uint32_t ms_invio = 0, ms_attesa = 0, ms_scarico = 0, ms_riproduzione = 0;
static uint32_t ms_primo_suono = 0;   // dalla prima richiesta della voce all'apertura dell'altoparlante (27/11/2026)
// Banda misurata (27/11/2026), in byte al secondo: in salita sui pezzi intermedi (byte della richiesta / durata), in discesa
// sui pezzi della voce (byte in base64 / durata dello scaricamento). cod_giro: 0 PCM, 1 IMA ADPCM in salita (bit 0), in discesa (bit 1).
static uint32_t bps_su = 0, bps_giu = 0, cod_giro = 0;
static rete_statistiche_t rete_inizio_giro;   // la rete al momento di premere BOOT: la differenza e' il costo del giro

// I tempi del giro finito al PC. `esito`: TELEMETRIA_* (come e' finita la voce).
static void tempi_telemetria(int esito)
{
    rete_statistiche_t ora;
    rete_statistiche(&ora);
    const telemetria_tempi_t t = {
        .invio = ms_invio, .attesa = ms_attesa, .scarico = ms_scarico, .riproduzione = ms_riproduzione, .esito = esito,
        .richieste = ora.richieste - rete_inizio_giro.richieste,
        .connessioni = ora.collegamenti - rete_inizio_giro.collegamenti,
        .apertura = ora.ms_apertura - rete_inizio_giro.ms_apertura,
        .su = bps_su, .giu = bps_giu, .cod = cod_giro, .primo_suono = ms_primo_suono,
        .telefono = ora.telefono - rete_inizio_giro.telefono,
    };
    telemetria_tempi(&t);
}

static bool continua_ascolto(void)
{
    if (ferma_ascolto || leggi_boot()) { ascolto_fermato = true; return false; }
    return true;
}

// ---- suono mentre scarica (27/11/2026) ---------------------------------------------------------------------
// Misure del 27/11/2026: 30 pezzi IMA da circa 2,7 s di voce l'uno arrivano ciascuno in 1,0-1,5 s (il piu' lento 2,1 s), ma
// il suono partiva solo dopo tutto lo scarico (37,6 s). Ora un compito piccolo, `suonatore`, suona `pcm` mentre
// ascolta_risposta lo riempie; se raggiunge il punto scaricato suona silenzio finche' arriva altro (voce_riproduci).
// Condivisi: flusso_pronti (campioni gia' in pcm, lo scrive solo chi scarica), flusso_finito (lo scarico non aggiunge piu'
// niente), suonatore_chiuso (l'altoparlante e' chiuso: pcm si puo' liberare). Il tasto che ferma passa da continua_ascolto.
// Il codec lo tocca solo il suonatore; chi scarica non lo tocca e, alla fine, aspetta suonatore_chiuso.
// Anticipo: il suono parte con 5 s di voce gia' scaricati, cioe' dopo 2 pezzi IMA (2,7 s di voce l'uno). Rispetto al pezzo piu'
// lento misurato (2,1 s di rete per 2,7 s di voce) la riserva cresce a ogni pezzo: una pausa serve solo se la rete rallenta
// per piu' di 5 s di fila. Con il PCM del PC di prima i pezzi sono piu' grossi e le pause piu' probabili (silenzio, non rumore).
#define ANTICIPO_CAMPIONI ((size_t)5 * VOCE_HZ)
#define PILA_SUONATORE 4096   // memoria interna, come il registratore di prima: voce_riproduci scrive da un buffer statico, il resto e' poco
static volatile size_t flusso_pronti = 0;
static volatile bool flusso_finito = false, suonatore_chiuso = false, suonatore_ok = false;
static const int16_t *flusso_pcm = NULL;
static size_t flusso_campioni = 0;
static uint32_t flusso_t0 = 0;   // la prima richiesta della voce

static void suonatore(void *arg)
{
    (void)arg;
    const uint32_t t = adesso_ms();
    ms_primo_suono = t - flusso_t0;
    const bool ok = voce_riproduci(flusso_pcm, flusso_campioni, &flusso_pronti, &flusso_finito, continua_ascolto);
    ms_riproduzione = adesso_ms() - t;
    suonatore_ok = ok;
    __sync_synchronize();
    suonatore_chiuso = true;
    vTaskDelete(NULL);
}

// Scarica e fa sentire un audio a pezzi. `testa`: i campi della richiesta prima di "i" (`"t":"voce_audio","id":"..."`, o dal
// 21/12/2026 `"t":"emily_audio","id":12`). `chiedi_ima`: chiede l'ADPCM; `con_velocita`: aggiunge la velocita' di lettura.
// NULL se e' andato tutto bene, altrimenti la riga per lo schermo.
static const char *ascolta_audio(const char *testa, bool chiedi_ima, bool con_velocita)
{
    char *buf = (char *)heap_caps_malloc(RISPOSTA_AUDIO_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return "voce non scaricata: PSRAM piena";
    int16_t *pcm = NULL;
    size_t campioni = 0, pezzi = 1;
    bool tagliata = false;
    const char *esito = NULL;
    ascolto_fermato = false;
    // Audio leggero (27/11/2026): se il PC l'ha annunciato si chiede la voce in IMA ADPCM, a pezzi da 2 s (un ottavo dei byte
    // del PCM da 4 s); il PC di prima ignora la richiesta e manda PCM come sempre (la risposta senza "cod").
    bool ima = false;
    uint8_t *adpcm = NULL;
    size_t per_pezzo = VOCE_PEZZO_BYTE / 2;   // campioni in un pezzo
    uint32_t byte_giu = 0;
    const uint32_t t_scarico = adesso_ms();
    flusso_pronti = 0;
    flusso_finito = suonatore_chiuso = suonatore_ok = false;
    bool suona = false, provato = false;   // il suonatore e' partito; si e' gia' provato a crearlo
    const int vi = con_velocita ? velocita : 0;
    const char *v_campo = vi > 0 ? ",\"v\":" : "", *v_valore = vi > 0 ? VELOCITA_PC[vi] : "";
    for (size_t i = 0; i < pezzi && !esito; i++) {
        if (ferma_ascolto || ascolto_fermato || gpio_get_level(TASTO_BOOT) == 0) { ascolto_fermato = true; break; }
        // Velocita' (29/11/2026): la stessa "v" in tutti i pezzi di una lettura (letta qui sotto, prima del primo); senza vale 1.
        char json[128];
        if (chiedi_ima) snprintf(json, sizeof json, "{%.72s,\"i\":%u,\"cod\":\"ima\"%s%s}", testa, (unsigned)i, v_campo, v_valore);
        else snprintf(json, sizeof json, "{%.72s,\"i\":%u%s%s}", testa, (unsigned)i, v_campo, v_valore);
        // Un pezzo perso si chiede ancora una volta, poi si rinuncia (il testo e' gia' a schermo).
        // 20/12/2026 (richiesta: i problemi vanno detti esplicitamente, se no non si capisce se aspettare):
        // dopo il primo tentativo fallito la fascia dice perche' e che si riprova, invece di restare su "Leggo...".
        ponte_esito_t e = PONTE_ERRORE;
        for (int t = 0; t < 2 && e != PONTE_OK; t++) {
            if (ferma_ascolto || ascolto_fermato || gpio_get_level(TASTO_BOOT) == 0) { ascolto_fermato = true; break; }
            if (t > 0) {
                char riga[FASCIA_MAX_CAR + 1];
                snprintf(riga, sizeof riga, "%.50s. Riprovo...", ponte_esito_testo(e));
                stato_voce(riga, false);
            }
            e = ponte_scambia(json, buf, RISPOSTA_AUDIO_CAP);
            if (e == PONTE_SENZA_RETE || e == PONTE_PC_SPENTO || e == PONTE_NON_ABBINATO || e == PONTE_RIFIUTATO) break;
        }
        if (ascolto_fermato) break;
        if (e != PONTE_OK) { esito = ponte_esito_testo(e); break; }
        cJSON *r = cJSON_Parse(buf);
        cJSON *p = r ? cJSON_GetObjectItemCaseSensitive(r, "pcm") : NULL;
        if (!r || !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "ok")) || !cJSON_IsString(p)) {
            // Il motivo del PC in parole (20/12/2026): prima ogni rifiuto era "voce non disponibile".
            static char rifiuto[64];
            cJSON *mo = r ? cJSON_GetObjectItemCaseSensitive(r, "motivo") : NULL;
            const char *motivo = cJSON_IsString(mo) ? mo->valuestring : "";
            if (strcmp(motivo, "silenzioso") == 0) esito = "Silenzioso acceso: spegnilo per sentire la voce";
            else if (strcmp(motivo, "senza_audio") == 0) esito = "Il PC non ha la voce pronta: riprova fra poco";
            else if (strcmp(motivo, "bloccato") == 0) esito = "Orologio bloccato: sbloccalo per sentire la voce";
            else if (strcmp(motivo, "chat_spenta") == 0) esito = "Chat spenta sul PC";   // Emily (21/12/2026)
            else if (!r) esito = "Risposta del PC illeggibile: riprova";
            else { snprintf(rifiuto, sizeof rifiuto, "Il PC non da' la voce (%.30s)", motivo[0] ? motivo : "senza motivo"); esito = rifiuto; }
            cJSON_Delete(r);
            break;
        }
        if (i == 0) {
            // Il primo pezzo dice quanto e' lunga la risposta: si controlla e si riserva tutto nella PSRAM.
            cJSON *hz = cJSON_GetObjectItemCaseSensitive(r, "hz");
            cJSON *nc = cJSON_GetObjectItemCaseSensitive(r, "campioni");
            cJSON *np = cJSON_GetObjectItemCaseSensitive(r, "pezzi");
            double c = cJSON_IsNumber(nc) ? nc->valuedouble : 0;
            if (!cJSON_IsNumber(hz) || hz->valueint != VOCE_HZ || c < 1 || c > (double)VOCE_MAX_S * VOCE_HZ || !cJSON_IsNumber(np)) {
                esito = "voce in un formato sconosciuto";
            } else {
                cJSON *cod = cJSON_GetObjectItemCaseSensitive(r, "cod");
                ima = chiedi_ima && cJSON_IsString(cod) && strcmp(cod->valuestring, "ima") == 0;
                per_pezzo = ima ? VOCE_AUDIO_ADPCM_CAMPIONI : VOCE_PEZZO_BYTE / 2;
                campioni = (size_t)c;
                pezzi = (campioni + per_pezzo - 1) / per_pezzo;
                tagliata = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "tagliata"));
                if ((size_t)np->valueint != pezzi) esito = "voce in un formato sconosciuto";
                else if (!(pcm = (int16_t *)heap_caps_malloc(campioni * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))) esito = "voce non scaricata: PSRAM piena";
                else if (ima && !(adpcm = heap_caps_malloc(VOCE_ADPCM_BYTE(VOCE_AUDIO_ADPCM_CAMPIONI), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))) esito = "voce non scaricata: PSRAM piena";
            }
        }
        if (!esito) {
            const size_t da = i * per_pezzo;
            const size_t attesi = campioni - da < per_pezzo ? campioni - da : per_pezzo;
            const size_t lung64 = strlen(p->valuestring);
            size_t scritti = 0;
            byte_giu += (uint32_t)lung64;
            if (ima) {
                cJSON *nn = cJSON_GetObjectItemCaseSensitive(r, "n");
                if (!cJSON_IsNumber(nn) || nn->valuedouble != (double)attesi
                    || mbedtls_base64_decode(adpcm, VOCE_ADPCM_BYTE(VOCE_AUDIO_ADPCM_CAMPIONI), &scritti, (const unsigned char *)p->valuestring, lung64) != 0
                    || !voce_adpcm_decodifica(adpcm, scritti, attesi, pcm + da)) esito = "voce arrivata male";
            } else if (mbedtls_base64_decode((unsigned char *)(pcm + da), attesi * 2, &scritti, (const unsigned char *)p->valuestring,
                                             lung64) != 0 || scritti != attesi * 2) esito = "voce arrivata male";
            if (!esito) {
                __sync_synchronize();   // i campioni scritti prima del numero che li rende visibili al suonatore
                flusso_pronti = da + attesi;
            }
        }
        cJSON_Delete(r);
        // Con l'anticipo pronto parte il suonatore (non all'ultimo pezzo: una risposta breve suona dopo lo scarico, come prima).
        if (!esito && !provato && i + 1 < pezzi && flusso_pronti >= ANTICIPO_CAMPIONI) {
            provato = true;
            flusso_pcm = pcm;
            flusso_campioni = campioni;
            flusso_t0 = t_scarico;
            suona = xTaskCreate(suonatore, "suona", PILA_SUONATORE, NULL, 6, NULL) == pdPASS;
            if (!suona) ESP_LOGW(TAG, "voce: compito che suona non creato, suono dopo lo scarico");
        }
    }
    __sync_synchronize();
    flusso_finito = true;   // oltre flusso_pronti non arriva piu' niente: il suonatore suona il resto e chiude
    ms_scarico = adesso_ms() - t_scarico;
    bps_giu = ms_scarico ? (uint32_t)((uint64_t)byte_giu * 1000u / ms_scarico) : 0;
    if (ima) cod_giro |= 2;
    free(adpcm);
    ponte_chiudi();   // finito col ponte: la connessione sicura non serve mentre suona, e cade da sola se si aspetta
    free(buf);   // prima di suonare: 256 KB di PSRAM tornano liberi
    bool suonato = false;
    if (suona) {
        // pcm resta del suonatore finche' non ha chiuso l'altoparlante.
        while (!suonatore_chiuso) vTaskDelay(pdMS_TO_TICKS(20));
        __sync_synchronize();
        suonato = suonatore_ok;
    }
    // Senza suonatore (risposta breve, compito non creato) o se non ha aperto l'altoparlante (con la connessione sicura
    // aperta la memoria interna e' meno): si suona qui, a scarico finito e ponte chiuso, come prima del 27/11/2026.
    if (!suonato && !esito && !ascolto_fermato && pcm) {
        const uint32_t t_ascolto = adesso_ms();
        ms_primo_suono = t_ascolto - t_scarico;
        suonato = voce_riproduci(pcm, campioni, NULL, NULL, continua_ascolto);
        ms_riproduzione = adesso_ms() - t_ascolto;
        if (!suonato) esito = "altoparlante non disponibile";
    }
    if (suonato && !esito && tagliata && !ascolto_fermato) esito = "voce tagliata: il resto e' nell'app";
    free(pcm);
    return esito;
}

// La voce di `id` (una risposta, id_voce, o dal 29/11/2026 il punto dell'assistente): come prima del 21/12/2026.
static const char *ascolta_risposta(const char *id)
{
    char testa[64];
    snprintf(testa, sizeof testa, "\"t\":\"voce_audio\",\"id\":\"%.36s\"", id);
    return ascolta_audio(testa, voce_pc_ima, true);
}

// La riga sotto la risposta mentre la voce arriva, e cosa e' andato storto (se qualcosa).
// `a_richiesta`: col tasto Ascolta (29/11/2026). I tempi del giro sono gia' andati al PC all'arrivo della risposta: qui solo
// l'errore, se c'e'. Ogni lettura riparte dal testo della risposta (schermo_base): le righe sulla voce non si accumulano.
static void ascolta(bool a_richiesta)
{
    const size_t cap = RISPOSTA_VOCE_CAP + 64, base = schermo_base < cap ? schermo_base : strlen(schermo_voce);
    schermo_voce[base] = 0;
    ferma_ascolto = false;
    const char *esito = ascolta_risposta(id_voce);
    // Sullo schermo solo un errore (13/12/2026: suonata, interrotta e tempi vanno al PC e nel registro, non qui).
    if (esito) snprintf(schermo_voce + base, cap - base, "\n\n(%.80s)", esito);
    mostra_voce(schermo_voce, false);
    // E al PC: tempi del giro e, se la voce non e' andata, l'errore com'e' scritto qui sopra.
    if (esito) telemetria_errore("audio", esito);
    if (!a_richiesta) tempi_telemetria(esito ? TELEMETRIA_VOCE_ERRORE : ascolto_fermato ? TELEMETRIA_VOCE_INTERROTTA : TELEMETRIA_VOCE_SUONATA);
}

// La voce del punto (29/11/2026): stesso percorso della risposta (voce_audio con l'id del punto, suona mentre scarica; BOOT la
// ferma). Il pannello della voce non si tocca: cio' che succede va nella fascia di stato.
static void ascolta_punto(const char *id)
{
    ferma_ascolto = false;
    const bool ritentato = punto_ritentato;
    punto_ritentato = false;
    if (!telefono_pronto() && !rete_attiva()) {
        const char *m = telefono_mancante();
        stato_voce(m ? m : "Bluetooth non collegato e wifi spenta", true);
        return;
    }
    stato_voce(in_linea_rete() ? "Leggo il riepilogo..." : "Collego la wifi per leggere...", false);
    const char *esito = ascolta_risposta(id);
    // senza_audio: l'id del punto sullo schermo non e' piu' quello del PC (21/12/2026). Si chiede il nuovo e lo legge
    // punto_ricevi, una volta sola.
    if (esito && !ritentato && strstr(esito, "voce pronta")) {
        snprintf(punto_rileggi_id, sizeof punto_rileggi_id, "%s", id);
        punto_rileggi_dal = adesso_ms() | 1;
        stato_voce("Riepilogo cambiato: prendo il nuovo e lo leggo", false);
        if (!spedisci("{\"t\":\"punto\"}")) {
            punto_rileggi_dal = 0;
            stato_voce("Riepilogo cambiato: riprova fra un attimo", false);
        } else {
            sveglia_compiti();
        }
        return;
    }
    if (esito) { telemetria_errore("audio", esito); stato_voce(esito, false); }
    else stato_voce(ascolto_fermato ? "Lettura interrotta" : "", false);
}

// Una richiesta di stato. Torna true se bisogna continuare a chiedere.
static bool chiedi_stato_voce(char *risposta)
{
    if (adesso_ms() - voce_dal > ATTESA_VOCE_MAX_MS) { errore_voce("stato", "Non aspetto piu': la risposta sara' nell'app"); return false; }
    char json[96], con[RICHIESTA_CON_BATTERIA];
    snprintf(json, sizeof json, "{\"t\":\"voce_stato\",\"id\":\"%.36s\"}", id_voce);
    ponte_esito_t e = ponte_scambia(con_batteria(json, con, sizeof con), risposta, RISPOSTA_VOCE_CAP);
    if (e != PONTE_OK) {
        if (++errori_voce < ERRORI_STATO_MAX) return true;
        errore_voce("stato", ponte_esito_testo(e));
        vibra(250);
        return false;
    }
    errori_voce = 0;
    aggiorna_conferma();
    cJSON *r = cJSON_Parse(risposta);
    bool ok = r && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "ok"));
    if (ok) leggi_cod(r);
    if (!ok) {
        cJSON *m = r ? cJSON_GetObjectItemCaseSensitive(r, "motivo") : NULL;
        rifiuto_voce(cJSON_IsString(m) ? m->valuestring : "risposta non valida");
        cJSON_Delete(r);
        return false;
    }
    // Sblocco (28/11/2026, PROTOCOLLO.md del PC). "ok": questo messaggio ha sbloccato fino a mezzanotte, e la risposta e' quella
    // di sempre. "no": rifiutato; il lavoro e' finito e sullo schermo va SOLO il testo del PC in `nota` (29/11/2026: niente
    // spiegazioni ne' conteggi locali, ne' la trascrizione), e va nella fascia di stato, non in un pannello: la griglia del gesto
    // resta subito usabile (29/11/2026). "scollegato": il PC ha dimenticato l'orologio.
    cJSON *sb = cJSON_GetObjectItemCaseSensitive(r, "sblocco");
    const char *sblocco = cJSON_IsString(sb) ? sb->valuestring : "";
    if (strcmp(sblocco, "no") == 0 || strcmp(sblocco, "scollegato") == 0) {
        const bool via = strcmp(sblocco, "scollegato") == 0;
        cJSON *nota_pc = cJSON_GetObjectItemCaseSensitive(r, "nota");
        ascoltabile = false;   // id_voce e' quello del messaggio rifiutato: Ripeti di una risposta di prima non vale piu'
        sbloccato = false;
        scade_s = 0;
        bsp_display_lock(0);
        abilita(tasti_voce[QUALE_RISPOSTA].ripeti, false);
        bsp_display_unlock();
        // La fascia accorcia con "..." un testo troppo lungo (stato_voce); la copia e' fatta prima di cJSON_Delete. Poi la
        // schermata si aggiorna subito: da bloccato compare la griglia.
        stato_voce(via ? "Orologio scollegato: va riabbinato col cavo"
                       : cJSON_IsString(nota_pc) && nota_pc->valuestring[0] ? nota_pc->valuestring : "Errore PIN", true);
        cambiato_dal_cavo();
        telemetria_errore("sblocco", via ? "scollegato" : "rifiutato");   // solo l'esito, mai cio' che e' stato detto
        vibra(250);
        cJSON_Delete(r);
        return false;
    }
    // Una risposta del PC a un messaggio vuol dire che il PC lo ha accettato da sbloccato (da bloccato risponde solo con "no"):
    // vale anche dopo un riavvio dell'orologio, quando lo schermo si crede bloccato e il PC no.
    const bool sbloccato_da_frase = strcmp(sblocco, "ok") == 0;
    if (sbloccato_da_frase) leggi_scade(r);
    if (!sbloccato && (sbloccato_da_frase || cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "fine")))) {
        // Appena lo sblocco riesce lo schermo e' quello dell'assistente (sblocco_riuscito); la fascia non dice piu' come
        // sbloccare. Il lavoro, se c'e', prosegue come un messaggio normale.
        sblocco_riuscito();
        stato_voce("", false);
        if (sbloccato_da_frase) vibra_due();
    }
    cJSON *t = cJSON_GetObjectItemCaseSensitive(r, "testo");
    cJSON *ri = cJSON_GetObjectItemCaseSensitive(r, "risposta");
    cJSON *n = cJSON_GetObjectItemCaseSensitive(r, "nota");
    bool fine = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "fine"));
    bool con_risposta = cJSON_IsString(ri) && ri->valuestring[0];
    const char *nota = cJSON_IsString(n) ? n->valuestring : "";
    // Un passaggio intermedio (trascrivo, scelgo la conversazione, al lavoro...) non e' una risposta: va nella fascia di stato e
    // l'ultima risposta resta dov'e' (26/11/2026). Solo se la nota e' troppo lunga per la fascia (una domanda del lavoro in
    // corso) sostituisce il testo del pannello, come prima: altrimenti si perderebbe.
    const bool in_fascia = !fine && nota[0] && strlen(nota) <= FASCIA_MAX_CAR;
    if (!fine) riprova_voce = riprova_da(r);
    if (in_fascia) {
        stato_voce(nota, false);
        cJSON_Delete(r);
        return true;
    }
    // Il messaggio era la sola frase di sblocco (il PC lo chiude con sblocco ok, senza testo ne' risposta): non c'e' niente da
    // leggere, quindi niente pannello. Si vede subito la schermata dell'assistente (sblocco_riuscito l'ha gia' mostrata) e la
    // fascia dice com'e' andata. Un messaggio con del lavoro dopo la frase ha invece il suo testo e la sua risposta, e il pannello
    // si apre come per ogni risposta.
    if (fine && sbloccato_da_frase && !con_risposta && !cJSON_IsString(t)) {
        if (voce_dal) ms_attesa = adesso_ms() - voce_dal;
        stato_voce(nota[0] ? nota : "Sbloccato", false);
        tempi_telemetria(TELEMETRIA_SENZA_RISPOSTA);
        punto_da_chiedere = true;
        cJSON_Delete(r);
        return false;
    }
    // File lasciati nello Scambio con la risposta: qui solo quanti sono, si aprono dal telefono.
    cJSON *f = cJSON_GetObjectItemCaseSensitive(r, "file");
    int n_file = cJSON_IsArray(f) ? cJSON_GetArraySize(f) : 0;
    char riga_file[64] = "";
    if (n_file > 0) snprintf(riga_file, sizeof riga_file, "\n\n%d file nello Scambio: aprili dal telefono", n_file);
    snprintf(schermo_voce, RISPOSTA_VOCE_CAP + 64, "%s%s%s%s%s",
             cJSON_IsString(t) ? "Tu: " : "", cJSON_IsString(t) ? t->valuestring : "", cJSON_IsString(t) ? "\n\n" : "",
             con_risposta ? ri->valuestring : nota, riga_file);
    // 26/11/2026: con la risposta pronta, e se il PC la ha letta e Silenzioso e' spento, la si ascolta dall'altoparlante.
    // Quando non si ascolta, lo schermo dice perche' (prima non diceva niente, e "il PC non la manda" non si distingueva da
    // "l'altoparlante e' muto").
    // La voce (29/11/2026): c'e' se il PC l'ha preparata (`audio`; `parla` solo per un PC di prima, che non mandava `audio`).
    // Chi decide se leggerla e' la modalita' dell'orologio, non `parla` (che riflette il Silenzioso del telefono). Volume: la
    // legge da sola; Vibrazione e Silenzioso: tasto Ascolta.
    schermo_base = strlen(schermo_voce);
    const bool con_voce = fine && con_risposta
        && (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "audio")) || cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "parla")));
    const int modo = modalita;
    const bool parla = con_voce && modo == MODALITA_VOLUME && !voce_silenziata;   // voce silenziata dal tasto (03/12/2026): non si legge da sola
    if (fine && voce_dal) ms_attesa = adesso_ms() - voce_dal;   // da quando l'invio e' finito a quando l'esito arriva
    if (fine) {
        ascoltabile = con_voce;
        bsp_display_lock(0);
        abilita(tasti_voce[QUALE_RISPOSTA].ripeti, con_voce);
        bsp_display_unlock();
    }
    mostra_voce(schermo_voce, fine);
    if (fine) {
        stato_voce("", false);   // la risposta e' arrivata: la fascia non ripete piu' "al lavoro..."
        if (!parla) tempi_telemetria(con_risposta ? TELEMETRIA_SENZA_VOCE : TELEMETRIA_SENZA_RISPOSTA);   // con la voce lo fa ascolta()
        if (modo != MODALITA_SILENZIOSO) { if (con_risposta) vibra_due(); else vibra(60); }
        punto_da_chiedere = true;   // la schermata dell'assistente cambia dopo ogni risposta
    }
    cJSON_Delete(r);
    if (parla) { audio_in_uso = true; lettura(true); ascolta(false); lettura(false); audio_in_uso = false; }
    return !fine;
}

// ---- audio a pezzi mentre registra (26/11/2026) ------------------------------------------------------------------
// Prima l'audio partiva tutto al rilascio di BOOT (giro delle 16:56: invio 23,6 s). Ora un compito piccolo legge i
// microfoni e `parla` manda i pezzi gia' pronti (voce.h, VOCE_FLUSSO_*): al rilascio resta circa l'ultimo secondo.
// Il compito che manda e' `parla` (pila in memoria interna), perche' ogni busta salva il contatore nella flash.
// La connessione sicura si apre solo dopo i microfoni (prima il contrario aveva tolto memoria all'I2S, LEZIONI_OROLOGIO.md).
// Ripiego: se un pezzo intermedio fallisce o il PC risponde "incompleto", tutto da capo come prima (voce_spedisci, giro
// nuovo: il PC butta quello a meta'). Se fallisce l'ultimo pezzo no: il PC potrebbe averlo gia' preso (doppio messaggio).
// BOOT ascolta subito (richiesta del 28/11/2026: "fondamentale che premo boot e mi ascolta subito"). Prima la registrazione la
// faceva partire `parla`, lo stesso compito che chiede lo stato delle risposte e le scarica: con uno scambio in corso (fino a
// un minuto se la wifi non c'era) BOOT restava muto; da bloccato non registrava affatto; e ogni pressione creava un compito
// nuovo, che poteva non trovare memoria. Ora un compito sempre acceso, `orecchio`, guarda solo BOOT e apre i microfoni al
// primo istante, qualunque cosa stia facendo il resto; l'audio resta in un posto nella PSRAM finche' `parla` non lo ha
// spedito. Due posti: si puo' registrare un messaggio nuovo mentre il precedente aspetta la wifi.
// Pila in memoria interna, sempre occupata (cautela: 6 KB in meno per il resto, presi all'avvio quando c'e' posto): oltre a
// voce_registra (buffer statico) fa scritte a schermo e, se i microfoni non si aprono, chiude la connessione sicura (TLS).
#define PILA_ORECCHIO 6144
#define POSTI_REGISTRAZIONE 2
// Se BOOT arriva mentre suona una risposta, la ferma (continua_ascolto) e si aspetta che l'altoparlante sia chiuso: di solito
// poche decine di ms. Assoluto: oltre, la pressione si dichiara persa invece di aspettare.
#define ATTESA_AUDIO_LIBERO_MS 3000
// Senza wifi l'audio registrato non si butta: si riprova finche' la wifi torna, fino a questo tempo. Assoluto e cautela
// nostra: un messaggio a voce di piu' di dieci minuti fa probabilmente non serve piu' cosi' com'e'.
#define ATTESA_INVIO_MAX_MS (10 * 60 * 1000)
typedef struct {
    int16_t *pcm;
    size_t max;
    volatile long n;          // campioni registrati, -1 se i microfoni non sono andati
    volatile bool finito;     // BOOT rilasciato (o durata massima): n e' definitivo
    volatile bool pieno;      // dal primo istante di BOOT finche' `parla` non lo ha spedito o buttato
    uint32_t inizio;
    bool emily;               // registrato nella schermata Emily: va solo a Emily (emily_voce), mai all'assistente (21/12/2026)
} registrazione_t;
static registrazione_t posti[POSTI_REGISTRAZIONE];

// BOOT a schermo spento (20/12/2026, batteria): niente lettura ogni 10 ms, che sveglierebbe il chip di continuo. `orecchio`
// aspetta l'interruzione di BOOT giu' (livello basso, sveglia anche dal sonno leggero come nell'esempio light_sleep di ESP-IDF),
// poi legge col filtro di sempre. L'interruzione si spegne da sola alla prima chiamata: a livello, ritornerebbe finche' BOOT e' giu'.
// Ogni ATTESA_BOOT_MS rilegge comunque: un'interruzione persa ritarda la pressione, non la perde.
// 20/12/2026 (risvegli): da 1 s a 60 s. L'interruzione e' a livello: accesa con BOOT gia' giu' scatta subito, quindi una
// pressione non si perde; la rilettura resta solo come riserva.
#define ATTESA_BOOT_MS 60000
static TaskHandle_t compito_orecchio = NULL;
static bool boot_con_interruzione = false;

static void boot_giu(void *arg)
{
    (void)arg;
    gpio_intr_disable(TASTO_BOOT);
    BaseType_t svegliato = pdFALSE;
    if (compito_orecchio) vTaskNotifyGiveFromISR(compito_orecchio, &svegliato);
    portYIELD_FROM_ISR(svegliato);
}

static void boot_interruzione_avvia(void)
{
    esp_err_t e = gpio_install_isr_service(0);
    if (e == ESP_ERR_INVALID_STATE) e = ESP_OK;   // gia' installato (per esempio dal touch)
    if (e == ESP_OK) e = gpio_wakeup_enable(TASTO_BOOT, GPIO_INTR_LOW_LEVEL);   // imposta anche il tipo d'interruzione
    if (e == ESP_OK) e = esp_sleep_enable_gpio_wakeup();
    if (e == ESP_OK) e = gpio_isr_handler_add(TASTO_BOOT, boot_giu, NULL);
    gpio_intr_disable(TASTO_BOOT);   // la accende `orecchio` solo quando aspetta
    boot_con_interruzione = e == ESP_OK;
    if (e != ESP_OK) ESP_LOGW(TAG, "BOOT senza interruzione, letto ogni %d ms: %s", PASSO_TASTO_MS, esp_err_to_name(e));
}

static void orecchio(void *arg)
{
    (void)arg;
    bool prima = false;
    for (;;) {
        // Ad attendere solo con BOOT su e il filtro a riposo: dopo l'interruzione le 3 letture si fanno ogni 10 ms.
        if (boot_con_interruzione && schermo_spento && !prima && filtro_orecchio.giu == 0) {
            ulTaskNotifyTake(pdTRUE, 0);   // una notifica vecchia non conta
            gpio_intr_enable(TASTO_BOOT);
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ATTESA_BOOT_MS));
            gpio_intr_disable(TASTO_BOOT);
        }
        vTaskDelay(pdMS_TO_TICKS(PASSO_TASTO_MS));
        const bool ora = filtra_boot(&filtro_orecchio);
        const bool premuto = ora && !prima;
        prima = ora;
        if (!premuto) continue;
        sveglia_compiti();   // `ritocco` sveglia Bluetooth e wifi per il messaggio senza aspettare il suo giro lungo
        // Wifi spenta a schermo spento (02/12/2026): si riaccende subito, cosi' si collega mentre si parla. Prima di prendere
        // la memoria per registrare: la wifi chiede memoria interna quando riparte.
        // Col telefono collegato (07/12/2026) la voce passa di li' e la wifi resta spenta.
        if (!telefono_pronto()) rete_sveglia();
        // Nessun caso muto (25/11/2026): ogni pressione da' un segno, anche quando non si puo' registrare.
        if (!memoria_abbinato()) { messaggio("Voce: orologio non abbinato al PC"); vibra(250); continue; }
        // Schermata Emily (21/12/2026): BOOT mentre suona un suo messaggio lo ferma e basta; un vocale alla volta, finche' non
        // si invia o si annulla. Quello che si registra qui va solo a Emily (g->emily).
        const bool per_emily = in_emily && (!VARIANTE_V || emily_modo == 0);   // nella V Lista, Oggi e Mail: la voce va a Vido
        if (per_emily && emily_suona_ora) { ferma_ascolto = true; continue; }
        if (per_emily) {
            bool altro = emily_sospeso || emily_manda;
            for (int i = 0; i < POSTI_REGISTRAZIONE; i++) if (posti[i].pieno && posti[i].emily) altro = true;
            if (altro) { emily_stato("Prima Invia o Annulla il vocale"); vibra(250); continue; }
        }
        registrazione_t *g = NULL;
        for (int i = 0; i < POSTI_REGISTRAZIONE && !g; i++) if (!posti[i].pieno) g = &posti[i];
        if (!g) { stato_voce("Aspetta: due messaggi sono ancora da inviare", true); vibra(250); continue; }
        if (wifi_schermo_aperto()) wifi_schermo_chiudi_presto();   // la chiude il suo timer di LVGL, e la wifi riparte
        for (uint32_t t0 = adesso_ms(); audio_in_uso && adesso_ms() - t0 < ATTESA_AUDIO_LIBERO_MS;) vTaskDelay(pdMS_TO_TICKS(5));
        if (audio_in_uso) { stato_voce("Altoparlante occupato: riprova", true); vibra(250); continue; }
        // 60 s nella PSRAM; se non c'e' posto si prova con meno (mai sotto 5 s).
        size_t max = (size_t)VOCE_MAX_S * VOCE_HZ;
        int16_t *pcm = NULL;
        for (; max >= (size_t)5 * VOCE_HZ; max /= 2) {
            pcm = heap_caps_malloc(max * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (pcm) break;
        }
        if (!pcm) { errore_voce("voce", "Memoria insufficiente per registrare"); vibra(250); continue; }
        g->pcm = pcm;
        g->max = max;
        g->n = 0;
        g->finito = false;
        g->inizio = adesso_ms();
        g->emily = per_emily;
        inizio_registrazione = g->inizio;
        ultimo_secondo = UINT32_MAX;
        voce_campioni_pronti = 0;
        __sync_synchronize();
        g->pieno = true;   // da qui `parla` puo' gia' mandare i pezzi pronti
        if (compito_parla) xTaskNotifyGive(compito_parla);   // `parla` a schermo spento puo' dormire fino a PARLA_SPENTO_MAX_MS
        long n = voce_registra(pcm, max, continua_registrazione);
        // Microfoni non aperti (niente letto): di solito manca la memoria interna che l'I2S chiede (circa 17 KB) perche' la
        // connessione sicura e' aperta (LEZIONI_OROLOGIO.md). Si chiude e si riprova una volta, se BOOT e' ancora giu'.
        if (n < 0 && voce_campioni_pronti == 0 && filtra_boot(&filtro_orecchio)) {
            ESP_LOGW(TAG, "voce: microfoni non aperti (%s), chiudo il ponte e riprovo", voce_errore());
            ponte_chiudi();
            n = voce_registra(pcm, max, continua_registrazione);
        }
        ascolto_s = -1;
        g->n = n;
        __sync_synchronize();
        g->finito = true;
        prima = filtra_boot(&filtro_orecchio);
    }
}

// Il posto si libera dopo l'invio (o l'errore): da qui `orecchio` lo puo' riusare.
static void libera_posto(registrazione_t *g)
{
    free(g->pcm);
    g->pcm = NULL;
    __sync_synchronize();
    g->pieno = false;
}

static bool risposta_incompleta(const char *risposta)
{
    cJSON *r = cJSON_Parse(risposta);
    cJSON *m = r ? cJSON_GetObjectItemCaseSensitive(r, "motivo") : NULL;
    bool si = cJSON_IsString(m) && strcmp(m->valuestring, "incompleto") == 0;
    cJSON_Delete(r);
    return si;
}

// ---- conferma a voce (13/12/2026, PROTOCOLLO.md del PC "Conferma a voce") ----------------------------------------------
// Appena il PC riceve il messaggio, una frase breve ("ok, ci penso") se la risposta all'ultimo pezzo porta "ca" (l'indice della
// frase: il PC lo manda solo con la preferenza accesa). Solo in Volume e non silenziata. La frase si chiede una volta
// (voce_conferma, un pezzo IMA) e resta nella PSRAM fino al riavvio: dalla seconda volta suona subito, senza rete.
#define CONFERME_MAX 8
#define CONFERMA_MAX_CAMPIONI ((size_t)3 * VOCE_HZ)
#define CONFERMA_ATTESA_MS 800   // dalla risposta del PC all'ultimo pezzo (circa 0,3 s dopo il rilascio): circa un secondo in tutto
static int16_t *conferma_pcm[CONFERME_MAX];
static size_t conferma_n[CONFERME_MAX];
static volatile int conferma_da_dire = -1;   // la scrive registra_e_manda, la consuma `parla`

// Scarica la frase `i` nella cache. false (con una riga nel log) se non arriva o non e' nel formato atteso.
static bool scarica_conferma(int i)
{
    char *buf = (char *)heap_caps_malloc(RISPOSTA_AUDIO_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return false;
    char json[64];
    snprintf(json, sizeof json, "{\"t\":\"voce_conferma\",\"i\":%d,\"cod\":\"ima\"}", i);
    const ponte_esito_t e = ponte_scambia(json, buf, RISPOSTA_AUDIO_CAP);
    const char *motivo = e == PONTE_OK ? NULL : ponte_esito_testo(e);
    cJSON *r = motivo ? NULL : cJSON_Parse(buf);
    free(buf);
    int16_t *pcm = NULL;
    size_t n = 0;
    if (!motivo) {
        cJSON *hz = r ? cJSON_GetObjectItemCaseSensitive(r, "hz") : NULL;
        cJSON *cod = r ? cJSON_GetObjectItemCaseSensitive(r, "cod") : NULL;
        cJSON *nn = r ? cJSON_GetObjectItemCaseSensitive(r, "n") : NULL;
        cJSON *p = r ? cJSON_GetObjectItemCaseSensitive(r, "pcm") : NULL;
        if (!r || !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "ok")) || !cJSON_IsNumber(hz) || hz->valueint != VOCE_HZ
            || !cJSON_IsString(cod) || strcmp(cod->valuestring, "ima") != 0 || !cJSON_IsString(p)
            || !cJSON_IsNumber(nn) || nn->valuedouble < 1 || nn->valuedouble > (double)CONFERMA_MAX_CAMPIONI) {
            motivo = "formato";
        } else {
            n = (size_t)nn->valuedouble;
            uint8_t *adpcm = heap_caps_malloc(VOCE_ADPCM_BYTE(n), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            pcm = (int16_t *)heap_caps_malloc(n * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            size_t scritti = 0;
            if (!adpcm || !pcm) motivo = "PSRAM piena";
            else if (mbedtls_base64_decode(adpcm, VOCE_ADPCM_BYTE(n), &scritti, (const unsigned char *)p->valuestring, strlen(p->valuestring)) != 0
                     || !voce_adpcm_decodifica(adpcm, scritti, n, pcm)) motivo = "arrivata male";
            free(adpcm);
        }
    }
    cJSON_Delete(r);
    if (motivo) { free(pcm); ESP_LOGW(TAG, "conferma a voce %d non scaricata: %s", i, motivo); return false; }
    conferma_pcm[i] = pcm;
    conferma_n[i] = n;
    return true;
}

static bool continua_conferma(void) { return !ferma_ascolto && !leggi_boot(); }

// Dal compito `parla`, con audio_in_uso gia' alzato e i posti vuoti.
static void di_conferma(int i)
{
    if (i < 0 || i >= CONFERME_MAX) return;
    const TickType_t t0 = xTaskGetTickCount();
    if (!conferma_pcm[i]) {
        const bool ok = scarica_conferma(i);
        ponte_chiudi();   // la connessione sicura usa la RAM interna che serve all'altoparlante (come ascolta_risposta)
        if (!ok) return;
    }
    // Una pausa prima di parlare (13/12/2026): suonata appena il PC risponde arrivava troppo presto. BOOT o Chiudi la fermano.
    while (xTaskGetTickCount() - t0 < pdMS_TO_TICKS(CONFERMA_ATTESA_MS)) {
        if (!continua_conferma()) return;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (!voce_riproduci(conferma_pcm[i], conferma_n[i], NULL, NULL, continua_conferma))
        ESP_LOGW(TAG, "conferma a voce non suonata: %s", voce_errore());
}

// Manda la registrazione del posto `g` (gia' cominciata da `orecchio`): i pezzi mentre registra, il resto al rilascio. Torna
// true se c'e' un messaggio di cui seguire la risposta. Il posto si libera sempre prima di tornare.
static bool registra_e_manda(registrazione_t *g, char *risposta)
{
    int16_t *pcm = g->pcm;
    const size_t max = g->max;
    ascoltabile = false;   // id_voce sta per cambiare: Ripeti della risposta di prima non vale piu'
    bsp_display_lock(0);
    abilita(tasti_voce[QUALE_RISPOSTA].ripeti, false);
    bsp_display_unlock();
    rete_statistiche(&rete_inizio_giro);   // da qui il giro: la rete che costa si legge per differenza (tempi_telemetria)
    ms_riproduzione = ms_primo_suono = 0;
    bps_su = bps_giu = 0;
    cod_giro = 0;
    rete_veloce(true);   // wifi senza risparmio fino alla fine del giro (27/11/2026, rete.h)
    voce_giro_t giro;
    bool flusso = voce_giro_apri(&giro);
    const size_t pezzo_min = (size_t)VOCE_HZ * VOCE_FLUSSO_MIN_MS / 1000;
    const size_t riserva = (size_t)VOCE_HZ * VOCE_FLUSSO_RISERVA_MS / 1000;
    const size_t pezzo_max = VOCE_PEZZO_BYTE / 2;
    size_t inviati = 0;
    while (!g->finito) {
        const size_t pronti = voce_campioni_pronti;
        if (flusso && pronti >= inviati + pezzo_min + riserva) {
            size_t lung = pronti - riserva - inviati;
            if (lung > pezzo_max) lung = pezzo_max;
            if (giro.ima) lung -= lung % 3;   // 24 -> 16 kHz senza salti fra un pezzo e l'altro
            if (voce_giro_pezzo(&giro, pcm + inviati, lung, false, risposta, RISPOSTA_VOCE_CAP) == PONTE_OK) inviati += lung;
            else flusso = false;   // il resto al rilascio, tutto da capo (ripiego)
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    __sync_synchronize();
    long n = g->n;
    if (n < 0 || (uint32_t)n * 1000u / VOCE_HZ < VOCE_MIN_MS) voce_giro_chiudi(&giro);   // il PC butta il giro a meta' da solo
    if (n < 0) {
        libera_posto(g);
        char riga[200];   // 27 di testo fisso + voce_errore (al massimo 159)
        snprintf(riga, sizeof riga, "Microfoni non disponibili:\n%s", voce_errore()[0] ? voce_errore() : "motivo sconosciuto");
        errore_voce("mic", riga); vibra(250); return false;
    }
    if ((uint32_t)n * 1000u / VOCE_HZ < VOCE_MIN_MS) { libera_posto(g); stato_voce("Troppo breve: tieni premuto BOOT mentre parli", true); return false; }
    // A chi va questo messaggio (02/12/2026 sera, PROTOCOLLO.md del PC "Risposte e motore dal dispositivo"): la voce scelta con
    // Rispondi (f, g; la scelta si consuma qui), altrimenti Locale se scelto e offerto dal PC (mod). Da bloccato niente: il messaggio
    // e' quello che sblocca, e la scelta si annulla. Va solo nell'ultimo pezzo (voce.c), cosi' vale anche per l'invio da capo.
    giro.extra[0] = 0;
    bsp_display_lock(0);
    if (!VARIANTE_V && sbloccato && risp_id[0]) {   // la V non sceglie la conversazione: niente f e g (23/12/2026)
        if (risp_sigla[0]) snprintf(giro.extra, sizeof giro.extra, ",\"f\":\"%.32s\",\"g\":\"%.7s\"", risp_id, risp_sigla);
        else snprintf(giro.extra, sizeof giro.extra, ",\"f\":\"%.32s\"", risp_id);
    } else if (sbloccato && !VARIANTE_V) {   // Locale, Scaleway, Claude API o Google, se il PC lo offre (03/12/2026); modello ed effort (08/12/2026); nella V lo sceglie l'app (23/12/2026 sera)
        const int m = motore_effettivo(), v = modello_effettivo(m), ef = m == MOTORE_CLAUDE ? effort_effettivo() : -1;
        if (m != MOTORE_CLAUDE || v >= 0 || ef >= 0) {
            int k = snprintf(giro.extra, sizeof giro.extra, ",\"mod\":\"%s\"", MOTORE_MOD[m]);
            if (v >= 0) k += snprintf(giro.extra + k, sizeof giro.extra - k, ",\"vi\":%d", v);
            if (ef >= 0) snprintf(giro.extra + k, sizeof giro.extra - k, ",\"ei\":%d", ef);
        }
    }
    if (risp_id[0]) { risp_id[0] = 0; risp_sigla[0] = 0; aggiorna_rispondi_bloccato(); }
    bsp_display_unlock();
    char riga[80];
    snprintf(riga, sizeof riga, "Invio %ld s di audio...%s", n / VOCE_HZ, (size_t)n >= max ? "\n(durata massima raggiunta)" : "");
    stato_voce(riga, true);
    // Invio = dal rilascio alla risposta all'ultimo pezzo, ripiego compreso (schermo e telemetria).
    const uint32_t t_invio = adesso_ms();
    const size_t gia_partiti = inviati;
    ponte_esito_t e = PONTE_ERRORE;
    bool intero = !flusso || inviati == 0;
    if (!intero) {
        // Il resto, a pezzi da VOCE_PEZZO_BYTE al massimo; l'ultimo aspetta la risposta.
        for (;;) {
            size_t lung = (size_t)n - inviati;
            const bool fine = lung <= pezzo_max;
            if (!fine) lung = pezzo_max;   // multiplo di 3 (VOCE_PEZZO_BYTE / 2 = 96 000)
            e = voce_giro_pezzo(&giro, pcm + inviati, lung, fine, risposta, RISPOSTA_VOCE_CAP);
            // Senza wifi l'ultimo pezzo non e' partito di sicuro (ponte_manda non spedisce): si rimanda tutto, come per gli altri.
            if (e != PONTE_OK) { if (!fine || e == PONTE_SENZA_RETE) intero = true; break; }
            inviati += lung;
            if (fine) break;
        }
        if (e == PONTE_OK && risposta_incompleta(risposta)) intero = true;
    }
    bps_su = giro.ms_invio ? (uint32_t)((uint64_t)giro.byte_inviati * 1000u / giro.ms_invio) : 0;
    cod_giro = giro.ima ? 1 : 0;
    voce_giro_chiudi(&giro);
    if (intero) {
        if (gia_partiti > 0) ESP_LOGW(TAG, "voce: ripiego, tutto da capo dopo %u campioni partiti mentre registrava", (unsigned)gia_partiti);
        memset(risposta, 0, RISPOSTA_VOCE_CAP);
        e = voce_spedisci(pcm, (size_t)n, giro.extra, risposta, RISPOSTA_VOCE_CAP);
        // Senza wifi l'audio non si perde (28/11/2026): resta nel posto e riparte appena la wifi torna (ogni tentativo la
        // aspetta gia' fino a un minuto, rete.c), per ATTESA_INVIO_MAX_MS al massimo. Intanto BOOT registra lo stesso.
        for (const uint32_t t_attesa = adesso_ms(); e == PONTE_SENZA_RETE && adesso_ms() - t_attesa < ATTESA_INVIO_MAX_MS;) {
            char attesa[80];
            snprintf(attesa, sizeof attesa, "Audio tenuto (%ld s), riprovo. %s", n / VOCE_HZ, ponte_esito_testo(e));
            stato_voce(attesa, false);
            vTaskDelay(pdMS_TO_TICKS(2000));
            memset(risposta, 0, RISPOSTA_VOCE_CAP);
            e = voce_spedisci(pcm, (size_t)n, giro.extra, risposta, RISPOSTA_VOCE_CAP);
        }
    }
    ms_invio = adesso_ms() - t_invio;
    ESP_LOGI(TAG, "voce: %ld campioni, %u partiti mentre registrava%s, invio dopo il rilascio %lu ms",
             n, (unsigned)gia_partiti, intero ? " (invio intero)" : "", (unsigned long)ms_invio);
    ms_attesa = 0;
    ms_scarico = 0;
    libera_posto(g);
    if (e != PONTE_OK) { errore_voce("invio", ponte_esito_testo(e)); vibra(250); return false; }
    aggiorna_conferma();
    cJSON *r = cJSON_Parse(risposta);
    bool ok = r && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "ok"));
    if (ok) leggi_cod(r);
    cJSON *id = r ? cJSON_GetObjectItemCaseSensitive(r, "id") : NULL;
    if (!ok || !cJSON_IsString(id)) {
        cJSON *m = r ? cJSON_GetObjectItemCaseSensitive(r, "motivo") : NULL;
        rifiuto_voce(cJSON_IsString(m) ? m->valuestring : "risposta non valida");
        cJSON_Delete(r);
        return false;
    }
    snprintf(id_voce, sizeof id_voce, "%s", id->valuestring);
    riprova_voce = riprova_da(r);
    cJSON *ca = cJSON_GetObjectItemCaseSensitive(r, "ca");
    if (cJSON_IsNumber(ca) && modalita == MODALITA_VOLUME && !voce_silenziata) conferma_da_dire = ca->valueint;
    cJSON_Delete(r);
    voce_dal = adesso_ms();
    errori_voce = 0;
    stato_voce("Inviato, ci penso...", true);   // senza i secondi (13/12/2026): i tempi vanno al PC
    vibra(60);
    return true;
}

// ---- Emily: il lavoro di rete (21/12/2026) ----------------------------------------------------------------------------
// Solo da `parla`, a posti vuoti (tranne emily_registra, che e' il posto), e solo per una richiesta alzata da un tocco nella
// schermata Emily: niente in sottofondo. Nessun invio si ripete da solo: un errore va sulla riga di stato e si ritocca.

static const char *emily_rete_testo(ponte_esito_t e)
{
    if (e == PONTE_SENZA_RETE && !telefono_pronto()) return "Telefono non collegato";
    return ponte_esito_testo(e);
}

// La risposta del PC se "ok":true (da liberare con cJSON_Delete); se no NULL, col motivo gia' sulla riga di stato. `finale`:
// il PC ha rifiutato per sempre questo vocale (scaduto, rifiutato).
static cJSON *emily_leggi(const char *risposta, bool *finale)
{
    *finale = false;
    cJSON *r = cJSON_Parse(risposta);
    if (r && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "ok"))) return r;
    cJSON *m = r ? cJSON_GetObjectItemCaseSensitive(r, "motivo") : NULL;
    const char *motivo = cJSON_IsString(m) ? m->valuestring : "";
    char riga[64];
    if (!r) snprintf(riga, sizeof riga, "Risposta del PC illeggibile: riprova");
    else if (strcmp(motivo, "chat_spenta") == 0) snprintf(riga, sizeof riga, "Chat spenta sul PC");
    else if (strcmp(motivo, "scaduto") == 0) { *finale = true; snprintf(riga, sizeof riga, "Vocale scaduto: registralo di nuovo"); }
    else if (strcmp(motivo, "rifiutato") == 0) { *finale = true; snprintf(riga, sizeof riga, "Invio rifiutato dal PC"); }
    else if (strcmp(motivo, "incompleto") == 0) snprintf(riga, sizeof riga, "Vocale arrivato a meta': registralo di nuovo");
    else snprintf(riga, sizeof riga, "Il PC dice: %.40s", motivo[0] ? motivo : "senza motivo");
    cJSON_Delete(r);
    if (strcmp(motivo, "bloccato") == 0) { sbloccato = false; messaggio(TESTO_BLOCCATO); }   // chiude anche Emily
    else emily_stato(riga);
    return NULL;
}

// Il vocale da annullare (emily_r_butta), una volta: se non arriva lo scarta il PC da solo (scade).
static void emily_annulla_ora(char *risposta)
{
    char r[9];
    bsp_display_lock(0);
    memcpy(r, emily_r_butta, sizeof r);
    emily_r_butta[0] = 0;
    emily_butta = false;
    bsp_display_unlock();
    if (!r[0]) return;
    char json[64];
    snprintf(json, sizeof json, "{\"t\":\"emily_annulla\",\"r\":\"%.8s\"}", r);
    memset(risposta, 0, RISPOSTA_VOCE_CAP);
    const ponte_esito_t e = ponte_scambia(json, risposta, RISPOSTA_VOCE_CAP);
    if (e != PONTE_OK) ESP_LOGW(TAG, "emily: annullo non arrivato (%s)", ponte_esito_testo(e));
}

// Invia: solo dal tocco su Invia (emily_manda), una volta. Riuscito: "Inviato" e l'elenco di nuovo. Fallito: i tasti tornano
// (si ritocca), tranne se il PC l'ha rifiutato per sempre; uscendo durante un invio fallito il vocale si annulla.
static void emily_invia_ora(char *risposta)
{
    char r[9];
    bsp_display_lock(0);
    memcpy(r, emily_r, sizeof r);
    bsp_display_unlock();
    bool fatto = false, finale = false;
    if (r[0]) {
        char json[64];
        snprintf(json, sizeof json, "{\"t\":\"emily_invia\",\"r\":\"%.8s\"}", r);
        memset(risposta, 0, RISPOSTA_VOCE_CAP);
        const ponte_esito_t e = ponte_scambia(json, risposta, RISPOSTA_VOCE_CAP);
        if (e != PONTE_OK) emily_stato(emily_rete_testo(e));
        else {
            cJSON *x = emily_leggi(risposta, &finale);
            fatto = x != NULL;
            cJSON_Delete(x);
        }
    }
    bsp_display_lock(0);
    if (fatto || finale || !r[0]) {
        emily_r[0] = 0;
        emily_sospeso = false;
        emily_scelta_bloccato(false);
    } else if (!in_emily) {
        emily_manda = false;
        emily_butta_bloccato();
    } else {
        emily_scelta_bloccato(true);   // i tasti tornano attivi
    }
    emily_manda = false;
    if (fatto && in_emily) { emily_stato_bloccato("Inviato"); emily_chiedi = true; }
    bsp_display_unlock();
}

// Solo nella V: Lista, Oggi o Mail dal PC ({"t":"lista"|"agenda"|"mail"} -> {"ok":true,"righe":[...],"nota":"..."}), una
// richiesta per apertura. Righe solo ASCII stampabile, al massimo 15.
static void pannello_v_ora(char *risposta)
{
    emily_chiedi = false;
    static const char *const tipi[] = { "", "lista", "agenda", "mail" };
    const int modo = emily_modo;
    if (modo < 1 || modo > 3) return;
    char json[32];
    snprintf(json, sizeof json, "{\"t\":\"%s\"}", tipi[modo]);
    memset(risposta, 0, RISPOSTA_VOCE_CAP);
    const ponte_esito_t e = ponte_scambia(json, risposta, RISPOSTA_VOCE_CAP);
    if (e != PONTE_OK) { emily_stato(emily_rete_testo(e)); return; }
    bool finale;
    cJSON *r = emily_leggi(risposta, &finale);
    if (!r) return;
    cJSON *righe = cJSON_GetObjectItemCaseSensitive(r, "righe");
    cJSON *nota = cJSON_GetObjectItemCaseSensitive(r, "nota");
    const int tutte = cJSON_IsArray(righe) ? cJSON_GetArraySize(righe) : 0;
    char riga[128];
    bsp_display_lock(0);
    if (in_emily && emily_modo == modo) {
        lv_obj_clean(emily_lista);
        emily_n = 0;
        int n = 0;
        for (int q = 0; q < tutte && n < 15; q++) {
            cJSON *x = cJSON_GetArrayItem(righe, q);
            if (!cJSON_IsString(x)) continue;
            size_t j = 0;
            for (const char *t = x->valuestring; *t && j < sizeof riga - 1; t++) {
                const unsigned char c = (unsigned char)*t;
                riga[j++] = c >= 0x20 && c < 0x7F ? (char)c : ' ';
            }
            riga[j] = 0;
            emily_riga_bloccato(-1, riga, false);   // -1: il tocco non fa niente
            n++;
        }
        const char *testo_nota = cJSON_IsString(nota) && nota->valuestring[0] ? nota->valuestring : n ? "" : "Niente da mostrare";
        emily_stato_bloccato(testo_nota);
        lv_obj_update_layout(emily_lista);
        lv_obj_scroll_to_y(emily_lista, 0, LV_ANIM_OFF);
    }
    bsp_display_unlock();
    cJSON_Delete(r);
}

// L'elenco: le righe si rifanno da capo (le vecchie si cancellano) e si scorre all'ultima.
static void emily_elenco_ora(char *risposta)
{
    if (VARIANTE_V && emily_modo) { pannello_v_ora(risposta); return; }
    emily_chiedi = false;
    memset(risposta, 0, RISPOSTA_VOCE_CAP);
    const ponte_esito_t e = ponte_scambia("{\"t\":\"emily_elenco\"}", risposta, RISPOSTA_VOCE_CAP);
    if (e != PONTE_OK) { emily_stato(emily_rete_testo(e)); return; }
    bool finale;
    cJSON *r = emily_leggi(risposta, &finale);
    if (!r) return;
    char *riga = heap_caps_malloc(EMILY_TESTO_MAX + 32, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!riga) { cJSON_Delete(r); emily_stato("Memoria piena"); return; }
    cJSON *msg = cJSON_GetObjectItemCaseSensitive(r, "msg");
    const int tutti = cJSON_IsArray(msg) ? cJSON_GetArraySize(msg) : 0;
    // Il PC li manda dal piu' vecchio al piu' recente; a schermo il piu' recente sta in alto (21/12/2026), e se ne
    // arrivassero piu' di EMILY_MAX restano i piu' recenti.
    bsp_display_lock(0);
    if (in_emily) {
        lv_obj_clean(emily_lista);
        emily_n = 0;
        for (int q = tutti - 1; q >= 0 && emily_n < EMILY_MAX; q--) {
            cJSON *m = cJSON_GetArrayItem(msg, q);
            cJSON *id = cJSON_GetObjectItemCaseSensitive(m, "id");
            if (!cJSON_IsNumber(id)) continue;
            cJSON *tipo = cJSON_GetObjectItemCaseSensitive(m, "tipo");
            cJSON *testo = cJSON_GetObjectItemCaseSensitive(m, "testo");
            cJSON *ora = cJSON_GetObjectItemCaseSensitive(m, "ora");
            cJSON *s = cJSON_GetObjectItemCaseSensitive(m, "s");
            const bool mio = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(m, "mio"));
            int k = snprintf(riga, EMILY_TESTO_MAX + 32, "%s %.11s  ", mio ? "Tu" : "Lei", cJSON_IsString(ora) ? ora->valuestring : "");
            const size_t lung = EMILY_TESTO_MAX + 32 - (size_t)k;
            if (cJSON_IsString(tipo) && strcmp(tipo->valuestring, "audio") == 0) {
                const int sec = cJSON_IsNumber(s) && s->valueint > 0 ? s->valueint : 0;
                snprintf(riga + k, lung, "Vocale %d:%02d", sec / 60, sec % 60);
            } else {
                // Solo ASCII stampabile (i caratteri del carattere a schermo); il resto diventa '?', gli a capo spazi.
                const char *t = cJSON_IsString(testo) ? testo->valuestring : "";
                size_t j = 0;
                for (; *t && j < EMILY_TESTO_MAX; t++) {
                    const unsigned char c = (unsigned char)*t;
                    riga[k + j++] = c == '\n' || c == '\r' || c == '\t' ? ' ' : c >= 0x20 && c < 0x7F ? (char)c : '?';
                }
                riga[k + j] = 0;
                if (j == 0) snprintf(riga + k, lung, "(messaggio)");
            }
            emily_ids[emily_n] = id->valueint;
            emily_riga_bloccato(emily_n, riga, mio);
            emily_n++;
        }
        if (emily_n == 0) emily_stato_bloccato("Nessun messaggio");
        else if (strcmp(lv_label_get_text(emily_riga), EMILY_CHIEDO) == 0) emily_stato_bloccato("");
        lv_obj_update_layout(emily_lista);
        lv_obj_scroll_to_y(emily_lista, 0, LV_ANIM_OFF);   // in cima, sul piu' recente
    }
    bsp_display_unlock();
    free(riga);
    cJSON_Delete(r);
}

// Un messaggio di Emily all'altoparlante, come la risposta letta (suona mentre scarica); BOOT, un tocco o Indietro lo fermano.
static void emily_ascolta_ora(void)
{
    char testa[48];
    snprintf(testa, sizeof testa, "\"t\":\"emily_audio\",\"id\":%d", (int)emily_suona);
    ferma_ascolto = false;
    emily_suona_ora = true;
    const char *esito = ascolta_audio(testa, true, false);
    emily_suona_ora = false;
    emily_suona_chiesto = false;
    emily_stato(esito && !ascolto_fermato ? esito : "");
}

// Il vocale per Emily del posto `g` (gia' cominciato da `orecchio`): i pezzi mentre registra, il resto al rilascio, poi Invia
// e Annulla. Mai voce_spedisci (che va all'assistente) e mai un invio da capo: un errore si dice e si registra di nuovo.
// Il posto si libera sempre prima di tornare.
static void emily_registra(registrazione_t *g, char *risposta)
{
    if (emily_butta) emily_annulla_ora(risposta);   // l'annullo di prima parte prima del vocale nuovo
    int16_t *pcm = g->pcm;
    rete_veloce(true);
    voce_giro_t giro;
    const bool aperto = voce_giro_apri_come(&giro, "emily_voce", true);
    const size_t pezzo_min = (size_t)VOCE_HZ * VOCE_FLUSSO_MIN_MS / 1000;
    const size_t riserva = (size_t)VOCE_HZ * VOCE_FLUSSO_RISERVA_MS / 1000;
    const size_t pezzo_max = VOCE_PEZZO_BYTE / 2;   // multiplo di 3
    size_t inviati = 0;
    bool flusso = aperto;
    ponte_esito_t e = PONTE_OK;
    while (!g->finito) {
        const size_t pronti = voce_campioni_pronti;
        if (flusso && pronti >= inviati + pezzo_min + riserva) {
            size_t lung = pronti - riserva - inviati;
            if (lung > pezzo_max) lung = pezzo_max;
            lung -= lung % 3;   // 24 -> 16 kHz senza salti fra un pezzo e l'altro
            e = voce_giro_pezzo(&giro, pcm + inviati, lung, false, risposta, RISPOSTA_VOCE_CAP);
            if (e == PONTE_OK) inviati += lung;
            else flusso = false;   // il giro e' rotto: si dice al rilascio
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    __sync_synchronize();
    const long n = g->n;
    const char *errore = NULL;
    if (n < 0) errore = "Microfoni non disponibili: riprova";
    else if ((uint32_t)n * 1000u / VOCE_HZ < VOCE_MIN_MS) errore = "Troppo breve: tieni premuto BOOT mentre parli";
    else if (!aperto) errore = "Memoria piena: vocale non preparato";
    else if (!flusso) errore = emily_rete_testo(e);
    else {
        emily_stato("Preparo il vocale...");
        for (;;) {
            size_t lung = (size_t)n - inviati;
            const bool fine = lung <= pezzo_max;
            if (!fine) lung = pezzo_max;
            if (fine) memset(risposta, 0, RISPOSTA_VOCE_CAP);
            e = voce_giro_pezzo(&giro, pcm + inviati, lung, fine, risposta, RISPOSTA_VOCE_CAP);
            if (e != PONTE_OK) { errore = emily_rete_testo(e); break; }
            inviati += lung;
            if (fine) break;
        }
    }
    char r[9];
    memcpy(r, giro.r, sizeof r);
    r[8] = 0;
    if (aperto) voce_giro_chiudi(&giro);
    libera_posto(g);
    rete_veloce(false);
    if (errore) { emily_stato(errore); vibra(250); return; }
    bool finale;
    cJSON *x = emily_leggi(risposta, &finale);
    if (!x) { vibra(250); return; }
    cJSON *rr = cJSON_GetObjectItemCaseSensitive(x, "r");
    cJSON *s = cJSON_GetObjectItemCaseSensitive(x, "s");
    if (cJSON_IsString(rr) && rr->valuestring[0] && strlen(rr->valuestring) < sizeof r) snprintf(r, sizeof r, "%s", rr->valuestring);
    bsp_display_lock(0);
    memcpy(emily_r, r, sizeof r);
    emily_s = cJSON_IsNumber(s) && s->valueint > 0 ? s->valueint : (int)(n / VOCE_HZ);
    if (in_emily) {
        emily_sospeso = true;
        emily_scelta_bloccato(true);
        emily_stato_bloccato("");
    } else {
        emily_butta_bloccato();   // uscito mentre si preparava: si annulla
    }
    bsp_display_unlock();
    cJSON_Delete(x);
}

// Le richieste della schermata Emily, una per giro di `parla`: true se ne ha fatta una.
static bool emily_lavoro(char *risposta)
{
    // Invia parte anche se nel frattempo si e' usciti: il tocco c'e' stato (fallito, il vocale si annulla).
    const bool annulla = emily_butta, invia = emily_manda, elenco = in_emily && emily_chiedi;
    const bool suona = in_emily && emily_suona_chiesto;
    if (!annulla && !invia && !elenco && !suona) {
        if (!in_emily) { emily_chiedi = false; emily_suona_chiesto = false; }
        return false;
    }
    voce_occupata = true;   // la wifi si sveglia se il telefono non c'e' (ritocco)
    audio_in_uso = suona;
    rete_veloce(true);
    if (annulla) emily_annulla_ora(risposta);
    else if (invia) emily_invia_ora(risposta);
    else if (elenco) emily_elenco_ora(risposta);
    else emily_ascolta_ora();
    rete_veloce(false);
    audio_in_uso = false;
    memset(risposta, 0, RISPOSTA_VOCE_CAP);
    return true;
}

// Il bip di prova del tasto Volume si ferma se BOOT va giu' (lo stesso filtro della lettura: il suonatore qui non gira).
static bool continua_tono(void) { return !leggi_boot(); }

static void parla(void *arg)
{
    (void)arg;
    char *risposta = (char *)heap_caps_malloc(RISPOSTA_VOCE_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    schermo_voce = (char *)heap_caps_malloc(RISPOSTA_VOCE_CAP + 64, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!risposta || !schermo_voce) { ESP_LOGE(TAG, "voce: memoria"); errore_msg("voce", "Voce non disponibile: PSRAM piena"); vTaskDelete(NULL); return; }
    compito_parla = xTaskGetCurrentTaskHandle();   // solo da qui: un compito che si cancella non riceve notifiche
    bool segui = false, spento_prima = false;
    uint32_t prossima = 0, passo = 0;
    for (;;) {
        // A schermo spento e senza voce da mandare o suonare (al piu' una risposta da aspettare) basta guardare ogni
        // PASSO_QUIETO_MS (20/12/2026, batteria): ogni 10 ms il chip non dormirebbe mai. Un messaggio nuovo accende lo schermo.
        // 20/12/2026 (risvegli): quieto, aspetta una notifica (BOOT che riempie un posto, lo schermo che si accende) fino alla
        // prossima domanda sullo stato o al piu' PARLA_SPENTO_MAX_MS, mai meno di PASSO_QUIETO_MS.
        const bool quieto = schermo_spento && (!voce_occupata || voce_in_attesa);
        if (quieto) {
            uint32_t attesa = PARLA_SPENTO_MAX_MS;
            if (segui) {
                const int32_t manca = (int32_t)(prossima - adesso_ms());
                attesa = manca <= 0 ? 0 : (uint32_t)manca < attesa ? (uint32_t)manca : attesa;
            }
            if (attesa < PASSO_QUIETO_MS) attesa = PASSO_QUIETO_MS;
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(attesa));
        } else {
            vTaskDelay(pdMS_TO_TICKS(PASSO_TASTO_MS));
        }
        // La registrazione da mandare: la piu' vecchia fra i posti pieni (la registra `orecchio`, che parte da solo).
        registrazione_t *g = NULL;
        for (int i = 0; i < POSTI_REGISTRAZIONE; i++) {
            if (posti[i].pieno && (!g || (int32_t)(posti[i].inizio - g->inizio) < 0)) g = &posti[i];
        }
        voce_occupata = g || segui || audio_in_uso;   // la telemetria aspetta (durante registra_e_manda resta vero)
        voce_in_attesa = segui && !g && !audio_in_uso;
        // Bip di prova del tasto Volume (02/12/2026): qui, nel compito che usa l'altoparlante, quindi mai mentre una lettura suona;
        // mai mentre si registra o c'e' un messaggio da mandare (posti pieni) o BOOT e' giu'. audio_in_uso si alza PRIMA di
        // ricontrollare i posti: `orecchio`, che lo guarda prima di aprire i microfoni, aspetta la fine del bip (circa 300 ms).
        if (!g && prova_volume_richiesta) {
            prova_volume_richiesta = false;
            voce_occupata = true;
            audio_in_uso = true;
            __sync_synchronize();
            bool libero = gpio_get_level(TASTO_BOOT) != 0;
            for (int i = 0; i < POSTI_REGISTRAZIONE; i++) if (posti[i].pieno) libero = false;
            if (libero && !voce_tono(continua_tono)) ESP_LOGW(TAG, "bip del volume non suonato: %s", voce_errore());
            audio_in_uso = false;
            continue;
        }
        // Conferma a voce (13/12/2026): come il bip, mai mentre si registra o BOOT e' giu'; un messaggio nuovo la salta.
        if (conferma_da_dire >= 0) {
            const int i = conferma_da_dire;
            conferma_da_dire = -1;
            if (!g) {
                voce_occupata = true;
                audio_in_uso = true;
                __sync_synchronize();
                bool libero = gpio_get_level(TASTO_BOOT) != 0;
                for (int k = 0; k < POSTI_REGISTRAZIONE; k++) if (posti[k].pieno) libero = false;
                if (libero) di_conferma(i);
                audio_in_uso = false;
                continue;
            }
        }
        // Ascolta (29/11/2026): la risposta di id_voce letta a richiesta, qui nel compito che usa l'altoparlante, mai mentre si
        // registra; stesso percorso della lettura automatica (voce_audio, suona mentre scarica), BOOT o Chiudi la fermano.
        // La voce del punto (29/11/2026): da Ripeti della schermata dell'assistente, o da sola in Volume.
        if (!g && punto_ascolta_richiesta) {
            punto_ascolta_richiesta = false;
            char id[33];
            snprintf(id, sizeof id, "%s", punto_id_ascolta);
            if (id[0]) {
                voce_occupata = true;
                audio_in_uso = true;
                rete_veloce(true);
                lettura(true);
                ascolta_punto(id);
                lettura(false);
                rete_veloce(false);
                audio_in_uso = false;
            }
            continue;
        }
        if (!g && ascolta_richiesta) {
            ascolta_richiesta = false;
            if (ascoltabile && id_voce[0]) {
                voce_occupata = true;
                audio_in_uso = true;
                rete_veloce(true);
                lettura(true);
                ascolta(true);
                lettura(false);
                rete_veloce(false);
                audio_in_uso = false;
            }
            continue;
        }
        if (!g && emily_lavoro(risposta)) continue;   // schermata Emily (21/12/2026): solo richieste nate da un tocco
        if (!g) {
            // Intanto, se c'e' un messaggio in corso, ne chiede lo stato quando e' il momento.
            // Attesa senza radio (19/12/2026, batteria): a schermo spento e senza telefono la wifi si spegne fra una domanda e
            // l'altra (ritocco) e le domande si diradano: 20 s, 40, 80, 160, poi ogni 5 minuti. Lo schermo che si accende ne fa
            // partire una subito. La risposta pronta si annuncia come prima (chiedi_stato_voce).
            const bool spento = schermo_spento;
            if (segui && spento_prima && !spento) prossima = adesso_ms();
            spento_prima = spento;
            voce_in_attesa = segui;
            if (segui && (int32_t)(adesso_ms() - prossima) >= 0) {
                voce_in_attesa = false;   // la domanda vuole la wifi (e la risposta puo' suonare)
                segui = chiedi_stato_voce(risposta);
                voce_in_attesa = segui;
                if (schermo_spento && spento && !telefono_pronto()) {
                    passo = passo ? (passo >= ATTESA_SPENTO_MAX_MS / 2 ? ATTESA_SPENTO_MAX_MS : passo * 2) : ATTESA_SPENTO_PRIMA_MS;
                    prossima = adesso_ms() + (passo > riprova_voce ? passo : riprova_voce);
                    // L'ultima domanda poco prima di arrendersi (ATTESA_VOCE_MAX_MS), non dopo: un lavoro lungo non si perde.
                    const uint32_t limite = voce_dal + ATTESA_VOCE_MAX_MS - 10000;
                    if ((int32_t)(prossima - limite) > 0 && (int32_t)(limite - adesso_ms()) > 0) prossima = limite;
                } else {
                    passo = 0;
                    prossima = adesso_ms() + riprova_voce;
                }
                if (!segui) { ponte_chiudi(); rete_veloce(false); }   // niente piu' da chiedere: connessione chiusa, wifi in risparmio
            }
            ponte_pulisci();   // e se e' rimasta aperta da troppo (un altro compito l'ha usata), si chiude qui
            continue;
        }
        // Da bloccato si registra lo stesso (28/11/2026): e' il PC che sblocca, se il messaggio comincia con la frase.
        // Un messaggio nuovo smette di seguire il precedente: la sua risposta resta nell'app.
        // Registrato nella schermata Emily (21/12/2026): va solo a Emily, e la risposta da seguire resta quella di prima.
        if (g->emily) { emily_registra(g, risposta); memset(risposta, 0, RISPOSTA_VOCE_CAP); continue; }
        segui = registra_e_manda(g, risposta);
        if (!segui) rete_veloce(false);
        prossima = adesso_ms() + riprova_voce;
        passo = 0;
        memset(risposta, 0, RISPOSTA_VOCE_CAP);
    }
}

// Spegnimento con PWR tenuto premuto (29/11/2026, richiesta: "vorrei poterlo spegnere piu' facilmente premendo power per solo 3
// secondi"). Il PMU segnala la pressione lunga a 2,5 s (batteria.c: il valore piu' vicino a 3 s che il chip offre); qui "Mi spengo"
// resta sullo schermo PWR_LUNGO_AVVISO_MS (lo schermo si accende per dirlo: PWR e' il tasto che accende) e poi si spegne via PMU,
// la stessa funzione dello spegnimento a batteria scarica. Assoluto e cautela nostra: il tempo di vedere la scritta.
// PWR_LUNGO_IGNORA_MS: una pressione breve segnalata insieme o poco dopo la lunga (non so, dal sorgente di XPowersLib, se il chip
// le tiene esclusive) non e' un'altra pressione e non accende ne' spegne lo schermo. Assoluto: poco piu' di un giro e mezzo di
// una pressione normale.
#define PWR_LUNGO_AVVISO_MS 500
#define PWR_LUNGO_IGNORA_MS 3000
static void spegni_con_pwr(void)
{
    ESP_LOGW(TAG, "PWR tenuto premuto: mi spengo");
    bsp_display_lock(0);
    accendi_bloccato();
    lv_label_set_text(etichetta_messaggio, "Mi spengo");
    lv_display_trigger_activity(NULL);
    bsp_display_unlock();
    vibra(250);
    vTaskDelay(pdMS_TO_TICKS(PWR_LUNGO_AVVISO_MS));
    batteria_spegni();
    vTaskDelay(pdMS_TO_TICKS(1000));   // qui solo se l'AXP2101 non ha tagliato la corrente
    errore_msg("batteria", "Spegnimento non riuscito");
}

// Processore lento a schermo spento (02/12/2026, batteria). Con la gestione dell'energia di ESP-IDF (CONFIG_PM_ENABLE) il
// processore va a 240 MHz solo finche' `blocco_veloce` e' preso, altrimenti a 80 MHz. 80 MHz e non meno: il bus delle
// periferiche resta a 80 MHz, quindi schermo, I2C, microfoni e wifi lavorano come prima.
// Sonno leggero automatico (20/12/2026, batteria: 25% l'ora a riposo il 19/12): quando nessun compito ha da fare il chip dorme
// fino al prossimo risveglio (tickless, sdkconfig.defaults). `blocco_sveglio` lo vieta mentre serve: schermo acceso, voce,
// registrazione, aggiornamento, wifi accesa, Bluetooth collegato o in annuncio. I driver di I2S, SPI e I2C tengono sveglio il chip
// da soli mentre lavorano (blocco APB), il cavo USB con CONFIG_USJ_NO_AUTO_LS_ON_CONNECTION.
// I due blocchi li prende e li lascia solo `veglia` (un compito solo: niente gare).
static esp_pm_lock_handle_t blocco_veloce = NULL, blocco_sveglio = NULL;
static bool veloce_preso = false, sveglio_preso = false;

static void prendi_o_lascia(esp_pm_lock_handle_t b, bool *preso, bool si)
{
    if (!b || si == *preso) return;
    if ((si ? esp_pm_lock_acquire(b) : esp_pm_lock_release(b)) == ESP_OK) *preso = si;
}
static void processore_veloce(bool si) { prendi_o_lascia(blocco_veloce, &veloce_preso, si); }
static void processore_sveglio(bool si) { prendi_o_lascia(blocco_sveglio, &sveglio_preso, si); }

#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
// Dopo ogni sonno leggero, nel compito IDLE: niente che blocchi (esp_pm.h). Conta per la telemetria (con_batteria).
static esp_err_t uscito_dal_sonno(int64_t us, void *arg)
{
    (void)arg;
    static uint64_t tot_us = 0;
    if (us > 0) { tot_us += (uint64_t)us; sonno_s = (uint32_t)(tot_us / 1000000); risvegli++; }
    return ESP_OK;
}
#endif

static void processore_avvia(void)
{
    if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "veloce", &blocco_veloce) != ESP_OK) { blocco_veloce = NULL; return; }
    // Senza il blocco del sonno, niente sonno: meglio la batteria di prima che un orologio che dorme quando non deve.
    if (esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "sveglio", &blocco_sveglio) != ESP_OK) blocco_sveglio = NULL;
    processore_veloce(true);   // presi prima di configurare: con lo schermo acceso non c'e' mai un istante a 80 MHz
    processore_sveglio(true);
    esp_pm_config_t pm = { .max_freq_mhz = 240, .min_freq_mhz = 80, .light_sleep_enable = blocco_sveglio != NULL };
    esp_err_t e = esp_pm_configure(&pm);
    if (e != ESP_OK && pm.light_sleep_enable) {
        ESP_LOGW(TAG, "sonno leggero non attivo: %s", esp_err_to_name(e));
        pm.light_sleep_enable = false;
        e = esp_pm_configure(&pm);
    }
    if (e != ESP_OK) ESP_LOGW(TAG, "processore lento non attivo: %s", esp_err_to_name(e));
#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
    if (e == ESP_OK && pm.light_sleep_enable) {
        esp_pm_sleep_cbs_register_config_t cb = { .exit_cb = uscito_dal_sonno };
        if (esp_pm_light_sleep_register_cbs(&cb) != ESP_OK) ESP_LOGW(TAG, "sonno leggero: conteggio non attivo");
    }
#endif
}

// Veglia: tasto PWR (breve e lungo) e spegnimento dello schermo dopo un po' senza tocchi. BOOT qui non fa piu' niente: non
// riaccende lo schermo (29/11/2026), registra `orecchio` e la fascia "Ti ascolto" accende lo schermo da sola.
static void veglia(void *arg)
{
    (void)arg;
    int32_t ascolto_mostrato = -1;
    uint32_t pwr_lungo_ms = 0;   // quando e' stata vista l'ultima pressione lunga (0 = mai)
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(schermo_spento ? VEGLIA_SPENTO_MS : VEGLIA_PASSO_MS));
        const bool lungo = batteria_tasto_pwr_lungo();
        bool pwr = batteria_tasto_pwr();
        if (lungo) {
            pwr_lungo_ms = adesso_ms() | 1;
            spegni_con_pwr();   // torna solo se lo spegnimento non e' riuscito
        }
        if (pwr && pwr_lungo_ms && adesso_ms() - pwr_lungo_ms < PWR_LUNGO_IGNORA_MS) pwr = false;
        if (pwr && schermo_spento) processore_veloce(true);   // risveglio schermo subito a 240 MHz
        bsp_display_lock(0);
        if (pwr && !schermo_spento) spegni_bloccato();
        // Solo PWR riaccende lo schermo (29/11/2026).
        else if (pwr && schermo_spento) { accendi_bloccato(); vibra(30); }
        // Mentre si scarica un aggiornamento non si spegne da solo (27/11/2026, passo 2): l'avanzamento lo riaccenderebbe a ogni
        // 10% e chi aggiorna guarda. PWR lo spegne lo stesso. Mentre registra nemmeno: la fascia dice da quanto ascolta.
        else if (!schermo_spento && !scarico_in_corso && ascolto_s < 0 && lv_display_get_inactive_time(NULL) > SCHERMO_SPENTO_DOPO_MS) spegni_bloccato();
        // La fascia della registrazione (la scrive solo veglia, vedi continua_registrazione): riaccende lo schermo se serve.
        const int32_t a = ascolto_s;
        if (a >= 0 && a != ascolto_mostrato) {
            if (schermo_spento) accendi_bloccato();
            if (in_emily && VARIANTE_V && emily_modo) lv_label_set_text_fmt(emily_riga, "Ti ascolto... %ld s", (long)a);   // V: va a Vido
            else if (in_emily) lv_label_set_text_fmt(emily_riga, "Registro per Emily... %ld s", (long)a);   // parte solo con Invia
            else lv_label_set_text_fmt(etichetta_messaggio, "Ti ascolto... %ld s\nRilascia BOOT per inviare", (long)a);
            lv_display_trigger_activity(NULL);
        }
        ascolto_mostrato = a;
        // Riserva: se l'evento di fine ridisegno non e' arrivato, la luce si accende lo stesso (vedi accendi_bloccato).
        if (luce_al_ridisegno && !schermo_spento && adesso_ms() - acceso_dal > LUCE_RISERVA_MS) {
            luce_al_ridisegno = false;
            ESP_LOGW(TAG, "pannello: luce accesa dalla riserva, ridisegno non segnalato");
            bsp_display_backlight_on();
        }
        const bool acceso = !schermo_spento;
        bsp_display_unlock();
        // Il processore va veloce con lo schermo acceso e mentre la voce o un aggiornamento lavorano; non mentre si aspetta
        // soltanto la risposta di un messaggio (voce_in_attesa, 19/12/2026: 80 MHz bastano per una domanda ogni tanto).
        // Dal 19/12/2026 lo schermo che si accende non riaccende piu' la wifi (prima dal 02/12/2026): la svegliano solo un
        // messaggio, un tocco che chiede qualcosa al PC (ponte_manda), la schermata Wifi, un aggiornamento e il controllo periodico.
        const bool veloce = acceso || (voce_occupata && !voce_in_attesa) || audio_in_uso || scarico_in_corso || a >= 0;
        processore_veloce(veloce);
        // Sonno leggero (20/12/2026): mai mentre il processore va veloce, la wifi e' accesa, un trasferimento col telefono e'
        // in corso o il firmware nuovo e' ancora in prova. In attesa di una risposta con la wifi spenta si dorme fra una domanda
        // e l'altra. Dal 21/12/2026 il Bluetooth collegato a riposo o in annuncio non lo vieta piu': con modem sleep e cristallo
        // principale acceso nel sonno il controllore lascia il suo blocco fra un appuntamento e l'altro e si risveglia col suo
        // timer (ESP-IDF v5.5, components/bt/controller/esp32c3/bt.c, valido anche per ESP32-S3; STATO.md, 21/12/2026).
        telefono_ritmo(!acceso);
        processore_sveglio(veloce || rete_fase() != RETE_SPENTA || telefono_occupato() || prova_tiene());
    }
}

// Cura della batteria (soglie in cima al file). Una chiamata per lettura della batteria (ritocco), con batt_mv gia' aggiornata.
// La scritta dell'avviso aspetta che la voce, l'aggiornamento o la schermata Wifi lascino libera la riga del messaggio; la
// vibrazione e la riga di stato rossa no.
static void cura_batteria(int p, bool c)
{
    static bool avvisata = false;      // avviso gia' dato in questa discesa
    static bool da_scrivere = false;   // scritta ancora da mostrare
    static int di_fila = 0;            // letture di fila da batteria scarica
    if (c || p >= BATTERIA_RIARMO_PERCENTO) { avvisata = false; da_scrivere = false; }
    else if (p <= BATTERIA_BASSA_PERCENTO && !avvisata) { avvisata = true; da_scrivere = true; vibra(250); }
    if (da_scrivere && !voce_occupata && !scarico_in_corso && !wifi_schermo_aperto()) {
        char riga[48];
        snprintf(riga, sizeof riga, "Batteria al %d%%: mettilo in carica", p);
        messaggio(riga);
        da_scrivere = false;
    }

    const bool scarica = !c && p <= BATTERIA_SPEGNI_PERCENTO && batt_mv <= BATTERIA_SPEGNI_MV_MAX && !batteria_cavo();
    di_fila = (scarica && adesso_ms() >= BATTERIA_SPEGNI_DOPO_MS) ? di_fila + 1 : 0;
    if (di_fila < BATTERIA_SPEGNI_LETTURE || scarico_in_corso) return;
    ESP_LOGW(TAG, "batteria al %d%% (%d mV) per %d letture di fila: mi spengo", p, batt_mv, di_fila);
    messaggio("Batteria scarica, mi spengo");
    vibra(250);
    vTaskDelay(pdMS_TO_TICKS(BATTERIA_SPEGNI_AVVISO_MS));
    // Messo in carica mentre leggeva, o aggiornamento partito: si resta accesi.
    int p2; bool c2;
    di_fila = 0;   // se non si spegne si ricomincia a contare
    if (scarico_in_corso || !batteria_leggi(&p2, &c2) || c2 || batteria_cavo()) { messaggio("Batteria scarica: resto acceso per ora"); return; }
    batteria_spegni();
    vTaskDelay(pdMS_TO_TICKS(1000));   // qui solo se l'AXP2101 non ha tagliato la corrente
    errore_msg("batteria", "Spegnimento non riuscito: mettilo in carica");
}

// Memoria interna (07/12/2026): il Bluetooth chiede circa 24 KB interni e all'avvio non li trovava. Una riga per fase
// dell'avvio e una ogni 30 s con il minimo raggiunto e il margine delle pile, sul cavo, per sapere dove va la memoria.
static bool telefono_tentato;
#define TELEFONO_TENTATIVI 10
static int telefono_tentativi, telefono_prossimo;
// Controllo periodico e Bluetooth a riposo (19/12/2026, ritocco). Solo `ritocco`.
#define CONTROLLO_OGNI_MS            (60u * 60u * 1000u)   // Risparmio: un'ora (In ascolto: RICHIESTE_SPENTO_OGNI_MS, 15 minuti)
#define CONTROLLO_ATTESA_TELEFONO_MS 20000   // quanto aspettare che il telefono si ricolleghi prima di accendere la wifi
#define CONTROLLO_MASSIMO_MS         35000   // senza rete ne' telefono il controllo si arrende presto (risparmio batteria)
#define CONTROLLO_DURATA_MS          20000   // dopo la domanda: le risposte, il "visto" e la telemetria possono ancora partire
#define BT_GRAZIA_VOCE_MS            8000    // 24/12/2026: la voce aspetta il Bluetooth tanto, prima di accendere la wifi (batteria: wifi solo per casi estremi)
#define TELEFONO_RIPOSO_DOPO_MS      30000   // dopo lo spegnimento dello schermo il Bluetooth resta acceso ancora 30 s
static uint32_t controllo_ms, controllo_dal;   // l'ultimo controllo fatto; quello in corso (0 = nessuno)
static bool controllo_mai = true, telefono_visto;

static void memoria_fase(const char *fase)
{
    ESP_LOGI(TAG, "memoria %s: interna libera %u, blocco %u", fase,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

static void memoria_pile(void)
{
    static const char *const nomi[] = {
        "motore", "dialogo", "ritocco", "veglia", "orecchio", "parla", "suona", "seriale",
        "nimble_host", "btController", "wifi", "tiT", "esp_timer", "sys_evt", "taskLVGL", "IDLE0", "IDLE1",
    };
    char riga[320];
    int n = snprintf(riga, sizeof riga, "pile, margine:");
    for (size_t i = 0; i < sizeof nomi / sizeof nomi[0] && n < (int)sizeof riga - 24; i++) {
        TaskHandle_t h = xTaskGetHandle(nomi[i]);
        if (h) n += snprintf(riga + n, sizeof riga - n, " %s %u", nomi[i], (unsigned)uxTaskGetStackHighWaterMark(h));
    }
    ESP_LOGI(TAG, "%s", riga);
    ESP_LOGI(TAG, "memoria: interna libera %u, minimo %u, blocco %u, compiti %u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)uxTaskGetNumberOfTasks());
}

// Ritocco a riposo (20/12/2026, risvegli): a schermo spento, senza voce, wifi, Bluetooth collegato, controllo, aggiornamento e
// passati i 30 s del Bluetooth, il giro si fa ogni RITOCCO_SPENTO_MS invece di 2 s e conta per RITOCCO_SPENTO_GIRI giri (i
// conti a giri, batteria ogni 30 s e tentativi del Bluetooth, restano a tempo). Lo schermo acceso e BOOT lo svegliano subito
// (sveglia_compiti); dopo un risveglio il giro seguente e' di nuovo a 2 s, cosi' vede la voce appena partita.
#define RITOCCO_PASSO_MS   2000
// V dal 24/12/2026: 30 s (wifi mai accesa da sola, niente da controllare piu' spesso). Polso e tasto svegliano subito comunque.
#define RITOCCO_SPENTO_MS  (VARIANTE_V ? 30000 : 10000)
#define RITOCCO_SPENTO_GIRI (RITOCCO_SPENTO_MS / RITOCCO_PASSO_MS)

// Vero se fra il giro di prima (giro - passi) e questo si e' passato un multiplo di n: "giro % n == 0" con passi da piu' di 1.
static bool ogni_giri(int giro, int passi, int n) { return giro == 0 || giro / n != (giro - passi) / n; }

// Ogni 2 secondi la riga di stato (wifi) si aggiorna da sola.
static void ritocco(void *arg)
{
    (void)arg;
    compito_ritocco = xTaskGetCurrentTaskHandle();
    uint32_t giro_prima = adesso_ms();
    bool svegliato = false;
    for (int giro = 0, passi = 1;; giro += passi) {
        {   // Cosa e' rimasto acceso nel giro appena passato (stato letto adesso: l'errore e' di un giro).
            const uint32_t ora = adesso_ms(), d = ora - giro_prima;
            giro_prima = ora;
            if (veloce_preso) veloce_tot_ms += d;
            if (rete_fase() != RETE_SPENTA) wifi_tot_ms += d;
            if (telefono_pronto()) telefono_tot_ms += d;
        }
        if (ogni_giri(giro, passi, LETTURA_BATTERIA_OGNI)) {
            int p; bool c;
            int mv;
            if (batteria_tensione(&mv)) batt_mv = mv;   // prima della percentuale: la cura guarda anche la tensione
            if (batteria_leggi(&p, &c)) {
                batt_percento = p;
                batt_in_carica = c;
                cura_batteria(p, c);
            }
        }
        // A schermo spento la riga di stato non si tocca: la aggiorna accendi_bloccato al risveglio (passo 2).
        if (!schermo_spento) cambiato_dal_cavo();
        // Schermata dell'assistente (29/11/2026): il punto quando serve (punto_da_chiedere) e ogni PUNTO_OGNI_MS a schermo acceso,
        // sbloccato e con la wifi; mai mentre la voce lavora (si riprova al giro dopo). Poi il "visto".
        const uint32_t t = adesso_ms();
        { const uint32_t ad = punto_aggiorna_dal; if (ad && t - ad >= PUNTO_RILEGGI_MS) punto_aggiorna_scaduto(); }   // Aggiornami senza risposta
        { const uint32_t rd = punto_rileggi_dal; if (rd && t - rd >= PUNTO_RILEGGI_MS) { punto_rileggi_dal = 0; stato_voce("Riepilogo non aggiornato: controlla il collegamento", false); } }
        if (sbloccato && memoria_abbinato() && !schermo_spento && punto_mai && !in_linea_rete()) {
            const char *manc = telefono_mancante();
            const char *prob = rete_problema();
            if (manc) punto_non_arrivato(manc);
            else if (rete_fase() == RETE_IN_COLLEGAMENTO) punto_non_arrivato(prob ? prob : "Wifi in collegamento...");
            else if (VARIANTE_V && telefono_abbinato()) punto_non_arrivato("Bluetooth non collegato");
            else if (!rete_attiva()) punto_non_arrivato("Bluetooth non collegato e wifi spenta nelle Impostazioni");
            else punto_non_arrivato("Scollegato: accendi Bluetooth o hotspot (2,4 GHz)");
        }
        const bool in_linea = sbloccato && memoria_abbinato() && in_linea_rete() && !voce_occupata;
        if (in_linea && !schermo_spento && (punto_da_chiedere || t - punto_chiesto_ms >= PUNTO_OGNI_MS)) {
            punto_da_chiedere = false;
            punto_chiesto_ms = t;
            spedisci("{\"t\":\"punto\"}");
            if (!VARIANTE_V) spedisci("{\"t\":\"richieste\"}");   // le approvazioni, allo stesso ritmo (29/11/2026); la V non approva
        }
        // Controllo periodico (19/12/2026, batteria): la wifi non resta piu' accesa ad aspettare. Ogni CONTROLLO_OGNI_MS (Risparmio,
        // un'ora) o RICHIESTE_SPENTO_OGNI_MS (In ascolto, 15 minuti; prima le sole richieste a schermo spento, con la wifi sempre
        // accesa), e una volta dopo l'avvio, chiede punto e richieste: dal telefono se si ricollega entro
        // CONTROLLO_ATTESA_TELEFONO_MS (solo se in questo avvio si e' gia' visto), se no accende la wifi, che poi si rispegne
        // (decisione in fondo al giro). Una richiesta nuova vibra e accende lo schermo come prima (richieste_ricevi).
        if (telefono_pronto()) telefono_visto = true;
        // Solo Bluetooth (24/12/2026): nella V con un telefono abbinato la wifi non si accende da sola (rete_solo_telefono). Il
        // controllo aspetta il telefono e basta; la voce passa in wifi solo col ripiego dichiarato, che finisce con la voce.
        const bool solo_bt = VARIANTE_V && telefono_abbinato();
        rete_solo_telefono(solo_bt);
        if (!voce_occupata) rete_fine_ripiego();
        const uint32_t ogni = consumo == CONSUMO_IN_ASCOLTO ? RICHIESTE_SPENTO_OGNI_MS : CONTROLLO_OGNI_MS;
        if (!controllo_dal && giro >= 3 && sbloccato && memoria_abbinato() && !voce_occupata
            && (controllo_mai || t - controllo_ms >= ogni)) {
            controllo_dal = t | 1;
            controllo_mai = false;
        }
        bool controllo_wifi = in_controllo() && !solo_bt;
        if (controllo_dal) {
            const uint32_t da = t - controllo_dal;
            const bool aspetta_telefono = (telefono_visto || solo_bt) && !telefono_pronto() && da < CONTROLLO_ATTESA_TELEFONO_MS;
            if (!aspetta_telefono && rete_attiva() && !solo_bt) controllo_wifi = true;
            const uint32_t da_wifi = telefono_visto ? CONTROLLO_ATTESA_TELEFONO_MS + 10000u : 10000u;
            const bool wifi_a_vuoto = !aspetta_telefono && (solo_bt || !rete_attiva() || (da >= da_wifi && rete_problema() != NULL));
            if (in_linea_rete() && !voce_occupata) {
                controllo_fino_ms = t + CONTROLLO_DURATA_MS;
                controllo_ms = t;
                controllo_dal = 0;
                punto_chiesto_ms = t;
                spedisci("{\"t\":\"punto\"}");
                if (!VARIANTE_V) spedisci("{\"t\":\"richieste\"}");
            } else if (wifi_a_vuoto || da >= CONTROLLO_MASSIMO_MS || !sbloccato) {
                controllo_ms = t;   // niente rete ne' telefono: si riprova al prossimo intervallo
                controllo_dal = 0;
            }
        }
        punto_visto_controlla(t);
        // Bluetooth col telefono (07/12/2026) dopo l'avvio: app_main ha gia' restituito la sua pila, e un programma nuovo e' gia'
        // stato confermato dal PC (la stretta di mano sicura col PC chiede memoria interna: mai contenderla al primo collegamento).
        // 13/12/2026: con d0341de all'avvio mancavano 12 KB interni e il Bluetooth restava spento fino al riavvio. Prima di ogni
        // tentativo si chiude la connessione sicura col ponte (tiene memoria interna); se si ritira si riprova ogni minuto,
        // fino a TELEFONO_TENTATIVI volte, mai mentre la voce lavora.
        // 24/12/2026: il Bluetooth parte anche col programma in prova (prima aspettava fino a 10 minuti e la voce andava in wifi).
        if (!telefono_tentato && giro >= 2 && giro >= telefono_prossimo && !voce_occupata) {
            ponte_chiudi();
            memoria_fase("prima del Bluetooth");
            const bool ok = telefono_avvia(messaggio);
            memoria_fase("dopo il Bluetooth");
            if (ok || ++telefono_tentativi >= TELEFONO_TENTATIVI) telefono_tentato = true;
            else telefono_prossimo = giro + 30;
        }
        if (ogni_giri(giro, passi, 15)) memoria_pile();
        // Bluetooth solo quando serve (19/12/2026, batteria): annuncio e collegamento col telefono a schermo acceso, durante un
        // messaggio, nel controllo periodico e per TELEFONO_RIPOSO_DOPO_MS dopo lo spegnimento dello schermo; poi a riposo. La
        // pila resta avviata (riavviarla chiede memoria interna che puo' mancare, 13/12/2026). Se uno scambio col telefono e'
        // in corso telefono_riposo rifiuta e si riprova al giro dopo.
        const bool bt_serve = !schermo_spento || voce_occupata || controllo_dal || in_controllo()
                              || t - spento_dal_ms < TELEFONO_RIPOSO_DOPO_MS;
        telefono_riposo(!bt_serve);
        rete_cura();
        // Wifi a riposo (19/12/2026, batteria; misurato il 19/12: accesa il 94% del tempo). Spenta salvo: un aggiornamento, la
        // schermata Wifi, un programma nuovo non ancora confermato, un messaggio vocale (registrazione, invio, ascolto; mentre se
        // ne aspetta soltanto la risposta a schermo spento no: la riaccende ogni domanda, parla), messaggi in coda, uno scambio
        // appena finito (rete_dormi aspetta 3 s e rifiuta durante uno scambio) e il controllo periodico. Lo schermo acceso da
        // solo non la tiene piu' accesa (prima dal 02/12/2026; In ascolto la teneva sempre accesa): un tocco che chiede qualcosa
        // al PC la riaccende (ponte_manda). Col telefono collegato (07/12/2026) i messaggi passano di li'. Wifi spenta dalle
        // Impostazioni (08/12/2026): sempre a riposo, salvo aggiornamento, schermata Wifi e programma in prova.
        // 21/12/2026: il programma in prova tiene la wifi solo per PROVA_WIFI_MS (prova_tiene), non piu' senza limite.
        // Col solo Bluetooth il programma in prova non tiene la wifi: lo conferma la prima risposta del PC via telefono.
        const bool prova = prova_tiene() && !solo_bt;
        const bool tenere = scarico_in_corso || wifi_schermo_aperto() || prova;
        // 24/12/2026: Bluetooth standard. Se il telefono non e' pronto la wifi si accende solo dopo BT_GRAZIA_VOCE_MS di attesa.
        static uint32_t bt_non_pronto_dal = 0;
        if (!voce_occupata || telefono_pronto()) bt_non_pronto_dal = 0;
        else if (!bt_non_pronto_dal) bt_non_pronto_dal = t ? t : 1;
        const bool bt_in_grazia = bt_non_pronto_dal && (uint32_t)(t - bt_non_pronto_dal) < BT_GRAZIA_VOCE_MS && memoria_abbinato();
        const bool voce_vuole_wifi = voce_occupata && !(voce_in_attesa && schermo_spento) && !bt_in_grazia
                                     && (!solo_bt || rete_in_ripiego());
        // Perche' la radio e' accesa, per la barra in alto (21/12/2026). Ultima la causa piu' generica.
        wifi_motivo = scarico_in_corso || wifi_per_aggiorna ? "aggiorna"
                    : wifi_schermo_aperto() ? "reti"
                    : prova ? "prova"
                    : voce_vuole_wifi ? "voce"
                    : controllo_wifi ? "controllo"
                    : !memoria_abbinato() ? "abbinamento"
                    : uxQueueMessagesWaiting(richieste) > 0 ? "messaggio"
                    : rete_attiva() ? "accesa" : "spegne";
        if (!tenere && (telefono_pronto() || !rete_attiva() || (solo_bt && !rete_in_ripiego()))) {
            rete_dormi();
        } else if (!tenere && !voce_vuole_wifi && !controllo_wifi && !punto_aggiorna_dal && !punto_rileggi_dal && ascolto_s < 0 && uxQueueMessagesWaiting(richieste) == 0) {
            rete_dormi();
        } else if (tenere || voce_vuole_wifi || controllo_wifi) {
            rete_sveglia();
        }
        const bool a_riposo = schermo_spento && !voce_occupata && !scarico_in_corso && !controllo_dal && !in_controllo()
                              && !prova && !wifi_schermo_aperto() && !telefono_pronto()
                              && rete_fase() == RETE_SPENTA && t - spento_dal_ms >= TELEFONO_RIPOSO_DOPO_MS;
        if (a_riposo && !svegliato) {
            svegliato = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(RITOCCO_SPENTO_MS)) != 0;
            passi = svegliato ? 1 : RITOCCO_SPENTO_GIRI;
        } else {
            svegliato = false;
            passi = 1;
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(RITOCCO_PASSO_MS));
        }
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "avvio, versione %s", esp_app_get_description()->version);

    gpio_config_t uscita = {
        .pin_bit_mask = 1ULL << MOTORE,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&uscita));
    gpio_set_level(MOTORE, 0);
    xTaskCreate(motore, "motore", 2048, NULL, 5, &compito_motore);

    memoria_fase("inizio");
    memoria_avvia();
    processore_avvia();
    modalita = memoria_modalita();   // prima di disegnare: il tasto mostra quella salvata
    velocita = VARIANTE_V ? 0 : memoria_velocita();   // la V legge sempre a 1x (23/12/2026 sera)
    livello_volume = memoria_volume();   // prima di disegnare e di suonare; un aggiornamento non lo cambia (02/12/2026)
    voce_volume = VOLUME_LIVELLI[livello_volume];
    // Motore, modello ed effort non si riprendono dalla memoria (13/12/2026): all'accensione risponde sempre Claude, con modello
    // ed effort del PC (Opus, effort medio). Una scelta dal menu vale fino al prossimo riavvio.
    for (int m = 0; m < MOTORE_N; m++) modello_scelto[m] = -1;
    effort_scelto = -1;
    motore_scelto = MOTORE_CLAUDE;
    // Dopo ogni aggiornamento del firmware il consumo riparte da Risparmio (02/12/2026 sera, scelta dell'utente), anche se era In ascolto.
    if (memoria_versione_nuova(esp_app_get_description()->version)) memoria_imposta_consumo(CONSUMO_RISPARMIO);
    consumo = VARIANTE_V ? CONSUMO_RISPARMIO : memoria_consumo();   // la V sempre in Risparmio (23/12/2026 sera)
    // Le due copie del punto dell'assistente (circa 13 KB l'una), nella PSRAM. Senza, la schermata resta su "Chiedo al PC...".
    punto = heap_caps_calloc(1, sizeof(punto_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    punto_nuovo = heap_caps_calloc(1, sizeof(punto_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!punto || !punto_nuovo) { free(punto); free(punto_nuovo); punto = punto_nuovo = NULL; }
    rich = heap_caps_calloc(RICHIESTE_MAX, sizeof(richiesta_app_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    telemetria_avvia();   // la coda degli eventi per il PC, nella PSRAM; prima dei compiti che la riempiono
    richieste = xQueueCreate(4, sizeof(richiesta_t));

    // Schermo PRIMA del wifi: la sua memoria per i trasferimenti si prende quando c'e'. Il pacchetto della
    // scheda e' la copia corretta di Waveshare in components\ (vedi components\LEGGIMI.md).
    // Come bsp_display_start() (stessa configurazione del pacchetto), ma col compito di LVGL che dorme fino a LVGL_SONNO_MAX_MS
    // invece di 500 ms quando non ha timer da far girare (a schermo spento, 20/12/2026, risvegli).
    bsp_display_cfg_t schermo_cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size = BSP_LCD_DRAW_BUFF_SIZE,
        .double_buffer = BSP_LCD_DRAW_BUFF_DOUBLE,
        .flags = {
            .buff_dma = true,
            .buff_spiram = false,
        },
    };
    schermo_cfg.lvgl_port_cfg.task_max_sleep_ms = LVGL_SONNO_MAX_MS;
    bsp_display_start_with_config(&schermo_cfg);
    bsp_display_lock(0);
    lv_tick_set_cb(adesso_ms);   // tempo di LVGL da FreeRTOS: scorre anche col contatore del pacchetto fermo (lvgl_lento)
    disegna();
    // La copia di fabbrica parte con luminosita' 0 (bsp/display.h: "The display's backlight is not turned on"):
    // senza questa riga lo schermo resta nero (visto sul vero il 25/11/2026). Come il firmware di fabbrica
    // (show_startup_screen in examples/factory/main/main.cpp): dopo la prima schermata e col blocco preso.
    bsp_display_backlight_on();
    bsp_display_unlock();
    memoria_fase("dopo lo schermo");
    batteria_avvia();   // dopo lo schermo: il bus I2C e' gia' preparato dal pacchetto della scheda (touch)

    // NIENTE microfoni all'avvio (25/11/2026): con voce_avvia() qui, fw 3371fd9 non arrivava a parlare col PC e
    // l'orologio tornava alla versione precedente (vedi LEZIONI). Si preparano alla prima pressione di BOOT, e se
    // falliscono lo schermo dice il passo e il motivo (voce_errore).

    seriale_avvia(cambiato_dal_cavo);
    memoria_fase("prima della wifi");
    rete_avvia();
    rete_avviso_ripiego(ripiego_wifi);
    memoria_fase("dopo la wifi");
    xTaskCreate(dialogo, "dialogo", 8192, NULL, 5, NULL);
    xTaskCreate(ritocco, "ritocco", 4096, NULL, 2, NULL);   // 4096 dal 29/11/2026: cura della batteria e richiesta_t da 160

    gpio_config_t boot = {
        .pin_bit_mask = 1ULL << TASTO_BOOT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&boot);
    xTaskCreate(veglia, "veglia", 3072, NULL, 3, NULL);
    // Voce: priorita' come il dialogo; pila larga per cJSON e la busta (le memorie grandi sono nella PSRAM).
    // 25/11/2026, prova sul vero: BOOT non faceva niente (nemmeno la vibrazione) mentre lo stesso tasto riaccendeva
    // lo schermo: il compito non era partito. La pila sta nella memoria interna, che qui e' scarsa (vedi LEZIONI,
    // esp-aes): si controlla l'esito, si riprova con una pila piu' piccola e, se non c'e' posto, lo si dice a schermo
    // con la memoria interna libera, invece di restare muti.
    size_t interna = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t blocco = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    ESP_LOGI(TAG, "voce: memoria interna libera %u, blocco piu' grande %u", (unsigned)interna, (unsigned)blocco);
    // `orecchio` (28/11/2026) prima di `parla`: e' quello che deve esserci sempre. Priorita' 6, sopra dialogo e voce, come il
    // registratore di prima: legge i microfoni ogni 11 ms circa.
    if (xTaskCreate(orecchio, "orecchio", PILA_ORECCHIO, NULL, 6, &compito_orecchio) != pdPASS) {
        compito_orecchio = NULL;
        ESP_LOGE(TAG, "voce: compito orecchio non creato");
        errore_msg("avvio", "Voce non disponibile: memoria interna piena (orecchio)");
    } else boot_interruzione_avvia();
    if (xTaskCreate(parla, "parla", 8192, NULL, 5, NULL) != pdPASS
        && xTaskCreate(parla, "parla", 6144, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "voce: compito non creato");
        static char avviso[96];
        snprintf(avviso, sizeof avviso, "Voce non disponibile: memoria interna piena\n(libera %u, blocco %u)", (unsigned)interna, (unsigned)blocco);
        errore_msg("avvio", avviso);
    }

    // Il Bluetooth col telefono parte da ritocco, qualche secondo dopo (vedi li').
    memoria_fase("fine avvio");

    vibra(200); // segno di vita all'accensione

    // Programma appena arrivato via wifi: si prova subito a parlare col PC. Se risponde resta questo,
    // altrimenti al prossimo riavvio (PWR) torna il precedente.
    if (aggiorna_in_prova()) {
        messaggio("Programma nuovo: controllo che parli col PC...");
        spedisci("{\"t\":\"stato\"}");
    } else if (memoria_abbinato()) {
        // Sblocco del giorno (28/11/2026): dopo un riavvio lo schermo si crede bloccato; "stato" chiede al PC com'e' davvero.
        spedisci("{\"t\":\"stato\"}");
    }
}
