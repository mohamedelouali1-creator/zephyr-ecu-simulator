#ifndef STATE_VECTOR_H
#define STATE_VECTOR_H

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdbool.h>

typedef enum {
    DRIVE_MODE_CITY = 0,
    DRIVE_MODE_HIGHWAY,
    DRIVE_MODE_SPORT
} drive_mode_t;

#define VIN_LEN 17

#define ECU_VERSION "1.0"

typedef struct {
    uint16_t engine_rpm;
    float    coolant_temp;
    float    vehicle_speed;
    uint8_t  current_uds_session;
    bool     security_unlocked;
    drive_mode_t current_drive_mode;
    uint8_t  current_gear;
    uint8_t  brake_pedal_pos;
    uint8_t  throttle_pedal_pos;
    float    oil_pressure;
    uint8_t  fuel_level;
    char     vin[VIN_LEN + 1];
    uint8_t  mac[6];
} ecu_state_t;

void ecu_state_init(void);

void ecu_state_set_rpm(uint16_t rpm);
void ecu_state_set_temp(float temp);
void ecu_state_set_speed(float speed);
void ecu_state_set_drive_mode(drive_mode_t mode);
void ecu_state_set_uds_session(uint8_t session);
void ecu_state_set_security_status(bool unlocked);

uint16_t     ecu_state_get_rpm(void);
float        ecu_state_get_temp(void);
float        ecu_state_get_speed(void);
uint8_t      ecu_state_get_gear(void);
drive_mode_t ecu_state_get_drive_mode(void);
uint8_t      ecu_state_get_uds_session(void);
bool         ecu_state_get_security_status(void);

uint8_t      ecu_state_get_brake_pedal(void);
uint8_t      ecu_state_get_throttle_pedal(void);
void         ecu_state_set_gear(uint8_t gear);
void         ecu_state_set_brake_pedal(uint8_t pos);
void         ecu_state_set_throttle_pedal(uint8_t pos);

float        ecu_state_get_oil_pressure(void);
void         ecu_state_set_oil_pressure(float pressure);
uint8_t      ecu_state_get_fuel_level(void);
void         ecu_state_set_fuel_level(uint8_t level);

const char  *ecu_state_get_vin(void);
void         ecu_state_set_vin(const char *vin);
const uint8_t *ecu_state_get_mac(void);
const char  *ecu_state_get_version(void);

#endif
