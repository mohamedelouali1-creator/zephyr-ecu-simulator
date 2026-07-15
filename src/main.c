#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/printk.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/wifi_mgmt.h>
#include "engine_model.h"
#include "state_vector.h"
#include "dem.h"
#include "nvm.h"
#include "doip_server.h"
#include "control_server.h"
#include <string.h>


static void print_ecu_state(void)
{
    uint16_t rpm = ecu_state_get_rpm();
    float temp = ecu_state_get_temp();
    float speed = ecu_state_get_speed();
    uint8_t gear = ecu_state_get_gear();
    drive_mode_t mode = ecu_state_get_drive_mode();
    uint8_t session = ecu_state_get_uds_session();
    bool security = ecu_state_get_security_status();
    float oil = ecu_state_get_oil_pressure();
    uint8_t fuel = ecu_state_get_fuel_level();
    uint8_t throttle = ecu_state_get_throttle_pedal();
    uint8_t brake = ecu_state_get_brake_pedal();

    const char *mode_str = (mode == DRIVE_MODE_CITY) ? "CITY" :
                           (mode == DRIVE_MODE_HIGHWAY) ? "HIGHWAY" : "SPORT";
    const char *session_str = (session == 0x01) ? "DEFAULT" :
                              (session == 0x02) ? "PROGRAMMING" : "EXTENDED";

    printk("\n--------------------------------------- ECU State --------------------------------------------\n");
    printk("RPM: %u | Temp: %.1fC | Speed: %.1f km/h | Gear: %u\n",
           rpm, temp, speed, gear);
    printk("Thr: %u%% | Brk: %u%% | Mode: %s | Session: 0x%02X (%s) | Security: %s\n",
           throttle, brake, mode_str, session, session_str, security ? "UNLOCKED" : "LOCKED");
    printk("Oil: %.1fbar | Fuel: %u%%\n", oil, fuel);

    const char *vin = ecu_state_get_vin();
    const uint8_t *mac = ecu_state_get_mac();
    const char *ver = ecu_state_get_version();
    printk("VIN: %.17s | MAC: %02X:%02X:%02X:%02X:%02X:%02X | Version: %s\n",
           vin, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], ver);
}

/* ------------------------------------------------------------------
 *  Connexion WiFi (ESP32-S3 station mode)
 *  Lecture des identifiants depuis NVS, fallback hardcodé
 * ------------------------------------------------------------------ */
static struct k_sem wifi_connected_sem;

static void wifi_event_handler(struct net_mgmt_event_callback *cb,
                                uint64_t mgmt_event, struct net_if *iface)
{
    if (mgmt_event == NET_EVENT_WIFI_CONNECT_RESULT) {
        k_sem_give(&wifi_connected_sem);
    }
}

static char wifi_ssid_buf[WIFI_SSID_MAX];
static char wifi_psk_buf[WIFI_PSK_MAX];

static void wifi_connect_and_wait(void)
{
    struct net_if *iface = net_if_get_default();
    if (!iface) {
        printk("[WiFi] No network interface\n");
        return;
    }

    /* Charger depuis NVS, fallback hardcodé */
    if (nvm_load_wifi_ssid(wifi_ssid_buf, sizeof(wifi_ssid_buf)) == 0)
        strncpy(wifi_ssid_buf, "Slaoui", sizeof(wifi_ssid_buf));
    if (nvm_load_wifi_psk(wifi_psk_buf, sizeof(wifi_psk_buf)) == 0)
        strncpy(wifi_psk_buf, "11072004", sizeof(wifi_psk_buf));

    struct wifi_connect_req_params params = {
        .ssid = wifi_ssid_buf,
        .ssid_length = strlen(wifi_ssid_buf),
        .psk = wifi_psk_buf,
        .psk_length = strlen(wifi_psk_buf),
        .channel = WIFI_CHANNEL_ANY,
        .security = WIFI_SECURITY_TYPE_PSK,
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
        return;
    }

    if (k_sem_take(&wifi_connected_sem, K_SECONDS(30)) == 0) {
        printk("[WiFi] Connected successfully\n");
    } else {
        printk("[WiFi] Connection timeout\n");
    }

    net_mgmt_del_event_callback(&wifi_cb);
}

/* WiFi reconnexion différée via work queue (asynchrone, sans attente) */
static struct k_work_delayable wifi_reconnect_work;

static void wifi_reconnect_handler(struct k_work *work)
{
    printk("[WiFi] Reconnecting with stored credentials...\n");
    struct net_if *iface = net_if_get_default();
    if (!iface) {
        printk("[WiFi] No interface for reconnect\n");
        return;
    }

    /* Recharger depuis NVS au cas où les identifiants ont changé */
    if (nvm_load_wifi_ssid(wifi_ssid_buf, sizeof(wifi_ssid_buf)) == 0)
        strncpy(wifi_ssid_buf, "Slaoui", sizeof(wifi_ssid_buf));
    if (nvm_load_wifi_psk(wifi_psk_buf, sizeof(wifi_psk_buf)) == 0)
        strncpy(wifi_psk_buf, "11072004", sizeof(wifi_psk_buf));

    net_mgmt(NET_REQUEST_WIFI_DISCONNECT, iface, NULL, 0);
    k_sleep(K_MSEC(200));

    struct wifi_connect_req_params params = {
        .ssid = wifi_ssid_buf,
        .ssid_length = strlen(wifi_ssid_buf),
        .psk = wifi_psk_buf,
        .psk_length = strlen(wifi_psk_buf),
        .channel = WIFI_CHANNEL_ANY,
        .security = WIFI_SECURITY_TYPE_PSK,
    };
    int ret = net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &params, sizeof(params));
    printk("[WiFi] Reconnect request: %d\n", ret);
}

void wifi_reconnect_request(void)
{
    k_work_schedule(&wifi_reconnect_work, K_MSEC(500));
}

static void print_dtc_list(void)
{
    static dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t count = dem_get_all(dtcs, MAX_DTC_COUNT);
    printk("----------------------------------------- DTCs (%u) ----------------------------------------\n", count);
    if (count == 0) {
        printk("  None\n");
        return;
    }
    for (uint8_t i = 0; i < count; i++) {
        printk("  %06X status:0x%02X counter:%u occ:%u aging:%u\n",
               dtcs[i].dtc_code, dtcs[i].status_byte,
               dtcs[i].counter, dtcs[i].occurrence_counter,
               dtcs[i].aging_counter);
    }
}

int main(void)
{
    printk("[MAIN] Starting ECU... (Version: %s)\n", ecu_state_get_version());
    k_work_init_delayable(&wifi_reconnect_work, wifi_reconnect_handler);
    ecu_state_init();
    dem_init();
    doip_server_init();
    engine_model_start_thread();
    printk("[MAIN] Sleeping 1s...\n");
    k_sleep(K_SECONDS(1));
    printk("[MAIN] Connecting to WiFi...\n");
    wifi_connect_and_wait();

    printk("[MAIN] Starting engine...\n");
    engine_model_start();
    doip_server_start();
    control_server_start();
    while (1) {
        k_sleep(K_SECONDS(3));
        print_ecu_state();
        print_dtc_list();
    }
    return 0;
}
