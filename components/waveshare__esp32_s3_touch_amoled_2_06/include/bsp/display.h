

#pragma once
#include <stdbool.h>
#include "esp_lcd_types.h"

/* LCD color formats */
#define ESP_LCD_COLOR_FORMAT_RGB565    (1)
#define ESP_LCD_COLOR_FORMAT_RGB888    (2)

/* LCD display color format */
#define BSP_LCD_COLOR_FORMAT        (ESP_LCD_COLOR_FORMAT_RGB565)
/* LCD display color bytes endianess */
#define BSP_LCD_BIGENDIAN           (1)
/* LCD display color bits */
#define BSP_LCD_BITS_PER_PIXEL      (16)
/* LCD display color space */
#define BSP_LCD_COLOR_SPACE         (LCD_RGB_ELEMENT_ORDER_RGB)
/* LCD display definition */
#define BSP_LCD_H_RES              (410)
#define BSP_LCD_V_RES              (502)

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief BSP display configuration structure
 *
 */
typedef struct {
    int max_transfer_sz;    /*!< Maximum transfer size, in bytes. */
} bsp_display_config_t;

/**
 * @brief Create new display panel
 *
 * For maximum flexibility, this function performs only reset and initialization of the display.
 * You must turn on the display explicitly by calling esp_lcd_panel_disp_on_off().
 * The display's backlight is not turned on either. You can use bsp_display_backlight_on/off(),
 * bsp_display_brightness_set() (on supported boards) or implement your own backlight control.
 *
 * If you want to free resources allocated by this function, you can use esp_lcd API, ie.:
 *
 * \code{.c}
 * esp_lcd_panel_del(panel);
 * esp_lcd_panel_io_del(io);
 * spi_bus_free(spi_num_from_configuration);
 * \endcode
 *
 * @param[in]  config    display configuration
 * @param[out] ret_panel esp_lcd panel handle
 * @param[out] ret_io    esp_lcd IO handle
 * @return
 *      - ESP_OK         On success
 *      - Else           esp_lcd failure
 */
esp_err_t bsp_display_new(const bsp_display_config_t *config, esp_lcd_panel_handle_t *ret_panel, esp_lcd_panel_io_handle_t *ret_io);

/**
 * @brief Initialize display's brightness
 *
 * AMOLED brightness starts at zero. Draw the initial screen before calling
 * bsp_display_backlight_on() or bsp_display_brightness_set() with a nonzero value.
 *
 * @return
 *      - ESP_OK                On success
 *      - ESP_ERR_INVALID_ARG   Parameter error
 */
esp_err_t bsp_display_brightness_init(void);

/**
 * @brief Set display's brightness
 *
 * Brightness is controlled by the AMOLED panel's brightness command.
 * Brightness must be already initialized by calling bsp_display_brightness_init() or bsp_display_new()
 *
 * @param[in] brightness_percent Brightness in [%]
 * @return
 *      - ESP_OK                On success
 *      - ESP_ERR_INVALID_ARG   Parameter error
 */
esp_err_t bsp_display_brightness_set(int brightness_percent);

int bsp_display_brightness_get(void);

/**
 * @brief Turn on display backlight
 *
 * Brightness is controlled with PWM signal to a pin controlling backlight.
 * Brightness must be already initialized by calling bsp_display_brightness_init() or bsp_display_new()
 *
 * @return
 *      - ESP_OK                On success
 *      - ESP_ERR_INVALID_ARG   Parameter error
 */
esp_err_t bsp_display_backlight_on(void);

/**
 * @brief Turn off display backlight
 *
 * Brightness is controlled with PWM signal to a pin controlling backlight.
 * Brightness must be already initialized by calling bsp_display_brightness_init() or bsp_display_new()
 *
 * @return
 *      - ESP_OK                On success
 *      - ESP_ERR_INVALID_ARG   Parameter error
 */
esp_err_t bsp_display_backlight_off(void);

/**
 * @brief AGGIUNTA smart-AI (25/11/2026), non nel firmware di fabbrica: pannello AMOLED a riposo o sveglio
 * sleep=true: DISPOFF (0x28) e SLPIN (0x10), poi 120 ms; sleep=false: SLPOUT (0x11), 120 ms, DISPON (0x29).
 * Da chiamare col blocco di LVGL preso e la luminosita' a zero; il contenuto si ridisegna dopo il risveglio.
 * @return
 *      - ESP_OK                On success
 *      - ESP_ERR_INVALID_STATE Display not initialized
 */
esp_err_t bsp_display_sleep(bool sleep);

/**
 * @brief AGGIUNTA smart-AI (21/12/2026), non nel firmware di fabbrica: touch FT3168 a riposo (hibernate) o sveglio
 * sleep=true: interruzione del touch spenta, registro 0xA5 = 3; sleep=false: reset (10 ms basso, 80 ms di attesa),
 * registri di avvio del driver ft5x06 riscritti, interruzione riaccesa (fino a 2 tentativi, circa 90 ms ciascuno).
 * Dichiarata qui e non in touch.h perche' main la raggiunge gia' da display.h. Da chiamare col blocco di LVGL preso.
 * @return
 *      - ESP_OK                On success
 *      - ESP_ERR_INVALID_STATE Touch not initialized
 *      - ESP_FAIL              Touch not answering after reset (interrupt left off)
 */
esp_err_t bsp_touch_sleep(bool sleep);

#ifdef __cplusplus
}
#endif
