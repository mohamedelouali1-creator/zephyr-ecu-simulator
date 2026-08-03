#include "engine_plant.h"

/* ------------------------------------------------------------------
 *  Rapports de boîte Peugeot 508 (6 vitesses)
 *  Final drive: 3.15
 * ------------------------------------------------------------------ */
static const float gear_ratios[PLANT_MAX_GEARS + 1] = {
    0.0f, 3.54f, 2.05f, 1.32f, 0.97f, 0.77f, 0.62f
};

float engine_plant_get_gear_ratio(uint8_t gear)
{
    if (gear < 1 || gear > PLANT_MAX_GEARS) return 0.0f;
    return gear_ratios[gear];
}

/* ==================================================================
 *  Modèle de couple moteur
 *  Courbe réaliste inspirée du 2.0 BlueHDi 180 (Peugeot 508)
 * ================================================================== */

static float torque_shape(float rpm)
{
    if (rpm <= 800.0f)  return 0.30f;
    if (rpm <= 2200.0f) return 0.30f + 0.70f * (rpm - 800.0f) / (2200.0f - 800.0f);
    if (rpm <= 2500.0f) return 1.0f;
    if (rpm <= 4000.0f) return 1.0f - 0.30f * (rpm - 2500.0f) / (4000.0f - 2500.0f);
    if (rpm <= 5000.0f) return 0.70f - 0.25f * (rpm - 4000.0f) / (5000.0f - 4000.0f);
    return 0.45f;
}

static float throttle_to_torque_factor(float throttle)
{
    float n = throttle / 100.0f;
    if (n <= 0.35f)
        return n * (0.176f / 0.35f);
    return 0.176f + (n - 0.35f) * (1.0f - 0.176f) / 0.65f;
}

float engine_plant_compute_engine_torque(float rpm, float throttle)
{
    if (rpm < 1.0f) rpm = PLANT_RPM_IDLE;
    float shape = torque_shape(rpm);
    return PLANT_MAX_ENGINE_TORQUE * throttle_to_torque_factor(throttle) * shape;
}

/* ==================================================================
 *  Couple de charge (résistances ramenées au moteur)
 * ================================================================== */

float engine_plant_compute_load_torque(float rpm, float speed_kmh,
                                       uint8_t gear, float throttle)
{
    float load = 0.0f;

    load += PLANT_ENGINE_FRICTION * rpm;

    if (gear >= 1 && gear <= PLANT_MAX_GEARS && speed_kmh > 0.5f) {
        float speed_mps = speed_kmh / 3.6f;
        float rr_force = PLANT_ROLLING_RESIST_COEFF * PLANT_VEHICLE_MASS * PLANT_GRAVITY;
        float aero_force = 0.5f * PLANT_AIR_DENSITY * PLANT_DRAG_COEFF
                          * PLANT_FRONTAL_AREA * speed_mps * speed_mps;
        float total_force = rr_force + aero_force;
        load += total_force * PLANT_WHEEL_RADIUS
                / (gear_ratios[gear] * PLANT_FINAL_DRIVE_RATIO);
    }

    if (throttle < 2.0f && rpm > PLANT_RPM_IDLE + 50.0f) {
        load += PLANT_ENGINE_BRAKE_COEFF * rpm;
    }

    return load;
}

/* ==================================================================
 *  Inertie effective incluant la masse véhicule réfléchie
 * ================================================================== */

float engine_plant_effective_inertia(uint8_t gear)
{
    if (gear < 1 || gear > PLANT_MAX_GEARS) return PLANT_ENGINE_INERTIA;
    float reflected = (PLANT_VEHICLE_MASS * PLANT_WHEEL_RADIUS * PLANT_WHEEL_RADIUS)
                    / (gear_ratios[gear] * gear_ratios[gear]
                    * PLANT_FINAL_DRIVE_RATIO * PLANT_FINAL_DRIVE_RATIO);
    return PLANT_ENGINE_INERTIA + reflected;
}

/* ==================================================================
 *  Conversions cinématiques vitesse / régime
 * ================================================================== */

float engine_plant_rpm_to_speed(float rpm, uint8_t gear)
{
    if (gear < 1 || gear > PLANT_MAX_GEARS) return 0.0f;
    return rpm * 2.0f * 3.14159f * PLANT_WHEEL_RADIUS * 60.0f
           / (gear_ratios[gear] * PLANT_FINAL_DRIVE_RATIO * 1000.0f);
}

float engine_plant_speed_to_rpm(float speed_kmh, uint8_t gear)
{
    if (gear < 1 || gear > PLANT_MAX_GEARS || speed_kmh < 0.1f) return PLANT_RPM_IDLE;
    return speed_kmh * gear_ratios[gear] * PLANT_FINAL_DRIVE_RATIO * 1000.0f
           / (2.0f * 3.14159f * PLANT_WHEEL_RADIUS * 60.0f);
}

/* ==================================================================
 *  Modèle thermique
 * ================================================================== */

float engine_plant_compute_thermal(float power_kw, float current_temp,
                                   float fan_pwm, float dt)
{
    if (power_kw < 0.0f) power_kw = 0.0f;

    float heat_generated = power_kw * PLANT_TEMP_HEAT_COEFF;
    float cooling = PLANT_BASE_COOLING + (fan_pwm / 100.0f) * PLANT_FAN_COOLING_MAX;

    if (current_temp > PLANT_THERMOSTAT_OPEN_TEMP) {
        cooling *= PLANT_THERMOSTAT_MULT;
    }

    float heat_dissipated = (current_temp - PLANT_TEMP_AMBIENT) * cooling;
    if (heat_dissipated < 0.0f) heat_dissipated = 0.0f;

    return current_temp + (heat_generated - heat_dissipated) * dt;
}

/* ==================================================================
 *  Pression d'huile
 * ================================================================== */

float engine_plant_compute_oil_pressure(float rpm, float current_temp,
                                        float dt, float current_oil_press)
{
    float temp_factor = (current_temp - PLANT_TEMP_AMBIENT) * PLANT_OIL_PRESS_TEMP_FACTOR;
    if (temp_factor < 0.0f) temp_factor = 0.0f;
    float target = PLANT_OIL_PRESS_BASE
                 + (rpm / (float)PLANT_RPM_REDLINE) * PLANT_OIL_PRESS_RPM_FACTOR
                 - temp_factor;
    if (target < 0.1f) target = 0.1f;

    float new_press = current_oil_press + (target - current_oil_press) * 2.0f * dt;
    if (new_press < 0.0f) new_press = 0.0f;
    return new_press;
}

/* ==================================================================
 *  Pression carburant (Common Rail)
 * ================================================================== */

float engine_plant_compute_fuel_pressure(float rpm, float dt,
                                         float current_fuel_press)
{
    float target = 0.3f + (rpm / (float)PLANT_RPM_REDLINE) * 4.0f;
    float new_press = current_fuel_press + (target - current_fuel_press) * 2.0f * dt;
    if (new_press < 0.0f) new_press = 0.0f;
    return new_press;
}

/* ==================================================================
 *  Consommation carburant
 *  Retourne le nouvel accumulateur et décrémente fuel_level si
 *  l'accumulateur atteint 1.0.
 * ================================================================== */

float engine_plant_compute_fuel_consumption(float power_kw,
                                            float effective_throttle,
                                            float dt, float fuel_accum,
                                            uint8_t *fuel_level)
{
    float idle_fuel = (effective_throttle < 2.0f) ? PLANT_IDLE_FUEL_RATE : 0.0f;
    fuel_accum += (idle_fuel + PLANT_FUEL_POWER_COEFF * power_kw) * dt;
    if (fuel_accum >= 1.0f) {
        if (*fuel_level > 0) (*fuel_level)--;
        fuel_accum -= 1.0f;
    }
    return fuel_accum;
}

/* ==================================================================
 *  Modèle d'alternateur
 *  Puissance délivrée en fonction du régime moteur.
 *  Courbe typique alternateur 14V 100A :
 *    - Ralenti (750 tr/min)  → ~200 W
 *    - Montée linéaire jusqu'à ~2500 tr/min → 1400 W (saturation)
 * ================================================================== */

float engine_plant_compute_alternator_power(float rpm)
{
    if (rpm <= PLANT_RPM_IDLE)
        return ALTERNATOR_IDLE_POWER;
    if (rpm >= 2500.0f)
        return ALTERNATOR_MAX_POWER;

    float t = (rpm - (float)PLANT_RPM_IDLE) / (2500.0f - (float)PLANT_RPM_IDLE);
    return ALTERNATOR_IDLE_POWER + t * (ALTERNATOR_MAX_POWER - ALTERNATOR_IDLE_POWER);
}

/* ==================================================================
 *  Modèle de batterie (coulomb counting + tension à vide)
 *  Calcule le nouveau SoC, le courant net et la tension.
 *
 *  Sign convention:
 *    new_current > 0 → charge (courant qui entre dans la batterie)
 *    new_current < 0 → décharge (courant qui sort de la batterie)
 *
 *  Entrées :
 *    alt_power   — puissance alternateur (W, 0 si engine OFF)
 *    load_current — courant tiré par les charges (A, toujours ≥ 0)
 *    current_soc — état de charge actuel (0-100 %)
 *    current_temp — température batterie actuelle (°C)
 *    dt          — pas de temps (s)
 *  Sorties (pointeurs) :
 *    new_soc     — nouveau SoC (%)
 *    new_current — courant net (A, +charge, -décharge)
 *    new_voltage — tension batterie (V)
 * ================================================================== */

void engine_plant_compute_battery(float alt_power, float load_current,
                                  float current_soc, float current_temp,
                                  float dt, float *new_soc,
                                  float *new_current, float *new_voltage)
{
    /* Courant alternateur: plafonné à ALTERNATOR_MAX_CURRENT */
    float alt_current = alt_power / BATTERY_OCV_FULL;
    if (alt_current > ALTERNATOR_MAX_CURRENT)
        alt_current = ALTERNATOR_MAX_CURRENT;
    if (alt_current < 0.0f)
        alt_current = 0.0f;

    /* Courant max accepté par la batterie selon SOC (profile lead-acid):
     *   Courbe lisse continue — pas de steps:
     *     SOC  0%  → 60A (bulk)
     *     SOC 70%  → 15A
     *     SOC 80%  → 10A
     *     SOC 90%  → 4A
     *     SOC 100% → 0.5A (float)
     */
    float max_charge;
    if (current_soc < 70.0f) {
        max_charge = 60.0f - (current_soc / 70.0f) * 45.0f;
    } else {
        max_charge = 15.0f - ((current_soc - 70.0f) / 30.0f) * 14.5f;
    }
    if (max_charge < 0.5f) max_charge = 0.5f;

    /* Courant net dans la batterie (positif = charge) */
    float net_current;
    if (alt_current > load_current) {
        float raw_charge = alt_current - load_current;
        net_current = (raw_charge > max_charge) ? max_charge : raw_charge;
    } else {
        net_current = alt_current - load_current;
    }

    /* Mise à jour SoC (coulomb counting) */
    float capacity_as = BATTERY_CAPACITY_AH * 3600.0f;
    float soc_change = net_current * dt / capacity_as;
    float soc = current_soc + soc_change * 100.0f;
    if (soc < 0.0f) soc = 0.0f;
    if (soc > 100.0f) soc = 100.0f;

    /* Tension: OCV + I·R (positif = charge → tension monte) */
    float soc_norm = soc / 100.0f;
    float ocv = BATTERY_OCV_EMPTY + soc_norm * (BATTERY_OCV_FULL - BATTERY_OCV_EMPTY);
    float voltage = ocv + net_current * BATTERY_R_INTERNAL;

    *new_soc = soc;
    *new_current = net_current;
    *new_voltage = voltage;
}

/* ==================================================================
 *  Modèle thermique batterie
 *  La batterie chauffe par effet Joule (I²·R) et refroidit
 *  par convection vers l'air ambiant.
 * ================================================================== */

float engine_plant_compute_battery_temp(float power_loss, float current_temp, float dt)
{
    float heat = power_loss * dt;
    float cooling = (current_temp - PLANT_TEMP_AMBIENT) * BATTERY_COOLING_COEFF * dt;
    if (cooling < 0.0f) cooling = 0.0f;
    return current_temp + (heat - cooling) / BATTERY_THERMAL_MASS;
}
