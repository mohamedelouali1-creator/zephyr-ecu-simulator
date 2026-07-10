#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <math.h>

#include "engine_model.h"
#include "dem.h"
#include "state_vector.h"

#define ENGINE_STACK_SIZE   2048
#define ENGINE_PRIORITY     K_PRIO_PREEMPT(5)
#define ENGINE_TICK_MS      100
#define DT                  ((float)ENGINE_TICK_MS / 1000.0f)

#define RPM_IDLE            750
#define RPM_REDLINE         5000
#define TEMP_AMBIENT        25.0f
#define THERMOSTAT_OPEN_TEMP 90.0f
#define FAN_ON_TEMP         98.0f

#define UPSHIFT_RPM         3200.0f
#define DOWNSHIFT_RPM       1300.0f

#define MAX_BRAKE_DECEL     25.0f
#define BRAKE_LIGHT_THRESH  5.0f

/* ------------------------------------------------------------------
 * Rapports de boîte Peugeot 508 (6 vitesses BVM/BVA)
 * Final drive: 3.15 - rapport de pont typique
 * ------------------------------------------------------------------ */
static const float gear_ratios[7] = {
    0.0f, 3.54f, 2.05f, 1.32f, 0.97f, 0.77f, 0.62f
};
#define MAX_GEARS 6

/* ------------------------------------------------------------------
 * Constantes physiques du véhicule et du moteur
 * ------------------------------------------------------------------ */
#define MAX_ENGINE_TORQUE    380.0f    /* Nm - 2.0 BlueHDi Peugeot 508 */
#define ENGINE_INERTIA       0.18f     /* kg·m² - inertie moteur + volant moteur simplifiée */
#define VEHICLE_MASS         1500.0f   /* kg - masse à vide Peugeot 508 */
#define WHEEL_RADIUS         0.33f     /* m - rayon sous charge pneu 215/55R17 */
#define FINAL_DRIVE_RATIO    3.15f     /* rapport de pont */

/* Résistances à l'avancement */
#define ROLLING_RESIST_COEFF 0.012f    /* Crr - résistance au roulement pneus tourisme */
#define DRAG_COEFF           0.28f     /* Cd - Peugeot 508 */
#define FRONTAL_AREA         2.30f     /* m² - surface frontale */
#define AIR_DENSITY          1.225f    /* kg/m³ - masse volumique air au niveau mer */
#define GRAVITY              9.81f     /* m/s² */
#define ENGINE_BRAKE_COEFF   0.010f    /* Nm/(RPM) - frein moteur quand accélérateur relâché */
#define ENGINE_FRICTION      0.008f    /* Nm/(RPM) - frottements internes moteur */

/* Cartographie de changement de rapport variable selon le throttle */
static float get_upshift_rpm(float throttle)
{
    if (throttle < 20.0f) return 1800.0f;
    if (throttle < 40.0f) return 2000.0f + (throttle - 20.0f) * 25.0f;
    if (throttle < 70.0f) return 2500.0f + (throttle - 40.0f) * 33.0f;
    return 3500.0f + (throttle - 70.0f) * 50.0f;
}

/* Inertie effective incluant la masse véhicule réfléchie */
static float effective_inertia(uint8_t gear)
{
    if (gear < 1 || gear > MAX_GEARS) return ENGINE_INERTIA;
    float reflected = (VEHICLE_MASS * WHEEL_RADIUS * WHEEL_RADIUS)
                    / (gear_ratios[gear] * gear_ratios[gear]
                    * FINAL_DRIVE_RATIO * FINAL_DRIVE_RATIO);
    return ENGINE_INERTIA + reflected;
}

/* PID régulation de ralenti - cible 750 RPM, agit sur le couple moteur */
#define IDLE_TARGET_RPM      750.0f
#define IDLE_THROTTLE_THRESH 5.0f      /* % seuil pour activation du PID */
#define IDLE_SPEED_THRESH    3.0f      /* km/h seuil vitesse pour activation */
#define CREEP_THRESH         2.0f      /* km/h seuil anti-rampage à l'arrêt */
#define IDLE_KP              0.15f
#define IDLE_KI              0.10f
#define IDLE_KD              0.005f
#define IDLE_TORQUE_MAX      60.0f     /* Nm - correction max du PID ralenti */

/* PID ventilateur progressif - cible 92°C, sortie PWM 0-100% */
#define FAN_TARGET_TEMP      92.0f
#define FAN_KP               8.0f
#define FAN_KI               1.0f
#define FAN_KD               0.5f
#define FAN_HYSTERESIS       2.0f      /* °C - seuil d'arrêt sous la cible */

/* Modèle thermique simplifié */
#define TEMP_HEAT_COEFF      0.020f    /* facteur de chauffe par kW de puissance moteur */
#define BASE_COOLING         0.0030f   /* coefficient de refroidissement naturel */
#define THERMOSTAT_MULT      4.0f      /* multiplication du refroidissement thermostat ouvert */
#define FAN_COOLING_MAX      0.008f    /* refroidissement max ventilateur ajouté */

/* Consommation carburant basée sur puissance moteur */
#define FUEL_POWER_COEFF     1.5e-4f   /* consommation par kW par tick */
#define IDLE_FUEL_RATE       0.003f    /* consommation ralenti par tick */

/* Pression d'huile */
#define OIL_PRESS_BASE       0.3f      /* bar - pression minimale */
#define OIL_PRESS_RPM_FACTOR 4.5f      /* bar - facteur de régime (à 5000 RPM) */
#define OIL_PRESS_TEMP_FACTOR 0.004f   /* bar/°C - perte de pression avec la température */

static bool engine_started = false;
static float current_rpm = RPM_IDLE;
static float current_speed = 0.0f;
static float current_temp = TEMP_AMBIENT;
static uint8_t current_gear = 1;
static float throttle_pedal = 35.0f;
static float brake_pedal = 0.0f;

static bool rpm_trouble_active = false;
static bool temp_trouble_active = false;

/* Flags d'injection de défauts */
static bool fuel_press_fault_active = false;
static bool vss_fault_active = false;
static bool fuel_level_fault_active = false;
static bool oil_press_fault_active = false;

static uint8_t gear_cooldown = 0;
static float oil_pressure = 0.5f;
static float fuel_accum = 0.0f;
static float fuel_pressure = 3.0f;      /* Pression carburant (bar) normale ~3 bar */
static uint8_t saved_fuel_level = 50;   /* Niveau avant injection défaut */


/* Couple moteur instantané (Nm) - calculé à partir de l'accélérateur et du régime */
static float engine_torque = 0.0f;

/* Couple de charge/résistance (Nm) - somme des résistances ramenées au moteur */
static float load_torque = 0.0f;

/* PWM ventilateur (0-100%) - commande progressive par PID */
static float fan_pwm = 0.0f;

/* Termes intégrateurs et erreurs précédentes des PID */
static float idle_pid_integral = 0.0f;
static float idle_pid_prev_error = 0.0f;
static float fan_pid_integral = 0.0f;
static float fan_pid_prev_error = 0.0f;

/* ==================================================================
 *  Modèle de couple moteur
 *  Courbe réaliste inspirée du 2.0 BlueHDi 180 (Peugeot 508)
 *  - Faible au ralenti (~10% du max)
 *  - Maximum entre 2200 et 2500 RPM
 *  - Décroissance progressive après 4000 RPM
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
    // 35% pédale → 17.6% couple (équilibre ~77 km/h en 4ᵉ)
    // 100% → 100% (220 km/h)
    // f = n^k avec k = log(0.176)/log(0.35) ≈ 1.7
    // Approximation polynomiale : n^(1.7) ≈ n² × (1/n^0.3)
    // Simplifié par deux segments linéaires :
    if (n <= 0.35f)
        return n * (0.176f / 0.35f);
    return 0.176f + (n - 0.35f) * (1.0f - 0.176f) / 0.65f;
}

static float compute_engine_torque(float rpm, float throttle)
{
    if (rpm < 1.0f) rpm = RPM_IDLE;
    float shape = torque_shape(rpm);
    return MAX_ENGINE_TORQUE * throttle_to_torque_factor(throttle) * shape;
}

/* ==================================================================
 *  Couple de charge (résistances ramenées au moteur)
 *  Inclut frottements internes, résistance roulement, traînée aéro,
 *  et frein moteur lorsque l'accélérateur est relâché
 * ================================================================== */

static float compute_load_torque(float rpm, float speed, uint8_t gear, float throttle)
{
    float load = 0.0f;

    /* Frottements internes moteur (toujours présents) */
    load += ENGINE_FRICTION * rpm;

    if (gear >= 1 && gear <= MAX_GEARS && speed > 0.5f) {
        float speed_mps = speed / 3.6f;

        /* Résistance au roulement (force constante) */
        float rr_force = ROLLING_RESIST_COEFF * VEHICLE_MASS * GRAVITY;

        /* Traînée aérodynamique (proportionnelle à v²) */
        float aero_force = 0.5f * AIR_DENSITY * DRAG_COEFF * FRONTAL_AREA
                           * speed_mps * speed_mps;

        /* Force totale -> couple à la roue -> couple ramené au moteur */
        float total_force = rr_force + aero_force;
        load += total_force * WHEEL_RADIUS / (gear_ratios[gear] * FINAL_DRIVE_RATIO);
    }

    /* Frein moteur : quand l'accélérateur est relâché et le régime > ralenti */
    if (throttle < 2.0f && rpm > RPM_IDLE + 50.0f) {
        load += ENGINE_BRAKE_COEFF * rpm;
    }

    return load;
}

/* ==================================================================
 *  Conversions cinématiques vitesse / régime
 *  Basées sur : rapport de boîte, rapport de pont, rayon de roue
 * ================================================================== */

static float rpm_to_speed(float rpm, uint8_t gear)
{
    if (gear < 1 || gear > MAX_GEARS) return 0.0f;
    return rpm * 2.0f * 3.14159f * WHEEL_RADIUS * 60.0f
           / (gear_ratios[gear] * FINAL_DRIVE_RATIO * 1000.0f);
}

static float speed_to_rpm(float speed, uint8_t gear)
{
    if (gear < 1 || gear > MAX_GEARS || speed < 0.1f) return RPM_IDLE;
    return speed * gear_ratios[gear] * FINAL_DRIVE_RATIO * 1000.0f
           / (2.0f * 3.14159f * WHEEL_RADIUS * 60.0f);
}

/* ==================================================================
 *  PID régulation de ralenti
 *  Cible : 750 RPM
 *  Sortie : correction de couple (Nm) ajoutée au couple moteur
 *  Actif uniquement quand : faible accélérateur ET vitesse quasi nulle
 * ================================================================== */

static float idle_pid_control(float rpm, float dt)
{
    float error = IDLE_TARGET_RPM - rpm;

    float p_term = IDLE_KP * error;

    idle_pid_integral += error * dt;
    if (idle_pid_integral >  IDLE_TORQUE_MAX / IDLE_KI)
        idle_pid_integral =  IDLE_TORQUE_MAX / IDLE_KI;
    if (idle_pid_integral < -IDLE_TORQUE_MAX / IDLE_KI)
        idle_pid_integral = -IDLE_TORQUE_MAX / IDLE_KI;
    float i_term = IDLE_KI * idle_pid_integral;

    float d_term = IDLE_KD * (error - idle_pid_prev_error) / dt;
    idle_pid_prev_error = error;

    float output = p_term + i_term + d_term;

    if (output >  IDLE_TORQUE_MAX) output =  IDLE_TORQUE_MAX;
    if (output < -IDLE_TORQUE_MAX) output = -IDLE_TORQUE_MAX;

    return output;
}

/* ==================================================================
 *  PID ventilateur progressif (PWM)
 *  Cible : 92°C
 *  Sortie : rapport cyclique 0-100%
 *  Hystérésis : si T < cible - 2°C, ventilateur arrêté
 * ================================================================== */

static float fan_pid_control(float temp, float dt)
{
    float error = temp - FAN_TARGET_TEMP;

    if (error < -FAN_HYSTERESIS) {
        fan_pid_integral = 0.0f;
        fan_pid_prev_error = 0.0f;
        return 0.0f;
    }

    float p_term = FAN_KP * error;

    fan_pid_integral += error * dt;
    if (fan_pid_integral > 100.0f / FAN_KI)
        fan_pid_integral = 100.0f / FAN_KI;
    if (fan_pid_integral < 0.0f)
        fan_pid_integral = 0.0f;
    float i_term = FAN_KI * fan_pid_integral;

    float d_term = FAN_KD * (error - fan_pid_prev_error) / dt;
    fan_pid_prev_error = error;

    float output = p_term + i_term + d_term;

    if (output > 100.0f) output = 100.0f;
    if (output < 0.0f)   output = 0.0f;

    return output;
}

/* ==================================================================
 *  Fin des nouvelles fonctions du modèle physique
 * ================================================================== */

K_THREAD_STACK_DEFINE(engine_stack, ENGINE_STACK_SIZE);
static struct k_thread engine_thread;

void engine_model_start(void)
{
    if (!engine_started) {
        dem_start_new_cycle();

        current_rpm = RPM_IDLE;
        current_temp = TEMP_AMBIENT;
        current_gear = 1;
        oil_pressure = 0.5f;
        fuel_accum = 0.0f;
        fuel_pressure = 3.0f;

        /* Initialisation des variables du modèle physique */
        engine_torque = 0.0f;
        load_torque = 0.0f;
        fan_pwm = 0.0f;
        idle_pid_integral = 0.0f;
        idle_pid_prev_error = 0.0f;
        fan_pid_integral = 0.0f;
        fan_pid_prev_error = 0.0f;
    }
    engine_started = true;
    printk("[ENGINE] Started\n");
}

void engine_model_stop(void)
{
    engine_started = false;
    current_rpm   = 0.0f;
    current_speed = 0.0f;
    current_temp  = TEMP_AMBIENT;

    ecu_state_set_rpm(0);
    ecu_state_set_speed(0.0f);
    ecu_state_set_temp(TEMP_AMBIENT);
    printk("[ENGINE] Stopped\n");
}

bool engine_model_is_running(void) { return engine_started; }

void engine_model_set_throttle(uint8_t percent)
{
    if (percent > 100) percent = 100;
    throttle_pedal = (float)percent;
    ecu_state_set_throttle_pedal(percent);
}
void engine_model_set_brake(uint8_t percent)
{
    if (percent > 100) percent = 100;
    brake_pedal = (float)percent;
    ecu_state_set_brake_pedal(percent);
}
void engine_model_set_drive_mode(drive_mode_t mode)
{
    ecu_state_set_drive_mode(mode);
}

/* ------------------------------------------------------------------
 *  Injection de défauts
 * ------------------------------------------------------------------ */
void engine_model_inject_fuel_press_fault(bool active)
{
    fuel_press_fault_active = active;
    printk("[INJECT] Fuel pressure fault %s\n", active ? "ON" : "OFF");
}
void engine_model_inject_vss_fault(bool active)
{
    vss_fault_active = active;
    printk("[INJECT] VSS fault %s\n", active ? "ON" : "OFF");
}
void engine_model_inject_fuel_level_fault(bool active)
{
    if (active) {
        saved_fuel_level = ecu_state_get_fuel_level();
        fuel_level_fault_active = true;
    } else {
        fuel_level_fault_active = false;
        ecu_state_set_fuel_level(saved_fuel_level);
    }
    printk("[INJECT] Fuel level fault %s\n", active ? "ON" : "OFF");
}
void engine_model_inject_oil_press_fault(bool active)
{
    oil_press_fault_active = active;
    printk("[INJECT] Oil pressure fault %s\n", active ? "ON" : "OFF");
}

void engine_model_inject_rpm_fault(bool active)
{
    rpm_trouble_active = active;
    printk("[INJECT] RPM fault %s\n", active ? "ON" : "OFF");
}

void engine_model_inject_temp_fault(bool active)
{
    temp_trouble_active = active;
    printk("[INJECT] Temp fault %s\n", active ? "ON" : "OFF");
}

/* ==================================================================
 *  Thread principal du simulateur moteur
 *  Exécuté à 100 ms (10 Hz)
 *
 *  Nouvelle chaîne de calcul :
 *    Accélérateur → Couple moteur → Couple net → Acc. angulaire → RPM
 *    RPM → Boîte/Pont/Roue → Vitesse véhicule
 *  Avec PID ralenti, résistances, frein moteur, thermique améliorée
 * ================================================================== */

static void engine_thread_entry(void *arg1, void *arg2, void *arg3)
{
    ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);

    while (1)
    {

        if (engine_started)
        {
            drive_mode_t mode = ecu_state_get_drive_mode();
            float brake_val = (float)ecu_state_get_brake_pedal();
            float effective_throttle = (float)ecu_state_get_throttle_pedal();
            if (mode == DRIVE_MODE_SPORT) effective_throttle *= 1.3f;
            if (effective_throttle > 100.0f) effective_throttle = 100.0f;

            /* Brake Override progressif : réduit le throttle quand le frein est pressé */
            if (current_speed > 5.0f && brake_val > 0.0f) {
                if (brake_val >= 40.0f) {
                    effective_throttle = 0.0f;
                } else {
                    float reduction = 1.0f - brake_val / 40.0f;
                    effective_throttle *= reduction;
                }
            }

            if (rpm_trouble_active) {
                /* Mode panne : RPM forcé (INCHANGÉ) */
                current_rpm = 7200.0f;
            } else {
                /* -------------------------------------------------------
                 * Nouveau calcul du régime par dynamique du couple
                 *  1. Couple moteur depuis accélérateur et régime
                 *  2. Correction PID ralenti si conditions remplies
                 *  3. Couple de charge (résistances + frein moteur)
                 *  4. Couple net → accélération angulaire → RPM
                 * ------------------------------------------------------- */

                /* Étape 1 : Couple moteur à partir de l'accélérateur */
                engine_torque = compute_engine_torque(current_rpm, effective_throttle);



                /* Étape 2 : PID ralenti (faible accélérateur + quasi-arrêt) */
                if (effective_throttle < IDLE_THROTTLE_THRESH
                    && current_speed < IDLE_SPEED_THRESH) {
                    engine_torque += idle_pid_control(current_rpm, DT);
                }

                /* Étape 3 : Couple de charge (frottements, aéro, roulement, frein moteur) */
                load_torque = compute_load_torque(current_rpm, current_speed,
                                                  current_gear, effective_throttle);

                /* Étape 4 : Couple net et accélération angulaire */
                float net_torque = engine_torque - load_torque;
                float inertia = effective_inertia(current_gear);
                float alpha = net_torque / inertia;

                /* Mise à jour du régime : α (rad/s²) → ΔRPM */
                current_rpm += alpha * DT * (60.0f / (2.0f * 3.14159f));

                /* Écrêtage du régime */
                if (current_rpm < RPM_IDLE && current_speed > 0.5f) {
                    current_rpm = RPM_IDLE;
                } else if (current_rpm < RPM_IDLE) {
                    current_rpm = RPM_IDLE;
                }
                if (current_rpm > RPM_REDLINE) current_rpm = RPM_REDLINE;
            }

            /* --- Gestion des rapports de boîte (adaptée aux nouveaux ratios) --- */
            if (gear_cooldown > 0) gear_cooldown--;
            if (!rpm_trouble_active && gear_cooldown == 0) {
                float upshift_rpm = get_upshift_rpm(effective_throttle);
                if (current_rpm > upshift_rpm && current_gear < MAX_GEARS) {
                    float speed_before = rpm_to_speed(current_rpm, current_gear);
                    current_gear++;
                    current_rpm = speed_to_rpm(speed_before, current_gear);
                    gear_cooldown = 10;
                } else if (current_rpm < DOWNSHIFT_RPM && current_gear > 1) {
                    float speed_before = rpm_to_speed(current_rpm, current_gear);
                    current_gear--;
                    current_rpm = speed_to_rpm(speed_before, current_gear);
                    gear_cooldown = 10;
                }
            }

            /* --- Vitesse : cinématique si on accélère, inertiel si on roule librement --- */
            if (ecu_state_get_throttle_pedal() > 0) {
                current_speed = rpm_to_speed(current_rpm, current_gear);
            } else {
                current_speed *= (1.0f - 0.15f * DT);
                if (current_speed < 0.1f) current_speed = 0.0f;
            }

            /* --- Limiteur de vitesse à 220 km/h --- */
            if (current_speed > 220.0f)
                current_speed = 220.0f;

            /* --- Freinage : agit directement sur la vitesse --- */
            if (ecu_state_get_brake_pedal() >= 100) {
                current_speed = 0.0f;
            } else {
                current_speed -= ((float)ecu_state_get_brake_pedal() / 100.0f) * MAX_BRAKE_DECEL * DT;
                if (current_speed < 0.0f) current_speed = 0.0f;
            }

            /* --- Anti-creep : vitesse nulle si on n'accélère pas --- */
            if (ecu_state_get_throttle_pedal() == 0 && current_speed < CREEP_THRESH)
                current_speed = 0.0f;

            /* Resynchronisation RPM après freinage */
            if (current_speed > 0.5f) {
                float target_rpm = speed_to_rpm(current_speed, current_gear);
                if (target_rpm < RPM_IDLE) target_rpm = RPM_IDLE;
                current_rpm += (target_rpm - current_rpm) * 0.3f;
            } else {
                current_rpm = RPM_IDLE;
                current_gear = 1;
            }

            /* --- Modèle thermique amélioré --- *
             * Chauffage basé sur la puissance moteur (couple × régime)
             * Refroidissement : thermostat + ventilateur PWM progressif */
            if (temp_trouble_active) {
                current_temp = 220.0f;
            } else {
                /* Puissance moteur en kW (couple × régime / 9549) */
                float power_kw = (engine_torque * current_rpm) / 9549.0f;
                if (power_kw < 0.0f) power_kw = 0.0f;

                /* Chaleur générée proportionnelle à la puissance */
                float heat_generated = power_kw * TEMP_HEAT_COEFF;

                /* Coefficient de refroidissement : base + ventilateur progressif */
                float cooling = BASE_COOLING + (fan_pwm / 100.0f) * FAN_COOLING_MAX;

                /* Thermostat : multiplie le refroidissement au-dessus de 90°C */
                if (current_temp > THERMOSTAT_OPEN_TEMP) {
                    cooling *= THERMOSTAT_MULT;
                }

                float heat_dissipated = (current_temp - TEMP_AMBIENT) * cooling;
                if (heat_dissipated < 0.0f) heat_dissipated = 0.0f;

                current_temp += (heat_generated - heat_dissipated) * DT;
            }

            /* --- Commande ventilateur progressif (PID) --- *
             * Cible 92°C, sortie PWM 0-100% */
            fan_pwm = fan_pid_control(current_temp, DT);

            /* --- Pression d'huile améliorée --- *
             * Dépend du régime et légèrement de la température */
            {
                float temp_factor = (current_temp - TEMP_AMBIENT) * OIL_PRESS_TEMP_FACTOR;
                if (temp_factor < 0.0f) temp_factor = 0.0f;
                float target_oil = OIL_PRESS_BASE
                                   + (current_rpm / (float)RPM_REDLINE) * OIL_PRESS_RPM_FACTOR
                                   - temp_factor;
                if (target_oil < 0.1f) target_oil = 0.1f;
                if (!oil_press_fault_active) {
                    oil_pressure += (target_oil - oil_pressure) * 2.0f * DT;
                    if (oil_pressure < 0.0f) oil_pressure = 0.0f;
                } else {
                    oil_pressure = 0.0f;
                }
                ecu_state_set_oil_pressure(oil_pressure);
            }

            /* --- Pression carburant --- *
             * Simule une pression de rampe commune (Common Rail) */
            {
                float target_fp = 0.3f + (current_rpm / (float)RPM_REDLINE) * 4.0f;
                if (fuel_press_fault_active) {
                    fuel_pressure = 0.0f;
                } else {
                    fuel_pressure += (target_fp - fuel_pressure) * 2.0f * DT;
                    if (fuel_pressure < 0.0f) fuel_pressure = 0.0f;
                }
                /* fuel_pressure n'est pas dans state_vector, sert uniquement au DTC */
            }

            /* --- Consommation carburant basée sur la puissance --- */
            if (ecu_state_get_fuel_level() > 0) {
                float power_kw = (engine_torque * current_rpm) / 9549.0f;
                if (power_kw < 0.0f) power_kw = 0.0f;
                /* Consommation = base ralenti + proportionnelle à la puissance */
                float idle_fuel = (effective_throttle < 2.0f) ? IDLE_FUEL_RATE : 0.0f;
                fuel_accum += (idle_fuel + FUEL_POWER_COEFF * power_kw) * DT;
                if (fuel_accum >= 1.0f) {
                    uint8_t fl = ecu_state_get_fuel_level();
                    if (fl > 0) ecu_state_set_fuel_level(fl - 1);
                    fuel_accum -= 1.0f;
                }
            }

            /* --- Écriture du vecteur d'état --- */
            ecu_state_set_rpm((uint16_t)current_rpm);
            ecu_state_set_speed(vss_fault_active ? 0.0f : current_speed);
            ecu_state_set_temp(current_temp);
            ecu_state_set_gear(current_gear);

            /* --- Override supplémentaire capteurs injectés --- */
            if (fuel_level_fault_active)
                ecu_state_set_fuel_level(0);

            /* --- Diagnostic DEM --- */
            bool rpm_failed = (current_rpm > ENGINE_RPM_THRESHOLD);
            dem_report_event(0x021900, 0x00, rpm_failed);

            bool temp_failed = (current_temp > ENGINE_TEMP_THRESHOLD);
            dem_report_event(0x021700, 0x00, temp_failed);

            /* DTCs injectables */
            dem_report_event(DTC_FUEL_PRESS, 0x00, fuel_press_fault_active);
            dem_report_event(DTC_VSS,        0x00, vss_fault_active);
            dem_report_event(DTC_FUEL_LEVEL, 0x00, fuel_level_fault_active);
            dem_report_event(DTC_OIL_PRESS,  0x00, oil_press_fault_active);

            //printk("[ENGINE] Mode:%d | Gear:%d | RPM:%4.0f | Speed:%3.1f km/h | Temp:%3.1f C\n",
            //        mode, current_gear, current_rpm, current_speed, current_temp);

            if (rpm_trouble_active || temp_trouble_active ||
                fuel_press_fault_active || vss_fault_active ||
                fuel_level_fault_active || oil_press_fault_active) {
                printk("[INJECT] RPM:%4.0f Temp:%3.1fC %s%s%s%s%s%s\n",
                       (double)current_rpm, (double)current_temp,
                       rpm_trouble_active       ? " RPM_FAULT" : "",
                       temp_trouble_active      ? " TEMP_FAULT" : "",
                       fuel_press_fault_active  ? " FUEL_PRESS" : "",
                       vss_fault_active         ? " VSS" : "",
                       fuel_level_fault_active   ? " FUEL_LEVEL" : "",
                       oil_press_fault_active   ? " OIL_PRESS" : "");
            }
        }
        k_msleep(ENGINE_TICK_MS);
    }
}

void engine_model_start_thread(void)
{
    static bool thread_created = false;
    if (thread_created) {
        printk("[ENGINE] Thread already running, skipping creation.\n");
        return;
    }
    thread_created = true;

    k_thread_create(
        &engine_thread,
        engine_stack,
        K_THREAD_STACK_SIZEOF(engine_stack),
        engine_thread_entry,
        NULL, NULL, NULL,
        ENGINE_PRIORITY,
        0,
        K_NO_WAIT);
    k_thread_name_set(&engine_thread, "engine_sim");
    printk("[ENGINE] Thread cree et demarre.\n");
}
