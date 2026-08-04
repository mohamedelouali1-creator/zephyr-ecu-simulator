#include "uds_core.h"
#include "../diag/dem.h"
#include "../diag/nvm.h"
#include "../engine/fault_injection.h"
#include "../engine/engine_ecu.h"
#include "../state/state_vector.h"
#include <string.h>
#include <zephyr/sys/printk.h>
#include <zephyr/kernel.h>
#include <zephyr/zbus/zbus.h>
#ifdef CONFIG_REBOOT
#include <zephyr/sys/reboot.h>
#endif
#ifdef CONFIG_IMG_MANAGER
#include <zephyr/dfu/flash_img.h>
#include <zephyr/dfu/mcuboot.h>
#endif

static uint8_t resp_buf[UDS_MAX_RESPONSE_SIZE];
static uint16_t rsp_len;
static uint32_t security_seed;
static bool uds_initialized;

/* État UDS local (session, security — source de vérité UDS) */
static uint8_t uds_session = UDS_SESSION_DEFAULT;
static bool     uds_security_unlocked = false;

/* Lire l'état ECU depuis Zbus (capteurs, actionneurs, batterie) */
static ecu_state_zbus_t uds_read_ecu_state(void)
{
    ecu_state_zbus_t state;
    zbus_chan_read(&ecu_state_chan, &state, K_NO_WAIT);
    return state;
}

/* Publier une commande diagnostique vers ECU via Zbus */
static void uds_publish_diag(diag_cmd_type_t type)
{
    diag_cmd_t cmd = { .type = type };
    switch (type) {
    case DIAG_CMD_SET_SESSION:
        cmd.session = uds_session;
        break;
    case DIAG_CMD_SET_SECURITY:
        cmd.security_unlocked = uds_security_unlocked;
        break;
    case DIAG_CMD_SET_VIN:
        memcpy(cmd.vin, uds_read_ecu_state().vin, VIN_LEN + 1);
        break;
    }
    zbus_chan_pub(&diag_cmd_chan, &cmd, K_NO_WAIT);
}

/* S3Server timeout : 5 secondes (ISO 14229) */
#define S3_SERVER_TIMEOUT_MS  5000

static struct k_work_delayable s3_timeout_work;
static struct k_work_delayable reboot_work;

static void reboot_handler(struct k_work *work)
{
#ifdef CONFIG_REBOOT
    k_sleep(K_MSEC(100));
    sys_reboot(0);
#endif
}

static void s3_timeout_handler(struct k_work *work)
{
    ARG_UNUSED(work);
    uint8_t old_ses = uds_session;
    if (old_ses != UDS_SESSION_DEFAULT) {
        uds_session = UDS_SESSION_DEFAULT;
        uds_security_unlocked = false;
        uds_publish_diag(DIAG_CMD_SET_SESSION);
        uds_publish_diag(DIAG_CMD_SET_SECURITY);
        printk("[UDS] S3Server timeout: session 0x%02X → DEFAULT, security locked\n", old_ses);
    }
}

static void s3_start(void)
{
    k_work_reschedule(&s3_timeout_work, K_MSEC(S3_SERVER_TIMEOUT_MS));
}

static void s3_stop(void)
{
    k_work_cancel_delayable(&s3_timeout_work);
}

void uds_init(void)
{
    if (uds_initialized)
        return;
    k_work_init_delayable(&s3_timeout_work, s3_timeout_handler);
    k_work_init_delayable(&reboot_work, reboot_handler);
    uds_initialized = true;
}

void uds_reset(void)
{
    uds_session = UDS_SESSION_DEFAULT;
    uds_security_unlocked = false;
    s3_stop();
}

uint8_t uds_get_session(void)
{
    return uds_session;
}

bool uds_get_security(void)
{
    return uds_security_unlocked;
}

void uds_test_set_session(uint8_t session)
{
    uds_session = session;
}

void uds_test_set_security(bool unlocked)
{
    uds_security_unlocked = unlocked;
}

static void neg_rsp(uint8_t sid, uint8_t nrc)
{
    resp_buf[0] = 0x7F;
    resp_buf[1] = sid;
    resp_buf[2] = nrc;
    rsp_len = 3;
}

static uint8_t count_dtcs_by_mask(uint8_t mask)
{
    dtc_entry_t entries[MAX_DTC_COUNT];
    uint8_t n = dem_get_all(entries, MAX_DTC_COUNT);
    uint8_t cnt = 0;
    for (uint8_t i = 0; i < n; i++) {
        if (entries[i].status_byte & mask)
            cnt++;
    }
    return cnt;
}

static uint32_t float_to_be32(float f)
{
    uint32_t raw;
    memcpy(&raw, &f, sizeof(raw));
    return raw;
}

/* =================================================================
 * 0x10 – DiagnosticSessionControl
 * Request : 10 [subFunction]
 * Response: 50 [subFunction]
 * ================================================================ */
static void handle_0x10(const uint8_t *data, uint16_t len)
{
    if (len < 1) { neg_rsp(UDS_SID_DIAGNOSTIC_SESSION_CONTROL, UDS_NRC_IMLOIF); return; }

    uint8_t sub = data[0] & 0x7F;

    switch (sub) {
    case UDS_SESSION_DEFAULT:
        uds_session = sub;
        uds_security_unlocked = false;
        uds_publish_diag(DIAG_CMD_SET_SESSION);
        uds_publish_diag(DIAG_CMD_SET_SECURITY);
        s3_stop();
        break;
    case UDS_SESSION_PROGRAMMING:
    case UDS_SESSION_EXTENDED:
        uds_session = sub;
        uds_security_unlocked = false;
        uds_publish_diag(DIAG_CMD_SET_SESSION);
        uds_publish_diag(DIAG_CMD_SET_SECURITY);
        s3_start();
        break;
    default:
        neg_rsp(UDS_SID_DIAGNOSTIC_SESSION_CONTROL, UDS_NRC_SFNS);
        return;
    }

    printk("[UDS] Session 0x%02X, security locked, S3 timer %s\n",
           sub, (sub == UDS_SESSION_DEFAULT) ? "stopped" : "started (5s)");

    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_DIAGNOSTIC_SESSION_CONTROL + UDS_SID_RESPONSE_BASE;
    resp_buf[rsp_len++] = sub;
}

/* =================================================================
 * 0x11 – ECUReset
 * Request : 11 [subFunction]
 * Response: 51 [subFunction]
 * Sub 0x01 → hardReset
 * Sub 0x02 → keyOffOnReset
 * ================================================================ */
static void handle_0x11(const uint8_t *data, uint16_t len)
{
    if (len < 1) { neg_rsp(UDS_SID_ECU_RESET, UDS_NRC_IMLOIF); return; }

    uint8_t sub = data[0] & 0x7F;

    switch (sub) {
    case 0x01:
    case 0x02:
        rsp_len = 0;
        resp_buf[rsp_len++] = UDS_SID_ECU_RESET + UDS_SID_RESPONSE_BASE;
        resp_buf[rsp_len++] = sub;
        printk("[UDS] ECU reset (sub=0x%02X)\n", sub);
#ifdef CONFIG_REBOOT
        k_sleep(K_MSEC(10));
        sys_reboot(0);
#else
        printk("[UDS] Reboot simulated (CONFIG_REBOOT not enabled)\n");
#endif
        break;
    default:
        neg_rsp(UDS_SID_ECU_RESET, UDS_NRC_SFNS);
        break;
    }
}

/* =================================================================
 * 0x14 – ClearDiagnosticInformation
 * Request : 14 [DTCGroup_3bytes]
 * Response: 54 [DTCGroup_3bytes]
 * ================================================================ */
static void handle_0x14(const uint8_t *data, uint16_t len)
{
    if (len < 3) { neg_rsp(UDS_SID_CLEAR_DIAGNOSTIC_INFO, UDS_NRC_IMLOIF); return; }

    uint32_t group = ((uint32_t)data[0] << 16) | ((uint32_t)data[1] << 8) | data[2];
    if (group != 0xFFFFFF) {
        neg_rsp(UDS_SID_CLEAR_DIAGNOSTIC_INFO, UDS_NRC_ROOR);
        return;
    }

    dem_clear_all();

    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_CLEAR_DIAGNOSTIC_INFO + UDS_SID_RESPONSE_BASE;
    resp_buf[rsp_len++] = data[0];
    resp_buf[rsp_len++] = data[1];
    resp_buf[rsp_len++] = data[2];
}

/* =================================================================
 * 0x19 – ReadDTCInformation
 * ================================================================ */

static void handle_19_01(uint8_t mask)
{
    uint8_t cnt = count_dtcs_by_mask(mask);
    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_READ_DTC_INFO + UDS_SID_RESPONSE_BASE;
    resp_buf[rsp_len++] = 0x01;
    resp_buf[rsp_len++] = mask;
    resp_buf[rsp_len++] = 0;
    resp_buf[rsp_len++] = 0;
    resp_buf[rsp_len++] = 0;
    resp_buf[rsp_len++] = cnt;
}

static void handle_19_02(uint8_t mask)
{
    dtc_entry_t entries[MAX_DTC_COUNT];
    uint8_t n = dem_get_all(entries, MAX_DTC_COUNT);

    uint8_t idx[MAX_DTC_COUNT];
    uint8_t match_cnt = 0;
    for (uint8_t i = 0; i < n; i++) {
        if (entries[i].status_byte & mask)
            idx[match_cnt++] = i;
    }

    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_READ_DTC_INFO + UDS_SID_RESPONSE_BASE;
    resp_buf[rsp_len++] = 0x02;
    resp_buf[rsp_len++] = mask;
    resp_buf[rsp_len++] = match_cnt;

    for (uint8_t i = 0; i < match_cnt; i++) {
        uint32_t code = entries[idx[i]].dtc_code;
        resp_buf[rsp_len++] = (uint8_t)(code >> 16);
        resp_buf[rsp_len++] = (uint8_t)(code >> 8);
        resp_buf[rsp_len++] = (uint8_t)(code);
        resp_buf[rsp_len++] = entries[idx[i]].status_byte;
    }
}

static void handle_19_0A(void)
{
    dtc_entry_t entries[MAX_DTC_COUNT];
    uint8_t n = dem_get_all(entries, MAX_DTC_COUNT);

    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_READ_DTC_INFO + UDS_SID_RESPONSE_BASE;
    resp_buf[rsp_len++] = 0x0A;
    resp_buf[rsp_len++] = 0xFF;
    resp_buf[rsp_len++] = 0;
    resp_buf[rsp_len++] = 0;
    resp_buf[rsp_len++] = 0;
    resp_buf[rsp_len++] = n;

    for (uint8_t i = 0; i < n; i++) {
        uint32_t code = entries[i].dtc_code;
        resp_buf[rsp_len++] = (uint8_t)(code >> 16);
        resp_buf[rsp_len++] = (uint8_t)(code >> 8);
        resp_buf[rsp_len++] = (uint8_t)(code);
        resp_buf[rsp_len++] = entries[i].status_byte;
    }
}

static void build_19_04_rsp(uint32_t dtc, uint8_t record_num, uint8_t status,
                            uint16_t rpm, float temp, float speed,
                            float oil, uint8_t fuel, uint8_t throttle, uint8_t brake,
                            float batt_soc, float batt_voltage,
                            float batt_current, float batt_temp,
                            uint32_t timestamp_s, uint32_t current_uptime)
{
    int16_t temp_int = (int16_t)(temp * 10.0f + 0.5f);
    uint16_t speed_int = (uint16_t)(speed * 10.0f + 0.5f);
    uint32_t oil_be = float_to_be32(oil);

    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_READ_DTC_INFO + UDS_SID_RESPONSE_BASE;
    resp_buf[rsp_len++] = (uint8_t)(dtc >> 16);
    resp_buf[rsp_len++] = (uint8_t)(dtc >> 8);
    resp_buf[rsp_len++] = (uint8_t)(dtc);
    resp_buf[rsp_len++] = record_num;
    resp_buf[rsp_len++] = status;
    resp_buf[rsp_len++] = (uint8_t)(rpm >> 8);
    resp_buf[rsp_len++] = (uint8_t)(rpm);
    resp_buf[rsp_len++] = (uint8_t)(temp_int >> 8);
    resp_buf[rsp_len++] = (uint8_t)(temp_int);
    resp_buf[rsp_len++] = (uint8_t)(speed_int >> 8);
    resp_buf[rsp_len++] = (uint8_t)(speed_int);
    resp_buf[rsp_len++] = (uint8_t)(oil_be >> 24);
    resp_buf[rsp_len++] = (uint8_t)(oil_be >> 16);
    resp_buf[rsp_len++] = (uint8_t)(oil_be >> 8);
    resp_buf[rsp_len++] = (uint8_t)(oil_be);
    resp_buf[rsp_len++] = fuel;
    resp_buf[rsp_len++] = throttle;
    resp_buf[rsp_len++] = brake;

    uint32_t soc_be   = float_to_be32(batt_soc);
    uint32_t volt_be  = float_to_be32(batt_voltage);
    uint32_t curr_be  = float_to_be32(batt_current);
    uint32_t btemp_be = float_to_be32(batt_temp);
    resp_buf[rsp_len++] = (uint8_t)(soc_be >> 24);
    resp_buf[rsp_len++] = (uint8_t)(soc_be >> 16);
    resp_buf[rsp_len++] = (uint8_t)(soc_be >> 8);
    resp_buf[rsp_len++] = (uint8_t)(soc_be);
    resp_buf[rsp_len++] = (uint8_t)(volt_be >> 24);
    resp_buf[rsp_len++] = (uint8_t)(volt_be >> 16);
    resp_buf[rsp_len++] = (uint8_t)(volt_be >> 8);
    resp_buf[rsp_len++] = (uint8_t)(volt_be);
    resp_buf[rsp_len++] = (uint8_t)(curr_be >> 24);
    resp_buf[rsp_len++] = (uint8_t)(curr_be >> 16);
    resp_buf[rsp_len++] = (uint8_t)(curr_be >> 8);
    resp_buf[rsp_len++] = (uint8_t)(curr_be);
    resp_buf[rsp_len++] = (uint8_t)(btemp_be >> 24);
    resp_buf[rsp_len++] = (uint8_t)(btemp_be >> 16);
    resp_buf[rsp_len++] = (uint8_t)(btemp_be >> 8);
    resp_buf[rsp_len++] = (uint8_t)(btemp_be);
    resp_buf[rsp_len++] = (uint8_t)(timestamp_s >> 24);
    resp_buf[rsp_len++] = (uint8_t)(timestamp_s >> 16);
    resp_buf[rsp_len++] = (uint8_t)(timestamp_s >> 8);
    resp_buf[rsp_len++] = (uint8_t)(timestamp_s);
    resp_buf[rsp_len++] = (uint8_t)(current_uptime >> 24);
    resp_buf[rsp_len++] = (uint8_t)(current_uptime >> 16);
    resp_buf[rsp_len++] = (uint8_t)(current_uptime >> 8);
    resp_buf[rsp_len++] = (uint8_t)(current_uptime);
}

static void handle_19_04(uint32_t dtc, uint8_t record_num)
{
    if (record_num != 1) {
        neg_rsp(UDS_SID_READ_DTC_INFO, UDS_NRC_ROOR);
        return;
    }

    ff_snapshot_t snapshots[MAX_DTC_COUNT];
    uint8_t n = dem_get_freeze_frames(snapshots, MAX_DTC_COUNT);

    ff_snapshot_t *found = NULL;
    for (uint8_t i = 0; i < n; i++) {
        if (snapshots[i].dtc_code == dtc) {
            found = &snapshots[i];
            break;
        }
    }

    dtc_entry_t entry_buf;
    bool entry_exists = dem_find_entry(dtc, &entry_buf);
    uint8_t status = entry_exists ? entry_buf.status_byte : 0;

    ecu_state_zbus_t state = uds_read_ecu_state();

    uint32_t now_s = (uint32_t)(k_uptime_get() / 1000);

    if (found) {
        build_19_04_rsp(dtc, record_num, status,
                        found->ff_rpm, found->ff_temp, found->ff_speed,
                        found->ff_oil_pressure, found->ff_fuel_level,
                        found->ff_throttle, found->ff_brake,
                        found->ff_batt_soc, found->ff_batt_voltage,
                        found->ff_batt_current, found->ff_batt_temp,
                        found->ff_timestamp_cycles, now_s);
        return;
    }

    if (!entry_exists) {
        neg_rsp(UDS_SID_READ_DTC_INFO, UDS_NRC_CNC);
        return;
    }

    build_19_04_rsp(dtc, record_num, status,
                    state.engine_rpm,
                    state.coolant_temp,
                    state.vehicle_speed,
                    state.oil_pressure,
                    state.fuel_level,
                    state.throttle_pedal,
                    state.brake_pedal,
                    state.battery_soc,
                    state.battery_voltage,
                    state.battery_current,
                    state.battery_temp,
                    now_s, now_s);
}

static void handle_19_50(const uint8_t *data, uint16_t len)
{
    if (len < 4) { neg_rsp(UDS_SID_READ_DTC_INFO, UDS_NRC_IMLOIF); return; }
    uint32_t dtc = ((uint32_t)data[1] << 16) | ((uint32_t)data[2] << 8) | data[3];
    if (!dem_remove_entry(dtc)) {
        neg_rsp(UDS_SID_READ_DTC_INFO, UDS_NRC_CNC);
        return;
    }
    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_READ_DTC_INFO + UDS_SID_RESPONSE_BASE;
    resp_buf[rsp_len++] = 0x50;
    resp_buf[rsp_len++] = data[1];
    resp_buf[rsp_len++] = data[2];
    resp_buf[rsp_len++] = data[3];
}

static void handle_19_51(const uint8_t *data, uint16_t len)
{
    if (len < 5) { neg_rsp(UDS_SID_READ_DTC_INFO, UDS_NRC_IMLOIF); return; }
    uint32_t dtc = ((uint32_t)data[1] << 16) | ((uint32_t)data[2] << 8) | data[3];
    if (!dem_set_status(dtc, data[4])) {
        neg_rsp(UDS_SID_READ_DTC_INFO, UDS_NRC_CNC);
        return;
    }
    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_READ_DTC_INFO + UDS_SID_RESPONSE_BASE;
    resp_buf[rsp_len++] = 0x51;
    resp_buf[rsp_len++] = data[1];
    resp_buf[rsp_len++] = data[2];
    resp_buf[rsp_len++] = data[3];
    resp_buf[rsp_len++] = data[4];
}

static void handle_0x19(const uint8_t *data, uint16_t len)
{
    if (len < 1) { neg_rsp(UDS_SID_READ_DTC_INFO, UDS_NRC_IMLOIF); return; }

    uint8_t sub = data[0] & 0x7F;

    switch (sub) {
    case UDS_19_SUB_REPORT_NUMBER_BY_MASK:
        handle_19_01(data[1]);
        break;
    case UDS_19_SUB_REPORT_DTC_BY_MASK:
        handle_19_02(data[1]);
        break;
    case UDS_19_SUB_REPORT_SNAPSHOT_BY_DTC: {
        if (len < 5) { neg_rsp(UDS_SID_READ_DTC_INFO, UDS_NRC_IMLOIF); return; }
        uint32_t dtc = ((uint32_t)data[1] << 16) | ((uint32_t)data[2] << 8) | data[3];
        handle_19_04(dtc, data[4]);
        break;
    }
    case UDS_19_SUB_REPORT_SUPPORTED_DTC:
        handle_19_0A();
        break;
    case UDS_19_SUB_DELETE_DTC:
        handle_19_50(data, len);
        break;
    case UDS_19_SUB_SET_DTC_STATUS:
        handle_19_51(data, len);
        break;
    default:
        neg_rsp(UDS_SID_READ_DTC_INFO, UDS_NRC_SFNS);
        break;
    }
}

/* =================================================================
 * 0x22 – ReadDataByIdentifier
 * Request : 22 [DID1_hi] [DID1_lo] [DID2_hi] [DID2_lo] ...
 * Response: 62 [DID1_hi] [DID1_lo] [data1...] [DID2_hi] [DID2_lo] [data2...] ...
 * Supports batch reads: multiple DIDs in a single request.
 * ================================================================ */

static bool encode_single_did(uint16_t did, const ecu_state_zbus_t *state)
{
    switch (did) {
    case DID_ENGINE_RPM: {
        uint16_t rpm = state->engine_rpm;
        resp_buf[rsp_len++] = (uint8_t)(rpm >> 8);
        resp_buf[rsp_len++] = (uint8_t)(rpm);
        return true;
    }
    case DID_COOLANT_TEMP: {
        uint32_t be = float_to_be32(state->coolant_temp);
        resp_buf[rsp_len++] = (uint8_t)(be >> 24);
        resp_buf[rsp_len++] = (uint8_t)(be >> 16);
        resp_buf[rsp_len++] = (uint8_t)(be >> 8);
        resp_buf[rsp_len++] = (uint8_t)(be);
        return true;
    }
    case DID_VEHICLE_SPEED: {
        uint32_t be = float_to_be32(state->vehicle_speed);
        resp_buf[rsp_len++] = (uint8_t)(be >> 24);
        resp_buf[rsp_len++] = (uint8_t)(be >> 16);
        resp_buf[rsp_len++] = (uint8_t)(be >> 8);
        resp_buf[rsp_len++] = (uint8_t)(be);
        return true;
    }
    case DID_OIL_PRESSURE: {
        uint32_t be = float_to_be32(state->oil_pressure);
        resp_buf[rsp_len++] = (uint8_t)(be >> 24);
        resp_buf[rsp_len++] = (uint8_t)(be >> 16);
        resp_buf[rsp_len++] = (uint8_t)(be >> 8);
        resp_buf[rsp_len++] = (uint8_t)(be);
        return true;
    }
    case DID_FUEL_LEVEL: {
        resp_buf[rsp_len++] = state->fuel_level;
        return true;
    }
    case DID_GEAR: {
        resp_buf[rsp_len++] = state->gear;
        return true;
    }
    case DID_VIN: {
        for (uint8_t i = 0; i < VIN_LEN; i++)
            resp_buf[rsp_len++] = (uint8_t)state->vin[i];
        return true;
    }
    case DID_MAC: {
        for (uint8_t i = 0; i < 6; i++)
            resp_buf[rsp_len++] = state->mac[i];
        return true;
    }
    case DID_WIFI_SSID: {
        char buf[WIFI_SSID_MAX] = {0};
        if (nvm_load_wifi_ssid(buf, sizeof(buf)) > 0) {
            for (uint8_t i = 0; buf[i] && i < sizeof(buf); i++)
                resp_buf[rsp_len++] = (uint8_t)buf[i];
        }
        return true;
    }
    case DID_WIFI_PSK: {
        char buf[WIFI_PSK_MAX] = {0};
        if (nvm_load_wifi_psk(buf, sizeof(buf)) > 0) {
            for (uint8_t i = 0; buf[i] && i < sizeof(buf); i++)
                resp_buf[rsp_len++] = (uint8_t)buf[i];
        }
        return true;
    }
    case DID_DRIVE_MODE: {
        resp_buf[rsp_len++] = (uint8_t)state->drive_mode;
        return true;
    }
    case DID_UDS_SESSION: {
        resp_buf[rsp_len++] = uds_session;
        return true;
    }
    case DID_SECURITY_STATUS: {
        resp_buf[rsp_len++] = uds_security_unlocked ? 1 : 0;
        return true;
    }
    case DID_ECU_VERSION: {
        const char *ver = ECU_VERSION;
        while (*ver)
            resp_buf[rsp_len++] = (uint8_t)*(ver++);
        return true;
    }
    case DID_BATT_SOC: {
        uint32_t be = float_to_be32(state->battery_soc);
        resp_buf[rsp_len++] = (uint8_t)(be >> 24);
        resp_buf[rsp_len++] = (uint8_t)(be >> 16);
        resp_buf[rsp_len++] = (uint8_t)(be >> 8);
        resp_buf[rsp_len++] = (uint8_t)(be);
        return true;
    }
    case DID_BATT_VOLTAGE: {
        uint32_t be = float_to_be32(state->battery_voltage);
        resp_buf[rsp_len++] = (uint8_t)(be >> 24);
        resp_buf[rsp_len++] = (uint8_t)(be >> 16);
        resp_buf[rsp_len++] = (uint8_t)(be >> 8);
        resp_buf[rsp_len++] = (uint8_t)(be);
        return true;
    }
    case DID_BATT_CURRENT: {
        uint32_t be = float_to_be32(state->battery_current);
        resp_buf[rsp_len++] = (uint8_t)(be >> 24);
        resp_buf[rsp_len++] = (uint8_t)(be >> 16);
        resp_buf[rsp_len++] = (uint8_t)(be >> 8);
        resp_buf[rsp_len++] = (uint8_t)(be);
        return true;
    }
    case DID_BATT_TEMP: {
        uint32_t be = float_to_be32(state->battery_temp);
        resp_buf[rsp_len++] = (uint8_t)(be >> 24);
        resp_buf[rsp_len++] = (uint8_t)(be >> 16);
        resp_buf[rsp_len++] = (uint8_t)(be >> 8);
        resp_buf[rsp_len++] = (uint8_t)(be);
        return true;
    }
    default:
        return false;
    }
}

static void handle_0x22(const uint8_t *data, uint16_t len)
{
    if (len < 2) { neg_rsp(UDS_SID_READ_DATA_BY_IDENTIFIER, UDS_NRC_IMLOIF); return; }

    ecu_state_zbus_t state = uds_read_ecu_state();

    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_READ_DATA_BY_IDENTIFIER + UDS_SID_RESPONSE_BASE;

    uint16_t pos = 0;
    bool any_ok = false;

    while (pos + 1 < len) {
        uint16_t did = ((uint16_t)data[pos] << 8) | data[pos + 1];
        pos += 2;

        uint16_t did_start = rsp_len;
        resp_buf[rsp_len++] = data[pos - 2];
        resp_buf[rsp_len++] = data[pos - 1];

        if (encode_single_did(did, &state)) {
            any_ok = true;
        } else {
            rsp_len = did_start;
        }
    }

    if (!any_ok) {
        rsp_len = 0;
        neg_rsp(UDS_SID_READ_DATA_BY_IDENTIFIER, UDS_NRC_ROOR);
    }
}

/* =================================================================
 * 0x27 – SecurityAccess
 * Request : 27 [subFunction] [data...]
 * Response: 67 [subFunction] [seed...]
 * Sub 0x01 → requestSeed  (ECU returns 4-byte seed)
 * Sub 0x02 → sendKey      (tool sends key = ~seed)
 * ================================================================ */
static void handle_0x27(const uint8_t *data, uint16_t len)
{
    if (len < 1) { neg_rsp(UDS_SID_SECURITY_ACCESS, UDS_NRC_IMLOIF); return; }

    uint8_t sub = data[0] & 0x7F;

    switch (sub) {
    case UDS_27_SUB_REQUEST_SEED: {
        security_seed = ((uint32_t)k_cycle_get_32() & 0x7FFFFFFF) | 0x80000000;
        rsp_len = 0;
        resp_buf[rsp_len++] = UDS_SID_SECURITY_ACCESS + UDS_SID_RESPONSE_BASE;
        resp_buf[rsp_len++] = 0x01;
        resp_buf[rsp_len++] = (uint8_t)(security_seed >> 24);
        resp_buf[rsp_len++] = (uint8_t)(security_seed >> 16);
        resp_buf[rsp_len++] = (uint8_t)(security_seed >> 8);
        resp_buf[rsp_len++] = (uint8_t)(security_seed);
        printk("[UDS] Seed 0x%08X issued\n", security_seed);
        break;
    }
    case UDS_27_SUB_SEND_KEY: {
        if (len < 5) { neg_rsp(UDS_SID_SECURITY_ACCESS, UDS_NRC_IMLOIF); return; }
        uint32_t key = ((uint32_t)data[1] << 24) |
                       ((uint32_t)data[2] << 16) |
                       ((uint32_t)data[3] << 8)  |
                       data[4];
        if (key != ~security_seed) {
            printk("[UDS] Key 0x%08X rejected\n", key);
            neg_rsp(UDS_SID_SECURITY_ACCESS, UDS_NRC_SAD);
            return;
        }
        uds_security_unlocked = true;
        uds_publish_diag(DIAG_CMD_SET_SECURITY);
        printk("[UDS] Security unlocked\n");
        rsp_len = 0;
        resp_buf[rsp_len++] = UDS_SID_SECURITY_ACCESS + UDS_SID_RESPONSE_BASE;
        resp_buf[rsp_len++] = 0x02;
        break;
    }
    default:
        neg_rsp(UDS_SID_SECURITY_ACCESS, UDS_NRC_SFNS);
        break;
    }
}

/* =================================================================
 * 0x2E – WriteDataByIdentifier
 * Request : 2E [DID_hi] [DID_lo] [data...]
 * Response: 6E [DID_hi] [DID_lo]
 * ================================================================ */
static void handle_0x2E(const uint8_t *data, uint16_t len)
{
    if (len < 2) { neg_rsp(UDS_SID_WRITE_DATA_BY_IDENTIFIER, UDS_NRC_IMLOIF); return; }

    uint16_t did = ((uint16_t)data[0] << 8) | data[1];
    const uint8_t *payload = data + 2;
    uint16_t payload_len = len - 2;

    switch (did) {
    case DID_UDS_SESSION: {
        if (payload_len < 1) { neg_rsp(UDS_SID_WRITE_DATA_BY_IDENTIFIER, UDS_NRC_IMLOIF); return; }
        uds_session = payload[0];
        uds_publish_diag(DIAG_CMD_SET_SESSION);
        break;
    }
    case DID_SECURITY_STATUS: {
        if (payload_len < 1) { neg_rsp(UDS_SID_WRITE_DATA_BY_IDENTIFIER, UDS_NRC_IMLOIF); return; }
        uds_security_unlocked = (payload[0] != 0);
        uds_publish_diag(DIAG_CMD_SET_SECURITY);
        break;
    }
    case DID_VIN: {
        if (payload_len < VIN_LEN) { neg_rsp(UDS_SID_WRITE_DATA_BY_IDENTIFIER, UDS_NRC_IMLOIF); return; }
        uds_publish_diag(DIAG_CMD_SET_VIN);
        rsp_len = 0;
        resp_buf[rsp_len++] = UDS_SID_WRITE_DATA_BY_IDENTIFIER + UDS_SID_RESPONSE_BASE;
        resp_buf[rsp_len++] = (uint8_t)(DID_VIN >> 8);
        resp_buf[rsp_len++] = (uint8_t)(DID_VIN & 0xFF);
        printk("[UDS] VIN written: %.17s\n", payload);
        break;
    }
    case DID_MAC: {
        if (payload_len < 6) { neg_rsp(UDS_SID_WRITE_DATA_BY_IDENTIFIER, UDS_NRC_IMLOIF); return; }
        // MAC write not implemented in this simulator
        break;
    }
    case DID_WIFI_SSID: {
        uint8_t copy_len = payload_len < (WIFI_SSID_MAX - 1) ? payload_len : (WIFI_SSID_MAX - 1);
        char ssid[WIFI_SSID_MAX] = {0};
        memcpy(ssid, payload, copy_len);
        nvm_save_wifi_ssid(ssid);
        printk("[UDS] WiFi SSID written: \"%s\"\n", ssid);
        extern void wifi_reconnect_request(void);
        wifi_reconnect_request();
        break;
    }
    case DID_WIFI_PSK: {
        uint8_t copy_len = payload_len < (WIFI_PSK_MAX - 1) ? payload_len : (WIFI_PSK_MAX - 1);
        char psk[WIFI_PSK_MAX] = {0};
        memcpy(psk, payload, copy_len);
        nvm_save_wifi_psk(psk);
        printk("[UDS] WiFi PSK written (len=%u)\n", copy_len);
        extern void wifi_reconnect_request(void);
        wifi_reconnect_request();
        break;
    }
    case DID_DTC_STATUS: {
        if (payload_len < 4) { neg_rsp(UDS_SID_WRITE_DATA_BY_IDENTIFIER, UDS_NRC_IMLOIF); return; }
        uint32_t dtc = ((uint32_t)payload[0] << 16) |
                       ((uint32_t)payload[1] << 8)  |
                       payload[2];
        uint8_t status = payload[3];
        if (!dem_set_status(dtc, status)) {
            neg_rsp(UDS_SID_WRITE_DATA_BY_IDENTIFIER, UDS_NRC_CNC);
            return;
        }
        printk("[UDS] Wrote DTC 0x%06X status = 0x%02X via DID 0x200A\n", dtc, status);
        break;
    }
    default:
        neg_rsp(UDS_SID_WRITE_DATA_BY_IDENTIFIER, UDS_NRC_ROOR);
        return;
    }

    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_WRITE_DATA_BY_IDENTIFIER + UDS_SID_RESPONSE_BASE;
    resp_buf[rsp_len++] = data[0];
    resp_buf[rsp_len++] = data[1];
}

/* =================================================================
 * 0x31 – RoutineControl
 * Request : 31 [subFunction] [RID_hi] [RID_lo] [data...]
 * Response: 71 [subFunction] [RID_hi] [RID_lo] [data...]
 *
 * RID 0xFF00 – INJECT_FAULT (stub – FIM not included)
 * RID 0xFF01 – CLEAR_FAULTS (DEM DTCs only)
 * RID 0xFF02 – GET_FAULT_STATUS (stub – always returns 0)
 * ================================================================ */
static void handle_0x31(const uint8_t *data, uint16_t len)
{
    if (len < 3) {
        neg_rsp(UDS_SID_ROUTINE_CONTROL, UDS_NRC_IMLOIF);
        return;
    }

    uint8_t sub = data[0] & 0x7F;
    uint16_t rid = ((uint16_t)data[1] << 8) | data[2];

    switch (rid) {
    case RID_INJECT_FAULT: {
        if (sub != UDS_31_SUB_START) {
            neg_rsp(UDS_SID_ROUTINE_CONTROL, UDS_NRC_SFNS);
            return;
        }
        if (len < 14) {
            neg_rsp(UDS_SID_ROUTINE_CONTROL, UDS_NRC_IMLOIF);
            return;
        }
        uint8_t sig_id   = data[3];
        uint8_t inj_type = data[4];
        uint8_t duration = data[5];
        /* Reassemble big-endian floats from wire into LE target */
        uint32_t raw1 = ((uint32_t)data[6]  << 24) | ((uint32_t)data[7]  << 16) |
                        ((uint32_t)data[8]  << 8)  |  (uint32_t)data[9];
        uint32_t raw2 = ((uint32_t)data[10] << 24) | ((uint32_t)data[11] << 16) |
                        ((uint32_t)data[12] << 8)  |  (uint32_t)data[13];
        float param1;
        float param2;
        memcpy(&param1, &raw1, sizeof(float));
        memcpy(&param2, &raw2, sizeof(float));

        if (sig_id < 0x01 || sig_id > UDS_SIG_ID_MAX) {
            neg_rsp(UDS_SID_ROUTINE_CONTROL, UDS_NRC_ROOR);
            return;
        }
        if (inj_type > INJ_TYPE_OSCILLATE) {
            neg_rsp(UDS_SID_ROUTINE_CONTROL, UDS_NRC_ROOR);
            return;
        }

        fault_signal_t sig = (fault_signal_t)(sig_id - 1);
        fault_type_t   type = (fault_type_t)inj_type;

        if (duration == 0) {
            plant_fault_inject(sig, type, 0, 0.0f, 0.0f);
            printk("[UDS] INJECT_FAULT: sig=0x%02X STOPPED\n", sig_id);
        } else {
            plant_fault_inject(sig, type, duration, param1, param2);
            printk("[UDS] INJECT_FAULT: sig=0x%02X type=%u dur=%us p1=%.2f p2=%.2f\n",
                   sig_id, inj_type, duration, (double)param1, (double)param2);
        }

        rsp_len = 0;
        resp_buf[rsp_len++] = UDS_SID_ROUTINE_CONTROL + UDS_SID_RESPONSE_BASE;
        resp_buf[rsp_len++] = sub;
        resp_buf[rsp_len++] = data[1];
        resp_buf[rsp_len++] = data[2];
        resp_buf[rsp_len++] = sig_id;
        resp_buf[rsp_len++] = inj_type;
        resp_buf[rsp_len++] = duration;
        resp_buf[rsp_len++] = data[6];
        resp_buf[rsp_len++] = data[7];
        resp_buf[rsp_len++] = data[8];
        resp_buf[rsp_len++] = data[9];
        resp_buf[rsp_len++] = data[10];
        resp_buf[rsp_len++] = data[11];
        resp_buf[rsp_len++] = data[12];
        resp_buf[rsp_len++] = data[13];
        break;
    }

    case RID_CLEAR_FAULTS: {
        if (sub != UDS_31_SUB_START) {
            neg_rsp(UDS_SID_ROUTINE_CONTROL, UDS_NRC_SFNS);
            return;
        }
        dem_clear_all();
        printk("[UDS] CLEAR_FAULTS: DEM DTCs cleared\n");

        rsp_len = 0;
        resp_buf[rsp_len++] = UDS_SID_ROUTINE_CONTROL + UDS_SID_RESPONSE_BASE;
        resp_buf[rsp_len++] = sub;
        resp_buf[rsp_len++] = data[1];
        resp_buf[rsp_len++] = data[2];
        break;
    }

    case RID_GET_FAULT_STATUS: {
        if (sub != UDS_31_SUB_REQUEST_RESULTS) {
            neg_rsp(UDS_SID_ROUTINE_CONTROL, UDS_NRC_SFNS);
            return;
        }

        rsp_len = 0;
        resp_buf[rsp_len++] = UDS_SID_ROUTINE_CONTROL + UDS_SID_RESPONSE_BASE;
        resp_buf[rsp_len++] = sub;
        resp_buf[rsp_len++] = data[1];
        resp_buf[rsp_len++] = data[2];
        resp_buf[rsp_len++] = 0;
        for (int i = 0x01; i <= 0x09; i++) {
            resp_buf[rsp_len++] = plant_fault_is_active((uint8_t)i) ? 1 : 0;
        }
        break;
    }

    default:
        neg_rsp(UDS_SID_ROUTINE_CONTROL, UDS_NRC_ROOR);
        break;
    }
}

/* =================================================================
 * OTA state
 * ================================================================ */
#ifdef CONFIG_IMG_MANAGER
static struct flash_img_context ota_ctx;
static bool ota_in_progress;
static uint8_t ota_seq_counter;
#endif

/* =================================================================
 * 0x34 – RequestDownload
 * Request : 34 [dataFormatIdentifier=1] [memoryAddressLen+memorySizeLen=1]
 *           [memoryAddress=0] [memorySize=4]
 * Response: 74 [maxNumberOfBlockLength=4]
 * ================================================================ */
static void handle_0x34(const uint8_t *data, uint16_t len)
{
#ifndef CONFIG_IMG_MANAGER
    neg_rsp(UDS_SID_REQUEST_DOWNLOAD, UDS_NRC_UPLOADDOWNLOAD_NOT_ACCEPTED);
    return;
#else
    if (len < 6) { neg_rsp(UDS_SID_REQUEST_DOWNLOAD, UDS_NRC_IMLOIF); return; }

    uint8_t dfi = data[0];
    if (dfi != 0x00) {
        neg_rsp(UDS_SID_REQUEST_DOWNLOAD, UDS_NRC_UPLOADDOWNLOAD_NOT_ACCEPTED);
        return;
    }

    uint8_t addr_len = (data[1] >> 4) & 0x0F;
    uint8_t size_len = data[1] & 0x0F;
    (void)addr_len;

    if (size_len != 4) {
        neg_rsp(UDS_SID_REQUEST_DOWNLOAD, UDS_NRC_UPLOADDOWNLOAD_NOT_ACCEPTED);
        return;
    }

    int ret = flash_img_init(&ota_ctx);
    if (ret != 0) {
        printk("[UDS] flash_img_init failed: %d\n", ret);
        neg_rsp(UDS_SID_REQUEST_DOWNLOAD, UDS_NRC_GENERAL_PROGRAMMING_FAILURE);
        return;
    }

    ota_in_progress = true;
    ota_seq_counter = 1;

    printk("[UDS] RequestDownload accepted\n");

    uint32_t max_block = CONFIG_IMG_BLOCK_BUF_SIZE;
    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_REQUEST_DOWNLOAD + UDS_SID_RESPONSE_BASE;
    resp_buf[rsp_len++] = (uint8_t)(max_block >> 24);
    resp_buf[rsp_len++] = (uint8_t)(max_block >> 16);
    resp_buf[rsp_len++] = (uint8_t)(max_block >> 8);
    resp_buf[rsp_len++] = (uint8_t)(max_block);
#endif
}

/* =================================================================
 * 0x36 – TransferData
 * Request : 36 [blockSequenceCounter=1] [data...]
 * Response: 76 [blockSequenceCounter]
 * ================================================================ */
static void handle_0x36(const uint8_t *data, uint16_t len)
{
#ifndef CONFIG_IMG_MANAGER
    neg_rsp(UDS_SID_TRANSFER_DATA, UDS_NRC_UPLOADDOWNLOAD_NOT_ACCEPTED);
    return;
#else
    if (!ota_in_progress) {
        neg_rsp(UDS_SID_TRANSFER_DATA, UDS_NRC_UPLOADDOWNLOAD_NOT_ACCEPTED);
        return;
    }

    if (len < 2) { neg_rsp(UDS_SID_TRANSFER_DATA, UDS_NRC_IMLOIF); return; }

    uint8_t seq = data[0];
    if (seq != ota_seq_counter) {
        printk("[UDS] TransferData seq mismatch: got %d, expected %d\n", seq, ota_seq_counter);
        neg_rsp(UDS_SID_TRANSFER_DATA, UDS_NRC_WRONG_BLOCK_SEQUENCE_COUNTER);
        return;
    }

    const uint8_t *payload = data + 1;
    uint16_t payload_len = len - 1;

    bool flush = (payload_len == 0);
    int ret = flash_img_buffered_write(&ota_ctx, payload, payload_len, flush);
    if (ret != 0) {
        printk("[UDS] flash_img_buffered_write failed: %d\n", ret);
        ota_in_progress = false;
        neg_rsp(UDS_SID_TRANSFER_DATA, UDS_NRC_GENERAL_PROGRAMMING_FAILURE);
        return;
    }

    ota_seq_counter++;
    if (ota_seq_counter == 0) {
        ota_seq_counter = 1;
    }

    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_TRANSFER_DATA + UDS_SID_RESPONSE_BASE;
    resp_buf[rsp_len++] = seq;
#endif
}

/* =================================================================
 * 0x37 – TransferExit
 * Request : 37
 * Response: 77
 * ================================================================ */
static void handle_0x37(const uint8_t *data, uint16_t len)
{
#ifndef CONFIG_IMG_MANAGER
    neg_rsp(UDS_SID_TRANSFER_EXIT, UDS_NRC_UPLOADDOWNLOAD_NOT_ACCEPTED);
    return;
#else
    (void)data;
    (void)len;

    if (!ota_in_progress) {
        neg_rsp(UDS_SID_TRANSFER_EXIT, UDS_NRC_UPLOADDOWNLOAD_NOT_ACCEPTED);
        return;
    }

    int ret = flash_img_buffered_write(&ota_ctx, NULL, 0, true);
    if (ret != 0) {
        printk("[UDS] TransferExit flush failed: %d\n", ret);
        ota_in_progress = false;
        neg_rsp(UDS_SID_TRANSFER_EXIT, UDS_NRC_GENERAL_PROGRAMMING_FAILURE);
        return;
    }

    size_t written = flash_img_bytes_written(&ota_ctx);
    printk("[UDS] TransferExit: %zu bytes written to slot\n", written);

    ret = boot_request_upgrade(BOOT_UPGRADE_TEST);
    if (ret != 0) {
        printk("[UDS] boot_request_upgrade failed: %d\n", ret);
    } else {
        printk("[UDS] Upgrade requested, rebooting...\n");
    }

    ota_in_progress = false;

    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_TRANSFER_EXIT + UDS_SID_RESPONSE_BASE;

    k_work_schedule(&reboot_work, K_MSEC(500));
#endif
}

/* =================================================================
 * 0x3E – TesterPresent
 * Request : 3E [subFunction=0x00 | 0x80]
 * Response: 7E [subFunction]  (omitted if suppressBit set)
 * ================================================================ */
static void handle_0x3E(const uint8_t *data, uint16_t len)
{
    uint8_t sub = (len >= 1) ? (data[0] & 0x7F) : 0x00;

    s3_start();

    if (len >= 1 && (data[0] & 0x80)) {
        rsp_len = 0;
        return;
    }

    rsp_len = 0;
    resp_buf[rsp_len++] = UDS_SID_TESTER_PRESENT + UDS_SID_RESPONSE_BASE;
    if (len >= 1)
        resp_buf[rsp_len++] = sub;
}

/* =================================================================
 * Session / Security access matrix
 * ================================================================ */

static uint8_t check_session_access(uint8_t sid)
{
    uint8_t ses = uds_session;

    if (ses == UDS_SESSION_DEFAULT) {
        switch (sid) {
        case UDS_SID_DIAGNOSTIC_SESSION_CONTROL:
        case UDS_SID_TESTER_PRESENT:
        case UDS_SID_READ_DATA_BY_IDENTIFIER:
        case UDS_SID_READ_DTC_INFO:
            return 0;
        case UDS_SID_SECURITY_ACCESS:
            return UDS_NRC_SFNSIAS;
        default:
            return UDS_NRC_SNS;
        }
    }

    if (ses == UDS_SESSION_EXTENDED)
        return 0;

    if (ses == UDS_SESSION_PROGRAMMING) {
        switch (sid) {
        case UDS_SID_DIAGNOSTIC_SESSION_CONTROL:
        case UDS_SID_TESTER_PRESENT:
        case UDS_SID_SECURITY_ACCESS:
        case UDS_SID_WRITE_DATA_BY_IDENTIFIER:
        case UDS_SID_REQUEST_DOWNLOAD:
        case UDS_SID_TRANSFER_DATA:
        case UDS_SID_TRANSFER_EXIT:
        case UDS_SID_READ_DATA_BY_IDENTIFIER:
        case UDS_SID_READ_DTC_INFO:
            return 0;
        default:
            return UDS_NRC_SNS;
        }
    }

    return UDS_NRC_SNS;
}

static uint8_t check_security_access(uint8_t sid)
{
    if (uds_security_unlocked)
        return 0;

    switch (sid) {
    case UDS_SID_ECU_RESET:
    case UDS_SID_CLEAR_DIAGNOSTIC_INFO:
    case UDS_SID_WRITE_DATA_BY_IDENTIFIER:
    case UDS_SID_REQUEST_DOWNLOAD:
    case UDS_SID_TRANSFER_DATA:
    case UDS_SID_TRANSFER_EXIT:
    case UDS_SID_ROUTINE_CONTROL:
        return UDS_NRC_SAD;
    default:
        return 0;
    }
}

/* =================================================================
 * Main dispatcher
 * ================================================================ */
bool uds_process_request(const uds_message_t *req, uds_message_t *rsp)
{
    if (!req || !rsp || !req->data || req->len < 1)
        return false;

    if (!uds_initialized)
        uds_init();

    memset(resp_buf, 0, sizeof(resp_buf));
    rsp_len = 0;

    uint8_t sid = req->data[0];

    if (sid == UDS_SID_DIAGNOSTIC_SESSION_CONTROL) {
        handle_0x10(req->data + 1, req->len - 1);
        goto out;
    }

    {
        uint8_t nrc = check_session_access(sid);
        if (nrc) { neg_rsp(sid, nrc); goto out; }
    }

    {
        uint8_t nrc = check_security_access(sid);
        if (nrc) { neg_rsp(sid, nrc); goto out; }
    }

    /* Restart S3 timer on any valid (session-allowed) request */
    s3_start();

    switch (sid) {
    case UDS_SID_REQUEST_DOWNLOAD:
        handle_0x34(req->data + 1, req->len - 1);
        break;
    case UDS_SID_TRANSFER_DATA:
        handle_0x36(req->data + 1, req->len - 1);
        break;
    case UDS_SID_TRANSFER_EXIT:
        handle_0x37(req->data + 1, req->len - 1);
        break;
    case UDS_SID_TESTER_PRESENT:
        handle_0x3E(req->data + 1, req->len - 1);
        break;
    case UDS_SID_ECU_RESET:
        handle_0x11(req->data + 1, req->len - 1);
        break;
    case UDS_SID_SECURITY_ACCESS:
        handle_0x27(req->data + 1, req->len - 1);
        break;
    case UDS_SID_READ_DTC_INFO:
        handle_0x19(req->data + 1, req->len - 1);
        break;
    case UDS_SID_CLEAR_DIAGNOSTIC_INFO:
        handle_0x14(req->data + 1, req->len - 1);
        break;
    case UDS_SID_READ_DATA_BY_IDENTIFIER:
        handle_0x22(req->data + 1, req->len - 1);
        break;
    case UDS_SID_WRITE_DATA_BY_IDENTIFIER:
        handle_0x2E(req->data + 1, req->len - 1);
        break;
    case UDS_SID_ROUTINE_CONTROL:
        handle_0x31(req->data + 1, req->len - 1);
        break;
    default:
        neg_rsp(sid, UDS_NRC_SNS);
        break;
    }

out:
    rsp->data = resp_buf;
    rsp->len  = rsp_len;
    return true;
}
