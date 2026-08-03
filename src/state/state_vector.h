#ifndef STATE_VECTOR_H
#define STATE_VECTOR_H

#include <zephyr/kernel.h>
#include <zephyr/zbus/zbus.h>
#include <stdint.h>
#include <stdbool.h>

typedef enum {
    DRIVE_MODE_CITY = 0,
    DRIVE_MODE_HIGHWAY,
    DRIVE_MODE_SPORT
} drive_mode_t;

#define VIN_LEN 17

#define ECU_VERSION "1.0"

/* =================================================================
 *  Structures de communication: k_msgq + Zbus
 * ================================================================ */

/* driver_cmd: CTRL → ECU (k_msgq) */
typedef struct {
    uint8_t      throttle_pedal;
    uint8_t      brake_pedal;
    drive_mode_t drive_mode;
} driver_cmd_t;

/* actuator_cmd: ECU → ENGINE (k_msgq) */
typedef struct {
    float   throttle_actual;
    float   brake_actual;
    uint8_t drive_mode_actual;
    uint8_t gear;
} actuator_cmd_t;

/* sensor_data: ENGINE → ECU (k_msgq) */
typedef struct {
    uint16_t engine_rpm;
    float    coolant_temp;
    float    vehicle_speed;
    float    oil_pressure;
    uint8_t  fuel_level;
    float    battery_soc;
    float    battery_voltage;
    float    battery_current;
    float    battery_temp;
} sensor_data_t;

/* ecu_state_zbus: ECU → UDS/DEM/FFM (Zbus) */
typedef struct {
    uint16_t      engine_rpm;
    float         coolant_temp;
    float         vehicle_speed;
    float         oil_pressure;
    uint8_t       fuel_level;
    uint8_t       throttle_pedal;
    uint8_t       brake_pedal;
    drive_mode_t  drive_mode;
    float         throttle_actual;
    float         brake_actual;
    uint8_t       drive_mode_actual;
    uint8_t       gear;
    float         battery_soc;
    float         battery_voltage;
    float         battery_current;
    float         battery_temp;
    float         battery_health;
    char          vin[VIN_LEN + 1];
    uint8_t       mac[6];
} ecu_state_zbus_t;

/* diag_cmd: UDS → ECU (Zbus, commandes diagnostiques) */
typedef enum {
    DIAG_CMD_SET_SESSION,
    DIAG_CMD_SET_SECURITY,
    DIAG_CMD_SET_VIN,
} diag_cmd_type_t;

typedef struct {
    diag_cmd_type_t type;
    union {
        uint8_t session;
        bool    security_unlocked;
        char    vin[VIN_LEN + 1];
    };
} diag_cmd_t;

extern struct k_msgq driver_cmd_q;
extern struct k_msgq actuator_cmd_q;
extern struct k_msgq sensor_data_q;

ZBUS_CHAN_DECLARE(ecu_state_chan);
ZBUS_CHAN_DECLARE(diag_cmd_chan);

#endif
