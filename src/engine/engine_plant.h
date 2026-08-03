#ifndef ENGINE_PLANT_H
#define ENGINE_PLANT_H

#include <stdint.h>
#include <stdbool.h>

/* ------------------------------------------------------------------
 *  Constantes physiques du véhicule et du moteur
 *  Peugeot 508 2.0 BlueHDi 180
 * ------------------------------------------------------------------ */

/* Moteur */
#define PLANT_RPM_IDLE            750
#define PLANT_RPM_REDLINE         5000
#define PLANT_MAX_ENGINE_TORQUE   380.0f    /* Nm */
#define PLANT_ENGINE_INERTIA      0.18f     /* kg·m² */

/* Thermostat et refroidissement */
#define PLANT_TEMP_AMBIENT        25.0f
#define PLANT_THERMOSTAT_OPEN_TEMP 90.0f
#define PLANT_TEMP_HEAT_COEFF     0.020f
#define PLANT_BASE_COOLING        0.0030f
#define PLANT_THERMOSTAT_MULT     4.0f
#define PLANT_FAN_COOLING_MAX     0.008f

/* Véhicule */
#define PLANT_VEHICLE_MASS        1500.0f   /* kg */
#define PLANT_WHEEL_RADIUS        0.33f     /* m */
#define PLANT_FINAL_DRIVE_RATIO   3.15f
#define PLANT_ROLLING_RESIST_COEFF 0.012f
#define PLANT_DRAG_COEFF          0.28f
#define PLANT_FRONTAL_AREA        2.30f     /* m² */
#define PLANT_AIR_DENSITY         1.225f    /* kg/m³ */
#define PLANT_GRAVITY             9.81f     /* m/s² */
#define PLANT_ENGINE_BRAKE_COEFF  0.010f    /* Nm/(RPM) */
#define PLANT_ENGINE_FRICTION     0.008f    /* Nm/(RPM) */

/* Boîte de vitesses */
#define PLANT_MAX_GEARS           6

/* Consommation */
#define PLANT_FUEL_POWER_COEFF    1.5e-4f
#define PLANT_IDLE_FUEL_RATE      0.003f

/* Pression d'huile */
#define PLANT_OIL_PRESS_BASE       0.3f
#define PLANT_OIL_PRESS_RPM_FACTOR 4.5f
#define PLANT_OIL_PRESS_TEMP_FACTOR 0.004f

/* Batterie 12V Lead-Acid 60Ah */
#define BATTERY_CAPACITY_AH        60.0f
#define BATTERY_OCV_FULL           12.8f
#define BATTERY_OCV_EMPTY          11.5f
#define BATTERY_R_INTERNAL         0.020f
#define BATTERY_BASE_LOAD_A        15.0f
#define BATTERY_DRIVING_LOAD_A     20.0f
#define BATTERY_PARASITIC_LOAD_A   0.5f
#define BATTERY_THERMAL_MASS       500.0f
#define BATTERY_COOLING_COEFF      0.5f
#define ALTERNATOR_MAX_POWER       1400.0f
#define ALTERNATOR_IDLE_POWER      200.0f
#define ALTERNATOR_MAX_CURRENT     80.0f

/* ------------------------------------------------------------------
 *  API du modèle physique (plant)
 *  Fonctions pures de calcul — aucun état interne, aucune dépendance
 *  vers state_vector, DEM ou Zephyr.
 * ------------------------------------------------------------------ */

float engine_plant_get_gear_ratio(uint8_t gear);

float engine_plant_compute_engine_torque(float rpm, float throttle);

float engine_plant_compute_load_torque(float rpm, float speed_kmh,
                                       uint8_t gear, float throttle);

float engine_plant_effective_inertia(uint8_t gear);

float engine_plant_rpm_to_speed(float rpm, uint8_t gear);

float engine_plant_speed_to_rpm(float speed_kmh, uint8_t gear);

float engine_plant_compute_thermal(float power_kw, float current_temp,
                                   float fan_pwm, float dt);

float engine_plant_compute_oil_pressure(float rpm, float current_temp,
                                        float dt, float current_oil_press);

float engine_plant_compute_fuel_pressure(float rpm, float dt,
                                         float current_fuel_press);

float engine_plant_compute_fuel_consumption(float power_kw,
                                            float effective_throttle,
                                            float dt, float fuel_accum,
                                            uint8_t *fuel_level);

float engine_plant_compute_alternator_power(float rpm);

void engine_plant_compute_battery(float alt_power, float load_current,
                                  float current_soc, float current_temp,
                                  float dt, float *new_soc,
                                  float *new_current, float *new_voltage);

float engine_plant_compute_battery_temp(float power_loss, float current_temp, float dt);

#endif /* ENGINE_PLANT_H */
