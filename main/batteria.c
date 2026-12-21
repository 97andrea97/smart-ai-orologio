// Batteria (25/11/2026): percentuale e carica dal chip di gestione AXP2101, indirizzo 0x34 sullo stesso
// bus I2C del touch (BSP_I2C_SCL 14, BSP_I2C_SDA 15), preparato dal pacchetto della scheda.
// Registri presi da XPowersLib, la libreria che Waveshare usa nell'esempio ufficiale
// examples/esp-idf/01_AXP2101 (src/REG/AXP2101Constants.h e XPowersAXP2101.tpp):
//   0x00 STATUS1 bit 3 = batteria collegata
//   0x01 STATUS2 bit 7..5 = 001 in carica
//   0x18 bit 3 = misuratore di carica (gauge) acceso
//   0x30 bit 0 = misura della tensione di batteria accesa
//   0x68 bit 0 = rilevamento della batteria acceso
//   0xA4 = percentuale (0-100)
//   0x34 bit 4..0 e 0x35 = tensione della batteria in millivolt (ADC_DATA_RELUST0/1; getBattVoltage legge i due
//        registri con readRegisterH5L8: ((alto & 0x1F) << 8) | basso), con la misura accesa dal bit 0 di 0x30
//   0x41 bit 3 = abilita l'avviso di pressione breve del tasto PWR (PKEY_SHORT_IRQ = bit 11, secondo registro)
//   0x49 bit 3 = pressione breve avvenuta; si azzera scrivendo 1 su quel bit
// Cura della batteria (27/11/2026), registri verificati il 27/11/2026 sul sorgente di XPowersLib (master:
// XPowersAXP2101.hpp, XPowersParams.hpp, REG/AXP2101Constants.h): shutdown() = 0x10 bit 0, isVbusGood() = 0x00 bit 5,
// setChargeTargetVoltage con 4V1 = 2 e 4V2 = 3 nei bit 2..0 di 0x64.
//   0x00 STATUS1 bit 5 = VBUS buono (cavo collegato; isVbusGood)
//   0x10 COMMON_CONFIG bit 0 = spegnimento via programma (shutdown); il resto del registro non si tocca
//   0x64 CV_CHG_VOL_SET bit 2..0 = tensione di fine carica (setChargeTargetVoltage):
//        001 4,0 V, 010 4,1 V, 011 4,2 V, 100 4,35 V, 101 4,4 V
// Pressione lunga di PWR (29/11/2026, richiesta: "spegnerlo piu' facilmente premendo power per solo 3 secondi"). Registri letti
// il 29/11/2026 sul sorgente di XPowersLib (github.com/lewisxhe/XPowersLib, ramo master: src/XPowersAXP2101.hpp,
// src/REG/AXP2101Constants.h, src/XPowersParams.hpp), non a memoria; i numeri di riga sono quelli di quel giorno:
//   0x27 IRQ_OFF_ON_LEVEL_CTRL (Constants.h riga 39), bit 5..4 = IRQLEVEL, cioe' il tempo oltre il quale una pressione e' "lunga":
//        setIrqLevelTime (hpp riga 2164) fa val &= 0xCF e val | (opt << 4); enum xpowers_irq_time_t (hpp righe 41-46): 0 = 1 s,
//        1 = 1,5 s, 2 = 2 s, 3 = 2,5 s. 2,5 s e' il valore piu' vicino a 3 s che il chip offre. Gli altri bit del registro non si
//        toccano: bit 3..2 = OFFLEVEL (spegnimento forzato dal chip, 4/6/8/10 s), bit 1..0 = ONLEVEL (quanto va premuto per
//        accendere: 128 ms, 512 ms, 1 s, 2 s).
//   0x41 INTEN2 bit 2 = abilita l'avviso di pressione lunga (XPOWERS_AXP2101_PKEY_LONG_IRQ = _BV(10), Params.hpp riga 344,
//        "IRQ2 REG 41H": _BV(10) >> 8 = bit 2; la pressione breve, _BV(11), e' il bit 3 che si usa dal 25/11)
//   0x49 INTSTS2 bit 2 = pressione lunga avvenuta (isPekeyLongPressIrq, hpp riga 2776), si azzera scrivendo 1 (clearIrqStatus,
//        hpp riga 2602, scrive 0xFF)
//   0x10 bit 0 = spegnimento via programma (shutdown, hpp riga 403): quello che usa gia' batteria_spegni
#include "batteria.h"
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "esp_log.h"

static const char *TAG = "batteria";
static i2c_master_dev_handle_t pmu = NULL;

#define INDIRIZZO   0x34
#define ATTESA_MS   100

// Fine carica a 4,1 V invece di 4,2 V (richiesta del 25/11/2026: "carica bloccata al 95%"). L'AXP2101 non
// ferma la carica a una percentuale: la ferma a una tensione. 4,1 V e' il gradino sotto i 4,2 V di una cella al
// litio piena; RELATIVO alla cella, non alla percentuale del misuratore (registro 0xA4). Si scrive solo se il
// registro dice 4,2 V (il valore atteso) o gia' 4,1 V: un valore diverso vuol dire registro sbagliato o scelta di
// qualcun altro, e allora non si tocca (lo dice il registro di bordo).
// Tempo della pressione lunga di PWR: 2,5 s (IRQLEVEL = 3 nei bit 5..4 di 0x27), il piu' vicino ai 3 s chiesti.
#define REG_LIVELLI_TASTO    0x27
#define IRQLEVEL_MASCHERA    0x30
#define IRQLEVEL_2S5         0x30
#define REG_FINE_CARICA      0x64
#define FINE_CARICA_MASCHERA 0x07
#define FINE_CARICA_4V1      0x02
#define FINE_CARICA_4V2      0x03

static bool leggi(uint8_t reg, uint8_t *val)
{
    return pmu && i2c_master_transmit_receive(pmu, &reg, 1, val, 1, ATTESA_MS) == ESP_OK;
}

static bool accendi_bit(uint8_t reg, int bit)
{
    uint8_t v;
    if (!leggi(reg, &v)) return false;
    if (v & (1u << bit)) return true;
    uint8_t buf[2] = { reg, (uint8_t)(v | (1u << bit)) };
    return i2c_master_transmit(pmu, buf, 2, ATTESA_MS) == ESP_OK;
}

static void fine_carica_4v1(void);
static void pressione_lunga_2s5(void);

// Uscite dell'AXP2101 (21/12/2026, batteria): solo lettura, per decidere in seguito quali spegnere. Datasheet AXP2101
// (files.waveshare.com/wiki/common, X-power-AXP2101_SWcharge_V1.0, 6.13.2.69, 6.13.2.75, 6.13.2.76): 0x80 bit 0..3 = DCDC1..4,
// 0x90 bit 0..7 = ALDO1..4, BLDO1..2, CPUSLDO, DLDO1, 0x91 bit 0 = DLDO2 (1 = accesa); il valore di partenza e' "EFUSE", cioe'
// deciso in fabbrica e non scritto nel datasheet. Non si spegne niente: dallo schema Waveshare (ESP32-S3-Touch-AMOLED-2.06.pdf)
// DCDC1 = VCC3V3 (tutto), ALDO1 = A3V3 (parte analogica del codec, la digitale e' su VCC3V3), ALDO2 = schermo, ALDO3 = motore
// (gia' spento dal suo transistor su GPIO18); delle altre non e' certo che siano scollegate.
static void uscite_nel_registro(void)
{
    uint8_t dcdc, ldo0, ldo1;
    if (!leggi(0x80, &dcdc) || !leggi(0x90, &ldo0) || !leggi(0x91, &ldo1)) { ESP_LOGW(TAG, "uscite: registri non letti"); return; }
    ESP_LOGI(TAG, "uscite accese: 0x80 = 0x%02x (bit 0..3 DCDC1..4), 0x90 = 0x%02x (bit 0..7 ALDO1..4, BLDO1..2, CPUSLDO, DLDO1), "
             "0x91 = 0x%02x (bit 0 DLDO2)", dcdc, ldo0, ldo1);
}

// Sensore di movimento QMI8658 a riposo (21/12/2026, batteria): il firmware non lo usa e il pacchetto della scheda non lo tocca
// (BSP_CAPS_IMU 0), quindi resta acceso nel modo di partenza. Datasheet QMI8658C (files.waveshare.com/wiki/common), tabella 31:
// all'accensione circa 50 uA, Power-Down circa 20 uA con CTRL1 (0x02) bit 0 SensorDisable = 1 e CTRL7 (0x08) = 0 (tutti i sensori
// spenti); l'interfaccia resta viva e i registri si conservano. Indirizzo 0x6B (SA0 alto; 0x6A se scollegato, paragrafo I2C);
// sullo schema Waveshare e' 0x6B. Si scrive solo se WHO_AM_I (0x00) vale 0x05; CTRL1 si legge e si cambia solo il bit 0.
// Una volta all'avvio: dopo un reset del chip dell'orologio il sensore resta alimentato e a riposo.
static void movimento_a_riposo(void)
{
    static const uint16_t indirizzi[] = { 0x6B, 0x6A };
    for (int i = 0; i < 2; i++) {
        if (i2c_master_probe(bsp_i2c_get_handle(), indirizzi[i], ATTESA_MS) != ESP_OK) continue;
        i2c_device_config_t cfg = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = indirizzi[i], .scl_speed_hz = 100000 };
        i2c_master_dev_handle_t imu = NULL;
        if (i2c_master_bus_add_device(bsp_i2c_get_handle(), &cfg, &imu) != ESP_OK) { ESP_LOGW(TAG, "QMI8658 non aggiunto"); return; }
        uint8_t reg = 0x00, id = 0, c1 = 0;
        bool ok = i2c_master_transmit_receive(imu, &reg, 1, &id, 1, ATTESA_MS) == ESP_OK && id == 0x05;
        if (ok) {
            reg = 0x02;
            uint8_t ctrl7[2] = { 0x08, 0x00 };
            ok = i2c_master_transmit(imu, ctrl7, 2, ATTESA_MS) == ESP_OK
                 && i2c_master_transmit_receive(imu, &reg, 1, &c1, 1, ATTESA_MS) == ESP_OK;
            uint8_t ctrl1[2] = { 0x02, (uint8_t)(c1 | 0x01) };
            ok = ok && i2c_master_transmit(imu, ctrl1, 2, ATTESA_MS) == ESP_OK;
        }
        i2c_master_bus_rm_device(imu);
        if (ok) ESP_LOGI(TAG, "QMI8658 a 0x%02x a riposo (CTRL1 da 0x%02x a 0x%02x)", indirizzi[i], c1, c1 | 0x01);
        else ESP_LOGW(TAG, "QMI8658 a 0x%02x: WHO_AM_I 0x%02x o scrittura non riuscita, non toccato", indirizzi[i], id);
        return;
    }
    ESP_LOGW(TAG, "QMI8658 non trovato a 0x6B ne' a 0x6A");
}

void batteria_avvia(void)
{
    if (bsp_i2c_init() != ESP_OK) { ESP_LOGW(TAG, "bus I2C non pronto"); return; }
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = INDIRIZZO,
        .scl_speed_hz = 100000,
    };
    if (i2c_master_bus_add_device(bsp_i2c_get_handle(), &cfg, &pmu) != ESP_OK) { pmu = NULL; ESP_LOGW(TAG, "AXP2101 non aggiunto"); return; }
    bool ok = accendi_bit(0x68, 0) && accendi_bit(0x30, 0) && accendi_bit(0x18, 3) && accendi_bit(0x41, 3);
    uint8_t azzera[2] = { 0x49, 0x0C };   // pressione breve (bit 3) e lunga (bit 2) rimaste da prima
    if (ok) i2c_master_transmit(pmu, azzera, 2, ATTESA_MS);
    ESP_LOGI(TAG, "AXP2101 %s", ok ? "pronto" : "non risponde");
    if (ok) fine_carica_4v1();
    if (ok) pressione_lunga_2s5();
    if (ok) uscite_nel_registro();
    movimento_a_riposo();
}

// Pressione lunga di PWR a 2,5 s e relativo avviso acceso (vedi in cima). Si scrive solo se il registro dice altro; il valore
// di partenza di ONLEVEL e OFFLEVEL (che non si toccano) finisce nel registro di bordo, per sapere quanto va premuto PWR per
// riaccendere l'orologio dopo lo spegnimento: la libreria non scrive il valore di partenza e qui non si inventa.
static void pressione_lunga_2s5(void)
{
    if (!accendi_bit(0x41, 2)) { ESP_LOGW(TAG, "pressione lunga: avviso non acceso"); return; }
    uint8_t v;
    if (!leggi(REG_LIVELLI_TASTO, &v)) { ESP_LOGW(TAG, "pressione lunga: registro 0x27 non letto"); return; }
    ESP_LOGI(TAG, "tasto PWR, registro 0x27 = 0x%02x: IRQLEVEL %d (0 1 s, 1 1,5 s, 2 2 s, 3 2,5 s), OFFLEVEL %d (0 4 s, 1 6 s, 2 8 s, 3 10 s), ONLEVEL %d (0 128 ms, 1 512 ms, 2 1 s, 3 2 s)",
             v, (v >> 4) & 3, (v >> 2) & 3, v & 3);
    if ((v & IRQLEVEL_MASCHERA) == IRQLEVEL_2S5) return;
    uint8_t buf[2] = { REG_LIVELLI_TASTO, (uint8_t)((v & ~IRQLEVEL_MASCHERA) | IRQLEVEL_2S5) };
    uint8_t dopo = 0;
    const bool scritto = i2c_master_transmit(pmu, buf, 2, ATTESA_MS) == ESP_OK && leggi(REG_LIVELLI_TASTO, &dopo)
                         && (dopo & IRQLEVEL_MASCHERA) == IRQLEVEL_2S5 && (dopo & ~IRQLEVEL_MASCHERA) == (v & ~IRQLEVEL_MASCHERA);
    if (scritto) ESP_LOGI(TAG, "pressione lunga a 2,5 s (registro 0x27 da 0x%02x a 0x%02x)", v, dopo);
    else ESP_LOGW(TAG, "pressione lunga: 2,5 s non scritto (riletto 0x%02x)", dopo);
}

// Tensione di fine carica a 4,1 V (vedi FINE_CARICA_4V1). Ad ogni avvio: non si sa se il chip la ricorda da spento.
static void fine_carica_4v1(void)
{
    uint8_t v;
    if (!leggi(REG_FINE_CARICA, &v)) { ESP_LOGW(TAG, "fine carica: registro non letto"); return; }
    uint8_t ora = v & FINE_CARICA_MASCHERA;
    if (ora == FINE_CARICA_4V1) { ESP_LOGI(TAG, "fine carica gia' a 4,1 V"); return; }
    if (ora != FINE_CARICA_4V2) { ESP_LOGW(TAG, "fine carica: valore inatteso 0x%02x, non tocco", v); return; }
    uint8_t buf[2] = { REG_FINE_CARICA, (uint8_t)((v & ~FINE_CARICA_MASCHERA) | FINE_CARICA_4V1) };
    uint8_t dopo = 0;
    bool scritto = i2c_master_transmit(pmu, buf, 2, ATTESA_MS) == ESP_OK && leggi(REG_FINE_CARICA, &dopo)
                   && (dopo & FINE_CARICA_MASCHERA) == FINE_CARICA_4V1;
    if (scritto) ESP_LOGI(TAG, "fine carica a 4,1 V (era 4,2 V)");
    else ESP_LOGW(TAG, "fine carica: 4,1 V non scritto (riletto 0x%02x)", dopo);
}

bool batteria_leggi(int *percento, bool *in_carica)
{
    uint8_t s1, s2, p;
    if (!leggi(0x00, &s1) || !(s1 & (1u << 3))) return false;   // niente batteria o niente risposta
    if (!leggi(0xA4, &p) || !leggi(0x01, &s2)) return false;
    *percento = p > 100 ? 100 : p;
    *in_carica = (s2 >> 5) == 0x01;
    return true;
}

// Come getBattVoltage di XPowersLib (src/XPowersAXP2101.hpp): 0 se la batteria non c'e', qui false.
bool batteria_tensione(int *mv)
{
    uint8_t s1, alto, basso;
    if (!leggi(0x00, &s1) || !(s1 & (1u << 3))) return false;
    if (!leggi(0x34, &alto) || !leggi(0x35, &basso)) return false;
    *mv = ((alto & 0x1F) << 8) | basso;
    return true;
}

bool batteria_cavo(void)
{
    uint8_t s1;
    return leggi(0x00, &s1) && (s1 & (1u << 5));
}

// Spegne tutto (anche il processore): l'AXP2101 taglia le uscite. Si riaccende col tasto PWR tenuto premuto (ONLEVEL, bit 1..0
// di 0x27: 128 ms, 512 ms, 1 s o 2 s, vedi il registro di bordo all'avvio) o collegando il cavo. Se la scrittura non riesce si torna indietro e lo dice il registro di bordo.
void batteria_spegni(void)
{
    uint8_t v;
    if (!leggi(0x10, &v)) { ESP_LOGE(TAG, "spegnimento: registro 0x10 non letto"); return; }
    uint8_t buf[2] = { 0x10, (uint8_t)(v | 0x01) };
    ESP_LOGW(TAG, "spengo l'AXP2101");
    if (i2c_master_transmit(pmu, buf, 2, ATTESA_MS) != ESP_OK) ESP_LOGE(TAG, "spegnimento non riuscito");
}

bool batteria_tasto_pwr(void)
{
    uint8_t s;
    if (!leggi(0x49, &s) || !(s & 0x08)) return false;
    uint8_t azzera[2] = { 0x49, 0x08 };
    i2c_master_transmit(pmu, azzera, 2, ATTESA_MS);
    return true;
}

// Pressione lunga di PWR (2,5 s, vedi in cima): si scrive 1 sul solo bit 2 per azzerarlo, il bit della pressione breve resta.
bool batteria_tasto_pwr_lungo(void)
{
    uint8_t s;
    if (!leggi(0x49, &s) || !(s & 0x04)) return false;
    uint8_t azzera[2] = { 0x49, 0x04 };
    i2c_master_transmit(pmu, azzera, 2, ATTESA_MS);
    return true;
}
