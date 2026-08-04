#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include <zephyr/init.h>
#include <zephyr/zbus/zbus.h>
#include <zephyr/drivers/ipm.h>
#include <zephyr/device.h>
#include <zephyr/sys/sys_io.h>
#include <openamp/open_amp.h>
#include <errno.h>
#include <string.h>
#if defined(CONFIG_WIFI)
#include <zephyr/net/net_if.h>
#include <zephyr/net/wifi_mgmt.h>
#endif

#include "amp_common.h"
#include "engine_ecu.h"
#include "fault_injection.h"
#include "state_vector.h"
#include "../diag/dem.h"
#include "../led/led_rgb.h"

/* ------------------------------------------------------------------
 *  Thread configuration
 * ------------------------------------------------------------------ */
#define ECU_STACK_SIZE      2048
#define ECU_PRIORITY        K_PRIO_PREEMPT(5)

#define ECU_TICK_MS         20
#define DT_ECU              ((float)ECU_TICK_MS / 1000.0f)

/* ------------------------------------------------------------------
 *  Stratégie de contrôle (procpu)
 *  La boîte de vitesses et les correcteurs (ralenti, ventilateur) sont
 *  calculés ici à partir de la dernière plant_telemetry et renvoyés au
 *  plant dans plant_cmd (rapport, PWM ventilateur, couple de ralenti).
 * ------------------------------------------------------------------ */

/* Boîte de vitesses automatique */
#define DOWNSHIFT_RPM       1300.0f
#define PLANT_MAX_GEARS     6
#define ECU_LINK_MAX_RETRIES 3

static float get_upshift_rpm(float throttle)
{
    if (throttle < 20.0f) return 1800.0f;
    if (throttle < 40.0f) return 2000.0f + (throttle - 20.0f) * 25.0f;
    if (throttle < 70.0f) return 2500.0f + (throttle - 40.0f) * 33.0f;
    return 3500.0f + (throttle - 70.0f) * 50.0f;
}

/* PID régulation de ralenti */
#define IDLE_TARGET_RPM      750.0f
#define IDLE_THROTTLE_THRESH 5.0f
#define IDLE_SPEED_THRESH    3.0f
#define IDLE_KP              0.15f
#define IDLE_KI              0.10f
#define IDLE_KD              0.005f
#define IDLE_TORQUE_MAX      60.0f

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

/* PID ventilateur progressif */
#define FAN_TARGET_TEMP      92.0f
#define FAN_KP               8.0f
#define FAN_KI               1.0f
#define FAN_KD               0.5f
#define FAN_HYSTERESIS       2.0f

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

/* ------------------------------------------------------------------
 *  Flag partagé (écrit par API publique, lu par le thread ECU)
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
static volatile bool wifi_connect_ok;
static char wifi_ssid_buf[33];
static char wifi_psk_buf[65];

static void wifi_event_handler(struct net_mgmt_event_callback *cb,
                                uint64_t mgmt_event, struct net_if *iface)
{
    if (mgmt_event == NET_EVENT_WIFI_CONNECT_RESULT) {
        const struct wifi_status *status =
            (const struct wifi_status *) cb->info;
        /* status == WIFI_STATUS_CONN_SUCCESS (0) => vraiment connecté */
        wifi_connect_ok = (status == NULL) || (status->status == 0);
        k_sem_give(&wifi_connected_sem);
    }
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
    wifi_connect_ok = false;

    printk("[WiFi] Connecting to '%s'...\n", params.ssid);
    int ret = net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &params, sizeof(params));
    if (ret != 0) {
        printk("[WiFi] Connection request failed: %d\n", ret);
        net_mgmt_del_event_callback(&wifi_cb);
        return false;
    }
    if (k_sem_take(&wifi_connected_sem, K_SECONDS(15)) == 0 && wifi_connect_ok) {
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

    printk("[WiFi] Connection to '%s' failed or timed out, disconnecting...\n", ssid);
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
 *  Lien OpenAMP RPMsg avec le PLANT sur l'appcpu
 * ================================================================== */
static const struct device *const ipm_handle =
    DEVICE_DT_GET(DT_CHOSEN(zephyr_ipc));

static metal_phys_addr_t shm_physmap[] = { SHM_START_ADDR };

static struct virtio_vring_info rvrings[2] = {
    [0] = {
        .info.align = VRING_ALIGNMENT,
    },
    [1] = {
        .info.align = VRING_ALIGNMENT,
    },
};
static struct virtio_device vdev;
static struct rpmsg_virtio_device rvdev;
static struct metal_io_region shm_io_data;
static struct metal_io_region *io = &shm_io_data;
static struct virtqueue *vqueue[2];
static struct rpmsg_virtio_shm_pool shpool;

static unsigned char ipc_virtio_get_status(struct virtio_device *dev)
{
    return VIRTIO_CONFIG_STATUS_DRIVER_OK;
}

static void ipc_virtio_set_status(struct virtio_device *dev, unsigned char status)
{
    sys_write8(status, VDEV_STATUS_ADDR);
}

static uint32_t ipc_virtio_get_features(struct virtio_device *dev)
{
    return 1 << VIRTIO_RPMSG_F_NS;
}

static void ipc_virtio_set_features(struct virtio_device *dev, uint32_t features)
{
}

static void ipc_virtio_notify(struct virtqueue *vq)
{
    uint32_t dummy_data = 0x55005500; /* Some data must be provided */

    ipm_send(ipm_handle, 0, 0, &dummy_data, sizeof(dummy_data));
}

static struct virtio_dispatch dispatch = {
    .get_status = ipc_virtio_get_status,
    .set_status = ipc_virtio_set_status,
    .get_features = ipc_virtio_get_features,
    .set_features = ipc_virtio_set_features,
    .notify = ipc_virtio_notify,
};

static K_SEM_DEFINE(data_sem, 0, 1);
static K_SEM_DEFINE(data_rx_sem, 0, 1);
static K_SEM_DEFINE(ept_sem, 0, 1);

static volatile struct plant_telemetry telemetry;
static volatile uint32_t ipm_cb_count;

static void platform_ipm_callback(const struct device *dev, void *context,
                                  uint32_t id, volatile void *data)
{
    ipm_cb_count++;
    k_sem_give(&data_sem);
}

static int endpoint_cb(struct rpmsg_endpoint *ept, void *data,
                       size_t len, uint32_t src, void *priv)
{
    if (len == sizeof(telemetry)) {
        telemetry = *((struct plant_telemetry *) data);
    }

    k_sem_give(&data_rx_sem);

    return RPMSG_SUCCESS;
}

struct rpmsg_endpoint my_ept;
struct rpmsg_endpoint *ep = &my_ept;

static void rpmsg_service_unbind(struct rpmsg_endpoint *ept)
{
    (void)ept;
    rpmsg_destroy_ept(ep);
}

static void ns_bind_cb(struct rpmsg_device *rdev, const char *name, uint32_t dest)
{
    (void)rpmsg_create_ept(ep, rdev, name,
            RPMSG_ADDR_ANY, dest,
            endpoint_cb,
            rpmsg_service_unbind);

    k_sem_give(&ept_sem);
}

static struct plant_telemetry receive_message(void)
{
    while (k_sem_take(&data_rx_sem, K_NO_WAIT) != 0) {
        int status = k_sem_take(&data_sem, K_FOREVER);

        if (status == 0) {
            virtqueue_notification(vqueue[0]);
        }
    }
    return telemetry;
}

static int send_message(const struct plant_cmd *cmd)
{
    return rpmsg_send(ep, cmd, sizeof(*cmd));
}

static int rpmsg_link_init(void)
{
    int status = 0;
    struct metal_init_params metal_params = METAL_INIT_DEFAULTS;

    status = metal_init(&metal_params);
    if (status != 0) {
        printk("[ECU] metal_init failed: %d\n", status);
        return status;
    }

    /* declare shared memory region */
    metal_io_init(io, (void *)SHM_START_ADDR, shm_physmap, SHM_SIZE, -1, 0, NULL);

    /* setup IPM */
    if (!device_is_ready(ipm_handle)) {
        printk("[ECU] IPM device is not ready\n");
        return -ENODEV;
    }

    ipm_register_callback(ipm_handle, platform_ipm_callback, NULL);

    status = ipm_set_enabled(ipm_handle, 1);
    if (status != 0) {
        printk("[ECU] ipm_set_enabled failed: %d\n", status);
        return status;
    }

    /* setup vdev */
    vqueue[0] = virtqueue_allocate(VRING_SIZE);
    if (vqueue[0] == NULL) {
        printk("[ECU] virtqueue_allocate failed for vqueue[0]\n");
        return -ENOMEM;
    }
    vqueue[1] = virtqueue_allocate(VRING_SIZE);
    if (vqueue[1] == NULL) {
        printk("[ECU] virtqueue_allocate failed for vqueue[1]\n");
        return -ENOMEM;
    }

    vdev.role = RPMSG_HOST;
    vdev.vrings_num = VRING_COUNT;
    vdev.func = &dispatch;
    rvrings[0].io = io;
    rvrings[0].info.vaddr = (void *)VRING_TX_ADDRESS;
    rvrings[0].info.num_descs = VRING_SIZE;
    rvrings[0].info.align = VRING_ALIGNMENT;
    rvrings[0].vq = vqueue[0];

    rvrings[1].io = io;
    rvrings[1].info.vaddr = (void *)VRING_RX_ADDRESS;
    rvrings[1].info.num_descs = VRING_SIZE;
    rvrings[1].info.align = VRING_ALIGNMENT;
    rvrings[1].vq = vqueue[1];

    vdev.vrings_info = &rvrings[0];

    /* setup rvdev */
    rpmsg_virtio_init_shm_pool(&shpool, (void *)SHM_START_ADDR, SHM_SIZE);
    status = rpmsg_init_vdev(&rvdev, &vdev, ns_bind_cb, io, &shpool);
    if (status != 0) {
        printk("[ECU] rpmsg_init_vdev failed: %d\n", status);
        return status;
    }

    /* Since we are using name service, we need to wait for a response
     * from NS setup and then we need to process it
     */
    printk("[ECU] RPMsg: waiting for NS announcement from PLANT...\n");
    if (k_sem_take(&data_sem, K_SECONDS(10)) != 0) {
        printk("[ECU] RPMsg: TIMEOUT waiting for NS announce. "
               "ipm_cb_count=%u status=0x%02x\n",
               (unsigned int)ipm_cb_count,
               (unsigned int)sys_read8(VDEV_STATUS_ADDR));
        return -ETIMEDOUT;
    }
    virtqueue_notification(vqueue[0]);

    printk("[ECU] RPMsg: NS announce received, binding endpoint...\n");
    if (k_sem_take(&ept_sem, K_SECONDS(10)) != 0) {
        printk("[ECU] RPMsg: TIMEOUT waiting for NS bind callback\n");
        return -ETIMEDOUT;
    }

    printk("[ECU] RPMsg link up with PLANT (appcpu)\n");
    return 0;
}

/* ------------------------------------------------------------------
 *  Commandes d'injection de panne : procpu -> appcpu
 *  (le plant applique réellement les injections sur la physique)
 * ------------------------------------------------------------------ */
typedef struct {
    uint8_t  sig;       /* fault_signal_t */
    uint8_t  type;      /* fault_type_t */
    uint16_t duration;  /* secondes, 0 = stop */
    float    p1;
    float    p2;
} plant_fault_req_t;

K_MSGQ_DEFINE(fault_req_q, sizeof(plant_fault_req_t), 8, 4);

void plant_fault_inject(fault_signal_t sig, fault_type_t type,
                        uint16_t duration_sec, float p1, float p2)
{
    if (sig >= INJECT_COUNT) return;
    plant_fault_req_t req = {
        .sig      = (uint8_t)sig,
        .type     = (uint8_t)type,
        .duration = duration_sec,
        .p1       = p1,
        .p2       = p2,
    };
    k_msgq_put(&fault_req_q, &req, K_NO_WAIT);
}

static uint16_t latest_faults = 0;

bool plant_fault_is_active(uint8_t sig_id)
{
    if (sig_id < 0x01 || sig_id > (uint8_t)INJECT_COUNT) return false;
    return (latest_faults & (uint16_t)(1u << (sig_id - 1))) != 0;
}

/* ==================================================================
 *  API publique (interface engine_model_* conservée)
 * ================================================================== */

void engine_model_start(void)
{
    if (!engine_started) {
        printk("[ENGINE] Start requested\n");
    }
    engine_started = true;
    printk("[ENGINE] Started\n");
}

void engine_model_stop(void)
{
    engine_started = false;
    printk("[ENGINE] Stopped\n");
}

bool engine_model_is_running(void) { return engine_started; }

/* ==================================================================
 *  THREAD ECU (50 Hz) — contrôle + actionneurs + WiFi + DEM
 * ================================================================== */

K_THREAD_STACK_DEFINE(ecu_stack, ECU_STACK_SIZE);
static struct k_thread ecu_thread;

static void print_ecu_state(const struct plant_telemetry *tel,
                            const driver_cmd_t *d)
{
    const char *mode_str = (d->drive_mode == DRIVE_MODE_CITY) ? "CITY" :
                           (d->drive_mode == DRIVE_MODE_HIGHWAY) ? "HIGHWAY" : "SPORT";

    printk("\n========== ECU STATE ==========\n");
    printk("  Engine  : RPM=%u  T=%.1fC  Oil=%.1fbar  Fuel=%u%%\n",
           tel->engine_rpm, (double)tel->coolant_temp,
           (double)tel->oil_pressure, tel->fuel_level);
    printk("  Vehicle : V=%.1fkm/h  Gear=%u  Mode=%s\n",
           (double)tel->vehicle_speed, tel->gear, mode_str);
    printk("  Pedals  : Thr=%u%%  Brk=%u%%\n",
           d->throttle_pedal, d->brake_pedal);
    printk("  Battery : SOC=%.1f%%  V=%.2fV  I=%+.1fA  T=%.1fC\n",
           (double)tel->battery_soc, (double)tel->battery_voltage,
           (double)tel->battery_current, (double)tel->battery_temp);
    printk("===============================\n");
}

/* Shared driver command cache (written by control_server, read by ECU thread) */
static driver_cmd_t drv_cmd = {
    .throttle_pedal = 0,
    .brake_pedal    = 0,
    .drive_mode     = DRIVE_MODE_CITY,
};

static void publish_stop_state(void)
{
    ecu_state_zbus_t stop_state = {0};
    stop_state.engine_rpm       = 0;
    stop_state.coolant_temp     = PLANT_TEMP_AMBIENT;
    stop_state.vehicle_speed    = 0.0f;
    stop_state.oil_pressure     = 0.0f;
    stop_state.fuel_level       = 0;
    stop_state.gear             = 1;
    stop_state.battery_soc      = telemetry.battery_soc;
    stop_state.battery_voltage  = telemetry.battery_voltage;
    stop_state.battery_current  = telemetry.battery_current;
    stop_state.battery_temp     = telemetry.battery_temp;
    stop_state.battery_health   = 100.0f;
    memcpy(stop_state.vin, ecu_vin, VIN_LEN + 1);
    memcpy(stop_state.mac, ecu_mac, 6);
    zbus_chan_pub(&ecu_state_chan, &stop_state, K_NO_WAIT);
}

static void publish_running_state(const struct plant_telemetry *tel,
                                  const driver_cmd_t *d)
{
    ecu_state_zbus_t zbus_state = {
        .engine_rpm       = tel->engine_rpm,
        .coolant_temp     = tel->coolant_temp,
        .vehicle_speed    = tel->vehicle_speed,
        .oil_pressure     = tel->oil_pressure,
        .fuel_level       = tel->fuel_level,
        .throttle_pedal   = d->throttle_pedal,
        .brake_pedal      = d->brake_pedal,
        .drive_mode       = d->drive_mode,
        .throttle_actual  = tel->throttle_effective,
        .brake_actual     = tel->brake_effective,
        .drive_mode_actual= (uint8_t)d->drive_mode,
        .gear             = tel->gear,
        .battery_soc      = tel->battery_soc,
        .battery_voltage  = tel->battery_voltage,
        .battery_current  = tel->battery_current,
        .battery_temp     = tel->battery_temp,
        .battery_health   = 100.0f,
    };

    memcpy(zbus_state.vin, ecu_vin, VIN_LEN + 1);
    memcpy(zbus_state.mac, ecu_mac, 6);

    /* --- Vérification des seuils DTC (valeurs déjà fault-injectées) --- */
    dem_report_event(DTC_RPM, 0x11,
        tel->engine_rpm > ENGINE_RPM_THRESHOLD);
    dem_report_event(DTC_COOLANT_TEMP, 0x11,
        tel->coolant_temp < ENGINE_TEMP_LOW_THRESH
        || tel->coolant_temp > ENGINE_TEMP_HIGH_THRESH);
    dem_report_event(DTC_VSS, 0x11,
        (tel->vehicle_speed < VSS_ZERO_THRESHOLD
         || tel->vehicle_speed > VSS_HIGH_THRESHOLD)
        && tel->engine_rpm > 1000);
    dem_report_event(DTC_FUEL_LEVEL, 0x11,
        tel->fuel_level <= FUEL_LEVEL_LOW_THRESH);
    dem_report_event(DTC_OIL_PRESS, 0x11,
        (tel->oil_pressure < OIL_PRESS_LOW_THRESH
         || tel->oil_pressure > OIL_PRESS_HIGH_THRESH)
        && tel->engine_rpm > 500);
    dem_report_event(DTC_BATT_CURRENT, 0x11,
        tel->battery_current < BATT_CURRENT_ZERO_THRESH
        && tel->engine_rpm > 800);
    dem_report_event(DTC_BATT_VOLTAGE, 0x11,
        tel->battery_voltage < BATT_VOLTAGE_LOW_THRESH);
    dem_report_event(DTC_BATT_SOC, 0x11,
        tel->battery_soc < BATT_SOC_LOW_THRESH);
    dem_report_event(DTC_BATT_TEMP, 0x11,
        tel->battery_temp < BATT_TEMP_LOW_THRESH
        || tel->battery_temp > BATT_TEMP_HIGH_THRESH);

    zbus_chan_pub(&ecu_state_chan, &zbus_state, K_NO_WAIT);
}

static void ecu_thread_entry(void *arg1, void *arg2, void *arg3)
{
    ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);

    bool link_ok = false;
    for (int attempt = 1; attempt <= ECU_LINK_MAX_RETRIES; attempt++) {
        printk("[ECU] RPMsg: link attempt %d/%d\n",
               attempt, ECU_LINK_MAX_RETRIES);
        ipc_virtio_set_status(NULL, 0);
        if (rpmsg_link_init() == 0) {
            link_ok = true;
            break;
        }
        k_sleep(K_MSEC(500));
    }
    if (!link_ok) {
        printk("[ECU] RPMsg link failed after %d attempts, aborting ECU thread\n",
               ECU_LINK_MAX_RETRIES);
        return;
    }

#if defined(CONFIG_WIFI)
    k_work_init_delayable(&wifi_reconnect_work, wifi_reconnect_handler);
    wifi_connect_and_wait();
#endif

    bool was_running = false;
    bool have_fault = false;
    plant_fault_req_t pending_fault;
    uint16_t seq = 0;
    uint32_t log_ticks = 0;

    /* État persistant des correcteurs (équivalent du plant mono-cœur) */
    struct plant_telemetry tel = { 0 };
    float idle_integral   = 0.0f;
    float idle_prev_error = 0.0f;
    float fan_integral    = 0.0f;
    float fan_prev_error  = 0.0f;
    uint8_t gear_cooldown = 0;

    while (1) {
        /* Consommer la dernière commande conducteur (K_NO_WAIT) */
        driver_cmd_t new_cmd;
        while (k_msgq_get(&driver_cmd_q, &new_cmd, K_NO_WAIT) == 0) {
            drv_cmd = new_cmd;
        }

        /* Dernière requête d'injection de panne en attente (le cas échéant) */
        plant_fault_req_t req;
        have_fault = false;
        while (k_msgq_get(&fault_req_q, &req, K_NO_WAIT) == 0) {
            pending_fault = req;
            have_fault = true;
        }

        /* --- Stratégie de contrôle (ECU) calculée à partir de la
         *     dernière télémétrie reçue du plant --- */
        uint8_t gear_req = tel.gear;
        float torque_offset = 0.0f;
        float fan_pwm_out = 0.0f;

        if (tel.running) {
            /* Boîte de vitesses */
            if (gear_cooldown > 0) gear_cooldown--;
            if (gear_cooldown == 0) {
                float upshift_rpm = get_upshift_rpm(tel.throttle_effective);
                if (tel.engine_rpm > upshift_rpm && tel.gear < PLANT_MAX_GEARS) {
                    gear_req = tel.gear + 1;
                    gear_cooldown = 10;
                } else if (tel.engine_rpm < DOWNSHIFT_RPM && tel.gear > 1) {
                    gear_req = tel.gear - 1;
                    gear_cooldown = 10;
                }
            }

            /* PID ralenti */
            if (tel.throttle_effective < IDLE_THROTTLE_THRESH
                && tel.vehicle_speed < IDLE_SPEED_THRESH) {
                torque_offset = idle_pid_control(tel.engine_rpm,
                                                 &idle_integral, &idle_prev_error, DT_ECU);
            }

            /* PID ventilateur */
            fan_pwm_out = fan_pid_control(tel.coolant_temp,
                                          &fan_integral, &fan_prev_error, DT_ECU);
        } else {
            /* Moteur arrêté : correcteurs et boîte remis à zéro */
            gear_req = 1;
            gear_cooldown = 0;
            idle_integral   = 0.0f;
            idle_prev_error = 0.0f;
            fan_integral    = 0.0f;
            fan_prev_error  = 0.0f;
        }

        /* Construire et envoyer la commande plant */
        struct plant_cmd cmd = { 0 };
        cmd.throttle    = drv_cmd.throttle_pedal;
        cmd.brake       = drv_cmd.brake_pedal;
        cmd.drive_mode  = (uint8_t)drv_cmd.drive_mode;
        cmd.start       = engine_started ? 1 : 0;
        cmd.gear        = gear_req;
        cmd.fan_pwm     = fan_pwm_out;
        cmd.torque_offset = torque_offset;
        if (have_fault) {
            cmd.fault_sig      = (uint8_t)(pending_fault.sig + 1);
            cmd.fault_type     = pending_fault.type;
            cmd.fault_duration = pending_fault.duration;
            cmd.fault_p1       = pending_fault.p1;
            cmd.fault_p2       = pending_fault.p2;
        } else {
            cmd.fault_sig      = 0xFF;
        }
        cmd.seq = seq++;

        if (send_message(&cmd) < 0) {
            printk("[ECU] send_message failed, retrying next tick\n");
            k_msleep(ECU_TICK_MS);
            continue;
        }

        tel = receive_message();
        telemetry = tel;
        latest_faults = tel.faults_active;

        if (engine_started) {
            if (!was_running) {
                was_running = true;
                dem_start_new_cycle();
            }
            publish_running_state(&tel, &drv_cmd);

            /* Log périodique (toutes les ~3s) */
            if (++log_ticks >= 150) {
                log_ticks = 0;
                print_ecu_state(&tel, &drv_cmd);
            }
        } else {
            if (was_running) {
                was_running = false;
                publish_stop_state();
            }
        }

        k_msleep(ECU_TICK_MS);
    }
}

/* ==================================================================
 *  Démarrage du thread ECU
 * ================================================================== */

void engine_model_start_thread(void)
{
    static bool threads_created = false;
    if (threads_created) {
        printk("[ENGINE] Thread already running, skipping creation.\n");
        return;
    }
    threads_created = true;

    k_thread_create(&ecu_thread, ecu_stack,
                    K_THREAD_STACK_SIZEOF(ecu_stack),
                    ecu_thread_entry, NULL, NULL, NULL,
                    ECU_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&ecu_thread, "engine_ecu");

    printk("[ENGINE] ECU thread (50 Hz) created.\n");
}

/* Make sure we clear out the status flag very early (before we bring up the
 * secondary core) so the secondary core sees the proper status
 */
int init_status_flag(void)
{
    ipc_virtio_set_status(NULL, 0);
    return 0;
}

SYS_INIT(init_status_flag, PRE_KERNEL_1, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT);
