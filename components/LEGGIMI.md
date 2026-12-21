# Pacchetto della scheda: copia corretta di Waveshare

`waveshare__esp32_s3_touch_amoled_2_06\` e' copiato TALE E QUALE da
github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.06, cartella
`examples/factory/components/waveshare__esp32_s3_touch_amoled_2_06` (ultimo cambio del file
principale: commit 30f3b23 del 20/10/2026; copiato dal commit 3de8684 il 25/11/2026), licenza
Apache 2.0 (file LICENSE accanto). Col nome della cartella prende il posto del pacchetto 2.0.0
del registro Espressif, come fa il firmware di fabbrica di Waveshare.

Perche': la 2.0.0 del registro apre lo schermo (QSPI) con la via pensata per gli schermi RGB, che
dichiara finito un invio appena partito, e tiene il disegno in PSRAM. Col wifi acceso gli invii
grandi falliscono ("spi transmit (queue) color failed"): fasce o schermo verde, visti
sull'orologio vero il 25/11/2026. La copia di fabbrica usa la via QSPI (aspetta la fine di ogni
invio) e la memoria interna adatta ai trasferimenti.

Quando Waveshare pubblichera' una versione corretta nel registro, si toglie questa cartella.

## Aggiunte nostre

### Touch a riposo (21/12/2026, batteria)

`bsp_touch_sleep(bool)` subito dopo `bsp_touch_new` in `esp32_s3_touch_amoled_2_06.c` (dichiarata in
`include/bsp/display.h`), segnata "AGGIUNTA smart-AI": a schermo spento mette il touch FT3168 in hibernate (registro
0xA5 = 3) con la sua interruzione spenta; al risveglio reset sul piedino del touch, registri di avvio del driver ft5x06
riscritti, interruzione riaccesa. Sta qui perche' il pacchetto tiene privato `tp`; il driver `esp_lcd_touch_ft5x06`
1.1.1 non ha `enter_sleep`. Fonti nel commento della funzione. Se si aggiorna la copia di fabbrica, va riportata.

### Pannello a riposo (25/11/2026, passo 2 del piano batteria)

`bsp_display_sleep(bool)` in fondo a `esp32_s3_touch_amoled_2_06.c` (dichiarata in `include/bsp/display.h`), segnata
"AGGIUNTA smart-AI": mette a riposo il pannello a schermo spento (DISPOFF e SLPIN; al risveglio SLPOUT, 120 ms, DISPON).
Sta qui perche' il pacchetto tiene privati `panel_handle` e `io_handle`. Usa solo chiamate gia' presenti nel file:
`esp_lcd_panel_disp_on_off` (come `bsp_display_new`) ed `esp_lcd_panel_io_tx_param` con la codifica QSPI di
`bsp_display_brightness_set`; il driver `waveshare/esp_lcd_sh8601` 2.0.0 non implementa `disp_sleep`. Nient'altro e'
cambiato: se si aggiorna la copia di fabbrica, questa funzione va riportata (o tolta, se Waveshare ne aggiunge una).
Verifica nel file della release: c'e' `AMOLED sleep in`.
