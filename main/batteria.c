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
    uint8_t azzera[2] = { 0x49, 0x08 };
    if (ok) i2c_master_transmit(pmu, azzera, 2, ATTESA_MS);
    ESP_LOGI(TAG, "AXP2101 %s", ok ? "pronto" : "non risponde");
    if (ok) fine_carica_4v1();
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

// Spegne tutto (anche il processore): l'AXP2101 taglia le uscite. Si riaccende col tasto PWR tenuto premuto o
// collegando il cavo. Se la scrittura non riesce si torna indietro e lo dice il registro di bordo.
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
