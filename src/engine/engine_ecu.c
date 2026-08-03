#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/zbus/zbus.h>
#include <string.h>
#if defined(CONFIG_WIFI)
#include <zephyr/net/net_if.h>
#include <zephyr/net/wifi_mgmt.h>
#endif

#include "engine_ecu.h"
#include "engine_plant.h"
#include "fault_injection.h"
#include "state_vector.h"
#include "../diag/dem.h"
#include "../led/led_rgb.h"

/* ------------------------------------------------------------------
 *  Thread configuration
 * ------------------------------------------------------------------ */
#define ECU_STACK_SIZE      2048
#define ENGINE_STACK_SIZE   2048
#define ECU_PRIORITY        K_PRIO_PREEMPT(5)
#define ENGINE_PRIORITY     K_PRIO_PREEMPT(6)

#define ECU_TICK_MS         20
#define ENGINE_TICK_MS      20
#define DT_ECU              ((float)ECU_TICK_MS / 1000.0f)
#define DT_ENGINE           ((float)ENGINE_TICK_MS / 1000.0f)

/* ------------------------------------------------------------------
 *  Boîte de vitesses automatique
 * ------------------------------------------------------------------ */
#define MAX_BRAKE_DECEL     25.0f
#define DOWNSHIFT_RPM       1300.0f

/* Cartographie de changement de rapport variable selon le throttle */
static float get_upshift_rpm(float throttle)
{
    if (throttle < 20.0f) return 1800.0f;
    if (throttle < 40.0f) return 2000.0f + (throttle - 20.0f) * 25.0f;
    if (throttle < 70.0f) return 2500.0f + (throttle - 40.0f) * 33.0f;
    return 3500.0f + (throttle - 70.0f) * 50.0f;
}

/* PID régulation de ralenti (ENGINE — couplé à la plant) */
#define IDLE_TARGET_RPM      750.0f
#define IDLE_THROTTLE_THRESH 5.0f
#define IDLE_SPEED_THRESH    3.0f
#define CREEP_THRESH         2.0f
#define IDLE_KP              0.15f
#define IDLE_KI              0.10f
#define IDLE_KD              0.005f
#define IDLE_TORQUE_MAX      60.0f

/* PID ventilateur progressif (ENGINE — couplé au modèle thermique) */
#define FAN_TARGET_TEMP      92.0f
#define FAN_KP               8.0f
#define FAN_KI               1.0f
#define FAN_KD               0.5f
#define FAN_HYSTERESIS       2.0f

/* ------------------------------------------------------------------
 *  Flag partagé (écrit par API publique, lu par les 2 threads)
 * ------------------------------------------------------------------ */
static volatile bool engine_started = false;

/* ------------------------------------------------------------------
 *  Identité ECU (statique)
 * ------------------------------------------------------------------ */
static const char ecu_vin[18] = "VF38R5HZ0AS000001";
static const uint8_t ecu_mac[6] = {0x68, 0xB6, 0xB3, 0x3D, 0x75, 0xFC};

/* ------------------------------------------------------------------
 *  WiFi — connexion initiale + reconnexion
 * ------------------------------------------------------------------ */
#if defined(CONFIG_WIFI)
static struct k_sem wifi_connected_sem;
static char wifi_ssid_buf[33];
static char wifi_psk_buf[65];

static void wifi_event_handler(struct net_mgmt_event_callback *cb,
                                uint64_t mgmt_event, struct net_if *iface)
{
    if (mgmt_event == NET_EVENT_WIFI_CONNECT_RESULT)
        k_sem_give(&wifi_connected_sem);
}

static bool wifi_try_connect(const char *ssid, const char *psk)
{
    struct net_if *iface = net_if_get_default();
    if (!iface) { printk("[WiFi] No network interface\n"); return false; }

    strncpy(wifi_ssid_buf, ssid, sizeof(wifi_ssid_buf));
    strncpy(wifi_psk_buf, psk, sizeof(wifi_psk_buf));

    struct wifi_connect_req_params params = {
        .ssid = wifi_ssid_buf, .ssid_length = strlen(wifi_ssid_buf),
        .psk = wifi_psk_buf, .psk_length = strlen(wifi_psk_buf),
        .channel = WIFI_CHANNEL_ANY, .security = WIFI_SECURITY_TYPE_PSK,
    };

    struct net_mgmt_event_callback wifi_cb;
    net_mgmt_init_event_callback(&wifi_cb, wifi_event_handler,
                                  NET_EVENT_WIFI_CONNECT_RESULT);
    net_mgmt_add_event_callback(&wifi_cb);
    k_sem_init(&wifi_connected_sem, 0, 1);

    printk("[WiFi] Connecting to '%s'...\n", params.ssid);
    int ret = net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &params, sizeof(params));
    if (ret != 0) {
        printk("[WiFi] Connection request failed: %d\n", ret);
        net_mgmt_del_event_callback(&wifi_cb);
        return false;
    }
    if (k_sem_take(&wifi_connected_sem, K_SECONDS(15)) == 0) {
        printk("[WiFi] Connected successfully to '%s'\n", ssid);
        led_rgb_set_wifi_ok(true);

        /* Print IP address */
        struct net_if *iface = net_if_get_default();
        if (iface) {
            struct in_addr ip_addr;
            struct in_addr *got = net_if_ipv4_get_global_addr(
                iface, NET_ADDR_PREFERRED);
            if (got) {
                memcpy(&ip_addr, got, sizeof(ip_addr));
                printk("[WiFi] IP address: %d.%d.%d.%d\n",
                       ip_addr.s_addr & 0xFF,
                       (ip_addr.s_addr >> 8) & 0xFF,
                       (ip_addr.s_addr >> 16) & 0xFF,
                       (ip_addr.s_addr >> 24) & 0xFF);
            } else {
                printk("[WiFi] No IP address assigned yet\n");
            }
        }

        net_mgmt_del_event_callback(&wifi_cb);
        return true;
    }

    printk("[WiFi] Connection timeout to '%s', disconnecting...\n", ssid);
    led_rgb_set_wifi_ok(false);
    net_mgmt_del_event_callback(&wifi_cb);
    net_mgmt(NET_REQUEST_WIFI_DISCONNECT, iface, NULL, 0);
    k_sleep(K_MSEC(500));
    return false;
}

static void wifi_connect_and_wait(void)
{
    printk("[WiFi] Trying 'ZTE_2.4G_bpaqdR' first...\n");
    if (wifi_try_connect("ZTE_2.4G_bpaqdR", "@@ELOUALI1970"))
        return;
    printk("[WiFi] ZTE failed, trying 'Slaoui'...\n");
    if (wifi_try_connect("Slaoui", "11072004"))
        return;
    printk("[WiFi] All WiFi networks failed\n");
}

static struct k_work_delayable wifi_reconnect_work;

static void wifi_reconnect_handler(struct k_work *work)
{
    printk("[WiFi] Reconnecting...\n");
    led_rgb_set_wifi_ok(false);
    struct net_if *iface = net_if_get_default();
    if (!iface) return;

    net_mgmt(NET_REQUEST_WIFI_DISCONNECT, iface, NULL, 0);
    k_sleep(K_MSEC(200));

    printk("[WiFi] Reconnecting: trying 'ZTE_2.4G_bpaqdR'...\n");
    if (wifi_try_connect("ZTE_2.4G_bpaqdR", "@@ELOUALI1970"))
        return;
    printk("[WiFi] ZTE reconnect failed, trying 'Slaoui'...\n");
    wifi_try_connect("Slaoui", "11072004");
}

void wifi_reconnect_request(void)
{
    k_work_schedule(&wifi_reconnect_work, K_MSEC(500));
}
#else
void wifi_reconnect_request(void) { }
#endif

/* ==================================================================
 *  PID régulation de ralenti (ENGINE thread)
 * ================================================================== */
static float idle_pid_control(float rpm, float *integral, float *prev_error, float dt)
{
    float error = IDLE_TARGET_RPM - rpm;
    float p_term = IDLE_KP * error;
    *integral += error * dt;
    if (*integral >  IDLE_TORQUE_MAX / IDLE_KI) *integral =  IDLE_TORQUE_MAX / IDLE_KI;
    if (*integral < -IDLE_TORQUE_MAX / IDLE_KI) *integral = -IDLE_TORQUE_MAX / IDLE_KI;
    float i_term = IDLE_KI * (*integral);
    float d_term = IDLE_KD * (error - *prev_error) / dt;
    *prev_error = error;
    float output = p_term + i_term + d_term;
    if (output >  IDLE_TORQUE_MAX) output =  IDLE_TORQUE_MAX;
    if (output < -IDLE_TORQUE_MAX) output = -IDLE_TORQUE_MAX;
    return output;
}

/* ==================================================================
 *  PID ventilateur progressif (ENGINE thread)
 * ================================================================== */
static float fan_pid_control(float temp, float *integral, float *prev_error, float dt)
{
    float error = temp - FAN_TARGET_TEMP;
    if (error < -FAN_HYSTERESIS) { *integral = 0.0f; *prev_error = 0.0f; return 0.0f; }
    float p_term = FAN_KP * error;
    *integral += error * dt;
    if (*integral > 100.0f / FAN_KI) *integral = 100.0f / FAN_KI;
    if (*integral < 0.0f) *integral = 0.0f;
    float i_term = FAN_KI * (*integral);
    float d_term = FAN_KD * (error - *prev_error) / dt;
    *prev_error = error;
    float output = p_term + i_term + d_term;
    if (output > 100.0f) output = 100.0f;
    if (output < 0.0f)   output = 0.0f;
    return output;
}

/* ==================================================================
 *  API publique (interface engine_model_* conservée)
 * ================================================================== */

void engine_model_start(void)
{
    if (!engine_started) {
        /* Initialiser le canal actionneurs */
        actuator_cmd_t init_act = {
            .throttle_actual   = 0.0f,
            .brake_actual      = 0.0f,
            .drive_mode_actual = 0,
            .gear              = 1,
        };
        k_msgq_purge(&actuator_cmd_q);
        k_msgq_put(&actuator_cmd_q, &init_act, K_NO_WAIT);

        /* Initialiser le canal capteurs */
        sensor_data_t init_sdata = {
            .engine_rpm       = PLANT_RPM_IDLE,
            .coolant_temp     = PLANT_TEMP_AMBIENT,
            .vehicle_speed    = 0.0f,
            .oil_pressure     = 0.5f,
            .fuel_level       = 50,
        };
        k_msgq_purge(&sensor_data_q);
        k_msgq_put(&sensor_data_q, &init_sdata, K_NO_WAIT);
    }
    engine_started = true;
    printk("[ENGINE] Started\n");
}

void engine_model_stop(void)
{
    engine_started = false;

    /* Publier des capteurs zérés vers ECU */
    sensor_data_t stop_sdata = {
        .engine_rpm       = 0,
        .coolant_temp     = PLANT_TEMP_AMBIENT,
        .vehicle_speed    = 0.0f,
        .oil_pressure     = 0.0f,
        .fuel_level       = 0,
    };
    k_msgq_purge(&sensor_data_q);
    k_msgq_put(&sensor_data_q, &stop_sdata, K_NO_WAIT);

    printk("[ENGINE] Stopped\n");
}

bool engine_model_is_running(void) { return engine_started; }

/* ==================================================================
 *  THREAD ENGINE (10 Hz) — plant physique + capteurs + logs état
 * ================================================================== */

K_THREAD_STACK_DEFINE(engine_stack, ENGINE_STACK_SIZE);
static struct k_thread engine_thread;

static void print_ecu_state(const sensor_data_t *s, uint8_t gear,
                            const driver_cmd_t *d)
{
    const char *mode_str = (d->drive_mode == DRIVE_MODE_CITY) ? "CITY" :
                           (d->drive_mode == DRIVE_MODE_HIGHWAY) ? "HIGHWAY" : "SPORT";

    printk("\n========== ECU STATE ==========\n");
    printk("  Engine  : RPM=%u  T=%.1fC  Oil=%.1fbar  Fuel=%u%%\n",
           s->engine_rpm, (double)s->coolant_temp,
           (double)s->oil_pressure, s->fuel_level);
    printk("  Vehicle : V=%.1fkm/h  Gear=%u  Mode=%s\n",
           (double)s->vehicle_speed, gear, mode_str);
    printk("  Pedals  : Thr=%u%%  Brk=%u%%\n",
           d->throttle_pedal, d->brake_pedal);
    printk("  Battery : SOC=%.1f%%  V=%.2fV  I=%+.1fA  T=%.1fC\n",
           (double)s->battery_soc, (double)s->battery_voltage,
           (double)s->battery_current, (double)s->battery_temp);
    printk("===============================\n");
}

/* Shared driver command cache (written by ECU thread, read by engine thread for display) */
static driver_cmd_t drv_cmd = {
    .throttle_pedal = 0,
    .brake_pedal    = 0,
    .drive_mode     = DRIVE_MODE_CITY,
};

/* Auto-gear state (ENGINE thread, like master) */
static uint8_t auto_gear        = 1;
static uint8_t gear_cooldown    = 0;

static void engine_thread_entry(void *arg1, void *arg2, void *arg3)
{
    ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);

    float current_rpm = PLANT_RPM_IDLE;
    float current_speed = 0.0f;
    float current_temp = PLANT_TEMP_AMBIENT;
    float oil_pressure = 0.5f;
    float fuel_accum = 0.0f;
    float fuel_pressure = 3.0f;
    uint8_t fuel_level_truth = 50;
    float engine_torque = 0.0f;
    float load_torque = 0.0f;
    float fan_pwm = 0.0f;

    /* Battery state */
    float battery_soc      = 80.0f;
    float battery_voltage  = 12.6f;
    float battery_current  = 0.0f;
    float battery_temp     = PLANT_TEMP_AMBIENT;
    float battery_health   = 100.0f;

    /* Cache local des actionneurs (dernière valeur reçue via k_msgq) */
    actuator_cmd_t act_cmd = {
        .throttle_actual   = 0.0f,
        .brake_actual      = 0.0f,
        .drive_mode_actual = 0,
    };
    
    float idle_integral = 0.0f;
    float idle_prev_error = 0.0f;
    float fan_integral = 0.0f;
    float fan_prev_error = 0.0f;
    bool was_running = false;
    uint32_t log_ticks = 0;

    while (1) {
        if (engine_started) {
            if (!was_running) {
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
                battery_health   = 100.0f;
                idle_integral    = 0.0f;
                idle_prev_error  = 0.0f;
                fan_integral     = 0.0f;
                fan_prev_error   = 0.0f;
                log_ticks        = 0;
                auto_gear        = 1;
                gear_cooldown    = 0;
                was_running      = true;

                dem_start_new_cycle();
            }

            /* Consommer la dernière commande actionneur (K_NO_WAIT) */
            actuator_cmd_t new_act;
            while (k_msgq_get(&actuator_cmd_q, &new_act, K_NO_WAIT) == 0) {
                act_cmd = new_act;
            }

            /* Lire les inputs conducteur (raw pedal, comme master) */
            float effective_throttle = (float)drv_cmd.throttle_pedal;
            float brake_val = (float)drv_cmd.brake_pedal;
            drive_mode_t mode = drv_cmd.drive_mode;

            if (mode == DRIVE_MODE_SPORT) effective_throttle *= 1.3f;
            if (effective_throttle > 100.0f) effective_throttle = 100.0f;

            /* Brake Override progressif */
            if (current_speed > 5.0f && brake_val > 0.0f) {
                if (brake_val >= 40.0f)
                    effective_throttle = 0.0f;
                else
                    effective_throttle *= (1.0f - brake_val / 40.0f);
            }

            /* --- Étape 1 : Couple moteur --- */
            engine_torque = engine_plant_compute_engine_torque(current_rpm, effective_throttle);

            /* --- Étape 2 : PID ralenti --- */
            if (effective_throttle < IDLE_THROTTLE_THRESH
                && current_speed < IDLE_SPEED_THRESH) {
                engine_torque += idle_pid_control(current_rpm, &idle_integral, &idle_prev_error, DT_ENGINE);
            }

            /* --- Étape 3 : Couple de charge --- */
            load_torque = engine_plant_compute_load_torque(current_rpm, current_speed,
                                                          auto_gear, effective_throttle);

            /* --- Étape 4 : Couple net → RPM --- */
            float net_torque = engine_torque - load_torque;
            float inertia = engine_plant_effective_inertia(auto_gear);
            float alpha = net_torque / inertia;
            current_rpm += alpha * DT_ENGINE * (60.0f / (2.0f * 3.14159f));

            if (current_rpm < PLANT_RPM_IDLE && current_speed > 0.5f)
                current_rpm = PLANT_RPM_IDLE;
            else if (current_rpm < PLANT_RPM_IDLE)
                current_rpm = PLANT_RPM_IDLE;
            if (current_rpm > PLANT_RPM_REDLINE)
                current_rpm = PLANT_RPM_REDLINE;

            /* --- Gestion des rapports (comme master : atomique dans ENGINE) --- */
            if (gear_cooldown > 0) gear_cooldown--;
            if (gear_cooldown == 0) {
                float upshift_rpm = get_upshift_rpm(effective_throttle);
                if (current_rpm > upshift_rpm && auto_gear < PLANT_MAX_GEARS) {
                    float speed_before = engine_plant_rpm_to_speed(current_rpm, auto_gear);
                    auto_gear++;
                    current_rpm = engine_plant_speed_to_rpm(speed_before, auto_gear);
                    if (current_rpm > PLANT_RPM_REDLINE) current_rpm = PLANT_RPM_REDLINE;
                    gear_cooldown = 10;
                } else if (current_rpm < DOWNSHIFT_RPM && auto_gear > 1) {
                    float speed_before = engine_plant_rpm_to_speed(current_rpm, auto_gear);
                    auto_gear--;
                    current_rpm = engine_plant_speed_to_rpm(speed_before, auto_gear);
                    if (current_rpm < PLANT_RPM_IDLE) current_rpm = PLANT_RPM_IDLE;
                    gear_cooldown = 10;
                }
            }

            /* --- Vitesse : cinématique si on accélère, inertiel si on roule libre --- */
            if (drv_cmd.throttle_pedal > 0) {
                current_speed = engine_plant_rpm_to_speed(current_rpm, auto_gear);
            } else {
                current_speed *= (1.0f - 0.15f * DT_ENGINE);
                if (current_speed < 0.1f) current_speed = 0.0f;
            }

            /* --- Limiteur vitesse 220 km/h --- */
            if (current_speed > 220.0f)
                current_speed = 220.0f;

            /* --- Freinage --- */
            if (brake_val >= 100.0f)
                current_speed = 0.0f;
            else {
                current_speed -= (brake_val / 100.0f) * MAX_BRAKE_DECEL * DT_ENGINE;
                if (current_speed < 0.0f) current_speed = 0.0f;
            }

            /* --- Anti-creep --- */
            if (drv_cmd.throttle_pedal == 0 && current_speed < CREEP_THRESH)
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

            /* --- Modèle thermique + ventilateur --- */
            {
                float power_kw = (engine_torque * current_rpm) / 9549.0f;
                current_temp = engine_plant_compute_thermal(power_kw, current_temp, fan_pwm, DT_ENGINE);
            }
            fan_pwm = fan_pid_control(current_temp, &fan_integral, &fan_prev_error, DT_ENGINE);

            /* --- Pression d'huile --- */
            oil_pressure = engine_plant_compute_oil_pressure(current_rpm, current_temp, DT_ENGINE, oil_pressure);

            /* --- Pression carburant --- */
            fuel_pressure = engine_plant_compute_fuel_pressure(current_rpm, DT_ENGINE, fuel_pressure);

            /* --- Consommation --- */
            if (fuel_level_truth > 0) {
                float power_kw = (engine_torque * current_rpm) / 9549.0f;
                if (power_kw < 0.0f) power_kw = 0.0f;
                float idle_fuel = (effective_throttle < 2.0f) ? PLANT_IDLE_FUEL_RATE : 0.0f;
                fuel_accum += (idle_fuel + PLANT_FUEL_POWER_COEFF * power_kw) * DT_ENGINE;
                if (fuel_accum >= 1.0f) {
                    if (fuel_level_truth > 0) fuel_level_truth--;
                    fuel_accum -= 1.0f;
                }
            }

            if (fuel_level_truth == 10) {
                fuel_level_truth = 50;
                printk("[ECU] Fuel level reached 10%%, auto-refill to 50%%\n");
            }

            /* --- Batterie (alternateur + charge + SOC + tension + temp) --- */
            {
                float alt_power = engine_plant_compute_alternator_power(current_rpm);

                /* Charges réalistes:
                 *   Engine OFF: parasitic drain (horloge, mémoire ECU) ≈ 0.5A
                 *   Engine ON idle: ECU + injecteurs + pompe + allumage ≈ 15A
                 *   Engine ON + vitesse: + éclairage + instruments ≈ 20A
                 */
                float load_current;
                if (!engine_started) {
                    load_current = BATTERY_PARASITIC_LOAD_A;
                    alt_power = 0.0f;
                } else if (current_speed > 5.0f) {
                    load_current = BATTERY_DRIVING_LOAD_A;
                } else {
                    load_current = BATTERY_BASE_LOAD_A;
                }

                float new_soc, new_current, new_voltage;
                engine_plant_compute_battery(alt_power, load_current,
                                             battery_soc, battery_temp,
                                             DT_ENGINE, &new_soc,
                                             &new_current, &new_voltage);
                battery_soc     = new_soc;
                battery_current = new_current;
                battery_voltage = new_voltage;

                /* Thermique batterie: I²·R losses */
                float power_loss = battery_current * battery_current * BATTERY_R_INTERNAL;
                battery_temp = engine_plant_compute_battery_temp(power_loss, battery_temp, DT_ENGINE);
            }

            /* Appliquer les overrides de fault injection au plant.
             * RPM/TEMP/SPEED/OIL: modifient les variables physics directement,
             *   elles sont recalculées chaque tick donc récupèrent naturellement.
             * FUEL_LEVEL: ne PAS modifier fuel_level_truth (counter monotonique),
             *   utiliser un reported_value séparé.
             * BATTERY: ne PAS modifier les variables physics (SOC accumule,
             *   temp évolue, current influence le modèle thermique).
             *   Utiliser des reported_value séparés.              */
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
            fault_inject_apply(INJECT_BATT_VOLTAGE,  &batt_voltage_reported);
            fault_inject_apply(INJECT_BATT_CURRENT,  &batt_current_reported);
            fault_inject_apply(INJECT_BATT_TEMP,     &batt_temp_reported);

            /* Publier les données capteurs vers ECU via k_msgq */
            sensor_data_t sdata = {
                .engine_rpm       = (uint16_t)current_rpm,
                .vehicle_speed    = current_speed,
                .coolant_temp     = temp_reported,
                .oil_pressure     = oil_pressure,
                .fuel_level       = fuel_level_out,
                .battery_soc      = batt_soc_reported,
                .battery_voltage  = batt_voltage_reported,
                .battery_current  = batt_current_reported,
                .battery_temp     = batt_temp_reported,
            };
            k_msgq_purge(&sensor_data_q);
            k_msgq_put(&sensor_data_q, &sdata, K_NO_WAIT);

            /* --- Log périodique (toutes les ~3s) --- */
            if (++log_ticks >= 150) {
                log_ticks = 0;
                print_ecu_state(&sdata, auto_gear, &drv_cmd);
            }

            /* Publier l'état complet vers UDS/DEM via Zbus */
            ecu_state_zbus_t zbus_state = {
                .engine_rpm       = (uint16_t)current_rpm,
                .coolant_temp     = temp_reported,
                .vehicle_speed    = current_speed,
                .oil_pressure     = oil_pressure,
                .fuel_level       = fuel_level_out,
                .throttle_pedal   = drv_cmd.throttle_pedal,
                .brake_pedal      = drv_cmd.brake_pedal,
                .drive_mode       = drv_cmd.drive_mode,
                .throttle_actual  = effective_throttle,
                .brake_actual     = brake_val,
                .drive_mode_actual= act_cmd.drive_mode_actual,
                .gear             = auto_gear,
                .battery_soc      = batt_soc_reported,
                .battery_voltage  = batt_voltage_reported,
                .battery_current  = batt_current_reported,
                .battery_temp     = batt_temp_reported,
                .battery_health   = battery_health,
            };

            memcpy(zbus_state.vin, ecu_vin, VIN_LEN + 1);
            memcpy(zbus_state.mac, ecu_mac, 6);

            /* --- Vérification des seuils DTC (après overrides) --- */
            dem_report_event(DTC_RPM, 0x11,
                zbus_state.engine_rpm > ENGINE_RPM_THRESHOLD);
            dem_report_event(DTC_COOLANT_TEMP, 0x11,
                zbus_state.coolant_temp < ENGINE_TEMP_LOW_THRESH
                || zbus_state.coolant_temp > ENGINE_TEMP_HIGH_THRESH);
            dem_report_event(DTC_VSS, 0x11,
                (zbus_state.vehicle_speed < VSS_ZERO_THRESHOLD
                 || zbus_state.vehicle_speed > VSS_HIGH_THRESHOLD)
                && zbus_state.engine_rpm > 1000);
            dem_report_event(DTC_FUEL_LEVEL, 0x11,
                zbus_state.fuel_level <= FUEL_LEVEL_LOW_THRESH);
            dem_report_event(DTC_OIL_PRESS, 0x11,
                (zbus_state.oil_pressure < OIL_PRESS_LOW_THRESH
                 || zbus_state.oil_pressure > OIL_PRESS_HIGH_THRESH)
                && zbus_state.engine_rpm > 500);
            dem_report_event(DTC_BATT_CURRENT, 0x11,
                zbus_state.battery_current < BATT_CURRENT_ZERO_THRESH
                && zbus_state.engine_rpm > 800);
            dem_report_event(DTC_BATT_VOLTAGE, 0x11,
                zbus_state.battery_voltage < BATT_VOLTAGE_LOW_THRESH);
            dem_report_event(DTC_BATT_SOC, 0x11,
                zbus_state.battery_soc < BATT_SOC_LOW_THRESH);
            dem_report_event(DTC_BATT_TEMP, 0x11,
                zbus_state.battery_temp < BATT_TEMP_LOW_THRESH
                || zbus_state.battery_temp > BATT_TEMP_HIGH_THRESH);

            zbus_chan_pub(&ecu_state_chan, &zbus_state, K_NO_WAIT);

            fault_inject_tick();
        } else {
            if (was_running) {
                ecu_state_zbus_t stop_state = {0};
                stop_state.engine_rpm       = 0;
                stop_state.coolant_temp     = PLANT_TEMP_AMBIENT;
                stop_state.vehicle_speed    = 0.0f;
                stop_state.oil_pressure     = 0.0f;
                stop_state.fuel_level       = 0;
                stop_state.gear             = 1;
                stop_state.battery_soc      = battery_soc;
                stop_state.battery_voltage  = battery_voltage;
                stop_state.battery_current  = battery_current;
                stop_state.battery_temp     = battery_temp;
                stop_state.battery_health   = battery_health;
                memcpy(stop_state.vin, ecu_vin, VIN_LEN + 1);
                memcpy(stop_state.mac, ecu_mac, 6);
                zbus_chan_pub(&ecu_state_chan, &stop_state, K_NO_WAIT);
            }
            was_running = false;
        }
        k_msleep(ENGINE_TICK_MS);
    }
}

/* ==================================================================
 *  THREAD ECU (50 Hz) — contrôle + actionneurs + WiFi + DEM
 * ================================================================== */

K_THREAD_STACK_DEFINE(ecu_stack, ECU_STACK_SIZE);
static struct k_thread ecu_thread;

static void ecu_thread_entry(void *arg1, void *arg2, void *arg3)
{
    ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);

#if defined(CONFIG_WIFI)
    k_work_init_delayable(&wifi_reconnect_work, wifi_reconnect_handler);
    wifi_connect_and_wait();
#endif

    bool was_running = false;

    while (1) {
        if (engine_started) {
            if (!was_running) {
                was_running   = true;
            }

            /* Consommer la dernière commande conducteur (K_NO_WAIT) */
            driver_cmd_t new_cmd;
            while (k_msgq_get(&driver_cmd_q, &new_cmd, K_NO_WAIT) == 0) {
                drv_cmd = new_cmd;
            }

            /* Publier les commandes vers ENGINE via k_msgq */
            actuator_cmd_t act_cmd = {
                .throttle_actual   = (float)drv_cmd.throttle_pedal,
                .brake_actual      = (float)drv_cmd.brake_pedal,
                .drive_mode_actual = (uint8_t)drv_cmd.drive_mode,
            };
            k_msgq_put(&actuator_cmd_q, &act_cmd, K_NO_WAIT);

        } else {
            was_running = false;
        }
        k_msleep(ECU_TICK_MS);
    }
}

/* ==================================================================
 *  Démarrage des threads
 * ================================================================== */

void engine_model_start_thread(void)
{
    static bool threads_created = false;
    if (threads_created) {
        printk("[ENGINE] Threads already running, skipping creation.\n");
        return;
    }
    threads_created = true;

    k_thread_create(&engine_thread, engine_stack,
                    K_THREAD_STACK_SIZEOF(engine_stack),
                    engine_thread_entry, NULL, NULL, NULL,
                    ENGINE_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&engine_thread, "engine_plant");

    k_thread_create(&ecu_thread, ecu_stack,
                    K_THREAD_STACK_SIZEOF(ecu_stack),
                    ecu_thread_entry, NULL, NULL, NULL,
                    ECU_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&ecu_thread, "engine_ecu");

    printk("[ENGINE] Threads ENGINE (10 Hz) and ECU (50 Hz) created.\n");
}
