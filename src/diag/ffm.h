#ifndef FFM_H
#define FFM_H

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdbool.h>

#include "dem.h"

#define FFM_MAX_SNAPSHOTS 10

void ffm_init(void);
void ffm_increment_cycle(void);
bool ffm_capture(uint32_t code, uint8_t ftb, uint16_t rpm, float temp, float speed,
                 float oil_pressure, uint8_t fuel_level, uint8_t throttle, uint8_t brake,
                 float batt_soc, float batt_voltage, float batt_current, float batt_temp);
uint8_t ffm_get_all(ff_snapshot_t *dest, uint8_t max);
void ffm_clear(void);
bool ffm_remove_by_dtc(uint32_t code);

#endif
