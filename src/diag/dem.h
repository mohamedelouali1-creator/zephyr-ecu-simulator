#ifndef DEM_H
#define DEM_H

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdbool.h>

#define MAX_DTC_COUNT 9
#define DEM_DEBOUNCE_THRESHOLD 5
#define DEM_AGING_THRESHOLD    10

/* Seuils DTC existants */
#define ENGINE_RPM_THRESHOLD    6000
#define ENGINE_TEMP_LOW_THRESH  10.0f
#define ENGINE_TEMP_HIGH_THRESH 145.0f
#define VSS_ZERO_THRESHOLD      0.0f
#define VSS_HIGH_THRESHOLD      220.0f
#define FUEL_LEVEL_LOW_THRESH   5
#define OIL_PRESS_LOW_THRESH    0.5f
#define OIL_PRESS_HIGH_THRESH  10.0f

/* Seuils DTC batterie */
#define BATT_SOC_LOW_THRESH      5.0f   /* SOC < 5% → batterie morte */
#define BATT_VOLTAGE_LOW_THRESH  5.0f   /* V < 5V → capteur ou circuit ouvert */
#define BATT_TEMP_LOW_THRESH    10.0f   /* T < 10°C → défaillant */
#define BATT_TEMP_HIGH_THRESH  145.0f   /* T > 145°C → défaillant */
#define BATT_CURRENT_ZERO_THRESH (-200.0f)   /* I < -200A → décharge excessive (hors plage normale) */

#define DTC_RPM            0x021900   /* P0219 — Engine RPM Out of Range */
#define DTC_COOLANT_TEMP   0x021700   /* P0217 — Coolant Temp High */
#define DTC_VSS            0x000500   /* P0500 — Vehicle Speed Sensor */
#define DTC_FUEL_LEVEL     0x000461   /* P0461 — Fuel Level Sensor */
#define DTC_OIL_PRESS      0x000520   /* P0520 — Oil Pressure Sensor */
#define DTC_BATT_CURRENT   0x000621   /* P0621 — Battery Current Sensor */
#define DTC_BATT_VOLTAGE   0x000622   /* P0622 — Battery Voltage Sensor */
#define DTC_BATT_SOC       0x000623   /* P0623 — Battery SOC Sensor */
#define DTC_BATT_TEMP      0x000624   /* P0624 — Battery Temperature Sensor */

#define DTC_STATUS_TEST_FAILED                      0x01
#define DTC_STATUS_TEST_FAILED_THIS_OP_CYCLE        0x02
#define DTC_STATUS_PENDING_DTC                      0x04
#define DTC_STATUS_CONFIRMED_DTC                    0x08
#define DTC_STATUS_TEST_NOT_COMPLETED_SINCE_LAST_CLEAR 0x10
#define DTC_STATUS_TEST_FAILED_SINCE_LAST_CLEAR     0x20
#define DTC_STATUS_TEST_NOT_COMPLETED_THIS_OP_CYCLE 0x40
#define DTC_STATUS_WARNING_INDICATOR_REQUESTED      0x80

// Alias backward compatibles
#define DTC_STATUS_TEST_FAILED_PREV  DTC_STATUS_TEST_FAILED
#define DTC_STATUS_PENDING           DTC_STATUS_PENDING_DTC
#define DTC_STATUS_CONFIRMED         DTC_STATUS_CONFIRMED_DTC

typedef struct {
    uint32_t dtc_code;           // 24-bit (e.g. 0x021900)
    uint8_t  ftb;                // Failure Type Byte (e.g. 0x11 = short to GND)
    uint8_t  status_byte;        // ISO 14229 status byte (persisted)
    uint8_t  counter;            // Per-cycle debounce counter (volatile)
    uint8_t  pending_prev_cycle; // Was PENDING active at end of previous cycle? (persisted)
    uint16_t occurrence_counter; // Total occurrences since last clear (persisted)
    uint8_t  aging_counter;      // Consecutive clean cycles for healing (persisted)
} dtc_entry_t;

typedef struct {
    uint32_t dtc_code;
    uint8_t  ftb;
    uint16_t ff_rpm;
    float    ff_temp;
    float    ff_speed;
    float    ff_oil_pressure;
    uint8_t  ff_fuel_level;
    uint32_t ff_timestamp_cycles;
    uint8_t  ff_throttle;
    uint8_t  ff_brake;
    float    ff_batt_soc;
    float    ff_batt_voltage;
    float    ff_batt_current;
    float    ff_batt_temp;
} ff_snapshot_t;

void dem_init(void);
void dem_start_new_cycle(void);
bool dem_report_event(uint32_t code, uint8_t ftb, bool test_failed);
void dem_clear_all(void);
uint8_t dem_get_all(dtc_entry_t *dest, uint8_t max);
bool dem_find_entry(uint32_t code, dtc_entry_t *out);

uint8_t dem_get_freeze_frames(ff_snapshot_t *dest, uint8_t max);
void dem_clear_freeze_frames(void);

bool dem_remove_entry(uint32_t code);
bool dem_set_status(uint32_t code, uint8_t status);

#endif
