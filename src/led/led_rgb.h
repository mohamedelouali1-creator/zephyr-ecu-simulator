#ifndef LED_RGB_H
#define LED_RGB_H

#include <stdbool.h>
#include <stdint.h>

/* ------------------------------------------------------------------
 *  LED RGB d'état système (WS2812 sur SPI3 / GPIO38)
 *  Contrôlé par le flag CONFIG_ENABLE_RGB_LED (Kconfig).
 *
 *  Couleurs (priorité haute → basse) :
 *    1. Rouge     : bit 0 TF d'un DTC actif (pollé depuis DEM)
 *    2. Magenta   : ClearDiagnosticInformation reçu (sticky 2s)
 *    3. Vert      : session UDS DEFAULT (0x01) active (client TCP connecté)
 *    4. Bleu      : session UDS EXTENDED (0x03) active
 *    5. Jaune     : session UDS PROGRAMMING (0x02) active
 *    6. Violet    : WiFi connecté (état stable)
 *    7. Blanc     : boot / initialisation
 * ------------------------------------------------------------------ */

void led_rgb_init(void);

void led_rgb_set_wifi_ok(bool ok);
void led_rgb_set_tcp_connected(bool connected);

void led_rgb_signal_clear_dtc(void);

#endif /* LED_RGB_H */
