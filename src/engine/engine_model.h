#ifndef ENGINE_MODEL_H
#define ENGINE_MODEL_H

#include <zephyr/kernel.h>
#include "state_vector.h"
#include "dem.h"

void engine_model_start(void);
void engine_model_stop(void);
bool engine_model_is_running(void);
void engine_model_start_thread(void);

void engine_model_set_throttle(uint8_t percent);
void engine_model_set_brake(uint8_t percent);
void engine_model_set_drive_mode(drive_mode_t mode);

/* Injection de défauts (pour contrôle depuis Control Server / Dashboard) */
void engine_model_inject_fuel_press_fault(bool active);
void engine_model_inject_vss_fault(bool active);
void engine_model_inject_fuel_level_fault(bool active);
void engine_model_inject_oil_press_fault(bool active);
void engine_model_inject_rpm_fault(bool active);
void engine_model_inject_temp_fault(bool active);

#endif
