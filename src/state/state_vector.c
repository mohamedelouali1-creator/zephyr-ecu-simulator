#include "state_vector.h"
#include <zephyr/sys/printk.h>
#include <string.h>

static ecu_state_t ecu_data;
static K_MUTEX_DEFINE(ecu_state_mutex);

void ecu_state_init(void)
{
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);

    ecu_data.engine_rpm           = 0;
    ecu_data.coolant_temp         = 25.0f;
    ecu_data.vehicle_speed        = 0.0f;
    ecu_data.current_uds_session  = 0x01;
    ecu_data.security_unlocked    = false;
    ecu_data.current_drive_mode   = DRIVE_MODE_CITY;
    ecu_data.current_gear         = 1;
    ecu_data.brake_pedal_pos      = 0;
    ecu_data.throttle_pedal_pos   = 35;
    ecu_data.oil_pressure         = 0.5f;
    ecu_data.fuel_level           = 50;
    memcpy(ecu_data.vin, "VF38R5HZ0AS000001", VIN_LEN + 1);
    {
        uint8_t m[6] = {0x68, 0xB6, 0xB3, 0x3D, 0x75, 0xFC};
        memcpy(ecu_data.mac, m, 6);
    }

    k_mutex_unlock(&ecu_state_mutex);

    printk("[STATE] Vehicle state initialized (VIN: VF38R5HZ0AS000001)\n");
}

void ecu_state_set_rpm(uint16_t rpm)
{
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    ecu_data.engine_rpm = rpm;
    k_mutex_unlock(&ecu_state_mutex);
}

void ecu_state_set_temp(float temp)
{
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    ecu_data.coolant_temp = temp;
    k_mutex_unlock(&ecu_state_mutex);
}

void ecu_state_set_speed(float speed)
{
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    ecu_data.vehicle_speed = speed;
    k_mutex_unlock(&ecu_state_mutex);
}

void ecu_state_set_drive_mode(drive_mode_t mode)
{
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    ecu_data.current_drive_mode = mode;
    k_mutex_unlock(&ecu_state_mutex);
}

void ecu_state_set_uds_session(uint8_t session)
{
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    ecu_data.current_uds_session = session;
    k_mutex_unlock(&ecu_state_mutex);
}

void ecu_state_set_security_status(bool unlocked)
{
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    ecu_data.security_unlocked = unlocked;
    k_mutex_unlock(&ecu_state_mutex);
}

uint16_t ecu_state_get_rpm(void)
{
    uint16_t val;
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    val = ecu_data.engine_rpm;
    k_mutex_unlock(&ecu_state_mutex);
    return val;
}

float ecu_state_get_temp(void)
{
    float val;
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    val = ecu_data.coolant_temp;
    k_mutex_unlock(&ecu_state_mutex);
    return val;
}

float ecu_state_get_speed(void)
{
    float val;
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    val = ecu_data.vehicle_speed;
    k_mutex_unlock(&ecu_state_mutex);
    return val;
}

drive_mode_t ecu_state_get_drive_mode(void)
{
    drive_mode_t mode;
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    mode = ecu_data.current_drive_mode;
    k_mutex_unlock(&ecu_state_mutex);
    return mode;
}

uint8_t ecu_state_get_gear(void)
{
    uint8_t val;
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    val = ecu_data.current_gear;
    k_mutex_unlock(&ecu_state_mutex);
    return val;
}

void ecu_state_set_gear(uint8_t gear)
{
    if (gear < 1) gear = 1;
    if (gear > 6) gear = 6;
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    ecu_data.current_gear = gear;
    k_mutex_unlock(&ecu_state_mutex);
}

uint8_t ecu_state_get_uds_session(void)
{
    uint8_t val;
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    val = ecu_data.current_uds_session;
    k_mutex_unlock(&ecu_state_mutex);
    return val;
}

bool ecu_state_get_security_status(void)
{
    bool val;
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    val = ecu_data.security_unlocked;
    k_mutex_unlock(&ecu_state_mutex);
    return val;
}

uint8_t ecu_state_get_brake_pedal(void)
{
    uint8_t val;
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    val = ecu_data.brake_pedal_pos;
    k_mutex_unlock(&ecu_state_mutex);
    return val;
}

uint8_t ecu_state_get_throttle_pedal(void)
{
    uint8_t val;
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    val = ecu_data.throttle_pedal_pos;
    k_mutex_unlock(&ecu_state_mutex);
    return val;
}

void ecu_state_set_brake_pedal(uint8_t pos)
{
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    ecu_data.brake_pedal_pos = pos;
    k_mutex_unlock(&ecu_state_mutex);
}

void ecu_state_set_throttle_pedal(uint8_t pos)
{
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    ecu_data.throttle_pedal_pos = pos;
    k_mutex_unlock(&ecu_state_mutex);
}

float ecu_state_get_oil_pressure(void)
{
    float val;
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    val = ecu_data.oil_pressure;
    k_mutex_unlock(&ecu_state_mutex);
    return val;
}

void ecu_state_set_oil_pressure(float pressure)
{
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    ecu_data.oil_pressure = pressure;
    k_mutex_unlock(&ecu_state_mutex);
}

uint8_t ecu_state_get_fuel_level(void)
{
    uint8_t val;
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    val = ecu_data.fuel_level;
    k_mutex_unlock(&ecu_state_mutex);
    return val;
}

void ecu_state_set_fuel_level(uint8_t level)
{
    if (level > 100) level = 100;
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    ecu_data.fuel_level = level;
    k_mutex_unlock(&ecu_state_mutex);
}

const char *ecu_state_get_vin(void)
{
    return ecu_data.vin;
}

void ecu_state_set_vin(const char *vin)
{
    k_mutex_lock(&ecu_state_mutex, K_FOREVER);
    memcpy(ecu_data.vin, vin, VIN_LEN);
    ecu_data.vin[VIN_LEN] = '\0';
    k_mutex_unlock(&ecu_state_mutex);
}

const uint8_t *ecu_state_get_mac(void)
{
    return ecu_data.mac;
}

const char *ecu_state_get_version(void)
{
    return ECU_VERSION;
}
