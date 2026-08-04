/*
 * Plant engine — appcpu (Core 1)
 *
 * Pure physics of the engine plant, driven by the ECU on the procpu.
 * The ECU computes every control action (gear request, fan PWM, idle
 * torque offset) from the previous plant_telemetry and sends them back
 * in plant_cmd. This module only integrates the physical model
 * (torque -> RPM -> speed, thermal, battery, pressures) and applies
 * fault injections.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdbool.h>
#include <stdint.h>

#include "plant_engine.h"
#include "engine_plant.h"
#include "fault_injection.h"

#define PLANT_TICK_MS       20
#define DT_PLANT            ((float)PLANT_TICK_MS / 1000.0f)

/* ------------------------------------------------------------------
 *  Dynamique véhicule (physique)
 * ------------------------------------------------------------------ */
#define MAX_BRAKE_DECEL     25.0f
#define CREEP_THRESH        2.0f

/* ------------------------------------------------------------------
 *  État plant persistant entre les ticks
 * ------------------------------------------------------------------ */
static bool     plant_running = false;
static uint16_t seq_out = 0;

static float current_rpm    = PLANT_RPM_IDLE;
static float current_speed  = 0.0f;
static float current_temp   = PLANT_TEMP_AMBIENT;
static float oil_pressure   = 0.5f;
static float fuel_accum     = 0.0f;
static float fuel_pressure  = 3.0f;
static uint8_t fuel_level_truth = 50;
static float engine_torque  = 0.0f;
static float load_torque    = 0.0f;
static float fan_pwm        = 0.0f;

static float battery_soc      = 80.0f;
static float battery_voltage  = 12.6f;
static float battery_current  = 0.0f;
static float battery_temp     = PLANT_TEMP_AMBIENT;

static uint8_t auto_gear     = 1;

static void plant_reset(void)
{
    current_rpm      = PLANT_RPM_IDLE;
    current_speed    = 0.0f;
    current_temp     = PLANT_TEMP_AMBIENT;
    oil_pressure     = 0.5f;
    fuel_accum       = 0.0f;
    fuel_pressure    = 3.0f;
    fuel_level_truth = 50;
    engine_torque    = 0.0f;
    load_torque      = 0.0f;
    fan_pwm          = 0.0f;
    battery_soc      = 80.0f;
    battery_voltage  = 12.6f;
    battery_current  = 0.0f;
    battery_temp     = PLANT_TEMP_AMBIENT;
    auto_gear        = 1;
}

/* Gère une requête d'injection de panne émise par le ECU (procpu) */
static void handle_fault_request(const struct plant_cmd *cmd)
{
    if (cmd->fault_sig == 0xFF) {
        return;
    }
    fault_signal_t sig = (fault_signal_t)(cmd->fault_sig - 1);
    if (cmd->fault_duration == 0) {
        fault_inject_stop(sig);
    } else {
        fault_inject_start(sig, (fault_type_t)cmd->fault_type,
                           (uint16_t)cmd->fault_duration * 50,
                           cmd->fault_p1, cmd->fault_p2);
    }
}

void plant_engine_tick(const struct plant_cmd *cmd, struct plant_telemetry *tel)
{
    handle_fault_request(cmd);

    seq_out++;

    if (cmd->start == 0) {
        /* Moteur arrêté : ne pas faire tourner la physique (comportement
         * historique). La batterie conserve son dernier état (drain
         * parasite gelé) et les compteurs d'injection gèlent aussi. */
        if (plant_running) {
            plant_running = false;
        }
        tel->engine_rpm        = 0;
        tel->gear              = 1;
        tel->fuel_level        = 0;
        tel->running           = 0;
        tel->coolant_temp      = PLANT_TEMP_AMBIENT;
        tel->vehicle_speed     = 0.0f;
        tel->oil_pressure      = 0.0f;
        tel->battery_soc       = battery_soc;
        tel->battery_voltage   = battery_voltage;
        tel->battery_current   = battery_current;
        tel->battery_temp      = battery_temp;
        tel->throttle_effective = 0.0f;
        tel->brake_effective   = 0.0f;
        tel->faults_active     = 0;
        tel->seq               = seq_out;
        return;
    }

    if (!plant_running) {
        plant_reset();
        plant_running = true;
    }

    /* Inputs conducteur (raw pedal) */
    float throttle_raw = (float)cmd->throttle;
    float brake_val    = (float)cmd->brake;
    uint8_t mode       = cmd->drive_mode;

    float effective_throttle = throttle_raw;
    if (mode == PLANT_MODE_SPORT) effective_throttle *= 1.3f;
    if (effective_throttle > 100.0f) effective_throttle = 100.0f;

    /* Brake Override progressif */
    if (current_speed > 5.0f && brake_val > 0.0f) {
        if (brake_val >= 40.0f)
            effective_throttle = 0.0f;
        else
            effective_throttle *= (1.0f - brake_val / 40.0f);
    }

    /* Ventilateur demandé par le ECU (PID sur la télémétrie précédente) */
    fan_pwm = cmd->fan_pwm;
    if (fan_pwm < 0.0f) fan_pwm = 0.0f;
    if (fan_pwm > 100.0f) fan_pwm = 100.0f;

    /* --- Étape 1 : Couple moteur + couple de ralenti demandé par le ECU --- */
    engine_torque = engine_plant_compute_engine_torque(current_rpm, effective_throttle);
    engine_torque += cmd->torque_offset;

    /* --- Étape 2 : Couple de charge --- */
    load_torque = engine_plant_compute_load_torque(current_rpm, current_speed,
                                                  auto_gear, effective_throttle);

    /* --- Étape 3 : Couple net → RPM --- */
    float net_torque = engine_torque - load_torque;
    float inertia = engine_plant_effective_inertia(auto_gear);
    float alpha = net_torque / inertia;
    current_rpm += alpha * DT_PLANT * (60.0f / (2.0f * 3.14159f));

    if (current_rpm < PLANT_RPM_IDLE)
        current_rpm = PLANT_RPM_IDLE;
    if (current_rpm > PLANT_RPM_REDLINE)
        current_rpm = PLANT_RPM_REDLINE;

    /* --- Étape 4 : Changement de rapport demandé par le ECU ---
     *  La boîte engage le rapport demandé en conservant la vitesse
     *  véhicule (resynchronisation du régime moteur). */
    if (cmd->gear >= 1 && cmd->gear <= PLANT_MAX_GEARS && cmd->gear != auto_gear) {
        float speed_before = engine_plant_rpm_to_speed(current_rpm, auto_gear);
        auto_gear = cmd->gear;
        current_rpm = engine_plant_speed_to_rpm(speed_before, auto_gear);
        if (current_rpm > PLANT_RPM_REDLINE) current_rpm = PLANT_RPM_REDLINE;
        if (current_rpm < PLANT_RPM_IDLE) current_rpm = PLANT_RPM_IDLE;
    }

    /* --- Vitesse : cinématique si on accélère, inertiel sinon --- */
    if (cmd->throttle > 0) {
        current_speed = engine_plant_rpm_to_speed(current_rpm, auto_gear);
    } else {
        current_speed *= (1.0f - 0.15f * DT_PLANT);
        if (current_speed < 0.1f) current_speed = 0.0f;
    }

    /* --- Limiteur vitesse 220 km/h --- */
    if (current_speed > 220.0f)
        current_speed = 220.0f;

    /* --- Freinage --- */
    if (brake_val >= 100.0f)
        current_speed = 0.0f;
    else {
        current_speed -= (brake_val / 100.0f) * MAX_BRAKE_DECEL * DT_PLANT;
        if (current_speed < 0.0f) current_speed = 0.0f;
    }

    /* --- Anti-creep --- */
    if (cmd->throttle == 0 && current_speed < CREEP_THRESH)
        current_speed = 0.0f;

    /* Resynchronisation RPM après freinage */
    if (current_speed > 0.5f) {
        float target_rpm = engine_plant_speed_to_rpm(current_speed, auto_gear);
        if (target_rpm < PLANT_RPM_IDLE) target_rpm = PLANT_RPM_IDLE;
        current_rpm += (target_rpm - current_rpm) * 0.3f;
    } else {
        current_rpm = PLANT_RPM_IDLE;
        auto_gear = 1;
    }

    /* --- Modèle thermique (ventilateur déjà demandé par le ECU) --- */
    {
        float power_kw = (engine_torque * current_rpm) / 9549.0f;
        current_temp = engine_plant_compute_thermal(power_kw, current_temp, fan_pwm, DT_PLANT);
    }

    /* --- Pression d'huile --- */
    oil_pressure = engine_plant_compute_oil_pressure(current_rpm, current_temp, DT_PLANT, oil_pressure);

    /* --- Pression carburant --- */
    fuel_pressure = engine_plant_compute_fuel_pressure(current_rpm, DT_PLANT, fuel_pressure);

    /* --- Consommation --- */
    if (fuel_level_truth > 0) {
        float power_kw = (engine_torque * current_rpm) / 9549.0f;
        if (power_kw < 0.0f) power_kw = 0.0f;
        float idle_fuel = (effective_throttle < 2.0f) ? PLANT_IDLE_FUEL_RATE : 0.0f;
        fuel_accum += (idle_fuel + PLANT_FUEL_POWER_COEFF * power_kw) * DT_PLANT;
        if (fuel_accum >= 1.0f) {
            if (fuel_level_truth > 0) fuel_level_truth--;
            fuel_accum -= 1.0f;
        }
    }

    if (fuel_level_truth == 10) {
        fuel_level_truth = 50;
    }

    /* --- Batterie (alternateur + charge + SOC + tension + temp) --- */
    {
        float alt_power = engine_plant_compute_alternator_power(current_rpm);

        float load_current;
        if (current_speed > 5.0f) {
            load_current = BATTERY_DRIVING_LOAD_A;
        } else {
            load_current = BATTERY_BASE_LOAD_A;
        }

        float new_soc, new_current, new_voltage;
        engine_plant_compute_battery(alt_power, load_current,
                                     battery_soc, battery_temp,
                                     DT_PLANT, &new_soc,
                                     &new_current, &new_voltage);
        battery_soc     = new_soc;
        battery_current = new_current;
        battery_voltage = new_voltage;

        /* Thermique batterie: I²·R losses */
        float power_loss = battery_current * battery_current * BATTERY_R_INTERNAL;
        battery_temp = engine_plant_compute_battery_temp(power_loss, battery_temp, DT_PLANT);
    }

    /* --- Overrides fault injection sur les valeurs reportées --- */
    float temp_reported = current_temp;
    {
        float tmp_f;
        tmp_f = current_rpm;
        fault_inject_apply(INJECT_RPM, &tmp_f);
        current_rpm = tmp_f;

        fault_inject_apply(INJECT_TEMP, &temp_reported);

        tmp_f = current_speed;
        fault_inject_apply(INJECT_SPEED, &tmp_f);
        current_speed = tmp_f;

        tmp_f = oil_pressure;
        fault_inject_apply(INJECT_OIL_PRESSURE, &tmp_f);
        oil_pressure = tmp_f;
    }
    float fuel_level_reported = (float)fuel_level_truth;
    fault_inject_apply(INJECT_FUEL_LEVEL, &fuel_level_reported);
    uint8_t fuel_level_out = (uint8_t)fuel_level_reported;

    float batt_soc_reported     = battery_soc;
    float batt_voltage_reported = battery_voltage;
    float batt_current_reported = battery_current;
    float batt_temp_reported    = battery_temp;
    fault_inject_apply(INJECT_BATT_SOC,     &batt_soc_reported);
    fault_inject_apply(INJECT_BATT_VOLTAGE, &batt_voltage_reported);
    fault_inject_apply(INJECT_BATT_CURRENT, &batt_current_reported);
    fault_inject_apply(INJECT_BATT_TEMP,    &batt_temp_reported);

    /* --- Télémétrie vers ECU --- */
    tel->engine_rpm        = (uint16_t)current_rpm;
    tel->gear              = auto_gear;
    tel->fuel_level        = fuel_level_out;
    tel->running           = 1;
    tel->coolant_temp      = temp_reported;
    tel->vehicle_speed     = current_speed;
    tel->oil_pressure      = oil_pressure;
    tel->battery_soc       = batt_soc_reported;
    tel->battery_voltage   = batt_voltage_reported;
    tel->battery_current   = batt_current_reported;
    tel->battery_temp      = batt_temp_reported;
    tel->throttle_effective = effective_throttle;
    tel->brake_effective   = brake_val;
    tel->faults_active     = 0;
    for (int i = 0; i < INJECT_COUNT; i++) {
        if (fault_inject_is_active((uint8_t)i + 1)) {
            tel->faults_active |= (uint16_t)(1u << i);
        }
    }
    tel->seq               = seq_out;

    fault_inject_tick();
}
