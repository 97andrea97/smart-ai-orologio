// Batteria: percentuale e carica dal chip AXP2101 (batteria.c).
#pragma once
#include <stdbool.h>

void batteria_avvia(void);                            // dopo bsp_display_start (bus I2C condiviso col touch)
bool batteria_leggi(int *percento, bool *in_carica);  // false se la batteria o il chip non rispondono
bool batteria_tensione(int *mv);                      // tensione della batteria in millivolt; false se non risponde
bool batteria_tasto_pwr(void);                        // true una volta per ogni pressione breve di PWR
bool batteria_tasto_pwr_lungo(void);                  // true una volta per ogni pressione lunga di PWR (2,5 s, avviso acceso in batteria_avvia)
bool batteria_cavo(void);                             // true se il cavo USB da' corrente (VBUS buono)
void batteria_spegni(void);                           // spegne l'orologio (AXP2101); torna solo se non riesce
