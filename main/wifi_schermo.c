// Dal 28/11/2026 la schermata si apre sulle reti GIA' SALVATE (richiesta: "mi fa cercare altre anziche' usare quelle gia'
// salvate, dovrebbero esserci entrambe le opzioni"): nome e ultimo esito in parole, un tocco la prova subito e dice com'e'
// andata; "Cerca nuove" porta alla scansione. Il giro della wifi si ferma (pausa) solo per la scansione e la password.
// Schermata Wifi (27/11/2026): aggiungere una rete dallo schermo, senza cavo (prima si poteva solo dalla seriale, e fuori
// casa l'orologio restava con "nessun wifi"). Si apre col tasto "Wifi" in alto a destra (main.c), mai durante la voce o
// lo scaricamento di un aggiornamento. Scansione, elenco per segnale, password con una tastiera nostra (29/11/2026, al posto
// di quella di LVGL: 10-12 tasti per riga erano larghi 30 px, 2,5 mm sullo schermo vero; qui 7 colonne e sei righe, tasti di
// circa 52 x 62 px, a tutto schermo mentre si scrive); la password si vede mentre si scrive. Salva prova per prima la rete
// nuova e dice com'e' andata.
// Tutto qui gira nel compito di LVGL col blocco preso: le callback dei tocchi e un timer di LVGL, che legge le variabili
// scritte dal gestore degli eventi wifi in rete.c. I tocchi segnano solo cosa fare (richiesta) e lo fa il timer: cosi' un
// oggetto non si cancella dentro il suo stesso evento.
// La password non va mai nel registro ne' altrove: dal campo passa in un buffer, va in memoria (NVS), e buffer e campo si
// azzerano; anche annullando. Le reti gia' salvate si mostrano solo per nome. Gli oggetti si creano all'apertura e si
// cancellano alla chiusura (la memoria interna serve all'HTTPS); i dati stanno nella PSRAM.

#include "wifi_schermo.h"
#include "rete.h"
#include "memoria.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "lvgl.h"

#define MAX_ELENCO          12      // reti in elenco, le piu' forti
#define PASSO_MS            100     // giro del timer
#define SCANSIONE_MAX_MS    15000   // una scansione di tutti i canali dura 2-4 s
#define ESITO_MAX_MS        30000   // il rifiuto di una rete arriva di solito entro 10 s
#define RIPROVA_SCANSIONE_MS 500    // fermato il giro, il driver puo' rifiutare la scansione per un attimo
#define TENTATIVI_SCANSIONE 8
#define PASSWORD_MIN        8       // WPA: da 8 a 64 caratteri
#define PASSWORD_MAX        64
// Palette nero caldo e oro (16/12/2026, allineata allo stile dell'app 190).
#define COLORE_SFONDO  0x0F0F0F
#define COLORE_TASTO   0x1E1E1D
#define COLORE_RIGA    0x161616
#define COLORE_BORDO   0x33312B
#define COLORE_TESTO   0xF3EEE3
#define COLORE_TENUE   0xA9A395
#define COLORE_ORO     0xE8C84A
#define COLORE_VERDE   0x5BBF8E
#define COLORE_PREMUTO 0x3A3526
// Prima di provare una salvata si stacca il collegamento in corso e si aspetta che l'evento del distacco sia passato:
// altrimenti il rifiuto della rete di prima verrebbe preso per quello della rete scelta. Assoluto: l'evento arriva in
// pochi ms; cautela nostra.
#define STACCO_MS           600
#define AGGIORNA_SALVATE_MS 1000   // l'elenco delle salvate si ridisegna solo se un esito e' cambiato

typedef enum { AZ_NIENTE, AZ_CERCA, AZ_CHIUDI, AZ_RETE, AZ_SALVA, AZ_ANNULLA, AZ_RIPROVA, AZ_ELENCO, AZ_SOSTITUISCI, AZ_SALVATA, AZ_PASSWORD } azione_t;
typedef enum { SC_FERMA, SC_DA_AVVIARE, SC_IN_CORSO } scansione_t;
typedef enum { ESITO_IN_CORSO, ESITO_OK, ESITO_NO } esito_t;

// Tastiera della password (29/11/2026): la pagina in uso sta in `mappa` e `ctrl` (nella PSRAM, dentro dati_t), nel formato di
// lv_buttonmatrix_set_map e lv_buttonmatrix_set_ctrl_map. La pagina piu' piena ha 34 tasti e 5 a capo: i limiti sono quelli
// della pagina piu' grande con un po' di margine, e il costruttore (pagina) non scrive mai oltre.
#define TASTI_MAX    40
#define TASTI_MAPPA  48   // i tasti, gli a capo e la stringa vuota che chiude la mappa

typedef struct {
    rete_vista_t trovate[MAX_ELENCO];
    int n_trovate;
    char salvate[MAX_RETI][33];   // solo i nomi
    int n_salvate;
    char scelta[33];
    bool scelta_aperta;
    char segreto[PASSWORD_MAX + 1];
    rete_salvata_t vs[MAX_RETI];   // l'elenco mostrato delle salvate, con l'esito
    int n_vs;
    bool in_salvate;               // la vista aperta e' quella delle salvate
    bool da_salvate;               // la rete scelta viene dalle salvate: "Elenco" torna li'
    bool stacco;                   // in attesa del distacco prima di provare la salvata scelta
    uint32_t salvate_ms;
    const char *mappa[TASTI_MAPPA];
    lv_buttonmatrix_ctrl_t ctrl[TASTI_MAX];
} dati_t;

static dati_t *d = NULL;
static lv_obj_t *fondo = NULL, *etichetta = NULL, *elenco = NULL, *campo = NULL, *tastiera = NULL;
static lv_timer_t *timer = NULL;
static volatile bool aperta = false;
static volatile azione_t richiesta = AZ_NIENTE;   // la scrivono i tocchi e wifi_schermo_chiudi_presto (compito orecchio)
static int indice = 0;
static scansione_t scansione = SC_FERMA;
static int tentativi = 0;
static uint32_t dal_ms = 0;
static bool attendo_esito = false;

static uint32_t adesso_ms(void) { return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS); }

bool wifi_schermo_aperto(void) { return aperta; }

// ---- pezzi dello schermo -----------------------------------------------------------------------------

#define DATO(az, i) ((void *)(intptr_t)((int)(az) | ((int)(i) << 8)))

static void tocco(lv_event_t *e)
{
    intptr_t v = (intptr_t)lv_event_get_user_data(e);
    richiesta = (azione_t)(v & 0xFF);
    indice = (int)(v >> 8);
}

// ---- la tastiera della password (29/11/2026) -------------------------------------------------------------------
// Una lv_buttonmatrix con le nostre pagine: sette colonne (con la larghezza di 386 px sono tasti da circa 52 px; il giro
// di prima ne aveva 10-12 per riga) e sei righe (circa 62 px). Le pagine sono tabelle fisse nella flash; la pagina in uso si
// compone in dati_t (PSRAM) con pagina(), da un'unica tabella, cosi' i tasti e le loro larghezze non possono andare fuori passo.
// Tutti i tasti della tabella: lettere, cifre e i 32 simboli stampabili dell'ASCII (le password WPA sono ASCII), piu' lo spazio.
// Il tocco si conferma al rilascio (CLICK_TRIG): il dito che scivola via da un tasto non scrive niente; il cancella e' a tocco
// e si ripete tenendolo premuto. Annulla e Salva stanno nell'ultima riga di ogni pagina e valgono come i tasti di prima.
#define TAST_L       386   // larghezza della tastiera (410 meno i bordi arrotondati dello schermo)
#define TAST_H       396   // sei righe da circa 62 px e cinque spazi da 4 px
#define TAST_FONDO   12    // distanza dal bordo in basso
#define TAST_SPAZIO  4

#define T_ABC     "ABC"
#define T_MIN     "abc"
#define T_NUM     "1#"
#define T_ALTRI   "#+="
#define T_SPAZIO  "spazio"
#define T_CANC    LV_SYMBOL_BACKSPACE
#define T_SALVA   "Salva"
#define T_ANNULLA "Annulla"

typedef struct { const char *t; uint8_t w; uint8_t controllo; } tasto_t;   // w: larghezza in colonne, 0 = a capo
#define TK(x)      { x, 1, 0 }
#define TCT(x, w)  { x, w, 1 }
#define TSP(w)     { T_SPAZIO, w, 0 }
#define TNL        { "\n", 0, 0 }
#define TFINE      { NULL, 0, 0 }
#define TRIGA_AZIONI TNL, TCT(T_ANNULLA, 3), TCT(T_SALVA, 4), TFINE

static const tasto_t PAG_MIN[] = {
    TK("a"), TK("b"), TK("c"), TK("d"), TK("e"), TK("f"), TK("g"), TNL,
    TK("h"), TK("i"), TK("j"), TK("k"), TK("l"), TK("m"), TK("n"), TNL,
    TK("o"), TK("p"), TK("q"), TK("r"), TK("s"), TK("t"), TK("u"), TNL,
    TK("v"), TK("w"), TK("x"), TK("y"), TK("z"), TCT(T_CANC, 2), TNL,
    TCT(T_ABC, 2), TCT(T_NUM, 2), TSP(3),
    TRIGA_AZIONI
};
static const tasto_t PAG_MAI[] = {
    TK("A"), TK("B"), TK("C"), TK("D"), TK("E"), TK("F"), TK("G"), TNL,
    TK("H"), TK("I"), TK("J"), TK("K"), TK("L"), TK("M"), TK("N"), TNL,
    TK("O"), TK("P"), TK("Q"), TK("R"), TK("S"), TK("T"), TK("U"), TNL,
    TK("V"), TK("W"), TK("X"), TK("Y"), TK("Z"), TCT(T_CANC, 2), TNL,
    TCT(T_MIN, 2), TCT(T_NUM, 2), TSP(3),
    TRIGA_AZIONI
};
static const tasto_t PAG_NUM[] = {
    TK("1"), TK("2"), TK("3"), TK("4"), TK("5"), TK("6"), TK("7"), TNL,
    TK("8"), TK("9"), TK("0"), TK("@"), TK("#"), TK("$"), TK("%"), TNL,
    TK("&"), TK("*"), TK("-"), TK("_"), TK("+"), TK("="), TK("/"), TNL,
    TK("("), TK(")"), TK("!"), TK("?"), TK("."), TK(","), TK(":"), TNL,
    TCT(T_MIN, 2), TCT(T_ALTRI, 2), TSP(2), TCT(T_CANC, 1),
    TRIGA_AZIONI
};
static const tasto_t PAG_ALTRI[] = {
    TK("\""), TK("'"), TK(";"), TK("<"), TK(">"), TK("["), TK("]"), TNL,
    TK("\\"), TK("^"), TK("`"), TK("{"), TK("|"), TK("}"), TK("~"), TNL,
    TK("1"), TK("2"), TK("3"), TK("4"), TK("5"), TK("6"), TK("7"), TNL,
    TK("8"), TK("9"), TK("0"), TK("-"), TK("_"), TK("."), TK(","), TNL,
    TCT(T_MIN, 2), TCT(T_NUM, 2), TSP(2), TCT(T_CANC, 1),
    TRIGA_AZIONI
};
enum { PAGINA_MIN, PAGINA_MAI, PAGINA_NUM, PAGINA_ALTRI };
static const tasto_t *const PAGINE[] = { PAG_MIN, PAG_MAI, PAG_NUM, PAG_ALTRI };

// Compone la pagina `p` in dati_t e la dice alla tastiera. Mappa e tasti nascono dallo stesso ciclo: il loro numero e' uguale per
// costruzione (lv_buttonmatrix_set_ctrl_map copia tanti elementi quanti sono i tasti). Col blocco di LVGL preso.
static void pagina(int p)
{
    if (!tastiera || !d || p < 0 || p >= (int)(sizeof PAGINE / sizeof PAGINE[0])) return;
    int nm = 0, nc = 0;
    for (const tasto_t *k = PAGINE[p]; k->t; k++) {
        if (nm >= TASTI_MAPPA - 1 || nc >= TASTI_MAX) break;   // un posto resta per la stringa vuota che chiude la mappa
        d->mappa[nm++] = k->t;
        if (k->w == 0) continue;   // a capo: nella mappa, non fra i tasti
        uint32_t f = k->w;
        if (k->controllo) f |= LV_BUTTONMATRIX_CTRL_CHECKED;   // i tasti di servizio in un altro colore
        if (strcmp(k->t, T_CANC) != 0) f |= LV_BUTTONMATRIX_CTRL_CLICK_TRIG | LV_BUTTONMATRIX_CTRL_NO_REPEAT;
        d->ctrl[nc++] = (lv_buttonmatrix_ctrl_t)f;
    }
    d->mappa[nm] = "";
    lv_buttonmatrix_set_map(tastiera, d->mappa);
    lv_buttonmatrix_set_ctrl_map(tastiera, d->ctrl);
}

// Un tasto premuto (callback di LVGL, blocco gia' preso). I tasti di servizio non scrivono: cambiano pagina, cancellano, oppure
// segnano Salva o Annulla, che fa il timer (un oggetto non si cancella dentro il suo stesso evento).
static void tocco_tasto(lv_event_t *e)
{
    (void)e;
    if (!tastiera || !campo) return;
    const char *t = lv_buttonmatrix_get_button_text(tastiera, lv_buttonmatrix_get_selected_button(tastiera));
    if (!t) return;
    if (strcmp(t, T_SALVA) == 0) richiesta = AZ_SALVA;
    else if (strcmp(t, T_ANNULLA) == 0) richiesta = AZ_ANNULLA;
    else if (strcmp(t, T_ABC) == 0) pagina(PAGINA_MAI);
    else if (strcmp(t, T_MIN) == 0) pagina(PAGINA_MIN);
    else if (strcmp(t, T_NUM) == 0) pagina(PAGINA_NUM);
    else if (strcmp(t, T_ALTRI) == 0) pagina(PAGINA_ALTRI);
    else if (strcmp(t, T_CANC) == 0) lv_textarea_delete_char(campo);
    else if (strcmp(t, T_SPAZIO) == 0) lv_textarea_add_text(campo, " ");
    else lv_textarea_add_text(campo, t);
}

static void tasto(const char *testo, azione_t az, lv_align_t dove, int x, int y, int w, int h)
{
    lv_obj_t *b = lv_button_create(fondo);
    lv_obj_set_size(b, w, h);
    lv_obj_align(b, dove, x, y);
    lv_obj_set_style_radius(b, h / 2, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(COLORE_TASTO), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(COLORE_BORDO), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, tocco, LV_EVENT_CLICKED, DATO(az, 0));
    lv_obj_t *s = lv_label_create(b);
    lv_label_set_text(s, testo);
    lv_obj_set_style_text_font(s, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s, lv_color_hex(COLORE_TESTO), 0);
    lv_obj_center(s);
}

static lv_obj_t *scritta(int y, const lv_font_t *f)
{
    lv_obj_t *l = lv_label_create(fondo);
    lv_obj_set_width(l, 390);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    lv_label_set_text(l, "");
    return l;
}

static lv_obj_t *nuovo_elenco(int y, int h)
{
    lv_obj_t *l = lv_list_create(fondo);
    lv_obj_set_size(l, 390, h);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    lv_obj_set_style_bg_color(l, lv_color_hex(COLORE_SFONDO), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(l, 0, 0);
    lv_obj_set_style_pad_row(l, 8, 0);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_24, 0);
    return l;
}

static void riga(const char *testo, azione_t az, int i)
{
    lv_obj_t *b = lv_list_add_button(elenco, NULL, testo);
    lv_obj_set_height(b, 64);
    lv_obj_set_style_bg_color(b, lv_color_hex(COLORE_RIGA), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x262522), 0);
    lv_obj_set_style_text_color(b, lv_color_hex(COLORE_TESTO), 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_add_event_cb(b, tocco, LV_EVENT_CLICKED, DATO(az, i));
}

// Il testo del campo si azzera nel buffer dell'etichetta di LVGL prima di svuotarlo: non resta nella memoria liberata.
static void svuota_campo(void)
{
    if (!campo) return;
    char *t = (char *)lv_label_get_text(lv_textarea_get_label(campo));
    if (t) memset(t, 0, strlen(t));
    lv_textarea_set_text(campo, "");
    campo = NULL;
}

static void cancella_segreto(void)
{
    if (d) memset(d->segreto, 0, sizeof d->segreto);
}

static void nuova_vista(void)
{
    svuota_campo();
    lv_obj_clean(fondo);
    etichetta = elenco = tastiera = NULL;   // lv_obj_clean ha cancellato anche la tastiera, se c'era
    if (d) d->in_salvate = false;
}


// ---- viste ---------------------------------------------------------------------------------------------

static void vista_elenco(bool cerca);

static void mostra_trovate(void)
{
    if (!elenco) return;
    lv_obj_clean(elenco);
    for (int i = 0; i < d->n_trovate; i++) {
        char testo[64];
        snprintf(testo, sizeof testo, "%s%s", d->trovate[i].ssid, d->trovate[i].aperta ? "  (aperta)" : "");
        riga(testo, AZ_RETE, i);
    }
}

// L'esito di una salvata in parole, per la seconda riga.
static void esito_in_parole(const rete_salvata_t *r, char *dst, size_t cap)
{
    if (r->collegata) { snprintf(dst, cap, "collegata adesso"); return; }
    if (r->esito < 0) { snprintf(dst, cap, "non ancora provata"); return; }
    if (r->esito == 0) { snprintf(dst, cap, "si e' collegata"); return; }
    const char *m = rete_motivo_parole(r->esito);
    if (m) snprintf(dst, cap, "%s", m);
    else snprintf(dst, cap, "codice %d", r->esito);
}

// Una riga delle salvate: il nome grande, sotto l'esito in piccolo. Bottone dell'elenco senza testo, con due etichette in colonna.
static void riga_salvata(int i)
{
    lv_obj_t *b = lv_list_add_button(elenco, NULL, NULL);
    lv_obj_set_height(b, 84);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_color(b, lv_color_hex(COLORE_RIGA), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x262522), 0);
    lv_obj_set_style_text_color(b, lv_color_hex(COLORE_TESTO), 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_add_event_cb(b, tocco, LV_EVENT_CLICKED, DATO(AZ_SALVATA, i));
    lv_obj_t *nome = lv_label_create(b);
    lv_obj_set_width(nome, LV_PCT(100));
    lv_label_set_long_mode(nome, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(nome, d->vs[i].ssid);
    char parole[64];
    esito_in_parole(&d->vs[i], parole, sizeof parole);
    lv_obj_t *e = lv_label_create(b);
    lv_obj_set_width(e, LV_PCT(100));
    lv_label_set_long_mode(e, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(e, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(e, lv_color_hex(d->vs[i].collegata ? COLORE_VERDE : COLORE_TENUE), 0);
    lv_label_set_text(e, parole);
}

static void mostra_salvate(void)
{
    if (!elenco) return;
    lv_obj_clean(elenco);
    d->n_vs = rete_salvate(d->vs, MAX_RETI);
    for (int i = 0; i < d->n_vs; i++) riga_salvata(i);
    d->salvate_ms = adesso_ms();
}

// Ridisegna l'elenco solo se un esito e' cambiato (ridisegnare sempre farebbe perdere un tocco in corso).
static void ritocca_salvate(void)
{
    if (!d->in_salvate || adesso_ms() - d->salvate_ms < AGGIORNA_SALVATE_MS) return;
    d->salvate_ms = adesso_ms();
    rete_salvata_t ora[MAX_RETI];
    int n = rete_salvate(ora, MAX_RETI);
    bool cambiato = n != d->n_vs;
    for (int i = 0; i < n && !cambiato; i++) {
        cambiato = ora[i].esito != d->vs[i].esito || ora[i].collegata != d->vs[i].collegata || strcmp(ora[i].ssid, d->vs[i].ssid) != 0;
    }
    if (cambiato) mostra_salvate();
}

// La prima vista: le reti salvate (senza reti salvate si va dritti alla scansione). La wifi non si ferma.
static void vista_salvate(void)
{
    if (rete_salvate(d->vs, MAX_RETI) == 0) { rete_pausa(true); vista_elenco(true); return; }
    rete_pausa(false);   // tornando da password o esito: il giro fra le salvate riparte (fermo solo per cercare o scrivere)
    nuova_vista();
    lv_obj_t *titolo = scritta(8, &lv_font_montserrat_24);
    lv_label_set_text(titolo, "Wifi");
    etichetta = scritta(40, &lv_font_montserrat_16);
    lv_obj_set_style_text_color(etichetta, lv_color_hex(COLORE_TENUE), 0);
    lv_label_set_text(etichetta, "Reti salvate: tocca per collegarti");
    elenco = nuovo_elenco(66, 340);
    d->in_salvate = true;
    mostra_salvate();
    tasto("Cerca nuove", AZ_CERCA, LV_ALIGN_BOTTOM_LEFT, 15, -14, 180, 60);
    tasto("Indietro", AZ_CHIUDI, LV_ALIGN_BOTTOM_RIGHT, -15, -14, 180, 60);
}

static void vista_elenco(bool cerca)
{
    nuova_vista();
    lv_obj_t *titolo = scritta(8, &lv_font_montserrat_24);
    lv_label_set_text(titolo, "Wifi");
    etichetta = scritta(40, &lv_font_montserrat_16);
    lv_obj_set_style_text_color(etichetta, lv_color_hex(COLORE_TENUE), 0);
    elenco = nuovo_elenco(66, 340);
    tasto("Cerca", AZ_CERCA, LV_ALIGN_BOTTOM_LEFT, 15, -14, 180, 60);
    tasto("Indietro", AZ_CHIUDI, LV_ALIGN_BOTTOM_RIGHT, -15, -14, 180, 60);
    if (cerca) {
        d->n_trovate = 0;
        scansione = SC_DA_AVVIARE;
        tentativi = 0;
        dal_ms = adesso_ms() - RIPROVA_SCANSIONE_MS;   // il primo tentativo subito
        lv_label_set_text(etichetta, "Cerco le reti...");
    } else {
        mostra_trovate();
        lv_label_set_text_fmt(etichetta, "%d reti: tocca quella da aggiungere", d->n_trovate);
    }
}

static void vista_password(const char *avviso)
{
    nuova_vista();
    // Tutto lo schermo per scrivere (29/11/2026): una riga col nome della rete, il campo con la password in chiaro (si controlla
    // mentre si scrive) e sotto la tastiera, che prende il resto. Salva e Annulla sono nell'ultima riga della tastiera.
    etichetta = scritta(4, &lv_font_montserrat_18);
    lv_label_set_long_mode(etichetta, LV_LABEL_LONG_MODE_DOTS);   // una riga sola: un nome lungo finisce in puntini
    lv_obj_set_height(etichetta, 24);
    if (avviso) lv_label_set_text(etichetta, avviso);
    else lv_label_set_text_fmt(etichetta, "Password di %s", d->scelta);
    campo = lv_textarea_create(fondo);
    lv_obj_set_size(campo, TAST_L, 56);
    lv_obj_align(campo, LV_ALIGN_TOP_MID, 0, 34);
    lv_textarea_set_one_line(campo, true);
    lv_textarea_set_password_mode(campo, false);   // visibile mentre si scrive: si controlla cio' che si e' toccato
    lv_textarea_set_max_length(campo, PASSWORD_MAX);
    lv_obj_set_style_text_font(campo, &lv_font_montserrat_24, 0);
    lv_obj_set_style_bg_color(campo, lv_color_hex(COLORE_RIGA), 0);
    lv_obj_set_style_bg_opa(campo, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(campo, lv_color_hex(COLORE_ORO), 0);
    lv_obj_set_style_text_color(campo, lv_color_hex(COLORE_TESTO), 0);
    lv_obj_add_state(campo, LV_STATE_FOCUSED);   // si vede il cursore
    // La tastiera: dimensioni e stili a mano (la matrice di tasti di LVGL e' quella della tastiera di LVGL, ma senza i suoi
    // tasti da 30 px). Le pagine vengono da pagina(). Oggetti di LVGL nella PSRAM; nessuna memoria interna in piu'.
    tastiera = lv_buttonmatrix_create(fondo);
    lv_obj_set_size(tastiera, TAST_L, TAST_H);
    lv_obj_align(tastiera, LV_ALIGN_BOTTOM_MID, 0, -TAST_FONDO);
    lv_obj_remove_flag(tastiera, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(tastiera, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(tastiera, 0, 0);
    lv_obj_set_style_pad_all(tastiera, 0, 0);
    lv_obj_set_style_pad_row(tastiera, TAST_SPAZIO, 0);
    lv_obj_set_style_pad_column(tastiera, TAST_SPAZIO, 0);
    lv_obj_set_style_bg_color(tastiera, lv_color_hex(COLORE_RIGA), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(tastiera, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_border_width(tastiera, 0, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(tastiera, 0, LV_PART_ITEMS);
    lv_obj_set_style_radius(tastiera, 12, LV_PART_ITEMS);
    lv_obj_set_style_text_color(tastiera, lv_color_hex(COLORE_TESTO), LV_PART_ITEMS);
    lv_obj_set_style_text_font(tastiera, &lv_font_montserrat_24, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(tastiera, lv_color_hex(COLORE_TASTO), LV_PART_ITEMS | LV_STATE_CHECKED);   // tasti di servizio
    lv_obj_set_style_text_color(tastiera, lv_color_hex(COLORE_ORO), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(tastiera, lv_color_hex(COLORE_PREMUTO), LV_PART_ITEMS | LV_STATE_PRESSED);
    pagina(PAGINA_MIN);
    lv_obj_add_event_cb(tastiera, tocco_tasto, LV_EVENT_VALUE_CHANGED, NULL);
}

static void vista_piena(void)
{
    nuova_vista();
    etichetta = scritta(8, &lv_font_montserrat_18);
    lv_label_set_text_fmt(etichetta, "Spazi pieni (%d reti salvate).\nTocca quella da sostituire con %s", MAX_RETI, d->scelta);
    elenco = nuovo_elenco(84, 320);
    for (int i = 0; i < d->n_salvate; i++) riga(d->salvate[i], AZ_SOSTITUISCI, i);
    tasto("Annulla", AZ_ANNULLA, LV_ALIGN_BOTTOM_MID, 0, -14, 220, 60);
}

static void vista_esito(esito_t e, const char *testo)
{
    nuova_vista();
    etichetta = scritta(150, &lv_font_montserrat_24);
    lv_label_set_text(etichetta, testo);
    if (e == ESITO_IN_CORSO) tasto("Indietro", AZ_CHIUDI, LV_ALIGN_BOTTOM_MID, 0, -14, 220, 60);
    else if (e == ESITO_OK) tasto("Fine", AZ_CHIUDI, LV_ALIGN_BOTTOM_MID, 0, -14, 220, 60);
    else if (d->scelta_aperta) {   // rete aperta: niente da correggere, si riparte dall'elenco
        tasto("Elenco", AZ_ELENCO, LV_ALIGN_BOTTOM_LEFT, 15, -14, 180, 60);
        tasto("Indietro", AZ_CHIUDI, LV_ALIGN_BOTTOM_RIGHT, -15, -14, 180, 60);
    } else {
        // 02/12/2026 ("e' scomodissimo che mi richieda la password ogni volta anziche' ricordarla"): Riprova usa la password
        // salvata; per cambiarla c'e' Password.
        tasto("Riprova", AZ_RIPROVA, LV_ALIGN_BOTTOM_LEFT, 10, -14, 124, 60);
        tasto("Password", AZ_PASSWORD, LV_ALIGN_BOTTOM_MID, 0, -14, 124, 60);
        tasto("Elenco", AZ_ELENCO, LV_ALIGN_BOTTOM_RIGHT, -10, -14, 124, 60);
    }
}

// ---- salvataggio ----------------------------------------------------------------------------------------

// Nomi delle reti salvate in d->salvate; le password lette insieme si azzerano subito.
static int leggi_salvate(void)
{
    rete_t r[MAX_RETI];
    int n = memoria_reti(r);
    for (int i = 0; i < n; i++) memcpy(d->salvate[i], r[i].ssid, sizeof d->salvate[i]);
    memset(r, 0, sizeof r);
    d->n_salvate = n;
    return n;
}

// La salvata scelta: si stacca la wifi (pausa) e la si prova dopo STACCO_MS, dal giro del timer (passo).
static void scegli_salvata(int i)
{
    if (i < 0 || i >= d->n_vs) return;
    memcpy(d->scelta, d->vs[i].ssid, sizeof d->scelta);
    d->scelta_aperta = false;
    d->da_salvate = true;
    rete_pausa(true);
    d->stacco = true;
    dal_ms = adesso_ms();
    char testo[96];
    snprintf(testo, sizeof testo, "Provo %s...", d->scelta);
    vista_esito(ESITO_IN_CORSO, testo);
}

// La rete scelta (d->scelta) e' gia' salvata? Allora si prova con la sua password, senza chiederla (02/12/2026). true se e'
// partita la prova.
static bool prova_se_salvata(void)
{
    d->n_vs = rete_salvate(d->vs, MAX_RETI);
    for (int i = 0; i < d->n_vs; i++) {
        if (strcmp(d->vs[i].ssid, d->scelta) != 0) continue;
        const bool da = d->da_salvate;
        scegli_salvata(i);
        d->da_salvate = da;   // "Elenco" torna dove si era
        return true;
    }
    return false;
}

static void prova(void)
{
    cancella_segreto();
    rete_ricarica_prima(d->scelta);
    attendo_esito = true;
    dal_ms = adesso_ms();
    char testo[96];
    snprintf(testo, sizeof testo, "Provo %s...", d->scelta);
    vista_esito(ESITO_IN_CORSO, testo);
}

static void registra(void)
{
    if (memoria_aggiungi_rete(d->scelta, d->segreto)) { prova(); return; }
    int n = leggi_salvate();
    bool gia = false;
    for (int i = 0; i < n; i++) if (strcmp(d->salvate[i], d->scelta) == 0) gia = true;
    if (n >= MAX_RETI && !gia) { vista_piena(); return; }   // la password resta nel buffer finche' non si sceglie
    cancella_segreto();
    vista_esito(ESITO_NO, "Rete non salvata: memoria dell'orologio non scrivibile");
}

static void salva(void)
{
    if (!d->scelta_aperta) {
        if (!campo) return;
        const char *t = lv_textarea_get_text(campo);
        size_t n = t ? strlen(t) : 0;
        if (n < PASSWORD_MIN || n > PASSWORD_MAX) {
            lv_label_set_text(etichetta, "Servono almeno 8 caratteri");   // una riga sola: l'etichetta ha l'altezza di una riga
            return;
        }
        memcpy(d->segreto, t, n);
        d->segreto[n] = 0;
    } else {
        d->segreto[0] = 0;
    }
    svuota_campo();
    registra();
}

// ---- giro del timer ---------------------------------------------------------------------------------------

static void segui_scansione(void)
{
    uint32_t ora = adesso_ms();
    if (scansione == SC_DA_AVVIARE) {
        if (ora - dal_ms < RIPROVA_SCANSIONE_MS) return;
        dal_ms = ora;
        if (rete_scansiona()) { scansione = SC_IN_CORSO; return; }
        if (++tentativi >= TENTATIVI_SCANSIONE) {
            scansione = SC_FERMA;
            if (etichetta) lv_label_set_text(etichetta, "Scansione non riuscita: tocca Cerca");
        }
    } else if (scansione == SC_IN_CORSO) {
        bool ok = false;
        if (rete_scansione_finita(&ok)) {
            scansione = SC_FERMA;
            if (ok) d->n_trovate = rete_scansione_leggi(d->trovate, MAX_ELENCO);
            else { d->n_trovate = 0; rete_scansione_ferma(); }
            mostra_trovate();
            if (!etichetta) return;
            if (!ok) lv_label_set_text(etichetta, "Scansione non riuscita: tocca Cerca");
            else if (d->n_trovate == 0) lv_label_set_text(etichetta, "Nessuna rete trovata: tocca Cerca");
            else lv_label_set_text_fmt(etichetta, "%d reti: tocca quella da aggiungere", d->n_trovate);
        } else if (ora - dal_ms > SCANSIONE_MAX_MS) {
            scansione = SC_FERMA;
            rete_scansione_ferma();
            if (etichetta) lv_label_set_text(etichetta, "Scansione senza risposta: tocca Cerca");
        }
    }
}

static void segui_esito(void)
{
    int e = rete_esito_nuova();
    char testo[160];
    if (e == 0) {
        attendo_esito = false;
        snprintf(testo, sizeof testo, "Collegato a %s", d->scelta);
        vista_esito(ESITO_OK, testo);
    } else if (e > 0) {
        attendo_esito = false;
        const char *m = rete_motivo_parole(e);
        if (m) snprintf(testo, sizeof testo, "Non collegato a %s:\n%s", d->scelta, m);
        else snprintf(testo, sizeof testo, "Non collegato a %s:\nmotivo %d", d->scelta, e);
        vista_esito(ESITO_NO, testo);
    } else if (adesso_ms() - dal_ms > ESITO_MAX_MS) {
        attendo_esito = false;
        snprintf(testo, sizeof testo, "Nessuna risposta da %s", d->scelta);
        vista_esito(ESITO_NO, testo);
    }
}

static void chiudi(void)
{
    if (!fondo) return;
    if (scansione != SC_FERMA) rete_scansione_ferma();
    scansione = SC_FERMA;
    attendo_esito = false;
    svuota_campo();
    if (timer) { lv_timer_delete(timer); timer = NULL; }
    lv_obj_delete(fondo);
    fondo = etichetta = elenco = tastiera = NULL;
    if (d) { memset(d, 0, sizeof *d); free(d); d = NULL; }
    rete_pausa(false);   // il giro fra le reti salvate riparte (se dopo Salva non e' gia' ripartito)
    aperta = false;
}

static void passo(lv_timer_t *t)
{
    (void)t;
    azione_t r = richiesta;
    richiesta = AZ_NIENTE;
    switch (r) {
        case AZ_CHIUDI: chiudi(); return;
        case AZ_CERCA: if (scansione == SC_FERMA) { d->da_salvate = false; rete_pausa(true); vista_elenco(true); } break;
        case AZ_SALVATA: scegli_salvata(indice); break;
        case AZ_RETE:
            if (indice < 0 || indice >= d->n_trovate || scansione != SC_FERMA) break;
            memcpy(d->scelta, d->trovate[indice].ssid, sizeof d->scelta);
            d->scelta_aperta = d->trovate[indice].aperta;
            if (d->scelta_aperta) salva();   // rete aperta: si salva senza password
            else if (!prova_se_salvata()) vista_password(NULL);   // gia' salvata: niente password da riscrivere
            break;
        case AZ_SALVA: salva(); break;
        case AZ_ANNULLA: cancella_segreto(); if (d->da_salvate) vista_salvate(); else vista_elenco(false); break;
        case AZ_RIPROVA: if (!prova_se_salvata()) { rete_pausa(true); vista_password(NULL); } break;
        case AZ_PASSWORD: rete_pausa(true); vista_password(NULL); break;
        case AZ_ELENCO: if (d->da_salvate) vista_salvate(); else { rete_pausa(true); vista_elenco(true); } break;
        case AZ_SOSTITUISCI:
            if (indice < 0 || indice >= d->n_salvate) break;
            memoria_togli_rete(d->salvate[indice]);
            registra();
            break;
        default: break;
    }
    segui_scansione();
    if (d && d->stacco && adesso_ms() - dal_ms >= STACCO_MS) { d->stacco = false; prova(); }
    if (attendo_esito) segui_esito();
    if (d) ritocca_salvate();
}

void wifi_schermo_apri(void)
{
    if (fondo) return;
    d = heap_caps_calloc(1, sizeof *d, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!d) return;
    // Sopra tutto lo schermo principale; il velo dello schermo spento (lv_layer_top) resta sopra anche a questa.
    fondo = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(fondo);
    lv_obj_set_size(fondo, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(fondo, lv_color_hex(COLORE_SFONDO), 0);
    lv_obj_set_style_bg_opa(fondo, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(fondo, lv_color_hex(COLORE_TESTO), 0);
    lv_obj_add_flag(fondo, LV_OBJ_FLAG_CLICKABLE);   // i tocchi non arrivano ai tasti sotto
    lv_obj_remove_flag(fondo, LV_OBJ_FLAG_SCROLLABLE);
    richiesta = AZ_NIENTE;
    attendo_esito = false;
    aperta = true;
    timer = lv_timer_create(passo, PASSO_MS, NULL);
    vista_salvate();   // la wifi si ferma solo per cercare reti nuove (AZ_CERCA) o scrivere una password
}

// Da un altro compito (28/11/2026: BOOT registra subito anche con la schermata aperta): chiede la chiusura, che fa il timer di
// LVGL col blocco preso (come il tasto Indietro), e la wifi riparte. Senza blocco e senza attese.
void wifi_schermo_chiudi_presto(void)
{
    if (aperta) richiesta = AZ_CHIUDI;
}
